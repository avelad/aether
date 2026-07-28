#include "svc_scan.h"

#include <string.h>

static scan_dev_table_t s_dev;
static scan_net_table_t s_net;
static bool     s_running;
static bool     s_active;          /* active scanning — off by default, see header */
static uint32_t s_last_feed_ms;
static bool     s_seeded;

/* xorshift32: a few lines, no libc dependency, and deterministic so the
 * simulator shows the same room every run instead of a different one each
 * launch. A scanner demo that reshuffles on every start is impossible to
 * develop a layout against. */
static uint32_t s_rng = 0x5EED1234u;
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return s_rng;
}
/* A small signed wander, so RSSI moves the way a real one does instead of
 * sitting perfectly still. */
static int wander(int spread) { return (int)(rnd() % (uint32_t)(2 * spread + 1)) - spread; }

/* ------------------------------------------------------------- the room
 *
 * The device mix from the app_ble mockups, so the screens can be developed
 * against the thing they were designed for. Each row carries a hand-built
 * advertisement, because the point is to exercise ble_adv's real parser rather
 * than to hand the table a pre-cooked answer. */

typedef struct {
    uint8_t     addr_last;
    scan_addr_type_t addr_type;
    bool        connectable;
    int8_t      rssi_base;
    const char *name;
    /* Which advertisement to synthesise; mirrors what such a device really
     * sends, and is fed through ble_adv_parse() rather than around it. */
    enum { AD_NONE, AD_NAME, AD_APPLE_PODS, AD_APPLE_FINDMY,
           AD_EDDY_URL, AD_XIAOMI, AD_TUYA, AD_IBEACON } shape;
} fake_dev_t;

static const fake_dev_t ROOM[] = {
    { 0x01, SCAN_ADDR_RANDOM_RESOLVABLE, false, -41, NULL,        AD_APPLE_PODS   },
    { 0x02, SCAN_ADDR_RANDOM_RESOLVABLE, true,  -52, NULL,        AD_APPLE_FINDMY },
    { 0x03, SCAN_ADDR_PUBLIC,            true,  -67, NULL,        AD_XIAOMI       },
    { 0x04, SCAN_ADDR_PUBLIC,            true,  -58, "Polar H10", AD_NAME         },
    { 0x05, SCAN_ADDR_PUBLIC,            false, -78, NULL,        AD_EDDY_URL     },
    { 0x06, SCAN_ADDR_PUBLIC,            true,  -71, "Kettle-8F21", AD_TUYA       },
    { 0x07, SCAN_ADDR_RANDOM_RESOLVABLE, true,  -84, NULL,        AD_NONE         },
    { 0x08, SCAN_ADDR_PUBLIC,            false, -74, NULL,        AD_IBEACON      },
    { 0x09, SCAN_ADDR_PUBLIC,            true,  -63, NULL,        AD_NONE         },
    { 0x0A, SCAN_ADDR_RANDOM_STATIC,     true,  -55, "Mi Band 7", AD_NAME         },
};

/* Build the advertisement this device would really send, into `buf`.
 * Returns its length. Every one of these is a payload shape the parser's own
 * host test covers. */
static size_t make_adv(const fake_dev_t *d, uint8_t *buf, size_t cap)
{
    size_t n = 0;
    if (cap < 31) return 0;

    buf[n++] = 0x02; buf[n++] = 0x01; buf[n++] = 0x06;    /* flags */

    switch (d->shape) {
    case AD_NAME: {
        size_t len = strlen(d->name);
        if (len > 20) len = 20;
        buf[n++] = (uint8_t)(len + 1); buf[n++] = 0x09;
        memcpy(buf + n, d->name, len); n += len;
        break;
    }
    case AD_APPLE_PODS:
        buf[n++] = 0x0a; buf[n++] = 0xff; buf[n++] = 0x4c; buf[n++] = 0x00;
        buf[n++] = 0x07; buf[n++] = 0x19; buf[n++] = 0x01; buf[n++] = 0x20;
        buf[n++] = 0x2b; buf[n++] = 0x7b; buf[n++] = 0x41;
        break;
    case AD_APPLE_FINDMY:
        buf[n++] = 0x07; buf[n++] = 0xff; buf[n++] = 0x4c; buf[n++] = 0x00;
        buf[n++] = 0x12; buf[n++] = 0x19; buf[n++] = 0x01; buf[n++] = 0x00;
        break;
    case AD_EDDY_URL:
        buf[n++] = 0x0e; buf[n++] = 0x16; buf[n++] = 0xaa; buf[n++] = 0xfe;
        buf[n++] = 0x10; buf[n++] = 0xe2; buf[n++] = 0x03;
        memcpy(buf + n, "ejemplo", 7); n += 7;
        buf[n++] = 0x07;                                  /* ".com" */
        break;
    case AD_XIAOMI:
        buf[n++] = 0x09; buf[n++] = 0x16; buf[n++] = 0x95; buf[n++] = 0xfe;
        buf[n++] = 0x30; buf[n++] = 0x58; buf[n++] = 0x5b; buf[n++] = 0x05;
        buf[n++] = 0x07; buf[n++] = 0x9f; buf[n++] = 0x13;
        break;
    case AD_TUYA:
        buf[n++] = 0x05; buf[n++] = 0xff; buf[n++] = 0xd0; buf[n++] = 0x07;
        buf[n++] = 0x01; buf[n++] = 0x02;
        if (d->name) {
            size_t len = strlen(d->name);
            if (len > 16) len = 16;
            buf[n++] = (uint8_t)(len + 1); buf[n++] = 0x09;
            memcpy(buf + n, d->name, len); n += len;
        }
        break;
    case AD_IBEACON:
        buf[n++] = 0x1a; buf[n++] = 0xff; buf[n++] = 0x4c; buf[n++] = 0x00;
        buf[n++] = 0x02; buf[n++] = 0x15;
        for (int i = 0; i < 16; i++) buf[n++] = (uint8_t)(0xf0 + i);
        buf[n++] = 0x2e; buf[n++] = 0x81;                 /* major 11905 */
        buf[n++] = 0xa4; buf[n++] = 0xcb;                 /* minor 42187 */
        buf[n++] = 0xc5;                                  /* -59 dBm at 1 m */
        break;
    case AD_NONE:
    default:
        buf[n++] = 0x03; buf[n++] = 0x02; buf[n++] = 0x0a; buf[n++] = 0x18;
        break;
    }
    return n;
}

typedef struct {
    uint8_t     bssid_last;
    const char *ssid;
    uint8_t     channel;
    scan_sec_t  sec;
    scan_auth_t auth;
    uint8_t     phy;
    int8_t      rssi_base;
} fake_net_t;

/* The networks from the app_wifi channel-graph mockup: a crowded 1/6/11, one
 * hidden, one HT40 reaching across, and every security generation represented
 * so the badges can actually be seen. */
static const fake_net_t AIR[] = {
    { 0x11, "MOVISTAR_A4F2", 1,  SCAN_SEC_NONE,  SCAN_AUTH_WPA2_PSK,
      SCAN_PHY_11B|SCAN_PHY_11G|SCAN_PHY_11N, -45 },
    { 0x12, "Cafe_Gratis",   3,  SCAN_SEC_NONE,  SCAN_AUTH_OPEN,
      SCAN_PHY_11G|SCAN_PHY_11N, -62 },
    { 0x13, "vodafone9C1B",  6,  SCAN_SEC_ABOVE, SCAN_AUTH_WPA2_WPA3_PSK,
      SCAN_PHY_11N|SCAN_PHY_11AX, -38 },
    { 0x14, NULL,            8,  SCAN_SEC_NONE,  SCAN_AUTH_WPA3_PSK,
      SCAN_PHY_11N|SCAN_PHY_11AX, -71 },
    { 0x15, "Orange-8821",   11, SCAN_SEC_NONE,  SCAN_AUTH_WPA_WPA2_PSK,
      SCAN_PHY_11B|SCAN_PHY_11G|SCAN_PHY_11N, -66 },
    { 0x16, "OficinaCorp",   11, SCAN_SEC_NONE,  SCAN_AUTH_ENTERPRISE,
      SCAN_PHY_11N|SCAN_PHY_11AX, -74 },
    { 0x17, "AjustesRouter", 6,  SCAN_SEC_NONE,  SCAN_AUTH_WEP,
      SCAN_PHY_11B, -80 },
    { 0x18, "Invitados",     1,  SCAN_SEC_NONE,  SCAN_AUTH_OWE,
      SCAN_PHY_11N|SCAN_PHY_11AX, -58 },
};

static void addr_of(uint8_t out[6], uint8_t last, uint8_t kind)
{
    out[0] = 0x4C; out[1] = 0x65; out[2] = 0xA8;
    out[3] = 0xD0; out[4] = kind;  out[5] = last;
}

static void feed(uint32_t now_ms)
{
    uint8_t buf[31];
    for (size_t i = 0; i < sizeof ROOM / sizeof *ROOM; i++) {
        const fake_dev_t *d = &ROOM[i];
        /* Not every device advertises on every sweep — a slow beacon that only
         * appears every few seconds is exactly the case the ageing TTL and the
         * "last seen" column exist for. The first sweep is exempt, or the list
         * would come up half-empty and fill in over the following seconds. */
        if (s_seeded && (rnd() % 4) == 0) continue;

        uint8_t a[6]; addr_of(a, d->addr_last, 0xB1);
        size_t len = make_adv(d, buf, sizeof buf);

        /* Through the real parser, never around it: the generator's job is to
         * produce bytes, and everything the table learns is what ble_adv made
         * of them. */
        ble_adv_t adv;
        ble_adv_parse(buf, len, &adv);
        scan_dev_observe(&s_dev, a, d->addr_type,
                         (int8_t)(d->rssi_base + wander(4)),
                         d->connectable, &adv, 0.25f, now_ms);
    }

    for (size_t i = 0; i < sizeof AIR / sizeof *AIR; i++) {
        const fake_net_t *w = &AIR[i];
        uint8_t b[6]; addr_of(b, w->bssid_last, 0xA9);   /* 0xA9 keeps BSSIDs
                                                          * clear of the 0xB1
                                                          * BLE addresses */
        scan_net_observe(&s_net, b, w->ssid, w->channel, w->sec, w->auth,
                         w->phy, (int8_t)(w->rssi_base + wander(3)), 0.25f, now_ms);
    }
    s_seeded = true;
}

/* ------------------------------------------------------------------- API */

void svc_scan_start(void)
{
    if (s_running) return;
    scan_dev_reset(&s_dev);
    scan_net_reset(&s_net);
    s_rng = 0x5EED1234u;
    s_seeded = false;
    s_last_feed_ms = 0;
    s_running = true;
}

void svc_scan_stop(void) { s_running = false; }
bool svc_scan_running(void) { return s_running; }

bool svc_scan_is_synthetic(void)
{
    /* There is no radio yet. When the C6 link lands this becomes a check on
     * whether the link is up, and every screen that shows the banner stops
     * showing it without being touched. */
    return true;
}

void svc_scan_set_active(bool active) { s_active = active; }
bool svc_scan_active(void) { return s_active; }

void svc_scan_poll(uint32_t now_ms)
{
    if (!s_running) return;

    /* One sweep a second. Unsigned difference so the wrap is a non-event. */
    if (s_seeded && (uint32_t)(now_ms - s_last_feed_ms) < 1000) return;
    s_last_feed_ms = now_ms;

    feed(now_ms);
    scan_dev_age(&s_dev, now_ms, SVC_SCAN_DEV_TTL_MS);
    scan_net_age(&s_net, now_ms, SVC_SCAN_NET_TTL_MS);
}

const scan_dev_table_t *svc_scan_devices(void)  { return &s_dev; }
const scan_net_table_t *svc_scan_networks(void) { return &s_net; }

void svc_scan_sort_devices(scan_sort_t how)  { scan_dev_sort(&s_dev, how); }
void svc_scan_sort_networks(scan_sort_t how) { scan_net_sort(&s_net, how); }
