#include "svc_scan.h"
#include "svc_periph.h"

#include "odid_container.h"
#include "rid_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static scan_dev_table_t s_dev;
static scan_net_table_t s_net;
static bool s_running;
static bool s_active;
static uint32_t s_last_poll_ms;
static scan_source_t s_source = SCAN_SOURCE_NONE;
static rid_table_t s_rid;
static uint32_t s_rid_seen;

/* ------------------------------------------------------------- host feed
 *
 * On the simulator the radios are the ones in the Mac underneath, reached
 * through the bridge in sim/bridge: it scans and writes a snapshot, this reads
 * it. On the board the whole section compiles out, and the C6 link will fill
 * the same tables through the same scan_*_observe() calls.
 *
 * Nothing here invents a device. With no bridge running the tables stay empty
 * and svc_scan_source() says so — a state the apps can explain, rather than a
 * fiction they would have to disclaim.
 */
#ifndef ESP_PLATFORM

#define FEED_DEFAULT "/tmp/aether_scan_feed.txt"

static uint8_t hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return (uint8_t)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (uint8_t)(c - 'a' + 10);
    }
    if (c >= 'A' && c <= 'F') {
        return (uint8_t)(c - 'A' + 10);
    }
    return 0xff;
}

/* "aabbccddeeff" or "aa:bb:cc:dd:ee:ff" into six bytes. False on anything
 * else: the feed is a file on disk, so a half-written or hand-edited line must
 * not be allowed to become a device. */
static bool parse_addr(const char *s, uint8_t out[6])
{
    int n = 0;
    while (*s && n < 6) {
        if (*s == ':' || *s == '-') {
            s++;
            continue;
        }
        uint8_t hi = hexval(s[0]);
        if (hi == 0xff || !s[1]) {
            return false;
        }
        uint8_t lo = hexval(s[1]);
        if (lo == 0xff) {
            return false;
        }
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    return n == 6 && *s == '\0';
}

static size_t parse_hex_blob(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    while (s[0] && s[1] && n < cap) {
        uint8_t hi = hexval(s[0]), lo = hexval(s[1]);
        if (hi == 0xff || lo == 0xff) {
            break;
        }
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    return n;
}

/* Tab-separated field `idx`. An empty field is data, not an error — a hidden
 * network genuinely has no SSID. */
static bool field(const char *line, int idx, char *buf, size_t cap)
{
    const char *p = line;
    for (int i = 0; i < idx; i++) {
        p = strchr(p, '\t');
        if (!p) {
            return false;
        }
        p++;
    }
    const char *end = strchr(p, '\t');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    while (len && (p[len - 1] == '\n' || p[len - 1] == '\r')) {
        len--;
    }
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(buf, p, len);
    buf[len] = '\0';
    return true;
}

static void read_feed(uint32_t now_ms)
{
    const char *path = getenv("AETHER_SCAN_FEED");
    FILE *f = fopen(path ? path : FEED_DEFAULT, "r");
    if (!f) {
        s_source = SCAN_SOURCE_NONE;
        return;
    }

    char line[640], fld[256];
    bool limited = false;

    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') {
            continue;
        }

        /* 'X' lines carry a count of networks in the other band. The app
         * names the bands it actually sees rather than asserting what the
         * hardware can hear, so the line is ignored. */

        if (line[0] == 'W') {
            uint8_t bssid[6];
            if (!field(line, 1, fld, sizeof fld)) {
                continue;
            }
            if (!parse_addr(fld, bssid)) {
                /* No BSSID means macOS withheld it for want of Location
                 * permission. Without a key there is nothing to deduplicate on,
                 * so the row is dropped rather than becoming a fresh entry on
                 * every sweep — and the degraded state is reported. */
                limited = true;
                continue;
            }
            char ssid[SCAN_SSID_MAX] = {0};
            int rssi = 0, ch = 0, sec = 0, auth = 0, phy = 0, band = 0, width = 0;
            if (field(line, 2, fld, sizeof fld)) {
                rssi = atoi(fld);
            }
            if (field(line, 3, fld, sizeof fld)) {
                ch = atoi(fld);
            }
            if (field(line, 4, fld, sizeof fld)) {
                sec = atoi(fld);
            }
            if (field(line, 5, fld, sizeof fld)) {
                auth = atoi(fld);
            }
            if (field(line, 6, fld, sizeof fld)) {
                phy = atoi(fld);
            }
            /* The SSID is always LAST, so the field count says which format
             * this line is and nothing has to be guessed from its contents —
             * an SSID of "80" would have fooled any sniffing at the values.
             *
             *   8 fields  … phy, ssid                  (before bands)
             *   9 fields  … phy, band, ssid            (bands, no width)
             *  10 fields  … phy, band, width, ssid     (now)
             */
            int nf = 0;
            while (field(line, nf, fld, sizeof fld)) {
                nf++;
            }
            if (nf >= 10) {
                if (field(line, 7, fld, sizeof fld)) {
                    band = atoi(fld);
                }
                if (field(line, 8, fld, sizeof fld)) {
                    width = atoi(fld);
                }
                field(line, 9, ssid, sizeof ssid);
            } else if (nf == 9) {
                if (field(line, 7, fld, sizeof fld)) {
                    band = atoi(fld);
                }
                field(line, 8, ssid, sizeof ssid);
            } else {
                field(line, 7, ssid, sizeof ssid);
            }

            if (auth < 0 || auth >= SCAN_AUTH_COUNT) {
                auth = SCAN_AUTH_OPEN;
            }
            if (sec < 0 || sec > SCAN_SEC_BELOW) {
                sec = SCAN_SEC_NONE;
            }
            /* Was `ch > 14`, which threw away every 5 GHz network before it
             * reached the table. The app draws one band at a time now, so the
             * only channels refused are the ones no band uses. */
            if (ch < 1 || ch > 233) {
                continue;
            }
            if (band < 0 || band > SCAN_BAND_6G) {
                band = SCAN_BAND_UNKNOWN;
            }
            if (width != 20 && width != 40 && width != 80 && width != 160) {
                width = 0;
            }

            scan_net_observe(&s_net, bssid, ssid[0] ? ssid : NULL, (uint8_t)ch, (scan_band_t)band,
                (uint16_t)width, (scan_sec_t)sec, (scan_auth_t)auth, (uint8_t)phy, (int8_t)rssi, 0.25f,
                now_ms);
            continue;
        }

        if (line[0] == 'B') {
            uint8_t addr[6];
            if (!field(line, 1, fld, sizeof fld) || !parse_addr(fld, addr)) {
                continue;
            }
            int rssi = 0, conn = 0;
            if (field(line, 2, fld, sizeof fld)) {
                rssi = atoi(fld);
            }
            if (field(line, 3, fld, sizeof fld)) {
                conn = atoi(fld);
            }

            uint8_t raw[BLE_ADV_EXT_MAX];
            size_t len = 0;
            if (field(line, 4, fld, sizeof fld)) {
                len = parse_hex_blob(fld, raw, sizeof raw);
            }

            /* An aircraft broadcasting Remote ID is not a gadget in a list. It
             * goes to the aircraft table and NOWHERE ELSE: leaving it in the
             * device list would put a drone among somebody's earbuds, with a
             * distance estimate that means nothing for something 60 m up. */
            size_t odid_len = 0;
            const uint8_t *odid = odid_from_ble_ad(raw, len, &odid_len);
            if (odid) {
                rid_table_ingest(&s_rid, addr, ODID_TECH_BLE_LEGACY, (int8_t)rssi, 0, odid, odid_len, now_ms);
                s_rid_seen++;
                continue;
            }

            /* Straight through the firmware's own parser — the bridge rebuilt
             * AD structures precisely so that this step stays real. */
            ble_adv_t adv;
            ble_adv_parse(raw, len, &adv);

            /* macOS never discloses a BD_ADDR, so this identity is folded down
             * from CoreBluetooth's per-host UUID. It is not an address, and
             * SCAN_ADDR_OPAQUE is what stops the UI calling it one. */
            scan_dev_observe(&s_dev, addr, SCAN_ADDR_OPAQUE, (int8_t)rssi, conn != 0, &adv, 0.25f, now_ms);
            continue;
        }
    }
    fclose(f);

    s_source = limited ? SCAN_SOURCE_BRIDGE_LIMITED : SCAN_SOURCE_BRIDGE;
}
#endif /* !ESP_PLATFORM */

/* ------------------------------------------------------------------- API */

/* --------------------------------------------------------------- the link
 *
 * On the board the radios are the co-processor's. It forwards raw
 * advertisements -- deduplicated on its side, see rid_link_ble_obs_t -- and
 * they land in exactly the same scan_*_observe() calls the bridge feeds, so
 * the tables cannot tell where a sighting came from and neither can the apps.
 *
 * A RING, BECAUSE THE READER IS THE UI TASK. svc_scan_poll() is called from
 * LVGL timers, and coproc_poll() blocks waiting on the bus -- doing that on
 * the UI task would stall the screen for as long as the link is quiet. So a
 * task owns the link and only ever appends here, and the fold into the tables
 * still happens on one thread, which is what makes svc_scan_devices() safe to
 * hand out as a pointer.
 */
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "coproc.h"
#include "os_svc.h"
#include "svc_gatt.h"
#include "scan_metrics.h"

/* THE PROTOCOL SAYS THESE NUMBERS ARE THE SAME ONES, so this is where that is
 * checked rather than believed. The co-processor sends rid_link_auth_t and this
 * casts it to scan_auth_t; if either side is ever renumbered the build stops
 * here instead of the survey quietly relabelling everybody's security. */
_Static_assert((int)RID_LINK_AUTH_OPEN == (int)SCAN_AUTH_OPEN, "auth drift");
_Static_assert((int)RID_LINK_AUTH_WPA2_PSK == (int)SCAN_AUTH_WPA2_PSK, "auth drift");
_Static_assert((int)RID_LINK_AUTH_WPA3_PSK == (int)SCAN_AUTH_WPA3_PSK, "auth drift");
_Static_assert((int)RID_LINK_AUTH_OWE == (int)SCAN_AUTH_OWE, "auth drift");
_Static_assert((int)RID_LINK_AUTH_WPA3_ENT_192 == (int)SCAN_AUTH_WPA3_ENT_192, "auth drift");
_Static_assert(RID_LINK_SSID_MAX < SCAN_SSID_MAX, "an SSID must fit with its terminator");

/* SIZED BY A GATT WALK, NOT BY THE SIGHTING RATE.
 *
 * Sightings arrive deduplicated and are folded away every tick; 64 slots were
 * generous for that. A walk is different in kind: it produces its whole tree
 * in a burst -- fourteen services, fifty-six characteristics, a value for each
 * -- and drops every record the ring cannot hold, silently, because there is
 * no acknowledgement in this protocol to refuse one with. A tree missing four
 * rows looks exactly like a device that does not have them.
 *
 * So the ring holds a WHOLE walk even if the UI never drains during it: the
 * protocol caps the tree, which makes that a number rather than a hope. It
 * lives in SPIRAM and costs about forty kilobytes of the board's thirty-two
 * megabytes. */
#define OBS_RING (RID_LINK_GATT_MAX_SVC + RID_LINK_GATT_MAX_CHR * 2 + 32)

static coproc_obs_t *s_ring;
static volatile uint32_t s_ring_head;   /* the link task writes */
static volatile uint32_t s_ring_tail;   /* svc_scan_poll reads */
static volatile uint32_t s_ring_lost;
static TaskHandle_t s_link_task;
static volatile bool s_link_stop;
/* Someone else is using the link. Distinct from a stop: the task stands down
 * but the bus stays up, so the handover costs neither side a power cycle. */
static volatile bool s_link_yield;

/* WHICH EARS THE CO-PROCESSOR SHOULD SPEND ITS RADIO ON.
 *
 * Written by the UI task as the toggles change, read by the link task, which
 * is the only one allowed to block on the bus. One byte, so the tear a
 * volatile does not prevent cannot produce a value neither side asked for.
 *
 * Remote ID wants BOTH: an aircraft broadcasts over BLE or over a Wi-Fi
 * Beacon, and which one is not the user's choice to make. The other two want
 * one ear each. */
static volatile uint8_t s_want = RID_LINK_RADIO_BLE | RID_LINK_RADIO_WIFI;

static uint8_t wanted_radios(void)
{
    uint8_t m = 0;
    if (os_radio_on(OS_RADIO_RID)) {
        m |= RID_LINK_RADIO_BLE | RID_LINK_RADIO_WIFI;
    }
    if (os_radio_on(OS_RADIO_BT)) {
        m |= RID_LINK_RADIO_BLE;
    }
    if (os_radio_on(OS_RADIO_WIFI)) {
        m |= RID_LINK_RADIO_WIFI;
    }
    /* Nothing on means the service should not be running at all, and asking
     * for no ears would be asking the co-processor to sit powered and deaf. */
    return m ? m : (uint8_t)(RID_LINK_RADIO_BLE | RID_LINK_RADIO_WIFI);
}

/* The UI posts commands; only the current bus owner sends them.
 * Cancellation has a priority lane and survives a failed send. The latest
 * requested read replaces unsent older reads. Copies are protected across
 * the UI and link tasks, with no lock held during SDIO communication. */
static uint8_t s_req_op, s_req_arg[RID_LINK_BODY_MAX - 1], s_req_len;
static bool s_req_pending, s_cancel_pending;
static portMUX_TYPE s_request_lock = portMUX_INITIALIZER_UNLOCKED;

bool svc_scan_link_request(uint8_t op, const void *arg, size_t len)
{
    if (len > sizeof s_req_arg || (len && !arg)) {
        return false;
    }
    portENTER_CRITICAL(&s_request_lock);
    if (op == RID_LINK_REQ_GATT_CANCEL) {
        s_cancel_pending = true;
        s_req_pending = false;
    } else {
        s_req_op = op;
        s_req_len = (uint8_t)len;
        if (len) {
            memcpy(s_req_arg, arg, len);
        }
        s_req_pending = true;
    }
    portEXIT_CRITICAL(&s_request_lock);
    return true;
}

/* WHOEVER HAS THE BUS SENDS IT, and that is why this is not private.
 *
 * Run only inside link_task -- the task that stops existing the moment
 * somebody borrows the link -- it would leave GATT doing nothing while you are
 * on a Wi-Fi network: net_hosted's worker owns the bus then, the tap leaves a
 * command in the slot below, and nobody is looping over it, so the request
 * sits there until the network is dropped and the command never leaves the P4.
 *
 * The answers are not affected: GATT records ride the observation sink,
 * which a borrow deliberately leaves in place. */
void svc_scan_link_send_pending(void)
{
    /* The management peripheral's requests and its session's bytes ride the
     * same slot: whoever owns the link sends them (svc_periph.h). */
    svc_periph_link_pending();
    uint8_t op;
    uint8_t len;
    uint8_t arg[sizeof s_req_arg];
    bool cancel;
    portENTER_CRITICAL(&s_request_lock);
    cancel = s_cancel_pending;
    if (!cancel && !s_req_pending) {
        portEXIT_CRITICAL(&s_request_lock);
        return;
    }
    if (cancel) {
        op = RID_LINK_REQ_GATT_CANCEL;
        len = 1;
        arg[0] = 0;
        s_cancel_pending = false;
    } else {
        op = s_req_op;
        len = s_req_len;
        if (len) {
            memcpy(arg, s_req_arg, len);
        }
        s_req_pending = false;
    }
    portEXIT_CRITICAL(&s_request_lock);
    if (!coproc_gatt_request(op, arg, len)) {
        /* Teardown must reach the radio before a subsequent connection. */
        portENTER_CRITICAL(&s_request_lock);
        s_cancel_pending = true;
        portEXIT_CRITICAL(&s_request_lock);
    }
}

/* THE BAND THE CO-PROCESSOR SAID, or the one its channel number implies.
 *
 * This read `o->band == 1 ? SCAN_BAND_2G4 : SCAN_BAND_UNKNOWN`, which was
 * true while the only co-processor was 2.4 GHz-only and became wrong the
 * moment the AIR's C5 started reporting 5 GHz: every network up there would
 * have arrived with its band unknown. The fallback stays for a co-processor
 * older than the byte, and it is the same derivation the table already has. */
static scan_band_t link_band(uint8_t band, uint8_t channel)
{
    if (band == RID_LINK_BAND_2G4) {
        return SCAN_BAND_2G4;
    }
    if (band == RID_LINK_BAND_5G) {
        return SCAN_BAND_5G;
    }
    return scan_band_from_channel(channel);
}

static void on_observation(const coproc_obs_t *o)
{
    const uint32_t head = s_ring_head;
    const uint32_t next = (head + 1) % OBS_RING;
    if (next == s_ring_tail) {
        s_ring_lost++;
        return;
    }   /* the UI fell behind */
    s_ring[head] = *o;
    s_ring_head = next;
}

static void link_task(void *arg)
{
    (void)arg;
    /* Blocking, and that is why this is a task: a power cycle and the far
     * chip's own boot are about 1.6 s, and the mode has to be negotiated
     * because the co-processor boots with no radio running. */
    uint8_t applied = s_want;
    if (coproc_start() && coproc_set_mode(RID_LINK_MODE_RID_SCAN, applied)) {
        s_source = SCAN_SOURCE_LINK;
        while (!s_link_stop && !s_link_yield) {
            /* Before the poll, so a tap does not wait 200 ms to leave. */
            svc_scan_link_send_pending();
            /* A management session waits on every answer, so it polls fast. */
            coproc_poll(svc_periph_hurry() ? 10 : 200);
            /* A TOGGLE CHANGED, so the share of the radio has to change with
             * it -- switching Bluetooth off while Wi-Fi stays on should give
             * the survey the whole band, not leave it with its four seconds
             * in ten. Applied here because this is the task that may block:
             * coproc_set_mode() waits for the co-processor to answer, and the
             * UI task cannot. */
            const uint8_t want = s_want;
            if (want != applied && coproc_set_mode(RID_LINK_MODE_RID_SCAN, want)) {
                applied = want;
            }
        }
    } else {
        ESP_LOGE("svc_scan", "the co-processor would not start listening");
        /* Asked while the bus is still up: a chip that is not running our
         * firmware stops link_start() from power-cycling it again. */
        if (coproc_is_up() && coproc_identify(NULL, 0) == COPROC_FW_FOREIGN) {
            ESP_LOGE("svc_scan", "not our firmware on the co-processor; receiver stays off");
        }
        s_source = SCAN_SOURCE_NONE;
    }
    /* Not when yielding: the borrower is about to use this link, and pulling
     * the bus out from under it is the whole reason this exists. */
    if (!s_link_yield) {
        coproc_stop();
    }
    s_link_task = NULL;
    vTaskDelete(NULL);
}

static const svc_scan_link_holder_t *s_holder;

/* ONE BORROWER AT A TIME, AND THE RECEIVER BACK ONLY AFTER THE LAST.
 *
 * Taking the link from the receiver and from a registered holder is not
 * enough; two borrowers must be kept from each other too. MEASURED on V1: a
 * boot with Wi-Fi on runs the update sync and the rejoin at the same moment,
 * and with both borrowed and both pumping, the sync logs "will not say what it
 * runs" and the join ends in NET_ERR_COPROC.
 *
 * `s_lends` counts the borrows not yet returned, the holder's standing one
 * included. `s_busy` says a borrower other than the holder is on the bus: the
 * holder's own use is governed by yield/resume, so registering clears it. The
 * receiver is let back in only when `s_lends` falls to zero -- clearing
 * s_link_yield outright on return would restart the receiver underneath the
 * station the moment a borrow made while Wi-Fi is up is returned. */
static int s_lends;
static bool s_busy;
static portMUX_TYPE s_lend_lock = portMUX_INITIALIZER_UNLOCKED;

void svc_scan_link_set_holder(const svc_scan_link_holder_t *h)
{
    portENTER_CRITICAL(&s_lend_lock);
    s_holder = h;
    if (h != NULL) {
        s_busy = false;
    }
    portEXIT_CRITICAL(&s_lend_lock);
}

static bool lend_claim(uint32_t timeout_ms)
{
    for (uint32_t waited = 0;; waited += 20) {
        portENTER_CRITICAL(&s_lend_lock);
        const bool got = !s_busy;
        if (got) {
            s_busy = true;
        }
        portEXIT_CRITICAL(&s_lend_lock);
        if (got) {
            return true;
        }
        if (waited >= timeout_ms) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

bool svc_scan_link_borrow(uint32_t timeout_ms)
{
    if (!lend_claim(timeout_ms)) {
        return false;
    }

    /* WHOEVER HAS IT, NOT JUST THIS FILE'S TASK. See the header. */
    if (s_holder != NULL && s_holder->yield != NULL && !s_holder->yield(timeout_ms)) {
        s_busy = false;
        return false;
    }

    s_link_yield = true;
    for (uint32_t waited = 0; s_link_task && waited < timeout_ms; waited += 20) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_link_task) {                                   /* it did not let go */
        if (s_lends == 0) {
            s_link_yield = false;
        }
        s_busy = false;
        return false;
    }
    s_lends++;
    /* THE SINK STAYS. The ring's writer -- the receiver -- has stopped, but
     * that says nothing about the ring. A
     * borrower pumps the same link and can turn up the same records: net_hosted
     * asks for a station survey while it is associated, which is the only way
     * the network list exists at all once somebody has joined a network, and
     * with the sink cleared every one of those results would go nowhere.
     *
     * Nothing is lost by leaving it: the ring is drained by svc_scan_poll()
     * whoever filled it, and a borrower that produces no observations simply
     * produces none. */
    return true;
}

bool svc_scan_link_lent(void)
{
    portENTER_CRITICAL(&s_lend_lock);
    const bool lent = s_lends > 0;
    portEXIT_CRITICAL(&s_lend_lock);
    return lent;
}

void svc_scan_link_return(void)
{
    portENTER_CRITICAL(&s_lend_lock);
    if (s_lends > 0) {
        s_lends--;
    }
    s_busy = false;
    const bool last = (s_lends == 0);
    portEXIT_CRITICAL(&s_lend_lock);
    /* drain_link() re-arms on its next tick, which is within the second, and
     * link_task() finds the bus already up. */
    if (last) {
        s_link_yield = false;
    }
    if (s_holder != NULL && s_holder->resume != NULL) {
        s_holder->resume();
    }
}

static void link_start(void)
{
    /* CANCEL A STOP THAT HAS NOT LANDED YET, and never wait for it.
     *
     * link_stop() only raises a flag; the task notices when its poll returns,
     * up to 200 ms later. Turning one toggle off and another on lands inside
     * that window. Waiting here is not an option -- this runs on the LVGL task
     * -- so instead the stop is simply taken back: the task is still looping
     * and the link is still up, which is exactly the state being asked for.
     *
     * If it had already left the loop, drain_link() re-arms on its next tick,
     * so the receiver comes back within a second either way. */
    s_link_stop = false;
    if (s_link_task) {
        coproc_on_observation(on_observation);
        return;
    }
    if (coproc_foreign()) {
        return;      /* nothing on it will ever answer */
    }
    if (!s_ring) {
        s_ring = heap_caps_malloc(sizeof(*s_ring) * OBS_RING, MALLOC_CAP_SPIRAM);
        if (!s_ring) {
            return;
        }
    }
    s_ring_head = s_ring_tail = s_ring_lost = 0;
    s_link_stop = false;
    s_link_yield = false;
    s_want = wanted_radios();
    coproc_on_observation(on_observation);
    xTaskCreate(link_task, "coproc_link", 6144, NULL, 4, &s_link_task);
}

static void link_stop(void)
{
    s_link_stop = true;
    coproc_on_observation(NULL);
}

/* Folds whatever the link task has appended into the tables. Runs on the UI
 * task, like the bridge's reader, and takes the same two paths: an aircraft
 * goes to the aircraft table and nowhere else. */

static void drain_link(uint32_t now_ms)
{
    /* The receiver should be running whenever the service is. It is cheap to
     * check and it is what makes a stop-then-start across a toggle flip safe
     * without blocking the UI task to synchronise with a dying worker. */
    if (s_running && !s_link_task && !s_link_stop && !s_link_yield) {
        link_start();
    }

    /* Cheap, and it is the only thing watching the toggles on behalf of the
     * radio: the link task blocks on the bus and cannot read NVS on a whim. */
    s_want = wanted_radios();

    if (!s_ring) {
        return;
    }

    const bool rid_allowed = os_radio_on(OS_RADIO_RID);

    while (s_ring_tail != s_ring_head) {
        const coproc_obs_t *it = &s_ring[s_ring_tail];

        if (it->kind == RID_LINK_MSG_BLE_OBS) {
            const rid_link_ble_obs_t *o = &it->ble;

            /* AN AIRCRAFT WITH REMOTE ID SWITCHED OFF IS NOT A SIGHTING.
             *
             * The receiver may be running for the BLE scanner alone, and then
             * a drone's broadcast must go nowhere: not to the aircraft table,
             * which the toggle just forbade, and not into the device list
             * either -- a drone among somebody's earbuds is what that
             * separation exists to prevent. */
            size_t odid_len = 0;
            const uint8_t *odid = odid_from_ble_ad(o->adv, o->adv_len, &odid_len);
            if (odid && rid_allowed) {
                rid_table_ingest(&s_rid, o->addr,
                                 /* LR means the Coded PHY specifically, not
                                  * merely extended advertising -- an extended
                                  * advertisement on 1M is still legacy as far
                                  * as the transport field is concerned. */
                    (o->flags & RID_LINK_BLE_F_CODED) ? ODID_TECH_BLE_LR : ODID_TECH_BLE_LEGACY, o->rssi, 0,
                    odid, odid_len, now_ms);
                s_rid_seen++;
            } else if (!odid) {
                ble_adv_t adv;
                ble_adv_parse(o->adv, o->adv_len, &adv);
                /* A REAL ADDRESS, unlike the bridge's. macOS never discloses a
                 * BD_ADDR so the host feed folds one down and marks it OPAQUE;
                 * the co-processor heard the address itself, and the type byte
                 * came with it. */
                const scan_addr_type_t type =
                    (o->addr_type == 0) ? SCAN_ADDR_PUBLIC : SCAN_ADDR_RANDOM_STATIC;
                scan_dev_observe(&s_dev, o->addr, type, o->rssi, (o->flags & RID_LINK_BLE_F_CONNECTABLE) != 0,
                    &adv, 0.25f, now_ms);
            }

        } else if (it->kind == RID_LINK_MSG_WIFI_OBS) {
            /* NOT GATED ON OS_RADIO_WIFI, and that gate is what made this
             * whole half invisible.
             *
             * OS_RADIO_WIFI means the STATION -- hosted mode, an address, the
             * internet -- and switching Remote ID on switches it off, because
             * the C6 cannot run the sniffer and esp-hosted at once. The survey
             * is not that. It is the sniffer's own output, read off the same
             * Beacons that carry Remote ID, so gating it on the station's
             * toggle meant the two could never be on together: Remote ID on
             * emptied the Wi-Fi app, and the app was still openable because
             * needs_radio says either radio will do.
             *
             * SCANNERS §10.5 settles which way round it goes -- in
             * sniffer mode "app_wifi works: yes, this is §8's free lunch" --
             * and the device list above has always behaved that way. What the
             * station toggle governs is JOINING, which lives in svc_net and
             * warns about the trade before it asks for a password. */
            const rid_link_wifi_obs_t *o = &it->wifi;
            char ssid[SCAN_SSID_MAX];
            const size_t n = o->ssid_len < SCAN_SSID_MAX - 1 ? o->ssid_len : SCAN_SSID_MAX - 1;
            memcpy(ssid, o->ssid, n);
            ssid[n] = '\0';

            scan_net_observe(&s_net, o->bssid, o->hidden ? NULL : ssid, o->channel,
                link_band(o->band, o->channel), o->width_mhz, (scan_sec_t)o->sec, (scan_auth_t)o->auth,
                o->phy, o->rssi, 0.25f, now_ms);

        } else if (it->kind == RID_LINK_MSG_ODID) {
            /* Remote ID over Wi-Fi. Extracted on the co-processor because a
             * Beacon has no second consumer for the rest of it -- see the note
             * on rid_link_odid_t. */
            if (rid_allowed) {
                const rid_link_odid_t *o = &it->odid;
                rid_table_ingest(
                    &s_rid, o->addr, (odid_tech_t)o->tech, o->rssi, o->channel, o->data, o->len, now_ms);
                s_rid_seen++;
            }

        } else if (it->kind == RID_LINK_MSG_GATT) {
            /* Not a sighting: a piece of the walk somebody asked for. It rode
             * the same ring to reach this thread, and it goes straight through
             * -- the tables have nothing to do with it. */
            svc_gatt_ingest(&it->gatt);
        }

        s_ring_tail = (s_ring_tail + 1) % OBS_RING;
    }
}
#endif  /* ESP_PLATFORM */

#ifndef ESP_PLATFORM
/* There is no link to lend on the host: the bridge writes a file and this
 * reads it. The screen that borrows still has to build, so the answer is yes
 * and nothing happens. */
bool svc_scan_link_borrow(uint32_t timeout_ms)
{
    (void)timeout_ms;
    return true;
}
bool svc_scan_link_lent(void)
{
    return false;
}
void svc_scan_link_return(void)
{
}
void svc_scan_link_set_holder(const svc_scan_link_holder_t *h)
{
    (void)h;
}
bool svc_scan_link_request(uint8_t op, const void *arg, size_t len)
{
    (void)op;
    (void)arg;
    (void)len;
    return false;                 /* the bridge is asked through a file */
}
void svc_scan_link_send_pending(void)
{
}
#endif

void svc_scan_start(void)
{
    if (s_running) {
        return;
    }
    scan_dev_reset(&s_dev);
    scan_net_reset(&s_net);
    s_last_poll_ms = 0;
    s_source = SCAN_SOURCE_NONE;
    rid_table_reset(&s_rid);
    s_rid_seen = 0;
    s_running = true;
    svc_periph_init();
#ifdef ESP_PLATFORM
    link_start();
#endif
}

void svc_scan_stop(void)
{
    /* Stopping drops what was heard, it does not merely stop hearing more.
     * Maps reads the aircraft table directly, so a stop that only lowered a
     * flag would leave drones on the map after the user switched the receiver
     * off — the one state the toggle exists to prevent. */
    s_running = false;
    scan_dev_reset(&s_dev);
    scan_net_reset(&s_net);
    rid_table_reset(&s_rid);
    s_rid_seen = 0;
    s_source = SCAN_SOURCE_NONE;
#ifdef ESP_PLATFORM
    /* And the radio with it. The toggle means "stop listening", and a
     * co-processor left scanning would be drawing current and hearing things
     * on behalf of a user who switched the receiver off. */
    link_stop();
#endif
}
bool svc_scan_running(void)
{
    return s_running;
}

scan_source_t svc_scan_source(void)
{
    return s_source;
}

void svc_scan_set_active(bool active)
{
    s_active = active;
}
bool svc_scan_active(void)
{
    return s_active;
}

void svc_scan_poll(uint32_t now_ms)
{
    if (!s_running) {
        return;
    }

    /* Once a second, and the unsigned difference makes the millisecond wrap a
     * non-event — the same discipline scan_table uses. */
    if (s_last_poll_ms && (uint32_t)(now_ms - s_last_poll_ms) < 1000) {
        return;
    }
    s_last_poll_ms = now_ms ? now_ms : 1;

#ifndef ESP_PLATFORM
    read_feed(now_ms);
#else
    drain_link(now_ms);
#endif

    scan_dev_age(&s_dev, now_ms, SVC_SCAN_DEV_TTL_MS);
    scan_net_age(&s_net, now_ms, SVC_SCAN_NET_TTL_MS);
    rid_table_expire(&s_rid, now_ms, SVC_SCAN_RID_TTL_MS);
}

const scan_dev_table_t *svc_scan_devices(void)
{
    return &s_dev;
}
const scan_net_table_t *svc_scan_networks(void)
{
    return &s_net;
}

bool svc_scan_take_new_aircraft(char *out, size_t cap)
{
    return rid_table_take_new(&s_rid, out, cap);
}

const rid_table_t *svc_scan_aircraft(void)
{
    return &s_rid;
}

void svc_scan_sort_devices(scan_sort_t how)
{
    scan_dev_sort(&s_dev, how);
}
void svc_scan_sort_networks(scan_sort_t how)
{
    scan_net_sort(&s_net, how);
}
