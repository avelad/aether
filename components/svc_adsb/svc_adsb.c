/* The 1090 MHz receiver service: svc_adsb.h has the contract. */
#include "svc_adsb.h"

#include <stdio.h>
#include <string.h>

#include "adsb.h"
#include "adsb_db.h"
#include "board.h"
#include "os_save.h"
#include "os_svc.h"
#include "svc_gnss.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_timer.h"
static const char *TAG = "svc_adsb";
#define LOGI(...) ESP_LOGI(TAG, __VA_ARGS__)
static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}
#else
#include <time.h>
#define LOGI(...)                           \
    do {                                    \
        printf("I svc_adsb: " __VA_ARGS__); \
        printf("\n");                       \
    } while (0)
static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}
#endif

/* Where the frame starts in the receiver's packet, measured on V1: 13 chips
 * after the detector fires for nearly every frame (docs/apps/TRAFFIC.md §8.2).
 * Tried first; the rest are tried after it. */
#define FIRST_OFFSET 13

/* --- radio task side ------------------------------------------------------ */

/* A RING, BECAUSE THE READER IS THE UI TASK -- the same shape as svc_scan's.
 * The sink appends and never waits; svc_adsb_poll() takes. Single producer,
 * single consumer: the indices are the only shared state. */
#define RING 256
typedef struct {
    adsb_frame_t f;
    uint32_t icao;
    int16_t rssi_x2;
} ring_entry_t;
/* ~6 KB of ring and ~80 KB of table (48 aircraft with their trails), taken
 * from PSRAM the first time the receiver is switched on -- never on a board
 * that cannot receive it, and never on one whose owner does not use it. Not
 * static: internal .bss of that size starves the boot-time DMA pool and the
 * board crash-loops (AGENTS.md, "Big static buffers"), and static PSRAM would
 * be held on every board for nothing. */
static ring_entry_t *s_ring;
static uint32_t s_head, s_tail;          /* head: sink writes, tail: poll writes */
static volatile uint32_t s_lost;

/* Addresses heard in self-checking frames, so the sink can accept the
 * address/parity replies that name them. Its own copy, written and read only
 * on the radio task: the table belongs to the UI task. */
#define KNOWN 64
static uint32_t s_known[KNOWN];
static unsigned s_known_n, s_known_next;

static bool known(void *ctx, uint32_t icao)
{
    (void)ctx;
    for (unsigned i = 0; i < s_known_n; i++) {
        if (s_known[i] == icao) {
            return true;
        }
    }
    return false;
}

static void remember(uint32_t icao)
{
    if (known(NULL, icao)) {
        return;
    }
    s_known[s_known_next] = icao;
    s_known_next = (s_known_next + 1) % KNOWN;
    if (s_known_n < KNOWN) {
        s_known_n++;
    }
}

static void sink(void *ctx, const uint8_t *chips, size_t n, int16_t rssi_x2)
{
    (void)ctx;
    adsb_frame_t f;
    uint32_t icao = 0;
    if (!adsb_from_chips(chips, n, FIRST_OFFSET, known, NULL, &f, &icao, NULL)) {
        return;
    }
    const int df = adsb_df(f.b);
    if (df == 11 || df == 17 || df == 18) {
        remember(icao);
    }

    const uint32_t head = __atomic_load_n(&s_head, __ATOMIC_RELAXED);
    const uint32_t tail = __atomic_load_n(&s_tail, __ATOMIC_ACQUIRE);
    if (head - tail >= RING) {
        s_lost = s_lost + 1;
        return;
    }
    ring_entry_t *e = &s_ring[head % RING];
    e->f = f;
    e->icao = icao;
    e->rssi_x2 = rssi_x2;
    __atomic_store_n(&s_head, head + 1, __ATOMIC_RELEASE);
}

/* --- UI task side ----------------------------------------------------------- */

#define CACHE 64
static unsigned s_cache_n, s_cache_next;
static volatile bool s_db_changed = true;

static adsb_table_t *s_table;
static bool s_wanted;
static uint32_t s_frames;
/* Frames per second over the last minute, for "N a minute". */
static uint16_t s_rate[60];
static uint32_t s_rate_sec;

bool svc_adsb_available(void)
{
    return board_lora_adsb_available();
}

bool svc_adsb_start(void)
{
    if (s_wanted) {
        return true;
    }
    if (!svc_adsb_available()) {
        return false;
    }
    if (!s_table) {
        s_table = heap_caps_calloc(1, sizeof *s_table, MALLOC_CAP_SPIRAM);
    }
    if (!s_ring) {
        s_ring = heap_caps_calloc(RING, sizeof *s_ring, MALLOC_CAP_SPIRAM);
    }
    if (!s_table || !s_ring) {
        return false;
    }
    adsb_table_reset(s_table);
    memset(s_rate, 0, sizeof s_rate);
    s_frames = 0;
    /* And what was still in the ring when the radio stopped: the receiver
     * task has gone, so nothing writes it. */
    __atomic_store_n(&s_tail, __atomic_load_n(&s_head, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    s_known_n = s_known_next = 0;
    s_db_changed = true;                   /* a card may have come in since */
    __atomic_store_n(&s_tail, __atomic_load_n(&s_head, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    s_lost = 0;
    s_wanted = true;
    /* A background claim: the app on screen takes the radio first, and the
     * status bar shows the receiver waiting meanwhile. */
    os_chip_claim(OS_CHIP_LORA, "traffic", true);
    const bool ok = board_lora_adsb_start(sink, NULL);
    LOGI("start: %s", ok ? "listening" : "receiver refused");
    return ok;
}

void svc_adsb_stop(void)
{
    if (!s_wanted) {
        return;
    }
    s_wanted = false;
    board_lora_adsb_stop();
    os_chip_release(OS_CHIP_LORA, "traffic");
    /* Off means off: what was heard is not kept to be shown as current
     * the next time somebody switches it on -- nor its rate, which read
     * "11 a minute" over an empty list after a stop. */
    adsb_table_reset(s_table);
    memset(s_rate, 0, sizeof s_rate);
    s_frames = 0;
    LOGI("stopped");
}

bool svc_adsb_running(void)
{
    return s_wanted;
}

svc_adsb_state_t svc_adsb_state(void)
{
    if (!s_wanted) {
        return SVC_ADSB_OFF;
    }
    /* An app on screen has the radio: the receiver waits and comes back. */
    return board_lora_adsb_listening() ? SVC_ADSB_LISTENING : SVC_ADSB_BUSY;
}

bool svc_adsb_reference(double *lat, double *lon)
{
    if (!svc_gnss_recent_fix(30000)) {
        return false;
    }
    gnss_state_t st;
    svc_gnss_state(&st);
    if (!st.valid) {
        return false;
    }
    *lat = st.lat;
    *lon = st.lon;
    return true;
}

void svc_adsb_poll(uint32_t now)
{
    (void)now;
    /* Nothing runs where nothing listens: on a board that cannot receive it, or
     * with the receiver off, this is one test and a return. */
    if (!s_table || (!s_wanted && __atomic_load_n(&s_head, __ATOMIC_ACQUIRE) ==
                                      __atomic_load_n(&s_tail, __ATOMIC_RELAXED))) {
        return;
    }
    /* One clock for the table: the frames' own. A caller's lv_tick and this
     * service's tick must not be mixed in one aircraft's timestamps. */
    const uint32_t t = now_ms();
    double rlat = 0;
    double rlon = 0;
    const bool ref = svc_adsb_reference(&rlat, &rlon);

    const uint32_t sec = t / 1000u;
    if (sec != s_rate_sec) {
        for (uint32_t s = s_rate_sec + 1; s <= sec && s - s_rate_sec <= 60; s++) {
            s_rate[s % 60] = 0;
        }
        s_rate_sec = sec;
    }

    const uint32_t head = __atomic_load_n(&s_head, __ATOMIC_ACQUIRE);
    uint32_t tail = __atomic_load_n(&s_tail, __ATOMIC_RELAXED);
    while (tail != head) {
        const ring_entry_t *e = &s_ring[tail % RING];
        adsb_msg_t m;
        if (s_wanted && adsb_decode(&e->f, e->icao, &m)) {
            adsb_table_ingest(s_table, &m, e->rssi_x2, t, ref, rlat, rlon);
            s_frames++;
            if (s_rate[sec % 60] < UINT16_MAX) {
                s_rate[sec % 60]++;
            }
        }
        tail++;
    }
    __atomic_store_n(&s_tail, tail, __ATOMIC_RELEASE);
    adsb_table_expire(s_table, t, SVC_ADSB_TTL_MS);
}

void svc_adsb_tick(void)
{
    if (s_wanted) {
        svc_adsb_poll(0);
    }
}

const adsb_table_t *svc_adsb_table(void)
{
    return s_table;
}

void svc_adsb_stats(svc_adsb_stats_t *out)
{
    memset(out, 0, sizeof *out);
    out->detections = board_lora_adsb_detections();
    out->frames = s_frames;
    for (int i = 0; i < 60; i++) {
        out->frames_min += s_rate[i];
    }
    out->lost = s_lost;
}

/* --- the database on the card (svc_adsb_db.c fetches it) ------------------ */

typedef struct {
    uint32_t icao;
    bool found;
    svc_adsb_info_t info;
} cache_t;
EXT_RAM_BSS_ATTR static cache_t s_cache[CACHE];
static uint32_t s_db_count;

void svc_adsb_db_changed(void)
{
    s_db_changed = true;
}

static FILE *db_open(uint32_t *count)
{
    FILE *f = os_save_recover(SVC_ADSB_DB_PATH) ? fopen(SVC_ADSB_DB_PATH, "rb") : NULL;
    if (!f) {
        return NULL;
    }
    uint8_t h[ADSB_DB_HEADER];
    const int64_t n = fread(h, 1, sizeof h, f) == sizeof h ? adsb_db_header_count(h) : -1;
    if (n <= 0) {
        fclose(f);
        return NULL;
    }
    *count = (uint32_t)n;
    return f;
}

/* A card can come and go, and the worker can replace the file: re-read the
 * header when told to, and forget every cached answer with it. */
/* --- the airlines, beside it --- */

#define OPS_CACHE 32
typedef struct {
    char code[4];
    bool found;
    adsb_operator_t op;
} ops_cache_t;
EXT_RAM_BSS_ATTR static ops_cache_t s_ops_cache[OPS_CACHE];
static unsigned s_ops_cache_n, s_ops_cache_next;
static uint32_t s_ops_count;

static FILE *ops_open(uint32_t *count)
{
    FILE *f = os_save_recover(SVC_ADSB_OPS_PATH) ? fopen(SVC_ADSB_OPS_PATH, "rb") : NULL;
    if (!f) {
        return NULL;
    }
    uint8_t h[ADSB_DB_HEADER];
    const int64_t n = fread(h, 1, sizeof h, f) == sizeof h ? adsb_ops_header_count(h) : -1;
    if (n <= 0) {
        fclose(f);
        return NULL;
    }
    *count = (uint32_t)n;
    return f;
}

static void db_refresh(void)
{
    if (!s_db_changed) {
        return;
    }
    s_db_changed = false;
    s_cache_n = s_cache_next = 0;
    s_ops_cache_n = s_ops_cache_next = 0;
    s_db_count = s_ops_count = 0;
    FILE *f = db_open(&s_db_count);
    if (f) {
        fclose(f);
    }
    f = ops_open(&s_ops_count);
    if (f) {
        fclose(f);
    }
}

uint32_t svc_adsb_ops_count(void)
{
    db_refresh();
    return s_ops_count;
}

bool svc_adsb_operator(const char *callsign, adsb_operator_t *out)
{
    char code[4];
    if (!adsb_callsign_designator(callsign, code)) {
        return false;
    }
    db_refresh();
    if (!s_ops_count) {
        return false;
    }
    for (unsigned i = 0; i < s_ops_cache_n; i++) {
        if (memcmp(s_ops_cache[i].code, code, 4) != 0) {
            continue;
        }
        if (s_ops_cache[i].found && out) {
            *out = s_ops_cache[i].op;
        }
        return s_ops_cache[i].found;
    }
    ops_cache_t c;
    memset(&c, 0, sizeof c);
    memcpy(c.code, code, 4);
    uint32_t n = 0;
    FILE *f = ops_open(&n);
    if (f) {
        uint32_t lo = 0;
        uint32_t hi = n;
        uint8_t r[ADSB_OPS_RECORD];
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            if (fseek(f, (long)(ADSB_DB_HEADER + (uint64_t)mid * ADSB_OPS_RECORD), SEEK_SET) != 0 ||
                fread(r, 1, sizeof r, f) != sizeof r) {
                break;
            }
            const int cmp = memcmp(r, code, 3);
            if (cmp == 0) {
                c.found = true;
                adsb_ops_unpack(r, &c.op);
                break;
            }
            if (cmp < 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        fclose(f);
    }
    s_ops_cache[s_ops_cache_next] = c;
    s_ops_cache_next = (s_ops_cache_next + 1) % OPS_CACHE;
    if (s_ops_cache_n < OPS_CACHE) {
        s_ops_cache_n++;
    }
    if (c.found && out) {
        *out = c.op;
    }
    return c.found;
}

uint32_t svc_adsb_db_count(void)
{
    db_refresh();
    return s_db_count;
}

bool svc_adsb_lookup(uint32_t icao, svc_adsb_info_t *out)
{
    db_refresh();
    if (!s_db_count) {
        return false;
    }
    for (unsigned i = 0; i < s_cache_n; i++) {
        if (s_cache[i].icao != icao) {
            continue;
        }
        if (s_cache[i].found && out) {
            *out = s_cache[i].info;
        }
        return s_cache[i].found;
    }
    cache_t c = {.icao = icao};
    uint32_t n = 0;
    FILE *f = db_open(&n);
    if (f) {
        uint32_t lo = 0;
        uint32_t hi = n;
        uint8_t r[ADSB_DB_RECORD];
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            if (fseek(f, (long)(ADSB_DB_HEADER + (uint64_t)mid * ADSB_DB_RECORD), SEEK_SET) != 0 ||
                fread(r, 1, sizeof r, f) != sizeof r) {
                break;
            }
            adsb_db_entry_t e;
            adsb_db_unpack(r, &e);
            if (e.icao == icao) {
                c.found = true;
                c.info.military = e.military;
                memcpy(c.info.reg, e.reg, sizeof c.info.reg);
                memcpy(c.info.type, e.type, sizeof c.info.type);
                memcpy(c.info.desc, e.desc, sizeof c.info.desc);
                break;
            }
            if (e.icao < icao) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        fclose(f);
    }
    s_cache[s_cache_next] = c;
    s_cache_next = (s_cache_next + 1) % CACHE;
    if (s_cache_n < CACHE) {
        s_cache_n++;
    }
    if (c.found && out) {
        *out = c.info;
    }
    return c.found;
}
