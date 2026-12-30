/*
 * The other ear. Wi-Fi capture: the survey's networks, and Remote ID's beacons.
 *
 * PARSED HERE, unlike the BLE side, and for the opposite reason. The P4 has no
 * Beacon parser -- scan_net_observe() wants SSID, channel, security and PHY
 * already extracted -- and a Beacon is several hundred bytes of information
 * elements where an advertisement is thirty. Forwarding them raw is exactly the
 * flood SCANNERS §8.2 says the link must not carry.
 *
 * One walk over those elements answers both questions: the survey's fields, and
 * whether the vendor element Remote ID rides in is present. That is not a
 * second parser, it is one loop recognising one more element.
 *
 * PROMISCUOUS, NEVER ASSOCIATED. Nothing here joins a network, sends a probe or
 * holds a key. Management frames only -- §8.4's rule for BLE applies here for
 * the same reason: a receiver that transmits is a receiver that can be found.
 *
 * BOTH WI-FI CARRIERS. Beacons hide Remote ID in a vendor element and NAN hides
 * it three envelopes deep, inside Wi-Fi Aware's own attribute list on an Action
 * frame -- which the subtype filter here threw away entirely, so a transmitter
 * on NAN was invisible while the same aircraft on Beacon was not.
 *
 * The NAN unwrapping was left out of the first build on the grounds that
 * guessing at those offsets would hand the P4 arbitrary bytes labelled as an
 * aircraft. The instinct was right and the conclusion was not: the offsets do
 * not have to be guessed, and odid_from_wifi_nan() reads them the way the
 * reference implementation's own transmitter writes them. It lives in
 * odid_container with the BLE and Beacon unwrappers, is host-tested against
 * hostile input like they are, and is the same code the P4 runs.
 */
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"

#include "link.h"
#include "odid_container.h"
#include "rid_link.h"
#include "wifi.h"

/* NOT "wifi". The driver logs under that tag, so every line this file wrote
 * arrived indistinguishable from esp_wifi's own -- which is how a bring-up
 * failure would hide in the middle of the driver's chatter. */
static const char *TAG = "sniff_wifi";

/* Bounded like the BLE table, and for the same reason. A survey of more than
 * sixty-four networks in one window evicts the least recently heard. */
#define TABLE_MAX 64
#define REPEAT_MS 5000

/* Dwelling long enough to catch a beacon -- they come about every 100 ms --
 * without spending so long on one channel that the others go stale. */
#define HOP_MS 260

#if CONFIG_IDF_TARGET_ESP32C5
/* THE AIR'S CHIP HEARS BOTH BANDS, and that is the whole reason it is a C5
 * rather than a C6. A 5 GHz-only network was simply invisible to the base
 * board, and so was an aircraft broadcasting Remote ID up there.
 *
 * THE ORDER IS THE POLICY. A sweep of twenty-two channels at 260 ms is 5.7
 * seconds, and the radio does not even get all of that -- it takes turns with
 * the BLE observer, four seconds in ten. So the crowded channels come first
 * and the sparse ones last: whatever the sweep is interrupted, it has already
 * covered where the networks actually are. The hop position survives a turn,
 * so an interrupted sweep continues rather than restarts.
 *
 * NO DFS CHANNELS (52-144). Listening on them is legal -- the restriction is
 * on transmitting -- but they are nine more channels for a band segment most
 * consumer access points avoid, and they would cost every other channel a
 * third of its share. */
static const uint8_t CHANNELS[] = {
    1,
    6,
    11,                        /* where 2.4 GHz actually lives */
    36,
    40,
    44,
    48,                  /* UNII-1, the 5 GHz default nearly everywhere */
    2,
    7,
    12,
    149,
    153,
    157,
    161,
    165,         /* UNII-3, the other common block */
    3,
    8,
    13,
    4,
    9,
    5,
    10,
};
#else
/* 2.4 GHz only: that is the radio this chip has. */
static const uint8_t CHANNELS[] = {1, 6, 11, 2, 7, 12, 3, 8, 13, 4, 9, 5, 10};
#endif

/* WHICH BAND A CHANNEL IS IN, and the numbering is what says so: 1-14 are
 * 2.4 GHz and everything above is 5 GHz. Derived rather than assumed: "every
 * network is 2.4 GHz" is correct on a chip that only has that band, and a lie
 * on one that does not. */
static uint8_t band_of(uint8_t channel)
{
    return channel > 14 ? RID_LINK_BAND_5G : RID_LINK_BAND_2G4;
}

/* 802.11 management frame: 24 bytes of header, then for a Beacon or Probe
 * Response 8 of timestamp, 2 of interval and 2 of capability before the
 * elements start. */
#define MGMT_HDR   24
#define FIXED_BODY 12
#define IE_OFFSET  (MGMT_HDR + FIXED_BODY)

typedef struct {
    uint8_t bssid[6];
    uint16_t hash;
    uint32_t sent_ms;
    uint32_t heard_ms;
    bool used;
} entry_t;

static entry_t s_tab[TABLE_MAX];
static uint32_t s_heard, s_dropped;
/* Every frame the driver handed over, before this file filters anything. A
 * heard/dropped pair of zeroes says nothing on its own: a deaf radio and a
 * parser that keeps nothing look identical. */
static uint32_t s_frames;
/* Started: esp_wifi is up and promiscuous is configured, so this ear is one of
 * the two taking turns. Listening: it currently holds the radio. See scan.h --
 * the two ears cannot hear at the same time. */
static bool s_started;
static bool s_listening;
static esp_timer_handle_t s_hop;
static uint8_t s_hop_at;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static entry_t *slot_for(const uint8_t bssid[6])
{
    entry_t *oldest = &s_tab[0];
    for (int i = 0; i < TABLE_MAX; i++) {
        entry_t *e = &s_tab[i];
        if (!e->used) {
            oldest = e;
            break;
        }
        if (memcmp(e->bssid, bssid, 6) == 0) {
            return e;
        }
        if (e->heard_ms < oldest->heard_ms) {
            oldest = e;
        }
    }
    memset(oldest, 0, sizeof *oldest);
    memcpy(oldest->bssid, bssid, 6);
    oldest->used = true;
    return oldest;
}

/* --------------------------------------------------------- element walking */

/* An AKM suite selector is four bytes: three of OUI and one of type. Only the
 * 00-0F-AC family means anything here; a vendor's own AKM is somebody else's
 * business and is reported as whatever the rest of the element said. */
static uint8_t akm_to_auth(const uint8_t *akm)
{
    if (akm[0] != 0x00 || akm[1] != 0x0F || akm[2] != 0xAC) {
        return RID_LINK_AUTH_WPA2_PSK;
    }
    switch (akm[3]) {
    case 1:
    case 3:
        return RID_LINK_AUTH_ENTERPRISE;      /* 802.1X */
    case 2:
    case 6:
        return RID_LINK_AUTH_WPA2_PSK;        /* PSK, and PSK-SHA256 */
    case 8:
    case 24:
        return RID_LINK_AUTH_WPA3_PSK;        /* SAE */
    case 18:
        return RID_LINK_AUTH_OWE;
    case 12:
    case 13:
        return RID_LINK_AUTH_WPA3_ENT_192;
    default:
        return RID_LINK_AUTH_WPA2_PSK;
    }
}

/* RSN element: version(2) group cipher(4) pairwise count(2) pairwise(4n)
 * akm count(2) akm(4n). Everything after that is optional and unread. */
static uint8_t rsn_auth(const uint8_t *p, uint8_t len)
{
    if (len < 8) {
        return RID_LINK_AUTH_WPA2_PSK;
    }
    size_t i = 2 + 4;                                  /* version, group cipher */
    if (i + 2 > len) {
        return RID_LINK_AUTH_WPA2_PSK;
    }
    const uint16_t pw = (uint16_t)(p[i] | (p[i + 1] << 8));
    i += 2 + (size_t)pw * 4;
    if (i + 2 > len) {
        return RID_LINK_AUTH_WPA2_PSK;
    }
    const uint16_t na = (uint16_t)(p[i] | (p[i + 1] << 8));
    i += 2;
    if (na == 0 || i + 4 > len) {
        return RID_LINK_AUTH_WPA2_PSK;
    }

    /* THE STRONGEST ONE ON OFFER, not the first. A network advertising both PSK
     * and SAE is a WPA2/WPA3 transition network, and calling it WPA2 hides the
     * half that matters. */
    bool psk = false, sae = false, ent = false, owe = false, ent192 = false;
    for (uint16_t k = 0; k < na && i + 4 <= len; k++, i += 4) {
        switch (akm_to_auth(&p[i])) {
        case RID_LINK_AUTH_WPA2_PSK:
            psk = true;
            break;
        case RID_LINK_AUTH_WPA3_PSK:
            sae = true;
            break;
        case RID_LINK_AUTH_ENTERPRISE:
            ent = true;
            break;
        case RID_LINK_AUTH_OWE:
            owe = true;
            break;
        case RID_LINK_AUTH_WPA3_ENT_192:
            ent192 = true;
            break;
        default:
            break;
        }
    }
    if (ent192) {
        return RID_LINK_AUTH_WPA3_ENT_192;
    }
    if (owe) {
        return RID_LINK_AUTH_OWE;
    }
    if (sae && psk) {
        return RID_LINK_AUTH_WPA2_WPA3_PSK;
    }
    if (sae) {
        return RID_LINK_AUTH_WPA3_PSK;
    }
    if (ent) {
        return RID_LINK_AUTH_ENTERPRISE;
    }
    return RID_LINK_AUTH_WPA2_PSK;
}

typedef struct {
    const uint8_t *ssid;
    uint8_t ssid_len;
    uint8_t channel;
    uint8_t auth;
    uint8_t phy;
    uint8_t sec;
    uint16_t width;
    bool have_rsn;
    bool have_wpa;
    /* A NAN cluster's own sync beacon, which is a Beacon frame and is not an
     * access point. Recognised so the survey does not list one. */
    bool nan_beacon;
    const uint8_t *odid;
    size_t odid_len;
} parsed_t;

static void ie_ssid(const uint8_t *p, uint8_t l, parsed_t *out)
{
    /* THE FIRST ONE, AND ONLY THE FIRST. 802.11 puts the SSID first in
     * a beacon, and nothing legitimate repeats it -- but this walk had
     * no way of knowing that, so a later pair of bytes that happened to
     * read as "element 0, length 0" replaced a perfectly good name with
     * nothing.
     *
     * That is not a rare corruption. Measured on the board: ten of
     * twenty-one networks came through as hidden, including ones whose
     * names a laptop beside it was showing. The frames were fine --
     * "sl=0 ie0=0/13 bytes 4d 4f 56 49" is a thirteen-byte SSID
     * beginning "MOVI", read correctly and then overwritten a few
     * elements later. Everything parsed after the SSID survived, which
     * is why the auth and the PHY were right on records with no name:
     * whatever the walk stumbled over came after them.
     *
     * Where it stumbles is worth knowing and does not need to be known
     * to fix this: the first element is the SSID by definition, so
     * taking it and keeping it is correct however the rest of the frame
     * is shaped -- including the four bytes of frame check sequence
     * that sig_len may or may not be counting. */
    if (out->ssid) {
        return;
    }
    out->ssid = p;
    out->ssid_len = l > RID_LINK_SSID_MAX ? RID_LINK_SSID_MAX : l;
}
/* Supported rates: the 802.11b ones, or anything faster. */
static void ie_rates(const uint8_t *p, uint8_t l, parsed_t *out)
{
    for (uint8_t k = 0; k < l; k++) {
        const uint8_t r = p[k] & 0x7F; /* the top bit is "basic" */
        if (r == 2 || r == 4 || r == 11 || r == 22) {
            out->phy |= 0x01; /* 11b */
        } else if (r) {
            out->phy |= 0x02; /* 11g */
        }
    }
}
static void ie_ht_operation(const uint8_t *p, uint8_t l, parsed_t *out)
{
    if (l < 2) {
        return;
    }
    out->sec = (uint8_t)(p[1] & 0x03); /* 1 above, 3 below */
    if (out->sec == 3) {
        out->sec = 2; /* the P4 numbers it 2 */
    }
    out->width = (p[1] & 0x04) ? 40 : 20;
}
static void ie_vendor(const uint8_t *p, uint8_t l, parsed_t *out)
{
    if (l >= 4 && p[0] == 0x00 && p[1] == 0x50 && p[2] == 0xF2 && p[3] == 0x01) {
        out->have_wpa = true; /* the pre-RSN WPA element */
    }
    /* ASTM registered FA-0B-BC for Remote ID; the vendor type that follows
     * separates it from anything else sent under that OUI. Recognised in this
     * same pass rather than in a second walk. */
    if (l >= 5 && p[0] == 0xFA && p[1] == 0x0B && p[2] == 0xBC && p[3] == 0x0D) {
        /* One byte of message counter sits between the vendor type and the
         * container, and no field on screen comes from it. */
        out->odid = p + 5;
        out->odid_len = (size_t)l - 5;
    }
    /* Wi-Fi Alliance, NAN. A cluster's sync beacon carries this and no SSID,
     * so without recognising it the survey would list every Remote ID
     * transmitter in range as a hidden network -- a row that is not an access
     * point and that nobody could ever join. */
    if (l >= 4 && p[0] == 0x50 && p[1] == 0x6F && p[2] == 0x9A && p[3] == 0x13) {
        out->nan_beacon = true;
    }
}
static void walk_ies(const uint8_t *ies, size_t len, parsed_t *out)
{
    size_t i = 0;
    while (i + 2 <= len) {
        const uint8_t id = ies[i];
        const uint8_t l = ies[i + 1];
        if (i + 2 + (size_t)l > len) {
            break; /* runs past the frame */
        }
        const uint8_t *p = &ies[i + 2];

        switch (id) {
        case 0: /* SSID */
            ie_ssid(p, l, out);
            break;
        case 1:
        case 50: /* supported rates */
            ie_rates(p, l, out);
            break;
        case 3: /* DS parameter set */
            if (l >= 1) {
                out->channel = p[0];
            }
            break;
        case 45:              /* HT capabilities */
            out->phy |= 0x04; /* 11n */
            break;
        case 61: /* HT operation */
            ie_ht_operation(p, l, out);
            break;
        case 48: /* RSN */
            out->have_rsn = true;
            out->auth = rsn_auth(p, l);
            break;
        case 255: /* element extension */
            if (l >= 1 && (p[0] == 35 || p[0] == 36)) {
                out->phy |= 0x08; /* 11ax */
            }
            break;
        case 221: /* vendor specific */
            ie_vendor(p, l, out);
            break;
        default:
            break;
        }
        i += 2 + (size_t)l;
    }
}

/* ------------------------------------------------------------------ capture */

/* One aircraft sighting on its way to the P4, whichever Wi-Fi envelope it
 * arrived in. NOT rate-limited against the network table: a container changes
 * on every position update, so the dedupe would pass it anyway, and it goes
 * out before the survey's record so a full queue drops the less important
 * half. */
static void send_odid(
    const uint8_t addr[6], int8_t rssi, uint8_t channel, odid_tech_t tech, const uint8_t *data, size_t len)
{
    rid_link_odid_t o = {
        .rssi = rssi,
        .tech = (uint8_t)tech,
        .channel = channel,
        .len = (uint8_t)(len > RID_LINK_ODID_MAX ? RID_LINK_ODID_MAX : len),
    };
    memcpy(o.addr, addr, 6);
    memcpy(o.data, data, o.len);

    uint8_t body[RID_LINK_ODID_HDR + RID_LINK_ODID_MAX];
    const size_t bn = rid_link_odid_encode(&o, body, sizeof body);
    if (bn && link_send_queued(RID_LINK_MSG_ODID, body, bn)) {
        s_heard++;
    } else {
        s_dropped++;
    }
}

/* Wi-Fi NAN, the third carrier ASTM F3411 allows and the one this firmware
 * shipped without. It is an Action frame, not a Beacon, so the subtype filter
 * threw every one of them away before anything looked inside.
 *
 * THE ADDRESS IS addr2. A NAN frame's addr3 is the cluster id, which every
 * device in the cluster shares -- filing an aircraft under it would merge a
 * whole neighbourhood's drones into one row. Beacons are the other way round,
 * which is exactly why this does not reuse that path.
 *
 * The unwrapping itself is odid_container's, the same host-tested code the P4
 * runs, rather than a second reading of the layout that only exists here. */
static void on_action(const wifi_promiscuous_pkt_t *pkt, const uint8_t *f, int n)
{
    if (n <= MGMT_HDR) {
        return;
    }

    size_t len = 0;
    const uint8_t *pack = odid_from_wifi_nan(f + MGMT_HDR, (size_t)n - MGMT_HDR, &len);
    if (!pack || len == 0) {
        return;
    }

    send_odid(
        f + 10 /* addr2 */, (int8_t)pkt->rx_ctrl.rssi, pkt->rx_ctrl.channel, ODID_TECH_WIFI_NAN, pack, len);
}

static void on_frame(void *buf, wifi_promiscuous_pkt_type_t type)
{
    s_frames++;
    if (type != WIFI_PKT_MGMT || !s_listening) {
        return;
    }

    const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
    const uint8_t *f = pkt->payload;
    const int n = pkt->rx_ctrl.sig_len;
    if (n < MGMT_HDR + 2) {
        return;
    }

    const uint8_t subtype = (uint8_t)((f[0] >> 4) & 0x0F);
    if (subtype == 13) {
        on_action(pkt, f, n);
        return;
    }      /* Action: NAN */

    /* Beacon (8) and Probe Response (5) carry the same fixed body and the same
     * elements. Nothing else is read. */
    if (subtype != 8 && subtype != 5) {
        return;
    }
    if (n < IE_OFFSET + 2) {
        return;
    }

    const uint8_t *bssid = f + 16;                     /* addr3 */
    const uint16_t caps = (uint16_t)(f[MGMT_HDR + 10] | (f[MGMT_HDR + 11] << 8));

    parsed_t got = {0};
    got.channel = pkt->rx_ctrl.channel;
    walk_ies(f + IE_OFFSET, (size_t)n - IE_OFFSET, &got);

    const uint32_t t = now_ms();

    if (got.odid && got.odid_len) {
        send_odid(
            bssid, (int8_t)pkt->rx_ctrl.rssi, got.channel, ODID_TECH_WIFI_BEACON, got.odid, got.odid_len);
    }

    /* A NAN cluster's sync beacon is not an access point. It reaches here
     * because it is a Beacon frame, and it would be filed as a hidden network
     * that nobody can join -- one phantom row per Remote ID transmitter in
     * range, which is worse than useless on the one screen where the noise
     * floor matters. */
    if (got.nan_beacon) {
        return;
    }

    entry_t *e = slot_for(bssid);

    /* The survey's record. Hashed over what it actually reports, so a beacon
     * whose SSID, channel or security has not changed is dropped until the
     * repeat interval -- which is the filter §8.2 asks for, and which an
     * aircraft's changing container escapes on its own. */
    rid_link_wifi_obs_t w = {
        .rssi = (int8_t)pkt->rx_ctrl.rssi,
        .channel = got.channel,
        .band = band_of(got.channel),
        .phy = got.phy,
        .sec = got.sec,
        .width_mhz = got.width,
        .ssid_len = got.ssid_len,
    };
    memcpy(w.bssid, bssid, 6);
    if (got.ssid_len) {
        memcpy(w.ssid, got.ssid, got.ssid_len);
    }
    w.hidden = (got.ssid_len == 0) || (got.ssid[0] == '\0');

    /* Security, in the order the beacon can actually be read: RSN says the most,
     * the WPA element says less, and the privacy bit on its own is all that
     * is left to call WEP. */
    if (got.have_rsn) {
        w.auth = got.auth;
    } else if (got.have_wpa) {
        w.auth = RID_LINK_AUTH_WPA_PSK;
    } else if (caps & 0x0010) {
        w.auth = RID_LINK_AUTH_WEP;
    } else {
        w.auth = RID_LINK_AUTH_OPEN;
    }

    uint8_t body[RID_LINK_WIFI_OBS_HDR + RID_LINK_SSID_MAX + 8];
    const size_t bn = rid_link_wifi_obs_encode(&w, body, sizeof body);
    if (bn == 0) {
        s_dropped++;
        return;
    }

    const uint16_t h = rid_link_crc16(body, bn);
    const bool changed = (e->hash != h) || e->sent_ms == 0;
    const bool due = (uint32_t)(t - e->sent_ms) >= REPEAT_MS;
    e->heard_ms = t;
    if (!changed && !due) {
        s_dropped++;
        return;
    }

    if (!link_send_queued(RID_LINK_MSG_WIFI_OBS, body, bn)) {
        s_dropped++;
        return;
    }
    e->hash = h;
    e->sent_ms = t;
    s_heard++;
}

static void hop(void *arg)
{
    (void)arg;
    if (!s_listening) {
        return;
    }
    s_hop_at = (uint8_t)((s_hop_at + 1) % (sizeof CHANNELS / sizeof CHANNELS[0]));
    /* Said once, not per hop: a survey stuck on one channel reports thirteen
     * channels' worth of nothing, and silently. */
    static bool complained;
    const esp_err_t rc = esp_wifi_set_channel(CHANNELS[s_hop_at], WIFI_SECOND_CHAN_NONE);
    if (rc != ESP_OK && !complained) {
        complained = true;
        ESP_LOGE(TAG, "set_channel %u: %d -- the survey is stuck", CHANNELS[s_hop_at], rc);
    }
}

bool wifi_sniff_start(void)
{
    if (s_started) {
        return true;
    }

    memset(s_tab, 0, sizeof s_tab);
    s_heard = s_dropped = s_frames = 0;

    /* esp_wifi POSTS EVENTS WHETHER OR NOT ANYONE LISTENS, and without a
     * default loop to post them to, every one fails:
     *
     *   E wifi: failed to post WiFi event=43 ret=259   (ESP_ERR_INVALID_STATE)
     *
     * once per channel hop, forever. Nothing here consumes an event -- there
     * is no association to follow -- but the loop has to exist for the driver
     * to be quiet, and its absence buried the bring-up in its own noise.
     *
     * ESP_ERR_INVALID_STATE from this call means it already exists, which is
     * fine and not worth a branch. */
    esp_event_loop_create_default();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
#if CONFIG_IDF_TARGET_ESP32C5
    /* A STATION'S BUFFERS DO NOT FIT BESIDE BLUETOOTH in the C5's 384 KB: the
     * driver refuses to start and this ear stays shut. Management frames need
     * no aggregation and few buffers; the station (sta.c) keeps its own. */
    cfg.static_rx_buf_num = 4;
    cfg.dynamic_rx_buf_num = 8;
    cfg.ampdu_rx_enable = 0;
    cfg.ampdu_tx_enable = 0;
#endif
    esp_err_t rc = esp_wifi_init(&cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %d", rc);
        return false;
    }

    /* RAM, not NVS: nothing here is worth keeping across a boot, and the C6's
     * NVS is where an update would wipe it anyway. */
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_NULL);

    rc = esp_wifi_start();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start: %d", rc);
        return false;
    }

    /* Management frames only. Data frames are somebody's traffic, they are the
     * bulk of the air, and nothing here has any use for them. */
    const wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
    esp_wifi_set_promiscuous_filter(&filter);
    esp_wifi_set_promiscuous_rx_cb(on_frame);
    rc = esp_wifi_set_promiscuous(true);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "promiscuous: %d", rc);
        return false;
    }

#if CONFIG_IDF_TARGET_ESP32C5
    /* BOTH BANDS, SAID OUT LOUD. esp_wifi_set_channel() is what actually moves
     * the radio between them -- the header says so, and recommends it over
     * esp_wifi_set_band() -- but it can only do that while the band mode allows
     * both. AUTO is believed to be the default here and "believed" is not a
     * thing to build a survey on: set it, and log it if the chip disagrees. */
    const esp_err_t brc = esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    if (brc != ESP_OK) {
        ESP_LOGE(TAG, "band mode: %d -- 5 GHz will be missing from the survey", brc);
    }
#endif

    s_hop_at = 0;
    esp_wifi_set_channel(CHANNELS[0], WIFI_SECOND_CHAN_NONE);

    const esp_timer_create_args_t args = {.callback = hop, .name = "wifi_hop"};
    if (esp_timer_create(&args, &s_hop) == ESP_OK) {
        esp_timer_start_periodic(s_hop, (uint64_t)HOP_MS * 1000);
    }

    s_started = s_listening = true;
    ESP_LOGI(TAG, "listening: management frames, %d channels, %d ms each",
        (int)(sizeof CHANNELS / sizeof CHANNELS[0]), HOP_MS);
    return true;
}

void wifi_sniff_stop(void)
{
    if (!s_started) {
        return;
    }
    wifi_sniff_listen(false);
    s_started = false;
    if (s_hop) {
        esp_timer_delete(s_hop);
        s_hop = NULL;
    }
    esp_wifi_stop();
    esp_wifi_deinit();
}

/* TAKING TURNS. The dedupe table and the counters survive, and so does the hop
 * index: the sweep continues on the channel it had reached rather than
 * restarting at channel 1 every turn, which would leave the far end of the
 * table never visited at all. */
void wifi_sniff_listen(bool on)
{
    if (!s_started || on == s_listening) {
        return;
    }
    s_listening = on;
    if (on) {
        esp_wifi_set_promiscuous(true);
        esp_wifi_set_channel(CHANNELS[s_hop_at], WIFI_SECOND_CHAN_NONE);
        if (s_hop) {
            esp_timer_start_periodic(s_hop, (uint64_t)HOP_MS * 1000);
        }
    } else {
        if (s_hop) {
            esp_timer_stop(s_hop);
        }
        esp_wifi_set_promiscuous(false);
    }
}

bool wifi_sniff_running(void)
{
    return s_started;
}
bool wifi_sniff_listening(void)
{
    return s_listening;
}

void wifi_sniff_counters(uint32_t *heard, uint32_t *dropped, uint32_t *frames)
{
    if (heard) {
        *heard = s_heard;
    }
    if (dropped) {
        *dropped = s_dropped;
    }
    if (frames) {
        *frames = s_frames;
    }
}
