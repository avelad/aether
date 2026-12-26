/* sx1262_paced.h has the contract. */
#include "sx1262_paced.h"

#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "hal/gpio_ll.h"
#include "hal/spi_ll.h"

#define MASK           (SX1262_PACED_RING - 1u)
#define GET_RSSI_INST  0x15u
#define SET_RF_FREQ    0x86u
/* An interrupt this early for its period still counts as on time. */
#define EARLY_US       10u

/* The radios' bus: SPI2. */
#define HW (&GPSPI2)

static gptimer_handle_t s_timer;
static sx1262_paced_cfg_t s_cfg;
static DRAM_ATTR uint16_t s_ring[SX1262_PACED_RING];
static volatile uint32_t s_wr, s_rd;
static volatile bool s_own;             /* the bus is the interrupt's */
static int64_t s_at;                    /* when the last served period began; 0 before any */
static bool s_reading;                  /* a reading was started */
static uint32_t s_reading_periods;
static volatile sx1262_paced_stats_t s_st;
static uint32_t s_misc, s_clock;        /* the peripheral as this chip wants it */

static void IRAM_ATTR command(uint32_t w0, uint32_t w1, uint32_t bits)
{
    HW->data_buf[0].buf = w0;
    HW->data_buf[1].buf = w1;
    HW->ms_dlen.ms_data_bitlen = bits - 1;
    HW->dma_conf.buf_afifo_rst = 1;
    HW->dma_conf.buf_afifo_rst = 0;
    HW->cmd.update = 1;
    while (HW->cmd.update) {
    }
    HW->cmd.usr = 1;
    s_st.done++;
}

static void IRAM_ATTR send(uint32_t periods)
{
    const uint32_t rd = s_rd;
    const uint32_t have = __atomic_load_n(&s_wr, __ATOMIC_ACQUIRE) - rd;
    if (!have) {
        s_st.starved += periods;
        s_st.dry += periods;
        return; /* the carrier stays where it is */
    }
    s_st.dry = 0;
    /* A missed period skips its value: the voice keeps its pace. */
    const uint32_t take = periods < have ? periods : have;
    const int16_t dev = (int16_t)s_ring[(rd + take - 1) & MASK];
    __atomic_store_n(&s_rd, rd + take, __ATOMIC_RELEASE);
    const uint32_t f = s_cfg.word + (uint32_t)(int32_t)dev;
    command(SET_RF_FREQ | (f >> 24) << 8 | (f >> 16 & 0xffu) << 16 | (f >> 8 & 0xffu) << 24, f & 0xffu, 40);
}

static void IRAM_ATTR read(uint32_t periods)
{
    if (s_reading) {
        const uint8_t v = (uint8_t)(HW->data_buf[0].buf >> 16);
        const uint32_t wr = s_wr;
        if (wr - __atomic_load_n(&s_rd, __ATOMIC_ACQUIRE) < SX1262_PACED_RING) {
            const uint32_t n = s_reading_periods < 255 ? s_reading_periods : 255;
            s_ring[wr & MASK] = (uint16_t)(v | n << 8);
            __atomic_store_n(&s_wr, wr + 1, __ATOMIC_RELEASE);
            s_reading_periods = 0;
        } else {
            s_st.dropped++;
        }
    }
    s_reading = true;
    s_reading_periods += periods;
    command(GET_RSSI_INST, 0, 24);
}

static bool IRAM_ATTR on_tick(gptimer_handle_t t, const gptimer_alarm_event_data_t *e, void *ctx)
{
    (void)t;
    (void)e;
    (void)ctx;
    const int64_t now = esp_timer_get_time();
    if (!s_at) {
        /* The periods start with a tick. Counted from any other instant, a tick
         * could fall on the edge of two, and a microsecond decide which. */
        s_at = now - s_cfg.period_us;
    }
    const uint32_t since = (uint32_t)(now - s_at) + EARLY_US;
    if (!s_own || since < s_cfg.period_us || HW->cmd.usr ||
        gpio_ll_get_level(&GPIO, (uint32_t)s_cfg.busy_pin)) {
        return false; /* the period is served late, by a later tick */
    }
    const uint32_t periods = since / s_cfg.period_us;
    s_at += (int64_t)periods * s_cfg.period_us;
    s_st.late += periods - 1;
    if (s_cfg.send) {
        send(periods);
    } else {
        read(periods);
    }
    return false;
}

/* The driver left the peripheral as this chip wants it, moving data by DMA. */
static void adopt(void)
{
    HW->dma_conf.dma_tx_ena = 0;
    HW->dma_conf.dma_rx_ena = 0;
    HW->user.usr_mosi = 1;
    HW->user.usr_miso = !s_cfg.send;
    s_misc = HW->misc.val;
    s_clock = HW->clock.val;
}

static gptimer_handle_t timer_start(void)
{
    const gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,
        .intr_priority = 3, /* over the drivers' interrupts, whose work is long */
    };
    gptimer_handle_t t = NULL;
    if (gptimer_new_timer(&cfg, &t) != ESP_OK) {
        return NULL;
    }
    const gptimer_event_callbacks_t cb = {.on_alarm = on_tick};
    const gptimer_alarm_config_t alarm = {
        .alarm_count = s_cfg.period_us,
        .flags.auto_reload_on_alarm = true,
    };
    if (gptimer_register_event_callbacks(t, &cb, NULL) == ESP_OK &&
        gptimer_set_alarm_action(t, &alarm) == ESP_OK && gptimer_enable(t) == ESP_OK) {
        if (gptimer_start(t) == ESP_OK) {
            return t;
        }
        gptimer_disable(t);
    }
    gptimer_del_timer(t);
    return NULL;
}

bool sx1262_paced_start(const sx1262_paced_cfg_t *cfg)
{
    if (s_timer || !cfg->period_us || cfg->busy_pin < 0) {
        return false;
    }
    s_cfg = *cfg;
    if (!cfg->send) {
        s_wr = s_rd = 0; /* what the sender queued before starting stays */
    }
    s_st = (sx1262_paced_stats_t){0};
    s_reading = false;
    s_reading_periods = 0;
    adopt();
    s_at = 0;
    s_own = true;
    s_timer = timer_start();
    if (!s_timer) {
        s_own = false;
    }
    return s_timer != NULL;
}

static void wait_idle(void)
{
    while (HW->cmd.usr) {
    }
}

void sx1262_paced_stop(void)
{
    if (!s_timer) {
        return;
    }
    s_own = false;
    gptimer_stop(s_timer);
    gptimer_disable(s_timer);
    gptimer_del_timer(s_timer);
    s_timer = NULL;
    wait_idle();
    s_wr = s_rd = 0;
}

void sx1262_paced_stats(sx1262_paced_stats_t *out)
{
    *out = s_st;
}

void sx1262_paced_pause(void)
{
    const uint32_t done = s_st.done;
    for (uint32_t i = 0; i < 2 * s_cfg.period_us && s_st.done == done; i++) {
        esp_rom_delay_us(1);
    }
    s_own = false;
    wait_idle();
}

bool sx1262_paced_dirty(void)
{
    return HW->misc.val != s_misc || HW->clock.val != s_clock || HW->dma_conf.dma_tx_ena ||
           HW->dma_conf.dma_rx_ena;
}

void sx1262_paced_resume(void)
{
    adopt();
    s_own = true;
}

bool sx1262_paced_put(int16_t value)
{
    const uint32_t wr = s_wr;
    if (wr - __atomic_load_n(&s_rd, __ATOMIC_ACQUIRE) >= SX1262_PACED_RING) {
        return false;
    }
    s_ring[wr & MASK] = (uint16_t)value;
    __atomic_store_n(&s_wr, wr + 1, __ATOMIC_RELEASE);
    return true;
}

uint32_t sx1262_paced_queued(void)
{
    return s_wr - __atomic_load_n(&s_rd, __ATOMIC_ACQUIRE);
}

bool sx1262_paced_get(uint8_t *value, uint8_t *periods)
{
    const uint32_t rd = s_rd;
    if (__atomic_load_n(&s_wr, __ATOMIC_ACQUIRE) == rd) {
        return false;
    }
    const uint16_t e = s_ring[rd & MASK];
    *value = (uint8_t)e;
    *periods = (uint8_t)(e >> 8);
    __atomic_store_n(&s_rd, rd + 1, __ATOMIC_RELEASE);
    return true;
}
