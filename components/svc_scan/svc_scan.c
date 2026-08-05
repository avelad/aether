#include "svc_scan.h"

#include "odid_container.h"
#include "rid_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static scan_dev_table_t s_dev;
static scan_net_table_t s_net;
static bool     s_running;
static bool     s_active;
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
    if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
    if (c >= 'a' && c <= 'f') return (uint8_t)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (uint8_t)(c - 'A' + 10);
    return 0xff;
}

/* "aabbccddeeff" or "aa:bb:cc:dd:ee:ff" into six bytes. False on anything
 * else: the feed is a file on disk, so a half-written or hand-edited line must
 * not be allowed to become a device. */
static bool parse_addr(const char *s, uint8_t out[6])
{
    int n = 0;
    while (*s && n < 6) {
        if (*s == ':' || *s == '-') { s++; continue; }
        uint8_t hi = hexval(s[0]);
        if (hi == 0xff || !s[1]) return false;
        uint8_t lo = hexval(s[1]);
        if (lo == 0xff) return false;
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
        if (hi == 0xff || lo == 0xff) break;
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
        if (!p) return false;
        p++;
    }
    const char *end = strchr(p, '\t');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    while (len && (p[len - 1] == '\n' || p[len - 1] == '\r')) len--;
    if (len >= cap) len = cap - 1;
    memcpy(buf, p, len);
    buf[len] = '\0';
    return true;
}

static void read_feed(uint32_t now_ms)
{
    const char *path = getenv("AETHER_SCAN_FEED");
    FILE *f = fopen(path ? path : FEED_DEFAULT, "r");
    if (!f) { s_source = SCAN_SOURCE_NONE; return; }

    char line[640], fld[256];
    bool limited = false;

    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;

        /* 'X' lines used to carry a count of networks in the other band, for a
         * "N on 5 GHz, not shown" note. The note is gone — the app names the
         * bands it actually sees rather than asserting what the hardware can
         * hear — so the line is ignored. */

        if (line[0] == 'W') {
            uint8_t bssid[6];
            if (!field(line, 1, fld, sizeof fld)) continue;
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
            if (field(line, 2, fld, sizeof fld)) rssi = atoi(fld);
            if (field(line, 3, fld, sizeof fld)) ch   = atoi(fld);
            if (field(line, 4, fld, sizeof fld)) sec  = atoi(fld);
            if (field(line, 5, fld, sizeof fld)) auth = atoi(fld);
            if (field(line, 6, fld, sizeof fld)) phy  = atoi(fld);
            /* The SSID is always LAST, so the field count says which format
             * this line is and nothing has to be guessed from its contents —
             * an SSID of "80" would have fooled any sniffing at the values.
             *
             *   8 fields  … phy, ssid                  (before bands)
             *   9 fields  … phy, band, ssid            (bands, no width)
             *  10 fields  … phy, band, width, ssid     (now)
             */
            int nf = 0;
            while (field(line, nf, fld, sizeof fld)) nf++;
            if (nf >= 10) {
                if (field(line, 7, fld, sizeof fld)) band  = atoi(fld);
                if (field(line, 8, fld, sizeof fld)) width = atoi(fld);
                field(line, 9, ssid, sizeof ssid);
            } else if (nf == 9) {
                if (field(line, 7, fld, sizeof fld)) band = atoi(fld);
                field(line, 8, ssid, sizeof ssid);
            } else {
                field(line, 7, ssid, sizeof ssid);
            }

            if (auth < 0 || auth >= SCAN_AUTH_COUNT) auth = SCAN_AUTH_OPEN;
            if (sec < 0 || sec > SCAN_SEC_BELOW) sec = SCAN_SEC_NONE;
            /* Was `ch > 14`, which threw away every 5 GHz network before it
             * reached the table. The app draws one band at a time now, so the
             * only channels refused are the ones no band uses. */
            if (ch < 1 || ch > 233) continue;
            if (band < 0 || band > SCAN_BAND_6G) band = SCAN_BAND_UNKNOWN;
            if (width != 20 && width != 40 && width != 80 && width != 160) width = 0;

            scan_net_observe(&s_net, bssid, ssid[0] ? ssid : NULL, (uint8_t)ch,
                             (scan_band_t)band, (uint16_t)width,
                             (scan_sec_t)sec, (scan_auth_t)auth, (uint8_t)phy,
                             (int8_t)rssi, 0.25f, now_ms);
            continue;
        }

        if (line[0] == 'B') {
            uint8_t addr[6];
            if (!field(line, 1, fld, sizeof fld) || !parse_addr(fld, addr)) continue;
            int rssi = 0, conn = 0;
            if (field(line, 2, fld, sizeof fld)) rssi = atoi(fld);
            if (field(line, 3, fld, sizeof fld)) conn = atoi(fld);

            uint8_t raw[BLE_ADV_EXT_MAX];
            size_t len = 0;
            if (field(line, 4, fld, sizeof fld)) len = parse_hex_blob(fld, raw, sizeof raw);

            /* An aircraft broadcasting Remote ID is not a gadget in a list. It
             * goes to the aircraft table and NOWHERE ELSE: leaving it in the
             * device list would put a drone among somebody's earbuds, with a
             * distance estimate that means nothing for something 60 m up. */
            size_t odid_len = 0;
            const uint8_t *odid = odid_from_ble_ad(raw, len, &odid_len);
            if (odid) {
                rid_table_ingest(&s_rid, addr, ODID_TECH_BLE_LEGACY,
                                 (int8_t)rssi, 0, odid, odid_len, now_ms);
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
            scan_dev_observe(&s_dev, addr, SCAN_ADDR_OPAQUE, (int8_t)rssi,
                             conn != 0, &adv, 0.25f, now_ms);
            continue;
        }
    }
    fclose(f);

    s_source = limited ? SCAN_SOURCE_BRIDGE_LIMITED : SCAN_SOURCE_BRIDGE;
}
#endif /* !ESP_PLATFORM */

/* ------------------------------------------------------------------- API */

void svc_scan_start(void)
{
    if (s_running) return;
    scan_dev_reset(&s_dev);
    scan_net_reset(&s_net);
    s_last_poll_ms = 0;
    s_source = SCAN_SOURCE_NONE;
    rid_table_reset(&s_rid);
    s_rid_seen = 0;
    s_running = true;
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
}
bool svc_scan_running(void) { return s_running; }

scan_source_t svc_scan_source(void) { return s_source; }

void svc_scan_set_active(bool active) { s_active = active; }
bool svc_scan_active(void) { return s_active; }

void svc_scan_poll(uint32_t now_ms)
{
    if (!s_running) return;

    /* Once a second, and the unsigned difference makes the millisecond wrap a
     * non-event — the same discipline scan_table uses. */
    if (s_last_poll_ms && (uint32_t)(now_ms - s_last_poll_ms) < 1000) return;
    s_last_poll_ms = now_ms ? now_ms : 1;

#ifndef ESP_PLATFORM
    read_feed(now_ms);
#else
    /* The C6 link lands here. Until it does the board has no source at all, and
     * the apps say exactly that rather than showing anything invented. */
    s_source = SCAN_SOURCE_NONE;
#endif

    scan_dev_age(&s_dev, now_ms, SVC_SCAN_DEV_TTL_MS);
    scan_net_age(&s_net, now_ms, SVC_SCAN_NET_TTL_MS);
    rid_table_expire(&s_rid, now_ms, SVC_SCAN_RID_TTL_MS);
}

const scan_dev_table_t *svc_scan_devices(void)  { return &s_dev; }
const scan_net_table_t *svc_scan_networks(void) { return &s_net; }

bool svc_scan_take_new_aircraft(char *out, size_t cap)
{
    return rid_table_take_new(&s_rid, out, cap);
}

const rid_table_t *svc_scan_aircraft(void) { return &s_rid; }

void svc_scan_sort_devices(scan_sort_t how)  { scan_dev_sort(&s_dev, how); }
void svc_scan_sort_networks(scan_sort_t how) { scan_net_sort(&s_net, how); }
