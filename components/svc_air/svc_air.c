/* The air-traffic choice and the 868 MHz table: svc_air.h has the contract. */
#include "svc_air.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "adsb.h"
#include "air868.h"
#include "board.h"
#include "esp_heap_caps.h"
#include "os_svc.h"
#include "svc_adsb.h"

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_timer.h"
static const char *TAG = "svc_air";
#define LOGI(...) ESP_LOGI(TAG, __VA_ARGS__)
static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}
#else
#include <time.h>
#define LOGI(...)                          \
    do {                                   \
        printf("I svc_air: " __VA_ARGS__); \
        printf("\n");                      \
    } while (0)
static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}
#endif

/* --- radio task side ------------------------------------------------------ */

/* Single producer (the sink), single consumer (svc_air_poll): the indices are
 * the only shared state, as in svc_adsb. */
#define RING 64
typedef struct {
    air_pkt_t p;
    int16_t rssi_x2;
    int8_t snr_x4;
    uint32_t t_ms;
} ring_entry_t;
static ring_entry_t *s_ring;
static uint32_t s_head, s_tail;
static volatile uint32_t s_lost, s_noise;

static void sink(
    void *ctx, board_air868_mode_t mode, const uint8_t *buf, size_t n, int16_t rssi_x2, int8_t snr_x4)
{
    (void)ctx;
    air_pkt_t p;
    if (mode == BOARD_AIR868_FSK) {
        if (n < AIR_CHIPS) {
            return;
        }
        air_decode_fsk(buf, &p);
        if (p.kind == AIR_NONE) {
            s_noise = s_noise + 1;
            return;
        }
    } else {
        air_decode_fanet(buf, (int)n, &p);
    }
    const uint32_t head = __atomic_load_n(&s_head, __ATOMIC_RELAXED);
    const uint32_t tail = __atomic_load_n(&s_tail, __ATOMIC_ACQUIRE);
    if (head - tail >= RING) {
        s_lost = s_lost + 1;
        return;
    }
    ring_entry_t *e = &s_ring[head % RING];
    e->p = p;
    e->rssi_x2 = rssi_x2;
    e->snr_x4 = snr_x4;
    e->t_ms = now_ms();
    __atomic_store_n(&s_head, head + 1, __ATOMIC_RELEASE);
}

/* --- UI task side ----------------------------------------------------------- */

static svc_air_lr_t s_lr, s_last = SVC_AIR_LR_ADSB;
static svc_air_table_t *s_table;

static svc_air_count_t s_count[SVC_AIR_PROTO_COUNT];
static uint16_t s_rate[SVC_AIR_PROTO_COUNT][60];
static uint32_t s_rate_sec;
static uint32_t s_since, s_adsb_base, s_noise_base, s_lost_base;
static bool s_has_rssi;
static int16_t s_rssi_min, s_rssi_max;
static svc_air_frame_t s_recent[SVC_AIR_RECENT];
static unsigned s_recent_n, s_recent_next;

bool svc_air_lr_available(void)
{
    return board_lora_air868_available() || svc_adsb_available();
}

svc_air_lr_t svc_air_lr(void)
{
    return s_lr;
}
svc_air_lr_t svc_air_lr_last(void)
{
    return s_last;
}

uint32_t svc_air_lr_hz(svc_air_lr_t lr)
{
    switch (lr) {
    case SVC_AIR_LR_ADSB:
        return 1090000000u;
    case SVC_AIR_LR_FSK:
    case SVC_AIR_LR_FANET:
        return 868200000u;
    default:
        return 0;
    }
}

static void table_reset(void)
{
    if (s_table) {
        memset(s_table, 0, sizeof *s_table);
    }
    __atomic_store_n(&s_tail, __atomic_load_n(&s_head, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
}

static void stop_current(void)
{
    if (s_lr == SVC_AIR_LR_ADSB) {
        svc_adsb_stop();
    }
    if (s_lr == SVC_AIR_LR_FSK || s_lr == SVC_AIR_LR_FANET) {
        board_lora_air868_stop();
        os_chip_release(OS_CHIP_LORA, SVC_AIR_OWNER);
    }
    /* Off means off: what was heard is not shown as current next time. */
    table_reset();
    s_lr = SVC_AIR_LR_OFF;
}

bool svc_air_set_lr(svc_air_lr_t lr)
{
    if (lr >= SVC_AIR_LR_COUNT) {
        return false;
    }
    if (lr == s_lr) {
        return true;
    }
    stop_current();
    if (lr == SVC_AIR_LR_OFF) {
        LOGI("LR2021: nothing");
        return true;
    }
    bool ok = false;
    if (lr == SVC_AIR_LR_ADSB) {
        ok = svc_adsb_start();
    } else if (board_lora_air868_available()) {
        if (!s_table) {
            s_table = heap_caps_calloc(1, sizeof *s_table, MALLOC_CAP_SPIRAM);
        }
        if (!s_ring) {
            s_ring = heap_caps_calloc(RING, sizeof *s_ring, MALLOC_CAP_SPIRAM);
        }
        if (s_table && s_ring) {
            table_reset();
            os_chip_claim(OS_CHIP_LORA, SVC_AIR_OWNER, true);
            ok = board_lora_air868_start(
                lr == SVC_AIR_LR_FSK ? BOARD_AIR868_FSK : BOARD_AIR868_LORA, sink, NULL);
            if (!ok) {
                os_chip_release(OS_CHIP_LORA, SVC_AIR_OWNER);
            }
        }
    }
    if (ok) {
        s_lr = s_last = lr;
        svc_air_reset_stats();
    }
    LOGI("LR2021: %s %s",
        lr == SVC_AIR_LR_ADSB  ? "ADS-B"
        : lr == SVC_AIR_LR_FSK ? "FLARM + ADS-L"
                               : "FANET",
        ok ? "listening" : "refused");
    return ok;
}

svc_air_state_t svc_air_lr_state(void)
{
    switch (s_lr) {
    case SVC_AIR_LR_ADSB:
        return svc_adsb_state() == SVC_ADSB_BUSY ? SVC_AIR_BUSY : SVC_AIR_LISTENING;
    case SVC_AIR_LR_FSK:
    case SVC_AIR_LR_FANET:
        return board_lora_air868_listening() ? SVC_AIR_LISTENING : SVC_AIR_BUSY;
    default:
        return SVC_AIR_OFF;
    }
}

const svc_air_table_t *svc_air_table(void)
{
    return s_table;
}

const svc_air_aircraft_t *svc_air_find(uint8_t proto, uint32_t addr)
{
    if (!s_table) {
        return NULL;
    }
    for (size_t i = 0; i < s_table->n; i++) {
        if (s_table->e[i].proto == proto && s_table->e[i].addr == addr) {
            return &s_table->e[i];
        }
    }
    return NULL;
}

static svc_air_aircraft_t *slot_for(uint8_t proto, uint32_t addr, uint32_t t)
{
    svc_air_aircraft_t *a = (svc_air_aircraft_t *)svc_air_find(proto, addr);
    if (a) {
        return a;
    }
    if (s_table->n < SVC_AIR_MAX) {
        a = &s_table->e[s_table->n++];
    } else {
        /* Full: the one heard longest ago makes room. */
        a = &s_table->e[0];
        for (size_t i = 1; i < s_table->n; i++) {
            if (s_table->e[i].last_ms < a->last_ms) {
                a = &s_table->e[i];
            }
        }
    }
    memset(a, 0, sizeof *a);
    a->proto = proto;
    a->addr = addr;
    a->first_ms = t;
    return a;
}

static void ingest(const ring_entry_t *e)
{
    const air_pkt_t *p = &e->p;
    uint8_t proto;
    if (p->kind == AIR_FLARM) {
        proto = SVC_AIR_FLARM;
    } else if (p->kind == AIR_ADSL) {
        proto = SVC_AIR_ADSL;
    } else {
        proto = SVC_AIR_FANET;
    }
    if (s_recent_n < SVC_AIR_RECENT) {
        s_recent_n++;
    }
    svc_air_frame_t *f = &s_recent[s_recent_next];
    s_recent_next = (s_recent_next + 1) % SVC_AIR_RECENT;
    f->t_ms = e->t_ms;
    f->proto = proto;
    f->good = p->crc_ok;
    f->addr = p->addr;
    f->rssi_x2 = e->rssi_x2;
    if (!p->crc_ok) {
        s_count[proto].bad++;
        return;
    }

    s_count[proto].good++;
    const uint32_t sec = e->t_ms / 1000u;
    /* Polled once a second, so a packet can be a second older than the clock. */
    if (s_rate_sec - sec < 60 && s_rate[proto][sec % 60] < UINT16_MAX) {
        s_rate[proto][sec % 60]++;
    }
    if (!s_has_rssi || e->rssi_x2 < s_rssi_min) {
        s_rssi_min = e->rssi_x2;
    }
    if (!s_has_rssi || e->rssi_x2 > s_rssi_max) {
        s_rssi_max = e->rssi_x2;
    }
    s_has_rssi = true;

    svc_air_aircraft_t *a = slot_for(proto, p->addr, e->t_ms);
    a->addr_type = p->addr_type;
    a->msg_type = p->msg_type;
    if (p->aircraft_category) {
        a->aircraft_category = p->aircraft_category;
    }
    a->rssi_x2 = e->rssi_x2;
    a->snr_x4 = e->snr_x4;
    a->frames++;
    a->last_ms = e->t_ms;
    if (p->has_pos) {
        /* Track and speed from the last fix, once it is far enough back to
         * outweigh the position's own rounding. */
        if (a->has_pos && e->t_ms - a->pos_ms >= 2000) {
            const double d = adsb_distance_m(a->lat, a->lon, p->lat, p->lon);
            a->speed_ms = (float)(d / ((e->t_ms - a->pos_ms) / 1000.0));
            if (d > 5.0) {
                a->track_deg = (float)adsb_bearing_deg(a->lat, a->lon, p->lat, p->lon);
                a->has_track = true;
            }
        }
        if (!a->has_pos || e->t_ms - a->pos_ms >= 2000) {
            a->lat = p->lat;
            a->lon = p->lon;
            a->pos_ms = e->t_ms;
        }
        a->has_pos = true;
    }
    if (p->alt_m != AIR_NO_ALT) {
        a->alt_m = p->alt_m;
        a->has_alt = true;
    }
}

static void rate_roll(uint32_t t)
{
    const uint32_t sec = t / 1000u;
    if (sec == s_rate_sec) {
        return;
    }
    for (uint32_t s = s_rate_sec + 1; s <= sec && s - s_rate_sec <= 60; s++) {
        for (int k = 0; k < SVC_AIR_PROTO_COUNT; k++) {
            s_rate[k][s % 60] = 0;
        }
    }
    s_rate_sec = sec;
}

void svc_air_poll(void)
{
    if (!s_table || !s_ring) {
        return;
    }
    const uint32_t t = now_ms();
    rate_roll(t);
    const uint32_t head = __atomic_load_n(&s_head, __ATOMIC_ACQUIRE);
    uint32_t tail = __atomic_load_n(&s_tail, __ATOMIC_RELAXED);
    for (; tail != head; tail++) {
        ingest(&s_ring[tail % RING]);
    }
    __atomic_store_n(&s_tail, tail, __ATOMIC_RELEASE);
    for (size_t i = 0; i < s_table->n;) {
        if (t - s_table->e[i].last_ms > SVC_AIR_TTL_MS) {
            s_table->e[i] = s_table->e[--s_table->n];
            continue;
        }
        i++;
    }
}

uint32_t svc_air_now_ms(void)
{
    return now_ms();
}

void svc_air_tick(void)
{
    if (s_lr == SVC_AIR_LR_FSK || s_lr == SVC_AIR_LR_FANET) {
        svc_air_poll();
    }
}

void svc_air_stats(svc_air_stats_t *out)
{
    memset(out, 0, sizeof *out);
    rate_roll(now_ms());
    for (int k = 0; k < SVC_AIR_PROTO_COUNT; k++) {
        out->proto[k] = s_count[k];
        out->proto[k].per_min = 0;
        for (int i = 0; i < 60; i++) {
            out->proto[k].per_min += s_rate[k][i];
        }
    }
    svc_adsb_stats_t a;
    svc_adsb_stats(&a);
    /* The ADS-B service counts from its own start; a restart since the
     * reset starts below the baseline. */
    if (a.frames < s_adsb_base) {
        s_adsb_base = 0;
    }
    out->adsb_frames = a.frames - s_adsb_base;
    out->adsb_per_min = a.frames_min;
    out->noise = s_noise - s_noise_base;
    out->lost = s_lost - s_lost_base;
    out->has_rssi = s_has_rssi;
    out->rssi_min_x2 = s_rssi_min;
    out->rssi_max_x2 = s_rssi_max;
    out->since_ms = s_since;
}

void svc_air_reset_stats(void)
{
    memset(s_count, 0, sizeof s_count);
    memset(s_rate, 0, sizeof s_rate);
    memset(s_recent, 0, sizeof s_recent);
    s_recent_n = s_recent_next = 0;
    s_has_rssi = false;
    s_rssi_min = s_rssi_max = 0;
    svc_adsb_stats_t a;
    svc_adsb_stats(&a);
    s_adsb_base = a.frames;
    s_noise_base = s_noise;
    s_lost_base = s_lost;
    s_since = now_ms();
    s_rate_sec = s_since / 1000u;
}

size_t svc_air_recent(svc_air_frame_t *out, size_t max)
{
    size_t n = 0;
    for (; n < max && n < s_recent_n; n++) {
        out[n] = s_recent[(s_recent_next + SVC_AIR_RECENT - 1 - n) % SVC_AIR_RECENT];
    }
    return n;
}
