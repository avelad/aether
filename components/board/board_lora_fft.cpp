/* The LR2021's own spectrum: board.h, "the LR2021's own FFT", has the contract.
 *
 * The LR2021 has an ARCv2 CPU of its own, and ActivatePram (0x012D) runs code
 * the host writes to its 4 KB Patch RAM. lr2021-re (Alex Beal, MIT; vendored
 * with its sources in libraries/lr2021-iq/pram) wrote a program for it that
 * captures the raw baseband, windows it, runs a 256-point FFT and leaves 256
 * half-dB bins in the chip's RAM -- sub-command 9. Measured on V1
 * (docs/apps/ESPECTRO.md §9) before any of this was written:
 *
 * - The program loads in ~100 ms (781 words through WriteRegMem32, read back
 *   with no mismatch) and answers "LRC1" to sub-command 2. A reset clears it,
 *   so every start loads it again.
 * - 289 FFTs a second at 250 kS/s with one segment, 91.5 with four averaged;
 *   ~0.56 ms of SPI to read the bins back. lr2021-sdr reaches 349 on its
 *   register-level bus; this goes through LILYGO's LrContext.
 * - THE TASK SLEEPS WHILE THE CHIP COMPUTES. Sending the command, sleeping and
 *   reading the answer afterwards ran at the same rate as waiting on BUSY, with
 *   the task asleep 58 % of the time. The bus stays held for the whole frame,
 *   command to bins, as in that measurement: ~11 ms in each ~11.
 * - A RETUNE STARTS FROM A RESET. With the program active the next receive
 *   configuration fails on the bus, and the chip stays wedged until a reset
 *   (V1). So every tune resets the chip, configures it and loads the program
 *   again.
 * - The ±50 kHz around the centre are inside the chip's filter at 250 kS/s
 *   (5 dB down at ±48 kHz), and about ±25 kHz at 125 kS/s; the rest of the
 *   span is its roll-off (kPassbandHz, scaled with the rate).
 * - The P4's arithmetic is the reading back: ~93 FFTs a second at 250 kS/s
 *   (four segments each, so ~23 rows), ~67 at 125 kS/s.
 */
#include "board.h"

#include <string.h>

#include "board_lora_iq.h"
#include "board_lora_lend.h"
#include "radio_bus.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"
#include "common/lr_context.h"

extern "C" {
#include "lr2021_iq.h"
#include "lr20xx_hal.h"
#include "lr20xx_system.h"
}

static const char *TAG = "lora_fft";

extern const uint8_t pram_bin_start[] asm("_binary_pram_bin_start");
extern const uint8_t pram_bin_end[] asm("_binary_pram_bin_end");

static constexpr unsigned kBins = BOARD_LORA_FFT_BINS;
static constexpr uint32_t kPramHost = 0x801000;   /* write-only window: reading it stalls the chip */
static constexpr uint32_t kPramCpu = 0x101000;    /* the same words, as the chip's CPU sees them */
static constexpr uint32_t kFftOut = 0x807B00;     /* sub-command 9's 256 half-dB bins */
/* Four segments averaged per FFT: 91.5 a second on V1, ~10 ms of the chip's
 * time each, which is what the task sleeps through. */
static constexpr uint8_t kSegments = 4;
static constexpr uint32_t kSleepMs = 8;
static constexpr unsigned kFramesPerRow = 4;      /* ~23 rows a second */
static constexpr uint32_t kPassbandHz = 50000;    /* at 250 kS/s, measured on V1 */

/* --- shared with the readers (the mutex) ---------------------------------- */

static SemaphoreHandle_t s_mx;
static uint8_t *s_ring;                           /* BOARD_LORA_FFT_ROWS x kBins, PSRAM */
static uint32_t s_rows;                           /* rows written since the last tune */
static uint32_t s_gen;                            /* tunes since start */
static uint8_t s_avg[kBins];
static uint16_t s_fps_x10;
static uint32_t s_cur_hz, s_cur_rate;
static bool s_listening;

/* --- asked of the task ---------------------------------------------------- */

static TaskHandle_t s_task;
static volatile bool s_stop;
static volatile bool s_on;
static volatile uint32_t s_want_hz, s_want_rate;
static volatile uint32_t s_want_seq;

static const void *ctx(void)
{
    auto *r = board_lora_lend_chip();
    return r ? r->context() : nullptr;
}

/* --- the chip's commands --------------------------------------------------- */

static int status_ok(void)
{
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    lr20xx_system_irq_mask_t irq;
    if (lr20xx_system_get_status(ctx(), &s1, &s2, &irq) != LR20XX_STATUS_OK) return LR2021_IQ_IO;
    return (s1.command_status == LR20XX_SYSTEM_CMD_STATUS_OK ||
            s1.command_status == LR20XX_SYSTEM_CMD_STATUS_DATA) ? 0 : LR2021_IQ_DATA;
}

static int put(uint16_t op, const uint8_t *a, size_t n)
{
    const uint8_t cmd[2] = {(uint8_t)(op >> 8), (uint8_t)op};
    if (lr20xx_hal_write(ctx(), cmd, 2, a, (uint16_t)n) != LR20XX_HAL_STATUS_OK) return LR2021_IQ_IO;
    return status_ok();
}

static int get(uint16_t op, const uint8_t *a, size_t n, uint8_t *out, size_t m)
{
    uint8_t cmd[8] = {(uint8_t)(op >> 8), (uint8_t)op};
    if (n > sizeof cmd - 2) return LR2021_IQ_ARGUMENT;
    if (n) memcpy(cmd + 2, a, n);
    return lr20xx_hal_read(ctx(), cmd, (uint16_t)(n + 2), out, (uint16_t)m) == LR20XX_HAL_STATUS_OK
        ? 0 : LR2021_IQ_IO;
}

/* ReadRegMem32: `count` words (up to 32), most significant byte first. */
static int mem_read(uint32_t addr, uint32_t *w, unsigned count)
{
    const uint8_t a[4] = {(uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)count};
    uint8_t r[128];
    const int e = get(0x0106, a, sizeof a, r, 4u * count);
    for (unsigned i = 0; !e && i < count; i++)
        w[i] = ((uint32_t)r[4 * i] << 24) | ((uint32_t)r[4 * i + 1] << 16) |
               ((uint32_t)r[4 * i + 2] << 8) | r[4 * i + 3];
    return e;
}

static int mem_write(uint32_t addr, uint32_t v)
{
    const uint8_t a[11] = {(uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr, 255, 255, 255, 255,
                           (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    return put(0x0105, a, sizeof a);
}

/* pram.bin is little-endian words, as the chip's CPU reads them. */
static uint32_t pram_word(unsigned i)
{
    const uint8_t *p = pram_bin_start + 4 * i;
    const size_t left = (size_t)(pram_bin_end - p);
    uint32_t w = 0;
    for (unsigned b = 0; b < 4 && b < left; b++) w |= (uint32_t)p[b] << (8 * b);
    return w;
}

static bool pram_hello(void)
{
    const uint8_t p[2] = {2, 0xAB};
    uint8_t r[6] = {0};
    return !get(0x012D, p, sizeof p, r, sizeof r) && !memcmp(r, "LRC1", 4);
}

/* In standby: write it, activate it, and read it back through the CPU's view
 * (activation switches the bank mapping first), as lr2021-sdr does. */
static int pram_load(void)
{
    const unsigned words = (unsigned)((pram_bin_end - pram_bin_start + 3) / 4);
    const uint8_t stby = 0, activate = 0;
    int e = put(0x0128, &stby, 1);
    for (unsigned i = 0; !e && i < words; i++) e = mem_write(kPramHost + 4 * i, pram_word(i));
    if (!e) e = put(0x012D, &activate, 1);
    unsigned bad = 0;
    for (unsigned i = 0; !e && i < words; i += 32) {
        uint32_t w[32];
        const unsigned n = words - i > 32 ? 32 : words - i;
        e = mem_read(kPramCpu + 4 * i, w, n);
        for (unsigned j = 0; !e && j < n; j++) bad += w[j] != pram_word(i + j);
    }
    if (!e && (bad || !pram_hello())) e = LR2021_IQ_DATA;
    if (e) ESP_LOGW(TAG, "Patch RAM program did not load (%d, %u words differ)", e, bad);
    return e;
}

/* Receive set up at the centre, the program loaded, the chip in packet type
 * 0x0B (raw, which the program's capture needs) and out of receive. A loaded
 * program is reset away first: configuring around it wedges the chip. */
static int tune_locked(uint32_t hz, uint32_t rate)
{
    int e = 0;
    if (pram_hello()) e = board_lora_iq_reset_locked();
    if (!e) e = board_lora_iq_configure_locked(hz, rate / 4, 0);
    if (!e) e = pram_load();
    const uint8_t stby = 0, raw = 0x0B;
    if (!e) e = put(0x0128, &stby, 1);
    if (!e) e = put(0x0207, &raw, 1);
    return e;
}

/* One FFT: the command goes out, the task sleeps while the chip captures and
 * computes, then the answer and the bins come back. `out` is in display
 * order -- lowest frequency first, the centre at kBins / 2. */
static int frame(uint8_t *out)
{
    const uint8_t cmd[2] = {0x01, 0x2D}, p[3] = {9, kSegments, 0};
    radio_bus_lock();
    int e = lr20xx_hal_write(ctx(), cmd, 2, p, sizeof p) == LR20XX_HAL_STATUS_OK ? 0 : LR2021_IQ_IO;
    if (e) { radio_bus_unlock(); return e; }
    vTaskDelay(pdMS_TO_TICKS(kSleepMs));

    uint8_t rsp[6] = {0};
    uint32_t w[32];
    e = lr20xx_hal_direct_read(ctx(), rsp, sizeof rsp) == LR20XX_HAL_STATUS_OK ? 0 : LR2021_IQ_IO;
    if (!e && !rsp[3]) e = LR2021_IQ_DATA;                /* no segment captured */
    for (unsigned half = 0; !e && half < 2; half++) {
        e = mem_read(kFftOut + 128 * half, w, 32);
        /* FFT order: bin 0 is DC, 128..255 the negative frequencies. */
        for (unsigned i = 0; !e && i < 128; i++) {
            const unsigned bin = 128 * half + i;
            out[(bin + kBins / 2) % kBins] = (uint8_t)(w[i / 4] >> (8 * (i & 3)));
        }
    }
    radio_bus_unlock();
    return e;
}

/* --- the task --------------------------------------------------------------- */

static void publish_row(const uint8_t *row, const uint8_t *avg, uint16_t fps_x10)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memcpy(s_ring + (size_t)(s_rows % BOARD_LORA_FFT_ROWS) * kBins, row, kBins);
    s_rows++;
    memcpy(s_avg, avg, kBins);
    if (fps_x10) s_fps_x10 = fps_x10;
    xSemaphoreGive(s_mx);
}

static void fft_task(void *)
{
    static uint8_t buf[kBins], row[kBins], avg[kBins];
    static uint16_t sum[kBins];
    bool lent = board_lora_lend_take(&s_stop);
    if (!lent) ESP_LOGW(TAG, "the LR2021 could not be borrowed");

    uint32_t seq = s_want_seq - 1;                        /* tune on the first pass */
    unsigned frames = 0, fps_frames = 0;
    int64_t fps_t0 = esp_timer_get_time();
    int failures = 0;
    while (lent && !s_stop) {
        if (seq != s_want_seq) {
            seq = s_want_seq;
            const uint32_t hz = s_want_hz, rate = s_want_rate;
            radio_bus_lock();
            int e = tune_locked(hz, rate);
            radio_bus_unlock();
            xSemaphoreTake(s_mx, portMAX_DELAY);
            s_cur_hz = hz;
            s_cur_rate = rate;
            s_rows = 0;
            s_gen++;
            s_fps_x10 = 0;
            s_listening = !e;
            xSemaphoreGive(s_mx);
            if (e) ESP_LOGW(TAG, "%lu Hz did not tune (%d)", (unsigned long)hz, e);
            frames = fps_frames = 0;
            fps_t0 = esp_timer_get_time();
            memset(row, 0, sizeof row);
            memset(sum, 0, sizeof sum);
        }

        const int e = frame(buf);
        if (e) {
            /* A lost frame is a hole in the picture, not the end of it; a chip
             * that keeps refusing gets its setup again. */
            if (++failures % 8 == 0) {
                ESP_LOGW(TAG, "FFT frames failing (%d); setting up again", e);
                s_want_seq = s_want_seq + 1;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        failures = 0;
        /* A row holds the strongest reading of its frames, so a burst
         * shorter than a row is not averaged away; the trace is their mean. */
        for (unsigned k = 0; k < kBins; k++) {
            if (buf[k] > row[k]) row[k] = buf[k];
            sum[k] = (uint16_t)(sum[k] + buf[k]);
        }
        fps_frames++;
        if (++frames < kFramesPerRow) continue;
        for (unsigned k = 0; k < kBins; k++) avg[k] = (uint8_t)(sum[k] / frames);
        const int64_t now = esp_timer_get_time();
        uint16_t fps_x10 = 0;
        if (now - fps_t0 >= 1000000) {
            fps_x10 = (uint16_t)((int64_t)fps_frames * 10000000 / (now - fps_t0));
            fps_frames = 0;
            fps_t0 = now;
        }
        publish_row(row, avg, fps_x10);
        frames = 0;
        memset(row, 0, sizeof row);
        memset(sum, 0, sizeof sum);
    }

    if (lent) {
        /* The reset clears the program and the raw packet type; giving the
         * radio back recalibrates at Meshtastic's carrier and configures it. */
        radio_bus_lock();
        board_lora_iq_reset_locked();
        radio_bus_unlock();
        board_lora_lend_give();
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_listening = false;
    xSemaphoreGive(s_mx);
    s_task = NULL;
    vTaskDelete(NULL);
}

/* --- the contract ----------------------------------------------------------- */

bool board_lora_fft_available(void) { return board_lora_spectrum_available(); }

static bool rate_ok(uint32_t rate) { return rate == 125000 || rate == 250000; }

bool board_lora_fft_start(uint32_t centre_hz, uint32_t rate_hz)
{
    if (s_on) board_lora_fft_stop();
    if (s_task || !rate_ok(rate_hz) || !board_lora_fft_available() || !board_lora_lend_chip())
        return false;
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    if (!s_ring) s_ring = (uint8_t *)heap_caps_malloc((size_t)BOARD_LORA_FFT_ROWS * kBins, MALLOC_CAP_SPIRAM);
    if (!s_mx || !s_ring) return false;

    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_rows = 0;
    s_gen = 0;
    s_fps_x10 = 0;
    s_cur_hz = centre_hz;
    s_cur_rate = rate_hz;
    s_listening = false;
    memset(s_avg, 0, sizeof s_avg);
    xSemaphoreGive(s_mx);
    s_want_hz = centre_hz;
    s_want_rate = rate_hz;
    s_stop = false;
    /* Core 1 at priority 2, like the other borrowers; it sleeps through each
     * FFT, so it leaves that core's idle time alone. */
    if (xTaskCreatePinnedToCore(fft_task, "lora_fft", 4096, NULL, 2, &s_task, 1) != pdPASS) {
        s_task = NULL;
        return false;
    }
    s_on = true;
    return true;
}

bool board_lora_fft_tune(uint32_t centre_hz, uint32_t rate_hz)
{
    if (!s_on || !rate_ok(rate_hz)) return false;
    s_want_hz = centre_hz;
    s_want_rate = rate_hz;
    s_want_seq = s_want_seq + 1;
    return true;
}

void board_lora_fft_stop(void)
{
    if (!s_on) return;
    s_on = false;
    s_stop = true;
    /* The frame in flight finishes and the task resets the chip and gives it back. */
    for (int i = 0; i < 100 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(10));
}

bool board_lora_fft_running(void) { return s_on; }

bool board_lora_fft_read(board_lora_fft_info_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof *out);
    if (!s_on || !s_mx) return false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    out->running = s_listening;
    out->centre_hz = s_cur_hz;
    out->rate_hz = s_cur_rate;
    out->passband_hz = (uint32_t)((uint64_t)kPassbandHz * s_cur_rate / 250000u);
    out->fps_x10 = s_fps_x10;
    out->rows = s_rows;
    out->gen = s_gen;
    memcpy(out->avg, s_avg, sizeof out->avg);
    xSemaphoreGive(s_mx);
    return true;
}

size_t board_lora_fft_rows(uint8_t *dst, size_t max_rows)
{
    if (!dst || !s_on || !s_mx) return 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    size_t n = s_rows < max_rows ? s_rows : max_rows;
    if (n > BOARD_LORA_FFT_ROWS) n = BOARD_LORA_FFT_ROWS;
    for (size_t r = 0; r < n; r++) {
        const uint32_t idx = (s_rows - 1 - (uint32_t)r) % BOARD_LORA_FFT_ROWS;
        memcpy(dst + r * kBins, s_ring + (size_t)idx * kBins, kBins);
    }
    xSemaphoreGive(s_mx);
    return n;
}
