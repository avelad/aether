/* Aether's co-processor firmware.
 *
 * What it is for, eventually: the Remote ID sniffer -- promiscuous Wi-Fi and
 * BLE capture, the OpenDroneID container located and forwarded to the P4,
 * which decodes it. None of that is here yet.
 *
 * What is here is the part that has to exist before any of it: the link, and
 * the ability to take a new firmware over that link. The order is not
 * arbitrary. The P4 cannot put this chip into download mode -- only EN and
 * WakeUp reach it, and neither is the GPIO9 boot strap -- so after the single
 * manual flash, an over-the-link update is the only way this firmware ever
 * changes. Building the radio first and the update path afterwards would mean
 * every iteration of the radio costs an adapter and two buttons.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "gatt.h"
#include "periph.h"
#include "sta.h"
#include "scan.h"
#include "sdr.h"
#include "wifi.h"
#include "nvs_flash.h"
#include "link.h"
#include "ota.h"

static const char *TAG = "coproc";

/* An RSP is the opcode it answers, then a status byte, then whatever that
 * opcode returns. Packed by hand: both chips are little-endian today and that
 * is exactly the assumption that rots quietly. */
static void reply(uint8_t op, uint8_t status, const void *extra, size_t n)
{
    /* Static: only the main loop replies, and a payload is 1.5 KB now. */
    static uint8_t body[RID_LINK_PAYLOAD_MAX];
    body[0] = op;
    body[1] = status;
    if (n > sizeof body - 2) {
        n = sizeof body - 2;
    }
    if (n) {
        memcpy(body + 2, extra, n);
    }
    link_send(RID_LINK_MSG_RSP, body, n + 2);
}

/* THE MODE IS NOT REMEMBERED HERE.
 *
 * COPROCESSOR §1.1 weighed a strapping pin (there is none), the C6's own
 * NVS (which vanishes under it when it is reflashed independently) and a boot
 * negotiation, and chose the negotiation. So this chip boots with no radio
 * running at all and waits to be told -- the P4 stays the one place a setting
 * lives, as it already is for every other setting.
 *
 * It also means no reboot to change mode, which is only possible because this
 * is one firmware rather than two slots selected by a flag. */
static uint8_t s_mode = RID_LINK_MODE_RID_SCAN;
static bool s_mode_set;

/* Which ears the P4 asked for. Both until it says otherwise, because a P4 that
 * does not send the byte expects both. */
static uint8_t s_want = RID_LINK_RADIO_BLE | RID_LINK_RADIO_WIFI;

/* ---------------------------------------------------- one radio, two ears
 *
 * THEY CANNOT BOTH HEAR. This firmware started the BLE observer and the Wi-Fi
 * capture together and called that "both radios, one mode", on the strength of
 * SCANNERS §8.1 reading them as views of one stream. They are views of
 * one stream. They are not simultaneous: there is a single 2.4 GHz path, and
 * with a BLE scan running the coexistence arbiter hands a promiscuous Wi-Fi
 * receiver nothing whatsoever.
 *
 * Measured on the board, not deduced. With both started: 0 Wi-Fi frames in
 * 25 s. Cancel the BLE scan and the same firmware sees 20 frames a second and
 * finds 21 networks; restart it and the frame counter freezes on the spot.
 * ESP-IDF's own coexistence guide says as much in passing -- with Wi-Fi in
 * IDLE status "RF module is controlled by Bluetooth module", and promiscuous
 * capture is never anything but idle, since it never associates.
 *
 * So the ears take turns. The slices are what each one needs rather than a
 * round number: Wi-Fi has thirteen channels to sweep at 260 ms each, and BLE
 * has to catch a Remote ID broadcast that repeats about once a second. Both
 * tables outlive a turn by a wide margin -- the P4 ages devices out at 30 s
 * and networks at 60 s -- so nothing disappears from a screen between turns.
 */
#define SLICE_BLE_MS  6000
#define SLICE_WIFI_MS 4000

static bool s_ble_turn = true;
static uint32_t s_turn_at;

static void radios_tick(uint32_t t)
{
    /* A GATT WALK HOLDS THE WHOLE RADIO. It is the one thing here that
     * transmits, it cannot share, and handing the band to a sniffer in the
     * middle of it would drop the connection -- so the rotation stops and
     * resumes by itself when the walk ends. The observer hears nothing
     * meanwhile, which is why a walk only happens because a person asked. */
    if (gatt_busy()) {
        return;
    }

    /* THE MANAGEMENT PERIPHERAL KEEPS THE RADIO ON BLE, for the same reason:
     * a Wi-Fi turn would starve its connection events and drop the person's
     * transfer. The BLE ear keeps listening beside it. */
    if (periph_busy()) {
        if (wifi_sniff_running()) {
            wifi_sniff_listen(false);
        }
        if (sniff_running()) {
            sniff_listen(true);
        }
        return;
    }

    const bool ble = sniff_running();
    const bool wifi = wifi_sniff_running();
    if (!ble && !wifi) {
        return;
    }

    /* ONE EAR IN SERVICE GETS THE WHOLE RADIO. Sharing it with nobody is the
     * point of the P4 telling us which ears it wants: a device with only
     * Bluetooth switched on should not spend four seconds in ten listening to
     * a band nothing will read. */
    if (!ble || !wifi) {
        if (ble) {
            sniff_listen(true);
        }
        if (wifi) {
            wifi_sniff_listen(true);
        }
        return;
    }

    const uint32_t span = s_ble_turn ? SLICE_BLE_MS : SLICE_WIFI_MS;
    if ((uint32_t)(t - s_turn_at) < span) {
        return;
    }
    s_turn_at = t;
    s_ble_turn = !s_ble_turn;

    /* Hand over in this order: the ear losing the radio releases it before the
     * other asks, so neither is ever waiting on a scan that has not stopped. */
    if (s_ble_turn) {
        wifi_sniff_listen(false);
        sniff_listen(true);
    } else {
        sniff_listen(false);
        wifi_sniff_listen(true);
    }
}

static void set_mode(uint8_t mode, uint8_t want)
{
    if (s_mode_set && mode == s_mode && want == s_want) {
        return;
    }
    s_want = want;
    link_mark(LINK_REG_STAGE, LINK_STAGE_MODE_SET);

    /* LEAVING THE CAPTURE FIRST. Its Wi-Fi driver is not the sniffer's or the
     * station's, and either of them initialising over it fails. */
    if (mode != RID_LINK_MODE_SDR) {
        sdr_stop();
    }
    /* THE BANK'S SPARE 48 KiB go to the heap before anything else starts,
     * unless this is the long capture (sdr.c). */
    const bool long_sdr = mode == RID_LINK_MODE_SDR && (want & RID_LINK_SDR_MODE_LONG) != 0;
    if (!long_sdr) {
        sdr_give_back();
    }

    switch (mode) {
    case RID_LINK_MODE_RID_SCAN:
        /* The station first, if it was up. esp_wifi cannot be re-initialised
         * under a running association, and leaving one connected while the
         * sniffer hops channels is a radio being asked for two things at once. */
        sta_stop();
        /* BOTH EARS, ONE MODE -- BY TURNS. SCANNERS §8.1 has Remote ID,
         * the BLE scanner and the Wi-Fi survey as views on one stream rather
         * than modes competing for the chip, and that is right about the
         * stream and wrong about the clock: §8.1c measured that they cannot
         * listen at the same instant. So this mode puts both ears in service
         * and radios_tick() hands the radio between them.
         *
         * Only the ears the P4 asked for. An unwanted one is stopped rather
         * than left in the rotation costing the other four seconds in ten.
         *
         * NEITHER EAR CANCELS THE OTHER. A `return` when BLE fails to start
         * would leave the Wi-Fi half off AND the mode unrecorded, making the
         * next MODE_SET for the same mode a no-op. Half an ear is better than
         * none, and STATUS says which half. */
        if (want & RID_LINK_RADIO_BLE) {
            if (!sniff_start()) {
                ESP_LOGE(TAG, "the BLE radio would not start");
            }
        } else {
            sniff_stop();
        }
        if (want & RID_LINK_RADIO_WIFI) {
            if (!wifi_sniff_start()) {
                ESP_LOGE(TAG, "the Wi-Fi radio would not start");
            }
        } else {
            wifi_sniff_stop();
        }
        /* BLE first, and the clock from here: whichever ears came up, the turn
         * that has just begun is a whole one. */
        s_ble_turn = true;
        s_turn_at = (uint32_t)(esp_timer_get_time() / 1000);
        if (sniff_running() && wifi_sniff_running()) {
            wifi_sniff_listen(false);
        }
        break;
    case RID_LINK_MODE_QUIET:
        /* ASKED FOR, not a failure. This is what the P4 sends before pushing a
         * new image: a sniffer at work fills the send queue with observations
         * and log lines, and the replies the transfer needs then cannot get
         * out.
         *
         * BOTH radios: this stopped only BLE, so the quiesce left the Wi-Fi
         * capture running and still filling the queue -- the very thing the
         * quiesce exists to prevent. */
        sta_stop();
        sniff_stop();
        wifi_sniff_stop();
        ESP_LOGI(TAG, "quiet: both radios stopped");
        break;
    case RID_LINK_MODE_SDR:
        /* NOT A MODE WHERE IT CANNOT BE DONE. The P4 reads the mode back from
         * STATUS, so a chip without the capture answers with the mode it
         * stayed in and the P4 says so on the screen. */
        if (!sdr_supported() || !sdr_start(long_sdr)) {
            ESP_LOGW(TAG, "no baseband capture on this chip");
            return;
        }
        break;
    case RID_LINK_MODE_WIFI_STA:
        /* THE WI-FI EAR GOES, THE BLE EAR STAYS IF IT WAS ASKED FOR.
         *
         * Promiscuous capture and association cannot share the Wi-Fi MAC: the
         * survey hops channels and the association needs to stay on one, so
         * the Wi-Fi sniffer stops here and there is no way around that.
         *
         * BLE is a different story. It is one radio, but not one job:
         * CONFIG_ESP_COEX_SW_COEXIST_ENABLE puts a scheduler between the two
         * stacks and they take the antenna in turns, which is exactly what
         * radios_tick() already does by hand for the two sniffers -- only in
         * hardware, per-slot, and without either side knowing. So a station
         * and a BLE observer run together, and the P4 says in `want` whether
         * it wants the second one.
         *
         * Associating is NOT part of switching mode. This prepares the radio;
         * a network arrives later as RID_LINK_REQ_STA_CONNECT, because the
         * mode and the network are two decisions and the second one can fail
         * without undoing the first. */
        wifi_sniff_stop();
        if (want & RID_LINK_RADIO_BLE) {
            if (!sniff_start()) {
                ESP_LOGE(TAG, "the BLE radio would not start");
            }
        } else {
            sniff_stop();
        }
        /* The turn clock, so radios_tick() hands the whole radio to whichever
         * ear is in service instead of resuming a rotation with one side gone. */
        s_ble_turn = true;
        s_turn_at = (uint32_t)(esp_timer_get_time() / 1000);
        if (!sta_start()) {
            ESP_LOGE(TAG, "the station would not start");
        }
        break;
    default:
        ESP_LOGW(TAG, "mode %u is not a mode", mode);
        return;
    }
    s_mode = mode;
    s_mode_set = true;
}

static void send_status(void)
{
    rid_link_status_t st = {
#if CONFIG_IDF_TARGET_ESP32C5
        .chip = RID_LINK_CHIP_C5,
#else
        .chip = RID_LINK_CHIP_C6,
#endif
        .mode = s_mode_set ? s_mode : (uint8_t)RID_LINK_MODE_RID_SCAN,
#if CONFIG_IDF_TARGET_ESP32C5
        .bands = RID_LINK_BAND_2G4 | RID_LINK_BAND_5G,
#else
        .bands = RID_LINK_BAND_2G4,
#endif
        .uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
        .per_radio = true,
        .features = sdr_supported() ? RID_LINK_FEAT_SDR | RID_LINK_FEAT_SDR_LONG : 0,
    };

    /* BOTH RADIOS, SEPARATELY. This sent the BLE observer's counters alone
     * while the fields were called `heard` and `dropped`, and there is no
     * reading of one pair of numbers that says whether the Wi-Fi half is
     * hearing anything -- BLE's own drop rate in a busy street looks exactly
     * like a Wi-Fi capture forwarding nothing. That is not a cosmetic gap: it
     * is what let a Wi-Fi bring-up be called measured on the strength of
     * numbers no Wi-Fi frame had ever touched. */
    if (sniff_running()) {
        st.radios |= RID_LINK_RADIO_BLE;
    }
    if (wifi_sniff_running()) {
        st.radios |= RID_LINK_RADIO_WIFI;
    }
    sniff_counters(&st.ble_heard, &st.ble_dropped);
    wifi_sniff_counters(&st.wifi_heard, &st.wifi_dropped, &st.wifi_frames);

    uint8_t out[RID_LINK_STATUS_MAX];
    const size_t n = rid_link_status_encode(&st, out, sizeof out);
    if (n) {
        link_send_queued(RID_LINK_MSG_STATUS, out, n);
    }
}

/* What runs here, and from which slot. */
static void req_version(uint8_t op)
{
    /* The slot matters as much as the version. Two builds of the same
     * commit report the same string, so the partition is what tells you
     * whether an update actually took -- and, after one, whether the
     * co-processor kept the new image or its bootloader rolled back. */
    const esp_app_desc_t *me = esp_app_get_description();
    const esp_partition_t *run = esp_ota_get_running_partition();
    char out[48];
    const int n = snprintf(out, sizeof out, "%s@%s", me->version, run ? run->label : "?");
    reply(op, RID_LINK_ST_OK, out, (size_t)(n > 0 ? n : 0));
}

/* An update of size(4, little-endian) bytes. */
static void req_ota_begin(uint8_t op, const uint8_t *arg, size_t arglen)
{
    if (arglen != 4) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    /* THE RADIOS STOP FOR AN UPDATE. A sniffer at work fills the send queue
     * with observations and log lines, and the replies this transfer needs
     * then cannot get out -- an update that fails because the thing being
     * updated was busy being useful. Listening resumes when the P4 sets the
     * mode again, which it does after every update. */
    sdr_stop();
    sniff_stop();
    wifi_sniff_stop();
    const uint32_t total =
        (uint32_t)arg[0] | ((uint32_t)arg[1] << 8) | ((uint32_t)arg[2] << 16) | ((uint32_t)arg[3] << 24);
    reply(op, ota_begin(total), NULL, 0);
}

/* A walk of one device. */
static void req_gatt_connect(uint8_t op, const uint8_t *arg, size_t arglen)
{
    if (arglen != 8 || sdr_running()) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    reply(op, gatt_connect(arg[0], arg[1], arg + 2) ? RID_LINK_ST_OK : RID_LINK_ST_FAILED, NULL, 0);
}

/* One of its characteristics, live: a sequence number and the UUID. */
static void req_gatt_live(uint8_t op, const uint8_t *arg, size_t arglen)
{
    if (arglen < 2 || sdr_running()) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    /* The UUID arrives without a terminator -- the frame's length is what
     * says how long it is -- so it gets one here rather than being trusted
     * to have brought its own. */
    char uuid[40];
    size_t n = arglen - 1;
    if (n >= sizeof uuid) {
        n = sizeof uuid - 1;
    }
    memcpy(uuid, arg + 1, n);
    uuid[n] = '\0';
    reply(op, gatt_live(arg[0], uuid) ? RID_LINK_ST_OK : RID_LINK_ST_FAILED, NULL, 0);
}

/* Joins the network the P4 chose. */
static void req_sta_connect(uint8_t op, const uint8_t *arg, size_t arglen)
{
    if (s_mode != RID_LINK_MODE_WIFI_STA || !sta_running()) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    /* ssid_len(1) + ssid + pass_len(1) + pass, and for Enterprise an
     * identity and a username after them -- RID_LINK_REQ_STA_CONNECT.
     * The decoder refuses a tail that does not add up rather than reading
     * it as a personal join, which would offer the EAP password to a PSK
     * network as its key. */
    rid_link_sta_join_t j;
    if (!rid_link_sta_join_decode(arg, arglen, &j)) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    reply(op,
        sta_connect(j.ssid, j.ssid_len, j.pass, j.pass_len, j.ident, j.ident_len, j.user, j.user_len)
            ? RID_LINK_ST_OK
            : RID_LINK_ST_FAILED,
        NULL, 0);
}

/* A flood of filler for ms(2, big-endian). */
static void req_link_test(uint8_t op, const uint8_t *arg, size_t arglen)
{
    if (arglen != 2) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    uint32_t ms = (uint32_t)arg[0] << 8 | arg[1];
    if (ms > 5000) {
        ms = 5000;   /* the task watchdog is five seconds */
    }
    /* ANSWERED BEFORE IT STARTS, because the flood is what the caller is
     * timing and a reply that arrived after it would be part of the
     * measurement. The P4 starts its clock when this lands. */
    reply(op, RID_LINK_ST_OK, NULL, 0);
    const uint32_t sent = link_flood(ms);
    ESP_LOGI(TAG, "link test: %u frames in %u ms", (unsigned)sent, (unsigned)ms);
}

/* The management peripheral. */
static void req_periph_start(uint8_t op, const uint8_t *arg, size_t arglen)
{
    if (sdr_running()) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    /* timeout(2, little-endian) + name */
    char name[RID_LINK_PERIPH_NAME_MAX + 1] = "";
    uint16_t timeout_s = 300;
    if (arglen >= 2) {
        timeout_s = (uint16_t)(arg[0] | arg[1] << 8);
        const size_t n = arglen - 2 > RID_LINK_PERIPH_NAME_MAX ? RID_LINK_PERIPH_NAME_MAX : arglen - 2;
        memcpy(name, arg + 2, n);
    }
    reply(op, periph_start(name[0] ? name : "Aether", timeout_s) ? RID_LINK_ST_OK : RID_LINK_ST_FAILED, NULL,
        0);
}

/* A baseband capture. */
static void req_sdr_capture(uint8_t op, const uint8_t *arg, size_t arglen)
{
    rid_link_sdr_req_t req;
    rid_link_sdr_cap_t cap = {0};
    if (!sdr_running() || !rid_link_sdr_req_decode(arg, arglen, &req)) {
        reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
        return;
    }
    const uint8_t st = sdr_capture(&req, &cap);
    uint8_t out[RID_LINK_SDR_CAP_LEN];
    reply(op, st, out, rid_link_sdr_cap_encode(&cap, out, sizeof out));
}

/* Part of what it captured: two 16-bit numbers, little-endian. */
static void req_sdr_read(uint8_t op, const uint8_t *arg, size_t arglen)
{
    static uint8_t out[RID_LINK_BODY_MAX - 2];
    const size_t n = arglen == 4 ? sdr_read((uint16_t)(arg[0] | arg[1] << 8),
                                       (uint16_t)(arg[2] | arg[3] << 8), out, sizeof out)
                                 : 0;
    reply(op, n ? RID_LINK_ST_OK : RID_LINK_ST_BAD_STATE, out, n);
}

static void handle_request(const uint8_t *body, size_t len)
{
    if (len < 1) {
        return;
    }
    const uint8_t op = body[0];
    const uint8_t *arg = body + 1;
    const size_t arglen = len - 1;

    switch (op) {
    case RID_LINK_REQ_VERSION:
        req_version(op);
        break;

    /* WHICH IMAGE, EXACTLY. The version above is a git describe, so every build
     * of one dirty tree answers the same thing -- and the P4's automatic update
     * compares what it carries against what is running here, a comparison that
     * has to be able to see a rebuild. This is the SHA-256 of the ELF this
     * image was linked from, which the build writes into esp_app_desc_t: the
     * P4 reads the same field out of the image it carries, so the two sides
     * compare the same 32 bytes without either computing anything. */
    case RID_LINK_REQ_APP_SHA: {
        const esp_app_desc_t *d = esp_app_get_description();
        reply(op, RID_LINK_ST_OK, d->app_elf_sha256, sizeof d->app_elf_sha256);
        break;
    }
    case RID_LINK_REQ_LOG_TAIL: {
        char tail[RID_LINK_BODY_MAX - 2];
        const size_t n = link_log_tail(tail, sizeof tail);
        reply(op, RID_LINK_ST_OK, tail, n);
        break;
    }
    case RID_LINK_REQ_OTA_BEGIN:
        req_ota_begin(op, arg, arglen);
        break;
    case RID_LINK_REQ_OTA_DATA: {
        const ota_status_t st = ota_write(arg, arglen);
        /* Only failures are answered. Acknowledging every chunk would halve
         * the throughput of an update that already crawls, and the hash at
         * the end catches anything lost in silence. */
        if (st != RID_LINK_ST_OK) {
            reply(op, st, NULL, 0);
        }
        break;
    }
    /* --- GATT: one device, because a person asked ---------------------
     *
     * The reply says only whether the walk STARTED. What it finds arrives as
     * RID_LINK_MSG_GATT records, over the seconds that follow -- see gatt.c
     * for why a walk cannot be a request/response at all. */
    case RID_LINK_REQ_GATT_CONNECT:
        req_gatt_connect(op, arg, arglen);
        break;
    case RID_LINK_REQ_GATT_LIVE:
        req_gatt_live(op, arg, arglen);
        break;
    case RID_LINK_REQ_GATT_CANCEL:
        gatt_cancel(arglen >= 1 ? arg[0] : 0);
        reply(op, RID_LINK_ST_OK, NULL, 0);
        break;

    /* --- the station: one network, chosen by the P4 --------------------
     *
     * Both are refused outside WIFI_STA. A request that quietly switched
     * mode would change what this chip is listening to without anybody
     * deciding to, and the decision belongs to whoever is at the screen. */
    case RID_LINK_REQ_STA_CONNECT:
        req_sta_connect(op, arg, arglen);
        break;
    case RID_LINK_REQ_STA_DISCONNECT:
        sta_disconnect();
        reply(op, RID_LINK_ST_OK, NULL, 0);
        break;

    case RID_LINK_REQ_STA_SCAN:
        reply(op, sta_scan() ? RID_LINK_ST_OK : RID_LINK_ST_FAILED, NULL, 0);
        break;

    case RID_LINK_REQ_STA_STATUS:
        reply(op, RID_LINK_ST_OK, NULL, 0);
        sta_report();          /* the answer proper, as a MSG_STA */
        break;

    case RID_LINK_REQ_LINK_TEST:
        req_link_test(op, arg, arglen);
        break;

    case RID_LINK_REQ_OTA_END:
        if (arglen != 32) {
            reply(op, RID_LINK_ST_BAD_STATE, NULL, 0);
            break;
        }
        reply(op, ota_end(arg), NULL, 0);
        /* On success the next boot runs the new image, and it has to confirm
         * itself or the bootloader puts this one back. */
        break;

    case RID_LINK_REQ_PERIPH_START:
        req_periph_start(op, arg, arglen);
        break;

    case RID_LINK_REQ_PERIPH_STOP:
        periph_stop();
        reply(op, RID_LINK_ST_OK, NULL, 0);
        break;

    case RID_LINK_REQ_BOND_LIST: {
        uint8_t out[1 + 7 * RID_LINK_BOND_MAX];
        const size_t n = periph_bonds(out, sizeof out);
        reply(op, n ? RID_LINK_ST_OK : RID_LINK_ST_FAILED, out, n);
        break;
    }

    case RID_LINK_REQ_BOND_FORGET:
        reply(op, periph_forget(arglen >= 7 ? arg : NULL) ? RID_LINK_ST_OK : RID_LINK_ST_FAILED, NULL, 0);
        break;

    /* --- baseband capture: RID_LINK_MODE_SDR only ----------------------- */
    case RID_LINK_REQ_SDR_CAPTURE:
        req_sdr_capture(op, arg, arglen);
        break;
    case RID_LINK_REQ_SDR_READ:
        req_sdr_read(op, arg, arglen);
        break;

    default:
        ESP_LOGW(TAG, "unknown request 0x%02x", op);
        break;
    }
}

void app_main(void)
{
    esp_err_t rc = nvs_flash_init();
    if (rc == ESP_ERR_NVS_NO_FREE_PAGES || rc == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const esp_app_desc_t *me = esp_app_get_description();
    ESP_LOGI(TAG, "Aether co-processor %s (%s)", me->version, me->date);

    /* Before the link, so a frame that arrives in the first millisecond has
     * somewhere to go. sta_tx() refuses while the station is down, which is
     * every millisecond until the P4 asks for WIFI_STA. */
    link_set_eth_sink(sta_tx);

    if (!link_init()) {
        /* No link means no way in and no way out. Say so and stop, rather
         * than run a radio nobody can talk to or update. */
        ESP_LOGE(TAG, "the link would not start");
        return;
    }

    /* Say what is running the moment the wire is up, so the P4 never has to
     * ask to find out whether an update took.
     *
     * QUEUED, NOT TRANSMITTED. sdio_slave_transmit() blocks until the host
     * takes the packet, and a greeting is exactly the frame the host may not
     * be waiting for -- which held this loop before it reached its first
     * request, and made a working link look like a co-processor that never
     * answers. If nobody ever collects it, the queue drops it and nothing
     * else is affected. */
    link_mark(LINK_REG_STAGE, LINK_STAGE_GREETED);
    link_send_queued(RID_LINK_MSG_STATUS, me->version, strnlen(me->version, 31));

    /* THE LINK WORKING IS THE PROOF. Only now is the running image confirmed:
     * it booted, it reached its main loop, and it can be spoken to -- which is
     * the whole of what a rollback protects against. Confirming at the top of
     * app_main would cancel the rollback for an image that had done nothing.  */
    ota_confirm_running_image();

    /* Only now: before the link is up there is nowhere to send a line, and a
     * log hook that drops everything is worse than the console it replaced. */
    link_log_to_host(true);
    ESP_LOGW(TAG, "log now goes to the host");
    link_mark(LINK_REG_STAGE, LINK_STAGE_LOOPING);

    static uint8_t body[RID_LINK_PAYLOAD_MAX];
    uint32_t last_status = 0;
    for (;;) {
        uint8_t type;
        const int n = link_recv(&type, body, sizeof body, 1000);

        /* The timeout is the heartbeat. STATUS carries the mode, the counters
         * and -- the reason it is not optional -- how much the dedupe threw
         * away, which is the only thing that tells a quiet street from a
         * filter that has swallowed everything. */
        const uint32_t t = (uint32_t)(esp_timer_get_time() / 1000);
        if ((uint32_t)(t - last_status) >= 1000) {
            last_status = t;
            send_status();
        }
        radios_tick(t);
        /* The only clock a walk has. Every other step of one is a callback
         * from NimBLE; a device that accepts a connection and then says
         * nothing produces no callback at all, and would hold the radio for
         * good. */
        gatt_tick(t);
        periph_tick(t);

        if (n < 0) {
            continue;
        }
        link_mark(LINK_REG_STAGE, LINK_STAGE_GOT_FRAME);

        switch (type) {
        case RID_LINK_MSG_PING:
            link_send(RID_LINK_MSG_PING, NULL, 0);
            break;
        case RID_LINK_MSG_MODE_GET:
            send_status();
            break;
        case RID_LINK_MSG_MODE_SET:
            /* The second byte is the ears the P4 wants. A P4 that does not
             * send one gets both, which is what this firmware did before the
             * byte existed. */
            if (n >= 1) {
                set_mode(body[0], n >= 2 ? body[1] : (uint8_t)(RID_LINK_RADIO_BLE | RID_LINK_RADIO_WIFI));
            }
            send_status();
            break;
        case RID_LINK_MSG_PERIPH_DATA:
            periph_tx(body, (size_t)n);
            break;
        case RID_LINK_MSG_REQ:
            handle_request(body, (size_t)n);
            link_mark(LINK_REG_STAGE, LINK_STAGE_REPLIED);
            break;
        default:
            ESP_LOGW(TAG, "unhandled message 0x%02x", type);
            break;
        }
    }
}
