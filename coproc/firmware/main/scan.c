/*
 * The ear. BLE observation, deduplicated, forwarded over rid_link.
 *
 * WHAT THIS DOES NOT DO IS PARSE. The P4 already feeds one raw advertisement to
 * odid_from_ble_ad() for the aircraft table and to ble_adv_parse() for the
 * device table, both host-tested. Extracting OpenDroneID here would send the
 * same advertisement twice and put a second copy of a tested parser on the chip
 * that is hardest to test. So this forwards what it heard and the P4 decides
 * what it was -- see the note on rid_link_ble_obs_t.
 *
 * What it DOES own is the filtering SCANNERS §8.2 makes mandatory: in a
 * busy street the raw advertisement rate is a flood and the link would drown.
 * One record per address, sent when the payload changes or when the repeat
 * interval lets it through. That needs no parsing, which is the point: a
 * drone's payload changes on every position update and flows through, and a
 * shop beacon repeating itself is dropped after the first.
 *
 * Observer only. This chip never advertises, never connects and never pairs --
 * SCANNERS §8.4 -- and the roles are switched off in sdkconfig so that
 * is a property of the build and not a promise in a comment.
 */
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "esp_wifi.h"

#include "link.h"
#include "rid_link.h"
#include "periph.h"
#include "scan.h"

static const char *TAG = "scan";

/* Bounded, because this runs on a chip with no room to be surprised. At 128
 * entries the table is 2 KB; a street with more than 128 advertisers in one
 * window evicts the least recently heard, which is the one least likely to
 * matter. */
#define TABLE_MAX 128

/* An unchanged advertisement is still worth repeating this often: it is how the
 * P4 learns a device is still there, and how its RSSI stays current. Short
 * enough to feel live, long enough that a room full of static beacons is a
 * trickle rather than a flood. */
#define REPEAT_MS 5000

typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
    uint16_t hash;       /* of the payload last forwarded */
    uint32_t sent_ms;
    uint32_t heard_ms;
    bool used;
} entry_t;

static entry_t s_tab[TABLE_MAX];
static uint32_t s_heard, s_dropped;

/* THREE STATES, NOT ONE, because the radio is shared and this ear takes turns.
 *
 *   s_port_up    NimBLE is initialised. Once per boot; never torn down.
 *   s_started    this ear is in service -- it is one of the ones taking turns.
 *   s_listening  it currently holds the radio.
 *
 * The middle one is what STATUS reports: a bit that flapped twice every ten
 * seconds would say nothing about whether Bluetooth is working. */
static bool s_port_up;
static bool s_started;
static bool s_listening;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Returns the slot for this address, evicting the least recently heard if the
 * table is full. Never NULL: a sighting that cannot be recorded would be
 * forwarded on every repeat, which is the opposite of what the table is for. */
static entry_t *slot_for(const uint8_t addr[6], uint8_t type)
{
    entry_t *oldest = &s_tab[0];
    for (int i = 0; i < TABLE_MAX; i++) {
        entry_t *e = &s_tab[i];
        if (!e->used) {
            oldest = e;
            break;
        }
        if (e->addr_type == type && memcmp(e->addr, addr, 6) == 0) {
            return e;
        }
        if (e->heard_ms < oldest->heard_ms) {
            oldest = e;
        }
    }
    memset(oldest, 0, sizeof *oldest);
    memcpy(oldest->addr, addr, 6);
    oldest->addr_type = type;
    oldest->used = true;
    /* Deliberately NOT sent_ms = now: a device just admitted to the table has
     * never been forwarded, and must be. */
    return oldest;
}

static void observe(
    const uint8_t addr[6], uint8_t type, int8_t rssi, const uint8_t *data, uint8_t len, uint8_t flags)
{
    if (len > RID_LINK_BLE_ADV_MAX) {
        len = RID_LINK_BLE_ADV_MAX;
    }

    const uint32_t t = now_ms();
    entry_t *e = slot_for(addr, type);
    const uint16_t h = rid_link_crc16(data, len);
    const bool changed = (e->hash != h) || e->sent_ms == 0;
    const bool due = (uint32_t)(t - e->sent_ms) >= REPEAT_MS;

    e->heard_ms = t;
    if (!changed && !due) {
        s_dropped++;
        return;
    }

    rid_link_ble_obs_t o = {
        .addr_type = type,
        .rssi = rssi,
        .flags = flags,
        .adv_len = len,
    };
    memcpy(o.addr, addr, 6);
    if (len) {
        memcpy(o.adv, data, len);
    }

    /* As big as the record, not as big as a frame: a frame is 1.5 KB now
     * and an advertisement is not. */
    uint8_t body[RID_LINK_BLE_OBS_HDR + RID_LINK_BLE_ADV_MAX];
    const size_t n = rid_link_ble_obs_encode(&o, body, sizeof body);
    if (n == 0) {
        s_dropped++;
        return;
    }

    /* QUEUED, NEVER BLOCKING. link_send() waits for the host to collect the
     * packet, and this is called from NimBLE's host task -- stalling here
     * stalls reception itself, so a P4 that stopped reading would silently
     * stop the radio. A full queue is a drop, and the drop is counted: a
     * filter that never says how much it discarded cannot be told from a quiet
     * street. */
    if (!link_send_queued(RID_LINK_MSG_BLE_OBS, body, n)) {
        s_dropped++;
        return;
    }

    e->hash = h;
    e->sent_ms = t;
    s_heard++;
}

static int disc_cb(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    if (ev->type != BLE_GAP_EVENT_EXT_DISC) {
        return 0;
    }

    const struct ble_gap_ext_disc_desc *d = &ev->ext_disc;

    uint8_t flags = 0;
    if (d->props & BLE_HCI_ADV_CONN_MASK) {
        flags |= RID_LINK_BLE_F_CONNECTABLE;
    }
    if (!(d->props & BLE_HCI_ADV_LEGACY_MASK)) {
        flags |= RID_LINK_BLE_F_EXTENDED;
    }
    if (d->prim_phy == BLE_HCI_LE_PHY_CODED || d->sec_phy == BLE_HCI_LE_PHY_CODED) {
        flags |= RID_LINK_BLE_F_CODED;
    }

    /* MOST SIGNIFICANT BYTE FIRST, because that is what the P4 prints.
     * NimBLE hands the address over little-endian; forwarding it as-is put
     * every MAC on the screen backwards. */
    uint8_t addr[6];
    for (int i = 0; i < 6; i++) {
        addr[i] = d->addr.val[5 - i];
    }

    observe(addr, d->addr.type, d->rssi, d->data, d->length_data, flags);
    return 0;
}

static void start_disc(void)
{
    /* Passive. An active scan sends SCAN_REQ, which is transmitting -- and this
     * chip is a receiver by design, not only by configuration. It also costs
     * the scan response, which Remote ID does not use.
     *
     * HALF THE TIME, NOT ALL OF IT. This asked for window == interval, under a
     * comment reasoning that a radio doing nothing else has no reason to leave
     * gaps. The radio IS doing something else: Wi-Fi capture shares this one
     * 2.4 GHz path, and a scan that never yields leaves the coexistence
     * arbiter nothing to give it. A gap is where a once-per-second aircraft
     * broadcast can go missing, which is why it is a half and not a quarter --
     * at 1 Hz the second broadcast arrives inside two seconds. */
    const struct ble_gap_ext_disc_params uncoded = {
        .itvl = 0x0060,      /* 60 ms in 0.625 ms units */
        .window = 0x0030,    /* 30 ms of it: the other half is Wi-Fi's */
        .passive = 1,
    };
    const struct ble_gap_ext_disc_params coded = {
        .itvl = 0x0060,
        .window = 0x0030,
        .passive = 1,
    };

    /* filter_duplicates = 0: the controller's duplicate filter would hide the
     * repeats this firmware exists to notice -- an aircraft re-broadcasting a
     * new position looks like a duplicate to it. The deduplication that matters
     * is the payload-aware one above. */
    const int rc = ble_gap_ext_disc(BLE_OWN_ADDR_PUBLIC, 0 /* forever */, 0, 0 /* no duplicate filter */,
        BLE_HCI_SCAN_FILT_NO_WL, 0, &uncoded, &coded, disc_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_ext_disc failed: %d", rc);
        s_listening = false;
        return;
    }
    s_listening = true;
    link_mark(LINK_REG_STAGE, LINK_STAGE_BLE_DISC);
    ESP_LOGI(TAG, "listening: legacy and coded, passive");
}

static void on_sync(void)
{
    link_mark(LINK_REG_STAGE, LINK_STAGE_BLE_SYNC);
    ESP_LOGI(TAG, "controller synced");
    ble_hs_util_ensure_addr(0);
    /* Only if this ear is still meant to be listening: the controller syncs
     * asynchronously, and by the time it does the scheduler may already have
     * handed the radio to Wi-Fi. */
    if (s_started && s_listening) {
        start_disc();
    }
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();                 /* returns only when the stack stops */
    nimble_port_freertos_deinit();
}

bool sniff_start(void)
{
    if (s_started) {
        return true;
    }

    memset(s_tab, 0, sizeof s_tab);
    s_heard = s_dropped = 0;
    s_started = s_listening = true;

    /* A SECOND START IS A SCAN, NOT A STACK.
     *
     * nimble_port_init() calls esp_bt_controller_init(), which answers
     * ESP_ERR_INVALID_STATE on a controller that is already up -- so every
     * start after the first would fail and take the rest of the mode with it.
     * Stopping cancels the scan and leaves the host
     * task and the controller exactly where they were, so starting again is
     * one call to the discovery it cancelled. */
    if (s_port_up) {
        ESP_LOGI(TAG, "listening again");
        start_disc();
        return s_listening;
    }

    ESP_LOGI(TAG, "starting the radio");
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed");
        s_started = s_listening = false;
        return false;
    }
    s_port_up = true;
    link_mark(LINK_REG_STAGE, LINK_STAGE_BLE_PORT);
    ESP_LOGI(TAG, "nimble port up");
    ble_hs_cfg.sync_cb = on_sync;
    /* Before the host task: NimBLE takes services only before it starts. */
    periph_register();
    nimble_port_freertos_init(host_task);
    link_mark(LINK_REG_STAGE, LINK_STAGE_BLE_TASK);
    ESP_LOGI(TAG, "host task running");

    /* s_listening becomes real in on_sync(), which runs when the controller is
     * up. Reporting success here is reporting that the stack was asked to
     * start, which is all this can honestly know yet -- STATUS carries the
     * rest. */
    return true;
}

void sniff_stop(void)
{
    /* Bluetooth off, or the co-processor going QUIET for an update: the
     * peripheral is Bluetooth too. */
    periph_stop();
    if (!s_started) {
        return;
    }
    sniff_listen(false);
    s_started = false;
}

/* TAKING TURNS, not stopping. The table and the counters survive: this is
 * called twice every slicing period, and a dedupe table cleared each time
 * would re-forward the whole street on every turn -- the flood the table
 * exists to prevent, produced by the sharing that was meant to be free. */
void sniff_listen(bool on)
{
    if (on) {
        if (!s_started || s_listening) {
            return;
        }
        start_disc();
    } else {
        if (!s_listening) {
            return;
        }
        ble_gap_disc_cancel();
        s_listening = false;
    }
}

bool sniff_running(void)
{
    return s_started;
}
bool sniff_listening(void)
{
    return s_listening;
}

void sniff_counters(uint32_t *heard, uint32_t *dropped)
{
    if (heard) {
        *heard = s_heard;
    }
    if (dropped) {
        *dropped = s_dropped;
    }
}
