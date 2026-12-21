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
 * THE RING'S LOCK IS A SPINLOCK on the device, not a mutex: os_appload deletes
 * an app's tasks before it closes the app's session, and a task deleted while
 * it held a mutex would leave the radio task waiting on it forever. A task
 * cannot be deleted inside a critical section. The simulator has no critical
 * sections and keeps app threads alive, so a mutex serves there.
 */
#include "os_rf.h"

#include <limits.h>
#include <string.h>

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
#include "os_rf_ring.h"
#include "os_rf_wmbus.h"

static const char *TAG = "os_rf";

#define STACK_BYTES 6144
#define TASK_PRIO 10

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
#define CHIPS 4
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

static board_radio_chip_t chip_at(int index)
{
    board_radio_chip_t chips[4];
    const size_t n = board_radio_list(chips, sizeof chips / sizeof chips[0]);
    return index >= 0 && (size_t)index < n ? chips[index] : BOARD_RADIO_NONE;
}

int os_rf_count(void)
{
    board_radio_chip_t chips[4];
    return (int)board_radio_list(chips, sizeof chips / sizeof chips[0]);
}

bool os_rf_info(int index, os_rf_info_t *info)
{
    const board_radio_chip_t chip = chip_at(index);
    board_radio_caps_t caps;
    if (!info || info->size < sizeof(uint32_t) || chip == BOARD_RADIO_NONE || !board_radio_caps(chip, &caps)) {
        return false;
    }
    const uint32_t size = info->size;
    os_rf_info_t full;
    os_rf_info_from_caps(chip, &caps, &full);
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

static void on_packet(const board_radio_packet_t *p, void *ctx)
{
    os_rf_session_t *s = (os_rf_session_t *)ctx;
    os_rf_rec_t rec = {0};
    rec.type = s->cfg.kind == BOARD_RADIO_RX_WMBUS ? OS_RF_REC_FRAME : OS_RF_REC_PACKET;
    rec.t_us = p->t_us;
    rec.freq_hz = s->freq_hz;
    rec.rssi_x2 = p->rssi_x2;
    rec.lqi = p->lqi;
    rec.crc_bad = p->crc_bad;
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

static void stopped(os_rf_session_t *s, board_radio_err_t e)
{
    ESP_LOGW(TAG, "receiver stopped: %d", (int)e);
    RING_LOCK(s);
    s->stopped = true;
    s->stopped_status = (uint16_t)err_of(e);
    s->stopped_us = esp_timer_get_time();
    RING_UNLOCK(s);
    xSemaphoreGive(s->avail);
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
            vTaskDelay(1);
        }
        board_radio_rx_stop(s->chip);
    }
    if (e != BOARD_RADIO_OK && !s->stop) {
        stopped(s, e);
    }
    xSemaphoreGive(s->done);
#ifdef ESP_PLATFORM
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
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
    heap_caps_free(s);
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
    if (chip == BOARD_RADIO_NONE || (unsigned)chip >= CHIPS || !board_radio_caps(chip, &caps)) {
        return OS_RF_E_NO_RADIO;
    }
    if (s_open[chip]) {
        return OS_RF_E_BUSY;
    }
    /* An app built against an older os_rf_cfg_t has fields missing at the
     * end: they read as zero. */
    os_rf_cfg_t full = {0};
    memcpy(&full, cfg, cfg->size < sizeof full ? cfg->size : sizeof full);
    board_radio_rx_cfg_t bcfg;
    uint32_t ring = 0;
    uint32_t decode = 0;
    const os_rf_err_t e = os_rf_check(&caps, &full, &bcfg, &ring, &decode);
    if (e != OS_RF_OK) {
        return e;
    }

    os_rf_session_t *s = (os_rf_session_t *)heap_caps_calloc(1, sizeof *s, MALLOC_CAP_SPIRAM);
    if (!s) {
        return OS_RF_E_NO_MEMORY;
    }
    s->chip = chip;
    s->cfg = bcfg;
    s->decode = decode;
    s->proto_mode = full.mode == OS_RF_FRAME ? full.proto_mode : 0;
    s->freq_hz = bcfg.freq_hz;
    s->stats.size = sizeof s->stats;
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
#ifdef ESP_PLATFORM
    const BaseType_t made = xTaskCreatePinnedToCoreWithCaps(
        session_task, "os_rf", STACK_BYTES, s, TASK_PRIO, NULL, 1, MALLOC_CAP_SPIRAM);
#else
    const int made = xTaskCreatePinnedToCore(session_task, "os_rf", STACK_BYTES, s, TASK_PRIO, NULL, 1);
#endif
    if (made != pdPASS) {
        session_free(s);
        return OS_RF_E_NO_MEMORY;
    }
    s_open[chip] = s;
    *out = s;
    return OS_RF_OK;
}

os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t freq_hz)
{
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
        RING_LOCK(s);
        bool got = os_rf_ring_get(&s->ring, &r, sizeof r, buf, (uint32_t)cap, &plen);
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
