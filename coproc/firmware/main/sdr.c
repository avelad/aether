/* Baseband capture on the co-processor's own radio.
 *
 * WHAT THIS IS. The C6's receive chain has a debug path that copies the
 * baseband the ADC produces -- complex samples, ten bits a side, plus the
 * AGC's gain index -- straight into one bank of the chip's SRAM, at 80, 40 or
 * 16 MS/s. Nothing about it is documented by Espressif. The register sequence
 * is the knowledge ESPARGOS/esp-sdr published (GPL-3.0-or-later): the dump
 * control block at 0x600a9000, the SRAM owner switch, the 5/6 LO divider,
 * the I/Q filter's capacitor code and the PHY's gain force. The code is ours;
 * what it does and what was measured is ESPECTRO §10.
 *
 * WHY THE SCANNER STOPS. The dump hands SRAM bank 2 (0x40840000, 128 KiB) to
 * the radio for the length of a burst, and while it is the radio's the CPU
 * reads garbage from the whole bank -- including the part that is ordinary
 * heap. So a burst runs with interrupts off, and nothing that could DMA into
 * the bank meanwhile may be running: Bluetooth stands down (its stack stays
 * initialised: tearing it down frees 40 KB this mode does not need and costs
 * a GATT re-registration that leaks), the sniffers stop, and a Wi-Fi driver
 * with two static buffers stays up because without it the ADC sees nothing
 * (measured: the PHY alone gives a dump of 1 LSB of noise).
 *
 * 16 KiB OF THE BANK ARE RESERVED, 64 KiB UNTIL THE FIRST MODE_SET. The
 * engine writes only the words it is asked for (a sentinel past N stays as it
 * was), and the rest of the bank -- 250-odd live heap blocks -- hashed
 * identical across 51 bursts on V1. The scanner's working set needs the rest
 * of the bank, so the image boots with 64 KiB kept back and gives 48 of them
 * to the heap at the first MODE_SET that is not the long mode
 * (RID_LINK_SDR_MODE_LONG). The long mode is the first MODE_SET after a power
 * cycle; it keeps all 64 KiB for bursts up to the engine's own 16384 samples,
 * and the scanner never runs in it.
 *
 * TIMED BURSTS (RID_LINK_SDR_AT) are triggered when the system timer reads a
 * time the P4 chose: on V1 a trigger lands 33 ticks (2 us) after it, and
 * an LTE cell's PSS fell on a straight line over 2 s of them to 0.3 sample
 * (ESPECTRO §10.5). The CPU's cycle counter is no clock for this: it stops in
 * WFI.
 *
 * THE C5 has the same engine behind other registers, and three things of its
 * own (ESPECTRO §10.6): its rates are 80, 40 and 20 MS/s, it tunes 2.095-2.7
 * and 4.72-6.2 GHz, and the bank the radio takes is 0x40820000-0x4083ffff,
 * where this image's .bss and its tasks' stacks are. So its burst runs on a
 * stack of its own below the bank, and touches no variable and calls nothing
 * while the bank is away. And it keeps no 16 KiB: its 384 KB do not hold them
 * beside Bluetooth and Wi-Fi, so on a C5 every capture is the long mode, with
 * the power cycle before it.
 */
#include "sdr.h"

#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_heap_caps_init.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "gatt.h"
#include "scan.h"
#include "sta.h"
#include "wifi.h"

#include "heap_memory_layout.h"
#include "soc/soc.h"

#if CONFIG_IDF_TARGET_ESP32C5
#include "esp_attr.h"
#include "esp_expression_with_stack.h"
#include "esp_private/esp_modem_clock.h"
#include "soc/systimer_reg.h"
#endif

static bool s_up;

static const char *TAG = "sdr";

#if CONFIG_IDF_TARGET_ESP32C5
#define BANK_BASE 0x40830000u /* where the engine writes, in the upper half of the bank */
#else
#define BANK_BASE 0x40840000u
#define BANK_END  0x40860000u
#endif
#if CONFIG_IDF_TARGET_ESP32C5
#define IQ_WORDS 0u       /* nothing is kept once the long mode is given up */
#else
#define IQ_WORDS 4096u    /* kept for good; RID_LINK_SDR_SAMPLES_MAX leaves a guard */
#endif
#define LONG_WORDS 16384u /* kept until the first MODE_SET that is not the long mode */
SOC_RESERVE_MEMORY_REGION(BANK_BASE, BANK_BASE + LONG_WORDS * 4u, sdr_dump);
#define IQ ((volatile uint32_t *)BANK_BASE)
_Static_assert(IQ_WORDS == 0 || RID_LINK_SDR_SAMPLES_MAX < IQ_WORDS, "the capture must fit the reservation");
_Static_assert(RID_LINK_SDR_SAMPLES_LONG <= LONG_WORDS, "the long capture must fit the long reservation");

#define TICKS_PER_US (RID_LINK_SDR_CLOCK_HZ / 1000000u)

#if CONFIG_IDF_TARGET_ESP32C5

/* The system timer, read here and not through esp_timer, whose reader keeps a
 * variable in the bank. */
static inline __attribute__((always_inline)) uint32_t now_ticks(void)
{
    REG_WRITE(SYSTIMER_UNIT0_OP_REG, SYSTIMER_TIMER_UNIT0_UPDATE);
    while (!(REG_READ(SYSTIMER_UNIT0_OP_REG) & SYSTIMER_TIMER_UNIT0_VALUE_VALID)) {
    }
    return REG_READ(SYSTIMER_UNIT0_VALUE_LO_REG);
}
#define NOW() now_ticks()

#define SRAM_OWNER 0x60095004u
#define DUMP_CTRL  0x600a9004u
#define DUMP_MODE  0x600a9008u
#define DUMP_LANE  0x600a9018u
#define CLK_A      0x600a9c04u
#define CLK_B      0x600a0800u
#define DUMP_GATE  0x600a20b4u
#define GAIN_REG   0x600a702cu /* bits 14:8, the highest calibrated gain index */

/* The PHY's own entry points, in libphy. */
extern void phy_set_freq(unsigned mhz, int khz);
extern void phy_set_chanfreq(unsigned mhz, unsigned mode);
extern void phy_stop_tx_tone(unsigned);
extern void phy_pbus_workmode(void);
extern void phy_pbus_xpd_tx_off(void);
extern void phy_pbus_xpd_rx_on(unsigned);
extern void phy_set_rxclk_en(unsigned);
extern unsigned phy_chip_i2c_readReg(unsigned block, unsigned host, unsigned reg);
extern void phy_i2c_writeReg(unsigned block, unsigned host, unsigned reg, unsigned value);
#define rom_chip_i2c_readReg  phy_chip_i2c_readReg
#define rom_chip_i2c_writeReg phy_i2c_writeReg

#define FILTER_REG_A 6 /* of block 0x67: the I and Q capacitor codes */
#define FILTER_REG_B 7
#define GAIN_INDEXES 96u

#else

/* esp_timer's own read of the system timer, 16 MHz: not in a public header,
 * and the only clock here that keeps counting through WFI at that rate. */
extern uint64_t esp_timer_impl_get_counter_reg(void);
#define NOW() ((uint32_t)esp_timer_impl_get_counter_reg())

#define SRAM_OWNER 0x60095004u
#define DUMP_CTRL  0x600a9004u
#define DUMP_MODE  0x600a9008u
#define DUMP_LANE  0x600a9014u
#define CLK_A      0x600a9804u
#define CLK_B      0x600a9814u
#define CLK_C      0x600a980cu
#define DUMP_GATE  0x600a20b4u
#define GAIN_REG   0x600a702cu /* bits 14:8, the highest calibrated gain index */

/* The PHY's own entry points, in libphy and the ROM. */
extern void chip_v7_set_chan(unsigned mhz, unsigned bw);
extern void phy_set_freq(unsigned mhz, int khz);
extern void ram_stop_tx_tone(unsigned);
extern void pbus_workmode(void);
extern void rom_pbus_xpd_tx_off(void);
extern void ram_pbus_xpd_rx_on(unsigned);
extern void set_rxclk_en(unsigned);
extern unsigned rom_chip_i2c_readReg(unsigned block, unsigned host, unsigned reg);
extern void rom_chip_i2c_writeReg(unsigned block, unsigned host, unsigned reg, unsigned value);
#define FILTER_REG_A 4 /* of block 0x67: the I and Q capacitor codes */
#define FILTER_REG_B 5
#define GAIN_INDEXES 80u

#endif

/* librftest: hold the receiver at one gain index, or hand it back to the AGC. */
extern void force_rx_gain(unsigned manual, unsigned index, unsigned unused);

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint16_t s_n;           /* samples in the last capture */
static bool s_manual_gain;
static bool s_kept = true;     /* the long reservation is still ours */
static bool s_long;            /* in the long mode */

/* THE LAST TUNE, kept so a burst with the same centre, rate, filter and gain
 * goes without retuning and the 3 ms settle -- what lets timed bursts follow
 * one another at all. The filter code stays written while it is in force and
 * goes back to the PHY's own before anything else is tuned. */
static bool s_tuned;
static rid_link_sdr_req_t s_last;
static bool s_divided;
static unsigned s_fa, s_fb;    /* the PHY's filter codes, while ours is written */
static bool s_filter_ours;
static void filter_restore(void);

#if CONFIG_IDF_TARGET_ESP32C6
/* THE 5/6 DIVIDER. Below 2210 MHz the synthesiser does not lock where the
 * receiver needs it, so it is programmed six fifths higher and CKGEN 0x62
 * (host 1, register 16, bit 3) divides it back down -- set only after the
 * receive chain is up, because channel setup puts it back. It is what brings
 * 1850-2000 MHz in at all; below 1850 nothing arrives either way (measured,
 * ESPECTRO §10.1). */
static void lo_divider(bool on)
{
    const unsigned old = rom_chip_i2c_readReg(0x62, 1, 16);
    const unsigned v = (old & ~8u) | (on ? 8u : 0u);
    if (v != old) {
        rom_chip_i2c_writeReg(0x62, 1, 16, v);
    }
}
#endif

static unsigned gain_top(void)
{
    const unsigned top = (REG_READ(GAIN_REG) >> 8) & 127u;
    return top < GAIN_INDEXES ? top : 0u; /* never an uncalibrated slot */
}

/* The force crosses into the receiver's clock domain: a low then a high, with
 * time to settle, or re-applying the same index does nothing. */
static void gain_set(uint8_t gain)
{
    if (gain == RID_LINK_SDR_GAIN_AGC) {
        if (s_manual_gain) {
            force_rx_gain(0, 0, 0);
            s_manual_gain = false;
        }
        return;
    }
    const unsigned top = gain_top();
    const unsigned idx = gain > top ? top : gain;
    force_rx_gain(0, idx, 0);
    esp_rom_delay_us(2);
    force_rx_gain(1, idx, 0);
    esp_rom_delay_us(2);
#if CONFIG_IDF_TARGET_ESP32C5
    /* The C5 takes the index only when its field changes: another, then it. */
    const uint32_t held = (REG_READ(GAIN_REG) & 0x00ffffffu) | (1u << 23);
    REG_WRITE(GAIN_REG, held | ((idx ? idx - 1u : 1u) << 24));
    esp_rom_delay_us(2);
    REG_WRITE(GAIN_REG, held | (idx << 24));
    esp_rom_delay_us(2);
#endif
    s_manual_gain = true;
}

#if CONFIG_IDF_TARGET_ESP32C5

/* What the synthesiser follows, measured against the crystal's harmonics
 * (ESPECTRO §10.6). Outside, a burst completes and is of somewhere else. */
static bool in_range(uint32_t khz)
{
    return (khz >= RID_LINK_SDR_C5_LO_MIN_KHZ && khz <= RID_LINK_SDR_C5_LO_MAX_KHZ) ||
        (khz >= RID_LINK_SDR_C5_HI_MIN_KHZ && khz <= RID_LINK_SDR_C5_HI_MAX_KHZ);
}

/* Returns whether a divider is in use: never here. The mode is the PHY's
 * channel width, 0 = 20 MHz and 1 = 40, which sets the filter's range. */
static bool tune(uint32_t khz, uint8_t rate)
{
    const unsigned mhz = khz / 1000u;
    const unsigned mode = rate == RID_LINK_SDR_RATE_20M ? 0 : 1;
    if (khz % 1000u) {
        phy_set_chanfreq(mhz, mode);
        phy_set_freq(mhz, (int)(khz % 1000u));
    } else {
        phy_set_freq(mhz, 0); /* a fraction stays in force until it is cleared */
        phy_set_chanfreq(mhz, mode);
    }
    phy_stop_tx_tone(1);
    phy_pbus_workmode();
    phy_pbus_xpd_tx_off();
    phy_pbus_xpd_rx_on(1);
    phy_set_rxclk_en(1);
    return false;
}

/* What burst_on_own_stack() takes and gives: in the bank, so read before the
 * radio has it and written after. */
static struct {
    unsigned n, clock;
    bool timed;
    uint32_t at;
    bool done;
    uint32_t t_trig, us;
} s_job;

/* Below the bank, which is what .iram.data is for here. */
static IRAM_DATA_ATTR __attribute__((aligned(16))) uint8_t s_stack[CONFIG_ESP_MINIMAL_SHARED_STACK_SIZE];
static SemaphoreHandle_t s_stack_lock;

/* THE BURST. From the owner's switch until it comes back everything is in
 * registers or on s_stack: no static, no call, no constant from .rodata. */
static void IRAM_ATTR __attribute__((noinline)) burst_on_own_stack(void)
{
    const uint32_t n = s_job.n;
    const uint32_t clock = s_job.clock;
    const bool timed = s_job.timed;
    const uint32_t at = s_job.at;
    const uint32_t s_a = REG_READ(CLK_A);
    const uint32_t s_b = REG_READ(CLK_B);
    const uint32_t s_mode = REG_READ(DUMP_MODE);
    const uint32_t s_lane = REG_READ(DUMP_LANE);
    const uint32_t s_gate = REG_READ(DUMP_GATE);

    portENTER_CRITICAL(&s_mux);
    const uint32_t owner = REG_READ(SRAM_OWNER);
    REG_WRITE(CLK_A, 0xffffffffu);
    REG_WRITE(CLK_B, s_b | 4u);
    REG_WRITE(DUMP_CTRL, n);
    REG_WRITE(DUMP_LANE, (s_lane & 0xfe000000u) | 0x016da658u);
    REG_WRITE(DUMP_GATE, s_gate & ~1u);
    REG_WRITE(DUMP_MODE, (s_mode & ~0x00fe0000u) | (15u << 17) | (clock << 21)); /* source 15: the ADC */
    /* The bank to the radio, and bit 16 for its upper half: without it the
     * samples land on .data. */
    REG_WRITE(SRAM_OWNER, (owner & ~0x10f00u) | 0x10200u);
    __asm__ volatile("fence rw,rw" ::: "memory");
    (void)REG_READ(SRAM_OWNER);
    const uint32_t ctl = n | (1u << 31);
    REG_WRITE(DUMP_CTRL, ctl);
    if (timed) {
        /* 7 to 12 ticks late, under a microsecond (ESPECTRO §10.6). */
        while ((int32_t)(NOW() - at) < 0) {
        }
    }
    const uint32_t t0 = NOW();
    REG_WRITE(DUMP_CTRL, ctl | (1u << 19)); /* trigger */
    REG_WRITE(DUMP_CTRL, ctl);
    bool done;
    do {
        done = (REG_READ(DUMP_CTRL) & (1u << 18)) != 0;
    } while (!done && NOW() - t0 < 20000u * TICKS_PER_US);
    const uint32_t t1 = NOW();
    REG_WRITE(DUMP_CTRL, 0);
    REG_WRITE(SRAM_OWNER, owner);
    __asm__ volatile("fence rw,rw" ::: "memory");
    (void)REG_READ(SRAM_OWNER);
    REG_WRITE(DUMP_MODE, s_mode);
    REG_WRITE(DUMP_LANE, s_lane);
    REG_WRITE(DUMP_GATE, s_gate);
    REG_WRITE(CLK_A, s_a);
    REG_WRITE(CLK_B, s_b);
    portEXIT_CRITICAL(&s_mux);
    s_job.done = done;
    s_job.t_trig = t0;
    s_job.us = (t1 - t0) / TICKS_PER_US;
}

static bool burst(unsigned n, unsigned clock, bool timed, uint32_t at, uint32_t *t_trig, uint32_t *us)
{
    s_job.n = n;
    s_job.clock = clock;
    s_job.timed = timed;
    s_job.at = at;
    esp_execute_shared_stack_function(s_stack_lock, s_stack, sizeof s_stack, burst_on_own_stack);
    *t_trig = s_job.t_trig;
    *us = s_job.us;
    return s_job.done;
}

#else

static bool in_range(uint32_t khz)
{
    return khz >= RID_LINK_SDR_MIN_KHZ && khz <= RID_LINK_SDR_MAX_KHZ;
}

static bool tune(uint32_t khz, uint8_t rate)
{
    (void)rate;
    lo_divider(false);
    /* On the Wi-Fi grid the channel is the tune; off it, channel 1 and then
     * the synthesiser moved to the frequency, as the PHY itself does for
     * channel 14. */
    const uint32_t mhz = khz / 1000u;
    const bool grid = khz % 1000u == 0 && mhz >= 2412 && mhz <= 2472 && (mhz - 2412) % 5 == 0;
    const unsigned ch = grid ? (mhz - 2407) / 5 : 1;
    const unsigned centre = 2407 + 5 * ch;
    esp_wifi_set_channel((uint8_t)ch, WIFI_SECOND_CHAN_NONE);
    const bool divided = khz < 2210000u;
    const uint32_t lo = divided ? (khz * 6u + 2u) / 5u : khz;
    chip_v7_set_chan(centre, 0);
    if (lo != centre * 1000u) {
        phy_set_freq(lo / 1000u, (int)(lo % 1000u));
    }
    ram_stop_tx_tone(1);
    pbus_workmode();
    rom_pbus_xpd_tx_off();
    ram_pbus_xpd_rx_on(1);
    set_rxclk_en(1);
    if (divided) {
        lo_divider(true);
    }
    return divided;
}

/* THE BURST. Interrupts off from before the bank changes hands until after it
 * comes back: an ISR that read the heap in between would read garbage. The
 * clock, mode, lane and gate registers are the receiver's and go back as they
 * were. */
static bool burst(unsigned n, unsigned clock, bool timed, uint32_t at, uint32_t *t_trig, uint32_t *us)
{
    const uint32_t s_a = REG_READ(CLK_A);
    const uint32_t s_b = REG_READ(CLK_B);
    const uint32_t s_c = REG_READ(CLK_C);
    const uint32_t s_mode = REG_READ(DUMP_MODE);
    const uint32_t s_lane = REG_READ(DUMP_LANE);
    const uint32_t s_gate = REG_READ(DUMP_GATE);

    portENTER_CRITICAL(&s_mux);
    const uint32_t owner = REG_READ(SRAM_OWNER);
    REG_WRITE(CLK_A, 0xffffffffu);
    REG_WRITE(CLK_B, 0x7ffffu);
    REG_WRITE(CLK_C, 0xffffffffu);
    REG_WRITE(DUMP_CTRL, 0);
    REG_WRITE(DUMP_LANE, (s_lane & ~0x01ffffffu) | (1u << 6) | (2u << 12) | (3u << 18));
    REG_WRITE(DUMP_MODE, (s_mode & ~0x00078000u) | (15u << 15)); /* source 15: the ADC */
    REG_CLR_BIT(DUMP_GATE, 1);
    REG_WRITE(SRAM_OWNER, (owner & ~0xf00u) | 0x400u);          /* bank 2 to the radio */
    __asm__ volatile("fence rw,rw" ::: "memory");
    (void)REG_READ(SRAM_OWNER);
    const uint32_t ctl = n | (clock << 15);
    if (timed) {
        /* The engine is set up first and the wait comes last, so nothing
         * stands between the deadline and the trigger: 33 ticks (2 us) late,
         * the same every burst (ESPECTRO §10.5). The caller came to within
         * IQ_SPIN_US of it with interrupts on. */
        while ((int32_t)(NOW() - at) < 0) {
        }
    }
    const int64_t t0 = esp_timer_get_time();
    *t_trig = NOW();
    REG_WRITE(DUMP_CTRL, ctl | (1u << 18));
    REG_WRITE(DUMP_CTRL, ctl | (1u << 31));
    REG_WRITE(DUMP_CTRL, ctl | (1u << 31) | (1u << 19));       /* trigger */
    REG_WRITE(DUMP_CTRL, ctl | (1u << 31));
    bool done;
    do {
        done = (REG_READ(DUMP_CTRL) & (1u << 18)) != 0;
    } while (!done && esp_timer_get_time() - t0 < 20000);
    const int64_t t1 = esp_timer_get_time();
    REG_WRITE(DUMP_CTRL, 0);
    REG_WRITE(SRAM_OWNER, owner);
    __asm__ volatile("fence rw,rw" ::: "memory");
    (void)REG_READ(SRAM_OWNER);
    REG_WRITE(DUMP_MODE, s_mode);
    REG_WRITE(DUMP_LANE, s_lane);
    REG_WRITE(DUMP_GATE, s_gate);
    REG_WRITE(CLK_A, s_a);
    REG_WRITE(CLK_B, s_b);
    REG_WRITE(CLK_C, s_c);
    portEXIT_CRITICAL(&s_mux);
    *us = (uint32_t)(t1 - t0);
    return done;
}

#endif

/* The dump divider of a rate, -1 for one this chip has not. */
static int clock_of(uint8_t rate)
{
    switch (rate) {
    case RID_LINK_SDR_RATE_80M:
        return 0;
    case RID_LINK_SDR_RATE_40M:
        return 1;
#if CONFIG_IDF_TARGET_ESP32C5
    case RID_LINK_SDR_RATE_20M:
        return 2;
#else
    case RID_LINK_SDR_RATE_16M:
        return 3;
#endif
    default:
        return -1;
    }
}

bool sdr_supported(void)
{
    return true;
}

bool sdr_start(bool long_mode)
{
    if (s_up) {
        return true;
    }
    s_long = long_mode && s_kept;
#if CONFIG_IDF_TARGET_ESP32C5
    if (!s_long) {
        ESP_LOGW(TAG, "a capture needs a restart first");
        return false;
    }
    if (s_stack_lock == NULL) {
        s_stack_lock = xSemaphoreCreateMutex();
    }
    if (s_stack_lock == NULL) {
        return false;
    }
#endif
    /* Everything that could touch the bank or the radio stands down: the
     * station, both ears, a GATT walk and the management peripheral
     * (sniff_stop() takes that one). */
    sta_stop();
    gatt_cancel(0);
    sniff_stop();
    wifi_sniff_stop();

    esp_event_loop_create_default(); /* already there after a sniffer: fine */
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.static_rx_buf_num = 2;
    cfg.dynamic_rx_buf_num = 4;
    cfg.ampdu_rx_enable = 0;
    cfg.ampdu_tx_enable = 0;
    esp_err_t rc = esp_wifi_init(&cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi driver: %s", esp_err_to_name(rc));
        return false;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_NULL);
    rc = esp_wifi_start();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi start: %s", esp_err_to_name(rc));
        esp_wifi_deinit();
        return false;
    }
    esp_wifi_set_ps(WIFI_PS_NONE);
    /* Promiscuous with no callback: the receiver stays on the channel and the
     * driver drops what it hears. The bursts were measured this way. */
    esp_wifi_set_promiscuous(true);
#if CONFIG_IDF_TARGET_ESP32C5
    esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    modem_clock_module_enable(PERIPH_BT_MODULE); /* the dump's clock hangs from it */
#endif
    s_n = 0;
    s_up = true;
    ESP_LOGI(TAG, "up; gain index up to %u", gain_top());
    return true;
}

void sdr_stop(void)
{
    if (!s_up) {
        return;
    }
    filter_restore();
#if CONFIG_IDF_TARGET_ESP32C6
    lo_divider(false);
#endif
    gain_set(RID_LINK_SDR_GAIN_AGC);
#if CONFIG_IDF_TARGET_ESP32C5
    modem_clock_module_disable(PERIPH_BT_MODULE);
#endif
    esp_wifi_set_promiscuous(false);
    esp_wifi_stop();
    esp_wifi_deinit();
    s_up = false;
    s_long = false;
    s_n = 0;
    s_tuned = false;
    ESP_LOGI(TAG, "down");
}

void sdr_give_back(void)
{
    if (!s_kept) {
        return;
    }
    s_kept = false;
    const esp_err_t rc = heap_caps_add_region(BANK_BASE + IQ_WORDS * 4u, BANK_BASE + LONG_WORDS * 4u);
    ESP_LOGI(TAG, "%u KiB of the capture bank to the heap: %s", (LONG_WORDS - IQ_WORDS) * 4u / 1024u,
        esp_err_to_name(rc));
}

static void filter_restore(void)
{
    if (s_filter_ours) {
        rom_chip_i2c_writeReg(0x67, 1, FILTER_REG_A, s_fa);
        rom_chip_i2c_writeReg(0x67, 1, FILTER_REG_B, s_fb);
        s_filter_ours = false;
    }
}

static bool same_tune(const rid_link_sdr_req_t *a, const rid_link_sdr_req_t *b)
{
    return a->centre_khz == b->centre_khz && a->rate == b->rate && a->filter == b->filter && a->gain == b->gain;
}

/* HOW LONG BEFORE ITS TIME A TIMED BURST STOPS WAITING with interrupts on;
 * burst() spins the rest with them off. The stretch from here into its
 * critical section is not ours to time: with 300 us every burst landed
 * 532 us late (measured on V1). */
#define IQ_SPIN_US 1500u

/* Back to the scheduler until the trigger is near: sleeping while more than
 * 3 ms away, spinning with interrupts on to IQ_SPIN_US. */
static void wait_until(uint32_t at)
{
    for (;;) {
        const int32_t left = (int32_t)(at - NOW());
        if (left <= (int32_t)(IQ_SPIN_US * TICKS_PER_US)) {
            return;
        }
        if (left > (int32_t)(3000u * TICKS_PER_US)) {
            vTaskDelay(pdMS_TO_TICKS((uint32_t)left / TICKS_PER_US / 1000u - 2u));
        }
    }
}

uint8_t sdr_capture(const rid_link_sdr_req_t *req, rid_link_sdr_cap_t *out)
{
    if (!s_up) {
        return RID_LINK_ST_BAD_STATE;
    }
    const int clock = clock_of(req->rate);
    if (!in_range(req->centre_khz) || clock < 0 ||
        req->n > (s_long ? RID_LINK_SDR_SAMPLES_LONG : RID_LINK_SDR_SAMPLES_MAX)) {
        return RID_LINK_ST_BAD_STATE;
    }
#if CONFIG_IDF_TARGET_ESP32C6
    /* THE STACK MUST NOT BE IN THE BANK. While the radio owns it, a spill to
     * the stack reads back garbage. */
    const uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    if (sp >= BANK_BASE && sp < BANK_END) {
        ESP_LOGE(TAG, "the caller's stack is in the capture bank");
        return RID_LINK_ST_FAILED;
    }
#endif

    const bool timed = (req->flags & RID_LINK_SDR_AT) != 0;
    if (timed) {
        const int32_t ahead = (int32_t)(req->at - NOW());
        if (ahead < 0 || ahead > (int32_t)RID_LINK_SDR_AT_AHEAD_MAX) {
            *out = (rid_link_sdr_cap_t){
                .lo_khz = req->centre_khz,
                .rate = req->rate,
                .flags = ahead < 0 ? RID_LINK_SDR_MISSED : RID_LINK_SDR_EARLY,
                .now = NOW(),
            };
            return RID_LINK_ST_OK;
        }
    }

    if (!s_tuned || !same_tune(req, &s_last)) {
        /* The filter code is written after the tune, which recalibrates it,
         * and the PHY's own goes back before the next tune. */
        filter_restore();
        s_divided = tune(req->centre_khz, req->rate);
        gain_set(req->gain);
        s_fa = rom_chip_i2c_readReg(0x67, 1, FILTER_REG_A);
        s_fb = rom_chip_i2c_readReg(0x67, 1, FILTER_REG_B);
        if (req->filter != RID_LINK_SDR_FILTER_CAL) {
            rom_chip_i2c_writeReg(0x67, 1, FILTER_REG_A, (s_fa & ~63u) | req->filter);
            rom_chip_i2c_writeReg(0x67, 1, FILTER_REG_B, (s_fb & ~63u) | req->filter);
            s_filter_ours = true;
        }
        esp_rom_delay_us(3000); /* the synthesiser and the AGC settle */
        s_last = *req;
        s_tuned = true;
    }
    if (timed) {
        wait_until(req->at);
        if ((int32_t)(NOW() - req->at) > 0) {
            /* The tune and its settle above ate the time. */
            *out = (rid_link_sdr_cap_t){
                .lo_khz = req->centre_khz, .rate = req->rate, .flags = RID_LINK_SDR_MISSED, .now = NOW()};
            return RID_LINK_ST_OK;
        }
    }

    uint32_t us = 0;
    uint32_t t_trig = 0;
    const bool done = burst(req->n, (unsigned)clock, timed, req->at, &t_trig, &us);
    const bool divided = s_divided;

    uint8_t gmin = 0xFF;
    uint8_t gmax = 0;
    uint16_t clipped = 0;
    for (unsigned i = 0; i < req->n; i++) {
        const uint32_t w = IQ[i];
        const uint8_t g = (uint8_t)(w >> 20) & 127u; /* above it, a flag the C5 sets now and then */
        gmin = g < gmin ? g : gmin;
        gmax = g > gmax ? g : gmax;
        const uint32_t a = w & 0x3FFu;
        const uint32_t b = (w >> 10) & 0x3FFu;
        clipped += (a == 0x1FFu || a == 0x200u || b == 0x1FFu || b == 0x200u);
    }
    s_n = done ? req->n : 0;
    *out = (rid_link_sdr_cap_t){
        .lo_khz = req->centre_khz,
        .n = s_n,
        .rate = req->rate,
        .flags = (uint8_t)((divided ? RID_LINK_SDR_DIVIDED : 0) | (done ? RID_LINK_SDR_COMPLETE : 0)),
        .gain_min = gmin,
        .gain_max = gmax,
        .clipped = clipped,
        .burst_us = (uint16_t)(us > 0xFFFFu ? 0xFFFFu : us),
        .filter = req->filter == RID_LINK_SDR_FILTER_CAL ? (uint8_t)(s_fa & 63u) : req->filter,
        .t_trig = t_trig,
        .now = NOW(),
    };
    return done ? RID_LINK_ST_OK : RID_LINK_ST_FAILED;
}

size_t sdr_read(uint16_t offset, uint16_t count, uint8_t *out, size_t cap)
{
    if (!s_up || count == 0 || count > RID_LINK_SDR_READ_MAX || (uint32_t)offset + count > s_n) {
        return 0;
    }
    static int16_t iq[2 * RID_LINK_SDR_READ_MAX];
    for (unsigned i = 0; i < count; i++) {
        const uint32_t w = IQ[offset + i];
        iq[2 * i] = (int16_t)((int32_t)(w & 0x3FFu) - (int32_t)((w & 0x200u) << 1));
        iq[2 * i + 1] = (int16_t)((int32_t)((w >> 10) & 0x3FFu) - (int32_t)(((w >> 10) & 0x200u) << 1));
    }
    return rid_link_sdr_pack(iq, count, out, cap);
}

bool sdr_running(void)
{
    return s_up;
}
