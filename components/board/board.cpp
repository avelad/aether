#include <algorithm>
#include <atomic>
#include <cmath>
/*
 * board — implementation over the LILYGO device driver (C++ singleton), exposing
 * the plain-C board API. The target driver class is chosen by Kconfig; the two
 * classes share the same core surface (GetInstance/Init/bus()/screen_info/…), so
 * most of this file is target-agnostic with a few guarded differences.
 */
#include "radio_bus.h"
#include "board_lora_lend.h"
#include "board_lora_low.h"
#include "board.h"
#include "card_fs.h"
#include "board_battery_axp517.h"

#include <fcntl.h>
#include <stdio.h>

extern "C" {
#include "lr20xx_hal.h"
}
#include <string.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sdkconfig.h"
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#include "board_usb_power.h"
#endif
#include "esp_log.h"
extern "C" {
#include "src/libs/tjpgd/tjpgd.h"
}
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_sleep.h"
#include "esp_ota_ops.h"
#include "esp_newlib.h"
#include "esp_private/dw_gdma.h"
#include "esp_private/esp_cache_private.h"
#include "driver/jpeg_decode.h"
#include "driver/jpeg_encode.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_cache.h"
#include "esp_memory_utils.h"
#include "esp_vfs_fat.h"
#include "sd_protocol_defs.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "ff.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_video_init.h"
#include "esp_video_ioctl.h"
#include "driver/ppa.h"
#include "codes.h"
#include "linux/videodev2.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lilygo_device_driver.h"
#include "board_nrf9151_nmea.h"   /* AIR: NMEA out of the modem's AT stream */
#include "board_rtc_rx8130ce.h"
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2) || \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#include "bhy2_parse.h"   /* the BHI260AP's FIFO parsers, for board_read_motion */
#endif

static const char *TAG = "board";
static board_info_t s_info;

/* Which peripherals did not come up, for board_degraded(). Empty when all did. */
static char s_missing[160];

/* THREE BOARDS.
 *
 * lilygo_device_driver puts T-Display-P4's two hardware revisions behind ONE
 * device choice: CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4 is set for both, and
 * a second choice, DEVICE_VERSION_V1 / DEVICE_VERSION_V2, says which. So "is
 * T_DISPLAY_P4 defined" answers yes on a board that has no PT4103, no BQ27220,
 * no ES8311, no PCF8563 and no ICM-20948, and every `#if BOARD_IS_BASE` site
 * below would compile V1 code against chips that are not on a V2.
 *
 * BOARD_IS_BASE therefore means exactly V1 and only V1 --
 * and V2 gets its own macro. Where the two revisions DO share a part (the
 * keyboard expansion) the site says so with a BOARD_HAS_* macro below rather
 * than with BOARD_IS_BASE.
 *
 * ALL THREE DETECT THE SAME TWO PANELS -- an HI8561 TFT or an RM69A10 AMOLED
 * with a GT9895 -- each in its own driver namespace, so `ScreenType` is the
 * target's and the panel code below is shared.
 *
 * THE BACKLIGHT IS A PWM ON ALL THREE AND NOT THE SAME PART: a PT4103 on V1,
 * an SY7200A on V2 and on the AIR. Everything downstream of it is identical --
 * the same cpp_bus_driver::Pwm, the same duty ratio, the same quadratic map --
 * so the difference belongs here and nowhere else. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
using Driver = lilygo_device_driver::TDisplayP4Driver;
using ScreenType = lilygo_device_driver::t_display_p4::device::ScreenType;
static constexpr board_target_t kTarget = BOARD_TARGET_T_DISPLAY_P4;
#define BOARD_IS_BASE      1
#define BOARD_IS_V2        0
#define BOARD_IS_AIR       0
#define BOARD_BACKLIGHT(d) ((d).chip().pt4103)
#elif defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4)
/* V2. Same driver CLASS as V1 -- TDisplayP4Driver -- with a different half of
 * it compiled in. That is the whole trap: the type name is unchanged, so a
 * V1-shaped call site fails at the member, late and one file at a time. */
using Driver = lilygo_device_driver::TDisplayP4Driver;
using ScreenType = lilygo_device_driver::t_display_p4::device::ScreenType;
static constexpr board_target_t kTarget = BOARD_TARGET_T_DISPLAY_P4_V2;
#define BOARD_IS_BASE      0
#define BOARD_IS_V2        1
#define BOARD_IS_AIR       0
#define BOARD_BACKLIGHT(d) ((d).chip().sy7200a)
#elif defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
using Driver = lilygo_device_driver::TDisplayP4AirDriver;
using ScreenType = lilygo_device_driver::t_display_p4_air::device::ScreenType;
static constexpr board_target_t kTarget = BOARD_TARGET_T_DISPLAY_P4_AIR;
#define BOARD_IS_BASE      0
#define BOARD_IS_V2        0
#define BOARD_IS_AIR       1
#define BOARD_BACKLIGHT(d) ((d).chip().sy7200a)
#else
#error \
    "No LILYGO device selected. Set CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4[_AIR] in sdkconfig.defaults.<target>."
#endif

/* WHAT V2 AND THE AIR HAVE IN COMMON, AND WHY IT IS WORTH A NAME.
 *
 * The `#else` half of every BOARD_IS_BASE test below covers V2 and the AIR,
 * which share power and much else -- the AXP517, the SY7200A backlight, the
 * ESP32-C5 co-processor, the BHI260AP with a QMC6309, the LR2021. They differ
 * in the codec (an ES8389 on V2, an ES8390 on the AIR) and in what only one of
 * them carries; those sites test BOARD_IS_V2 or BOARD_IS_AIR. */
#define BOARD_HAS_AXP517_PMU (BOARD_IS_V2 || BOARD_IS_AIR)
/* The L76K GNSS is on V1 and V2 and NOT on the AIR, which is the one place the
 * three-way split does not line up as base-versus-rest. */
#define BOARD_HAS_L76K_GNSS (BOARD_IS_BASE || BOARD_IS_V2)

/* WHAT V1 AND V2 HAVE IN COMMON. The driver shares the whole keyboard
 * expansion between the two revisions -- keyboard, backlight, LEDs, CC1101,
 * nRF24L01 and ST25R3916 -- with only the pins differing. So those paths are
 * T-Display-P4 paths, not V1 paths. */
#define BOARD_HAS_KBD_EXPANSION (BOARD_IS_BASE || BOARD_IS_V2)
/* V1 carries an SX1262 or an LR2021; V2 and the AIR an LR2021, configured by
 * their drivers the same way (3.0 V TCXO, the same RF-switch DIOs, IRQ on
 * DIO11). One LR2021 backend serves all three. */
/* All three drivers initialize the AW86224 and expose the same RAM playback
 * API; AIR's actuator does not depend on the keyboard expansion. */
#define BOARD_HAS_AW86224 (BOARD_IS_BASE || BOARD_IS_V2 || BOARD_IS_AIR)

#if BOARD_HAS_KBD_EXPANSION
/* The keyboard's backlight, as last set. -1 until an accessory has come up:
 * the PWM has no readback, so this is the only place the current value lives
 * and it has to be declared before board_init() writes it. */
static int s_kbd_backlight = -1;
/* Bring-up shared by boot and hot plug; defined with the accessory below. */
static bool kbd_bring_up(void);
#endif

/* Last DAC volume written, in ES8311 register units, so playback can re-assert
 * it after a codec re-init. See board_set_volume(). */
#if BOARD_IS_BASE
static uint8_t s_volume_reg = 191;   /* 0 dB until somebody sets a preference */
#else
/* V2's ES8389 and the AIR's ES8390 sit behind esp_codec_dev: one output and one
 * input handle on a shared codec and I2S bus, opened and closed by the driver's
 * kActive/kSleep. The ES8390 is driven through the ES8389 codec interface
 * (LILYGO's driver does exactly that), so the two boards differ only in which
 * accessor names the handles. Everything below is written once against these. */
#if BOARD_IS_V2
namespace codec_cfg = lilygo_device_driver::t_display_p4::device::es8389;
using CodecMode = Driver::Es8389OperatingMode;
static bool codec_ready(Driver &d)
{
    return d.IsEs8389Ready();
}
static bool codec_set_mode(Driver &d, CodecMode m)
{
    return d.SetEs8389OperatingMode(m);
}
static esp_codec_dev_handle_t codec_out(Driver &d)
{
    return d.es8389_output_codec_dev();
}
static esp_codec_dev_handle_t codec_in(Driver &d)
{
    return d.es8389_input_codec_dev();
}
#else
namespace codec_cfg = lilygo_device_driver::t_display_p4_air::device::es8390;
using CodecMode = Driver::Es8390OperatingMode;
static bool codec_ready(Driver &d)
{
    return d.IsEs8390Ready();
}
static bool codec_set_mode(Driver &d, CodecMode m)
{
    return d.SetEs8390OperatingMode(m);
}
static esp_codec_dev_handle_t codec_out(Driver &d)
{
    return d.es8390_output_codec_dev();
}
static esp_codec_dev_handle_t codec_in(Driver &d)
{
    return d.es8390_input_codec_dev();
}
#endif
/* The volume as esp_codec_dev takes it, 0..100 on its default curve (-50 dB to
 * 0 dB, 0 = mute) -- the mapping LILYGO's own firmware uses on both boards.
 * V1's 6 dB of headroom and 24 dB window were measured on V1's speaker and are
 * not carried over. Kept here because the handles only take it while open. */
static int s_volume_pct = 100;
#endif

static SemaphoreHandle_t s_imu_lock;   /* see board_read_motion */

#if BOARD_IS_BASE
/* THE GNSS IS IDENTIFIED WHEN SOMETHING FIRST WANTS IT, NOT AT BOOT.
 *
 * Measured on V1: InitL76k() was 2.6 s of a 5.2 s driver init. It
 * opens the UART at 9600, waits for an NMEA sentence that never comes (the
 * module kept the 115200 it was given last boot, because the 3V3 rail is never
 * cut), retries at 115200, then sets the rate, 5 Hz and sleep -- and nothing
 * uses the receiver until svc_gnss is asked for a fix. So boot only puts it to
 * sleep (two expander writes and the wake line, what InitL76k() ends with) and
 * board_gps_start() runs the full identification on the gnss task the first
 * time. The `missing=` list cannot know the answer yet, so a failed
 * identification is reported from there instead (board_degraded()). */
static bool s_gnss_init_failed;

static bool gnss_sleep_unidentified(Driver &d)
{
    namespace xg = lilygo_device_driver::t_display_p4::gpio::xl9535;
    using Mode = cpp_bus_driver::Xl95x5::Mode;
    if (!d.IsXl9535Ready() || !d.chip().xl9535 || !d.chip().l76k) {
        return false;
    }
    bool ok = d.chip().xl9535->GpioWrite(xg::kGpsWakeUp, 0);
    ok &= d.chip().xl9535->SetGpioMode(xg::kGpsWakeUp, Mode::kOutput);
    ok &= d.chip().l76k->Sleep(true);
    return ok;
}

/* V1's Driver::InitDrivers(kSync), written out so the GNSS can be left out of
 * it (above). Same parts, same order, same arguments as the pinned driver's
 * v1/driver.cpp -- re-read that function when the driver is bumped -- with two
 * differences: no InitL76k(), and no 52 MHz InitSdmmc(), because board_init()
 * mounts the card itself and a mount here would only be undone by that one. */
static bool driver_init_v1(Driver &d)
{
    if (!d.InitMinimal()) {
        return false;   /* expander and the LDO rails */
    }
    bool ok = d.InitBq27220();
    ok &= d.InitSgm38121();
    if (d.InitScreen()) {
        ok &= d.InitTouch();
        ok &= d.InitScreenBacklight();
    } else {
        ok = false;
    }
    ok &= d.InitPcf8563();
    ok &= d.InitAw86224();
    ok &= d.InitEs8311() && d.SetEs8311OperatingMode(Driver::Es8311OperatingMode::kSleep);
    if (!gnss_sleep_unidentified(d)) {
        ESP_LOGW(TAG, "GNSS: could not put the receiver to sleep at boot");
    }
    ok &= d.InitImu();
    ok &= d.InitRadio();
    return ok;
}
#endif

#if BOARD_IS_AIR
/* The AIR's nRF9151 is not powered at boot either: board_gps_start() brings it
 * up the first time svc_gnss wants a fix, and a module that does not answer
 * then is reported by board_degraded(), as V1's L76K is. */
static bool s_gnss_init_failed;
#endif

static volatile bool s_card_exfat;     /* the last mount found an exFAT card */
static volatile bool s_exfat_seen;     /* set by look_for_exfat() during one  */
static volatile bool s_format_wanted;  /* that mount formats an exFAT card    */
static std::atomic<board_sd_format_t> s_format{BOARD_SD_FORMAT_IDLE};
static SemaphoreHandle_t s_card_lock;  /* one mount, format or close at a time */

static bool card_mount(Driver &d)
{
    s_exfat_seen = false;
    const bool ok = d.InitSdmmc("/sdcard");
    s_card_exfat = !ok && s_exfat_seen;
    return ok;
}

extern "C" esp_err_t board_init(void)
{
    s_imu_lock = xSemaphoreCreateMutex();
    s_card_lock = xSemaphoreCreateMutex();
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    const int64_t t0 = esp_timer_get_time();
    const bool full = driver_init_v1(d);
    ESP_LOGI(TAG, "driver init %s in %lld ms", full ? "complete" : "INCOMPLETE",
        (long long)((esp_timer_get_time() - t0) / 1000));
#else
    const bool full = d.Init(Driver::InitMode::kSync);
#endif

#if BOARD_IS_AIR
    /* AIR's normal Init() leaves NFC to its caller. Initialize before the UI
     * exists, then park the reader asleep until the NFC app requests it. */
    if (!d.InitSt25r3916()) {
        ESP_LOGW(TAG, "onboard NFC unavailable");
    } else if (d.chip().st25r3916->StartLowPowerMode() != RFAL_ERR_NONE) {
        ESP_LOGW(TAG, "onboard NFC would not enter low power mode");
    }
#endif

    /* A FAILED Init() IS NOT A REASON TO STOP.
     *
     * Returning ESP_FAIL would halt app_main, so one sulking peripheral would
     * take the whole device down to a log line over serial -- when the first
     * thing you want from hardware is a screen telling you which part of it did
     * not come up.
     *
     * The driver reports per-peripheral status, so we can ask instead of
     * guessing. THE SCREEN IS THE ONLY THING WE CANNOT DO
     * WITHOUT — with no panel there is nowhere to report anything, and that is
     * the one case still worth refusing. */
    if (!full) {
        ESP_LOGE(TAG, "device driver Init() reported a failure — booting degraded");
    }
    if (!d.IsScreenReady()) {
        ESP_LOGE(TAG, "no panel: nothing could be shown, so there is nothing to do");
        return ESP_FAIL;
    }

    /* WAKE THE PANEL AFTER THE VIDEO STREAM IS LIVE, NOT BEFORE.
     *
     * The panel's own init sequence ends with SLPOUT and DISPON -- but that
     * runs inside Rm69a10::Init(), which then calls StartTransmit() to bring up
     * the DPI stream. So DISPON is issued while there is still no video, and
     * this AMOLED does not stay on through that. Every write succeeded, every
     * DSI transfer completed, the frame buffer held the right pixels, and the
     * screen was black.
     *
     * LILYGO's own application does exactly this and no more: InitDevice()
     * finishes with SetScreenSleep(false) after waiting for the screen to be
     * ready. That is SLPOUT followed by DISPON, re-issued with the stream
     * running; without it this panel stays dark. */
    if (!d.SetScreenSleep(false)) {
        ESP_LOGE(TAG, "panel would not wake (SetScreenSleep(false) failed)");
    }

    s_info.target = kTarget;
    s_info.model = d.device_model_info().name;
    const auto &si = d.screen_info();
    s_info.screen_w = si.width;
    s_info.screen_h = si.height;
    s_info.sd_mounted = card_mount(d);
    if (!s_info.sd_mounted) {
        ESP_LOGW(TAG, "microSD not mounted (%s)", s_card_exfat ? "exFAT" : "card absent or InitSdmmc failed");
    }

    /* The driver detects the panel at boot; board_set_brightness dispatches
     * on the same answer. */
    s_info.panel = d.screen_type() == ScreenType::kHi8561 ? BOARD_PANEL_TFT : BOARD_PANEL_AMOLED;
    /* THE MICROPHONE IS THE CODEC'S ADC: board_record_start() below drives that
     * same codec into kCapture. There is no separate part to probe -- if the
     * codec came up, the capture path is there. */
#if BOARD_IS_BASE
    s_info.has_mic = d.IsEs8311Ready();
#else
    /* A DIFFERENT CODEC, and the same argument: an ES8389 on V2, an ES8390 on
     * the AIR. If it came up, its ADC is the microphone. */
#if BOARD_IS_AIR
    s_info.has_mic = d.IsEs8390Ready();
#else
    s_info.has_mic = d.IsEs8389Ready();
#endif
#endif
#if BOARD_HAS_KBD_EXPANSION
    /* AND SOMEBODY HAS TO ASK FOR IT. This read IsTca8418Ready() without ever
     * having initialised the expansion board, so it was reading a status flag
     * that nothing had set -- MEASURED as `kbd=0` in the boot log of a device
     * with the keyboard physically plugged in.
     *
     * InitKeyboardExpansion() is safe to call with nothing attached: it opens
     * the accessory's XL9555 first and gives up there, logging "Keyboard
     * expansion not connected". Its return value is NOT the question, because
     * it ANDs in the CC1101, nRF24 and ST25R3916 that happen to share the
     * accessory -- a sub-radio that will not start is not a keyboard that is
     * absent. That was the exact bug the driver's own keyboard_connected()
     * flag had; asking the key matrix is what replaces it. */
    s_info.has_keyboard = kbd_bring_up();
#else
    s_info.has_keyboard = false;  /* no keyboard accessory on AIR */
#endif

    /* Name what did not come up, one line per part, at WARN so it stands out in
     * a boot log. `board_degraded()` carries the same answer to the UI. */
    static const struct {
        const char *what;
        bool (Driver::*ready)() const;
        bool tft_only;
    } PARTS[] = {
#if BOARD_IS_BASE
        {"touch", &Driver::IsTouchReady, false},
        /* THE AMOLED HAS NO BACKLIGHT: it is the light source, and its
         * brightness is a DCS command. Asking IsPt4103Ready() on one
         * is asking whether a part that does not exist came up, and the answer
         * is always no -- which is exactly what the first boot on real hardware
         * printed, and what Settings would have shown as a red fault row on a
         * perfectly healthy device. */
        {"backlight", &Driver::IsScreenBacklightReady, true},
        {"gauge", &Driver::IsBq27220Ready, false},
        {"expander", &Driver::IsXl9535Ready, false},
        {"regulator", &Driver::IsSgm38121Ready, false},
        {"RTC", &Driver::IsPcf8563Ready, false},
        {"haptics", &Driver::IsAw86224Ready, false},
        {"codec", &Driver::IsEs8311Ready, false},
        /* No GNSS here: it is identified on first use (driver_init_v1), and a
         * failure then reaches board_degraded() through s_gnss_init_failed. */
        /* ICM-20948, or QMI8658 + QMC6309 -- the driver detects which and
         * answers for whichever it found. */
        {"IMU", &Driver::IsImuReady, false},
        {"radio", &Driver::IsRadioReady, false},
#elif BOARD_IS_V2
        /* V2, WHICH IS NEITHER OF THE OTHER TWO.
         *
         * It shares the AIR's power -- AXP517, SY7200A -- and V1's GNSS and
         * keyboard expansion, carries an ES8389 codec, and the LR2021 it
         * shares with the AIR (V1 carries an SX1262 or an LR2021). Its motion sensing is the AIR's BHI260AP with a QMC6309
         * magnetometer beside it.
         *
         * NOT LISTED, because the board does not have them: no fuel gauge (the
         * AXP517 is charger and gauge in one and answers under "PMU") and no
         * RTC (V2 uses the ESP32-P4's internal one -- LILYGO's own rtc example
         * splits exactly on this macro).
         *
         * NOT VERIFIED ON HARDWARE. There is no V2 board here; this is what the
         * driver's API says the parts are. */
        {"touch", &Driver::IsTouchReady, false},
        {"backlight", &Driver::IsScreenBacklightReady, true},
        {"PMU", &Driver::IsAxp517Ready, false},
        {"expander", &Driver::IsXl9535Ready, false},
        {"regulator", &Driver::IsSgm38121Ready, false},
        {"haptics", &Driver::IsAw86224Ready, false},
        {"codec", &Driver::IsEs8389Ready, false},
        {"GNSS", &Driver::IsL76kReady, false},
        {"IMU", &Driver::IsBhi260apReady, false},
        {"compass", &Driver::IsQmc6309Ready, false},
        {"radio", &Driver::IsLr2021Ready, false},
#else
        /* THE AIR. Close to V2 -- AXP517, SY7200A, BHI260AP + QMC6309, LR2021,
         * the same two panels -- with an ES8390 codec, no L76K and no keyboard
         * expansion. Writing the list out keeps each board's parts readable in
         * one place.
         *
         * NOT LISTED: the NRF9151, identified on first use and reported by
         * board_degraded() (see board_gps_start), and the ST25R3916, whose
         * failure board_init() logs when it brings the reader up.
         *
         * NOT VERIFIED ON HARDWARE. There is no AIR board here; this is what
         * the driver's own API says the parts are. The first boot on a real one
         * is what turns this from plausible into known. */
        {"touch", &Driver::IsTouchReady, false},
        {"backlight", &Driver::IsScreenBacklightReady, true},
        {"PMU", &Driver::IsAxp517Ready, false},
        {"expander", &Driver::IsXl9535Ready, false},
        {"regulator", &Driver::IsSgm38121Ready, false},
        {"RTC", &Driver::IsRx8130ceReady, false},
        {"haptics", &Driver::IsAw86224Ready, false},
        {"codec", &Driver::IsEs8390Ready, false},
        {"IMU", &Driver::IsBhi260apReady, false},
        {"compass", &Driver::IsQmc6309Ready, false},
        {"radio", &Driver::IsLr2021Ready, false},
#endif
    };
    s_missing[0] = '\0';
    for (const auto &p : PARTS) {
        if (p.tft_only && s_info.panel != BOARD_PANEL_TFT) {
            continue;
        }
        if ((d.*(p.ready))()) {
            continue;
        }
        ESP_LOGW(TAG, "peripheral not ready: %s", p.what);
        if (s_missing[0]) {
            strlcat(s_missing, ", ", sizeof s_missing);
        }
        strlcat(s_missing, p.what, sizeof s_missing);
    }

    /* While internal RAM is at its emptiest. See board_jpeg_warm(). */
    board_jpeg_warm();

    ESP_LOGI(TAG, "%s ready — %dx%d panel=%d kbd=%d mic=%d sd=%d%s%s", s_info.model, s_info.screen_w,
        s_info.screen_h, s_info.panel, s_info.has_keyboard, s_info.has_mic, s_info.sd_mounted,
        s_missing[0] ? " missing=" : "", s_missing);
    return ESP_OK;
}

extern "C" const char *board_degraded(void)
{
#if BOARD_IS_BASE || BOARD_IS_AIR
    /* The one part that can fail after boot. Composed on the reader's side so
     * the gnss task never writes a string the UI may be reading. */
    if (s_gnss_init_failed) {
        static char with_gnss[sizeof s_missing + 8];
        strlcpy(with_gnss, s_missing, sizeof with_gnss);
        if (with_gnss[0]) {
            strlcat(with_gnss, ", ", sizeof with_gnss);
        }
        strlcat(with_gnss, "GNSS", sizeof with_gnss);
        return with_gnss;
    }
#endif
    return s_missing[0] ? s_missing : NULL;
}

extern "C" const board_info_t *board_info(void)
{
    return &s_info;
}

/* See board_screen_off(): the stream is deleted while the panel sleeps. */
static volatile bool s_flush_busy;   /* a DPI copy is in flight */
static bool s_stream_down;           /* DPI panel and DSI bus deleted */
static bool s_screen_closing;        /* shutting down: no more frames */
static bool s_screen_dark;           /* board_screen_off(true) is in force */

extern "C" esp_lcd_panel_handle_t board_display_panel(void)
{
    auto &d = Driver::GetInstance();
    auto mipi = d.bus().screen_mipi_bus;
    return mipi ? mipi->device_handle() : nullptr;
}

extern "C" esp_err_t board_set_brightness(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    auto &d = Driver::GetInstance();
    /* No DSI link to send the command over; os_power sets it again on wake.
     * Dark is the same answer: on a TFT this would light the backlight
     * behind a blank panel. */
    if (s_stream_down || s_screen_dark) {
        return ESP_ERR_INVALID_STATE;
    }

    if (d.screen_type() != ScreenType::kHi8561) {
        /* AMOLED: the panel IS the light source, so the DCS brightness command
         * is the right and only control. */
        const uint8_t level = static_cast<uint8_t>((int)percent * 255 / 100);
        if (d.chip().rm69a10) {
            d.chip().rm69a10->SetBrightness(level);
            return ESP_OK;
        }
        return ESP_ERR_INVALID_STATE;
    }

    /* TFT: THE PANEL COMMAND IS THE WRONG KNOB.
     *
     * Both panels answer SetBrightness by writing DCS WRDISBV (0x51), which on
     * an AMOLED sets emission and on a TFT asks the panel to dim a backlight it
     * does not drive. The HI8561's light comes from an LED string on a separate
     * PWM -- the PT4103 driver, `chip().pt4103` -- which this code was leaving
     * wherever the boot fade put it: 100 %.
     *
     * LILYGO's own reference application drives this panel through that PWM and
     * not through the panel command, which is the evidence that decided it.
     *
     * THE MAP IS QUADRATIC, and that is not decoration. Perceived brightness is
     * roughly the square root of luminance, so a linear duty makes the bottom
     * of the slider useless and the top indistinguishable. Squaring the input
     * spreads the useful range across the travel. Same shape LILYGO uses.
     *
     * The 10 % floor is theirs too, and it is a safety rather than a taste: a
     * backlight at 1 % on this panel is a screen you cannot read to find the
     * slider you just moved. */
    if (BOARD_BACKLIGHT(d)) {
        static constexpr uint32_t kScale = 1000;
        static constexpr uint32_t kFloorPercent = 10;

        uint32_t p = percent;
        if (p > 0 && p < kFloorPercent) {
            p = kFloorPercent;
        }

        cpp_bus_driver::Pwm::DutyCycle duty;
        duty.scale = kScale;
        /* value = p^2 * scale / 100^2, rounded rather than truncated. */
        duty.value = (p * p * kScale + (100u * 100u) / 2) / (100u * 100u);
        BOARD_BACKLIGHT(d)->SetDuty(duty);
        return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

/* ---- microSD ---- */

extern "C" bool board_mac(uint8_t out[6])
{
    if (out == nullptr) {
        return false;
    }
    /* The efuse base MAC, which is burned at the factory and identical across
     * reboots and reflashes -- unlike esp_read_mac(ESP_MAC_WIFI_STA), which on
     * this board would ask about a radio that lives on the co-processor. */
    return esp_efuse_mac_get_default(out) == ESP_OK;
}

extern "C" bool board_sd_mounted(void)
{
    return s_info.sd_mounted;
}

extern "C" bool board_sd_exfat(void)
{
    return s_card_exfat;
}

static volatile bool s_card_closing;   /* see __wrap_esp_vfs_fat_sdcard_unmount() */
static sdmmc_card_t *s_card;           /* mounted; set and cleared by the wraps */

/* Whether the card answers and can take a transfer. An answer alone is not
 * enough: a card that lost its supply for a moment can keep replying while stuck
 * in the middle of a transfer, and then every read fails until it is powered
 * again. The host runs one transaction at a time, so none is open here. */
static bool card_alive(void)
{
    sdmmc_command_t cmd = {};
    cmd.opcode = MMC_SEND_STATUS;
    cmd.arg = MMC_ARG_RCA(s_card->rca);
    cmd.flags = SCF_CMD_AC | SCF_RSP_R1;
    cmd.timeout_ms = 1000;
    if (s_card->host.do_transaction(s_card->host.slot, &cmd) != ESP_OK || cmd.error != ESP_OK) {
        return false;
    }
    constexpr uint32_t kSendingData = 5;
    constexpr uint32_t kReceivingData = 6;
    const uint32_t state = MMC_R1_CURRENT_STATE(cmd.response);
    return state != kSendingData && state != kReceivingData;
}

static bool card_poll(void)
{
    static int64_t next_try_us = 0;

    auto &drv = Driver::GetInstance();

    if (s_card_closing) {
        return false;      /* shutting down: it must not come back */
    }
    if (s_info.sd_mounted) {
        /* No card-detect line, so ask the card itself. stat("/sdcard") would
         * not do: ESP-IDF answers for the root of a volume without touching
         * the card. Two misses in a row, so one bad reply is not a removal. */
        static int misses = 0;
        misses = card_alive() ? 0 : misses + 1;
        if (misses >= 2) {
            ESP_LOGW(TAG, "microSD went away");
            /* Through the driver: it owns the sdmmc_card_t and cuts the card's
             * power. False while a file operation holds the volume; the next
             * poll tries again. */
            if (drv.DeinitSdmmc()) {
                misses = 0;
                s_info.sd_mounted = false;
                next_try_us = esp_timer_get_time() + 1000000;
            }
        }
        return s_info.sd_mounted;
    }

    int64_t now = esp_timer_get_time();
    if (now < next_try_us) {
        return false;      /* don't hammer the SDMMC host */
    }
    next_try_us = now + 2000000;              /* retry about every 2 s */

    if (card_mount(drv)) {
        ESP_LOGI(TAG, "microSD mounted");
        s_info.sd_mounted = true;
    }
    return s_info.sd_mounted;
}

extern "C" bool board_sd_poll(void)
{
    /* Never waits: this is the LVGL task, and a format takes seconds. */
    if (xSemaphoreTake(s_card_lock, 0) != pdTRUE) {
        return s_info.sd_mounted;
    }
    const bool mounted = card_poll();
    xSemaphoreGive(s_card_lock);
    return mounted;
}

static void format_task(void *)
{
    xSemaphoreTake(s_card_lock, portMAX_DELAY);
    bool ok = s_info.sd_mounted;
    if (!ok && !s_card_closing) {
        const int64_t t0 = esp_timer_get_time();
        s_format_wanted = true;
        ok = card_mount(Driver::GetInstance());
        s_format_wanted = false;
        s_info.sd_mounted = ok;
        ESP_LOGI(TAG, "microSD format %s in %lld ms", ok ? "done" : "failed", (esp_timer_get_time() - t0) / 1000);
    }
    s_format = ok ? BOARD_SD_FORMAT_IDLE : BOARD_SD_FORMAT_FAILED;
    xSemaphoreGive(s_card_lock);
    vTaskDelete(nullptr);
}

extern "C" bool board_sd_format_start(void)
{
    if (!s_card_exfat || s_format == BOARD_SD_FORMAT_BUSY) {
        return false;
    }
    s_format = BOARD_SD_FORMAT_BUSY;
    if (xTaskCreate(format_task, "sd_format", 6144, nullptr, 2, nullptr) != pdPASS) {
        s_format = BOARD_SD_FORMAT_FAILED;
        return false;
    }
    return true;
}

extern "C" board_sd_format_t board_sd_format_state(void)
{
    return s_format;
}

/* THE VOLUME IS NEVER UNMOUNTED: it is parked, and a returning card is brought
 * up under it.
 *
 * Any task may be inside a file operation when the card is pulled or the system
 * shuts down, and esp_vfs_fat_sdcard_unmount() frees the volume's mutexes and
 * its context under it: an assert in spinlock_acquire() or _lock_close().
 * Unmounting would save nothing either -- f_mount(NULL) writes nothing.
 *
 * FatFs runs every operation under one mutex per volume, so taking it waits for
 * the operation in flight. From there:
 *
 *   Card pulled: the disk behind the volume is swapped for one that is never
 *   ready. Open files and new calls get an error, nothing is freed, and
 *   __wrap_esp_vfs_fat_sdmmc_mount() swaps the real disk back in.
 *
 *   Shutdown: the mutex is kept, which holds everyone where they are until the
 *   reset.
 *
 * The driver calls ESP-IDF itself (SdCard), hence the --wrap in CMakeLists.txt. */
static sdmmc_card_t *s_parked_card;   /* its volume is registered, with no disk */

static DSTATUS no_disk_status(BYTE) { return STA_NOINIT | STA_NODISK; }
static DRESULT no_disk_read(BYTE, BYTE *, uint32_t, UINT) { return RES_NOTRDY; }
static DRESULT no_disk_write(BYTE, const BYTE *, uint32_t, UINT) { return RES_NOTRDY; }
static DRESULT no_disk_ioctl(BYTE, BYTE, void *) { return RES_NOTRDY; }
static const ff_diskio_impl_t kNoDisk = {
    .init = no_disk_status,
    .status = no_disk_status,
    .read = no_disk_read,
    .write = no_disk_write,
    .ioctl = no_disk_ioctl,
};

static void card_host_deinit(const sdmmc_host_t &host)
{
    if (host.flags & SDMMC_HOST_FLAG_DEINIT_ARG) {
        host.deinit_p(host.slot);
    } else {
        host.deinit();
    }
}

static bool card_read_sector(void *arg, uint32_t sector, uint8_t *out)
{
    return ff_disk_read(*static_cast<const BYTE *>(arg), out, sector, 1) == RES_OK;
}

/* Looks at a card FatFs could not read, while it still has power. Any failure
 * is worth the look: FatFs takes an exFAT boot sector for a partition table and
 * may end in a read past the end of the card, which is a disk error. */
static bool look_for_exfat(BYTE volume)
{
    WORD sector_size = 0;
    if (ff_disk_ioctl(volume, GET_SECTOR_SIZE, &sector_size) != RES_OK || sector_size != CARD_FS_SECTOR) {
        return false;
    }
    auto *buf = static_cast<uint8_t *>(heap_caps_malloc(CARD_FS_SECTOR, MALLOC_CAP_DMA));
    if (buf) {
        s_exfat_seen = card_fs_is_exfat(card_read_sector, &volume, buf);
        free(buf);
    }
    return s_exfat_seen;
}

/* Makes the exFAT card FAT32, if this mount was asked to. f_mkfs() writes the
 * partition table last, over the mark. */
static bool format_if_wanted(BYTE volume)
{
    if (!s_format_wanted) {
        return false;
    }
    size_t size = 32 * 1024;
    auto *buf = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_DMA));
    if (!buf) {
        size = FF_MAX_SS;      /* the least f_mkfs() works with */
        buf = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_DMA));
    }
    if (!buf) {
        return false;
    }
    card_fs_exfat_mark(buf);
    FRESULT res = FR_DISK_ERR;
    if (ff_disk_write(volume, buf, 0, 1) == RES_OK) {
        const char drive[] = {(char)('0' + volume), ':', 0};
        MKFS_PARM opt = {};
        opt.fmt = FM_FAT32;
        opt.n_fat = 2;
        opt.align = 8192;      /* data on a 4 MB boundary, as SD cards erase */
        res = f_mkfs(drive, &opt, buf, size);
    }
    free(buf);
    if (res != FR_OK) {
        ESP_LOGE(TAG, "microSD format: %d", res);
    }
    return res == FR_OK;
}

/* ESP-IDF powers down a card that does not mount before saying so, and this is
 * the last call before that. */
extern "C" FRESULT __real_f_mount(FATFS *fs, const TCHAR *path, BYTE opt);
extern "C" FRESULT __wrap_f_mount(FATFS *fs, const TCHAR *path, BYTE opt)
{
    const FRESULT res = __real_f_mount(fs, path, opt);
    if (res != FR_OK && fs && opt && look_for_exfat(fs->pdrv) && format_if_wanted(fs->pdrv)) {
        return __real_f_mount(fs, path, opt);
    }
    return res;
}

/* Has FatFs look at the volume, reading its boot sector if it is not mounted. */
static FRESULT volume_probe(BYTE volume)
{
    const char root[] = {(char)('0' + volume), ':', '/', 0};
    FF_DIR dir;
    const FRESULT res = f_opendir(&dir, root);
    if (res == FR_OK) {
        f_closedir(&dir);
    }
    return res;
}

extern "C" esp_err_t __wrap_esp_vfs_fat_sdcard_unmount(const char *base_path, sdmmc_card_t *card)
{
    const BYTE volume = ff_diskio_get_pdrv_card(card);
    if (volume == 0xff || !ff_mutex_take(volume)) {
        ESP_LOGW(TAG, "microSD still busy");
        /* At shutdown the rail goes anyway; the host stays for its user. */
        return s_card_closing ? ESP_OK : ESP_ERR_TIMEOUT;
    }
    card_host_deinit(card->host);
    if (!s_card_closing) {
        ff_diskio_register(volume, &kNoDisk);
        s_parked_card = card;
        ff_mutex_give(volume);
    }
    return ESP_OK;
}

extern "C" esp_err_t __real_esp_vfs_fat_sdmmc_mount(
    const char *base_path, const sdmmc_host_t *host, const void *slot,
    const esp_vfs_fat_mount_config_t *config, sdmmc_card_t **out_card);
extern "C" esp_err_t __wrap_esp_vfs_fat_sdmmc_mount(
    const char *base_path, const sdmmc_host_t *host, const void *slot,
    const esp_vfs_fat_mount_config_t *config, sdmmc_card_t **out_card)
{
    if (!s_parked_card) {
        const esp_err_t first =
            __real_esp_vfs_fat_sdmmc_mount(base_path, host, slot, config, out_card);
        s_card = first == ESP_OK ? *out_card : nullptr;
        return first;
    }
    sdmmc_card_t *card = s_parked_card;
    const BYTE volume = ff_diskio_get_pdrv_card(card);

    /* FatFs must forget the card that left before it can see this one, or it
     * would write the old allocation table over the new card. Finding no disk
     * is what makes it forget. */
    if (volume_probe(volume) != FR_NOT_READY) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = host->init();
    if (err != ESP_OK) {
        return err;
    }
    err = sdmmc_host_init_slot(host->slot, static_cast<const sdmmc_slot_config_t *>(slot));
    if (err == ESP_OK) {
        err = sdmmc_card_init(host, card);   /* nobody reaches it while parked */
    }
    if (err == ESP_OK && !ff_mutex_take(volume)) {
        err = ESP_ERR_TIMEOUT;
    }
    if (err != ESP_OK) {
        card_host_deinit(*host);
        return err;
    }
    ff_diskio_register_sdmmc(volume, card);
    ff_sdmmc_set_disk_status_check(volume, config->disk_status_check_enable);
    s_parked_card = nullptr;
    ff_mutex_give(volume);

    FRESULT found = volume_probe(volume);
    if (found != FR_OK && look_for_exfat(volume) && format_if_wanted(volume)) {
        found = volume_probe(volume);
    }
    if (found != FR_OK) {                    /* no file system we can read */
        __wrap_esp_vfs_fat_sdcard_unmount(base_path, card);
        return ESP_FAIL;
    }
    s_card = card;
    *out_card = card;
    return ESP_OK;
}

extern "C" void board_sd_unmount(void)
{
    if (s_card_closing) {
        return;
    }
    s_card_closing = true;
    xSemaphoreTake(s_card_lock, portMAX_DELAY);   /* lets a format end; kept until the reset */
    if (!s_info.sd_mounted) {
        return;
    }
    Driver::GetInstance().DeinitSdmmc();
    s_info.sd_mounted = false;
}

extern "C" bool board_sd_usage(uint64_t *total_bytes, uint64_t *free_bytes)
{
    if (!s_info.sd_mounted) {
        return false;
    }
    uint64_t total = 0;
    uint64_t freeb = 0;
    if (esp_vfs_fat_info("/sdcard", &total, &freeb) != ESP_OK) {
        return false;
    }
    if (total_bytes) {
        *total_bytes = total;
    }
    if (free_bytes) {
        *free_bytes = freeb;
    }
    return true;
}

#if BOARD_IS_BASE
/* The line between CHARGE and RELAX, in mA: the gauge's own default Quit
 * Current, so this agrees with the mode the gauge itself would report. The
 * LGS4056H ends a charge at a tenth of its programmed current; where that
 * lands against 40 mA on this board is not measured, so the last minutes of a
 * taper may read as paused rather than charging, just before FC sets. */
static constexpr int kChargeCurrentMa = 40;

/* The LGS4056H ends a charge short of what the gauge calls full -- the board
 * has been seen idle at 97 % on a cable -- so at or above this an idle cable
 * is a finished charge, not a missing battery. */
static constexpr int kTerminatedSoc = 95;

/* How long a cable must sit idle below kTerminatedSoc before the battery is
 * called disconnected: long enough to ride out the gauge's 1 s current update
 * and its 20 s cadence in SLEEP when a switch is flipped back on. */
static constexpr int64_t kDisconnectedUs = 5LL * 1000 * 1000;

static void bat_defaults(board_battery_t *out)
{
    *out = board_battery_t{};
    out->percent = out->health = out->cycles = out->minutes_left = -1;
    out->current_ma = out->power_mw = out->voltage_mv = -1;
    out->capacity_mah = out->full_mah = out->design_mah = -1;
}

/* One read of the gauge, which must be initialised. Only the gauge task below
 * calls it. False when the gauge did not answer. */
static bool gauge_read(board_battery_t *out)
{
    bat_defaults(out);
    auto &g = *Driver::GetInstance().chip().bq27220;

    cpp_bus_driver::Bq27220::BatteryStatus st;
    if (!g.GetBatteryStatus(st)) {
        return false;
    }

    out->present = st.flag.battery_present;
    out->full = st.flag.full_charged;

    /* NO BATTERY, AND YET WE ARE RUNNING: then it is the cable. The gauge
     * answering at all says the part is powered, and with BATTPRES clear the
     * only thing left to power it is the charger's input. Everything below
     * describes a pack, so it stops here. */
    if (!out->present) {
        out->external = true;
        return true;
    }

    /* DSG clear means the pack is not supplying the system, which is true both
     * while charging AND while sitting full on a cable. `external` is the one
     * the UI wants for "is a cable in": a charging flag alone vanishes the moment
     * the battery reports full, with the cable still in (LILYGO's AIR firmware
     * handles the same case on the AXP517).
     *
     * BUT DSG CLEAR IS TWO MODES, NOT ONE. TI's TRM (SLUUBD4A 1.1.11): the
     * BatteryStatus() [DSG] flag is set only in DISCHARGE, and is clear in
     * CHARGE *and* in RELAXATION -- the mode the gauge sits in when the current
     * is below Quit Current (40 mA by default) either way. "Not DSG and not
     * full" would call a charge that stopped short of full -- a hot pack, a
     * charger that terminated early -- charging. What
     * tells CHARGE from RELAX is the size of the current, and a magnitude needs
     * no opinion about the register's sign (see below): with DSG clear the
     * current cannot be a discharge above the DSG threshold, so anything well
     * clear of Quit Current is going in. */
    const int cur = static_cast<int>(g.GetCurrent());
    const int cur_mag = cur < 0 ? -cur : cur;
    out->external = !st.flag.discharging;
    out->charging = out->external && !out->full && cur_mag >= kChargeCurrentMa;
    out->percent = static_cast<int>(g.GetStatusOfCharge());

    /* THE BATTERY SWITCH IS INVISIBLE TO BATTPRES. Measured on two
     * V1 boards: with the switch off and USB in, BATTPRES stays set, SOC stays
     * where it was, and the only thing that changes is that nothing flows --
     * 0-9 mA, the gauge drops to SLEEP, and the voltage it reads is the
     * charger's open output (3.99 V, then 4.09 V), not a cell. Switched back
     * on, 560 mA went in within one read.
     *
     * So: a cable in, nothing going in, and not full is not a state a
     * connected cell stays in -- the charger would be charging it -- except at
     * the very top, where the LGS4056H has terminated before the gauge sets FC.
     * Near full it is a finished charge; below that, once it has lasted a few
     * seconds, the pack is not connected and nothing below describes it.
     *
     * CHGINH is NOT used, though it looked like the reason: LILYGO configure
     * the gauge on its INTERNAL temperature (TemperatureMode::kInternal), which
     * is the die heating under the charge current -- 38 to 46 C in 30 s -- and
     * the flag is only the gauge's opinion. It set at 45 C and the charger went
     * on putting 565 mA in regardless. */
    static int64_t idle_since = 0;
    const bool idle_on_cable = out->external && !out->full && !out->charging;
    if (idle_on_cable && out->percent >= kTerminatedSoc) {
        out->full = true;
        idle_since = 0;
    } else if (idle_on_cable) {
        const int64_t now = esp_timer_get_time();
        if (idle_since == 0) {
            idle_since = now;
        }
        if (now - idle_since >= kDisconnectedUs) {
            out->present = false;
            out->percent = -1;
            return true;
        }
    } else {
        idle_since = 0;
    }
    out->health = static_cast<int>(g.GetStatusOfHealth());
    out->cycles = static_cast<int>(g.GetCycleCount());

    /* And no estimate at all on a charger at 100 %: this asked the gauge for a
     * time-to-EMPTY, which is a countdown to nothing while the cable is in. */
    if (out->external && out->full) {
        out->minutes_left = -1;
    } else {
        uint16_t mins = out->charging ? g.GetTimeToFull() : g.GetTimeToEmpty();
        out->minutes_left = (mins == 0xFFFF) ? -1 : static_cast<int>(mins);
    }

    /* THE MAGNITUDE, AND THE FLAGS SAY THE DIRECTION. The CURRENT register is
     * signed and the two sources disagree about the sign convention -- TI's
     * datasheet says negative is discharge, cpp_bus_driver's header says
     * discharge is usually positive -- so believing either one would put a
     * minus sign in front of a number half the time and nowhere to check it.
     * `st.flag.discharging` is not ambiguous, and it is already what `charging`
     * and `external` above are built from. */
    out->current_ma = cur_mag;
    out->voltage_mv = static_cast<int>(g.GetVoltage());
    /* POWER IS VOLTAGE TIMES CURRENT, NOT AveragePower(). MEASURED on V1
     * (on battery, eleven 40 s windows): AveragePower() read about
     * a tenth of V x I -- 130 mW against 1,435 mW with the screen on -- while
     * Current() agreed with the pack: SoC fell 8 % of 1000 mAh in 13.5 min at
     * a mean ~400 mA. Settings showed that tenth as the device's draw. Both
     * factors come from the same gauge in the same read. */
    out->power_mw = (out->voltage_mv > 0) ? out->voltage_mv * cur_mag / 1000 : -1;

    /* Celsius in tenths, so the screen can show one decimal without this
     * having to know that it wants to. NOT the pack: LILYGO put the gauge in
     * TemperatureMode::kInternal, so this is its own die, which warms by
     * several degrees under the charge current (measured 38 -> 46 C in 30 s). */
    out->temp_c10 = static_cast<int>(g.GetTemperatureCelsius() * 10.0f);
    out->has_temp = true;

    out->capacity_mah = static_cast<int>(g.GetRemainingCapacity());
    out->full_mah = static_cast<int>(g.GetFullChargeCapacity());
    out->design_mah = static_cast<int>(g.GetDesignCapacity());
    return true;
}

/* THE GAUGE HAS A TASK OF ITS OWN, AND THE UI READS A COPY.
 *
 * Measured on two V1 boards: with the battery switch off the gauge
 * can stop answering altogether -- "Battery not available" and no icon. The
 * driver initialises the gauge once, at boot; boot with the switch off, or
 * lose the gauge later, and nothing would initialise it again. And the gauge keeps its profile in RAM,
 * so one that loses power comes back on TI's defaults, not LILYGO's 1000 mAh.
 *
 * Re-initialising is the answer, and it cannot run on the UI task: it
 * applies the battery profile through CFG_UPDATE, which waits on the part for
 * up to seconds, and the status bar reads the battery from an LVGL timer. So
 * one task owns the gauge -- polls it, re-initialises it whenever it has not
 * answered, and leaves the result in a cache that board_battery_read() copies
 * without touching the bus. */
static constexpr int kGaugePollMs = 1000;
static constexpr int kGaugeRetryMs = 5000;   /* re-init attempts, no faster */
static constexpr int kGaugeMissedPolls = 3;     /* silent this long = gone     */

static portMUX_TYPE s_bat_mux = portMUX_INITIALIZER_UNLOCKED;
static board_battery_t s_bat_cache;
static TaskHandle_t s_gauge_task;

static void bat_publish(const board_battery_t *b)
{
    portENTER_CRITICAL(&s_bat_mux);
    s_bat_cache = *b;
    portEXIT_CRITICAL(&s_bat_mux);
}

/* WHAT A SILENT GAUGE MEANS ON THIS BOARD. It is powered from the battery
 * node, and we are running, so the power is coming from the cable: report the
 * cable alone -- the same state as the switch off with the gauge still
 * answering -- rather than "no battery information", which is what drew no
 * icon at all. */
static void bat_publish_cable_only(void)
{
    board_battery_t b;
    bat_defaults(&b);
    b.present = false;
    b.external = true;
    bat_publish(&b);
}

static void gauge_task(void *)
{
    auto &d = Driver::GetInstance();
    bool need_init = !d.IsBq27220Ready();
    int missed = need_init ? kGaugeMissedPolls : 0;
    int64_t last_init = 0;
    bool was_ok = !need_init;

    for (;;) {
        const int64_t now = esp_timer_get_time();
        if (need_init && (last_init == 0 || now - last_init >= kGaugeRetryMs * 1000LL)) {
            last_init = now;
            if (d.InitBq27220()) {
                need_init = false;
                missed = 0;
                ESP_LOGI(TAG, "gauge: initialised");
            }
        }

        board_battery_t b;
        if (!need_init && gauge_read(&b)) {
            missed = 0;
            bat_publish(&b);
            if (!was_ok) {
                ESP_LOGI(TAG, "gauge: answering");
            }
            was_ok = true;
        } else {
            if (missed < kGaugeMissedPolls) {
                missed++;
            }
            if (missed >= kGaugeMissedPolls) {
                /* Whatever brought it back will have reset it, so the next
                 * time it answers it gets the profile again first. */
                need_init = true;
                bat_publish_cable_only();
                if (was_ok) {
                    ESP_LOGW(TAG, "gauge: not answering -- on the cable alone");
                }
                was_ok = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(kGaugePollMs));
    }
}
#endif

extern "C" bool board_battery_read(board_battery_t *out)
{
    if (out == nullptr) {
        return false;
    }
#if BOARD_IS_BASE
    if (!Driver::GetInstance().chip().bq27220) {
        bat_defaults(out);
        return false;
    }
    /* Started on first use, and filled once synchronously here so the first
     * caller -- the boot banner -- has a real answer rather than an empty
     * cache. That one read happens before the UI exists. */
    if (s_gauge_task == nullptr) {
        board_battery_t b;
        if (Driver::GetInstance().IsBq27220Ready() && gauge_read(&b)) {
            bat_publish(&b);
        } else {
            bat_publish_cable_only();
        }
        /* Stack in BYTES (ESP-IDF). The re-init path goes through the
         * driver's logging, which formats. */
        xTaskCreate(gauge_task, "gauge", 4096, nullptr, 2, &s_gauge_task);
    }
    portENTER_CRITICAL(&s_bat_mux);
    *out = s_bat_cache;
    portEXIT_CRITICAL(&s_bat_mux);
    return true;
#elif BOARD_HAS_AXP517_PMU
    return board_axp517_battery_read(out);
#else
    bat_defaults(out);
    return false;
#endif
}

/* --- the keyboard accessory ---------------------------------------------- */

#if BOARD_HAS_KBD_EXPANSION
namespace kbd_gpio = lilygo_device_driver::t_display_p4::keyboard_expansion::gpio;

/* Modifier state, which is the whole reason this is not a lookup table.
 *
 * Shift and Fn are held; Caps latches. All three are keys on the same matrix,
 * so their state can only be known by having watched the events go past --
 * which is exactly the bookkeeping every caller would otherwise duplicate. */
static bool s_shift, s_fn, s_caps;
/* Alt changes no character, so board_read_key() has no use for it -- it is
 * tracked only because the indicator LEDs can show it. */
static bool s_alt;

/* HOT PLUG IS LILYGO'S RECIPE (lilygobox-espidf, t_display_p4/
 * keyboard_expansion.cpp), measured on V1:
 *
 * - Pulled out, the attach line drops (the mainboard's pull-down wins) and the
 *   TCA8418 stops answering on I2C -- but every IsXxxReady() flag in the driver
 *   stays true, because nothing but a deinit clears them. So "present" cannot
 *   be a driver flag alone: a low line has to be confirmed by asking the chip,
 *   and KBD_FAILS reads that fail in a row mean it is gone. A low line with a
 *   chip that answers is only a key waiting to be read.
 * - Gone, the accessory is torn down with DeinitKeyboardExpansion(kForced),
 *   which sends no commands to chips that are not there but does release the
 *   host's SPI/I2C handles (or reconnecting would run out of SPI device slots).
 * - Any deinit ends in gpio_reset_pin() on the attach line, which leaves it
 *   PULLED UP: from then on it reads "attached" for ever. So after every
 *   teardown, and after every failed bring-up, the line is re-armed as an input
 *   with the pull-down, which is what InitKeyboardExpansion() itself does once
 *   the expander answers.
 * - Plugged back in, the line must read high on two probes in a row before the
 *   whole accessory is brought up again (LILYGO debounces the edge too).
 *
 * Everything here that touches the accessory's chips holds s_kbd_mux, so the
 * LED task cannot be half-way through an XL9555 write while the objects it
 * writes through are being destroyed. */
#define KBD_FAILS 3
static SemaphoreHandle_t s_kbd_mux;
static int s_kbd_fails;     /* consecutive I2C failures with the line low */
static int s_kbd_seen;      /* consecutive probes that saw the line high, while absent */

static void kbd_lock(void)
{
    if (s_kbd_mux == nullptr) {
        s_kbd_mux = xSemaphoreCreateRecursiveMutex();
    }
    xSemaphoreTakeRecursive(s_kbd_mux, portMAX_DELAY);
}
static void kbd_unlock(void)
{
    xSemaphoreGiveRecursive(s_kbd_mux);
}

static void kbd_arm_attach_line(void)
{
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << kbd_gpio::tca8418::kInt,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
        .hys_ctrl_mode = GPIO_HYS_SOFT_DISABLE,
    };
    gpio_config(&io);
}

static bool kbd_line_high(void)
{
    return gpio_get_level((gpio_num_t)kbd_gpio::tca8418::kInt) != 0;
}

/* Init, and if the key matrix answered, wake what has to be awake. False with
 * everything released again otherwise. */
static bool kbd_bring_up(void)
{
    auto &d = Driver::GetInstance();
    kbd_lock();
    d.InitKeyboardExpansion();
    const bool up = d.IsTca8418Ready();
    if (up) {
        /* Init leaves the whole accessory asleep, which for the key matrix is
         * only about the radios beside it -- the TCA8418 has no sleep command
         * and keeps scanning either way. Waking it is what makes the backlight
         * and the indicator LEDs answer. */
        d.SetKeyboardExpansionOperatingMode(Driver::KeyboardExpansionOperatingMode::kActive);
        /* THE NFC READER SLEEPS UNTIL THE NFC APP WANTS IT. Waking the whole
         * accessory above also woke the ST25R3916, and there is no reason for a
         * 13.56 MHz reader to be powered while nobody is reading a card -- it is
         * only active inside the NFC app, which wakes it in board_nfc_read_start
         * and sleeps it again in board_nfc_stop. */
        d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
        /* The accessory comes up with its backlight output parked low, which
         * is a state and not an absence -- say so, so the screen shows 0 and
         * not "unavailable". */
        s_kbd_backlight = 0;
    } else {
        /* Nothing there, or an XL9555 with no key matrix behind it. Release
         * the handles Init created and put the attach line back on its
         * pull-down: Init gives up before configuring it when the expander
         * does not answer, and a deinit leaves it pulled up. */
        d.DeinitKeyboardExpansion(Driver::KeyboardExpansionDeinitMode::kForced);
        kbd_arm_attach_line();
    }
    s_shift = s_fn = s_caps = s_alt = false;
    s_kbd_fails = 0;
    kbd_unlock();
    return up;
}

/* The accessory has gone. Stop everything that drives its radios -- each stop
 * waits for its own task -- then release the chips. Runs on the task that
 * probes (the OS tick), the same one that then sends a keyboard-gated app
 * home. */
static void kbd_tear_down(void)
{
    ESP_LOGW(TAG, "keyboard accessory removed");
    board_nfc_stop();
    board_subghz_analyse_stop();
    board_subghz_record_stop();
    board_subghz_stop();
    board_nrf_stop();
    kbd_lock();
    Driver::GetInstance().DeinitKeyboardExpansion(Driver::KeyboardExpansionDeinitMode::kForced);
    kbd_arm_attach_line();
    s_kbd_backlight = -1;
    s_shift = s_fn = s_caps = s_alt = false;
    s_kbd_fails = 0;
    s_kbd_seen = 0;
    s_info.has_keyboard = false;
    kbd_unlock();
}

/* A low attach line with the matrix up: a pending key, or nothing there. The
 * chip says which. Call with s_kbd_mux held. */
static bool kbd_chip_answers(void)
{
    auto &d = Driver::GetInstance();
    if (!d.IsTca8418Ready() || d.chip().tca8418 == nullptr) {
        return false;
    }
    if (d.chip().tca8418->GetFingerCount() != UINT8_MAX) {
        s_kbd_fails = 0;
        return true;
    }
    s_kbd_fails++;
    return false;
}
#endif

extern "C" bool board_keyboard_attached(void)
{
#if BOARD_HAS_KBD_EXPANSION
    /* The pull-up lives on the accessory and the mainboard pulls the line down,
     * so it reads HIGH only when something is plugged in -- as long as it is
     * armed that way, which kbd_arm_attach_line() sees to after every deinit.
     *
     * IT IS ALSO THE TCA8418'S INTERRUPT, which is active LOW: once the matrix
     * is running, a pending key event pulls this down for as long as it goes
     * unread. So a low reading means "nothing attached, OR a key is waiting";
     * board_keyboard_probe() asks the chip which. */
    return kbd_line_high();
#else
    return false;
#endif
}

extern "C" bool board_keyboard_probe(void)
{
#if BOARD_HAS_KBD_EXPANSION
    auto &d = Driver::GetInstance();
    if (d.IsTca8418Ready()) {
        if (kbd_line_high()) {
            s_kbd_fails = 0;
            return true;
        }
        kbd_lock();
        const bool here = kbd_chip_answers() || s_kbd_fails < KBD_FAILS;
        kbd_unlock();
        if (here) {
            return true;
        }
        kbd_tear_down();
        return false;
    }
    if (!kbd_line_high()) {
        s_kbd_seen = 0;
        return false;
    }
    if (++s_kbd_seen < 2) {
        return false;     /* debounce the plug-in */
    }
    s_kbd_seen = 0;
    const bool up = kbd_bring_up();
    ESP_LOGI(TAG, "keyboard accessory %s", up ? "attached" : "did not come up");
    if (up) {
        s_info.has_keyboard = true;
    }
    return up;
#else
    return false;
#endif
}

extern "C" bool board_keyboard_present(void)
{
#if BOARD_HAS_KBD_EXPANSION
    /* The driver's ready flag, NOT the interrupt GPIO: a key event pulling INT
     * low must not make it flip. It is now cleared when the accessory goes --
     * board_keyboard_probe() tears it down once the chip stops answering -- so
     * it follows a pull within the OS tick. */
    return Driver::GetInstance().IsTca8418Ready();
#else
    return false;
#endif
}

extern "C" esp_err_t board_set_keyboard_backlight(uint8_t percent)
{
#if BOARD_HAS_KBD_EXPANSION
    auto &d = Driver::GetInstance();
    /* The accessory's own SY7200A is `keyboard_sy7200a`. On V2 `sy7200a` is
     * the SCREEN's backlight -- that name would compile there and dim the
     * wrong light. */
    if (percent > 100) {
        percent = 100;
    }
    kbd_lock();
    if (!d.IsKeyboardBacklightReady() || d.chip().keyboard_sy7200a == nullptr) {
        kbd_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    /* ZERO IS THE OUTPUT OFF, not a duty of zero. The accessory's driver is a
     * charge pump on an enable pin: parking the pin low is what actually stops
     * it drawing, and a 0 % duty is a pin that is still being toggled. */
    const bool ok = percent == 0
                        ? d.chip().keyboard_sy7200a->DisableOutput(cpp_bus_driver::Pwm::IdleLevel::kLow)
                        : d.chip().keyboard_sy7200a->SetDuty({.value = percent, .scale = 100});
    if (ok) {
        s_kbd_backlight = percent;
    }
    kbd_unlock();
    return ok ? ESP_OK : ESP_FAIL;
#else
    (void)percent;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

extern "C" int board_keyboard_backlight(void)
{
#if BOARD_HAS_KBD_EXPANSION
    return Driver::GetInstance().IsKeyboardBacklightReady() ? s_kbd_backlight : -1;
#else
    return -1;
#endif
}

extern "C" bool board_set_keyboard_led(int index, bool on)
{
#if BOARD_HAS_KBD_EXPANSION
    using Led = Driver::KeyboardExpansionLed;
    static const Led MAP[3] = {Led::kLed1, Led::kLed2, Led::kLed3};
    if (index < 0 || index > 2) {
        return false;
    }
    kbd_lock();
    const bool ok = Driver::GetInstance().SetKeyboardExpansionLed(MAP[index], on);
    kbd_unlock();
    return ok;
#else
    (void)index;
    (void)on;
    return false;
#endif
}

#if BOARD_HAS_KBD_EXPANSION
namespace kbd_dev = lilygo_device_driver::t_display_p4::keyboard_expansion::device;

static board_key_t key_of(kbd_dev::tca8418::KeyCode k)
{
    using K = kbd_dev::tca8418::KeyCode;
    switch (k) {
    case K::kCharacter:
        return BOARD_KEY_CHAR;
    case K::kEscape:
        return BOARD_KEY_ESC;
    case K::kBackspace:
        return BOARD_KEY_BACKSPACE;
    case K::kEnter:
        return BOARD_KEY_ENTER;
    case K::kTab:
        return BOARD_KEY_TAB;
    case K::kUp:
        return BOARD_KEY_UP;
    case K::kDown:
        return BOARD_KEY_DOWN;
    case K::kLeft:
        return BOARD_KEY_LEFT;
    case K::kRight:
        return BOARD_KEY_RIGHT;
    case K::kCapsLock:
        return BOARD_KEY_CAPS;
    case K::kShift:
        return BOARD_KEY_SHIFT;
    case K::kControl:
        return BOARD_KEY_CTRL;
    case K::kAlt:
        return BOARD_KEY_ALT;
    case K::kMeta:
        return BOARD_KEY_LOGO;
    case K::kFunction:
        return BOARD_KEY_FN;
    case K::kRecord:
        return BOARD_KEY_RECORD;
    case K::kF1:
        return BOARD_KEY_F1;
    case K::kF2:
        return BOARD_KEY_F2;
    case K::kF3:
        return BOARD_KEY_F3;
    case K::kF4:
        return BOARD_KEY_F4;
    case K::kF5:
        return BOARD_KEY_F5;
    case K::kF6:
        return BOARD_KEY_F6;
    case K::kF7:
        return BOARD_KEY_F7;
    case K::kF8:
        return BOARD_KEY_F8;
    case K::kF9:
        return BOARD_KEY_F9;
    case K::kF10:
        return BOARD_KEY_F10;
    case K::kF11:
        return BOARD_KEY_F11;
    default:
        return BOARD_KEY_NONE;
    }
}
#endif

extern "C" bool board_read_key(board_key_event_t *out)
{
#if BOARD_HAS_KBD_EXPANSION
    if (out == nullptr) {
        return false;
    }
    auto &d = Driver::GetInstance();
    if (!d.IsTca8418Ready() || d.chip().tca8418 == nullptr) {
        return false;
    }
    /* THE LINE SAYS WHETHER THERE IS ANYTHING TO READ. The interrupt is active
     * low, so high is an empty FIFO and no bus traffic is needed -- and once
     * the line is low and the chip has stopped answering, the accessory is on
     * its way out: leave the bus alone (each failed read prints two lines on
     * the console, from this task, fifty times a second) until
     * board_keyboard_probe() tears it down. */
    if (kbd_line_high() || s_kbd_fails >= KBD_FAILS) {
        return false;
    }

    kbd_lock();
    const bool answers = kbd_chip_answers();
    cpp_bus_driver::Tca8418::TouchInfo ev;
    bool got = false;
    if (answers) {
        got = d.chip().tca8418->ReadKeyEvent(&ev);
        /* Drained: clear the key-event flag, or the line stays low for good
         * and every tick goes back to the bus for nothing. */
        if (!got) {
            d.chip().tca8418->ClearIrqFlag(cpp_bus_driver::Tca8418::IrqFlag::kKeyEvents);
        }
    }
    kbd_unlock();
    if (!got) {
        return false;
    }
    /* The same FIFO carries GPIO events, which this keyboard does not use. */
    if (ev.event_type != cpp_bus_driver::Tca8418::EventType::kKeypad) {
        return false;
    }

    const std::size_t idx = (std::size_t)ev.num - 1;   /* events are 1-based */
    if (ev.num == 0 || idx >= kbd_dev::tca8418::kMap.size()) {
        return false;
    }
    const auto &m = kbd_dev::tca8418::kMap[idx];

    *out = board_key_event_t{};
    out->key = key_of(m.key);
    out->down = ev.press_flag;

    /* MODIFIERS ARE UPDATED ON THE WAY PAST, and before the character below is
     * resolved -- so the shift that is being held while a letter goes down is
     * the shift that letter sees. Caps latches on the press and ignores the
     * release; the other two follow the key. */
    switch (out->key) {
    case BOARD_KEY_SHIFT:
        s_shift = ev.press_flag;
        break;
    case BOARD_KEY_FN:
        s_fn = ev.press_flag;
        break;
    case BOARD_KEY_ALT:
        s_alt = ev.press_flag;
        break;
    case BOARD_KEY_CAPS:
        if (ev.press_flag) {
            s_caps = !s_caps;
        }
        break;
    default:
        break;
    }

    if (out->key == BOARD_KEY_CHAR) {
        /* Fn FIRST, and it is not a case change. The second legend on these
         * keys is a different character, not a capital -- Fn+e is '-', and
         * upper-casing it would produce '-' anyway while upper-casing Fn+h
         * would turn ',' into ','. Applying case only to the base legend is
         * what makes both layers behave. */
        char c = (s_fn && m.function_character) ? m.function_character : m.character;
        if (!s_fn && (s_shift != s_caps) && c >= 'a' && c <= 'z') {
            c = (char)(c - 32);
        }
        out->ch = c;
        if (c == '\0') {
            out->key = BOARD_KEY_NONE;
        }
    }
    return out->key != BOARD_KEY_NONE;
#else
    (void)out;
    return false;
#endif
}

extern "C" uint8_t board_keyboard_modifiers(void)
{
#if BOARD_HAS_KBD_EXPANSION
    return (
        uint8_t)((s_caps ? BOARD_MOD_CAPS : 0u) | (s_fn ? BOARD_MOD_FN : 0u) | (s_alt ? BOARD_MOD_ALT : 0u));
#else
    return 0;
#endif
}

extern "C" int board_battery_percent(void)
{
    board_battery_t b;
    if (board_battery_read(&b) && b.present) {
        return b.percent;
    }
    return -1;
}

/* ---- Display / input primitives (HI8561 or RM69A10 panel) ---- */

static inline bool panel_is_hi8561(Driver &d)
{
    return d.screen_type() == ScreenType::kHi8561;
}

/* The touch read, against cpp_bus_driver's touch API.
 *
 * Both controllers share one `TouchFrame` and return a `TouchReadStatus`. ReadPrimaryTouch() is the
 * cheap path -- it transfers only the bytes a single-pointer UI needs and skips
 * the full report checksum -- which is exactly what this is.
 *
 * ID ZERO IS NOT A TOUCH. The new header reserves contact id 0 for an EDGE
 * EVENT carrying no coordinates, so a frame can arrive with contact_count > 0
 * and nothing to point at. Reading contacts[0].x without checking would put the
 * cursor at (0,0) -- the top-left corner, where the status bar is -- every time
 * a palm brushed the bezel. */
/* THE LAST GOOD POINT, AND HOW LONG IT IS WORTH.
 *
 * A finger held still is not one continuous report: samples are missed, the
 * controller answers an I2C read with nothing, and near the edges it answers
 * with an EDGE EVENT THAT CARRIES NO COORDINATES -- id 0, which its own header
 * reserves for exactly that ("0 保留给上层表示无坐标的边缘事件"). Treating any
 * of those as "no finger" turns one press into press-release-press, which is
 * how a key at the edge of the keyboard refuses to register and how typing
 * feels sticky rather than fast.
 *
 * So a gap is a gap, not a lift: while a press is in progress, a frame with no
 * usable coordinate repeats the last one for GRACE_MS. Beyond that it really
 * is a release. LILYGO's port does the same thing with a pending edge hint and
 * a lifetime; this is the same idea with one timer instead of three flags.
 *
 * The grace only ever extends an EXISTING press. It cannot invent one, so a
 * stray edge event on an untouched screen still reports nothing. */
/* 30 ms: two missed samples at the 12 ms read period, and no more.
 *
 * Both limits are real. A longer grace delays a real release enough that the
 * next key pressed inside the window reads as a drag from the last one -- fast
 * typing loses letters. A grace for only "read failed or edge event" breaks
 * the accent picker on hardware: a finger held still there intermittently
 * produces a clean zero-contact frame, which would read as a lift and restart
 * LVGL's long-press timer. The simulator cannot show this -- its touch stream
 * is synthetic and never drops a sample.
 *
 * So the grace covers every gap, and the LENGTH is what is tuned. 30 ms
 * bridges a dropped sample or two; two deliberate taps are never that close,
 * and a release arriving 30 ms late is not something a finger can feel. */
#define TOUCH_GRACE_MS 30

static bool s_touch_down;
static int s_touch_x, s_touch_y;
static int64_t s_touch_last_us;

template <typename Touch>
static bool read_touch_point(Touch *touch, int *x, int *y)
{
    if (touch == nullptr) {
        return false;
    }

    cpp_bus_driver::TouchFrame frame;
    const bool got = (touch->ReadPrimaryTouch(&frame) == cpp_bus_driver::TouchReadStatus::kSuccess);

    if (got) {
        for (uint8_t i = 0; i < frame.contact_count && i < frame.contacts.size(); i++) {
            if (frame.contacts[i].id == 0) {
                continue;   /* edge event, no coords */
            }
            s_touch_x = frame.contacts[i].x;
            s_touch_y = frame.contacts[i].y;
            s_touch_down = true;
            s_touch_last_us = esp_timer_get_time();
            *x = s_touch_x;
            *y = s_touch_y;
            return true;
        }
    }

    /* Nothing usable this time -- a failed read, an edge event with no
     * coordinates, or a frame that momentarily reports nothing at all. On this
     * hardware all three happen mid-press, and only a press already under way
     * gets the benefit of the doubt. See TOUCH_GRACE_MS for why it is short. */
    if (s_touch_down && esp_timer_get_time() - s_touch_last_us < TOUCH_GRACE_MS * 1000LL) {
        *x = s_touch_x;
        *y = s_touch_y;
        return true;
    }
    s_touch_down = false;
    return false;
}

/* SEVERAL FINGERS, EACH WITH THE SAME GRACE.
 *
 * The gaps read_touch_point() bridges for one press happen to every finger of
 * a pinch, and one of them dropping for a sample would end the gesture and
 * restart it from a new baseline -- the zoom would jump. So each finger keeps
 * its own last-seen time, and only a finger unseen for TOUCH_GRACE_MS lifts.
 * A frame that arrives with other fingers in it is not evidence that a missing
 * one has gone: the controller drops single contacts too. */
#define TOUCH_MULTI_SLOTS 5

static board_touch_point_t s_multi[TOUCH_MULTI_SLOTS];
static int64_t s_multi_us[TOUCH_MULTI_SLOTS];
static int s_multi_n;

template <typename Touch>
static int read_touch_points(Touch *touch, board_touch_point_t *pts, int max)
{
    if (touch == nullptr) {
        return 0;
    }

    cpp_bus_driver::TouchFrame frame;
    const bool got = (touch->ReadTouchFrame(&frame) == cpp_bus_driver::TouchReadStatus::kSuccess);
    const int64_t now = esp_timer_get_time();

    if (got) {
        for (uint8_t i = 0; i < frame.contact_count && i < frame.contacts.size(); i++) {
            const cpp_bus_driver::TouchContact &c = frame.contacts[i];
            if (c.id == 0) {
                continue;                   /* edge event, no coords */
            }
            int slot = -1;
            for (int k = 0; k < s_multi_n; k++) {
                if (s_multi[k].id == c.id) {
                    slot = k;
                    break;
                }
            }
            if (slot < 0) {
                if (s_multi_n >= TOUCH_MULTI_SLOTS) {
                    continue;
                }
                slot = s_multi_n++;
            }
            s_multi[slot] = {c.id, c.x, c.y};
            s_multi_us[slot] = now;
        }
    }

    /* Drop the fingers that have been gone longer than the grace, keeping
     * the rest in the order they went down. */
    int kept = 0;
    for (int k = 0; k < s_multi_n; k++) {
        if (now - s_multi_us[k] >= TOUCH_GRACE_MS * 1000LL) {
            continue;
        }
        s_multi[kept] = s_multi[k];
        s_multi_us[kept] = s_multi_us[k];
        kept++;
    }
    s_multi_n = kept;

    const int n = s_multi_n < max ? s_multi_n : max;
    for (int k = 0; k < n; k++) {
        pts[k] = s_multi[k];
    }
    return n;
}

extern "C" int board_touch_read_multi(board_touch_point_t *pts, int max)
{
    if (pts == nullptr || max <= 0) {
        return 0;
    }
    auto &d = Driver::GetInstance();
    if (!panel_is_hi8561(d)) {
        return read_touch_points(d.chip().gt9895.get(), pts, max);
    }
    return read_touch_points(d.chip().hi8561_touch.get(), pts, max);
}

extern "C" int board_screen_bpp(void)
{
    return Driver::GetInstance().screen_info().bits_per_pixel;
}

/* The driver's own answer, the same one board_init() refuses to boot without:
 * the MIPI bus, the fitted panel and, on the TFT, its backlight. Asking it here
 * too keeps the two checks from disagreeing about what "ready" means. */
extern "C" bool board_screen_ready(void)
{
    return Driver::GetInstance().IsScreenReady();
}

static bool screen_flush(Driver &d, int x1, int y1, int x2, int y2, const void *px);

extern "C" bool board_screen_flush(int x1, int y1, int x2, int y2, const void *pixels)
{
    /* Nothing to copy into while the stream is down: LVGL is told the frame is
     * done, and the wake redraws the whole screen anyway. */
    if (s_stream_down || s_screen_closing) {
        return false;
    }
    s_flush_busy = true;   /* before, or a fast completion could be overwritten */
    const bool started = screen_flush(Driver::GetInstance(), x1, y1, x2, y2, pixels);
    if (!started) {
        s_flush_busy = false;
    }
    return started;
}

static bool screen_flush(Driver &d, int x1, int y1, int x2, int y2, const void *px)
{
    /* THE PANEL'S EDGE IS NOT A SUGGESTION. esp_lcd_panel_draw_bitmap copies
     * (x2 - x1) pixels into frame-buffer lines that are screen_w wide and does
     * not check, so an area past the edge writes past the buffer. That is
     * exactly what an unrotated 1232-wide flush did to this 568-wide panel, and
     * it presented as a random crash rather than as a bad argument. Refusing
     * costs one frame; the alternative costs the heap. */
    if (x1 < 0 || y1 < 0 || x2 <= x1 || y2 <= y1 || x2 > s_info.screen_w || y2 > s_info.screen_h) {
        ESP_LOGE(TAG, "flush (%d,%d)-(%d,%d) outside %dx%d — dropped", x1, y1, x2, y2, s_info.screen_w,
            s_info.screen_h);
        return false;
    }
    if (!panel_is_hi8561(d)) {
        return d.chip().rm69a10 && d.chip().rm69a10->SendColorStreamCoordinate(x1, y1, x2, y2, px);
    }
    return d.chip().hi8561 && d.chip().hi8561->SendColorStreamCoordinate(x1, y1, x2, y2, px);
}

extern "C" void board_backlight_on(void)
{
    auto &d = Driver::GetInstance();
    if (!panel_is_hi8561(d)) {
        if (d.chip().rm69a10) {
            for (int b = 0; b < 255; b += 5) {
                d.chip().rm69a10->SetBrightness(static_cast<uint8_t>(b));
                vTaskDelay(pdMS_TO_TICKS(4));
            }
        }
        return;
    }
    if (BOARD_BACKLIGHT(d)) {
        /* cpp_bus_driver's LEDC wrapper takes duty as a value/scale ratio, and
         * the fade says whether it blocks. kNoWait, because this runs on the UI task during
         * boot and half a second of blocking there is half a second of nothing
         * on screen. */
        cpp_bus_driver::Pwm::DutyCycle full;
        full.value = 100;
        full.scale = 100;
        BOARD_BACKLIGHT(d)->FadeTo(full, 500, cpp_bus_driver::Pwm::FadeMode::kNoWait);
    }
}

extern "C" bool board_touch_read(int *x, int *y)
{
    auto &d = Driver::GetInstance();
    if (!panel_is_hi8561(d)) {
        return read_touch_point(d.chip().gt9895.get(), x, y);
    }
    return read_touch_point(d.chip().hi8561_touch.get(), x, y);
}

/* ---- the video stream, stopped while the panel sleeps ----------------------
 *
 * A SLEEPING PANEL STILL HAD THE P4 SENDING IT 60 FRAMES A SECOND. Screen-off
 * only put the panel to sleep, so the DPI DMA kept reading the 1.4 MB frame
 * buffer out of PSRAM and the DSI PHY kept clocking for nobody.
 *
 * (Deleting the DPI panel also drops its ESP_PM_CPU_FREQ_MAX lock, which is
 * what frequency scaling would need. That was tried and reverted: on IDF
 * 5.5.5 with 200 MHz PSRAM every switch below 200 MHz retunes the MSPI, and
 * it deadlocked in esp_ipc_isr_release_other_cpu within minutes even at a
 * 180 MHz floor -- HARDWARE §6.1.)
 *
 * So the P4's side goes and the panel's stays. SLPIN first, then the DPI panel
 * and the DSI bus are deleted; the panel keeps its registers (no reset line is
 * touched), so waking is the boot order again without the init sequence: bus
 * and DPI back, stream started, a frame drawn, then SLPOUT and DISPON with the
 * video live (board_init's WAKE THE PANEL AFTER THE VIDEO STREAM IS LIVE).
 *
 * THE FRAME BUFFER IS RESERVED WHILE IT IS GONE. Deleting the DPI panel frees
 * its 1.4 MB buffer in PSRAM, and a heap that hands that block to somebody
 * else while the screen is dark is a device that cannot light its screen
 * again. A placeholder of the same size is taken the moment it is freed and
 * given back just before the panel asks for it.
 *
 * Verified on V1's RM69A10 AMOLED only. The HI8561 TFT keeps today's
 * behaviour (stream running, panel asleep) until it is tried on hardware. */
typedef void (*flush_done_fn)(void *ctx);
static flush_done_fn s_flush_done;
static void *s_flush_done_ctx;
static void *s_fb_hold;              /* PSRAM kept for the frame buffer */
static size_t s_fb_bytes;

static bool dpi_trans_done(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata, void *ctx)
{
    (void)panel;
    (void)edata;
    (void)ctx;
    s_flush_busy = false;
    if (s_flush_done) {
        s_flush_done(s_flush_done_ctx);
    }
    return false;
}

static bool register_flush_done(void)
{
    esp_lcd_panel_handle_t panel = board_display_panel();
    if (panel == nullptr) {
        return false;
    }
    esp_lcd_dpi_panel_event_callbacks_t cbs = {};
    cbs.on_color_trans_done = dpi_trans_done;
    return esp_lcd_dpi_panel_register_event_callbacks(panel, &cbs, nullptr) == ESP_OK;
}

extern "C" bool board_display_set_flush_done_cb(void (*cb)(void *ctx), void *ctx)
{
    s_flush_done = cb;
    s_flush_done_ctx = ctx;
    return register_flush_done();
}

static bool stream_teardown_supported(Driver &d)
{
    return !panel_is_hi8561(d);
}

/* The last flush may still be copying into the frame buffer; deleting the panel
 * under it would leave LVGL waiting for a completion that never comes. A
 * full-screen copy is a few milliseconds. */
static bool flush_wait(void)
{
    for (int i = 0; s_flush_busy && i < 100; i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return !s_flush_busy;
}

static void stream_stop(Driver &d)
{
    auto mipi = d.bus().screen_mipi_bus;
    if (s_stream_down || !mipi || !stream_teardown_supported(d)) {
        return;
    }

    if (!flush_wait()) {
        ESP_LOGW(TAG, "stream kept: a flush never completed");
        return;
    }

    const auto &si = d.screen_info();
    s_fb_bytes = (size_t)si.width * si.height * si.bits_per_pixel / 8;
    if (!mipi->Deinit()) {
        ESP_LOGE(TAG, "DSI teardown failed; stream state unknown");
    }
    s_stream_down = true;
    s_fb_hold = heap_caps_malloc(s_fb_bytes, MALLOC_CAP_SPIRAM);
    if (s_fb_hold == nullptr) {
        ESP_LOGW(TAG, "frame buffer not reserved (%u bytes)", (unsigned)s_fb_bytes);
    }
}

extern "C" bool board_display_resume(void)
{
    if (!s_stream_down) {
        return false;
    }
    auto &d = Driver::GetInstance();
    auto mipi = d.bus().screen_mipi_bus;
    heap_caps_free(s_fb_hold);
    s_fb_hold = nullptr;

    const int64_t t0 = esp_timer_get_time();
    const auto &si = d.screen_info();
    bool ok = mipi && mipi->Init(si.mipi_dsi_dpi_clk_mhz, si.lane_bit_rate_mbps) && mipi->StartTransmit();
    if (ok) {
        ok = register_flush_done();
    }
    if (!ok) {
        ESP_LOGE(TAG, "DSI stream would not come back");
        return false;
    }
    s_stream_down = false;
    ESP_LOGI(TAG, "DSI stream back in %lld ms", (long long)((esp_timer_get_time() - t0) / 1000));
    return true;
}

static bool panel_is_tft(Driver &d)
{
    return panel_is_hi8561(d);
}

extern "C" void board_screen_off(bool off)
{
    auto &d = Driver::GetInstance();
    if (off && s_stream_down) {
        return;   /* already dark, and no link to say so */
    }
    if (!off) {
        board_display_resume();   /* idempotent; os_power calls it first */
    }

    /* A TFT GOES DARK BY ITS BACKLIGHT, AND IS NOT PUT TO SLEEP.
     *
     * The HI8561 makes no light of its own: blanking it left the PWM backlight
     * behind it wherever board_set_brightness() had put it. And SLPIN, the
     * AMOLED's path below, wakes it straight back up: its touch controller is
     * the same chip, and for the first few seconds after SLPIN it reports
     * contacts nobody made (x near 430, y anywhere) on up to 22 of every 25
     * reads. A touch is what wakes a dark screen, so every screen-off timeout
     * came straight back into the lock screen, lit. Measured on V1, untouched,
     *: the burst came with SLPIN whether the backlight was on or
     * off, and DISPOFF alone gave none in a minute of reads.
     *
     * So the TFT gets backlight off and DISPOFF, the panel stays out of sleep
     * and its touch keeps scanning as it does while awake; waking is DISPON,
     * and os_power's board_set_brightness() then restores the backlight. The
     * video stream keeps running, as it always has on this panel (see
     * stream_teardown_supported()). */
    if (panel_is_tft(d)) {
        if (off) {
            s_screen_dark = true;
            if (BOARD_BACKLIGHT(d)) {
                cpp_bus_driver::Pwm::DutyCycle dark;
                dark.value = 0;
                dark.scale = 100;
                BOARD_BACKLIGHT(d)->SetDuty(dark);
            }
        }
        if (d.chip().hi8561) {
            d.chip().hi8561->SetScreenOff(off);
        }
        if (!off) {
            s_screen_dark = false;
        }
        return;
    }

    /* DISPON ALONE DOES NOT BRING THIS PANEL BACK — the same lesson as the
     * black screen at boot, in the other direction. SetScreenOff() sends only
     * DISPOFF/DISPON, so the screen-off timeout blanked the display and waking
     * it left it dark: the panel needs SLPOUT before DISPON, which is the
     * composite the driver already has and the one LILYGO's application uses
     * for its own screen on and off. Sleeping the panel is also the deeper
     * saving of the two, which is what a screen-off timeout is for. */
    d.SetScreenSleep(off);

    if (off) {
        stream_stop(d);
    }
}

/* ---- motion: one frame for three sensors ----------------------------------
 *
 * THE CONTRACT (board.h): accelerometer, gyroscope and magnetometer in ONE
 * right-handed frame, which is the accelerometer's own. The fusion in
 * svc_motion knows nothing about boards; everything it needs to be right is
 * decided here, one line per part.
 *
 * THE TABLE IS LILYGO'S, from their official firmware (lilygobox-espidf,
 * hal/device/.../imu.cpp), which aligns the magnetometer to the
 * accelerometer on every board:
 *
 *   V1  ICM-20948 (its AK09916)   mag ( x, -y, -z)
 *   V1  QMI8658 + QMC6309         mag ( x,  y,  z)
 *   V2  BHI260AP + QMC6309        mag (-y, -x,  z)   see below
 *   AIR BHI260AP + QMC6309        mag ( x,  y, -z)   see below
 *
 * On the two BHI260AP boards LILYGO also mirror the accelerometer's Z and
 * compensate with the gyro's sign and the yaw's. A mirrored frame is
 * left-handed, and our fusion takes its handedness from a cross product, so
 * the rows above are THEIR table carried back into the part's own
 * (right-handed) frame: the same physics, with the accelerometer and gyroscope
 * left exactly as the part reports them.
 *
 * WHAT CORROBORATES IT. The V1 row is the ICM-20948 datasheet's own statement
 * (the AK09916's Y and Z are inverted against the gyro's), and, flat, it gives
 * exactly the bearings measured against a phone. The MPU-9250's swap,
 * (y, x, -z), is wrong for this part, and a 90 degree "case offset" would only
 * hide it while the device lies flat. The other three rows are LILYGO's and
 * unmeasured here. LILYGO's AIR row is for the QMC6310N its reference firmware
 * still drives; the board's driver now carries a QMC6309 in the same place,
 * and that the row holds for it is an assumption until an AIR is measured.
 *
 * ONE LOCK. The reader is svc_motion's task; board_imu_sleep() comes from the
 * UI task when the screen goes off. The BHI260AP's FIFO in particular cannot
 * be drained while it is being unsubscribed. */

static bool imu_lock(void)
{
    return s_imu_lock != nullptr && xSemaphoreTake(s_imu_lock, pdMS_TO_TICKS(50)) == pdTRUE;
}
static void imu_unlock(void)
{
    xSemaphoreGive(s_imu_lock);
}

/* The magnetometer samples slower than svc_motion polls (20 Hz against 50),
 * so between samples the last one is repeated and flagged as not fresh: the
 * fusion corrects yaw only on fresh ones and the calibration keeps only those. */
static float s_mag_last[3];
static bool s_mag_have;

static void mag_store(board_motion_t *m, bool fresh, float x, float y, float z)
{
    if (fresh) {
        s_mag_last[0] = x;
        s_mag_last[1] = y;
        s_mag_last[2] = z;
        s_mag_have = true;
    }
    m->mag_fresh = fresh;
    m->mag_valid = s_mag_have;
    memcpy(m->mag_ut, s_mag_last, sizeof m->mag_ut);
}

#if BOARD_HAS_KBD_EXPANSION || BOARD_IS_AIR
/* SensorLib's QMC63xx answer "not ready" between samples; `overflow` means the
 * field saturated -- near a speaker magnet -- and the datasheet calls that
 * sample invalid. SensorLib speaks Gauss; the board API speaks uT. */
template <typename Qmc>
static bool qmc_read(Qmc *qmc, float out[3])
{
    if (qmc == nullptr) {
        return false;
    }
    MagnetometerData d;
    if (!qmc->readData(d) || d.overflow) {
        return false;
    }
    out[0] = d.magnetic_field.x * 100.0f;
    out[1] = d.magnetic_field.y * 100.0f;
    out[2] = d.magnetic_field.z * 100.0f;
    return true;
}
#endif

#if BOARD_IS_BASE
using ImuType = lilygo_device_driver::t_display_p4::device::ImuType;
#endif

#if BOARD_IS_V2 || BOARD_IS_AIR
/* THE BHI260AP IS NOT A REGISTER READ. It runs its own firmware (the driver
 * uploads it at init) and reports through a FIFO of virtual sensors, so a
 * reading is: subscribe once, then drain the FIFO and keep the newest sample
 * each callback saw. LILYGO's scales: the passthrough accelerometer at +-8 g,
 * 4096 LSB/g, and the gyroscope at +-2000 dps. */
static constexpr float kBhiAccelScale = 1.0f / 4096.0f;
static constexpr float kBhiGyroScale = 2000.0f / 32768.0f;
static float s_bhi_acc[3], s_bhi_gyr[3];
static bool s_bhi_acc_new, s_bhi_gyr_new;
static bool s_bhi_configured;

static void bhi_parse_acc(const struct bhy2_fifo_parse_data_info *info, void *)
{
    if (info == nullptr || info->data_ptr == nullptr || info->data_size < 6) {
        return;
    }
    struct bhy2_data_xyz v = {};
    bhy2_parse_xyz(info->data_ptr, &v);
    s_bhi_acc[0] = v.x * kBhiAccelScale;
    s_bhi_acc[1] = v.y * kBhiAccelScale;
    s_bhi_acc[2] = v.z * kBhiAccelScale;
    s_bhi_acc_new = true;
}

static void bhi_parse_gyr(const struct bhy2_fifo_parse_data_info *info, void *)
{
    if (info == nullptr || info->data_ptr == nullptr || info->data_size < 6) {
        return;
    }
    struct bhy2_data_xyz v = {};
    bhy2_parse_xyz(info->data_ptr, &v);
    s_bhi_gyr[0] = v.x * kBhiGyroScale;
    s_bhi_gyr[1] = v.y * kBhiGyroScale;
    s_bhi_gyr[2] = v.z * kBhiGyroScale;
    s_bhi_gyr_new = true;
}

static bool bhi_configure(Driver &d)
{
    auto *bhi = d.chip().bhi260ap.get();
    if (bhi == nullptr || !d.IsBhi260apReady()) {
        return false;
    }
    if (s_bhi_configured) {
        return true;
    }
    if (!bhi->RegisterFifoCallback(BHY2_SENSOR_ID_ACC_PASS, bhi_parse_acc) ||
        !bhi->RegisterFifoCallback(BHY2_SENSOR_ID_GYRO_PASS, bhi_parse_gyr) || !bhi->ProcessFifo() ||
        !bhi->UpdateVirtualSensorList() || !bhi->ConfigureSensor(BHY2_SENSOR_ID_ACC_PASS, 100.0f, 0) ||
        !bhi->ConfigureSensor(BHY2_SENSOR_ID_GYRO_PASS, 100.0f, 0)) {
        /* Half a subscription is worse than none: undo it, the way LILYGO do. */
        bhi->ConfigureSensor(BHY2_SENSOR_ID_ACC_PASS, 0.0f, 0);
        bhi->ConfigureSensor(BHY2_SENSOR_ID_GYRO_PASS, 0.0f, 0);
        return false;
    }
    s_bhi_configured = true;
    return true;
}

/* Drain the FIFO. False when no new accelerometer sample came out of it:
 * repeating an old one would feed the fusion the same instant twice. */
static bool bhi_read(Driver &d, board_motion_t *m)
{
    if (!bhi_configure(d)) {
        return false;
    }
    s_bhi_acc_new = s_bhi_gyr_new = false;
    if (!d.chip().bhi260ap->ProcessFifo() || !s_bhi_acc_new) {
        return false;
    }
    memcpy(m->accel_g, s_bhi_acc, sizeof m->accel_g);
    memcpy(m->gyro_dps, s_bhi_gyr, sizeof m->gyro_dps);
    m->gyro_valid = s_bhi_gyr_new;
    return true;
}
#endif

static bool motion_read_locked(board_motion_t *m)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.IsImuReady()) {
        return false;
    }
    if (d.imu_type() == ImuType::kQmi8658Qmc6309) {
        auto *qmi = d.chip().qmi8658.get();
        /* +-2 g and +-256 dps, set by the driver's InitQmi8658(); SensorLib
         * scales to g and dps. */
        if (qmi == nullptr || !qmi->getAccelerometer(m->accel_g[0], m->accel_g[1], m->accel_g[2])) {
            return false;
        }
        m->gyro_valid = qmi->getGyroscope(m->gyro_dps[0], m->gyro_dps[1], m->gyro_dps[2]);
        float f[3] = {0, 0, 0};
        const bool fresh = qmc_read(d.chip().qmc6309.get(), f);
        mag_store(m, fresh, f[0], f[1], f[2]);
        return true;
    }
    if (!d.chip().icm20948) {
        return false;
    }
    /* One burst for all three: accel, gyro and the AK09916's shadow registers. */
    cpp_bus_driver::Icm20948::SensorData s;
    if (!d.chip().icm20948->ReadData(s)) {
        return false;
    }
    m->accel_g[0] = s.acceleration_g.x;
    m->accel_g[1] = s.acceleration_g.y;
    m->accel_g[2] = s.acceleration_g.z;
    m->gyro_dps[0] = s.angular_velocity_dps.x;
    m->gyro_dps[1] = s.angular_velocity_dps.y;
    m->gyro_dps[2] = s.angular_velocity_dps.z;
    m->gyro_valid = true;
    mag_store(m, s.magnetometer_data_ready && !s.magnetometer_overflow, s.magnetic_field_ut.x,
        -s.magnetic_field_ut.y, -s.magnetic_field_ut.z);
    return true;
#else   /* V2 and AIR: BHI260AP + QMC6309 */
    auto &d = Driver::GetInstance();
    if (!d.IsQmc6309Ready() || !bhi_read(d, m)) {
        return false;
    }
    float f[3] = {0, 0, 0};
    const bool fresh = qmc_read(d.chip().qmc6309.get(), f);
#if BOARD_IS_V2
    mag_store(m, fresh, -f[1], -f[0], f[2]);
#else
    mag_store(m, fresh, f[0], f[1], -f[2]);
#endif
    return true;
#endif
}

extern "C" bool board_read_motion(board_motion_t *out)
{
    if (out == nullptr) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!imu_lock()) {
        return false;
    }
    const bool ok = motion_read_locked(out);
    imu_unlock();
    if (ok) {
        out->t_us = esp_timer_get_time();
    }
    return ok;
}

extern "C" bool board_audio_ready(void)
{
#if BOARD_IS_BASE
    return Driver::GetInstance().chip().es8311 != nullptr;
#else
    auto &d = Driver::GetInstance();
    return codec_ready(d) && codec_out(d) != nullptr && codec_in(d) != nullptr;
#endif
}

/* ---- speaker playback ---- */

/* Whether the DAC path is already powered and settled. See below. */
static bool s_play_open;
static uint32_t s_codec_rate;      /* what the codec is actually clocked at */

#if !BOARD_IS_BASE
/* WAKE THE CODEC AND CLOCK IT AT `rate`, the way LILYGO's V2 Configure() does.
 *
 * kActive opens both handles at the driver's default rate and turns the NS4150
 * on. A different rate means closing and reopening BOTH handles: they share
 * the codec and the I2S clock, and esp_codec_dev_close() on either one disables
 * the whole codec. With MCLK in use the ES8389 follows the new clock by
 * itself, and its open writes nothing to register 0x45, so the AIR's DAC1
 * polarity fix made by the driver survives the reopen. */
static bool codec_activate(Driver &d, uint32_t rate)
{
    if (!codec_ready(d) || codec_out(d) == nullptr || codec_in(d) == nullptr) {
        return false;
    }
    if (s_codec_rate == 0) {
        if (!codec_set_mode(d, CodecMode::kActive)) {
            return false;
        }
        s_codec_rate = codec_cfg::kSampleRate;
    }
    if (s_codec_rate != rate) {
        esp_codec_dev_sample_info_t fs = {
            .bits_per_sample = codec_cfg::kBitsPerSample,
            .channel = codec_cfg::kChannel,
            .channel_mask =
                (uint16_t)(ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0) | ESP_CODEC_DEV_MAKE_CHANNEL_MASK(1)),
            .sample_rate = rate,
            .mclk_multiple = codec_cfg::kMclkMultiple,
        };
        bool ok = esp_codec_dev_close(codec_out(d)) == ESP_CODEC_DEV_OK;
        ok &= esp_codec_dev_close(codec_in(d)) == ESP_CODEC_DEV_OK;
        ok = ok && esp_codec_dev_open(codec_out(d), &fs) == ESP_CODEC_DEV_OK;
        ok = ok && esp_codec_dev_open(codec_in(d), &fs) == ESP_CODEC_DEV_OK;
        if (!ok) {
            ESP_LOGW(TAG, "codec would not retune to %u Hz", (unsigned)rate);
            codec_set_mode(d, CodecMode::kSleep);
            s_codec_rate = 0;
            return false;
        }
        s_codec_rate = rate;
        ESP_LOGI(TAG, "codec at %u Hz", (unsigned)rate);
    }
    /* An open restores the handle's own last volume; ours may be newer. */
    esp_codec_dev_set_out_vol(codec_out(d), s_volume_pct);
    return true;
}

/* Both handles closed and the amplifier off. kSleep is the one call that does
 * all three, and the next activate starts from the driver's default rate. */
static void codec_sleep(Driver &d)
{
    codec_set_mode(d, CodecMode::kSleep);
    s_codec_rate = 0;
}

static bool s_rec_open;   /* capture running; play_stop must not sleep under it */
#endif

extern "C" bool board_audio_play_start(uint32_t sample_rate)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().es8311) {
        return false;
    }
    const bool cold = !s_play_open;
    bool retuned = false;

    /* THE CHANNEL HAS TO BE DOWN TO RETUNE THE CLOCK, and ours was not.
     *
     * ESP-IDF refuses the reconfiguration outright while the channel is
     * enabled, and it said so on every track:
     *
     *   E i2s_std: i2s_channel_reconfig_std_clock(381): invalid state,
     *              I2S should be disabled before reconfiguring the clock
     *   es8311.cpp:662: SetClockReconfig failed
     *
     * The call failing meant the codec kept whatever rate it already had, so a
     * 48 kHz track was clocked at 44.1 and came out distorted -- reported as
     * "se escucha muy distorsionada" and blamed on the decoder twice.
     *
     * LILYGO's own application does it the other way round and has no such
     * problem; their Configure() disables the channel, retunes, and re-enables,
     * with the comment that ESP-IDF only permits it that way.
     *
     * Skipped entirely when the rate has not changed and the codec is up: a
     * disable/enable cycle per track is an audible click for no gain, and
     * theirs guards it the same way.
     *
     * ReconfigureClock() was SetClockReconfig() before cpp_bus_driver 2.3.0.
     * A rename only -- it still does BOTH halves, the codec's own dividers and
     * the ESP32 I2S peripheral's clock. Do not "fix" a future build error here
     * by taking the compiler's suggestion of SetClockCoeff(): that is the
     * codec half alone, and using it would leave the I2S bus running at the
     * previous rate. Nothing would fail; the audio would simply play at the
     * wrong speed. */
    if (!d.IsEs8311Ready() || s_codec_rate != sample_rate) {
        d.chip().es8311->SetI2sChannelEnable(false);
        if (!d.chip().es8311->ReconfigureClock(256, sample_rate)) {
            ESP_LOGW(TAG, "codec would not retune to %u Hz", (unsigned)sample_rate);
            s_codec_rate = 0;      /* unknown now; force a retry next time */
            return false;
        }
        s_codec_rate = sample_rate;
        retuned = true;
        /* Once per rate change, and the line that proves this path works: a
         * silent failure here is a track played at the previous rate. */
        ESP_LOGI(TAG, "codec at %u Hz", (unsigned)sample_rate);
    }
    /* The DAC and the headphone driver, and only those. */
    d.SetEs8311OperatingMode(Driver::Es8311OperatingMode::kPlayback);
    /* Re-assert the volume here rather than trusting the one write at boot:
     * SetEs8311OperatingMode() calls InitEs8311() whenever the codec is not
     * ready, and a re-init takes the DAC volume register back to its own
     * default. Cheap, and it removes a way for the device to go quiet that
     * nobody would think to look for. */
    /* MUTED ACROSS THE WHOLE UNSTABLE WINDOW, and this is the ordering I got
     * wrong when I added the settle below: the volume was restored HERE, so
     * the DAC sat at full output for the entire 180 ms it was supposed to be
     * settling in. Whatever the codec emits while its clock and bias come up
     * was therefore audible -- which is a better description of "distorted
     * occasionally, mostly after a track change" than any amount of delay.
     *
     * Silence costs nothing and does not depend on guessing how long the
     * analog side takes. The real volume goes back on after the wait. */
    d.chip().es8311->SetDacVolume(0);
    if (!d.chip().es8311->SetI2sChannelEnable(true)) {
        return false;
    }

    /* LET VMID CHARGE BEFORE THE FIRST SAMPLE.
     *
     * SetEs8311OperatingMode(kPlayback) brings the analog side up with
     * Vmid::kStartUpVmidNormalSpeedCharge -- a reference capacitor that has to
     * charge, and does not do it instantly. Writing samples into a DAC whose
     * reference is still coming up produces nothing audible.
     *
     * That is the whole of "the first song is silent, and after a pause and a
     * play it works": by the second start the analog path was already up, so
     * the delay had already happened, in the pause.
     *
     * Only on a cold start -- a pause and resume within a track costs nothing,
     * which is the case where a delay would be heard as a gap. */
    /* A RETUNE IS A COLD START FOR THE ANALOG SIDE, and it was not being
     * treated as one.
     *
     * The wait below existed for the first open, where the reference capacitor
     * has to charge. But a rate change disables the I2S channel, re-establishes
     * the clock and enables it again -- and then this returned immediately and
     * the first samples of the new track went into a codec that had just had
     * its clock pulled out from under it.
     *
     * That is where the console said the distortion lives: playback ran clean
     * for thousands of frames (err=0 resync=0 shortread=0 across the whole
     * capture) while the tracks that misbehaved were the ones that followed a
     * "codec at N Hz" line -- 48000 to 44100 and back, because this library is
     * mixed-rate. It also explains why adding log lines made it go away: the
     * logging was the delay.
     *
     * Same 180 ms, for the same reason, at the moment that reason applies. */
    /* 200, not 180: raised on the user's own reading of it, and cheap. With
     * the mute above it is a belt-and-braces figure rather than the thing the
     * fix rests on. */
    if (cold || retuned) {
        vTaskDelay(pdMS_TO_TICKS(180));
    }

    /* Now it may be heard. Re-asserted from s_volume_reg rather than restored
     * from a saved copy: SetEs8311OperatingMode() re-inits the codec whenever
     * it was not ready, and a re-init takes the DAC register back to its own
     * default -- which is the other way this device has gone quiet. */
    d.chip().es8311->SetDacVolume(s_volume_reg);
    s_play_open = true;
    return true;
#else
    /* No settle and no mute window here: V1's 180 ms is the ES8311's VMID,
     * and LILYGO's ES8389 path writes straight after Configure(). Nothing has
     * been measured on these codecs to say otherwise. */
    if (!codec_activate(Driver::GetInstance(), sample_rate)) {
        return false;
    }
    s_play_open = true;
    return true;
#endif
}

/* WHETHER SOMEBODY IS ALREADY PLAYING THROUGH THIS CODEC.
 *
 * There is one ES8311 and one I2S channel, and opening it a second time is not
 * sharing it: board_audio_play_start() disables the channel to retune the
 * clock, and board_audio_play_stop() puts the codec to sleep. Do either under a
 * track and the music task goes on handing samples to a channel that is not
 * running -- which does not fail, it races to the end of the file and the
 * player advances to the next song. That is what "a notification sometimes
 * skips a track" was.
 *
 * os_audio asks this before it plays a notification tone. It is deliberately
 * not a lock: an alarm clock is allowed to take the codec, and a lock would
 * have to be broken for it. */
extern "C" bool board_audio_play_open(void)
{
    return s_play_open;
}

extern "C" size_t board_audio_play_write(const void *pcm, size_t bytes)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().es8311 || pcm == nullptr) {
        return 0;
    }

    /* WRITTEN IN FULL, NOT ONCE.
     *
     * WriteI2s() goes to i2s_channel_write() with a timeout, and a timeout
     * comes back as a SHORT write -- fewer bytes accepted than offered. This
     * returned whatever it managed and every caller ignored the number, so the
     * remainder was simply dropped on the floor: a hole in the middle of the
     * stream, which is a click.
     *
     * It only bites when the producer is late, which is why WAV never did it
     * and MP3 did it occasionally: a WAV chunk is an SD read, an MP3 chunk is
     * an SD read AND a decode, and when that lands after the DMA has run dry
     * the next write is the one that gets truncated.
     *
     * Bounded, because a codec that has genuinely stopped must not hang the
     * decode task for ever. */

    const uint8_t *p = (const uint8_t *)pcm;
    size_t done = 0;
    for (int tries = 0; done < bytes && tries < 8; tries++) {
        const size_t n = d.chip().es8311->WriteI2s(p + done, bytes - done);
        if (n == 0) {
            break;
        }
        done += n;
    }

    return done;
#else
    /* esp_codec_dev_write() is all or nothing: the I2S write runs with a
     * 1 s timeout and a short write comes back as an error, not a count.
     * The buffer is only written to by a software volume stage, which a codec
     * with its own set_vol (the ES8389's) never gets -- hence the cast. */
    auto &d = Driver::GetInstance();
    if (codec_out(d) == nullptr || pcm == nullptr) {
        return 0;
    }
    return esp_codec_dev_write(codec_out(d), const_cast<void *>(pcm), (int)bytes) == ESP_CODEC_DEV_OK ? bytes
                                                                                                      : 0;
#endif
}

extern "C" void board_audio_play_stop(void)
{
    s_play_open = false;
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (d.chip().es8311) {
        d.chip().es8311->SetI2sChannelEnable(false);
    }
    /* AND PUT THE CODEC BACK TO SLEEP.
     *
     * Stopping the I2S channel stops the DATA; it powers nothing down. The
     * ES8311's ADC, DAC and analogue bias stayed on after every recording and
     * every track, drawing continuously on a device whose screen had probably
     * already timed out. The driver's enum spells the three paths out — kSleep
     * closes the ADC, the DAC and the bias — and nothing here had ever asked
     * for it. */
    d.SetEs8311OperatingMode(Driver::Es8311OperatingMode::kSleep);
#else
    if (!s_rec_open) {
        codec_sleep(Driver::GetInstance());
    }
#endif
}

/* ---- microphone capture ---- */

extern "C" bool board_audio_rec_start(uint32_t sample_rate)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().es8311) {
        return false;
    }
    /* Same rule as playback, and the same failure if it is ignored -- see
     * board_audio_play_start(). Capture is always opened cold, so there is no
     * unchanged-rate case to skip here. */
    d.chip().es8311->SetI2sChannelEnable(false);
    if (!d.chip().es8311->ReconfigureClock(256, sample_rate)) {
        s_codec_rate = 0;
        return false;
    }
    s_codec_rate = sample_rate;
    /* The PGA and the ADC, and only those. */
    d.SetEs8311OperatingMode(Driver::Es8311OperatingMode::kCapture);
    /* ADC SCALE-UP AT 30 dB, NOT THE DRIVER'S 18 dB.
     *
     * Register 0x16[2:0] is a digital scale after the ADC, 6 dB a step;
     * InitEs8311() leaves it at 18 dB and LILYGO's own driver moved V1 to
     * 30 dB for stronger mic pickup. Set here on every capture because
     * SetEs8311OperatingMode() re-runs InitEs8311() whenever the codec is not
     * ready, and that rewrites the register. A failed write keeps 18 dB:
     * quieter, still a recording. */
    d.chip().es8311->SetAdcGain(cpp_bus_driver::Es8311::AdcGain::kGain30Db);
    if (!d.chip().es8311->SetI2sChannelEnable(true)) {
        return false;
    }

    /* THE FRONT END SETTLES BEFORE ANYTHING IS KEPT.
     *
     * Every take began with a thump. Read sample by sample on V1:
     * 0.8 ms in, the signal steps to -21000 (two thirds of full scale), decays
     * through the ADC's DC filter to -13000 by 20 ms, overshoots to +7000 at
     * 50-100 ms and is down to room noise (+-150) by ~300 ms. That is the PGA,
     * the ADC and the mic bias coming up, not sound -- playback waits 180 ms
     * for the same reason (board_audio_play_start). So the first 300 ms are
     * read and dropped here, and a take starts 0.3 s after the button. */
    uint8_t drop[512];
    size_t left = (size_t)sample_rate * 2 * 2 * 300 / 1000;   /* stereo, 16-bit */
    const int64_t until = esp_timer_get_time() + 600000;      /* never hang here */
    while (left > 0 && esp_timer_get_time() < until) {
        const size_t n = d.chip().es8311->ReadI2s(drop, left < sizeof drop ? left : sizeof drop);
        if (n == 0) {
            break;
        }
        left -= n < left ? n : left;
    }
    return true;
#else
    /* Same codec, same rate rule as playback: both handles run at one rate.
     * V1's 300 ms discard is the ES8311's front end settling; the ES8389's
     * has not been measured, so nothing is dropped here. */
    if (!codec_activate(Driver::GetInstance(), sample_rate)) {
        return false;
    }
    s_rec_open = true;
    return true;
#endif
}

extern "C" size_t board_audio_rec_read(void *pcm, size_t bytes)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().es8311 || pcm == nullptr) {
        return 0;
    }
    return d.chip().es8311->ReadI2s(pcm, bytes);
#else
    auto &d = Driver::GetInstance();
    if (!s_rec_open || codec_in(d) == nullptr || pcm == nullptr) {
        return 0;
    }
    return esp_codec_dev_read(codec_in(d), pcm, (int)bytes) == ESP_CODEC_DEV_OK ? bytes : 0;
#endif
}

extern "C" void board_audio_rec_stop(void)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (d.chip().es8311) {
        d.chip().es8311->SetI2sChannelEnable(false);
    }
    /* AND PUT THE CODEC BACK TO SLEEP.
     *
     * Stopping the I2S channel stops the DATA; it powers nothing down. The
     * ES8311's ADC, DAC and analogue bias stayed on after every recording and
     * every track, drawing continuously on a device whose screen had probably
     * already timed out. The driver's enum spells the three paths out — kSleep
     * closes the ADC, the DAC and the bias — and nothing here had ever asked
     * for it. */
    d.SetEs8311OperatingMode(Driver::Es8311OperatingMode::kSleep);
#else
    s_rec_open = false;
    if (!s_play_open) {
        codec_sleep(Driver::GetInstance());
    }
#endif
}

extern "C" esp_err_t board_set_volume(uint8_t percent)
{
#if BOARD_IS_BASE
    if (percent > 100) {
        percent = 100;
    }
    auto &d = Driver::GetInstance();
    if (!d.chip().es8311) {
        return ESP_ERR_INVALID_STATE;
    }
    /* THAT REGISTER IS DECIBELS, NOT AMPLITUDE: mapping 0..100% straight onto
     * 0..191 makes the device almost silent at any ordinary setting.
     *
     * The ES8311's DAC volume is 0.5 dB per step with 191 = 0 dB, so a linear
     * map puts a 60% setting at 114 -- (114-191)/2 = -38.5 dB, which on a
     * speaker this size is nothing, and the bottom two thirds of the slider
     * would be below audibility.
     *
     * Decibels are already perceptual, so a slider should be linear in them.
     * This spreads 1..100% over a 48 dB window ending at 0 dB, and reserves 0%
     * for a real mute. The 60% default lands at about -19 dB. */
    uint8_t reg;
    if (percent == 0) {
        reg = 0;                                  /* mute */
    } else {
        /* NOT 0 dB, BECAUSE 0 dB DISTORTS. Measured rather than
         * assumed: the digital path was checked clean end to end -- right
         * rate, right width, right slots, no dropped writes in 140 s, and a
         * room recording with no clipping, no discontinuities and no comb --
         * and the distortion still vanished the moment the volume came down.
         * That is an analog limit, not a data one: a fixed-gain amp and a
         * speaker this size have nowhere to put a full-scale pop master.
         *
         * 12 steps is 6 dB of headroom at the top of the slider. Clean was
         * confirmed around -12 dB and distorted at 0, so this is the midpoint
         * and A NUMBER THAT NEEDS EARS -- like the range below it, and for the
         * same reason. Lower it if loud passages still break up. */
        constexpr int kHeadroomSteps = 12;        /* 6 dB at 0.5 dB/step */
        constexpr int kFullScale = 191 - kHeadroomSteps;
        /* 24 dB, not 48. A wider window is right in principle and wrong for
         * this hardware: at -19 dB the device can barely be heard, because a
         * fixed-gain amp and a speaker this size have no headroom to give back.
         * The whole useful range lives near the top of the register, which is
         * why the driver initialises to 0 dB and why LILYGO map straight onto
         * it. A NUMBER THAT NEEDS EARS, not a screenshot. */
        constexpr int kRangeSteps = 48;           /* 24 dB at 0.5 dB/step */
        reg = static_cast<uint8_t>(kFullScale - (100 - (int)percent) * kRangeSteps / 100);
    }
    s_volume_reg = reg;
    d.chip().es8311->SetDacVolume(reg);
    return ESP_OK;
#else
    if (percent > 100) {
        percent = 100;
    }
    auto &d = Driver::GetInstance();
    if (!codec_ready(d) || codec_out(d) == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    s_volume_pct = percent;
    /* Asleep, the handle is closed and refuses it; codec_activate() applies
     * s_volume_pct on the next open, as LILYGO's firmware does. */
    if (s_codec_rate != 0 && esp_codec_dev_set_out_vol(codec_out(d), s_volume_pct) != ESP_CODEC_DEV_OK) {
        return ESP_FAIL;
    }
    return ESP_OK;
#endif
}

extern "C" bool board_eth_reset(void)
{
#if BOARD_IS_BASE
    namespace xg = lilygo_device_driver::t_display_p4::gpio::xl9535;
    using Mode = cpp_bus_driver::Xl95x5::Mode;
    /* 2.2.0 dropped the Xl95x5::Value enum; GpioWrite takes a plain level. */
    auto &d = Driver::GetInstance();
    if (!d.chip().xl9535) {
        return false;
    }
    d.chip().xl9535->SetGpioMode(xg::kEthernetRst, Mode::kOutput);
    d.chip().xl9535->GpioWrite(xg::kEthernetRst, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    d.chip().xl9535->GpioWrite(xg::kEthernetRst, 1);
    vTaskDelay(pdMS_TO_TICKS(60));
    return true;
#else
    return false;
#endif
}

/* ====================== camera =========================================
 *
 * A step-by-step port of the camera path in Xinyuan-LilyGO/lilygobox-espidf
 * (TDisplayP4Device::InitializeCameraPreview and the functions it calls).
 * Written this way deliberately: the previous implementation accumulated one
 * local fix per symptom -- a fixed settling delay, a full teardown on every
 * stop, an SCCB probe of our own, a bus scan -- and each of them was a guess
 * that made the next symptom harder to read. Their firmware brings this
 * sensor up in under a second, every time, on this exact board. So this
 * follows their order of operations, their constants, and their retry policy,
 * and where it deviates the comment says why.
 *
 * The shape of it:
 *
 *   board_camera_start()      <- InitializeCameraPreview()
 *     loop until 3000 ms:
 *       cam_attempt()         <- InitializeCameraPreviewAttempt()
 *         power on
 *         cam_wait_sensor_ready()   <- WaitForCameraSensorReady()
 *         esp_video_init  (ONCE for the life of the firmware)
 *         open /dev/video0
 *         on a reopen: G_SENSOR_FMT / S_SENSOR_FMT to rewrite the sensor
 *         G_FMT / S_FMT, REQBUFS, QUERYBUF, mmap, QBUF, STREAMON
 *       on failure: tear down, wait, and start again from the rails
 */

static ppa_client_handle_t s_ppa;

extern "C" bool board_ppa_init(void)
{
    if (s_ppa) {
        return true;
    }
    ppa_client_config_t c = {};
    c.oper_type = PPA_OPERATION_SRM;
    /* The preview task and the code scanner both drive it, so one in flight
     * is not enough -- the second caller would be refused with ESP_FAIL. */
    c.max_pending_trans_num = 2;
    if (ppa_register_client(&c, &s_ppa) != ESP_OK) {
        s_ppa = nullptr;
        return false;
    }
    return true;
}

extern "C" void board_ppa_deinit(void)
{
    if (s_ppa) {
        ppa_unregister_client(s_ppa);
        s_ppa = nullptr;
    }
}

extern "C" size_t board_ppa_align(void)
{
    /* PSRAM output has to clear both cache lines, and this build runs an L2
     * line of 128 bytes (CONFIG_CACHE_L2_CACHE_LINE_128B). esp_cache_get_
     * alignment() would say so at run time but lives behind esp_private/,
     * which is not worth depending on for a number the config already fixes. */
    return 128;
}

extern "C" bool board_ppa_fit(const void *src, uint32_t sw, uint32_t sh, void *dst, size_t dst_size,
    uint32_t dw, uint32_t dh, int turn_deg)
{
    if (!s_ppa || !src || !dst || !sw || !sh || !dw || !dh) {
        return false;
    }

    /* Turning the frame swaps which of its sides has to fit which of the
     * destination's. */
    const bool swap = (turn_deg == 90 || turn_deg == 270);
    const uint32_t rw = swap ? sh : sw;
    const uint32_t rh = swap ? sw : sh;

    float sx = (float)dw / (float)rw;
    float sy = (float)dh / (float)rh;
    const float scale = sx < sy ? sx : sy;          /* contain, never crop */
    uint32_t ow = (uint32_t)lroundf((float)rw * scale);
    uint32_t oh = (uint32_t)lroundf((float)rh * scale);
    if (!ow) {
        ow = 1;
    }
    if (!oh) {
        oh = 1;
    }

    ppa_srm_oper_config_t op = {};
    op.in.buffer = src;
    op.in.pic_w = sw;
    op.in.pic_h = sh;
    op.in.block_w = sw;
    op.in.block_h = sh;
    op.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    op.out.buffer = dst;
    op.out.buffer_size = dst_size;
    op.out.pic_w = dw;
    op.out.pic_h = dh;
    op.out.block_offset_x = dw > ow ? (dw - ow) / 2 : 0;
    op.out.block_offset_y = dh > oh ? (dh - oh) / 2 : 0;
    op.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    /* The caller names the turn it wants applied; the engine counts the other
     * way, so the mapping is the inverse. The display rotation does not turn
     * what is drawn, so the screen's angle is not it: the only turn that
     * matters is the fixed one between the camera module and the panel. */
    if (turn_deg == 90) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
    } else if (turn_deg == 180) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_180;
    } else if (turn_deg == 270) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_90;
    } else {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
    }
    op.scale_x = scale;
    op.scale_y = scale;
    op.mode = PPA_TRANS_MODE_BLOCKING;
    /* WRITE THE LETTERBOX BACK BEFORE THE ENGINE THROWS IT AWAY.
     *
     * The SRM driver invalidates the cache over every output row the block
     * touches (ppa_srm.c, ESP_CACHE_MSYNC_FLAG_DIR_M2C) without writing it
     * back first. A caller's calloc'd zeros are still dirty lines in the
     * cache, so the margins either side of the picture came back as whatever
     * PSRAM held before: a 540x1168 TFT screenshot or photo, fitted into a
     * square Gallery/Files thumbnail, showed bands of coloured noise down both
     * sides -- and the same in the viewer -- while the files themselves were
     * fine. Rows above and below the block are not invalidated, which is why
     * the margins of a landscape shot stayed clean. Only when there is a
     * margin: a block that fills the output overwrites everything anyway. */
    if ((ow < dw || oh < dh) && esp_ptr_external_ram(dst)) {
        esp_cache_msync(dst, dst_size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
    const esp_err_t rc = ppa_do_scale_rotate_mirror(s_ppa, &op);
    if (rc != ESP_OK) {
        /* Once, not per frame: a transform that fails fails every time, and
         * a log line in the preview loop would be its own problem. */
        static bool told = false;
        if (!told) {
            told = true;
            ESP_LOGW(TAG, "ppa: %s — %ux%u -> %ux%u, scale %.3f, rot %d", esp_err_to_name(rc), (unsigned)sw,
                (unsigned)sh, (unsigned)dw, (unsigned)dh, (double)scale, turn_deg);
        }
        return false;
    }
    return true;
}

/* The display's own client: the flush runs on the LVGL task while the camera
 * preview and its code scanner may hold the other one's pending slots. The
 * engine is shared either way and the driver queues the work. */
static ppa_client_handle_t s_ppa_disp;

extern "C" bool board_ppa_rotate(const void *src, uint32_t w, uint32_t h, uint32_t src_stride, void *dst,
    size_t dst_size, uint32_t dst_stride, int bpp, int ccw_deg)
{
    if (!src || !dst || !w || !h || (bpp != 16 && bpp != 24)) {
        return false;
    }
    if (!s_ppa_disp) {
        ppa_client_config_t c = {};
        c.oper_type = PPA_OPERATION_SRM;
        c.max_pending_trans_num = 1;
        if (ppa_register_client(&c, &s_ppa_disp) != ESP_OK) {
            s_ppa_disp = nullptr;
            return false;
        }
    }
    const bool swap = (ccw_deg == 90 || ccw_deg == 270);
    const ppa_srm_color_mode_t cm = bpp == 24 ? PPA_SRM_COLOR_MODE_RGB888 : PPA_SRM_COLOR_MODE_RGB565;

    ppa_srm_oper_config_t op = {};
    op.in.buffer = src;
    op.in.pic_w = src_stride;
    op.in.pic_h = h;
    op.in.block_w = w;
    op.in.block_h = h;
    op.in.srm_cm = cm;
    op.out.buffer = dst;
    op.out.buffer_size = dst_size;
    op.out.pic_w = dst_stride;
    op.out.pic_h = swap ? w : h;
    op.out.srm_cm = cm;
    /* The engine's angles are counter-clockwise, which is what is asked for. */
    if (ccw_deg == 90) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_90;
    } else if (ccw_deg == 180) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_180;
    } else if (ccw_deg == 270) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
    } else {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
    }
    op.scale_x = 1.0f;
    op.scale_y = 1.0f;
    op.mode = PPA_TRANS_MODE_BLOCKING;
    const esp_err_t rc = ppa_do_scale_rotate_mirror(s_ppa_disp, &op);
    if (rc != ESP_OK) {
        /* Once: the caller falls back, and a line per flush would flood the
         * console from the LVGL task. */
        static bool told = false;
        if (!told) {
            told = true;
            ESP_LOGW(TAG, "ppa rotate: %s -- %ux%u stride %u -> %u, %d deg; rotating in software",
                esp_err_to_name(rc), (unsigned)w, (unsigned)h, (unsigned)src_stride, (unsigned)dst_stride,
                ccw_deg);
        }
        return false;
    }
    return true;
}

#define CAM_DEVICE             "/dev/video0"
#define CAM_BUFFERS            2       /* kCameraBufferCount */
#define CAM_STARTUP_TIMEOUT_MS 3000    /* kCameraStartupTimeoutMs */
#define CAM_SENSOR_POLL_MS     100     /* kCameraSensorReadyPollIntervalMs */
#define CAM_POWER_OFF_MS       20      /* kCameraPowerCycleOffDelayMs */

/* Their kCameraSensorI2cAddress, chosen by the same Kconfig that chooses the
 * power rails, so the two cannot disagree. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_CAMERA_TYPE_SC2336)
#define CAM_SENSOR_ADDR 0x30
#elif defined(CONFIG_LILYGO_DEVICE_DRIVER_CAMERA_TYPE_OV5645)
#define CAM_SENSOR_ADDR 0x3c
#else
#define CAM_SENSOR_ADDR 0x36
#endif

static int s_cam_fd = -1;
static void *s_cam_buf[CAM_BUFFERS];
static size_t s_cam_len[CAM_BUFFERS];
static uint32_t s_cam_w, s_cam_h;
static bool s_cam_streaming;
static bool s_video_up;      /* their camera_preview_.video_system_initialized */
static esp_cam_sensor_format_t s_sensor_fmt;   /* their camera_preview_.sensor_format */

typedef enum {
    CAM_OK,
    CAM_POWER_CYCLE,
    CAM_STOP
} cam_result_t;

/* IsRetryableCameraIoError */
static bool cam_io_retryable(int e)
{
    switch (e) {
    case EAGAIN:
    case EBUSY:
    case EIO:
    case ENODEV:
    case ENOENT:
    case ENXIO:
    case ETIMEDOUT:
        return true;
    default:
        return false;
    }
}

/* IsRetryableCameraVideoError */
static bool cam_video_retryable(esp_err_t e)
{
    return e == ESP_FAIL || e == ESP_ERR_NOT_FOUND || e == ESP_ERR_TIMEOUT;
}

/* ONE THROWAWAY READ BEFORE ESP_VIDEO READS THE CHIP ID.
 *
 * The probe right after the rails come up is NACKed (the sensor is not up
 * yet), and on this IDF I2C master that leaves a stale completion behind: the
 * next transaction to the sensor returns ESP_OK WITHOUT HAVING READ ANYTHING.
 * Measured on V1 by pre-filling the read buffer: the OV2710's PID_H came back
 * as the fill byte (PID=0xaa10), and without the fill as whatever was on the
 * driver's stack -- the "not OV2710, PID=0xf710 / 0xf510" of every failed
 * start, 13 to 30 power cycles in a row. PID_L, the second read, was always
 * right, and the same two reads from a handle that was not first in line
 * after the probe read 0x2710 every time.
 *
 * LILYGO's identical startup gets away with it because other traffic on the
 * bus happens to take the stale completion first; nothing here does. So take
 * it deliberately: one register read whose result is discarded. Any 16-bit
 * register address will do -- every sensor this Kconfig can name uses them. */
static void cam_drain_after_probe(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = CAM_SENSOR_ADDR;
    dc.scl_speed_hz = 100000;            /* the SCCB rate esp_video uses */
    i2c_master_dev_handle_t dev = nullptr;
    if (i2c_master_bus_add_device(bus, &dc, &dev) != ESP_OK) {
        return;
    }
    const uint8_t reg[2] = {0x30, 0x0a};
    uint8_t val = 0;
    (void)i2c_master_transmit_receive(dev, reg, sizeof reg, &val, 1, CAM_SENSOR_POLL_MS);
    i2c_master_bus_rm_device(dev);
}

/* WaitForCameraSensorReady: poll the sensor's own address until it answers,
 * rather than waiting out a guessed settling time. One address, because the
 * Kconfig already decided which part this build is for -- an earlier version
 * of this scanned the bus and its answers were fiction. */
static bool cam_wait_sensor_ready(i2c_master_bus_handle_t bus, int64_t deadline_us)
{
    unsigned attempt = 0;
    while (esp_timer_get_time() < deadline_us) {
        attempt++;
        const int64_t probe_us = esp_timer_get_time();
        const int64_t left_ms = (deadline_us - probe_us) / 1000;
        const uint32_t to = (uint32_t)(left_ms < CAM_SENSOR_POLL_MS ? left_ms : CAM_SENSOR_POLL_MS);
        const esp_err_t rc = i2c_master_probe(bus, CAM_SENSOR_ADDR, to ? to : 1);
        if (rc == ESP_OK) {
            cam_drain_after_probe(bus);
            return true;
        }
        if (rc != ESP_ERR_NOT_FOUND && rc != ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "camera: SCCB probe of %#04x failed: %s", CAM_SENSOR_ADDR, esp_err_to_name(rc));
            return false;
        }
        /* The rest of the poll interval, as theirs does -- this slept a flat
         * 10 ms and probed ten times as often. The probe right after power-on
         * is always NACKed; the next one, 100 ms on, finds the sensor up.
         * (That is not what broke detection; cam_drain_after_probe() says
         * what did.) */
        const int64_t spent_ms = (esp_timer_get_time() - probe_us) / 1000;
        if (spent_ms < CAM_SENSOR_POLL_MS) {
            vTaskDelay(pdMS_TO_TICKS(CAM_SENSOR_POLL_MS - spent_ms));
        }
    }
    ESP_LOGW(TAG, "camera: %#04x never answered (%u probes)", CAM_SENSOR_ADDR, attempt);
    return false;
}

static void cam_release_buffers(void)
{
    for (int i = 0; i < CAM_BUFFERS; i++) {
        if (s_cam_buf[i]) {
            munmap(s_cam_buf[i], s_cam_len[i]);
            s_cam_buf[i] = nullptr;
        }
        s_cam_len[i] = 0;
    }
}

/* Registers the CSI video device once; later attempts find it already up. */
static cam_result_t cam_video_init(i2c_master_bus_handle_t bus)
{
    if (!s_video_up) {
        esp_video_init_csi_config_t csi = {};
        csi.sccb_config.init_sccb = false;
        csi.sccb_config.i2c_handle = bus;
        csi.sccb_config.freq = 100000;
        csi.reset_pin = GPIO_NUM_NC;
        csi.pwdn_pin = GPIO_NUM_NC;
        /* The MIPI-DSI panel has owned this LDO since boot; letting esp_video
         * bring it up again fails the open with "csi_video: failed to init
         * LDO". Their dont_init_ldo is set for the same reason. */
        csi.dont_init_ldo = true;

        esp_video_init_config_t cfg = {};
        cfg.csi = &csi;
        const esp_err_t rc =
            esp_video_init_with_flags(&cfg, ESP_VIDEO_INIT_FLAGS_MIPI_CSI | ESP_VIDEO_INIT_FLAGS_ISP);
        if (rc != ESP_OK) {
            ESP_LOGW(TAG, "camera: esp_video_init failed: %s", esp_err_to_name(rc));
            return cam_video_retryable(rc) ? CAM_POWER_CYCLE : CAM_STOP;
        }
        /* Registered once and never taken down again -- see board_camera_stop(). */
        s_video_up = true;
    }
    return CAM_OK;
}

/* Asks the sensor for RGB565 at its native size. */
static cam_result_t cam_format(void)
{
    struct v4l2_format fmt = {};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(s_cam_fd, VIDIOC_G_FMT, &fmt) != 0) {
        const int e = errno;
        ESP_LOGW(TAG, "camera: VIDIOC_G_FMT failed: %s", strerror(e));
        return cam_io_retryable(e) ? CAM_POWER_CYCLE : CAM_STOP;
    }
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565; /* straight to the panel */
    if (ioctl(s_cam_fd, VIDIOC_S_FMT, &fmt) != 0) {
        const int e = errno;
        ESP_LOGW(TAG, "camera: VIDIOC_S_FMT failed: %s", strerror(e));
        return cam_io_retryable(e) ? CAM_POWER_CYCLE : CAM_STOP;
    }
    s_cam_w = fmt.fmt.pix.width;
    s_cam_h = fmt.fmt.pix.height;
    return CAM_OK;
}

/* Maps the capture buffers and queues every one of them. */
static cam_result_t cam_buffers(void)
{
    struct v4l2_requestbuffers req = {};
    req.count = CAM_BUFFERS;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(s_cam_fd, VIDIOC_REQBUFS, &req) != 0 || req.count < CAM_BUFFERS) {
        ESP_LOGW(TAG, "camera: VIDIOC_REQBUFS gave %u buffers", (unsigned)req.count);
        return CAM_STOP;
    }

    for (int i = 0; i < CAM_BUFFERS; i++) {
        struct v4l2_buffer b = {};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = i;
        if (ioctl(s_cam_fd, VIDIOC_QUERYBUF, &b) != 0) {
            ESP_LOGW(TAG, "camera: VIDIOC_QUERYBUF %d failed", i);
            return CAM_STOP;
        }
        s_cam_len[i] = b.length;
        s_cam_buf[i] = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, s_cam_fd, b.m.offset);
        if (s_cam_buf[i] == MAP_FAILED) {
            s_cam_buf[i] = nullptr;
            ESP_LOGW(TAG, "camera: mmap %d failed", i);
            return CAM_STOP;
        }
        if (ioctl(s_cam_fd, VIDIOC_QBUF, &b) != 0) {
            ESP_LOGW(TAG, "camera: VIDIOC_QBUF %d failed", i);
            return CAM_STOP;
        }
    }
    return CAM_OK;
}

/* InitializeCameraPreviewAttempt */
static cam_result_t cam_attempt(int64_t deadline_us)
{
    auto &drv = Driver::GetInstance();

    if (!drv.SetCameraPowerEnabled(true)) {
        ESP_LOGW(TAG, "camera: power enable failed");
        return CAM_POWER_CYCLE;
    }

    /* Their csi_config.sccb_config.i2c_handle is the SGM38121 bus. Every I2C
     * device on this board is chained off that one handle, so the ICM20948's
     * is the same bus -- but take it from the same place they do, so there is
     * nothing to wonder about later. */
    auto i2c = drv.bus().sgm38121_i2c_bus;
    if (!i2c || i2c->bus_handle() == nullptr) {
        ESP_LOGE(TAG, "camera: no I2C bus for the SCCB");
        return CAM_STOP;
    }

    if (!cam_wait_sensor_ready(i2c->bus_handle(), deadline_us)) {
        return CAM_STOP;
    }

    const bool video_was_up = s_video_up;
    if (const cam_result_t r = cam_video_init(i2c->bus_handle()); r != CAM_OK) {
        return r;
    }

    s_cam_fd = open(CAM_DEVICE, O_RDONLY);
    if (s_cam_fd < 0) {
        const int e = errno;
        ESP_LOGW(TAG, "camera: open %s failed: %s", CAM_DEVICE, strerror(e));
        /* UNDO AN INIT THIS ATTEMPT PERFORMED, and only that one.
         *
         * esp_video_init_with_flags() returns ESP_OK even when it detected
         * nothing -- it logs "Failed to detect camera sensor" per driver and
         * hands back success with no device node. Leaving s_video_up set after
         * that makes every later attempt skip the init and fail at open, which
         * is exactly what happened: 86 attempts, all of them "No such file or
         * directory", none of them ever retrying detection.
         *
         * Their code does this and it is not a contradiction of the "register
         * once" rule -- a registration that never produced a node is not the
         * one that must be preserved. */
        if (!video_was_up) {
            esp_video_deinit_with_flags(ESP_VIDEO_INIT_FLAGS_MIPI_CSI | ESP_VIDEO_INIT_FLAGS_ISP);
            s_video_up = false;
        }
        return cam_io_retryable(e) ? CAM_POWER_CYCLE : CAM_STOP;
    }

    /* A BOUNDED WAIT FOR A FRAME. esp_video resets it to forever on every
     * open, so a sensor that stops sending -- its rail dropped, its SCCB
     * wedged -- would leave the capture task inside VIDIOC_DQBUF for good:
     * never seeing it had been retired, never stopping the device, and keeping
     * the next opening of the camera waiting on it until a reboot. Checked on V1 by
     * cutting the camera rail mid-stream. Half a second is a dozen frames. */
    struct timeval dq = {};
    dq.tv_usec = 500 * 1000;
    if (ioctl(s_cam_fd, VIDIOC_S_DQBUF_TIMEOUT, &dq) != 0) {
        ESP_LOGW(TAG, "camera: VIDIOC_S_DQBUF_TIMEOUT failed: %s", strerror(errno));
    }

    if (video_was_up) {
        /* "摄像头重新上电后，通过组件公开接口重写传感器的完整寄存器配置" --
         * after the camera is powered up again, rewrite the sensor's whole
         * register configuration through the component's public interface.
         * esp_video only programs the sensor during esp_video_init(), which
         * now happens once, so without this a reopened sensor streams
         * whatever survived the power cycle. */
        if (ioctl(s_cam_fd, VIDIOC_G_SENSOR_FMT, &s_sensor_fmt) != 0 ||
            ioctl(s_cam_fd, VIDIOC_S_SENSOR_FMT, &s_sensor_fmt) != 0) {
            const int e = errno;
            ESP_LOGW(TAG, "camera: sensor format restore failed: %s", strerror(e));
            return cam_io_retryable(e) ? CAM_POWER_CYCLE : CAM_STOP;
        }
    }

    if (const cam_result_t r = cam_format(); r != CAM_OK) {
        return r;
    }

    if (const cam_result_t r = cam_buffers(); r != CAM_OK) {
        return r;
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(s_cam_fd, VIDIOC_STREAMON, &type) != 0) {
        const int e = errno;
        ESP_LOGW(TAG, "camera: VIDIOC_STREAMON failed: %s", strerror(e));
        return cam_io_retryable(e) ? CAM_POWER_CYCLE : CAM_STOP;
    }
    s_cam_streaming = true;

    ESP_LOGI(TAG, "camera streaming %ux%u RGB565", (unsigned)s_cam_w, (unsigned)s_cam_h);
    return CAM_OK;
}

/* InitializeCameraPreview: every attempt starts from the rails coming up, and
 * the whole thing is bounded rather than each step being bounded. A sensor
 * that sometimes fails its power-on reset is answered by trying again, not by
 * lengthening a delay. */
extern "C" bool board_camera_start(void)
{
    if (s_cam_fd >= 0) {
        return true;
    }

    const int64_t deadline = esp_timer_get_time() + CAM_STARTUP_TIMEOUT_MS * 1000LL;
    unsigned attempt = 0;
    for (;;) {
        attempt++;
        const cam_result_t r = cam_attempt(deadline);
        if (r == CAM_OK) {
            if (attempt > 1) {
                ESP_LOGI(TAG, "camera came up on attempt %u", attempt);
            }
            return true;
        }
        board_camera_stop();
        if (r == CAM_STOP || esp_timer_get_time() >= deadline) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(CAM_POWER_OFF_MS));
    }
    ESP_LOGE(TAG, "camera did not come up (%u attempt%s)", attempt, attempt == 1 ? "" : "s");
    return false;
}

extern "C" bool board_camera_get(board_frame_t *out)
{
    if (!out || s_cam_fd < 0 || !s_cam_streaming) {
        return false;
    }

    struct v4l2_buffer b = {};
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    if (ioctl(s_cam_fd, VIDIOC_DQBUF, &b) != 0) {
        return false;
    }

    out->slot = (int)b.index;
    out->data = s_cam_buf[b.index];
    out->len = b.bytesused;
    out->width = s_cam_w;
    out->height = s_cam_h;
    return true;
}

extern "C" void board_camera_put(board_frame_t *frame)
{
    if (!frame || frame->slot < 0 || s_cam_fd < 0) {
        return;
    }
    struct v4l2_buffer b = {};
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = (uint32_t)frame->slot;
    ioctl(s_cam_fd, VIDIOC_QBUF, &b);
    frame->slot = -1;
    frame->data = nullptr;
}

/* DeinitializeCameraPreview, minus the one thing it must never do.
 *
 * THE VIDEO SYSTEM IS NOT TAKEN DOWN HERE. esp_video registers /dev/video0
 * with the VFS and cannot register it a second time; their source says so in
 * as many words --
 *
 *   // video0 和 video20 只注册一次，避免组件反初始化后无法重复注册 VFS。
 *   ("video0 and video20 are registered only once, to avoid being unable to
 *     re-register the VFS after the component is deinitialised.")
 *
 * -- so this does not call esp_video_deinit_with_flags() on stop: the camera
 * would open once after a boot and never again.
 * Bringing a powered-down sensor back is cam_attempt()'s job, through the
 * sensor-format round trip. */
extern "C" void board_camera_stop(void)
{
    if (s_cam_fd >= 0) {
        if (s_cam_streaming) {
            /* Checked, because a stop that fails here leaves the CSI DMA and
             * its interrupt running on the buffers released below -- and the
             * next open crashes inside that interrupt. esp_video gave up on
             * the whole stop when the sensor did not answer its stream-off
             * over SCCB; tools/patches/esp-video-components-stop-without-
             * sensor.patch makes it stop the controller regardless. */
            int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            if (ioctl(s_cam_fd, VIDIOC_STREAMOFF, &type) != 0) {
                ESP_LOGE(TAG, "camera: VIDIOC_STREAMOFF failed: %s", strerror(errno));
            }
            s_cam_streaming = false;
        }
        cam_release_buffers();

        /* GIVE THE DRIVER ITS BUFFERS BACK BEFORE CLOSING.
         *
         * unmapping our side is not the same as releasing the pool: the
         * driver still holds the allocation, and the next VIDIOC_REQBUFS
         * meets the previous one. Their teardown says why in one line --
         *
         *   // 显式归还驱动缓冲区，避免下次打开预览时残留旧缓冲状态
         *   ("explicitly return the driver buffers, to avoid stale buffer
         *     state when the preview is next opened")
         *
         * -- and leaving it out is what made the camera work on alternate
         * opens: one open allocates, the close leaves the pool standing, the
         * next open trips over it, and that failure frees it in time for the
         * one after. A count of zero is the release. */
        struct v4l2_requestbuffers rel = {};
        rel.count = 0;
        rel.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        rel.memory = V4L2_MEMORY_MMAP;
        if (ioctl(s_cam_fd, VIDIOC_REQBUFS, &rel) != 0) {
            ESP_LOGW(TAG, "camera: buffer release failed: %s", strerror(errno));
        }

        close(s_cam_fd);
        s_cam_fd = -1;
    } else {
        cam_release_buffers();
    }
    Driver::GetInstance().SetCameraPowerEnabled(false);
}
extern "C" bool board_jpeg_encode_rgb565(
    const void *pixels, uint32_t w, uint32_t h, int quality, uint8_t **out, size_t *out_len)
{
    if (!pixels || !out || !out_len) {
        return false;
    }
    *out = nullptr;
    *out_len = 0;

    /* SAY WHICH STEP FAILED. This returned a bare false for every one of five
     * different failures, so "saving the photo failed" was all anyone -- user
     * or log -- could ever learn. A 1920x1080 frame needs a 4 MB DMA-capable
     * input buffer and a 2 MB output one, which is the interesting way for this
     * to go wrong, and it looked identical to the encoder not existing. */
    jpeg_encoder_handle_t enc = nullptr;
    jpeg_encode_engine_cfg_t eng = {};
    eng.timeout_ms = 5000;
    esp_err_t rc = jpeg_new_encoder_engine(&eng, &enc);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "jpeg: no encoder engine: %s", esp_err_to_name(rc));
        return false;
    }

    /* The encoder DMAs both ways. Only the OUTPUT has to be cache-line
     * aligned (jpeg_encoder_process() refuses it otherwise); the input is
     * written back with ESP_CACHE_MSYNC_FLAG_UNALIGNED, so pixels already in
     * PSRAM are read where they are. Copying them first cost a second frame:
     * at 1080p, with the camera streaming, 8.7 MB was free and the frame copy
     * (4 MB) + this copy (4 MB) + the output (2 MB) did not fit -- every shot
     * failed "output buffer alloc failed" (measured on V1). */
    size_t in_size = (size_t)w * h * 2;
    const bool in_place = esp_ptr_external_ram(pixels);
    jpeg_encode_memory_alloc_cfg_t mem_in = {};
    mem_in.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER;
    size_t in_alloc = 0;
    uint8_t *in_buf =
        in_place ? (uint8_t *)pixels : (uint8_t *)jpeg_alloc_encoder_mem(in_size, &mem_in, &in_alloc);

    jpeg_encode_memory_alloc_cfg_t mem_out = {};
    mem_out.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER;
    size_t out_cap = in_size / 2 + 8192; /* JPEG is far smaller than raw */
    size_t out_alloc = 0;
    uint8_t *out_buf = (uint8_t *)jpeg_alloc_encoder_mem(out_cap, &mem_out, &out_alloc);

    if (!in_buf) {
        ESP_LOGE(TAG, "jpeg: input buffer alloc failed (%u bytes for %ux%u)", (unsigned)in_size, (unsigned)w,
            (unsigned)h);
    }
    if (!out_buf) {
        ESP_LOGE(TAG, "jpeg: output buffer alloc failed (%u bytes)", (unsigned)out_cap);
    }

    bool ok = false;
    if (in_buf && out_buf) {
        if (!in_place) {
            memcpy(in_buf, pixels, in_size);
        }
        jpeg_encode_cfg_t cfg = {};
        cfg.width = w;
        cfg.height = h;
        cfg.src_type = JPEG_ENCODE_IN_FORMAT_RGB565;
        cfg.sub_sample = JPEG_DOWN_SAMPLING_YUV420;
        cfg.image_quality = (quality > 0 && quality <= 100) ? (uint32_t)quality : 80;

        uint32_t written = 0;
        esp_err_t prc =
            jpeg_encoder_process(enc, &cfg, in_buf, in_size, out_buf, (uint32_t)out_alloc, &written);
        if (prc != ESP_OK) {
            ESP_LOGE(TAG, "jpeg: encode failed: %s", esp_err_to_name(prc));
        } else if (written == 0) {
            ESP_LOGE(TAG, "jpeg: encoder produced nothing");
        }
        if (prc == ESP_OK && written > 0) {
            uint8_t *copy = (uint8_t *)malloc(written); /* plain heap for callers */
            if (copy) {
                memcpy(copy, out_buf, written);
                *out = copy;
                *out_len = written;
                ok = true;
            }
        }
    }

    if (in_buf && !in_place) {
        free(in_buf);
    }
    if (out_buf) {
        free(out_buf);
    }
    jpeg_del_encoder_engine(enc);
    return ok;
}

/* ================== GNSS (L76K; nRF9151 on the AIR) ================== */

/* THE GNSS IS THE ONE PERIPHERAL THAT DOES NOT SPLIT BASE-VERSUS-REST.
 *
 * V1 and V2 both carry an L76K on a hardware UART, driven through the very
 * same cpp_bus_driver::L76k and the same `chip().l76k`, so every function below
 * is shared verbatim rather than stubbed for V2. The AIR is the odd one out
 * here: its GNSS is the nRF9151 modem, which shares only the board_gps_*
 * entry points (the nrf_gps_* functions below).
 *
 * ONE CLAIM BELOW IS V1's ALONE and is marked where it is made: the note in
 * board_gps_start() that this board's SET pin is strapped for GPS + GLONASS
 * and so never reports BeiDou. That was read off a capture of the V1 module's
 * UART. Nobody has put a scope on a V2, and its config.h moves the L76K's pins
 * (37/38 with a PPS on 36, against V1's 22/23 and no PPS), so the strap is an
 * open question there. The code does not depend on the answer -- it asks for
 * the constellations it wants either way. */
extern "C" bool board_gps_available(void)
{
#if BOARD_HAS_L76K_GNSS
    return Driver::GetInstance().chip().l76k != nullptr;
#else
    /* AIR: the driver constructs the modem object; it is powered on first use. */
    return Driver::GetInstance().chip().nrf9151 != nullptr;
#endif
}

/* THE DRIVER OWNS THE POLARITY.
 *
 * SetSky13453RfSwitch() states which VCTL level means which antenna, so the
 * mapping is the driver's statement rather than a note kept here, where
 * nothing would correct it if the board changed. */
#if BOARD_IS_BASE
static board_lora_ant_t s_ant = BOARD_ANT_INTERNAL;
#endif

extern "C" bool board_lora_set_antenna(board_lora_ant_t which)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    const bool ok =
        d.SetSky13453RfSwitch(which == BOARD_ANT_EXTERNAL ? Driver::Sky13453RfSwitch::kExternalAntenna
                                                          : Driver::Sky13453RfSwitch::kInternalAntenna);
    if (ok) {
        s_ant = which;
    }
    ESP_LOGI(TAG, "LoRa antenna: %s%s",
        which == BOARD_ANT_EXTERNAL ? "external (MMCX)" : "internal (on-board)",
        ok ? "" : " -- WRITE FAILED");
    return ok;
#else
    /* LILYGO's V2 and AIR radio providers advertise no external-antenna
     * selector (the AIR's says supports_external_antenna = false). The radio's
     * own RF-switch DIOs are set by InitLr2021(). */
    return which == BOARD_ANT_INTERNAL;
#endif
}

extern "C" board_lora_ant_t board_lora_antenna(void)
{
#if BOARD_IS_BASE
    return s_ant;
#else
    return BOARD_ANT_INTERNAL;
#endif
}

#if BOARD_HAS_L76K_GNSS
/* First use identifies the receiver (driver_init_v1 explains why not at boot).
 * Only ever called from the gnss task, which is also the only caller of the
 * functions below, so the 2.6 s it can take blocks nothing else. */
static bool gps_identified(Driver &d)
{
#if BOARD_IS_BASE
    if (d.IsL76kReady()) {
        return true;
    }
    if (s_gnss_init_failed) {
        return false;
    }
    const int64_t t0 = esp_timer_get_time();
    const bool ok = d.InitL76k();
    ESP_LOGI(TAG, "GNSS: receiver %s in %lld ms", ok ? "identified" : "NOT FOUND",
        (long long)((esp_timer_get_time() - t0) / 1000));
    s_gnss_init_failed = !ok;
    return ok;
#else
    return d.IsL76kReady();
#endif
}
#endif

#if BOARD_IS_AIR
/* THE AIR'S GNSS IS A MODEM, DRIVEN THE WAY LILYGO DRIVES IT.
 *
 * The nRF9151 runs LILYGO's build of Nordic's Serial Modem: the receiver is a
 * handful of AT commands, and its NMEA comes back as notifications on the same
 * UART as every reply (board_nrf9151_nmea.h). The sequence is LILYGO's own,
 * lilygobox-espidf main/hal/device/t_display_p4_air/gps.cpp: GNSS-only system
 * mode, CFUN=31 to activate GNSS alone, NMEA notifications on, then continuous
 * navigation at 1 Hz without cloud assistance. Their 1 s settle after the
 * modem answers and their 5 s command timeout are kept as found.
 *
 * GNSS ONLY. LILYGO stops cellular to start GNSS and the reverse. Aether has
 * no cellular path, so nothing else uses this UART, and the gnss task is the
 * only caller of everything here: the commands block for seconds, and they
 * never do it on the LVGL task.
 *
 * NONE OF THIS HAS RUN. There is no AIR board here. The commands, the
 * notification format and the module across a power cycle are read off
 * LILYGO's sources and Nordic's Serial Modem reference, not measured. */
using NrfResult = cpp_bus_driver::Nrf9151::CommandResult;

static constexpr uint32_t kNrfCmdTimeoutMs = 5000;
static constexpr uint32_t kNrfSettleMs = 1000;
/* A start that failed for a reason that may pass (a timeout, a refused CFUN)
 * waits this long before the next try: svc_gnss asks every 500 ms while it
 * wants a fix, and every try power-cycles the modem. */
static constexpr int64_t kNrfRetryUs = 30LL * 1000 * 1000;

static board_nrf9151_nmea_t s_nmea;
/* svc_gnss reads 512 bytes at a time; the filter needs a line of headroom. */
static char s_nmea_raw[512 - BOARD_NRF9151_NMEA_LINE_MAX];
static int64_t s_nrf_retry_at_us;

static NrfResult nrf_at(Driver &d, const char *cmd)
{
    std::string rsp;
    const NrfResult r = d.chip().nrf9151->SendCommand(cmd, &rsp, kNrfCmdTimeoutMs);
    if (r != NrfResult::kOk) {
        ESP_LOGW(TAG, "GNSS: %s -> %s", cmd, cpp_bus_driver::Nrf9151::CommandResultToString(r));
    }
    return r;
}

static bool nrf_ok(Driver &d, const char *cmd)
{
    return nrf_at(d, cmd) == NrfResult::kOk;
}

static bool nrf_gps_start(void)
{
    auto &d = Driver::GetInstance();
    if (!d.chip().nrf9151 || s_gnss_init_failed) {
        return false;
    }
    if (esp_timer_get_time() < s_nrf_retry_at_us) {
        return false;
    }

    const int64_t t0 = esp_timer_get_time();
    if (!d.InitNrf9151()) {
        /* Powered, and nothing answered AT+CGMM within the driver's 3 s. */
        s_gnss_init_failed = true;
        ESP_LOGW(TAG, "GNSS: nRF9151 NOT FOUND");
        return false;
    }
    ESP_LOGI(TAG, "GNSS: nRF9151 answered in %lld ms", (long long)((esp_timer_get_time() - t0) / 1000));
    vTaskDelay(pdMS_TO_TICKS(kNrfSettleMs));

    bool ok = nrf_ok(d, "AT+CFUN=0") && nrf_ok(d, "AT%XSYSTEMMODE=0,0,1,0") && nrf_ok(d, "AT+CFUN=31");
    if (ok) {
        /* TWO NAMES FOR ONE SWITCH. LILYGO's AIR application sends
         * AT#XGNSSNMEA=1; their one published Serial Modem fork (the K230's)
         * calls it AT#XNMEA=1, and upstream Nordic has neither. #XNMEA goes
         * first because nothing else can claim it: Serial Modem matches a
         * command by prefix, and a build without upstream's guard
         * (sm_at_cb_wrapper) would hand "AT#XGNSSNMEA=1" to #XGNSS. */
        const NrfResult a = nrf_at(d, "AT#XNMEA=1");
        const NrfResult b = a == NrfResult::kOk ? a : nrf_at(d, "AT#XGNSSNMEA=1");
        if (a == NrfResult::kError && b == NrfResult::kError) {
            /* Both refused: this firmware sends no NMEA, and nothing else
             * could feed the parser. Trying again will not change that. */
            s_gnss_init_failed = true;
            ESP_LOGW(TAG, "GNSS: modem firmware has no NMEA notifications");
        }
        ok = b == NrfResult::kOk && nrf_ok(d, "AT#XGNSS=1,0,1");
    }
    if (!ok) {
        d.DeinitNrf9151();
        if (!s_gnss_init_failed) {
            s_nrf_retry_at_us = esp_timer_get_time() + kNrfRetryUs;
        }
        return false;
    }
    board_nrf9151_nmea_reset(&s_nmea);
    return true;
}

static size_t nrf_gps_read(char *buf, size_t cap)
{
    auto &d = Driver::GetInstance();
    if (!d.IsNrf9151Ready() || !d.bus().nrf9151_uart_bus || buf == nullptr ||
        cap <= BOARD_NRF9151_NMEA_LINE_MAX) {
        return 0;
    }
    auto &uart = *d.bus().nrf9151_uart_bus;
    /* At most cap - LINE_MAX per call, so the filter never drops a sentence
     * for lack of room (board_nrf9151_nmea.h). */
    size_t n = uart.GetRxBufferLength();
    if (n > cap - BOARD_NRF9151_NMEA_LINE_MAX) {
        n = cap - BOARD_NRF9151_NMEA_LINE_MAX;
    }
    if (n > sizeof s_nmea_raw) {
        n = sizeof s_nmea_raw;
    }
    if (n == 0) {
        return 0;
    }
    const int32_t got = uart.Read(s_nmea_raw, (uint32_t)n);
    if (got <= 0) {
        return 0;
    }
    return board_nrf9151_nmea_feed(&s_nmea, s_nmea_raw, (size_t)got, buf, cap);
}

static void nrf_gps_stop(void)
{
    auto &d = Driver::GetInstance();
    if (!d.IsNrf9151Ready()) {
        return;
    }
    nrf_ok(d, "AT#XGNSS=0");
    /* CFUN=0 BEFORE THE POWER GOES. Nordic's +CFUN reference: minimum
     * functionality is when the modem writes its NVM, and the caller waits for
     * the OK to know it has. LILYGO's cellular teardown ends the same way
     * before cutting power. Whether the GNSS data that would make the next
     * start warm is part of that write is not measured. Nordic warns that the
     * write wears the NVM; it happens once per session, as the start
     * sequence's own CFUN=0 already does. */
    nrf_ok(d, "AT+CFUN=0");
    d.DeinitNrf9151();
}

static bool nrf_gps_restart(board_gps_restart_t mode)
{
    auto &d = Driver::GetInstance();
    if (!d.IsNrf9151Ready()) {
        return false;
    }
    /* AT#XGNSSDEL masks from Nordic's Serial Modem reference (at_gnss.rst).
     * Warm forgets the ephemerides (0x001), which is what the Settings hint
     * promises; cold forgets everything the command can (0x57f, the
     * reference's own example). Nothing of ours persists in this module --
     * every start sends the whole configuration -- so factory is cold. */
    unsigned mask = 0x57f;
    if (mode == BOARD_GPS_HOT) {
        mask = 0x000;
    } else if (mode == BOARD_GPS_WARM) {
        mask = 0x001;
    }
    bool ok = nrf_ok(d, "AT#XGNSS=0");
    if (mask != 0) {
        /* "Issued when GNSS is activated but not started yet": #XGNSS=0
         * leaves it there, with CFUN=31 still in force. */
        char cmd[24];
        snprintf(cmd, sizeof cmd, "AT#XGNSSDEL=%u", mask);
        ok &= nrf_ok(d, cmd);
    }
    /* Started again whatever happened above: svc_gnss still counts it on. */
    ok &= nrf_ok(d, "AT#XGNSS=1,0,1");
    /* The commands read the UART up to their OK, through any sentence that
     * was in flight. */
    board_nrf9151_nmea_reset(&s_nmea);
    return ok;
}
#endif

extern "C" bool board_gps_start(void)
{
#if BOARD_HAS_L76K_GNSS
    auto &d = Driver::GetInstance();
    if (!d.chip().l76k || !gps_identified(d)) {
        return false;
    }
    auto &g = *d.chip().l76k;

    g.Sleep(false);

    /* WAKING IS NOT BEING AWAKE, AND EVERY COMMAND BELOW WAS BEING LOST.
     *
     * L76k::Sleep(false) drives the WAKE_UP pin high and returns -- that is the
     * whole function. The module then has to leave Standby and bring its core,
     * RF, LNA and TCXO back, and the manual's power-on diagram marks the UART
     * INVALID for more than 200 ms. We were writing the constellation select
     * and the sentence configuration into that window, so the receiver came up
     * in whatever its SET pin says (GPS + GLONASS here) and kept its own
     * sentence defaults, which is exactly what the capture showed and exactly
     * what BeiDou never appearing looks like. */
    vTaskDelay(pdMS_TO_TICKS(300));

    /* BEIDOU, WHICH THIS BOARD'S WIRING LEAVES OUT.
     *
     * Pin 18 (SET) selects the constellations in hardware -- floating is
     * BeiDou + GPS, low is GPS + GLONASS -- and this board pulls it low. A
     * capture off the module's own UART shows exactly that: $GPGSV and $GLGSV,
     * never BeiDou. PCAS04 is the only way past it.
     *
     * ONCE PER BOOT, NOT PER SESSION. The command restarts the positioning
     * engine, and sending it every time an app opens the receiver is what used
     * to throw away the ephemeris of the session before -- eight satellites in
     * view and never a fix. It does not persist across power loss (the manual
     * is explicit: 掉电不保存) but it does survive the sleep that
     * board_gps_stop() uses, so one send per power-up is both necessary and
     * sufficient.
     *
     * GPS + BeiDou rather than BeiDou alone: it is the pairing the datasheet
     * characterises, and the sensitivity figures quoted there (-148 dBm
     * acquisition, -162 tracking) are for exactly this combination. */
    static bool s_cons_sent;
    if (!s_cons_sent) {
        using GC = cpp_bus_driver::L76k::GnssConstellation;
        /* The return only says the UART write went out, never that the module
         * acted on it -- the proof is $BDGSV appearing in the stream. */
        s_cons_sent = g.SetGnssConstellation(GC::kGpsBeidou);
        vTaskDelay(pdMS_TO_TICKS(500)); /* the engine restarts on this */
    }

    /* One fix per second; GSV a little slower — it is several sentences per
     * cycle and the satellite geometry barely moves. */
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kRmc, 1);
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kGga, 1);
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kGsa, 1);
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kGsv, 2);
    return true;
#else
    return nrf_gps_start();
#endif
}

extern "C" size_t board_gps_read(char *buf, size_t cap)
{
#if BOARD_HAS_L76K_GNSS
    auto &d = Driver::GetInstance();
    if (!d.chip().l76k || !d.IsL76kReady() || buf == nullptr || cap == 0) {
        return 0;
    }
    size_t pending = d.chip().l76k->GetRxBufferLength();
    if (pending == 0) {
        return 0;
    }
    if (pending > cap) {
        pending = cap;
    }
    return d.chip().l76k->ReadData(reinterpret_cast<uint8_t *>(buf), (uint32_t)pending);
#else
    return nrf_gps_read(buf, cap);
#endif
}

extern "C" void board_gps_stop(void)
{
#if BOARD_HAS_L76K_GNSS
    auto &d = Driver::GetInstance();
    if (d.chip().l76k) {
        d.chip().l76k->Sleep(true);
    }
#else
    nrf_gps_stop();
#endif
}

extern "C" bool board_gps_restart(board_gps_restart_t mode)
{
#if BOARD_HAS_L76K_GNSS
    auto &d = Driver::GetInstance();
    if (!d.chip().l76k || !gps_identified(d)) {
        return false;
    }
    using RM = cpp_bus_driver::L76k::RestartMode;
    /* A FACTORY RESET ALSO WIPES THE SENTENCE CONFIGURATION.
     *
     * board_gps_start() asks for RMC, GGA, GSA and GSV, and those settings live
     * in the module. After PCAS10,3 they are gone: captured from the wire, the
     * receiver stopped emitting GSV entirely and the sky view went empty with
     * nothing to say why. Whatever restart is asked for, the output we depend on
     * is asked for again afterwards. */
    RM m;
    if (mode == BOARD_GPS_FACTORY) {
        m = RM::kColdStartFactoryReset;
    } else if (mode == BOARD_GPS_COLD) {
        m = RM::kColdStart;
    } else if (mode == BOARD_GPS_WARM) {
        m = RM::kWarmStart;
    } else {
        m = RM::kHotStart;
    }
    if (!d.chip().l76k->SetRestartMode(m)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(500)); /* it has to come back first */
    auto &g = *d.chip().l76k;
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kRmc, 1);
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kGga, 1);
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kGsa, 1);
    g.SetNmeaSentenceOutput(cpp_bus_driver::L76k::NmeaSentence::kGsv, 2);
    return true;
#else
    return nrf_gps_restart(mode);
#endif
}

/* ================== RTC (PCF8563 on V1, RX8130CE on the AIR) ================== */

extern "C" bool board_rtc_available(void)
{
#if BOARD_IS_BASE
    return Driver::GetInstance().chip().pcf8563 != nullptr;
#elif BOARD_IS_AIR
    return Driver::GetInstance().IsRx8130ceReady();
#else
    return false;
#endif
}

extern "C" bool board_rtc_read(board_rtc_time_t *out)
{
#if BOARD_IS_BASE
    if (out == nullptr) {
        return false;
    }
    auto &d = Driver::GetInstance();
    if (!d.chip().pcf8563) {
        return false;
    }

    /* THE VL FLAG COMES OUT OF THE SAME READ AS THE TIME.
     *
     * GetTime() hands back `voltage_low` with the plain meaning of the bit,
     * and the read is atomic with respect to the flag: VL lives in bit 7 of
     * the seconds register, so one burst read gives the time and the verdict
     * on that same time. */
    cpp_bus_driver::Pcf8563x::Time t;
    bool voltage_low = false;
    if (!d.chip().pcf8563->GetTime(t, voltage_low)) {
        return false;
    }
    if (voltage_low) {
        ESP_LOGW(TAG, "RTC has not been set since it last lost power");
        return false;
    }

    /* The driver validates the calendar itself now (it masks the century bit
     * and range-checks every field before returning true), so a successful
     * GetTime() already means these are in range. Kept as a cheap assertion of
     * what this function's contract depends on. */
    if (t.month < 1 || t.month > 12 || t.day < 1 || t.day > 31 || t.hour > 23 || t.minute > 59 ||
        t.second > 59 || t.year > 99) {
        return false;
    }

    out->year = 2000 + t.year;
    out->month = t.month;
    out->day = t.day;
    out->hour = t.hour;
    out->minute = t.minute;
    out->second = t.second;
    return true;
#elif BOARD_IS_AIR
    auto &d = Driver::GetInstance();
    return d.IsRx8130ceReady() && board_rx8130ce_read(*d.chip().rx8130ce, out);
#else
    (void)out;
    return false;
#endif
}

extern "C" bool board_rtc_write(const board_rtc_time_t *t)
{
#if BOARD_IS_BASE
    if (t == nullptr) {
        return false;
    }
    auto &d = Driver::GetInstance();
    if (!d.chip().pcf8563) {
        return false;
    }
    if (t->year < 2000 || t->year > 2099) {
        return false; /* two-digit storage */
    }

    cpp_bus_driver::Pcf8563x::Time v;
    v.year = (uint8_t)(t->year - 2000);
    v.month = (uint8_t)t->month;
    v.day = (uint8_t)t->day;
    v.hour = (uint8_t)t->hour;
    v.minute = (uint8_t)t->minute;
    v.second = (uint8_t)t->second;

    /* SETTING THE TIME IS WHAT CLEARS VL, and the write does it by itself:
     * SetTime() writes the seconds register with bit 7 zero, and bit 7 IS the
     * VL flag, so no separate clear is needed. */
    return d.chip().pcf8563->SetTime(v);
#elif BOARD_IS_AIR
    auto &d = Driver::GetInstance();
    return d.IsRx8130ceReady() && board_rx8130ce_write(*d.chip().rx8130ce, t);
#else
    (void)t;
    return false;
#endif
}

/* --- RTC hardware alarm ---
 * One alarm in the chip, so svc_alarms re-arms it for the next of its 24 every
 * time one fires. See the header for what this does and does not buy. */
extern "C" bool board_rtc_alarm_set(int hour, int minute, int wday, bool use_wday)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().pcf8563) {
        return false;
    }
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        return false;
    }
    if (use_wday && (wday < 0 || wday > 6)) {
        return false;
    }

    /* Pcf8563x::Alarm replaced TimeAlarm in cpp_bus_driver 2.3.0: one flat
     * struct with a `_enabled` bool per field instead of four little
     * {value, alarm_flag} pairs. Same four registers, same meaning. */
    cpp_bus_driver::Pcf8563x::Alarm a;
    a.minute = (uint8_t)minute;
    a.minute_enabled = true;
    a.hour = (uint8_t)hour;
    a.hour_enabled = true;
    /* Day-of-month stays off: the chip cannot express "the 3rd of next month"
     * any better than "every 3rd", and the schedule we care about is weekly. */
    a.day_enabled = false;
    if (use_wday) {
        a.week = (cpp_bus_driver::Pcf8563x::Week)wday; /* 0 = Sunday, as ours */
        a.week_enabled = true;
    } else {
        a.week_enabled = false;
    }

    if (!d.chip().pcf8563->ClearAlarmFlag()) {
        return false; /* never inherit a stale match */
    }

    /* ARMING IS TWO CALLS, AND THE ORDER IS FORCED.
     *
     * SetAlarm() disables the interrupt, writes the four registers, and
     * RESTORES the interrupt enable to whatever it found. So arming an alarm
     * that was cleared before needs the explicit
     * SetAlarmInterrupt(true) -- without it the registers are correct and the
     * chip never pulls INT. */
    return d.chip().pcf8563->SetAlarm(a) && d.chip().pcf8563->SetAlarmInterrupt(true);
#else
    (void)hour;
    (void)minute;
    (void)wday;
    (void)use_wday;
    return false;
#endif
}

extern "C" bool board_rtc_alarm_clear(void)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().pcf8563) {
        return false;
    }
    /* Disabling AIE is what stops it; the four alarm registers are left as
     * they are, exactly as StopScheduledAlarm() did. */
    return d.chip().pcf8563->ClearAlarmFlag() && d.chip().pcf8563->SetAlarmInterrupt(false);
#else
    return false;
#endif
}

extern "C" bool board_rtc_alarm_fired(void)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().pcf8563) {
        return false;
    }
    cpp_bus_driver::Pcf8563x::Status st;
    if (!d.chip().pcf8563->GetStatus(st)) {
        return false;
    }
    return st.alarm_flag;
#else
    return false;
#endif
}

/* STRIP THE APP SEGMENTS BEFORE THE DECODER SEES THEM.
 *
 * esp_driver_jpeg's jpeg_decoder_get_info() finds the frame header by sliding a
 * two-byte window over the buffer looking for FF C0. It does NOT skip segment
 * payloads -- the comment in its source says "only read SOF marker is enough"
 * -- so any FF C0 that happens to occur inside an earlier segment is taken as
 * the start of the picture.
 *
 * Which happens. An album cover written by GIMP carries a 16 674-byte Exif
 * block, and 396 bytes into it lie the bytes FF C0. The driver read the image
 * as 1x2049 with zero components and the cover never appeared, while a
 * different cover on the same device decoded perfectly -- it simply had no such
 * pair before its real header. Camera photos carry Exif too, so this is not a
 * music problem.
 *
 * APP0 through APP15 hold JFIF, Exif, colour profiles and thumbnails. The
 * decoder needs none of them: the quantisation tables, Huffman tables, frame
 * header and scan all live in their own markers. Dropping them removes the
 * false headers without touching anything that decodes the picture.
 *
 * Returns the length of the cleaned copy, or 0 to use the original. */
static size_t jpeg_strip_app(const uint8_t *in, size_t len, uint8_t *out)
{
    if (len < 4 || in[0] != 0xFF || in[1] != 0xD8) {
        return 0; /* not a JPEG */
    }

    size_t r = 2;
    size_t w = 2;
    out[0] = in[0];
    out[1] = in[1];
    while (r + 4 <= len) {
        if (in[r] != 0xFF) {
            break; /* not a marker: give up */
        }
        const uint8_t m = in[r + 1];
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) {
            out[w++] = in[r];
            out[w++] = in[r + 1];
            r += 2;
            continue;
        }
        const size_t seg = ((size_t)in[r + 2] << 8) | in[r + 3];
        if (seg < 2 || r + 2 + seg > len) {
            break;
        }
        if (m >= 0xE0 && m <= 0xEF) { /* APPn: drop it whole */
            r += 2 + seg;
            continue;
        }
        memcpy(out + w, in + r, 2 + seg);
        w += 2 + seg;
        r += 2 + seg;
        if (m == 0xDA) {
            break; /* scan: the rest is entropy */
        }
    }
    if (r >= len) {
        return w;
    }
    memcpy(out + w, in + r, len - r); /* the compressed data */
    return w + (len - r);
}

/* ONE HARDWARE UNIT, ONE USER AT A TIME.
 *
 * The P4 has a single JPEG accelerator and three callers -- Gallery, Music's
 * cover art, and the map tiles, the last of which decodes on its own task. Each
 * call created its own engine and none of them took a lock, so two decodes
 * could overlap and one would lose.
 *
 * The symptom was an album cover that appeared sometimes and not others FOR THE
 * SAME FILE, which is what sent me looking at the file for two rounds. A parse
 * that works or fails on the same bytes is not a parse problem; intermittency
 * is a clue about who else is running. */
static SemaphoreHandle_t s_jpeg_lock;

/* Built once and kept for the life of the process. Callers go through
 * board_jpeg_warm() at startup so the DMA descriptors are claimed while
 * internal RAM is still plentiful; a failure is never cached, so losing the
 * race once does not disable JPEG until the next reboot. */
static jpeg_decoder_handle_t s_jpeg_dec;

static jpeg_decoder_handle_t jpeg_engine(void)
{
    if (s_jpeg_dec == nullptr) {
        jpeg_decode_engine_cfg_t eng = {};
        eng.timeout_ms = 2000;
        if (jpeg_new_decoder_engine(&eng, &s_jpeg_dec) != ESP_OK) {
            s_jpeg_dec = nullptr;
        }
    }
    return s_jpeg_dec;
}

extern "C" void board_jpeg_warm(void)
{
    /* CLAIMED AT BOOT, BECAUSE THE FIRST DECODE IS THE ONE THAT LOSES.
     *
     * Making the engine persistent fixed every decode after the first and left
     * the first exactly as it was -- and the first is the one that happens
     * while a song is starting, which is the case that was reported. The
     * console showed the two errors 1 ms apart:
     *
     *   E i2s_std: i2s_channel_reconfig_std_clock(): invalid state
     *   E jpeg.decoder: jpeg_new_decoder_engine(82): no memory for rxlink
     *
     * Nothing is decoded here; this only takes the memory while it is there. */
    if (jpeg_engine() == nullptr) {
        ESP_LOGW(TAG, "JPEG engine not available yet");
    }
}

/* THE HARDWARE REFUSES ANYTHING NOT DIVISIBLE BY EIGHT.
 *
 *   E jpeg.decoder: Picture sizes not divisible by 8 are not supported
 *   E jpeg.decoder: jpeg_parse_marker(722): deal sof marker failed
 *
 * That was a 500x435 album cover -- an ordinary baseline JPEG that every other
 * player opens. 435 is not a multiple of 8 and the decoder will not touch it,
 * so the art was simply missing, with nothing on screen saying why. Photos this
 * device takes are aligned and never hit it; anything that arrived from
 * somewhere else is a coin toss.
 *
 * TJPGD is already in the build (LVGL's, LV_USE_TJPGD) and has no such rule. It
 * is perhaps twenty times slower, which is why it is the fallback and not the
 * path: a cover is decoded once when a track opens, and a wrong-shaped one
 * being slow is not a problem worth having no picture over.
 */
namespace
{

struct SoftCtx {
    const uint8_t *src;
    size_t len;
    size_t at;
    uint8_t *out; /* RGB565 */
    uint32_t w, h;
};

size_t soft_in(JDEC *jd, uint8_t *buf, size_t n)
{
    SoftCtx *c = (SoftCtx *)jd->device;
    const size_t left = c->len - c->at;
    if (n > left) {
        n = left;
    }
    if (buf && n) {
        memcpy(buf, c->src + c->at, n);
    }
    c->at += n; /* a null buf means "skip", same advance */
    return n;
}

int soft_out(JDEC *jd, void *bitmap, JRECT *rect)
{
    SoftCtx *c = (SoftCtx *)jd->device;
    const uint8_t *p = (const uint8_t *)bitmap; /* RGB888, JD_FORMAT 0 */

    for (uint32_t y = rect->top; y <= (uint32_t)rect->bottom; y++) {
        if (y >= c->h) {
            break;
        }
        uint16_t *row = (uint16_t *)(c->out + (size_t)y * c->w * 2);
        for (uint32_t x = rect->left; x <= (uint32_t)rect->right; x++) {
            const uint8_t r = p[0];
            const uint8_t g = p[1];
            const uint8_t b = p[2];
            p += 3;
            if (x >= c->w) {
                continue;
            }
            /* BLUE IN THE HIGH BITS, matching what the hardware path asks the
             * decoder for (JPEG_DEC_RGB_ELEMENT_ORDER_BGR) and therefore what
             * every caller of this function already expects. Writing the
             * obvious R-G-B order instead put out a picture whose first pixel
             * read (192,148,160) where the file holds (166,147,193): the same
             * colours with red and blue exchanged, which is the kind of wrong
             * that looks deliberate on an album cover. */
            row[x] = (uint16_t)(((b & 0xF8) << 8) | ((g & 0xFC) << 3) | (r >> 3));
        }
    }
    return 1;
}

} /* namespace */

static bool jpeg_decode_soft(
    const uint8_t *src, size_t len, uint8_t **out, size_t *out_len, uint32_t *w, uint32_t *h)
{
    /* TJPGD's scratch. It documents ~3 KB as the working set for JD_SZBUF 512;
     * this is rounded up rather than tuned, because being wrong here is a
     * decode that fails for a reason nobody would look for. */
    const size_t pool_len = 4096;
    void *pool = heap_caps_malloc(pool_len, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!pool) {
        ESP_LOGE(TAG, "jpeg: no scratch for the software decoder");
        return false;
    }

    SoftCtx ctx = {src, len, 0, nullptr, 0, 0};
    JDEC jd = {};
    if (jd_prepare(&jd, soft_in, pool, pool_len, &ctx) != JDR_OK) {
        ESP_LOGE(TAG, "jpeg: software decoder refused the image too");
        free(pool);
        return false;
    }

    ctx.w = jd.width;
    ctx.h = jd.height;
    const size_t need = (size_t)ctx.w * ctx.h * 2;
    ctx.out = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_SPIRAM);
    if (!ctx.out) {
        ctx.out = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_DEFAULT);
    }
    if (!ctx.out) {
        ESP_LOGE(TAG, "jpeg: no room for %ux%u", (unsigned)ctx.w, (unsigned)ctx.h);
        free(pool);
        return false;
    }

    const JRESULT rc = jd_decomp(&jd, soft_out, 0);
    free(pool);
    if (rc != JDR_OK) {
        ESP_LOGE(TAG, "jpeg: software decode failed (%d)", (int)rc);
        free(ctx.out);
        return false;
    }

    *out = ctx.out;
    *out_len = need;
    *w = ctx.w;
    *h = ctx.h;
    return true;
}

/* The decode itself; the caller holds the JPEG engine lock around it. */
static bool jpeg_decode_locked(
    const void *jpeg, size_t len, uint8_t **out, size_t *out_len, uint32_t *w, uint32_t *h)
{
    *out = nullptr;
    *out_len = 0;

    /* One scratch copy, used for the header probe and the decode alike -- they
     * must agree about where the frame header is. */
    uint8_t *clean = (uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (!clean) {
        clean = (uint8_t *)malloc(len);
    }
    size_t clean_len = 0;
    if (clean) {
        clean_len = jpeg_strip_app((const uint8_t *)jpeg, len, clean);
    }
    const uint8_t *src = clean_len ? clean : (const uint8_t *)jpeg;
    const size_t src_len = clean_len ? clean_len : len;

    jpeg_decode_picture_info_t info = {};
    if (jpeg_decoder_get_info(src, (uint32_t)src_len, &info) != ESP_OK) {
        free(clean);
        return false;
    }
    /* Divisible by eight or the hardware will not look at it. Checked here
     * rather than after a failed decode so the log says what happened once,
     * not three times in the driver's words. */
    if ((info.width % 8) || (info.height % 8)) {
        ESP_LOGI(TAG, "jpeg: %ux%u is not a multiple of 8; decoding in software", (unsigned)info.width,
            (unsigned)info.height);
        const bool soft = jpeg_decode_soft(src, src_len, out, out_len, w, h);
        free(clean);
        return soft;
    }

    if (!info.width || !info.height) {
        free(clean);
        return false;
    }

    /* THE ENGINE IS BUILT ONCE AND KEPT, and that is a memory decision rather
     * than a speed one.
     *
     * jpeg_new_decoder_engine() allocates DMA descriptors out of INTERNAL RAM,
     * which is the same scarce pool the I2S audio path takes its buffers from.
     * Creating and destroying it per decode meant the allocation had to succeed
     * again every time, against whatever else happened to be starting -- and
     * the console caught it losing:
     *
     *   E i2s_std: i2s_channel_reconfig_std_clock(): invalid state
     *   E jpeg.decoder: jpeg_new_decoder_engine(82): no memory for rxlink
     *   W app_music: art: jpeg decode failed, 500x500, 89973 bytes
     *
     * 185 ms apart. That is the cover of the song the user had just opened:
     * starting playback and decoding the artwork raced for internal RAM, and
     * the artwork lost -- every time on the FIRST open, never on the second,
     * because by then the audio buffers were already placed. The symptom, as
     * reported: "sometimes it shows and sometimes not, for the same file".
     *
     * Held for the life of the process, so it is claimed once when memory is
     * plentiful. A failure is NOT cached: if it ever loses the race, the next
     * decode tries again rather than disabling JPEG until reboot. Serialising
     * is already handled by s_jpeg_lock, which every caller passes through. */
    jpeg_decoder_handle_t dec = jpeg_engine();
    if (dec == nullptr) {
        free(clean);
        return false;
    }

    /* Both sides are DMA'd, so they need the driver's aligned allocator. */
    jpeg_decode_memory_alloc_cfg_t in_cfg = {};
    in_cfg.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER;
    size_t in_alloc = 0;
    uint8_t *in_buf = (uint8_t *)jpeg_alloc_decoder_mem(src_len, &in_cfg, &in_alloc);

    jpeg_decode_memory_alloc_cfg_t out_cfg = {};
    out_cfg.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER;
    /* THE HARDWARE ROUNDS THE PICTURE UP, AND THE BUFFER HAS TO KNOW.
     *
     * The JPEG decoder aligns both dimensions up to 16 and writes that much:
     * a 568x1232 screenshot comes back as 576x1232, which is 1419264 bytes
     * against the 1399552 that w*h*2 asks for. The driver said so plainly --
     * "Given buffer size 1399552 is smaller than actual jpeg decode output
     * size 1419264" -- and the decode failed, so every screenshot this device
     * took was saved correctly and then refused to open in the Gallery. */
    const uint32_t aligned_w = (info.width + 15u) & ~15u;
    const uint32_t aligned_h = (info.height + 15u) & ~15u;
    size_t need = (size_t)aligned_w * aligned_h * 2;
    size_t out_alloc = 0;
    uint8_t *out_buf = (uint8_t *)jpeg_alloc_decoder_mem(need, &out_cfg, &out_alloc);

    if (!in_buf) {
        ESP_LOGE(TAG, "jpeg: decode input alloc failed (%u bytes)", (unsigned)len);
    }
    if (!out_buf) {
        ESP_LOGE(TAG, "jpeg: decode output alloc failed (%u bytes for %ux%u)", (unsigned)need,
            (unsigned)info.width, (unsigned)info.height);
    }

    bool ok = false;
    if (in_buf && out_buf) {
        memcpy(in_buf, src, src_len);
        /* The hardware has its own copy now; the cleaned one is 90 KB that does
         * not need to be held across the decode. */
        free(clean);
        clean = nullptr;
        jpeg_decode_cfg_t cfg = {};
        cfg.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
        cfg.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR;
        uint32_t written = 0;
        if (jpeg_decoder_process(
                dec, &cfg, in_buf, (uint32_t)src_len, out_buf, (uint32_t)out_alloc, &written) == ESP_OK &&
            written > 0) {
            /* REPACK TO THE WIDTH WE PROMISE. The hardware wrote rows of
             * aligned_w pixels; callers are handed info.width and will compute
             * their stride from it, so handing back the padded buffer would
             * shear the picture one row at a time. Copying row by row costs one
             * pass and keeps the contract honest -- the alternative, returning
             * the padded width, puts a strip of garbage down the side of every
             * photo. */
            /* REPACKED IN PLACE, NOT INTO A SECOND BUFFER.
             *
             * A 500x500 cover was costing 512 KB of aligned output plus another
             * 488 KB for the tight copy, on top of the input -- about 1.2 MB
             * held at once. Whether that succeeded depended on how fragmented
             * PSRAM happened to be, which is why the same cover appeared some
             * times and not others.
             *
             * The tight rows are SHORTER than the padded ones and every row
             * moves toward the start of the buffer, so the destination is
             * always at or before the source and a forward pass cannot
             * overwrite what it has yet to read. memmove for the y == 0 case,
             * where the two are the same address. The caller gets out_buf
             * itself and frees it as before. */
            const size_t src_stride = (size_t)aligned_w * 2;
            const size_t dst_stride = (size_t)info.width * 2;
            for (uint32_t y = 1; y < info.height; y++) {
                memmove(out_buf + y * dst_stride, out_buf + y * src_stride, dst_stride);
            }
            *out = out_buf;
            *out_len = dst_stride * info.height;
            if (w) {
                *w = info.width;
            }
            if (h) {
                *h = info.height;
            }
            ok = true;
            out_buf = nullptr; /* handed over; not ours to free */
        }
    }

    free(clean);
    if (in_buf) {
        free(in_buf);
    }
    if (out_buf) {
        free(out_buf);
    }
    /* dec is the cached engine -- deliberately not deleted. See above. */
    return ok;
}

extern "C" bool board_jpeg_decode_rgb565(
    const void *jpeg, size_t len, uint8_t **out, size_t *out_len, uint32_t *w, uint32_t *h)
{
    if (!jpeg || !len || !out || !out_len) {
        return false;
    }

    if (s_jpeg_lock == nullptr) {
        static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
        taskENTER_CRITICAL(&mux);
        if (s_jpeg_lock == nullptr) {
            s_jpeg_lock = xSemaphoreCreateMutex();
        }
        taskEXIT_CRITICAL(&mux);
    }
    if (s_jpeg_lock != nullptr) {
        xSemaphoreTake(s_jpeg_lock, portMAX_DELAY);
    }
    const bool ok = jpeg_decode_locked(jpeg, len, out, out_len, w, h);
    if (s_jpeg_lock) {
        xSemaphoreGive(s_jpeg_lock);
    }
    return ok;
}

/* ================== haptics (AW86224) ================== */

extern "C" bool board_haptic_available(void)
{
#if BOARD_HAS_AW86224
    auto &d = Driver::GetInstance();
    return d.chip().aw86224 != nullptr && d.IsAw86224Ready();
#else
    return false;
#endif
}

extern "C" bool board_haptic_play(board_haptic_t effect, uint8_t gain)
{
#if BOARD_HAS_AW86224
    if (!board_haptic_available()) {
        return false;
    }
    auto &d = Driver::GetInstance();

    /* The board driver loads the actuator's waveform library at boot (AIR
     * uses 12k_041230_235). Reuse sequence 1 with the existing loop/gain policy;
     * the feel still needs checking on each board's actuator. */
    uint8_t loops = (effect == BOARD_HAPTIC_ALERT) ? 3 : 1;
    return d.chip().aw86224->PlayRamWaveform(1, loops, gain);
#else
    (void)effect;
    (void)gain;
    return false;
#endif
}

/* ---- Radio power -------------------------------------------------------- */

extern "C" bool board_coproc_power(bool on)
{
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    return d.SetEsp32c6PowerEnabled(on);
#else
    return d.SetEsp32c5PowerEnabled(on);
#endif
}

/* ONE TASK AT A TIME ON THE RADIO.
 *
 * mesh_rx polls the chip every 50 ms while the mesh task transmits, and
 * nothing serialised them. The HAL waits for BUSY to fall before each command,
 * but two tasks can both see it low: the second command then lands while the
 * chip is still busy with the first, and the datasheet says it is ignored. If
 * that one is the SetRx at the end of a transmit, the radio stays in standby,
 * deaf, until the next transmit re-arms it. Every board_lora_* call that
 * touches the chip holds this. */
static bool s_lora_asleep;
/* A transmit started by board_lora_tx_start() and not yet reported finished by
 * board_lora_service(). Anything that reconfigures, sleeps or stops the radio
 * abandons it, and the caller's own deadline reports it failed. */
static bool s_lora_tx_active;
static bool s_lora_cad_active;
static int64_t s_lora_cad_deadline_us, s_lora_rx_hold_until_us;
static int64_t s_lora_tx_deadline_us;
/* The radio is lent to Espectro's sweep (board_lora_spectrum_*): every entry
 * point below reports nothing, refuses, or only remembers what it was asked,
 * and the sweep's stop applies it. Read without the lock by the fast paths;
 * written under it. */
static volatile bool s_lora_lent;
static SemaphoreHandle_t lora_mutex(void)
{
    static StaticSemaphore_t buf;
    static SemaphoreHandle_t m = xSemaphoreCreateMutexStatic(&buf);
    return m;
}
/* The radio bus as well: LoRa shares SPI2 with the accessory's radios,
 * two of which select themselves by hand (radio_bus.h). Always taken inside
 * the LoRa mutex, never the other way round. */
static void lora_lock(void)
{
    xSemaphoreTake(lora_mutex(), portMAX_DELAY);
    radio_bus_lock();
}
static void lora_unlock(void)
{
    radio_bus_unlock();
    xSemaphoreGive(lora_mutex());
}
/* For the entry points that, while the radio is lent, only remember what they
 * were asked: they need the state, not the bus -- and the Sub-GHz receiver
 * holds the bus for as long as it streams. False = lent: only the mutex is
 * held, release it with lora_state_unlock(). */
static bool lora_lock_unless_lent(void)
{
    xSemaphoreTake(lora_mutex(), portMAX_DELAY);
    if (s_lora_lent) {
        return false;
    }
    radio_bus_lock();
    return true;
}
static void lora_state_unlock(void)
{
    xSemaphoreGive(lora_mutex());
}

/* Caller holds both locks. The driver owns each board's reset/power wiring;
 * only the operating-mode API differs: V1 names the role, V2 and AIR name the
 * chip, because their radio is soldered. */
static bool lora_mode_locked(bool sleep)
{
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    using Mode = Driver::RadioOperatingMode;
    return d.SetRadioOperatingMode(sleep ? Mode::kSleep : Mode::kStandby);
#else
    using Mode = Driver::Lr2021OperatingMode;
    return d.SetLr2021OperatingMode(sleep ? Mode::kSleep : Mode::kStandby);
#endif
}

extern "C" bool board_lora_sleep(bool sleep)
{
    /* Lent: remembered, and applied when the radio comes back. */
    const bool bus = lora_lock_unless_lent();
    const bool ok = bus ? lora_mode_locked(sleep) : true;
    /* Asleep means nobody polls it: an SPI transaction is what wakes an SX1262,
     * so a receive loop still asking for its IRQs would undo the sleep, and the
     * RX watchdog below would put a radio back to listening in airplane mode. */
    s_lora_asleep = sleep;
    if (sleep) {
        s_lora_tx_active = false;
        s_lora_cad_active = false;
    }
    if (bus) {
        lora_unlock();
    } else {
        lora_state_unlock();
    }
    return ok;
}

/* --- LoRa, for Meshtastic (M2) -------------------------------------------- */

static board_lora_kind_t s_lora_kind = BOARD_LORA_NONE;
static board_lora_cfg_t s_lora_cfg;
static bool s_lora_cfg_valid;

/* The three enum mappings, each with a fallback rather than a silent zero: a
 * bandwidth we do not recognise must not quietly become 7.8 kHz. */
#if BOARD_IS_BASE
static sx126x_lora_bw_t bw_of(uint32_t hz)
{
    switch (hz) {
    case 500000:
        return SX126X_LORA_BW_500;
    case 250000:
        return SX126X_LORA_BW_250;
    case 125000:
        return SX126X_LORA_BW_125;
    case 62500:
        return SX126X_LORA_BW_062;
    case 41700:
        return SX126X_LORA_BW_041;
    case 31250:
        return SX126X_LORA_BW_031;
    default:
        return SX126X_LORA_BW_125;
    }
}
#endif

static uint8_t sf_of(uint8_t sf)
{
    if (sf < 5) {
        sf = 5;
    }
    if (sf > 12) {
        sf = 12;
    }
    return sf; /* both chips use the number itself */
}

#if BOARD_IS_BASE
static sx126x_lora_cr_t cr_of(uint8_t cr)
{
    switch (cr) {
    case 5:
        return SX126X_LORA_CR_4_5;
    case 6:
        return SX126X_LORA_CR_4_6;
    case 7:
        return SX126X_LORA_CR_4_7;
    case 8:
        return SX126X_LORA_CR_4_8;
    default:
        return SX126X_LORA_CR_4_5;
    }
}
#endif

/* Low data-rate optimisation. Mandatory when a symbol lasts longer than 16 ms,
 * which is SF11 and SF12 at 125 kHz -- and at 62.5 kHz, which is SFNarrow's
 * bandwidth, it starts biting a factor of two earlier. Getting this wrong does
 * not fail loudly: the link simply does not decode. */
static uint8_t ldro_of(uint8_t sf, uint32_t bw_hz)
{
    const uint32_t symbol_us = ((1u << sf) * 1000000u) / (bw_hz ? bw_hz : 125000u);
    return symbol_us > 16000u ? 1u : 0u;
}

/* --- The LR2021 backend ---------------------------------------------------
 *
 * THE SAME BOARD, A DIFFERENT MODULE. The TFT + LR2021 SKU (H753-01-B) is the
 * V1.0 main board with an LR2021 module on the SX1262's footprint: same SPI,
 * CS and BUSY, reset and DIO through the XL9535, and the same SKY13453 antenna
 * switch -- LILYGO's own firmware (lilygobox-espidf, hal/device/t_display_p4/
 * v1/radio.cpp) drives the LR2021 through SetSky13453RfSwitch() exactly as it
 * drives the SX1262. The driver's InitLr2021() owns what is board-specific:
 * the 3.3 V TCXO, the RF-switch DIOs (6/7 for 2.4 GHz, 8 for sub-GHz, 10 for
 * both 2.4 GHz directions) and DIO11 as the interrupt line.
 * V2 uses the same Lr20xx wrapper, RF-switch setup and LF PA tables. Its own
 * InitLr2021() handles its different reset, power, CS and interrupt pins; it
 * does not expose V1's SKY13453 internal/external antenna selector.
 *
 * Everything below mirrors that reference rather than our own reading of the
 * datasheet: its PA tables, receive boost 7, single-packet receive re-armed
 * after every event with the RX FIFO cleared, and TX by FIFO + SetTx. The
 * LR2021 shares one RF interface across sub-GHz and 2.4 GHz. Its HF PA and RX
 * path are used above 2.4 GHz; board power is capped at 5 dBm there. */
static lr20xx_radio_lora_bw_t lr_bw_of(uint32_t hz)
{
    switch (hz) {
    case 812500:
        return LR20XX_RADIO_LORA_BW_812;
    case 406250:
        return LR20XX_RADIO_LORA_BW_406;
    case 500000:
        return LR20XX_RADIO_LORA_BW_500;
    case 250000:
        return LR20XX_RADIO_LORA_BW_250;
    case 125000:
        return LR20XX_RADIO_LORA_BW_125;
    case 62500:
        return LR20XX_RADIO_LORA_BW_62;
    case 41700:
        return LR20XX_RADIO_LORA_BW_41;
    case 31250:
        return LR20XX_RADIO_LORA_BW_31;
    default:
        return LR20XX_RADIO_LORA_BW_125;
    }
}

static bool lr_bw_supported(const board_lora_cfg_t *cfg)
{
    if (!cfg) {
        return false;
    }
    if (cfg->freq_hz >= 2400000000u) {
        return cfg->bandwidth_hz == 406250u || cfg->bandwidth_hz == 812500u;
    }
    switch (cfg->bandwidth_hz) {
    case 31250:
    case 41700:
    case 62500:
    case 125000:
    case 250000:
    case 500000:
        return true;
    default:
        return false;
    }
}

static lr20xx_radio_lora_cr_t lr_cr_of(uint8_t cr)
{
    /* The short-interleaver codes are the SX126x's 4/5..4/8 on air. The LR20xx
     * also offers long-interleaved ones, which no Meshtastic peer decodes. */
    switch (cr) {
    case 5:
        return LR20XX_RADIO_LORA_CR_4_5;
    case 6:
        return LR20XX_RADIO_LORA_CR_4_6;
    case 7:
        return LR20XX_RADIO_LORA_CR_4_7;
    case 8:
        return LR20XX_RADIO_LORA_CR_4_8;
    default:
        return LR20XX_RADIO_LORA_CR_4_5;
    }
}

static lr20xx_radio_lora_mod_params_t lr_mod_of(const board_lora_cfg_t *cfg)
{
    lr20xx_radio_lora_mod_params_t mod = {};
    mod.sf = (lr20xx_radio_lora_sf_t)sf_of(cfg->spread_factor); /* same numbering */
    mod.bw = lr_bw_of(cfg->bandwidth_hz);
    mod.cr = lr_cr_of(cfg->coding_rate);
    /* The LR20xx's name for low data-rate optimisation. Same rule as the
     * SX1262's LDRO, so the two chips agree with each other and with a peer. */
    mod.ppm =
        ldro_of(cfg->spread_factor, cfg->bandwidth_hz) ? LR20XX_RADIO_LORA_PPM_1_4 : LR20XX_RADIO_LORA_NO_PPM;
    return mod;
}

static lr20xx_radio_lora_pkt_params_t lr_pkt_of(const board_lora_cfg_t *cfg, uint8_t len)
{
    lr20xx_radio_lora_pkt_params_t pkt = {};
    pkt.preamble_len_in_symb = cfg->preamble_len;
    pkt.pkt_mode = LR20XX_RADIO_LORA_PKT_EXPLICIT;
    pkt.pld_len_in_bytes = len;
    pkt.crc = LR20XX_RADIO_LORA_CRC_ENABLED;
    pkt.iq = LR20XX_RADIO_LORA_IQ_STANDARD;
    return pkt;
}

/* LILYGO's LF PA table for this module, verbatim from the reference above
 * (kLr2021Pa915MhzTable / kLr2021Pa490MhzTable): entry [top - dBm] is the
 * half-dBm power word, PA duty cycle and slice count that reach that output.
 * The numbers are theirs, measured on their hardware; nothing here derives
 * them. Outside 10..top dBm the reference sends the plain power word with the
 * strongest entry's settings, and so does this. */
struct lr_pa_entry_t {
    int8_t half_power;
    uint8_t duty_cycle;
    uint8_t slices;
};
static const lr_pa_entry_t LR_PA_915[] = {
    {44, 7, 6},
    {42, 7, 7},
    {41, 6, 6},
    {39, 6, 6},
    {38, 5, 6},
    {36, 5, 6},
    {36, 4, 4},
    {33, 5, 4},
    {34, 4, 2},
    {31, 4, 3},
    {30, 5, 1},
    {32, 2, 2},
    {32, 2, 1},
};
static const lr_pa_entry_t LR_PA_490[] = {
    {40, 7, 7},
    {38, 7, 7},
    {36, 7, 6},
    {34, 7, 6},
    {32, 7, 6},
    {31, 7, 4},
    {31, 6, 4},
    {29, 7, 2},
    {30, 5, 3},
    {29, 5, 2},
    {31, 4, 2},
};
/* HF PA rows from lilygo_device_driver's pinned LR20xx reference table,
 * clipped at the V1 board's 5 dBm limit. Index zero is -17 dBm. */
static const lr_pa_entry_t LR_PA_HF_UP_TO_5[] = {
    {-39, 29, 7},
    {-39, 16, 7},
    {-35, 19, 7},
    {-32, 19, 7},
    {-29, 19, 7},
    {-27, 16, 7},
    {-24, 17, 7},
    {-22, 16, 7},
    {-19, 18, 7},
    {-17, 16, 7},
    {-14, 21, 7},
    {-12, 18, 7},
    {-7, 30, 7},
    {-8, 16, 7},
    {-5, 24, 7},
    {-2, 27, 7},
    {1, 29, 7},
    {4, 30, 7},
    {6, 30, 7},
    {7, 28, 7},
    {8, 25, 7},
    {10, 25, 7},
    {15, 31, 7},
};
static_assert(sizeof LR_PA_HF_UP_TO_5 / sizeof LR_PA_HF_UP_TO_5[0] == 23, "-17..5 dBm");
static_assert(sizeof LR_PA_915 / sizeof LR_PA_915[0] == 13, "22..10 dBm");
static_assert(sizeof LR_PA_490 / sizeof LR_PA_490[0] == 11, "20..10 dBm");

static void lr_power_of(const board_lora_cfg_t *cfg, lr20xx_radio_common_pa_cfg_t *pa, int8_t *half_dbm)
{
    if (cfg->freq_hz >= 2400000000u) {
        int8_t dbm = cfg->tx_power_dbm;
        if (dbm > 5) {
            dbm = 5;
        }
        if (dbm < -17) {
            dbm = -17;
        }
        const lr_pa_entry_t &e = LR_PA_HF_UP_TO_5[dbm + 17];
        pa->pa_sel = LR20XX_RADIO_COMMON_PA_SEL_HF;
        pa->pa_lf_mode = LR20XX_RADIO_COMMON_PA_LF_MODE_FSM;
        pa->pa_lf_duty_cycle = 6;
        pa->pa_lf_slices = e.slices;
        pa->pa_hf_duty_cycle = e.duty_cycle;
        *half_dbm = e.half_power;
        return;
    }
    const bool low_band = cfg->freq_hz < 700000000u;
    const int8_t top = low_band ? 20 : 22;
    int8_t dbm = cfg->tx_power_dbm;
    if (dbm > top) {
        dbm = top; /* the PA is the ceiling, not the request */
    }
    if (dbm < -9) {
        dbm = -9;
    }
    const int8_t idx = (int8_t)(top - (dbm < 10 ? 10 : dbm));
    const lr_pa_entry_t &e = low_band ? LR_PA_490[idx] : LR_PA_915[idx];
    pa->pa_sel = LR20XX_RADIO_COMMON_PA_SEL_LF;
    pa->pa_lf_mode = LR20XX_RADIO_COMMON_PA_LF_MODE_FSM;
    pa->pa_lf_duty_cycle = e.duty_cycle;
    pa->pa_lf_slices = e.slices;
    pa->pa_hf_duty_cycle = 16; /* "unused" per the driver's own comment */
    *half_dbm = dbm < 10 ? (int8_t)(dbm * 2) : e.half_power;
}

static constexpr lr20xx_system_irq_mask_t LR_IRQS =
    (lr20xx_system_irq_mask_t)(LR20XX_SYSTEM_IRQ_TX_DONE | LR20XX_SYSTEM_IRQ_RX_DONE |
                               LR20XX_SYSTEM_IRQ_TIMEOUT | LR20XX_SYSTEM_IRQ_CRC_ERROR |
                               LR20XX_SYSTEM_IRQ_LEN_ERROR | LR20XX_SYSTEM_IRQ_LORA_HEADER_ERROR);

/* SINGLE-PACKET RECEIVE, RE-ARMED BY US. After a packet the chip falls back to
 * standby, so every handled event ends here: empty the FIFO (a leftover would
 * be read as the next packet's head), accept any length, listen again. */
static bool lr_start_receive(usp_cpp_bus_driver::Lr20xx &r)
{
    const lr20xx_radio_lora_pkt_params_t pkt = lr_pkt_of(&s_lora_cfg, 255);
    return r.Invoke(lr20xx_radio_fifo_clear_rx) == LR20XX_STATUS_OK &&
           r.Invoke(lr20xx_radio_lora_set_packet_params, &pkt) == LR20XX_STATUS_OK && r.StartReceive(0);
}

/* The pending IRQs without clearing them, from the status command every LR20xx
 * command returns anyway -- one SPI transaction, and with it the chip mode the
 * receive watchdog needs. */
static bool lr_status(
    usp_cpp_bus_driver::Lr20xx &r, lr20xx_system_irq_mask_t &irq, lr20xx_system_chip_modes_t &mode)
{
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    irq = LR20XX_SYSTEM_IRQ_NONE;
    if (r.Invoke(lr20xx_system_get_status, &s1, &s2, &irq) != LR20XX_STATUS_OK) {
        return false;
    }
    mode = s2.chip_mode;
    return true;
}

extern "C" board_lora_kind_t board_lora_kind(void)
{
    return s_lora_kind;
}

extern "C" bool board_lora_supports_region(uint8_t region_code)
{
    if (s_lora_kind == BOARD_LORA_NONE) {
        return false;
    }
    if (region_code == 13) { /* LORA_24 */
        /* EITHER ANTENNA ON V1. LILYGO (T-Display-P4 issue #33): the LR2021's
         * one RF port feeds the same internal/MMCX switch for sub-GHz and
         * 2.4 GHz, and the limit that protects the chip is 5 dBm at 2.4 GHz,
         * which lr_power_of() applies by frequency whatever the antenna. The
         * internal antenna is the one fitted for the SKU's sub-GHz band, so it
         * may be badly matched there -- a range question, not a safety one.
         * V2 and the AIR route the 2.4 GHz side through the driver's HF
         * RF-switch DIOs. */
        return s_lora_kind == BOARD_LORA_LR2021;
    }
    if (region_code == 2) { /* EU_433 */
        return s_lora_kind == BOARD_LORA_SX1262 || s_lora_kind == BOARD_LORA_LR2021;
    }
    if (region_code == 29) { /* EU_866 */
        return s_lora_kind == BOARD_LORA_SX1262 || s_lora_kind == BOARD_LORA_LR2021;
    }
    if (region_code == 3 || region_code == 32) { /* EU_868 / EU_N_868 */
        return s_lora_kind == BOARD_LORA_SX1262 || s_lora_kind == BOARD_LORA_LR2021;
    }
    return false;
}

extern "C" bool board_lora_prepare_region(uint8_t region_code)
{
    return board_lora_start() != BOARD_LORA_NONE && board_lora_supports_region(region_code);
}

extern "C" bool board_lora_supports_frequency(uint32_t freq_hz, uint32_t bandwidth_hz)
{
    if (!freq_hz || !bandwidth_hz || s_lora_kind == BOARD_LORA_NONE) {
        return false;
    }
    if (freq_hz >= 2400000000u) {
        const uint64_t low = (uint64_t)freq_hz - bandwidth_hz / 2u;
        const uint64_t high = (uint64_t)freq_hz + (bandwidth_hz - bandwidth_hz / 2u);
        return s_lora_kind == BOARD_LORA_LR2021 && low >= 2400000000u && high <= 2483500000u;
    }
    if (freq_hz >= 430000000u && freq_hz <= 440000000u) {
        return s_lora_kind == BOARD_LORA_LR2021 || s_lora_kind == BOARD_LORA_SX1262;
    }
    if (freq_hz >= 863000000u && freq_hz <= 870000000u) {
        return s_lora_kind == BOARD_LORA_LR2021 || s_lora_kind == BOARD_LORA_SX1262;
    }
    return false;
}

extern "C" bool board_lora_supports_bandwidth(uint32_t freq_hz, uint32_t bandwidth_hz)
{
    if (!freq_hz || !bandwidth_hz || s_lora_kind == BOARD_LORA_NONE) {
        return false;
    }
    if (freq_hz >= 2400000000u) {
        return s_lora_kind == BOARD_LORA_LR2021 && (bandwidth_hz == 406250u || bandwidth_hz == 812500u);
    }
    if (s_lora_kind == BOARD_LORA_LR2021) {
        return bandwidth_hz == 31250u || bandwidth_hz == 41700u || bandwidth_hz == 62500u ||
               bandwidth_hz == 125000u || bandwidth_hz == 250000u || bandwidth_hz == 500000u;
    }
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        return bandwidth_hz == 31250u || bandwidth_hz == 41700u || bandwidth_hz == 62500u ||
               bandwidth_hz == 125000u || bandwidth_hz == 250000u || bandwidth_hz == 500000u;
    }
#endif
    return false;
}

extern "C" board_lora_kind_t board_lora_start(void)
{
    lora_lock();
    if (s_lora_kind != BOARD_LORA_NONE) {
        const board_lora_kind_t kind = s_lora_kind;
        lora_unlock();
        return kind;
    }

    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    /* ASK, DO NOT ASSUME. InitRadio() probes the SX1262 first and the LR2021
     * second on the same pins, and radio_type() is its answer to "what is
     * actually fitted" -- a question the schematic leaves open. */
    using RadioType = lilygo_device_driver::t_display_p4::device::RadioType;
    d.InitRadio();
    if (d.IsRadioReady() && d.radio_type() == RadioType::kSx1262) {
        s_lora_kind = BOARD_LORA_SX1262;
    } else if (d.IsRadioReady() && d.radio_type() == RadioType::kLr2021 && d.chip().lr2021) {
        /* The TFT + LR2021 SKU -- see "The LR2021 backend" above. */
        s_lora_kind = BOARD_LORA_LR2021;
    } else {
        s_lora_kind = BOARD_LORA_NONE;
    }
#else
    s_lora_kind =
        d.InitLr2021() && d.IsLr2021Ready() && d.chip().lr2021 ? BOARD_LORA_LR2021 : BOARD_LORA_NONE;
#endif
    /* Every board driver leaves a newly initialized radio asleep. */
    s_lora_asleep = true;
    ESP_LOGI(TAG, "LoRa: %s",
        s_lora_kind == BOARD_LORA_SX1262   ? "SX1262"
        : s_lora_kind == BOARD_LORA_LR2021 ? "LR2021"
                                           : "none");
    const board_lora_kind_t kind = s_lora_kind;
    lora_unlock();
    return kind;
}

extern "C" void board_lora_stop(void)
{
    const bool bus = lora_lock_unless_lent();
    /* Whichever chip came up: for the SX1262 this is its SetSleep(), for the
     * LR2021 its SetSleep() with RAM retention. */
    if (s_lora_kind != BOARD_LORA_NONE && bus) {
        lora_mode_locked(true);
    }
    s_lora_asleep = true;
    s_lora_tx_active = false;
    s_lora_cad_active = false;
    s_lora_rx_hold_until_us = 0;
    s_lora_cfg_valid = false;
    if (bus) {
        lora_unlock();
    } else {
        lora_state_unlock();
    }
}

static bool lora_configure_locked(const board_lora_cfg_t *cfg);

extern "C" bool board_lora_configure(const board_lora_cfg_t *cfg)
{
    if (!cfg || s_lora_kind == BOARD_LORA_NONE ||
        !board_lora_supports_frequency(cfg->freq_hz, cfg->bandwidth_hz)) {
        return false;
    }
    if (!lora_lock_unless_lent()) {
        /* Whoever borrowed the radio configures with this when it gives it
         * back. */
        s_lora_cfg = *cfg;
        s_lora_cfg_valid = true;
        s_lora_asleep = false;
        lora_state_unlock();
        return true;
    }
    const bool ok = lora_configure_locked(cfg);
    lora_unlock();
    return ok;
}

static bool lr_configure_locked(const board_lora_cfg_t *cfg)
{
    auto &d = Driver::GetInstance();
    /* Standby first, which is also how a sleeping LR2021 wakes: the driver's
     * InitLr2021() ends asleep, like InitSx1262(). */
    if (!lr_bw_supported(cfg) || !board_lora_supports_frequency(cfg->freq_hz, cfg->bandwidth_hz) ||
        !d.chip().lr2021 || !lora_mode_locked(false)) {
        return false;
    }
    auto &r = *d.chip().lr2021;

    usp_cpp_bus_driver::Lr20xx::LoraConfig lc;
    lc.frequency_hz = cfg->freq_hz;
    lc.modulation = lr_mod_of(cfg);
    lc.packet = lr_pkt_of(cfg, 255);
    /* One byte on this chip too, and the same byte: 0x2B is Meshtastic's. */
    lc.sync_word = cfg->sync_word;
    lc.rx_path =
        cfg->freq_hz >= 2400000000u ? LR20XX_RADIO_COMMON_RX_PATH_HF : LR20XX_RADIO_COMMON_RX_PATH_LF;
    lc.rx_boost_mode = cfg->boosted_rx ? LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_7
                                       : LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_NONE;
    lr_power_of(cfg, &lc.pa, &lc.output_power_half_dbm);
    lc.ramp_time = LR20XX_RADIO_COMMON_RAMP_48_US;
    /* No image-calibration band to choose, unlike the SX1262: Configure()
     * calibrates the front end at the carrier itself whenever it moves. */

    if (!r.Configure(lc) ||
        r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK) != LR20XX_STATUS_OK ||
        r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR_IRQS) != LR20XX_STATUS_OK) {
        ESP_LOGE(TAG, "LoRa (LR2021): configure failed (%lu Hz, BW %lu, SF%u, CR4/%u)",
            (unsigned long)cfg->freq_hz, (unsigned long)cfg->bandwidth_hz, cfg->spread_factor,
            cfg->coding_rate);
        return false;
    }
    s_lora_cfg = *cfg;
    s_lora_cfg_valid = true;
    s_lora_asleep = false;
    return lr_start_receive(r);
}

#if BOARD_IS_BASE
/* Activity flags must latch without raising DIO1 mid-frame. The driver's
 * generic StartReceive enables only terminal IRQs, which cannot guard CAD. */
static bool sx_start_receive_locked(usp_cpp_bus_driver::Sx126x &r)
{
    const sx126x_pkt_params_lora_t packet = {
        s_lora_cfg.preamble_len, SX126X_LORA_PKT_EXPLICIT, 255, true, false};
    const sx126x_irq_mask_t terminal =
        SX126X_IRQ_RX_DONE | SX126X_IRQ_TIMEOUT | SX126X_IRQ_CRC_ERROR | SX126X_IRQ_HEADER_ERROR;
    const sx126x_irq_mask_t status = terminal | SX126X_IRQ_PREAMBLE_DETECTED | SX126X_IRQ_HEADER_VALID;
    return sx126x_set_standby(r.context(), SX126X_STANDBY_CFG_RC) == SX126X_STATUS_OK &&
           sx126x_set_lora_pkt_params(r.context(), &packet) == SX126X_STATUS_OK &&
           sx126x_cfg_rx_boosted(r.context(), s_lora_cfg.boosted_rx) == SX126X_STATUS_OK &&
           sx126x_set_dio_irq_params(r.context(), status, terminal, 0, 0) == SX126X_STATUS_OK &&
           r.ClearIrqStatus(SX126X_IRQ_ALL) &&
           sx126x_set_rx_with_timeout_in_rtc_step(r.context(), SX126X_RX_CONTINUOUS) == SX126X_STATUS_OK;
}
#endif

static bool lora_configure_locked(const board_lora_cfg_t *cfg)
{
    /* Reconfiguring restarts receive, which ends any transmit in flight. */
    s_lora_tx_active = false;
    s_lora_cad_active = false;
    s_lora_rx_hold_until_us = 0;
    if (s_lora_kind == BOARD_LORA_LR2021) {
        return lr_configure_locked(cfg);
    }
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().sx1262) {
        return false;
    }
    auto &r = *d.chip().sx1262;

    /* InitSx1262() ends by putting the chip to sleep -- the same pattern the
     * GPS and the IMU follow -- so the first thing any use of it must do is
     * wake it. Missing this is a radio that answers every command with nothing.
     * Standby through the driver is the SX1262's Wakeup(), and the same call
     * the LR2021 path makes. */
    d.SetRadioOperatingMode(Driver::RadioOperatingMode::kStandby);

    usp_cpp_bus_driver::Sx126x::LoraConfig lc;
    lc.frequency_hz = cfg->freq_hz;
    lc.spreading_factor = (sx126x_lora_sf_t)sf_of(cfg->spread_factor);
    lc.bandwidth = bw_of(cfg->bandwidth_hz);
    lc.coding_rate = cr_of(cfg->coding_rate);
    lc.preamble_length = cfg->preamble_len;
    lc.sync_word = cfg->sync_word;
    lc.rx_boosted = cfg->boosted_rx;
    /* The PA is the ceiling, not the request. See board_lora_max_power_dbm. */
    lc.output_power_dbm = cfg->tx_power_dbm > board_lora_max_power_dbm_for_frequency(cfg->freq_hz)
                              ? board_lora_max_power_dbm_for_frequency(cfg->freq_hz)
                              : cfg->tx_power_dbm;
    /* Calibrate the image-reject filters for the carrier's RF band. */
    if (cfg->freq_hz >= 430000000u && cfg->freq_hz < 500000000u) {
        lc.image_calibration_min_mhz = 430;
        lc.image_calibration_max_mhz = 440;
    } else if (cfg->freq_hz >= 863000000u && cfg->freq_hz <= 870000000u) {
        lc.image_calibration_min_mhz = 863;
        lc.image_calibration_max_mhz = 870;
    } else {
        ESP_LOGE(TAG, "LoRa (SX1262): unsupported module band at %lu Hz", (unsigned long)cfg->freq_hz);
        return false;
    }

    if (!r.Configure(lc)) {
        ESP_LOGE(TAG, "LoRa: configure failed (%lu Hz, BW %lu, SF%u, CR4/%u)", (unsigned long)cfg->freq_hz,
            (unsigned long)cfg->bandwidth_hz, cfg->spread_factor, cfg->coding_rate);
        return false;
    }
    s_lora_cfg = *cfg;
    s_lora_cfg_valid = true;

    /* Straight back to listening: everything this radio is for starts with
     * hearing somebody else. Configuring is also how a sleeping radio wakes. */
    s_lora_asleep = false;
    return sx_start_receive_locked(r);
#else
    return false;
#endif
}

static size_t lora_receive_locked(uint8_t *buf, size_t cap, board_lora_rx_info_t *info);

static uint32_t s_lora_rearms;
static int64_t s_lora_mode_checked_us;

#if BOARD_IS_BASE
/* THE RECEIVER MUST STILL BE LISTENING, AND NOTHING ELSE WOULD NOTICE.
 *
 * Measured on V1: in a 95-minute soak the radio heard ~9 packets a
 * minute, then nothing for 27 minutes, and started hearing again right after
 * our own next transmit -- the one thing that re-arms RX. Continuous RX never
 * leaves receive on its own, so a radio found anywhere else was put there by a
 * lost command or a chip fault. Once a second, when nothing is pending, ask the
 * chip its mode; if it is not receiving, re-arm it and say so, because the
 * count is the evidence for which of the two it was. */
static void lora_rx_watchdog_locked(usp_cpp_bus_driver::Sx126x &r)
{
    const int64_t now = esp_timer_get_time();
    if (now - s_lora_mode_checked_us < 1000000) {
        return;
    }
    s_lora_mode_checked_us = now;
    sx126x_chip_status_t st = {};
    if (!r.GetChipStatus(st) || st.chip_mode == SX126X_CHIP_MODE_RX) {
        return;
    }
    s_lora_rearms++;
    const bool ok = sx_start_receive_locked(r);
    ESP_LOGW(TAG, "LoRa: radio found in mode %d, not receiving; re-armed (%s, %lu so far)", (int)st.chip_mode,
        ok ? "ok" : "failed", (unsigned long)s_lora_rearms);
}
#endif

/* The same watchdog, the LR2021's way. Single-packet receive means the chip
 * legitimately leaves RX after every packet -- but only with RX_DONE pending,
 * and the caller has just seen no IRQ in the same status read that gave this
 * mode. So out of RX with nothing pending is the same lost-command case. */
static void lr_rx_watchdog_locked(usp_cpp_bus_driver::Lr20xx &r, lr20xx_system_chip_modes_t mode)
{
    const int64_t now = esp_timer_get_time();
    if (now - s_lora_mode_checked_us < 1000000) {
        return;
    }
    s_lora_mode_checked_us = now;
    if (mode == LR20XX_SYSTEM_CHIP_MODE_RX) {
        return;
    }
    s_lora_rearms++;
    const bool ok = lr_start_receive(r);
    ESP_LOGW(TAG, "LoRa (LR2021): radio found in mode %d, not receiving; re-armed (%s, %lu so far)",
        (int)mode, ok ? "ok" : "failed", (unsigned long)s_lora_rearms);
}

/* GetLoraPacketStatus answers 10 bytes, not the 6 the driver reads: byte 9 is
 * the AGC step the ROM latched during the packet (lr2021-re, docs/agc-gain.md).
 * Measured on V1: 72 packets at -104..-108 dBm read G13 and 4 from a node a
 * few metres away at -16/-26 dBm read G1, while the live step (0xF30154
 * [23:20]) read G13 each time. Asked again after the driver's read, which
 * leaves the status latched; 0 when the answer is not a step. */
static uint8_t lr_agc_step_locked(usp_cpp_bus_driver::Lr20xx &r)
{
    const uint8_t cmd[2] = {0x02, 0x2A};
    uint8_t st[10] = {0};
    if (lr20xx_hal_read(r.context(), cmd, sizeof cmd, st, sizeof st) != LR20XX_HAL_STATUS_OK) {
        return 0;
    }
    return st[9] >= 1 && st[9] <= 13 ? st[9] : 0;
}

static size_t lr_receive_locked(uint8_t *buf, size_t cap, board_lora_rx_info_t *info)
{
    auto &d = Driver::GetInstance();
    if (!d.chip().lr2021 || s_lora_asleep || !s_lora_cfg_valid) {
        return 0;
    }
    auto &r = *d.chip().lr2021;

    lr20xx_system_irq_mask_t irq = LR20XX_SYSTEM_IRQ_NONE;
    lr20xx_system_chip_modes_t mode = LR20XX_SYSTEM_CHIP_MODE_RX;
    if (!lr_status(r, irq, mode)) {
        return 0;
    }
    irq = (lr20xx_system_irq_mask_t)(irq & LR_IRQS);
    if (irq == LR20XX_SYSTEM_IRQ_NONE) {
        lr_rx_watchdog_locked(r, mode);
        return 0;
    }

    s_lora_rx_hold_until_us = 0;
    const bool failed = irq & (LR20XX_SYSTEM_IRQ_CRC_ERROR | LR20XX_SYSTEM_IRQ_LEN_ERROR |
                                  LR20XX_SYSTEM_IRQ_LORA_HEADER_ERROR);
    size_t out = 0;
    lr20xx_radio_lora_packet_status_t ps = {};
    const bool have_status = (irq & LR20XX_SYSTEM_IRQ_RX_DONE) &&
                             r.Invoke(lr20xx_radio_lora_get_packet_status, &ps) == LR20XX_STATUS_OK;
    if (have_status && !failed) {
        const size_t n = ps.packet_length_bytes;
        if (n > 0 && n <= cap && r.ReadBuffer(buf, n)) {
            out = n;
            if (info) {
                info->activity_len = (uint8_t)n;
                /* Whole dBm minus a count of half dB, per the type's comments;
                 * rounded to the integer the field is, SNR kept in quarters. */
                info->rssi_dbm = (ps.rssi_pkt_in_dbm * 2 - ps.rssi_pkt_half_dbm_count) / 2;
                info->signal_rssi_dbm =
                    (ps.rssi_signal_pkt_in_dbm * 2 - ps.rssi_signal_pkt_half_dbm_count) / 2;
                info->snr_db = (float)ps.snr_pkt_raw / 4.0f;
                info->agc_step = lr_agc_step_locked(r);
            }
        }
    } else if (info && (failed || (irq & LR20XX_SYSTEM_IRQ_RX_DONE))) {
        /* Heard, but the modem rejected it: occupancy only, never to the
         * protocol. A header error leaves no length, so count the preamble. */
        info->activity_len = (have_status && ps.packet_length_bytes) ? ps.packet_length_bytes : 1;
    }
    /* Cleared whatever happened, then listening again: in single-packet mode
     * the chip has already dropped out of RX. */
    r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK);
    if (!lr_start_receive(r)) {
        ESP_LOGW(TAG, "LoRa (LR2021): receive re-arm failed");
    }
    return out;
}

static size_t lora_receive_locked(uint8_t *buf, size_t cap, board_lora_rx_info_t *info)
{
    if (s_lora_kind == BOARD_LORA_LR2021) {
        return lr_receive_locked(buf, cap, info);
    }
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().sx1262 || s_lora_asleep) {
        return 0;
    }
    auto &r = *d.chip().sx1262;

    sx126x_irq_mask_t irq = 0;
    if (!r.GetIrqStatus(irq)) {
        return 0;
    }
    if (irq == 0) {
        if (s_lora_cfg_valid) {
            lora_rx_watchdog_locked(r);
        }
        return 0;
    }

    if (!(irq & (SX126X_IRQ_RX_DONE | SX126X_IRQ_CRC_ERROR | SX126X_IRQ_HEADER_ERROR | SX126X_IRQ_TIMEOUT))) {
        return 0;
    }
    s_lora_rx_hold_until_us = 0;
    size_t out = 0;
    if (irq & SX126X_IRQ_RX_DONE) {
        /* A CRC error still raises RX_DONE on this part, and the payload behind
         * it is corrupt. Dropping it here rather than upstream keeps the router
         * from ever seeing a packet the radio already knows is broken. */
        if (irq & (SX126X_IRQ_CRC_ERROR | SX126X_IRQ_HEADER_ERROR)) {
            uint8_t n = 0;
            if (info) {
                /* Read its length for channel occupancy; the bytes are never
                 * passed to the protocol because the modem rejected them. */
                if (r.ReadPacket(buf, cap, n)) {
                    info->activity_len = n;
                } else {
                    info->activity_len = 1; /* at least a preamble */
                }
            }
        } else {
            uint8_t n = 0;
            usp_cpp_bus_driver::Sx126x::PacketMetrics m;
            if (r.ReadPacket(buf, cap, n, &m) && n > 0) {
                out = n;
                if (info) {
                    info->activity_len = n;
                    /* QUARTERS: the driver reports these unrounded, which is
                     * what the part actually reports. The two integers round here
                     * because that is what the field is; the SNR is a float and
                     * keeps the quarter dB, which is the one that matters at
                     * the edge of a link. */
                    info->rssi_dbm = m.rssi_quarter_dbm / 4;
                    info->snr_db = (float)m.snr_quarter_db / 4.0f;
                    info->signal_rssi_dbm = m.signal_rssi_quarter_dbm / 4;
                }
            }
        }
    } else if (info && (irq & (SX126X_IRQ_CRC_ERROR | SX126X_IRQ_HEADER_ERROR))) {
        info->activity_len = 1; /* header failure: preamble heard, no payload length */
    }
    /* Cleared whatever happened, including the errors: an uncleared IRQ is
     * reported again on the next poll for ever. RX is continuous, so the radio
     * is still listening and does not need re-arming. */
    r.ClearIrqStatus(SX126X_IRQ_ALL);
    return out;
#else
    return 0;
#endif
}

extern "C" uint32_t board_lora_rx_rearms(void)
{
    return s_lora_rearms;
}

/* --- Transmit, split in two ------------------------------------------------
 *
 * Starting a transmit and finishing it are separate calls. Polling the chip
 * for the whole airtime would hold the LoRa mutex AND the shared SPI bus -- a
 * second at SF7 with a long frame, seconds at SF12 -- with the CC1101, nRF24
 * and NFC waiting behind it. So the caller starts it, lets go of everything, and board_lora_service() reports the
 * end when the radio raises TX_DONE or TIMEOUT, or when the deadline passes
 * without either (a lost interrupt or a hung chip, recovered the same way).
 *
 * WHY THE WAIT MATTERS AT ALL is the SX1262 lesson kept below: StartTransmit()
 * returns at once, and anything that re-arms receive before TX_DONE knocks the
 * chip out of transmit. So while s_lora_tx_active is set, nothing here re-arms
 * receive, and the receive watchdog stands down. */

/* Back to receiving after a transmit, whatever its outcome. A radio left in
 * standby after a failed transmit is a node that silently stops hearing. */
static void lora_tx_finish_locked(bool sent)
{
    auto &d = Driver::GetInstance();
    (void)d;
    s_lora_tx_active = false;
    s_lora_cad_active = false;
    s_lora_rx_hold_until_us = 0;
    if (s_lora_kind == BOARD_LORA_LR2021) {
        auto &r = *d.chip().lr2021;
        r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK);
        /* A transmit that never finished leaves the chip in TX; standby first
         * so the receive below is accepted. */
        if (!sent) {
            r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_RC);
        }
        lr_start_receive(r);
        return;
    }
#if BOARD_IS_BASE
    auto &r = *d.chip().sx1262;
    r.ClearIrqStatus(SX126X_IRQ_ALL);
    sx_start_receive_locked(r); /* begins with a standby of its own */
#endif
    (void)sent;
}

static bool lora_tx_start_locked(const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    auto &d = Driver::GetInstance();
    (void)d;
    if (!s_lora_cfg_valid || s_lora_asleep || len > 255) {
        return false;
    }
    bool started = false;
    if (s_lora_kind == BOARD_LORA_LR2021) {
        if (!d.chip().lr2021) {
            return false;
        }
        auto &r = *d.chip().lr2021;
        /* The packet parameters carry the length on this chip, so they are
         * rewritten per frame; lr_start_receive() puts 255 back afterwards. */
        const lr20xx_radio_lora_pkt_params_t pkt = lr_pkt_of(&s_lora_cfg, (uint8_t)len);
        started = r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK) == LR20XX_STATUS_OK &&
                  r.Invoke(lr20xx_radio_fifo_clear_tx) == LR20XX_STATUS_OK &&
                  r.Invoke(lr20xx_radio_lora_set_packet_params, &pkt) == LR20XX_STATUS_OK &&
                  r.WriteBuffer(buf, len) && r.StartTransmit(timeout_ms);
    }
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        if (!d.chip().sx1262) {
            return false;
        }
        /* Loads the buffer, routes TX_DONE | TIMEOUT to DIO1, enters TX. */
        started = d.chip().sx1262->StartTransmit(buf, len, timeout_ms);
    }
#endif
    if (!started) {
        lora_tx_finish_locked(false);
        return false;
    }
    s_lora_tx_active = true;
    /* The chip's own timeout plus a margin: past this, no event is coming. */
    s_lora_tx_deadline_us = esp_timer_get_time() + ((int64_t)timeout_ms + 500) * 1000;
    return true;
}

/* TX_DONE, TIMEOUT or still going, from one status read. */
static board_lora_tx_t lora_tx_check_locked(void)
{
    auto &d = Driver::GetInstance();
    (void)d;
    bool done = false;
    bool timeout = false;
    if (s_lora_kind == BOARD_LORA_LR2021) {
        lr20xx_system_irq_mask_t irq = LR20XX_SYSTEM_IRQ_NONE;
        lr20xx_system_chip_modes_t mode;
        if (lr_status(*d.chip().lr2021, irq, mode)) {
            done = irq & LR20XX_SYSTEM_IRQ_TX_DONE;
            timeout = irq & LR20XX_SYSTEM_IRQ_TIMEOUT;
        }
    }
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        sx126x_irq_mask_t irq = 0;
        if (d.chip().sx1262->GetIrqStatus(irq)) {
            done = irq & SX126X_IRQ_TX_DONE;
            timeout = irq & SX126X_IRQ_TIMEOUT;
        }
    }
#endif
    if (done || timeout) {
        lora_tx_finish_locked(done);
        return done ? BOARD_LORA_TX_DONE : BOARD_LORA_TX_FAILED;
    }
    return BOARD_LORA_TX_PENDING;
}

extern "C" bool board_lora_tx_start(const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    if (!buf || len == 0 || s_lora_kind == BOARD_LORA_NONE || s_lora_lent) {
        return false;
    }
    lora_lock();
    const bool ok = !s_lora_lent && !s_lora_tx_active && lora_tx_start_locked(buf, len, timeout_ms);
    lora_unlock();
    return ok;
}

/* CAD -> RX on detection, CAD -> TX only after a clear verdict. All commands
 * in one pass share the bus lock; no lock is held while the modem scans. */
/* The radio's pending interrupts, with the CAD and receive bits in its own encoding. */
typedef struct {
    uint32_t irq;
    uint32_t cad_done;
    uint32_t cad_detected;
    uint32_t rx_flags;
} lora_irqs_t;

static bool lora_irq_read(lora_irqs_t *q)
{
    auto &d = Driver::GetInstance();
    bool status_ok = false;
    if (s_lora_kind == BOARD_LORA_LR2021) {
        lr20xx_system_irq_mask_t bits = LR20XX_SYSTEM_IRQ_NONE;
        lr20xx_system_chip_modes_t mode;
        status_ok = lr_status(*d.chip().lr2021, bits, mode);
        q->irq = (uint32_t)bits;
        q->cad_done = LR20XX_SYSTEM_IRQ_CAD_DONE;
        q->cad_detected = LR20XX_SYSTEM_IRQ_CAD_DETECTED;
        q->rx_flags = LR20XX_SYSTEM_IRQ_PREAMBLE_DETECTED | LR20XX_SYSTEM_IRQ_SYNC_WORD_HEADER_VALID |
                      LR20XX_SYSTEM_IRQ_RX_DONE | LR20XX_SYSTEM_IRQ_CRC_ERROR |
                      LR20XX_SYSTEM_IRQ_LORA_HEADER_ERROR;
    }
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        sx126x_irq_mask_t bits = 0;
        status_ok = d.chip().sx1262->GetIrqStatus(bits);
        q->irq = bits;
        q->cad_done = SX126X_IRQ_CAD_DONE;
        q->cad_detected = SX126X_IRQ_CAD_DETECTED;
        q->rx_flags = SX126X_IRQ_PREAMBLE_DETECTED | SX126X_IRQ_HEADER_VALID | SX126X_IRQ_RX_DONE |
                      SX126X_IRQ_CRC_ERROR | SX126X_IRQ_HEADER_ERROR;
    }
#endif
    return status_ok;
}

/* A CAD is running: transmit on a clear verdict, yield to a detected carrier,
 * keep waiting until its deadline. A missing verdict is a fault, never
 * permission to transmit. */
static board_lora_access_t cad_verdict(const lora_irqs_t *q, int64_t now, uint32_t max_rx_ms,
    const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    if (q->irq & (q->cad_detected | q->rx_flags)) {
        /* Do not restart RX or clear its pending packet. The silicon
         * has already switched to RX without a blind gap. */
        auto &d = Driver::GetInstance();
        bool cleared = false;
        if (s_lora_kind == BOARD_LORA_LR2021) {
            cleared = d.chip().lr2021->Invoke(lr20xx_system_clear_irq_status,
                          (lr20xx_system_irq_mask_t)(q->cad_done | q->cad_detected)) == LR20XX_STATUS_OK;
        }
#if BOARD_IS_BASE
        if (s_lora_kind == BOARD_LORA_SX1262) {
            cleared = d.chip().sx1262->ClearIrqStatus((sx126x_irq_mask_t)(q->cad_done | q->cad_detected));
        }
#endif
        if (!cleared) {
            return BOARD_LORA_ACCESS_WAIT;
        }
        s_lora_cad_active = false;
        s_lora_rx_hold_until_us = now + (int64_t)max_rx_ms * 1000;
        return BOARD_LORA_ACCESS_BUSY;
    }
    if (q->irq & q->cad_done) {
        s_lora_cad_active = false;
        return lora_tx_start_locked(buf, len, timeout_ms) ? BOARD_LORA_ACCESS_STARTED
                                                          : BOARD_LORA_ACCESS_FAULT;
    }
    return now < s_lora_cad_deadline_us ? BOARD_LORA_ACCESS_WAIT : BOARD_LORA_ACCESS_FAULT;
}

/* Starts a channel-activity check that falls through to receive on a carrier. */
static bool cad_start(const lora_irqs_t *q, uint32_t max_rx_ms)
{
    auto &d = Driver::GetInstance();
    bool started = false;
    if (s_lora_kind == BOARD_LORA_LR2021) {
        auto &r = *d.chip().lr2021;
        static const uint8_t peak[] = {51, 51, 51, 54, 56, 60, 60, 64};
        const lr20xx_radio_lora_cad_params_t cad = {(uint8_t)(s_lora_cfg.freq_hz >= 2400000000u ? 8 : 4), 0,
            LR20XX_RADIO_LORA_CAD_EXIT_MODE_RX, max_rx_ms * 32u, peak[s_lora_cfg.spread_factor - 5]};
        started =
            r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_RC) == LR20XX_STATUS_OK &&
            r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK) == LR20XX_STATUS_OK &&
            r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11,
                (lr20xx_system_irq_mask_t)(LR_IRQS | q->cad_done | q->cad_detected)) == LR20XX_STATUS_OK &&
            r.Invoke(lr20xx_radio_lora_configure_cad_params, &cad) == LR20XX_STATUS_OK &&
            r.Invoke(lr20xx_radio_lora_set_cad) == LR20XX_STATUS_OK;
    }
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        auto &r = *d.chip().sx1262;
        /* Semtech/RadioLib four-symbol CAD default: detPeak = SF + 13,
         * detMin = 10. SX126x timeout ticks are 15.625 us. */
        const sx126x_cad_params_t cad = {
            SX126X_CAD_04_SYMB, (uint8_t)(s_lora_cfg.spread_factor + 13), 10, SX126X_CAD_RX, max_rx_ms * 64u};
        const sx126x_irq_mask_t irqs = SX126X_IRQ_CAD_DONE | SX126X_IRQ_CAD_DETECTED | SX126X_IRQ_RX_DONE |
                                       SX126X_IRQ_TIMEOUT | SX126X_IRQ_CRC_ERROR | SX126X_IRQ_HEADER_ERROR;
        started = sx126x_set_standby(r.context(), SX126X_STANDBY_CFG_RC) == SX126X_STATUS_OK &&
                  r.ClearIrqStatus(SX126X_IRQ_ALL) &&
                  sx126x_set_dio_irq_params(r.context(),
                      irqs | SX126X_IRQ_PREAMBLE_DETECTED | SX126X_IRQ_HEADER_VALID, irqs, 0,
                      0) == SX126X_STATUS_OK &&
                  sx126x_set_cad_params(r.context(), &cad) == SX126X_STATUS_OK &&
                  sx126x_set_cad(r.context()) == SX126X_STATUS_OK;
    }
#endif
    return started;
}

/* One step of listen-before-talk, under the radio lock. */
static board_lora_access_t lora_tx_access_locked(const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    if (s_lora_lent || s_lora_tx_active || s_lora_asleep || !s_lora_cfg_valid) {
        return BOARD_LORA_ACCESS_BUSY;
    }
    if (s_lora_cfg.spread_factor < 5 || s_lora_cfg.spread_factor > 12 || !s_lora_cfg.bandwidth_hz) {
        return BOARD_LORA_ACCESS_FAULT;
    }
    const int64_t now = esp_timer_get_time();
    const uint32_t max_rx_ms = board_lora_airtime_ms(&s_lora_cfg, 255) + 1000u;
    lora_irqs_t q = {};
    if (!lora_irq_read(&q)) {
        return BOARD_LORA_ACCESS_FAULT;
    }
    if (s_lora_cad_active) {
        return cad_verdict(&q, now, max_rx_ms, buf, len, timeout_ms);
    }
    /* CAD may have entered RX before its first RX preamble IRQ. Keep
     * that handoff reserved until RX completion/timeout is serviced. */
    if (s_lora_rx_hold_until_us && now < s_lora_rx_hold_until_us) {
        return BOARD_LORA_ACCESS_BUSY;
    }
    if (q.irq & q.rx_flags) {
        if (!s_lora_rx_hold_until_us) {
            s_lora_rx_hold_until_us = now + (int64_t)max_rx_ms * 1000;
        }
        if (now < s_lora_rx_hold_until_us) {
            return BOARD_LORA_ACCESS_BUSY;
        }
        /* A latched preamble cannot reserve the radio forever. A complete
         * maximum-length frame has had time to finish before recovering. */
        lora_tx_finish_locked(false);
        return BOARD_LORA_ACCESS_BUSY;
    }
    s_lora_rx_hold_until_us = 0;
    if (!cad_start(&q, max_rx_ms)) {
        return BOARD_LORA_ACCESS_FAULT;
    }
    s_lora_cad_active = true;
    /* Conservative watchdog: symbol count plus hardware start/finish. */
    s_lora_cad_deadline_us =
        now + (int64_t)(12u * (1u << s_lora_cfg.spread_factor)) * 1000000LL / s_lora_cfg.bandwidth_hz +
        100000;
    return BOARD_LORA_ACCESS_WAIT;
}

extern "C" board_lora_access_t board_lora_tx_access(const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    if (!buf || !len || len > 255 || s_lora_kind == BOARD_LORA_NONE || s_lora_lent) {
        return BOARD_LORA_ACCESS_BUSY;
    }
    lora_lock();
    const board_lora_access_t result = lora_tx_access_locked(buf, len, timeout_ms);
    if (result == BOARD_LORA_ACCESS_FAULT) {
        lora_tx_finish_locked(false);
    }
    lora_unlock();
    return result;
}
extern "C" void board_lora_access_cancel(void)
{
    const bool bus = lora_lock_unless_lent();
    if (bus) {
        if (s_lora_cad_active) {
            /* Withdrawing an unsent report must adopt a CAD -> RX handoff
             * that has already happened, rather than aborting that frame. */
            bool receiving = false;
            auto &d = Driver::GetInstance();
            if (s_lora_kind == BOARD_LORA_LR2021) {
                lr20xx_system_irq_mask_t irq = LR20XX_SYSTEM_IRQ_NONE;
                lr20xx_system_chip_modes_t mode;
                receiving = lr_status(*d.chip().lr2021, irq, mode) &&
                            (irq & (LR20XX_SYSTEM_IRQ_CAD_DETECTED | LR20XX_SYSTEM_IRQ_PREAMBLE_DETECTED |
                                       LR20XX_SYSTEM_IRQ_SYNC_WORD_HEADER_VALID | LR20XX_SYSTEM_IRQ_RX_DONE));
                if (receiving) {
                    d.chip().lr2021->Invoke(lr20xx_system_clear_irq_status,
                        (lr20xx_system_irq_mask_t)(LR20XX_SYSTEM_IRQ_CAD_DONE |
                                                   LR20XX_SYSTEM_IRQ_CAD_DETECTED));
                }
            }
#if BOARD_IS_BASE
            if (s_lora_kind == BOARD_LORA_SX1262) {
                sx126x_irq_mask_t irq = 0;
                receiving = d.chip().sx1262->GetIrqStatus(irq) &&
                            (irq & (SX126X_IRQ_CAD_DETECTED | SX126X_IRQ_PREAMBLE_DETECTED |
                                       SX126X_IRQ_HEADER_VALID | SX126X_IRQ_RX_DONE));
                if (receiving) {
                    d.chip().sx1262->ClearIrqStatus(SX126X_IRQ_CAD_DONE | SX126X_IRQ_CAD_DETECTED);
                }
            }
#endif
            if (!receiving) {
                lora_tx_finish_locked(false);
            } else {
                s_lora_rx_hold_until_us =
                    esp_timer_get_time() + ((int64_t)board_lora_airtime_ms(&s_lora_cfg, 255) + 1000) * 1000;
            }
        }
        s_lora_cad_active = false;
        lora_unlock();
    } else {
        s_lora_cad_active = false;
        lora_state_unlock();
    }
}

/* --- The radio interrupt ---------------------------------------------------
 *
 * WHERE THE LINE IS. V2's and the AIR's LR2021 drive a P4 GPIO directly from
 * DIO11, active high -- GPIO 5 on V2, GPIO 2 on the AIR. V1 has no direct line: the radio's DIO1 (SX1262) or DIO11
 * (LR2021, on the module's DIO1 pin) is XL9535 input IO17, and the expander's
 * open-drain INT -- also GPIO 5 -- falls on ANY input change: touch, IMU, RTC,
 * the C6's wake, and the radio's line rising AND falling.
 *
 * THE V1 EXPANDER IS ACKNOWLEDGED BY READING IT. Its INT stays low until both
 * input ports are read, and while it is low no further edge can occur -- so a
 * change nobody reads would silence the radio for good. board_lora_service()
 * reads both ports on every wake, which is also how it learns IO17. Nothing
 * else in this firmware uses the expander's INT or reads its inputs at run
 * time (touch, IMU and RTC are read from their own chips), so acknowledging
 * here takes nothing from anybody; a future reader must share this.
 *
 * The callback runs in interrupt context and must only notify. */
#if BOARD_IS_BASE
static constexpr gpio_num_t LORA_IRQ_GPIO = GPIO_NUM_5;
static_assert(lilygo_device_driver::t_display_p4::gpio::xl9535::kInt == LORA_IRQ_GPIO,
    "V1: the expander's INT is the radio's only way in");
#elif BOARD_IS_V2
static constexpr gpio_num_t LORA_IRQ_GPIO = GPIO_NUM_5;
static_assert(lilygo_device_driver::t_display_p4::gpio::lr2021::kInt == LORA_IRQ_GPIO,
    "V2: LR2021 DIO11 straight to the P4");
#else
static constexpr gpio_num_t LORA_IRQ_GPIO = GPIO_NUM_2;
static_assert(lilygo_device_driver::t_display_p4_air::gpio::lr2021::kInt == LORA_IRQ_GPIO,
    "AIR: LR2021 DIO11 straight to the P4");
#endif
static board_lora_irq_fn s_lora_irq_fn;
static void *s_lora_irq_arg;
static bool s_lora_irq_on;

static void IRAM_ATTR lora_gpio_isr(void *arg)
{
    (void)arg;
    const board_lora_irq_fn fn = s_lora_irq_fn;
    if (fn) {
        fn(s_lora_irq_arg);
    }
}

/* Is the radio asking for attention? Task context, no LoRa lock needed for the
 * direct line; the V1 read goes over I2C and acknowledges the expander. When
 * the read fails the answer is "yes", so a bus error costs a status read and
 * never a packet. */
static bool lora_irq_line_asserted(void)
{
#if BOARD_IS_BASE
    auto &d = Driver::GetInstance();
    if (!d.chip().xl9535) {
        return true;
    }
    using Pin = cpp_bus_driver::Xl95x5::Pin;
    /* Port 0 first, then port 1: both, or INT stays low (see above). */
    (void)d.chip().xl9535->GpioRead(Pin::kIoPort0);
    const uint8_t p1 = d.chip().xl9535->GpioRead(Pin::kIoPort1);
    if (p1 == 0xFF) {
        return true; /* the driver's -1: a failed read */
    }
    namespace xg = lilygo_device_driver::t_display_p4::gpio::xl9535;
    static_assert(static_cast<int>(xg::kRadioDio1) == 17, "IO17 is port 1 bit 7");
    return p1 & 0x80;
#else
    return gpio_get_level(LORA_IRQ_GPIO) != 0;
#endif
}

extern "C" bool board_lora_irq_attach(board_lora_irq_fn fn, void *arg)
{
    if (s_lora_irq_on) {
        gpio_intr_disable(LORA_IRQ_GPIO);
        gpio_isr_handler_remove(LORA_IRQ_GPIO);
        s_lora_irq_on = false;
    }
    s_lora_irq_fn = nullptr;
    if (!fn) {
        return true;
    }
    s_lora_irq_arg = arg;
    s_lora_irq_fn = fn;

    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << LORA_IRQ_GPIO;
    io.mode = GPIO_MODE_INPUT;
#if BOARD_IS_BASE
    io.pull_up_en = GPIO_PULLUP_ENABLE; /* open-drain, active low */
    io.intr_type = GPIO_INTR_NEGEDGE;
#else
    io.intr_type = GPIO_INTR_POSEDGE;     /* push-pull, active high */
#endif
    esp_err_t err = gpio_config(&io);
    if (err == ESP_OK) {
        /* Others (flipper_nfc, the driver's HAL) install the shared service
         * with no flags; whoever is first wins and the rest are told so. */
        const esp_err_t svc = gpio_install_isr_service(0);
        if (svc != ESP_OK && svc != ESP_ERR_INVALID_STATE) {
            err = svc;
        }
    }
    if (err == ESP_OK) {
        err = gpio_isr_handler_add(LORA_IRQ_GPIO, lora_gpio_isr, nullptr);
    }
    if (err != ESP_OK) {
        s_lora_irq_fn = nullptr;
        ESP_LOGW(
            TAG, "LoRa IRQ on GPIO %d unavailable (%s); polling", (int)LORA_IRQ_GPIO, esp_err_to_name(err));
        return false;
    }
    s_lora_irq_on = true;
    ESP_LOGI(TAG, "LoRa IRQ on GPIO %d (%s)", (int)LORA_IRQ_GPIO,
        BOARD_IS_BASE ? "XL9535 INT, falling" : "radio, rising");
    return true;
}

extern "C" size_t board_lora_service(
    uint8_t *buf, size_t cap, board_lora_rx_info_t *info, board_lora_tx_t *tx, bool full)
{
    if (tx) {
        *tx = BOARD_LORA_TX_NONE;
    }
    if (!buf || cap == 0 || s_lora_kind == BOARD_LORA_NONE) {
        return 0;
    }
    /* Gate on the line first, outside the lock: with the IRQ attached and the
     * line quiet there is nothing the chip could report, so no SPI at all.
     * A full pass skips the gate -- that is the safety net for a lost edge --
     * and so does a transmit past its deadline. */
    /* LENT TO A SWEEP: NOTHING IS OURS, NOT EVEN THE LINE. On V1 reading the
     * line is an I2C read of the expander, on the bus the touch panel shares;
     * this task (priority 3) holding that bus while the sweep (5, same core)
     * kept it off the CPU made every touch read wait for it -- 87-92 ms LVGL
     * passes once a second with Espectro open (V1). The INT left
     * unacknowledged meanwhile is read by the first full pass after the radio
     * comes back. */
    if (s_lora_lent) {
        return 0;
    }
    const bool overdue = s_lora_tx_active && esp_timer_get_time() > s_lora_tx_deadline_us;
    if (s_lora_irq_on) {
        const bool line = lora_irq_line_asserted(); /* also acks V1's INT */
        if (!line && !full && !overdue) {
            return 0;
        }
    }
    size_t n = 0;
    lora_lock();
    if (s_lora_lent) { /* lent while this waited for the lock */
        lora_unlock();
        return 0;
    }
    if (s_lora_tx_active) {
        board_lora_tx_t r = lora_tx_check_locked();
        if (r == BOARD_LORA_TX_PENDING && overdue) {
            /* No TX_DONE and no TIMEOUT by the deadline: stop it ourselves. */
            lora_tx_finish_locked(false);
            r = BOARD_LORA_TX_FAILED;
            ESP_LOGW(TAG, "LoRa: transmit deadline passed with no event; aborted");
        }
        if (tx) {
            *tx = r;
        }
    } else if (!s_lora_cad_active) {
        n = lora_receive_locked(buf, cap, info);
    }
    lora_unlock();
    return n;
}

extern "C" int8_t board_lora_max_power_dbm(void)
{
    /* +22 for the SX1262 and the LR2021 in the 915 MHz band (its low-band PA
     * table caps at +20). Not a legal limit -- the
     * 869.4-869.65 sub-band permits 27 at a 10% duty cycle, which is why
     * SFNarrow sits there -- but a part limit, and the one that decides what
     * actually leaves the antenna. */
    return board_lora_max_power_dbm_for_frequency(s_lora_cfg_valid ? s_lora_cfg.freq_hz : 869500000u);
}

extern "C" int8_t board_lora_max_power_dbm_for_frequency(uint32_t freq_hz)
{
    if (freq_hz >= 2400000000u) {
        return 5;
    }
    if (s_lora_kind == BOARD_LORA_LR2021 && freq_hz < 700000000u) {
        return 20;
    }
    return 22;
}

extern "C" uint32_t board_lora_airtime_ms(const board_lora_cfg_t *cfg, size_t len)
{
    if (!cfg) {
        return 0;
    }
    if (s_lora_kind == BOARD_LORA_LR2021) {
        const lr20xx_radio_lora_mod_params_t lmod = lr_mod_of(cfg);
        const lr20xx_radio_lora_pkt_params_t lpkt = lr_pkt_of(cfg, (uint8_t)(len > 255 ? 255 : len));
        return lr20xx_radio_lora_get_time_on_air_in_ms(&lpkt, &lmod);
    }
#if BOARD_IS_BASE
    sx126x_mod_params_lora_t mod = {};
    mod.sf = (sx126x_lora_sf_t)sf_of(cfg->spread_factor);
    mod.bw = bw_of(cfg->bandwidth_hz);
    mod.cr = cr_of(cfg->coding_rate);
    mod.ldro = ldro_of(cfg->spread_factor, cfg->bandwidth_hz);

    sx126x_pkt_params_lora_t pkt = {};
    pkt.preamble_len_in_symb = cfg->preamble_len;
    pkt.header_type = SX126X_LORA_PKT_EXPLICIT;
    pkt.pld_len_in_bytes = (uint8_t)(len > 255 ? 255 : len);
    pkt.crc_is_on = true;
    pkt.invert_iq_is_on = false;

    /* The radio driver's own model rather than an estimate of ours. The 10%
     * duty cycle on this sub-band is a budget somebody has to account for
     * honestly, and arithmetic we invented would be the wrong place to start. */
    return sx126x_get_lora_time_on_air_in_ms(&pkt, &mod);
#else
    return 0;
#endif
}

/* --- The LoRa chip as a swept receiver ---------------------------------------
 *
 * board.h has the contract and docs/apps/ESPECTRO.md §8 the measurements. V1's
 * SX1262 sweeps too (sx_sweep_*, below); the rest of this is the LR2021's.
 * What this is: FSK receive (nothing is demodulated, the packet engine only has to
 * hold the chip in RX), one front-end calibration at the start -- readings
 * with one per band matched one per 4 MHz within 1 dB -- and per step a tune
 * and an instantaneous RSSI. The chip answers -255 dBm until its filter has
 * settled, so a step is re-read until it answers rather than trusting a dwell
 * measured for one filter on one board.
 *
 * The radio is taken under lora_lock, released every 32 steps so the core and
 * whoever waits on the bus get a turn, and given back to Meshtastic with its
 * own configuration when the sweep stops. */
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "rfscan_acc.h"
#include "spec_acc.h"
static_assert(BOARD_SPECTRUM_STEPS_MAX == SPEC_STEPS_MAX, "board.h and spec_acc.h disagree");

EXT_RAM_BSS_ATTR static uint32_t s_ls_freq[SPEC_STEPS_MAX];
EXT_RAM_BSS_ATTR static float s_ls_sweep[SPEC_STEPS_MAX];
EXT_RAM_BSS_ATTR static spec_acc_t s_ls_acc;
EXT_RAM_BSS_ATTR static int8_t s_ls_rows[SPEC_ROWS * SPEC_STEPS_MAX];
static uint16_t s_ls_n, s_ls_dwell;
static uint32_t s_ls_rbw;
static TaskHandle_t s_ls_task;
static volatile bool s_ls_stop;
static bool s_ls_on;
/* Meshtastic had the radio configured when it was lent: what the screens say
 * is paused. Shared by every borrower (board_lora_lend.h). */
static volatile bool s_lent_from_mesh;
static volatile uint16_t s_ls_rate_x10, s_ls_step_us;
static SemaphoreHandle_t s_ls_mutex; /* the accumulator: task vs reader */

/* 2.4 GHz occupancy (board_lora_occ_*): the same sweep, each reading also
 * folded into an rfscan_acc as one bit -- over the threshold or not -- so the
 * nRF24's screen can draw it. The window and the threshold are applied by the
 * task, between sweeps, under the mutex. */
static rfscan_acc_t *s_lo_acc; /* PSRAM: ~48 KB */
static volatile bool s_ls_occ;
static volatile int8_t s_lo_thr;
static volatile uint16_t s_lo_window = RFSCAN_WIN_DEFAULT;
static volatile bool s_lo_reset;

/* Re-reads of a step whose filter has not settled. 40 x 20 us covers the
 * narrowest filter the bands use with room to spare. */
static constexpr int LS_RETRIES = 40;
static constexpr uint32_t LS_RETRY_US = 20;

static bool ls_setup_locked(usp_cpp_bus_driver::Lr20xx &r, uint32_t first_hz, uint32_t rbw_hz)
{
    const bool hf = first_hz >= 1500000000u;
    lr20xx_radio_fsk_mod_params_t m = {};
    m.bitrate_unit = LR20XX_RADIO_FSK_MOD_PARAMS_BR_IN_BPS;
    /* Nothing is decoded; the rate only has to suit the filter. */
    m.bitrate = rbw_hz / 4 > 50000u ? 50000u : rbw_hz / 4;
    m.pulse_shape = LR20XX_RADIO_FSK_PULSE_SHAPE_GAUSSIAN_BT_1_0;
    m.fdev_in_hz = m.bitrate / 2;
    if (lr20xx_radio_fsk_get_rx_bandwidth(rbw_hz, &m.bw) != LR20XX_STATUS_OK) {
        m.bw = LR20XX_RADIO_FSK_COMMON_RX_BW_3_076_000_HZ;
    }
    const lr20xx_radio_common_front_end_calibration_value_t cal = {
        hf ? LR20XX_RADIO_COMMON_RX_PATH_HF : LR20XX_RADIO_COMMON_RX_PATH_LF, lr_low_cal_hz(first_hz)};
    return r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE) ==
               LR20XX_STATUS_OK &&
           r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC) == LR20XX_STATUS_OK &&
           r.Invoke(lr20xx_radio_common_set_pkt_type, LR20XX_RADIO_COMMON_PKT_TYPE_FSK) == LR20XX_STATUS_OK &&
           r.Invoke(lr20xx_radio_fsk_set_modulation_params, &m) == LR20XX_STATUS_OK &&
           r.Invoke(lr20xx_radio_common_set_rx_path,
               hf ? LR20XX_RADIO_COMMON_RX_PATH_HF : LR20XX_RADIO_COMMON_RX_PATH_LF,
               LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_7) == LR20XX_STATUS_OK &&
           r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1) == LR20XX_STATUS_OK;
}

static float ls_step_locked(usp_cpp_bus_driver::Lr20xx &r, uint32_t hz, uint16_t dwell_us)
{
    if (r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC) != LR20XX_STATUS_OK ||
        r.Invoke(lr20xx_radio_common_set_rf_freq, lr_low_rom_hz(hz)) != LR20XX_STATUS_OK ||
        !lr_low_word_put(r.context(), hz) ||
        r.Invoke(lr20xx_radio_common_set_rx_with_timeout_in_rtc_step, (uint32_t)0xFFFFFF) !=
            LR20XX_STATUS_OK) {
        return SPEC_NONE;
    }
    if (!lr_low_locked(r.context(), hz)) {
        return SPEC_NONE; /* receiving somewhere else: a hole, not a level */
    }
    esp_rom_delay_us(dwell_us);
    for (int k = 0; k <= LS_RETRIES; k++) {
        int16_t dbm = 0;
        uint8_t half = 0;
        if (r.Invoke(lr20xx_radio_common_get_rssi_inst, &dbm, &half) != LR20XX_STATUS_OK) {
            return SPEC_NONE;
        }
        if (dbm > -200) { /* -255: not yet */
            /* A real reading under the accumulator's range (-126 and lower
             * under the 59 kHz filter, V1) is the bottom of the
             * range, not "no reading": SPEC_NONE would drop it from the plot
             * and from the floor. */
            const float v = (float)dbm - 0.5f * (float)half;
            return v < -127.0f ? -127.0f : v;
        }
        esp_rom_delay_us(LS_RETRY_US);
    }
    return SPEC_NONE;
}

#if BOARD_IS_BASE
#include "board_sx1262_spi.h"

/* V1's SX1262 sweeps the same way, GFSK receive and its instantaneous RSSI
 * per step. Measured on V1 (ESPECTRO §8.6):
 * - Entering receive costs ~290 us a step with no dwell. After it the chip reads
 *   -128, the bottom of its scale, while a filter of 58.6 kHz or less settles:
 *   "not yet" here, like the LR2021's -255.
 * - A chip already receiving follows the frequency alone, and the step is ~140 us
 *   and the filter's settling. Nothing marks that settling, so it is waited for,
 *   and the narrowest filters enter receive at each step instead.
 * - The frequency alone does not move the synthesizer to another of its divider's
 *   three ranges (found by jeffersonpimenta/sx1262-re): a step into one enters.
 * - An image calibration costs 13 ms and changed nothing measurable, so there is
 *   none. The widest filter is 467 kHz; DIO interrupts are off, because a GFSK
 *   receiver hearing noise raises them and the line is the expander's, shared
 *   with touch. */
static uint8_t s_sx_range;          /* the divider's range it receives in; 0: it does not */
static uint16_t s_sx_settle_us;     /* 0: enter receive at each step */

static uint8_t sx_range_of(uint32_t hz)
{
    if (hz <= 316000000u) {
        return 1;
    }
    return hz <= 632000000u ? 2 : 3;
}

static bool sx_sweep_setup_locked(usp_cpp_bus_driver::Sx126x &r, uint32_t rbw_hz)
{
    uint8_t bw = SX126X_GFSK_BW_467000;
    if (sx126x_get_gfsk_bw_param(rbw_hz, &bw) != SX126X_STATUS_OK) {
        bw = SX126X_GFSK_BW_467000;
    }
    sx126x_mod_params_gfsk_t m = {};
    /* Nothing is decoded; the rate only has to suit the filter. */
    m.br_in_bps = std::clamp<uint32_t>(rbw_hz / 4, 600u, 50000u);
    m.fdev_in_hz = m.br_in_bps / 2;
    m.pulse_shape = SX126X_GFSK_PULSE_SHAPE_OFF;
    m.bw_dsb_param = (sx126x_gfsk_bw_t)bw;
    s_sx_range = 0;
    /* 108 us at 58.6 kHz, 48 at 467. */
    s_sx_settle_us = rbw_hz >= 50000u && sx1262_spi_ready() ? (uint16_t)(40u + 4000000u / rbw_hz) : 0;
    const void *c = r.context();
    return c && sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_dio_irq_params(c, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE) ==
               SX126X_STATUS_OK &&
           sx126x_set_pkt_type(c, SX126X_PKT_TYPE_GFSK) == SX126X_STATUS_OK &&
           sx126x_set_gfsk_mod_params(c, &m) == SX126X_STATUS_OK;
}

static float sx_sweep_step_locked(usp_cpp_bus_driver::Sx126x &r, uint32_t hz, uint16_t dwell_us)
{
    const void *c = r.context();
    const uint8_t range = sx_range_of(hz);
    if (c && s_sx_settle_us && range == s_sx_range) {
        auto *chip = sx1262_chip();
        if (!sx1262_set_freq_locked(chip, sx1262_freq_word(hz))) {
            return SPEC_NONE;
        }
        esp_rom_delay_us(std::max(dwell_us, s_sx_settle_us));
        const float dbm = sx1262_read_rssi_locked(chip);
        return std::isnan(dbm) ? SPEC_NONE : std::max(dbm, -127.0f);
    }
    s_sx_range = 0;
    if (!c || sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) != SX126X_STATUS_OK ||
        sx126x_set_rf_freq(c, hz) != SX126X_STATUS_OK ||
        sx126x_set_rx_with_timeout_in_rtc_step(c, SX126X_RX_CONTINUOUS) != SX126X_STATUS_OK) {
        return SPEC_NONE;
    }
    esp_rom_delay_us(dwell_us);
    for (int k = 0; k <= LS_RETRIES; k++) {
        int16_t dbm = 0;
        if (sx126x_get_rssi_inst(c, &dbm) != SX126X_STATUS_OK) {
            return SPEC_NONE;
        }
        if (dbm > -128) { /* -128: not yet */
            s_sx_range = range;
            return (float)dbm;
        }
        esp_rom_delay_us(LS_RETRY_US);
    }
    return SPEC_NONE;
}
#endif

/* The sweep on whichever chip this board carries. */
static bool ls_setup_any_locked(uint32_t first_hz, uint32_t rbw_hz)
{
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        return d.chip().sx1262 && sx_sweep_setup_locked(*d.chip().sx1262, rbw_hz);
    }
#endif
    return d.chip().lr2021 && ls_setup_locked(*d.chip().lr2021, first_hz, rbw_hz);
}

static float ls_step_any_locked(uint32_t hz, uint16_t dwell_us)
{
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        return d.chip().sx1262 ? sx_sweep_step_locked(*d.chip().sx1262, hz, dwell_us) : SPEC_NONE;
    }
#endif
    return d.chip().lr2021 ? ls_step_locked(*d.chip().lr2021, hz, dwell_us) : SPEC_NONE;
}

/* Back to Meshtastic, or to sleep if it had not configured the radio. The
 * front end is recalibrated at its carrier first: the driver remembers where
 * it last calibrated and would otherwise skip it. */
static void ls_give_back_locked(void)
{
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    /* One of the SX1262's borrowers, the ADS-B receiver, resets the chip and runs
     * its own program in it (board_sx1262_adsb.cpp). Start it over the way
     * the driver first did -- reset, regulator, RF switch, TCXO -- so what
     * follows lands on a chip in a known state, not the sampler's. */
    if (s_lora_kind == BOARD_LORA_SX1262 && d.chip().sx1262) {
        auto &r = *d.chip().sx1262;
        r.Deinit(false);
        if (!r.Init(lilygo_device_driver::t_display_p4::device::sx1262::kSpiFrequencyHz)) {
            ESP_LOGW(TAG, "LoRa (SX1262): could not restart the radio after a loan");
        }
    }
    if (s_lora_kind == BOARD_LORA_LR2021 && d.chip().lr2021 && s_lora_cfg.freq_hz) {
#else
    if (d.chip().lr2021 && s_lora_cfg.freq_hz) {
#endif
        auto &r = *d.chip().lr2021;
        const lr20xx_radio_common_front_end_calibration_value_t cal = {s_lora_cfg.freq_hz >= 2400000000u
                                                                           ? LR20XX_RADIO_COMMON_RX_PATH_HF
                                                                           : LR20XX_RADIO_COMMON_RX_PATH_LF,
            s_lora_cfg.freq_hz};
        r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC);
        r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1);
    }
    s_lora_lent = false;
    if (s_lora_cfg_valid && !s_lora_asleep) {
#if BOARD_IS_BASE
        if (!lora_configure_locked(&s_lora_cfg)) {
            ESP_LOGW(TAG, "LoRa: could not give the radio back to Meshtastic");
        }
#else
        if (!lr_configure_locked(&s_lora_cfg)) {
            ESP_LOGW(TAG, "LoRa (LR2021): could not give the radio back to Meshtastic");
        }
#endif
    } else {
        lora_mode_locked(true);
    }
}

/* --- lending the radio (board_lora_lend.h) ---------------------------------
 *
 * One borrower at a time -- Espectro's sweep, the Walkie, the Sub-GHz receiver
 * when there is no CC1101, or the ADS-B receiver -- and every one the same way:
 * a transmit in flight finishes first (cutting it would be a frame nobody
 * hears the end of), the chip is woken, and giving it back recalibrates at
 * Meshtastic's carrier and configures it, or puts it to sleep if Meshtastic
 * was off.
 *
 * THE APP ON SCREEN COMES FIRST. ADS-B is the one borrower that runs in the
 * background, and it takes the radio as such: a foreground take asks it to
 * yield and waits for it, a reservation (board_lora_reserve) keeps it waiting,
 * and so does a short grace after a foreground give, so an app switching
 * between receive and transmit is not overtaken in the gap. */
static volatile bool s_lend_bg; /* the holder is a background borrower */
static volatile bool s_lend_yield; /* a foreground take is waiting for it */
static volatile bool s_lora_reserved;
static std::atomic<bool> s_lora_session_reserved{false};
static bool lora_reserved()
{
    return s_lora_reserved || s_lora_session_reserved.load(std::memory_order_relaxed);
}
static volatile int64_t s_lend_fg_gave_us;
static constexpr int64_t LEND_GRACE_US = 1500000;
static constexpr int LEND_YIELD_WAIT_MS = 2000;

bool board_lora_lend_take(volatile bool *cancel)
{
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    /* V1's SX1262 is lent the same way. */
    const bool lr = s_lora_kind == BOARD_LORA_LR2021 && d.chip().lr2021;
    const bool sx = s_lora_kind == BOARD_LORA_SX1262 && d.chip().sx1262;
    if (!lr && !sx) {
        return false;
    }
#else
    if (s_lora_kind != BOARD_LORA_LR2021 || !d.chip().lr2021) {
        return false;
    }
#endif
    int yield_waited_ms = 0;
    while (!cancel || !*cancel) {
        lora_lock();
        if (s_lora_lent && s_lend_bg) { /* the background borrower gives way */
            s_lend_yield = true;
            lora_unlock();
            if (yield_waited_ms >= LEND_YIELD_WAIT_MS) {
                s_lend_yield = false;
                ESP_LOGW(TAG, "LoRa (LR2021): background borrower did not yield");
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            yield_waited_ms += 10;
            continue;
        }
        if (s_lora_lent) { /* somebody else has it */
            lora_unlock();
            return false;
        }
        if (!s_lora_tx_active) {
            s_lora_cad_active = false;
            s_lora_lent = true;
            s_lend_bg = false;
            s_lend_yield = false;
            s_lent_from_mesh = s_lora_cfg_valid && !s_lora_asleep;
            const bool ok = lora_mode_locked(false);
            lora_unlock();
            if (!ok) {
                ESP_LOGW(TAG, "LoRa (LR2021): lent radio did not wake");
            }
            return true;
        }
        lora_unlock();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_lend_yield = false;
    return false;
}

bool board_lora_lend_take_background(void)
{
    auto &d = Driver::GetInstance();
#if BOARD_IS_BASE
    /* V1's SX1262 lends to the background borrower too (board_lora_lend.h). */
    const bool lr = s_lora_kind == BOARD_LORA_LR2021 && d.chip().lr2021;
    const bool sx = s_lora_kind == BOARD_LORA_SX1262 && d.chip().sx1262;
    if (!lr && !sx) {
        return false;
    }
#else
    if (s_lora_kind != BOARD_LORA_LR2021 || !d.chip().lr2021) {
        return false;
    }
#endif
    if (lora_reserved() || s_lend_yield || esp_timer_get_time() - s_lend_fg_gave_us < LEND_GRACE_US) {
        return false;
    }
    lora_lock();
    const bool free = !s_lora_lent && !s_lora_tx_active && !lora_reserved() && !s_lend_yield;
    if (free) {
        s_lora_cad_active = false;
        s_lora_lent = true;
        s_lend_bg = true;
        s_lent_from_mesh = s_lora_cfg_valid && !s_lora_asleep;
        if (!lora_mode_locked(false)) {
            ESP_LOGW(TAG, "LoRa (LR2021): lent radio did not wake");
        }
    }
    lora_unlock();
    return free;
}

bool board_lora_lend_yield_wanted(void)
{
    return s_lend_yield || lora_reserved();
}

void board_lora_lend_give(void)
{
    lora_lock();
    if (s_lora_lent) {
        if (!s_lend_bg) {
            s_lend_fg_gave_us = esp_timer_get_time();
        }
        s_lend_bg = false;
        ls_give_back_locked();
    }
    lora_unlock();
}

extern "C" void board_lora_reserve(bool on)
{
    s_lora_reserved = on;
    if (!on) {
        s_lend_fg_gave_us = esp_timer_get_time();
    }
}

extern "C" void board_lora_session_reserve(bool on)
{
    s_lora_session_reserved.store(on, std::memory_order_relaxed);
    if (!on) {
        lora_lock();
        s_lend_fg_gave_us = esp_timer_get_time();
        lora_unlock();
    }
}

extern "C" bool board_lora_lent_to_background(void)
{
    return s_lora_lent && s_lend_bg;
}

void board_lora_lend_lock(void)
{
    lora_lock();
}
void board_lora_lend_unlock(void)
{
    lora_unlock();
}

usp_cpp_bus_driver::Lr20xx *board_lora_lend_chip(void)
{
    return Driver::GetInstance().chip().lr2021.get();
}

#if BOARD_IS_BASE
usp_cpp_bus_driver::Sx126x *board_lora_lend_sx1262(void)
{
    return s_lora_kind == BOARD_LORA_SX1262 ? Driver::GetInstance().chip().sx1262.get() : nullptr;
}
#endif

bool board_lora_lend_fsk_locked(uint32_t first_hz, uint32_t rbw_hz)
{
    return ls_setup_any_locked(first_hz, rbw_hz);
}

float board_lora_lend_rssi_locked(uint32_t hz, uint16_t dwell_us)
{
    return ls_step_any_locked(hz, dwell_us);
}

/* One pass over the band, yielding the bus every 32 steps. */
static void ls_sweep(int64_t *step_sum, uint32_t *step_cnt)
{
    for (uint16_t i = 0; i < s_ls_n && !s_ls_stop; i++) {
        if ((i & 31) == 31) {
            lora_unlock();
            vTaskDelay(1);
            lora_lock();
        }
        const int64_t t = esp_timer_get_time();
        s_ls_sweep[i] = ls_step_any_locked(s_ls_freq[i], s_ls_dwell);
        *step_sum += esp_timer_get_time() - t;
        (*step_cnt)++;
    }
}

/* Hands the sweep to the spectrum and, when enabled, the occupancy accumulators. */
static void ls_publish(void)
{
    uint8_t bits[RFSCAN_BYTES] = {0};
    if (s_ls_occ) {
        const float thr = (float)s_lo_thr;
        for (uint16_t i = 0; i < s_ls_n && i < RFSCAN_CHANNELS; i++) {
            if (s_ls_sweep[i] > SPEC_NONE && s_ls_sweep[i] > thr) {
                bits[i >> 3] |= (uint8_t)(1u << (i & 7));
            }
        }
    }
    if (xSemaphoreTake(s_ls_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        spec_acc_push(&s_ls_acc, s_ls_sweep);
        if (s_ls_occ && s_lo_acc) {
            /* A sweep read before a change of threshold is folded in
             * after it: the readings do not depend on it, only the bits,
             * and those were taken from the new one above. */
            if (s_lo_reset) {
                /* set_window clears only when the window changes; a new
                 * threshold with the same window has to clear too. */
                rfscan_acc_set_window(s_lo_acc, s_lo_window);
                rfscan_acc_clear(s_lo_acc);
                s_lo_reset = false;
            }
            rfscan_acc_push(s_lo_acc, bits);
        }
        xSemaphoreGive(s_ls_mutex);
    }
}

static void ls_task(void *arg)
{
    (void)arg;
    bool ready = false;
    if (board_lora_lend_take(&s_ls_stop)) {
        lora_lock();
        ready = ls_setup_any_locked(s_ls_freq[0], s_ls_rbw);
        lora_unlock();
        if (!ready) {
            ESP_LOGW(TAG, "LoRa: spectrum setup failed");
        }
    }

    int64_t rate_t0 = esp_timer_get_time();
    int64_t step_sum = 0;
    uint32_t rate_n = 0;
    uint32_t step_cnt = 0;
    bool logged = false;
    while (ready && !s_ls_stop) {
        lora_lock();
        ls_sweep(&step_sum, &step_cnt);
        lora_unlock();
        if (s_ls_stop) {
            break;
        }
        ls_publish();
        vTaskDelay(1);

        rate_n++;
        const int64_t now = esp_timer_get_time();
        if (now - rate_t0 >= 1000000) {
            s_ls_rate_x10 = (uint16_t)((int64_t)rate_n * 10000000 / (now - rate_t0));
            s_ls_step_us = (uint16_t)(step_sum / (step_cnt ? step_cnt : 1));
            if (!logged) {
                ESP_LOGI(TAG, "LoRa spectrum: %u steps, RBW %lu Hz: %u.%u sweeps/s, %u us/step", s_ls_n,
                    (unsigned long)s_ls_rbw, s_ls_rate_x10 / 10, s_ls_rate_x10 % 10, s_ls_step_us);
                logged = true;
            }
            rate_t0 = now;
            rate_n = 0;
            step_sum = 0;
            step_cnt = 0;
        }
    }

    if (s_lora_lent) {
        board_lora_lend_give();
    }
    s_ls_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_lora_spectrum_available(void)
{
    return s_lora_kind == BOARD_LORA_LR2021;
}

extern "C" bool board_lora_sweep_available(void)
{
#if BOARD_IS_BASE
    if (s_lora_kind == BOARD_LORA_SX1262) {
        return true;
    }
#endif
    return board_lora_spectrum_available();
}

static bool ls_start(
    const uint32_t *freqs, uint16_t n, uint32_t rbw_hz, uint16_t dwell_us, uint8_t row_sweeps, bool occ)
{
    if (!freqs || n == 0 || !board_lora_sweep_available()) {
        return false;
    }
    if (s_ls_on) {
        board_lora_spectrum_stop();
    }
    if (s_ls_task) {
        return false; /* the last one has not let go yet */
    }
    if (!s_ls_mutex) {
        s_ls_mutex = xSemaphoreCreateMutex();
    }
    if (!s_ls_mutex) {
        return false;
    }
    s_ls_occ = occ;

    s_ls_n = n > SPEC_STEPS_MAX ? SPEC_STEPS_MAX : n;
    memcpy(s_ls_freq, freqs, sizeof(uint32_t) * s_ls_n);
    s_ls_rbw = rbw_hz;
    s_ls_dwell = dwell_us;
    s_ls_rate_x10 = 0;
    s_ls_step_us = 0;
    spec_acc_init(&s_ls_acc, s_ls_n, row_sweeps, s_ls_rows);
    s_ls_stop = false;
    /* Core 1, because the dwell is a busy-wait and core 0 is LVGL's -- and
     * priority 2, BELOW WHAT THE SCREEN WAITS ON. At 5 it kept something the
     * touch read needs off core 1: 73-92 ms touch reads, 91-128 ms LVGL gaps.
     * At 2 the reads took at most 14 ms and the sweep rate did not move
     * (V1; which task it starved was not isolated). */
    if (xTaskCreatePinnedToCore(ls_task, "lora_spec", 4096, NULL, 2, &s_ls_task, 1) != pdPASS) {
        s_ls_task = NULL;
        return false;
    }
    s_ls_on = true;
    return true;
}

extern "C" bool board_lora_spectrum_start(
    const uint32_t *freqs, uint16_t n, uint32_t rbw_hz, uint16_t dwell_us, uint8_t row_sweeps)
{
    return ls_start(freqs, n, rbw_hz, dwell_us, row_sweeps, false);
}

/* 126 steps of 1 MHz from 2400, the nRF24's channels, under the chip's 1.1 MHz
 * filter: the steps touch, so nothing between two channels goes unheard. The
 * dwell is the 2.4 GHz dBm band's; a step that has not settled reads again. */
static constexpr uint32_t LO_RBW_HZ = 1111000;
static constexpr uint16_t LO_DWELL_US = 100;

extern "C" bool board_lora_occ_start(int8_t threshold_dbm, uint16_t window)
{
    if (!board_lora_spectrum_available()) {
        return false;
    }
    if (!s_lo_acc) {
        s_lo_acc = (rfscan_acc_t *)heap_caps_malloc(sizeof(rfscan_acc_t), MALLOC_CAP_SPIRAM);
        if (!s_lo_acc) {
            return false;
        }
    }
    if (s_ls_on) {
        board_lora_spectrum_stop();
    }
    if (s_ls_task) {
        return false;
    }
    static uint32_t freqs[RFSCAN_CHANNELS];
    for (int ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        freqs[ch] = 2400000000u + (uint32_t)ch * 1000000u;
    }
    s_lo_thr = threshold_dbm;
    s_lo_window = window;
    s_lo_reset = false;
    rfscan_acc_init(s_lo_acc, window);
    return ls_start(freqs, RFSCAN_CHANNELS, LO_RBW_HZ, LO_DWELL_US, 4, true);
}

extern "C" bool board_lora_occ_running(void)
{
    return s_ls_on && s_ls_occ;
}

extern "C" void board_lora_occ_set_threshold(int8_t threshold_dbm)
{
    if (threshold_dbm == s_lo_thr) {
        return;
    }
    s_lo_thr = threshold_dbm;
    s_lo_reset = true;
}

extern "C" void board_lora_occ_set_window(uint16_t sweeps)
{
    if (sweeps == s_lo_window) {
        return;
    }
    s_lo_window = sweeps;
    s_lo_reset = true;
}

extern "C" bool board_lora_occ_read(board_nrf_snapshot_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->running = board_lora_occ_running();
    out->rate_x10 = s_ls_rate_x10;
    if (!out->running || !s_lo_acc || !s_ls_mutex ||
        xSemaphoreTake(s_ls_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return false;
    }
    for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        out->permille[ch] = rfscan_acc_permille(s_lo_acc, ch);
        if (rfscan_acc_last(s_lo_acc, ch)) {
            out->last[ch >> 3] |= (uint8_t)(1u << (ch & 7));
        }
    }
    out->peak_ch = rfscan_acc_peak(s_lo_acc);
    out->max_permille = rfscan_acc_permille(s_lo_acc, out->peak_ch);
    out->denom = rfscan_acc_denom(s_lo_acc);
    out->sweeps = s_lo_acc->total;
    xSemaphoreGive(s_ls_mutex);
    return true;
}

extern "C" size_t board_lora_occ_read_rows(uint8_t *dst, size_t max)
{
    if (!dst || max == 0 || !board_lora_occ_running() || !s_lo_acc || !s_ls_mutex ||
        xSemaphoreTake(s_ls_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return 0;
    }
    const size_t n = rfscan_acc_rows(s_lo_acc, dst, max);
    xSemaphoreGive(s_ls_mutex);
    return n;
}

extern "C" void board_lora_spectrum_stop(void)
{
    if (!s_ls_on) {
        return;
    }
    s_ls_on = false;
    s_ls_stop = true;
    /* The task gives the radio back itself; a sweep is at most a few hundred
     * milliseconds and it looks at the flag every step. */
    for (int i = 0; i < 100 && s_ls_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

extern "C" bool board_lora_spectrum_running(void)
{
    return s_ls_on;
}

extern "C" bool board_lora_spectrum_read(board_spectrum_snapshot_t *out, uint16_t win_rows)
{
    if (!out) {
        return false;
    }
    out->running = s_ls_on;
    out->rate_x10 = s_ls_rate_x10;
    out->step_us = s_ls_step_us;
    if (!s_ls_on || !s_ls_mutex || xSemaphoreTake(s_ls_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        out->n = 0;
        return false;
    }
    out->n = s_ls_acc.n;
    out->sweeps = s_ls_acc.sweeps;
    out->peak = spec_acc_peak(&s_ls_acc, win_rows);
    for (uint16_t i = 0; i < s_ls_acc.n; i++) {
        out->last[i] = s_ls_acc.last[i];
        out->max[i] = spec_acc_max(&s_ls_acc, i, win_rows);
        const float f = s_ls_acc.floor_[i];
        out->floor[i] = f <= SPEC_NONE ? SPEC_NONE : (int8_t)(f - 0.5f);
    }
    xSemaphoreGive(s_ls_mutex);
    return true;
}

extern "C" size_t board_lora_spectrum_rows(int8_t *dst, size_t max_rows)
{
    if (!dst || !s_ls_on || !s_ls_mutex || xSemaphoreTake(s_ls_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return 0;
    }
    const size_t k = spec_acc_rows(&s_ls_acc, dst, max_rows);
    xSemaphoreGive(s_ls_mutex);
    return k;
}

extern "C" bool board_lora_lent(void)
{
    return s_lora_lent;
}

extern "C" bool board_lora_lent_from_mesh(void)
{
    return s_lora_lent && s_lent_from_mesh;
}

extern "C" bool board_imu_sleep(bool sleep)
{
    if (!imu_lock()) {
        return false;
    }
    bool ok = true;
#if BOARD_IS_BASE
    /* Whichever part the driver found; for the QMI8658 + QMC6309 pair it
     * sleeps both and rolls back a half-wake. */
    ok = Driver::GetInstance().SetImuSleep(sleep);
#else
    auto &d = Driver::GetInstance();
    if (sleep) {
        /* Unsubscribe before suspending, the way LILYGO's HAL does, so the
         * FIFO does not wake to a backlog of stale samples. */
        if (s_bhi_configured && d.chip().bhi260ap) {
            ok &= d.chip().bhi260ap->ConfigureSensor(BHY2_SENSOR_ID_ACC_PASS, 0.0f, 0);
            ok &= d.chip().bhi260ap->ConfigureSensor(BHY2_SENSOR_ID_GYRO_PASS, 0.0f, 0);
        }
        s_bhi_configured = false;
    }
    ok &= d.SetBhi260apSleep(sleep);
    ok &= d.SetQmc6309Sleep(sleep);
#endif
    /* A field from before the sleep is not a reading of where it points now. */
    s_mag_have = false;
    imu_unlock();
    return ok;
}

/* KEEP THE DW-GDMA CLOCKED WHILE THE PANEL IS DELETED.
 *
 * The DPI panel streams its framebuffer through a DW-GDMA channel, normally
 * the only one. ESP-IDF 5.5.5's channel_destroy() (esp_hw_support/dma/dw_gdma.c)
 * releases the group first -- which gates the block's bus clock when the last
 * channel goes -- and frees the channel's interrupt after. That interrupt is
 * shared, so any other source on its line that fires in between makes
 * shared_intr_isr() read the DW-GDMA status register with the clock off: a load
 * access fault that cuts the shutdown short. A second channel keeps the group,
 * and so the clock, alive. It never transfers and has no interrupt of its own.
 *
 * It is never given back: every caller goes on to a reset or to deep sleep, and
 * deleting it would only move the gating to a later point. With the clock on,
 * esp_restart() aborts the block's channels itself. */
static void dw_gdma_hold_clock(void)
{
    static dw_gdma_channel_handle_t s_hold = nullptr;
    if (s_hold != nullptr) {
        return;
    }
    dw_gdma_channel_alloc_config_t cfg = {};
    cfg.src.role = DW_GDMA_ROLE_MEM;
    cfg.src.num_outstanding_requests = 1;
    cfg.dst.role = DW_GDMA_ROLE_MEM;
    cfg.dst.num_outstanding_requests = 1;
    cfg.flow_controller = DW_GDMA_FLOW_CTRL_SELF;
    const esp_err_t err = dw_gdma_new_channel(&cfg, &s_hold);
    if (err != ESP_OK) {
        /* Shutting down without it is what matters more. */
        ESP_LOGW(TAG, "power off: DW-GDMA clock not held (%s)", esp_err_to_name(err));
    }
}

extern "C" bool board_prepare_power_off(void)
{
    /* PrepareDriversForPowerOff() deinitialises the backlight, touch, screen, haptics, codec, IMU, GNSS and radio, cuts the
     * camera, co-processor and Ethernet rails, unmounts the card, and drives
     * every reset and enable line to a safe level before dropping LDO 3 and 4.
     * That last part is why this belongs on the power button rather than being
     * left to the rails going away on their own -- an unmounted card is a card
     * that survives. */
    auto &d = Driver::GetInstance();
#if BOARD_HAS_AXP517_PMU
#if BOARD_IS_V2
    if (!board_usb_power_shutdown()) {
        return false;
    }
#endif
    /* Stop the battery worker before the driver releases the PMU's I2C bus. */
    if (!board_axp517_battery_stop()) {
        return false;
    }
    board_front_led_quiesce();
#endif
    s_card_closing = true;
    s_screen_closing = true;
    if (!flush_wait()) {
        ESP_LOGW(TAG, "power off: a flush never completed");
    }
    dw_gdma_hold_clock();
    bool ok = d.PrepareDriversForPowerOff();
#if BOARD_IS_V2 || BOARD_IS_AIR
    /* THE 3V3 RAIL IS OURS TO CUT, and it has to be cut last. DeinitPower()
     * leaves the peripherals' 3.3 V enable alone and Set3v3PowerEnabled() is
     * the application's, because cutting the rail alone is not enough: every
     * signal line still driven from the P4 back-powers the chips through their
     * protection diodes, they never fully reset, and an I2C part can come back
     * locked. So, as LILYGO's own firmware does: put the GPIOs into their
     * isolated sleep state -- high impedance, no pulls -- and then drop the
     * rail. The enable pin has an external pull-down, so it stays off through
     * deep sleep without a hold. Unmeasured on V2 and the AIR. */
    esp_sleep_config_gpio_isolate();
    esp_sleep_enable_gpio_switch(true);
    ok &= d.Set3v3PowerEnabled(false);
#endif
    return ok;
}

/* LET THE CACHE FINISH BEFORE THE OTHER CORE IS RESET.
 *
 * esp_restart() resets the other core wherever it is and then writes the L1
 * cache back. A core reset inside esp_cache_msync() leaves the cache's sync
 * registers refusing the next write, so Cache_WriteBack_All()'s first one
 * (CACHE_SYNC_MAP, 0x3ff1009c) is a store access fault and the restart ends as
 * a panic. It is the reset that does it: the same write next to a running or a
 * stalled sync is fine (V1). Every esp_cache_msync() runs under one IDF
 * spinlock, so taking it waits for the sync in flight and keeps the next from
 * starting. It is never released: what follows is a reset.
 *
 * It has to be the LAST shutdown handler, because it leaves interrupts off and
 * ESP-IDF's own handler, esp_sync_timekeeping_timers(), takes a mutex, which
 * aborts there if the other core holds it. Handlers run from the last slot to
 * the first and a registration takes the first free one, so IDF's gives up its
 * slot to ours and is registered again behind it. */
static void hold_cache_sync(void)
{
    esp_cache_sync_ops_enter_critical_section();
}

static void restart_after_cache_sync(void)
{
    const bool moved = esp_unregister_shutdown_handler(esp_sync_timekeeping_timers) == ESP_OK;
    if (esp_register_shutdown_handler(hold_cache_sync) != ESP_OK) {
        ESP_LOGW(TAG, "restart: cache sync not held");
    }
    if (moved && esp_register_shutdown_handler(esp_sync_timekeeping_timers) != ESP_OK) {
        ESP_LOGW(TAG, "restart: clock not carried over");
    }
    esp_restart();
}

/* A RESTART THAT TAKES THE POWER AWAY, where the board can. See board.h.
 *
 * 5 s is LILYGO's number and it is a discharge time, not a guess at boot
 * time: with the rail cut and every line high-impedance, it is how long their
 * boards need for the parts that otherwise lock up after a warm reset. */
extern "C" void board_restart(void)
{
#if BOARD_IS_V2 || BOARD_IS_AIR
    static constexpr uint64_t kDischargeUs = 5ULL * 1000 * 1000;

    /* A DEEP-SLEEP WAKE CAN SKIP THE BOOTLOADER'S OTA DECISIONS, so an image
     * that is still on probation, or a boot partition that was just switched,
     * goes through a real reset -- otherwise a bad update would never be
     * rolled back, and a good one might not be the one that starts. */
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    const bool pending_verify = running != nullptr &&
                                esp_ota_get_state_partition(running, &state) == ESP_OK &&
                                state == ESP_OTA_IMG_PENDING_VERIFY;
    const bool switched = running != nullptr && boot != nullptr && running->address != boot->address;

    if (pending_verify || switched) {
        ESP_LOGI(TAG, "restart: OTA state needs the bootloader -- plain reset");
    } else if (esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL) == ESP_OK &&
               esp_sleep_enable_timer_wakeup(kDischargeUs) == ESP_OK && board_prepare_power_off()) {
        ESP_LOGI(TAG, "restart: rails down, GPIOs isolated -- 5 s deep sleep");
        esp_deep_sleep_start();
    } else {
        /* Half-prepared is still better rebooted than left: the software
         * reset brings every driver back up from scratch. */
        ESP_LOGE(TAG, "restart: power-cycle preparation failed -- plain reset");
    }
#else
    /* V1 CANNOT CUT ITS 3V3 (the driver keeps kPowerEn3v3 on, a hardware
     * limit), but a warm reset with every peripheral still running is not safe
     * either. MEASURED on V1: about one esp_restart() in twelve never got past
     * the panel's bring-up -- the DSI host's read of the panel ID waits for ever
     * in panel_io_dbi_rx_param(), the task watchdog fires on every period and
     * the screen stays dark until the reset button. The panel and its reset
     * line live on the XL9535, which a P4 reset does not touch, so they came
     * back in whatever state the running system left them. Shutting the
     * drivers down first -- screen deinitialised, its reset held low -- gives
     * the next boot the same panel a power-on does. A failure on the way down
     * still restarts. */
    if (!board_prepare_power_off()) {
        ESP_LOGE(TAG, "restart: driver shutdown incomplete -- restarting anyway");
    }
#endif
    restart_after_cache_sync();
}

/* The scanner's yield hook. A code scan is a long compute run -- twenty
 * seconds on a cluttered frame -- and pinned to a core it starves the idle
 * task, which is what the task watchdog kept reporting: "IDLE1 (CPU 1)" with
 * "CPU 1: cam_scan" holding it. One tick between decode attempts costs the
 * scan nothing it will notice and gives the system its core back.
 *
 * THROTTLED, SO THE SCANNER CAN CALL IT AS OFTEN AS IT LIKES. Between decode
 * attempts was not often enough: qr_refine() scores a few hundred candidate
 * grids, each up to tens of milliseconds, and the watchdog caught cam_scan in
 * grid_sharpness() on a cluttered scene (V1). The scanner now
 * calls this per grid; it only sleeps once 50 ms have gone by. In 32-bit
 * milliseconds because two scanners can overlap for a moment, and a word is
 * read and written whole. */
extern "C" void codes_yield(void)
{
    static volatile uint32_t last_ms;
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (now - last_ms < 50) {
        return;
    }
    vTaskDelay(1);
    last_ms = (uint32_t)(esp_timer_get_time() / 1000);
}
