/*
 * os_rf.h: sessions over board_radio.h.
 *
 * A session is a task, a ring and the board's receiver. The task starts the
 * receiver, polls it every millisecond (the CC1101's 64-byte FIFO holds ~5 ms
 * at 100 kbps) and turns each packet into a record in the ring; the app's
 * os_rf_read() takes them out. One session per radio; two run at once on a
 * board with the keyboard's CC1101 beside its LoRa chip. On a radio without
 * a wM-Bus modem, FRAME wM-Bus is a PACKET receiver whose packets the task
 * decodes (os_rf_wmbus.h) before they reach the ring.
 *
 * IQ is the co-processor (svc_sdr's raw bursts), the last radio in the list
 * where svc_sdr has a source, and the LR2021 (board_iq.h), whose stream the
 * board's own task cuts into bursts (os_rf_cut.h) while the session's only
 * watches over it. The bursts are up to 64 KiB, too much to copy
 * inside the ring's lock (below), so the ring carries each burst's header and
 * the number of a slot -- one of plan.slots burst-sized buffers, filled and
 * emptied in order -- and the samples are copied in and out with the lock
 * free. The task owns the slot after the last one queued; the reader the
 * oldest.
 *
 * THE RING'S LOCK IS A SPINLOCK on the device, not a mutex: os_appload deletes
 * an app's tasks before it closes the app's session, and a task deleted while
 * it held a mutex would leave the radio task waiting on it forever. A task
 * cannot be deleted inside a critical section. The simulator has no critical
 * sections and keeps app threads alive, so a mutex serves there.
 */
#include "os_rf.h"

#include <limits.h>
#include <string.h>

#include "board_iq.h"
#include "board_radio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifdef ESP_PLATFORM
#include "freertos/idf_additions.h"
#endif
#include "os_rf_check.h"
#include "os_rf_cut.h"
#include "os_rf_iq.h"
#include "os_rf_pulses.h"
#include "os_rf_ring.h"
#include "os_rf_wmbus.h"
#include "os_svc.h"
#include "os_update.h"
#include "svc_sdr.h"

static const char *TAG = "os_rf";

#define STACK_BYTES 6144
#define TASK_PRIO 10
#define IQ_TASK_PRIO 3

struct os_rf_session {
    board_radio_chip_t chip;
    board_radio_rx_cfg_t cfg;
    uint32_t decode;      /* wM-Bus modes decoded from packets; 0 = none */
    uint8_t proto_mode;   /* the cfg's, for the modem's frames */
    os_rf_ring_t ring;
    uint8_t *ring_buf;
    SemaphoreHandle_t avail; /* given when a record goes in */
    SemaphoreHandle_t done;  /* given by the task as it ends */
#ifndef ESP_PLATFORM
    SemaphoreHandle_t mutex;
#endif
    volatile bool stop;
    volatile bool tune;
    volatile uint32_t tune_hz;
    uint32_t freq_hz;
    uint32_t pending_lost;
    os_rf_stats_t stats;
    /* STOPPED is kept out of the ring, so a full ring cannot lose it. */
    bool stopped;
    bool stopped_read;
    uint16_t stopped_status;
    int64_t stopped_us;

    /* IQ */
    bool iq;
    os_rf_iq_plan_t plan;
    uint8_t *slots;
    uint32_t slot_wr;        /* the task's next slot; the reader's is in each record */
    uint32_t slots_used;     /* queued, not yet read */
    volatile bool at_set;
    volatile uint32_t at;

    /* IQ on the LR2021: this one is the board's stream task's */
    bool cuts;
    uint8_t gain;
    os_rf_cut_t cut;

    /* PULSES */
    bool pulses;
    os_rf_pulses_t pz;
    int32_t *pz_buf;
    uint32_t pz_dropped;
};

#ifdef ESP_PLATFORM
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; /* every session's ring */
#define RING_LOCK(s) taskENTER_CRITICAL(&s_mux)
#define RING_UNLOCK(s) taskEXIT_CRITICAL(&s_mux)
#else
#define RING_LOCK(s) xSemaphoreTake((s)->mutex, portMAX_DELAY)
#define RING_UNLOCK(s) xSemaphoreGive((s)->mutex)
#endif

/* The open sessions, by board_radio_chip_t. Opened and closed from one task
 * at a time: the app's, or the loader's as it closes the app. */
#define CHIPS 6
_Static_assert((int)OS_RF_CHIP_C5 < CHIPS, "the co-processor has its slot");
static os_rf_session_t *s_open[CHIPS];

/* By address only: a closed session's memory is freed, never read. */
static bool is_open(const os_rf_session_t *s)
{
    for (int i = 0; s && i < CHIPS; i++) {
        if (s_open[i] == s) {
            return true;
        }
    }
    return false;
}

/* ---- the radios ---- */

/* The co-processor is not one of board_radio's chips: it comes after them, and
 * takes the C6's slot whichever it is. */
#define CHIP_IQ ((board_radio_chip_t)OS_RF_CHIP_C6)

static board_radio_chip_t chip_at(int index)
{
    board_radio_chip_t chips[4];
    const size_t n = board_radio_list(chips, sizeof chips / sizeof chips[0]);
    if (index >= 0 && (size_t)index < n) {
        return chips[index];
    }
    return index >= 0 && (size_t)index == n && svc_sdr_supported() ? CHIP_IQ : BOARD_RADIO_NONE;
}

int os_rf_count(void)
{
    board_radio_chip_t chips[4];
    return (int)board_radio_list(chips, sizeof chips / sizeof chips[0]) + (svc_sdr_supported() ? 1 : 0);
}

/* The board's co-processor as svc_sdr tells it, its views fastest first. Its
 * lower band only: 5 GHz does not fit the API's 32 bits of Hz. */
static os_rf_iq_radio_t iq_radio(void)
{
    const svc_sdr_chip_t *c = svc_sdr_chip();
    os_rf_iq_radio_t r = {.chip = c->c5 ? OS_RF_CHIP_C5 : OS_RF_CHIP_C6, .name = c->name,
        .lo_hz = c->band[0].lo_khz * 1000u, .hi_hz = c->band[0].hi_khz * 1000u, .gain_max = c->gain_max,
        .samples_quick = c->samples_quick};
    static const svc_sdr_view_t ORDER[] = {SVC_SDR_VIEW_40, SVC_SDR_VIEW_20, SVC_SDR_VIEW_10};
    for (size_t i = 0; i < sizeof ORDER / sizeof ORDER[0]; i++) {
        svc_sdr_view_info_t v;
        if (svc_sdr_view_info(ORDER[i], &v)) {
            r.view[r.n++] =
                (os_rf_iq_view_t){.rate_hz = v.rate_hz, .flat_hz = v.flat_hz, .rate = v.rate, .filter = v.filter};
        }
    }
    return r;
}

bool os_rf_info(int index, os_rf_info_t *info)
{
    const board_radio_chip_t chip = chip_at(index);
    board_radio_caps_t caps;
    if (!info || info->size < sizeof(uint32_t) || chip == BOARD_RADIO_NONE ||
        (chip != CHIP_IQ && !board_radio_caps(chip, &caps))) {
        return false;
    }
    const uint32_t size = info->size;
    os_rf_info_t full;
    if (chip == CHIP_IQ) {
        const os_rf_iq_radio_t r = iq_radio();
        os_rf_iq_info(&r, &full);
    } else {
        os_rf_info_from_caps(chip, &caps, &full);
    }
    memcpy(info, &full, size < sizeof full ? size : sizeof full);
    info->size = size;
    return true;
}

/* ---- the session's task ---- */

static void put(os_rf_session_t *s, os_rf_rec_t *rec, const void *payload, uint32_t plen)
{
    rec->size = sizeof *rec;
    rec->bytes = plen;
    RING_LOCK(s);
    rec->lost = s->pending_lost;
    const bool ok = os_rf_ring_put(&s->ring, rec, sizeof *rec, payload, plen);
    if (ok) {
        s->pending_lost = 0;
        s->stats.records++;
        s->stats.ring_peak = s->ring.peak;
    } else {
        s->pending_lost++;
        s->stats.lost++;
    }
    RING_UNLOCK(s);
    if (ok) {
        xSemaphoreGive(s->avail);
    }
}

/* A burst from the assembler (os_rf_pulses.h), on the session's task. */
static void on_burst(const int32_t *runs, uint32_t n, bool more, float rssi_peak, float noise, int64_t t_us,
    void *ctx)
{
    os_rf_session_t *s = (os_rf_session_t *)ctx;
    os_rf_rec_t rec = {0};
    rec.type = OS_RF_REC_PULSES;
    rec.t_us = t_us;
    rec.freq_hz = s->freq_hz;
    rec.rssi_x2 = rssi_peak > OS_RF_PULSES_NO_RSSI ? (int16_t)(rssi_peak * 2.0f) : INT16_MIN;
    rec.noise_x2 = noise > OS_RF_PULSES_NO_RSSI ? (int16_t)(noise * 2.0f) : INT16_MIN;
    rec.pulse_more = more ? 1u : 0u;
    rec.pulse_dropped = s->pz_dropped;
    put(s, &rec, runs, n * (uint32_t)sizeof(int32_t));
}

static uint16_t rec_type(board_radio_rx_kind_t kind)
{
    switch (kind) {
    case BOARD_RADIO_RX_WMBUS:
        return OS_RF_REC_FRAME;
    case BOARD_RADIO_RX_LORA:
        return OS_RF_REC_LORA;
    default:
        return OS_RF_REC_PACKET;
    }
}

static void on_packet(const board_radio_packet_t *p, void *ctx)
{
    os_rf_session_t *s = (os_rf_session_t *)ctx;
    if (s->pulses) {
        const float rssi = p->rssi_x2 == INT16_MIN ? OS_RF_PULSES_NO_RSSI : (float)p->rssi_x2 / 2.0f;
        s->pz_dropped = p->dropped;
        for (uint32_t i = 0; i < p->len / sizeof(int32_t); i++) {
            int32_t run;
            memcpy(&run, p->data + i * sizeof(int32_t), sizeof run);
            os_rf_pulses_feed(&s->pz, run, rssi, p->t_us);
        }
        return;
    }
    if (p->lora_bad) {
        RING_LOCK(s);
        s->stats.bad++;
        RING_UNLOCK(s);
        return;
    }
    os_rf_rec_t rec = {0};
    rec.type = rec_type(s->cfg.kind);
    rec.t_us = p->t_us;
    rec.freq_hz = s->freq_hz;
    rec.rssi_x2 = p->rssi_x2;
    rec.lqi = p->lqi;
    rec.crc_bad = p->crc_bad;
    rec.snr_x4 = p->snr_x4;
    rec.lora_sf = p->lora_sf;
    rec.lora_cr = p->lora_cr;
    rec.lora_crc = p->lora_crc;
    if (rec.type == OS_RF_REC_FRAME) {
        rec.proto_mode = s->proto_mode;
    }
    if (!s->decode) {
        put(s, &rec, p->data, p->len);
        return;
    }
    uint8_t frame[256];
    os_rf_wmbus_frame_t f;
    if (!os_rf_wmbus_decode(p->data, p->len, s->decode, frame, sizeof frame, &f)) {
        return;
    }
    rec.type = OS_RF_REC_FRAME;
    rec.crc_bad = f.crc_bad;
    rec.proto_mode = f.mode;
    put(s, &rec, frame, f.len);
}

static void started(os_rf_session_t *s)
{
    os_rf_rec_t rec = {0};
    rec.type = OS_RF_REC_STARTED;
    rec.t_us = esp_timer_get_time();
    rec.freq_hz = s->freq_hz;
    rec.rssi_x2 = INT16_MIN;
    put(s, &rec, NULL, 0);
}

static os_rf_err_t err_of(board_radio_err_t e)
{
    switch (e) {
    case BOARD_RADIO_OK:
        return OS_RF_OK;
    case BOARD_RADIO_E_GONE:
        return OS_RF_E_NO_RADIO;
    case BOARD_RADIO_E_BUSY:
        return OS_RF_E_BUSY;
    default:
        return OS_RF_E_FAILED;
    }
}

static void stopped(os_rf_session_t *s, os_rf_err_t e)
{
    ESP_LOGW(TAG, "receiver stopped: %d", (int)e);
    RING_LOCK(s);
    s->stopped = true;
    s->stopped_status = (uint16_t)e;
    s->stopped_us = esp_timer_get_time();
    RING_UNLOCK(s);
    xSemaphoreGive(s->avail);
}

/* The task's last act: the session is whoever closes it's from here on. */
static void session_over(os_rf_session_t *s)
{
    xSemaphoreGive(s->done);
#ifdef ESP_PLATFORM
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

static void session_task(void *arg)
{
    os_rf_session_t *s = (os_rf_session_t *)arg;
    board_radio_err_t e = board_radio_rx_start(s->chip, &s->cfg, &s->stop);
    if (e == BOARD_RADIO_OK) {
        started(s);
        while (!s->stop) {
            if (s->tune) {
                s->tune = false;
                board_radio_rx_stop(s->chip);
                if (s->pulses) {
                    os_rf_pulses_flush(&s->pz);
                }
                s->cfg.freq_hz = s->tune_hz;
                s->freq_hz = s->tune_hz;
                s->stats.restarts++;
                e = board_radio_rx_start(s->chip, &s->cfg, &s->stop);
                if (e != BOARD_RADIO_OK) {
                    break;
                }
                started(s);
            }
            e = board_radio_rx_poll(s->chip, on_packet, s);
            if (e != BOARD_RADIO_OK) {
                break;
            }
            if (s->pulses) {
                os_rf_pulses_tick(&s->pz, esp_timer_get_time());
            }
            vTaskDelay(1);
        }
        board_radio_rx_stop(s->chip);
    }
    if (e != BOARD_RADIO_OK && !s->stop) {
        stopped(s, err_of(e));
    }
    session_over(s);
}

/* ---- the co-processor's bursts ---- */

static void lose(os_rf_session_t *s, uint32_t k)
{
    RING_LOCK(s);
    s->pending_lost += k;
    s->stats.lost += k;
    RING_UNLOCK(s);
}

/* The burst in the task's slot goes to the reader, or is lost. */
static void iq_put(os_rf_session_t *s, os_rf_rec_t rec)
{
    rec.size = sizeof rec;
    rec.type = OS_RF_REC_IQ;
    rec.t_us = esp_timer_get_time();
    rec.iq_rate_hz = s->plan.rate_hz;
    const uint32_t slot = s->slot_wr;
    bool ok = false;
    RING_LOCK(s);
    rec.lost = s->pending_lost;
    if (s->slots_used < s->plan.slots) {
        ok = os_rf_ring_put(&s->ring, &rec, sizeof rec, &slot, sizeof slot);
    }
    if (ok) {
        s->slots_used++;
        s->slot_wr = (slot + 1u) % s->plan.slots;
        s->pending_lost = 0;
        s->stats.records++;
        s->stats.ring_peak = s->slots_used * s->plan.slot_bytes;
    } else {
        s->pending_lost++;
        s->stats.lost++;
    }
    RING_UNLOCK(s);
    if (ok) {
        xSemaphoreGive(s->avail);
    }
}

/* Is the task's slot free to fill? */
static bool iq_slot_free(os_rf_session_t *s)
{
    RING_LOCK(s);
    const bool free_ = s->slots_used < s->plan.slots;
    RING_UNLOCK(s);
    return free_;
}

static os_rf_err_t iq_err(svc_sdr_state_t st)
{
    switch (st) {
    case SVC_SDR_RUNNING:
        return OS_RF_OK;
    case SVC_SDR_NO_WIFI:
        return OS_RF_E_BUSY;
    case SVC_SDR_NO_CHIP:
        return OS_RF_E_MODE;
    default:
        return OS_RF_E_FAILED;
    }
}

/* Far enough ahead of the co-processor's clock for a request to reach it. */
#define IQ_LEAD_TICKS (RID_LINK_SDR_CLOCK_HZ / 200u) /* 5 ms */

/* Where an IQ session's bursts stand: the request, and the grid's next time. */
typedef struct {
    rid_link_sdr_req_t req;
    bool timed;     /* `next` is the next burst's time */
    uint32_t next;
    unsigned failures;
} iq_run_t;

static os_rf_err_t iq_enter(os_rf_session_t *s)
{
    os_rf_err_t e = iq_err(svc_sdr_iq_enter(s->plan.long_bursts));
    if (e == OS_RF_OK && !(svc_sdr_iq_features() & RID_LINK_FEAT_SDR_LONG) &&
        (s->plan.long_bursts || s->plan.period)) {
        /* A co-processor pinned to an image without the long mode or the clock. */
        e = s->plan.long_bursts ? OS_RF_E_SAMPLES : OS_RF_E_MODE;
    }
    return e;
}

/* What the app asked for since the last burst: a frequency, a time. */
static void iq_requests(os_rf_session_t *s, iq_run_t *r)
{
    if (s->tune) {
        s->tune = false;
        s->freq_hz = s->tune_hz;
        r->req.centre_khz = (s->tune_hz + 500u) / 1000u;
        s->stats.restarts++;
        started(s);
    }
    if (s->at_set) {
        s->at_set = false;
        r->next = s->at;
        r->timed = true;
    }
}

/* A timed burst the co-processor did not take. Too far ahead: wait here and
 * ask again. Its time gone: the grid moves on past the clock and every burst
 * it skips is lost; without a period the timing ends there. */
static void iq_not_taken(os_rf_session_t *s, iq_run_t *r, const rid_link_sdr_cap_t *cap)
{
    if (cap->flags & RID_LINK_SDR_EARLY) {
        const uint32_t ahead_ms = (r->next - cap->now) / (RID_LINK_SDR_CLOCK_HZ / 1000u);
        vTaskDelay(pdMS_TO_TICKS(ahead_ms > 300u ? ahead_ms - 300u : 1u));
        return;
    }
    uint32_t skipped = 1;
    if (!s->plan.period) {
        r->timed = false;
    } else {
        r->next += s->plan.period;
        while ((int32_t)(r->next - cap->now) < (int32_t)IQ_LEAD_TICKS) {
            r->next += s->plan.period;
            skipped++;
        }
    }
    lose(s, skipped);
}

/* One burst into the task's slot, and on to the reader. OS_RF_OK to go on. */
static os_rf_err_t iq_once(os_rf_session_t *s, iq_run_t *r)
{
    if (!iq_slot_free(s)) {
        /* The app has every slot. On a grid, its burst is lost: counted. */
        if (r->timed && s->plan.period) {
            r->next += s->plan.period;
            lose(s, 1);
            vTaskDelay(pdMS_TO_TICKS(s->plan.period / (RID_LINK_SDR_CLOCK_HZ / 1000u)) + 1);
        } else {
            vTaskDelay(1);
        }
        return OS_RF_OK;
    }
    r->req.flags = r->timed ? RID_LINK_SDR_AT : 0;
    r->req.at = r->timed ? r->next : 0;
    int16_t *iq = (int16_t *)(s->slots + (size_t)s->slot_wr * s->plan.slot_bytes);
    rid_link_sdr_cap_t cap;
    if (!svc_sdr_iq_burst(&r->req, &cap, iq)) {
        if (++r->failures >= 5) {
            return OS_RF_E_FAILED;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
        return OS_RF_OK;
    }
    r->failures = 0;
    if (cap.n == 0) {
        iq_not_taken(s, r, &cap);
        return OS_RF_OK;
    }
    /* I - jQ: the C6 delivers the spectrum mirrored (rid_link.h). */
    for (uint32_t i = 0; i < cap.n; i++) {
        iq[2 * i + 1] = (int16_t)-iq[2 * i + 1];
    }
    iq_put(s, (os_rf_rec_t){.bytes = (uint32_t)cap.n * 4u,
                  .freq_hz = cap.lo_khz * 1000u,
                  .rssi_x2 = INT16_MIN,
                  .iq_t = cap.t_trig,
                  .iq_gain_min = cap.gain_min,
                  .iq_gain_max = cap.gain_max,
                  .iq_clipped = cap.clipped});
    if (s->plan.period) {
        r->next = (r->timed ? r->next : cap.t_trig) + s->plan.period;
        r->timed = true;
    } else {
        r->timed = false;
        vTaskDelay(1); /* back to back, but the rest of core 1 gets its turn */
    }
    return OS_RF_OK;
}

static void iq_task(void *arg)
{
    os_rf_session_t *s = (os_rf_session_t *)arg;
    os_update_before_coproc(&s->stop);
    os_rf_err_t e = s->stop ? OS_RF_OK : iq_enter(s);
    if (e == OS_RF_OK) {
        started(s);
        iq_run_t r = {.req = s->plan.req};
        while (!s->stop && e == OS_RF_OK) {
            iq_requests(s, &r);
            e = iq_once(s, &r);
        }
    }
    svc_sdr_iq_release();
    if (e != OS_RF_OK && !s->stop) {
        stopped(s, e);
    }
    session_over(s);
}

/* ---- the LR2021's bursts ---- */

static int16_t *cut_slot(void *ctx)
{
    os_rf_session_t *s = (os_rf_session_t *)ctx;
    return iq_slot_free(s) ? (int16_t *)(s->slots + (size_t)s->slot_wr * s->plan.slot_bytes) : NULL;
}

static void cut_put(void *ctx, uint32_t t, uint16_t clipped)
{
    os_rf_session_t *s = (os_rf_session_t *)ctx;
    const float dbm = board_iq_rssi();
    iq_put(s, (os_rf_rec_t){.bytes = s->plan.slot_bytes,
                  .freq_hz = s->freq_hz,
                  .rssi_x2 = dbm > -127.0f ? (int16_t)(dbm * 2.0f) : INT16_MIN,
                  .iq_t = t,
                  .iq_gain_min = s->gain,
                  .iq_gain_max = s->gain,
                  .iq_clipped = clipped});
}

static void cut_lose(void *ctx, uint32_t bursts)
{
    lose((os_rf_session_t *)ctx, bursts);
}

/* On the board's stream task, which has 2 ms between its reads: samples into
 * the slot, and nothing that waits. */
static void on_iq(const int8_t *iq, size_t bytes, uint32_t hz, bool first, void *ctx)
{
    os_rf_session_t *s = (os_rf_session_t *)ctx;
    const uint32_t n = (uint32_t)(bytes / 2u);
    if (first) {
        os_rf_cut_start(&s->cut, (uint32_t)esp_timer_get_time() - n * OS_RF_CUT_TICKS);
        s->freq_hz = hz;
        started(s);
    }
    if (s->at_set) {
        s->at_set = false;
        os_rf_cut_at(&s->cut, s->at);
    }
    os_rf_cut_feed(&s->cut, iq, n);
}

static void cut_task(void *arg)
{
    os_rf_session_t *s = (os_rf_session_t *)arg;
    os_rf_err_t e = board_iq_start(s->tune_hz, s->gain, on_iq, s) ? OS_RF_OK : OS_RF_E_BUSY;
    uint32_t restarts = 0;
    while (!s->stop && e == OS_RF_OK) {
        if (s->tune) {
            s->tune = false;
            board_iq_tune(s->tune_hz);
            s->stats.restarts++;
        }
        const uint32_t cuts = board_iq_restarts();
        s->stats.restarts += cuts - restarts;
        restarts = cuts;
        if (board_iq_state() == BOARD_IQ_FAILED) {
            e = OS_RF_E_FAILED;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    board_iq_stop();
    if (e != OS_RF_OK && !s->stop) {
        stopped(s, e);
    }
    session_over(s);
}

/* ---- open, tune, close ---- */

static void session_free(os_rf_session_t *s)
{
    if (s->avail) {
        vSemaphoreDelete(s->avail);
    }
    if (s->done) {
        vSemaphoreDelete(s->done);
    }
#ifndef ESP_PLATFORM
    if (s->mutex) {
        vSemaphoreDelete(s->mutex);
    }
#endif
    heap_caps_free(s->ring_buf);
    heap_caps_free(s->slots);
    heap_caps_free(s->pz_buf);
    heap_caps_free(s);
}

/* An IQ session's ring: a header per slot, and room for STARTED records. */
static uint32_t headers_bytes(uint32_t slots)
{
    const uint32_t ring = (slots + 16u) * (uint32_t)(sizeof(uint32_t) + sizeof(os_rf_rec_t) + sizeof(uint32_t));
    return ring < OS_RF_RING_MIN ? OS_RF_RING_MIN : ring;
}

os_rf_err_t os_rf_open(int index, const os_rf_cfg_t *cfg, os_rf_session_t **out)
{
    if (!out) {
        return OS_RF_E_ARG;
    }
    *out = NULL;
    if (!cfg || cfg->size < 2 * sizeof(uint32_t)) {
        return OS_RF_E_ARG;
    }
    const board_radio_chip_t chip = chip_at(index);
    board_radio_caps_t caps;
    if (chip == BOARD_RADIO_NONE || (unsigned)chip >= CHIPS || (chip != CHIP_IQ && !board_radio_caps(chip, &caps))) {
        return OS_RF_E_NO_RADIO;
    }
    if (s_open[chip]) {
        return OS_RF_E_BUSY;
    }
    /* An app built against an older os_rf_cfg_t has fields missing at the
     * end: they read as zero. */
    os_rf_cfg_t full = {0};
    memcpy(&full, cfg, cfg->size < sizeof full ? cfg->size : sizeof full);
    board_radio_rx_cfg_t bcfg = {0};
    uint32_t ring = 0;
    uint32_t decode = 0;
    os_rf_iq_plan_t plan = {0};
    if (chip == CHIP_IQ) {
        const os_rf_iq_radio_t r = iq_radio();
        const os_rf_err_t e = os_rf_iq_check(&r, &full, &plan);
        if (e != OS_RF_OK) {
            return e;
        }
        ring = headers_bytes(plan.slots);
    } else if (full.mode == OS_RF_IQ) {
        const os_rf_err_t e = os_rf_cut_check(&caps, &full, &plan.slots);
        if (e != OS_RF_OK) {
            return e;
        }
        plan.slot_bytes = full.iq_samples * 4u;
        plan.rate_hz = full.iq_rate_hz;
        plan.period = full.iq_period_ticks;
        bcfg.freq_hz = full.freq_hz;
        ring = headers_bytes(plan.slots);
    } else {
        const os_rf_err_t e = os_rf_check(&caps, &full, &bcfg, &ring, &decode);
        if (e != OS_RF_OK) {
            return e;
        }
    }

    os_rf_session_t *s = (os_rf_session_t *)heap_caps_calloc(1, sizeof *s, MALLOC_CAP_SPIRAM);
    if (!s) {
        return OS_RF_E_NO_MEMORY;
    }
    s->chip = chip;
    s->cfg = bcfg;
    s->decode = decode;
    s->proto_mode = full.mode == OS_RF_FRAME ? full.proto_mode : 0;
    s->freq_hz = chip == CHIP_IQ ? plan.req.centre_khz * 1000u : bcfg.freq_hz;
    s->stats.size = sizeof s->stats;
    s->iq = full.mode == OS_RF_IQ;
    s->cuts = s->iq && chip != CHIP_IQ;
    s->plan = plan;
    if (s->cuts) {
        s->gain = full.iq_gain;
        s->tune_hz = full.freq_hz;
        const os_rf_cut_out_t out_fns = {.slot = cut_slot, .put = cut_put, .lose = cut_lose, .ctx = s};
        os_rf_cut_init(&s->cut, &out_fns, full.iq_samples, OS_RF_CUT_TICKS, plan.period);
    }
    if (s->iq) {
        s->slots = (uint8_t *)heap_caps_malloc((size_t)plan.slots * plan.slot_bytes, MALLOC_CAP_SPIRAM);
        if (!s->slots) {
            session_free(s);
            return OS_RF_E_NO_MEMORY;
        }
    }
    s->pulses = full.mode == OS_RF_PULSES;
    if (s->pulses) {
        const uint32_t runs = full.pulse_max ? full.pulse_max : OS_RF_PULSE_RUNS_DEFAULT;
        s->pz_buf = (int32_t *)heap_caps_malloc(runs * sizeof(int32_t), MALLOC_CAP_SPIRAM);
        if (!s->pz_buf) {
            session_free(s);
            return OS_RF_E_NO_MEMORY;
        }
        os_rf_pulses_init(&s->pz, full.pulse_gap_us, full.pulse_squelch_db, full.pulse_min_us, runs, s->pz_buf,
            on_burst, s);
    }
    s->ring_buf = (uint8_t *)heap_caps_malloc(ring, MALLOC_CAP_SPIRAM);
    s->avail = xSemaphoreCreateBinary();
    s->done = xSemaphoreCreateBinary();
#ifndef ESP_PLATFORM
    s->mutex = xSemaphoreCreateMutex();
    const bool locks = s->mutex != NULL;
#else
    const bool locks = true;
#endif
    if (!s->ring_buf || !s->avail || !s->done || !locks) {
        session_free(s);
        return OS_RF_E_NO_MEMORY;
    }
    os_rf_ring_init(&s->ring, s->ring_buf, ring);
    /* The co-processor is one holder's at a time, and never the sweep's then. */
    if (chip == CHIP_IQ && !svc_sdr_iq_claim()) {
        session_free(s);
        return OS_RF_E_BUSY;
    }
    /* IQ BELOW THE LVGL TASK, as the sweep is: a burst's reads keep the link
     * for up to ~45 ms, and the timing is the co-processor's, not this task's. */
    TaskFunction_t fn = s->iq ? iq_task : session_task;
    if (s->cuts) {
        fn = cut_task;
    }
    const unsigned prio = s->iq ? IQ_TASK_PRIO : TASK_PRIO;
#ifdef ESP_PLATFORM
    const BaseType_t made = xTaskCreatePinnedToCoreWithCaps(fn, "os_rf", STACK_BYTES, s, prio, NULL, 1, MALLOC_CAP_SPIRAM);
#else
    const int made = xTaskCreatePinnedToCore(fn, "os_rf", STACK_BYTES, s, prio, NULL, 1);
#endif
    if (made != pdPASS) {
        if (chip == CHIP_IQ) {
            svc_sdr_iq_release();
        }
        session_free(s);
        return OS_RF_E_NO_MEMORY;
    }
    s_open[chip] = s;
    *out = s;
    return OS_RF_OK;
}

os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t freq_hz)
{
    if (is_open(s) && s->chip == CHIP_IQ) {
        const os_rf_iq_radio_t r = iq_radio();
        if (!os_rf_iq_freq_ok(&r, freq_hz)) {
            return OS_RF_E_FREQ;
        }
        s->tune_hz = freq_hz;
        s->tune = true;
        return OS_RF_OK;
    }
    board_radio_caps_t caps;
    if (!is_open(s) || !board_radio_caps(s->chip, &caps)) {
        return OS_RF_E_ARG;
    }
    bool ok = false;
    for (uint8_t i = 0; i < caps.band_count; i++) {
        ok = ok || (freq_hz >= caps.band_lo[i] && freq_hz <= caps.band_hi[i]);
    }
    if (!ok) {
        return OS_RF_E_FREQ;
    }
    s->tune_hz = freq_hz;
    s->tune = true;
    return OS_RF_OK;
}

os_rf_err_t os_rf_iq_at(os_rf_session_t *s, uint32_t iq_t)
{
    if (!is_open(s)) {
        return OS_RF_E_ARG;
    }
    if (!s->iq) {
        return OS_RF_E_MODE;
    }
    s->at = iq_t;
    s->at_set = true;
    return OS_RF_OK;
}

bool os_rf_wifi_on(void)
{
    return os_radio_on(OS_RADIO_WIFI);
}

void os_rf_wifi_off(void)
{
    os_radio_pause(OS_RADIO_WIFI);
}

void os_rf_close(os_rf_session_t *s)
{
    if (!is_open(s)) {
        return;
    }
    s->stop = true;
    xSemaphoreTake(s->done, portMAX_DELAY);
    s_open[s->chip] = NULL;
    session_free(s);
}

/* ---- reading ---- */

bool os_rf_read(os_rf_session_t *s, os_rf_rec_t *rec, void *buf, size_t cap, uint32_t timeout_ms)
{
    if (!is_open(s) || !rec || rec->size < sizeof(uint32_t) || (cap && !buf)) {
        return false;
    }
    const uint32_t size = rec->size;
    /* The semaphore says only that something went in since it was last
     * taken -- possibly a record an earlier read already took -- so wait on
     * it until the deadline, looking at the ring each time. */
    const int64_t deadline = timeout_ms == UINT32_MAX ? INT64_MAX : esp_timer_get_time() + 1000LL * timeout_ms;
    for (;;) {
        os_rf_rec_t r = {0};
        uint32_t plen = 0;
        uint32_t slot = UINT32_MAX;
        RING_LOCK(s);
        bool got = s->iq ? os_rf_ring_get(&s->ring, &r, sizeof r, &slot, sizeof slot, &plen)
                         : os_rf_ring_get(&s->ring, &r, sizeof r, buf, (uint32_t)cap, &plen);
        if (!got && s->stopped && !s->stopped_read) {
            s->stopped_read = true;
            r.type = OS_RF_REC_STOPPED;
            r.status = s->stopped_status;
            r.t_us = s->stopped_us;
            r.freq_hz = s->freq_hz;
            r.rssi_x2 = INT16_MIN;
            r.lost = s->pending_lost;
            got = true;
        }
        RING_UNLOCK(s);
        if (got && s->iq && r.type == OS_RF_REC_IQ) {
            /* The samples outside the lock: the slot is the reader's until
             * it is given back. */
            if (cap) {
                memcpy(buf, s->slots + (size_t)slot * s->plan.slot_bytes, cap < r.bytes ? cap : r.bytes);
            }
            RING_LOCK(s);
            s->slots_used--;
            RING_UNLOCK(s);
        }
        if (got) {
            r.size = size;
            memcpy(rec, &r, size < sizeof r ? size : sizeof r);
            return true;
        }
        const int64_t left_us = deadline - esp_timer_get_time();
        if (timeout_ms == 0 || left_us <= 0) {
            return false;
        }
        const TickType_t wait = deadline == INT64_MAX ? portMAX_DELAY : pdMS_TO_TICKS((left_us + 999) / 1000);
        xSemaphoreTake(s->avail, wait ? wait : 1);
    }
}

void os_rf_stats(os_rf_session_t *s, os_rf_stats_t *st)
{
    if (!is_open(s) || !st || st->size < sizeof(uint32_t)) {
        return;
    }
    const uint32_t size = st->size;
    RING_LOCK(s);
    os_rf_stats_t now = s->stats;
    RING_UNLOCK(s);
    now.size = size;
    memcpy(st, &now, size < sizeof now ? size : sizeof now);
}
