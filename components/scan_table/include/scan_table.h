/*
 * scan_table — what is out there right now, and what stopped being there.
 *
 * Pure C: no LVGL, no ESP-IDF, no radio, no clock of its own. The caller passes
 * the current instant in, exactly as alarm_sched does, so the whole thing is
 * host-tested.
 *
 * Two tables with the same shape and different payloads: BLE devices keyed by
 * address, Wi-Fi networks keyed by BSSID. `svc_scan` owns both and app_ble,
 * app_wifi and Settings' network picker read them (SCANNERS §10.5).
 *
 * The three jobs that look trivial and are not:
 *
 *   - DEDUPLICATION. A device advertising every 100 ms produces 600 reports a
 *     minute. The table holds one row per address and folds every sighting into
 *     it, smoothing RSSI through scan_metrics rather than showing the latest
 *     jittery sample.
 *
 *   - AGEING. Something seen once and never again must leave, or the list only
 *     ever grows and "42 devices nearby" becomes a lie about the last hour.
 *
 *   - ORDER THAT DOES NOT JITTER. Sorting is what the user actually operates,
 *     and an unstable sort makes a list unusable: two devices at the same
 *     smoothed RSSI would swap places on every refresh. Every sort here is
 *     stable, and ties break on first-seen so rows stay put.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ble_adv.h"
#include "scan_metrics.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A busy café is 40-60 advertisers; 2.4 GHz rarely shows more than 30 APs. Both
 * tables are fixed-size because a scanner must not let the air decide how much
 * memory it allocates. */
#define SCAN_DEV_MAX   64
#define SCAN_NET_MAX   32

/* Samples kept per network for the signal-over-time graph. At one sweep every
 * two seconds this is two minutes of history. */
#define SCAN_HIST_LEN  60

/* How the caller wants the list ordered. */
typedef enum {
    SCAN_SORT_SIGNAL = 0,   /* strongest first — the default */
    SCAN_SORT_NAME,         /* A-Z; unnamed entries always last, never mixed in */
    SCAN_SORT_LAST_SEEN,    /* most recent first */
    SCAN_SORT_CHANNEL,      /* networks only: ascending, then by signal */
} scan_sort_t;

/* Address types, mirroring the BLE spec. The distinction matters far beyond
 * display: a device using a resolvable random address becomes a different row
 * every rotation, which is exactly what defeats both tracker detection and the
 * GATT identity cache (SCANNERS §11.9.5). */
typedef enum {
    SCAN_ADDR_PUBLIC = 0,
    SCAN_ADDR_RANDOM_STATIC,
    SCAN_ADDR_RANDOM_RESOLVABLE,
    SCAN_ADDR_RANDOM_NONRESOLVABLE,
    /* Not an address at all: a stable identity handed over by a host OS that
     * refuses to disclose the real one. macOS is the case in point —
     * CoreBluetooth gives a per-host UUID and never a BD_ADDR. The UI must show
     * it as an identifier, because calling it an address would be a claim about
     * the device that nothing supports. */
    SCAN_ADDR_OPAQUE,
} scan_addr_type_t;

/* Wi-Fi security, mirroring esp_wifi's wifi_auth_mode_t so no translation table
 * sits between the driver and this code. The full range the user asked to
 * distinguish is here: open, WEP, every WPA generation, and the enterprise and
 * OWE variants. */
typedef enum {
    SCAN_AUTH_OPEN = 0,
    SCAN_AUTH_WEP,
    SCAN_AUTH_WPA_PSK,
    SCAN_AUTH_WPA2_PSK,
    SCAN_AUTH_WPA_WPA2_PSK,
    SCAN_AUTH_ENTERPRISE,
    SCAN_AUTH_WPA3_PSK,
    SCAN_AUTH_WPA2_WPA3_PSK,
    SCAN_AUTH_WAPI_PSK,
    SCAN_AUTH_OWE,
    SCAN_AUTH_WPA3_ENT_192,
    SCAN_AUTH_COUNT,
} scan_auth_t;

/* PHY capability bits, as reported per AP. */
#define SCAN_PHY_11B  (1u << 0)
#define SCAN_PHY_11G  (1u << 1)
#define SCAN_PHY_11N  (1u << 2)
#define SCAN_PHY_11AX (1u << 3)

/* ------------------------------------------------------------ BLE devices */

typedef struct {
    uint8_t   addr[6];
    uint8_t   addr_type;          /* scan_addr_type_t */
    bool      connectable;        /* from the report type, not the payload */

    char      name[BLE_ADV_NAME_MAX];
    bool      has_name;
    ble_kind_t kind;

    /* The Bluetooth SIG company from the manufacturer data, and whether there
     * was any.
     *
     * ble_adv parsed this all along and the table dropped it, so nothing
     * downstream could name a vendor — the SIG lookup had nothing to look up.
     * The decoded company ID and a bounded copy of the latest advertisement
     * are owned here; parser payload pointers do not outlive the parse. */
    uint16_t  company;
    bool      has_company;

    scan_ema_t rssi;              /* smoothed; .value is what the UI shows */
    int8_t    rssi_last;          /* the most recent raw sample */

    bool      has_tx_ref;         /* the beacon told us its reference power */
    int8_t    tx_ref;

    /* --- what it actually broadcast, decoded -----------------------------
     *
     * ble_adv decoded all of this and the table dropped it, so the detail
     * screens had a classification and nothing to show under it: an iBeacon
     * row that could not name its UUID, an Eddystone-URL beacon that could not
     * show the URL.
     *
     * NOT A UNION, and that is the whole design decision here. A union saves
     * ~76 bytes a device and would be wrong: an Eddystone beacon ROTATES its
     * frame types — UID, then URL, then TLM, from one address — so last-wins
     * storage means the URL is present only in the fraction of a second before
     * the next TLM frame overwrites it. Separate slots let one beacon
     * accumulate everything it has said. At 64 devices the whole cost is about
     * 5 KB, which is the right trade for a field that is otherwise absent half
     * the time and present the other half with nothing to explain the
     * difference.
     *
     * Each has its own has_* for the same reason as ble_adv_t's: a beacon
     * really can report 0 % battery, and "absent" must not read as "zero". */
    bool      has_ibeacon;
    uint8_t   ibeacon_uuid[16];
    uint16_t  ibeacon_major;
    uint16_t  ibeacon_minor;

    bool      has_url;
    char      url[BLE_ADV_URL_MAX];

    bool      has_tlm;
    uint16_t  tlm_batt_mv;
    bool      tlm_has_temp;
    float     tlm_temp_c;
    uint32_t  tlm_uptime_s;

    bool      has_apple_type;
    uint8_t   apple_type;         /* BLE_APPLE_* */

    /* The 16-bit service UUIDs it advertised. A MENU, NOT THE FOOD
     * (SCANNERS §11.8): 0x180A here means "I have a Device Information
     * Service", not one byte of its contents — those are characteristic values
     * and only exist behind a connection.
     *
     * `uuid16_complete` is why the list is kept at all rather than summarised.
     * AD type 0x02 is literally named "incomplete list": 31 bytes is not enough
     * and devices drop entries, so an absent UUID proves nothing. A screen that
     * does not say which kind of list this was invites exactly that wrong
     * conclusion. */
    uint16_t  uuid16[BLE_ADV_UUID16_MAX];
    uint8_t   uuid16_count;
    bool      uuid16_complete;

    uint32_t  first_seen_ms;
    uint32_t  last_seen_ms;
    uint32_t  sightings;          /* how many advertisements folded in here */
    uint8_t   raw_ad[BLE_ADV_RAW_MAX];
    uint8_t   raw_ad_len;         /* most recent advertisement, not accumulated */
} scan_dev_t;

typedef struct {
    scan_dev_t e[SCAN_DEV_MAX];
    size_t     n;
    uint32_t   dropped;           /* sightings refused because the table was full */
} scan_dev_table_t;

/* ------------------------------------------------------------------ filters
 *
 * A street produces dozens of rows and most of them are one anonymous
 * randomised address advertising once. Filtering is what makes the list
 * readable — but every one of these has to be derivable from what an
 * advertisement ACTUALLY offers, or it is a promise the radio cannot keep.
 *
 * SCANNERS §11 is explicit that connectable-versus-not is the only
 * filter the advertisement itself gives us. The other three are filters on what
 * we managed to learn, which is a different claim and is why they are named for
 * knowledge ("has a name", "we identified it") rather than for the device.
 *
 * Kept here, next to the table, so it is host-tested rather than living in an
 * LVGL callback where the only way to check it is to look at a screen. */
#define SCAN_NEAR_DBM  (-70)      /* about a room away; see scan_distance_m() */

typedef struct {
    bool named;         /* it told us a name */
    bool connectable;   /* it will accept a connection */
    bool near;          /* smoothed RSSI at or above SCAN_NEAR_DBM */
    bool identified;    /* we recognised the format — kind != UNKNOWN */
} scan_filter_t;

/* True when `d` survives `f`. A filter with nothing set passes everything, so
 * "no filter" needs no special case at the call site. */
bool scan_dev_passes(const scan_dev_t *d, const scan_filter_t *f);

/* How many entries pass — for the "8 of 24" line, which is the thing that stops
 * a filter from quietly looking like an empty room. */
size_t scan_dev_count_passing(const scan_dev_table_t *t, const scan_filter_t *f);

/* True when any field is set. */
bool scan_filter_any(const scan_filter_t *f);

/* --------------------------------------------------------- Wi-Fi networks */

#define SCAN_SSID_MAX 33          /* 32 octets plus the terminator */

/* Which band a network is in.
 *
 * Carried rather than derived, even though 2.4 and 5 CAN be told apart by
 * channel number today (1-14 against 32+). Six GHz cannot: its channels are
 * numbered 1..233 and collide head-on with 2.4's 1..14, so channel 1 would be
 * ambiguous the day a radio that hears it turns up. The field costs one byte
 * and it is the only thing that keeps that day from being a protocol change.
 *
 * A source that does not know still works: svc_scan infers 2.4 or 5 from the
 * channel when the band arrives as UNKNOWN. */
typedef enum {
    SCAN_BAND_UNKNOWN = 0,
    SCAN_BAND_2G4,
    SCAN_BAND_5G,
    SCAN_BAND_6G,
} scan_band_t;

/* The band a channel number implies, for a source that gives no band. Returns
 * UNKNOWN rather than guessing when the number could be either. */
scan_band_t scan_band_from_channel(uint8_t channel);

/* Centre frequency of a channel's 20 MHz PRIMARY, in MHz. 0 when unknown.
 *
 * Both bands number channels in 5 MHz steps -- 2.4 GHz is 2407 + 5n and 5 GHz
 * is 5000 + 5n -- which is why adjacent 20 MHz channels are numbered 4 apart up
 * there (36, 40, 44) and 1 apart down here. Getting that backwards draws every
 * 5 GHz network at a quarter of its width. */
int scan_chan_freq_mhz(uint8_t channel, scan_band_t band);

/* Centre frequency of the WHOLE emission, in MHz, for a network whose primary
 * is `channel` and whose width is `width_mhz`.
 *
 * An 80 or 160 MHz block is not centred on its primary: 802.11 defines fixed,
 * aligned blocks, and a 160 MHz network with primary 100 occupies channels
 * 100-128 and is centred on 114. Reporting the primary as the centre puts half
 * the emission on the wrong side of the axis. */
int scan_block_center_mhz(uint8_t channel, scan_band_t band, uint16_t width_mhz);

/* The edges of the whole emission, in MHz: where a network's energy actually
 * sits, for drawing it over a measurement of the band. False when the channel
 * is not one the band has.
 *
 * On 2.4 GHz a 40 MHz network is NOT centred on its primary and the block
 * tells it nothing: HT40 there is primary plus a secondary above or below,
 * which only `sec` says. So `sec` decides the side, and a 40 MHz report with
 * no side is drawn as its 20 MHz primary -- the part that is certainly there --
 * rather than as a guess at which half is missing. 5 GHz widths go through
 * scan_block_center_mhz(). Nominal 20 MHz per channel, the figure the band
 * plan uses, not the 22 MHz spectral mask scan_metrics models overlap with. */
bool scan_net_edges_mhz(uint8_t channel, scan_band_t band, uint8_t sec,
                        uint16_t width_mhz, int *lo_mhz, int *hi_mhz);

/* "2,4 GHz", "5 GHz", "6 GHz", or NULL when unknown. Not localized: the unit
 * is the unit in every language this OS speaks. */
const char *scan_band_label(scan_band_t b);

typedef struct {
    uint8_t   bssid[6];
    char      ssid[SCAN_SSID_MAX];
    bool      hidden;             /* beacon carried an empty SSID */

    uint8_t   channel;            /* the 20 MHz PRIMARY */
    uint8_t   band;               /* scan_band_t */
    uint8_t   sec;                /* scan_sec_t — HT40 above/below or none */
    /* How wide the emission really is: 20, 40, 80 or 160. Zero when the source
     * did not say, in which case `sec` supplies 20 or 40 and nothing wider can
     * be known. Carried rather than derived from `sec` because `sec` cannot
     * count past 40, and a 160 MHz network drawn as 20 is a picture that
     * contradicts the router's own settings page. */
    uint16_t  width_mhz;
    uint8_t   auth;               /* scan_auth_t */
    uint8_t   phy;                /* SCAN_PHY_* bits */

    scan_ema_t rssi;
    int8_t    rssi_last;

    /* Ring of raw samples for the time graph. Raw, not smoothed: the graph is
     * where you go to see the jitter the list is hiding. */
    int8_t    hist[SCAN_HIST_LEN];
    uint8_t   hist_head;          /* next slot to write */
    uint8_t   hist_count;         /* how many are valid, up to SCAN_HIST_LEN */

    uint32_t  first_seen_ms;
    uint32_t  last_seen_ms;
    uint32_t  sightings;
} scan_net_t;

typedef struct {
    scan_net_t e[SCAN_NET_MAX];
    size_t     n;
    uint32_t   dropped;
} scan_net_table_t;

/* ------------------------------------------------------------------- API */

void scan_dev_reset(scan_dev_table_t *t);
void scan_net_reset(scan_net_table_t *t);

/* Fold one BLE sighting in, creating the row if the address is new.
 *
 * `adv` may be NULL (a report with no payload is still a sighting). `alpha` is
 * the EMA weight; pass 0 to accept the default.
 *
 * Returns the row, or NULL if the table was full and nothing could be evicted.
 * When full, the OLDEST-SEEN row is evicted rather than the weakest: a faint
 * device that is here is real data, while a strong one last heard four minutes
 * ago has left the room. */
scan_dev_t *scan_dev_observe(scan_dev_table_t *t,
                             const uint8_t addr[6], scan_addr_type_t type,
                             int8_t rssi, bool connectable,
                             const ble_adv_t *adv, float alpha, uint32_t now_ms);

/* Fold one Wi-Fi sighting in. `ssid` may be NULL or empty for a hidden network.
 * Appends to the history ring. */
scan_net_t *scan_net_observe(scan_net_table_t *t,
                             const uint8_t bssid[6], const char *ssid,
                             uint8_t channel, scan_band_t band, uint16_t width_mhz,
                             scan_sec_t sec, scan_auth_t auth,
                             uint8_t phy, int8_t rssi, float alpha,
                             uint32_t now_ms);

/* Drop everything not seen within `ttl_ms`. Returns how many rows went.
 *
 * Time is unsigned milliseconds and is allowed to wrap: the comparison is
 * `now - last_seen`, which stays correct across the 49.7-day rollover for any
 * gap under 24.8 days. Comparing the raw values instead would silently expire
 * the entire table once. */
size_t scan_dev_age(scan_dev_table_t *t, uint32_t now_ms, uint32_t ttl_ms);
size_t scan_net_age(scan_net_table_t *t, uint32_t now_ms, uint32_t ttl_ms);

/* Order the table in place. Stable: equal keys keep their existing order, and
 * every comparison falls back to first-seen so a refresh never reshuffles rows
 * the user is reading. */
void scan_dev_sort(scan_dev_table_t *t, scan_sort_t how);
void scan_net_sort(scan_net_table_t *t, scan_sort_t how);

/* Find a row by address, or NULL. */
scan_dev_t *scan_dev_find(scan_dev_table_t *t, const uint8_t addr[6]);
scan_net_t *scan_net_find(scan_net_table_t *t, const uint8_t bssid[6]);

/* Read the history ring oldest-first into `out`, returning how many were
 * written. The ring's own order is an implementation detail; a graph wants time
 * order and should never index `hist` directly. */
size_t scan_net_history(const scan_net_t *e, int8_t *out, size_t out_len);

/* A short English label for a security mode, for logs and fallbacks. Screen
 * text goes through the app's own T(). Never NULL. */
const char *scan_auth_name(scan_auth_t a);

/* "b/g/n", not "bgn" — and above all not "nax", which is what simple
 * concatenation makes of 11n plus 11ax. Appends " · HT40" when the network is
 * bonded. Shared rather than copied: it lived in app_wifi, and a second copy
 * in Settings is how the "nax" bug would come back. */
void scan_phy_str(char *out, size_t cap, uint8_t phy, uint8_t sec);

/* True when the network takes no password at all — the thing a user most needs
 * to see at a glance, and the one case where OWE must NOT be lumped in with
 * open: OWE is unauthenticated but encrypted. */
bool scan_auth_is_open(scan_auth_t a);

/* Does joining this network need a password typed in?
 *
 * Not the same question as "is it open". OWE needs no password and is still
 * encrypted; enterprise needs a username AND a password, which is a different
 * form. Three answers, because the join screen has three shapes. */
typedef enum {
    SCAN_CRED_NONE = 0,      /* open, or OWE: nothing to type */
    SCAN_CRED_PSK,           /* one password — WPA/WPA2/WPA3/WAPI/WEP */
    SCAN_CRED_ENTERPRISE,    /* identity, username, password */
} scan_cred_t;

scan_cred_t scan_auth_credentials(scan_auth_t a);

#ifdef __cplusplus
}
#endif
