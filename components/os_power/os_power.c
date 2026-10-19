#include "os_power.h"
#include "os_front_led.h"

#include "board.h"
#include "os_powermenu.h"
#include "os_pwrbtn.h"
#include "os_ui.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "nvs.h"

/* The button task polls a GPIO and lives on a FreeRTOS task, neither of which
 * the simulator has. The state machine it drives is in os_pwrbtn.c, which is
 * portable on purpose and host-tested. */
#ifdef ESP_PLATFORM
#include "driver/gpio.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

static const char *TAG = "os_power";
static const char *NVS_NS = "power";

/* Offered timeouts. Keep in sync with the labels. 0 = never. */
const int OS_POWER_TIMEOUTS[] = {15, 30, 60, 120, 300, 0};
const char *const OS_POWER_TIMEOUT_LABELS[] = {
    "15 s", "30 s", "1 min", "2 min", "5 min", "Never",
};
const int OS_POWER_TIMEOUT_COUNT =
    (int)(sizeof(OS_POWER_TIMEOUTS) / sizeof(OS_POWER_TIMEOUTS[0]));

#define OS_POWER_DEFAULT_TIMEOUT_S  30
#define OS_POWER_DEFAULT_BRIGHTNESS 80
#define OS_POWER_POLL_MS            1000

static int  s_timeout_s = OS_POWER_DEFAULT_TIMEOUT_S;
static int  s_brightness = OS_POWER_DEFAULT_BRIGHTNESS;
/* The keyboard accessory's backlight level. It lives here rather than on the
 * accessory because the accessory can be unplugged, and plugging one back in
 * should restore what it was set to. Default 50: a backlight that is off until
 * somebody finds a slider reads as one that does not work, and unlike the
 * screen there is no other way to discover it has one. */
static int  s_kbd_backlight = 50;
static int  s_wake_locks;
static bool s_screen_on = true;
static lv_timer_t *s_timer;
static void (*s_wake_cb)(void);
static void (*s_sleep_cb)(void);

void os_power_set_wake_cb(void (*cb)(void)) { s_wake_cb = cb; }
void os_power_set_sleep_cb(void (*cb)(void)) { s_sleep_cb = cb; }

static void nvs_save(const char *key, int32_t value)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, key, value);
    nvs_commit(h);
    nvs_close(h);
}

static int32_t nvs_load(const char *key, int32_t fallback)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return fallback;
    int32_t v = fallback;
    nvs_get_i32(h, key, &v);
    nvs_close(h);
    return v;
}

/* Who wants the IMU, and whether it is therefore running. See os_power.h. */
static int  s_imu_holds;
static bool s_imu_awake = true;    /* the driver leaves it asleep; boot syncs it */

static void imu_apply(void)
{
    /* THE IMU IS ASLEEP UNLESS SOMETHING ASKED FOR IT. It used to be kept
     * awake whenever rotation was on Auto, which was most of the time and for
     * nobody's benefit -- the screen's angle is a fixed setting now, so the
     * only reason to spin the accelerometer up is an app that actually reads
     * it, and the Level is the one that does. */
    const bool want = s_screen_on && s_imu_holds > 0;
    if (want == s_imu_awake) return;
    s_imu_awake = want;
    board_imu_sleep(!want);
}

void os_power_imu_hold(void)
{
    s_imu_holds++;
    imu_apply();
}

void os_power_imu_release(void)
{
    if (s_imu_holds > 0) s_imu_holds--;
    imu_apply();
}

/* The tail of waking up, run once the lock screen has actually been drawn. */
static void light_the_panel(void)
{
    board_screen_off(false);
    board_set_brightness((uint8_t)s_brightness);
    /* AND THE KEYBOARD WITH IT. Its backlight is a second lit thing on the same
     * device and there is no reason for it to be on while the screen is dark --
     * it is what tells you the device is asleep from across a desk, and it was
     * burning the battery on an accessory nobody was typing on. */
    board_set_keyboard_backlight((uint8_t)s_kbd_backlight);
}

static void set_screen(bool on)
{
    if (on == s_screen_on) return;
    s_screen_on = on;
#if OS_FRONT_LED_SUPPORTED
    os_front_led_set_screen_on(on);
#endif
    imu_apply();
    /* Gate the touchscreen for exactly as long as the screen is dark, so the
     * tap that wakes the device is consumed rather than delivered — see
     * os_ui_gate_input(). */
    os_ui_gate_input(!on);

    if (on) {
        /* THE STREAM FIRST: screen-off deleted it, and the frame buffer it
         * comes back with holds nothing we drew. Everything is redrawn into
         * it before the panel is lit below. */
        if (board_display_resume()) {
            lv_obj_invalidate(lv_display_get_screen_active(os_ui_display()));
        }
        /* LOCK FIRST, DRAW, THEN LIGHT THE PANEL -- BUT NOT WITH lv_refr_now().
         *
         * Turning the display on before the lock screen exists showed whatever
         * was on it when it went dark, for the instant it took to build and
         * draw. The first attempt closed that gap with lv_refr_now(), and that
         * FROZE THE UI: this function is reached from the touch read callback,
         * which LVGL calls from inside lv_timer_handler(), so lv_refr_now()
         * re-entered LVGL's refresh from within its own handler.
         *
         * os_ui_after_refresh() runs the last step where a refresh has actually
         * finished -- in the task loop, after the handler returns. Same result,
         * no re-entry. */
        if (s_wake_cb != NULL) s_wake_cb();  /* re-lock on wake */
        os_ui_after_refresh(light_the_panel);
    } else {
        board_screen_off(true);
        board_set_keyboard_backlight(0);
        if (s_sleep_cb) s_sleep_cb();
    }
    ESP_LOGI(TAG, "screen %s", on ? "on" : "off");
}

/* AN LVGL TIMER, NOT AN esp_timer -- because of the lock it needs.
 *
 * This poll used to run in the esp_timer task (priority 22) and take
 * os_ui_lock() to read the inactivity time. The UI mutex inherits priority, so
 * whenever LVGL was holding it for long -- a music folder opened, which reads
 * the ID3 tags of every track on the LVGL task -- LVGL ran at 22 until it let
 * go. Audio sits on LVGL's core at priority 5 and could not run at all:
 * measured on V1, 2026-10-07, esp_timer waited 696 ms for the lock, the I2S
 * writer went 218 ms without the CPU, and the speaker fell silent for 664 ms
 * with 1.4 s of decoded music sitting in the ring. Every esp_timer callback in
 * the system stalled with it.
 *
 * On the LVGL task the lock is already held and nothing waits for it. A busy
 * frame now only delays the poll, which is harmless for a once-a-second
 * screen timeout. */
static void poll_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t idle = lv_display_get_inactive_time(os_ui_display());
    if (s_screen_on) {
        if (s_timeout_s > 0 && s_wake_locks == 0 &&
            idle >= (uint32_t)s_timeout_s * 1000u) {
            set_screen(false);
        }
    }
    /* Waking is no longer this poll's job: gated input never reaches LVGL, so
     * its inactivity timer does not move and there is nothing here to see. The
     * touch driver calls on_touch_while_off() the moment a finger lands. */

    /* Catches the rotation lock being toggled, which os_ui does not report. */
    imu_apply();
}

/* Runs on the LVGL task, from os_ui's read callback. */
static void on_touch_while_off(void)
{
    if (!s_screen_on) {
        set_screen(true);
        /* AND THE CLOCK STARTS AGAIN, or the screen goes straight back off.
         *
         * Input is gated while the screen is dark, so this touch never reaches
         * LVGL and its inactivity timer keeps counting from whenever the user
         * last touched anything -- which is already past the timeout, or the
         * screen would not have slept. The next poll therefore turned it right
         * back off: one tap lit the lock screen and lost it, two taps worked,
         * because the second one arrived with the screen on and reset the
         * counter the ordinary way. */
        os_ui_lock();
        lv_display_trigger_activity(os_ui_display());
        os_ui_unlock();
    }
}

esp_err_t os_power_init(void)
{
    s_timeout_s = nvs_load("timeout", OS_POWER_DEFAULT_TIMEOUT_S);
    s_brightness = nvs_load("bright", OS_POWER_DEFAULT_BRIGHTNESS);
    s_kbd_backlight = nvs_load("kbdbl", 50);
    /* And push it at an accessory that is already attached. board_init() runs
     * first and leaves the output parked low, so without this a keyboard that
     * was plugged in at boot comes up dark whatever the setting says. */
    board_set_keyboard_backlight((uint8_t)s_kbd_backlight);
    board_set_brightness((uint8_t)s_brightness);

    /* APPLY THE BOOT STATE, DO NOT ASSUME IT.
     *
     * s_screen_on starts true and set_screen() early-returns when the state
     * already matches, so at boot nothing ever pushed that state at the
     * hardware — brightness above was the only part being applied explicitly.
     *
     * The IMU was not, and the driver's InitIcm20948() deliberately ends with
     * SetSleep(true). So the device booted with the accelerometer and the
     * magnetometer asleep: no compass, no level, no auto-rotate, until the
     * screen timed out and was woken by hand. s_imu_awake starts true precisely
     * so this first call disagrees with it and something is actually sent. */
    s_imu_awake = true;
    imu_apply();
    os_ui_set_activity_cb(on_touch_while_off);

    os_ui_lock();
    s_timer = lv_timer_create(poll_cb, OS_POWER_POLL_MS, NULL);
    os_ui_unlock();
    return s_timer ? ESP_OK : ESP_ERR_NO_MEM;
}

void os_power_set_screen_timeout(int seconds)
{
    if (seconds < 0) seconds = 0;
    s_timeout_s = seconds;
    nvs_save("timeout", seconds);
}

int os_power_screen_timeout(void) { return s_timeout_s; }

void os_power_set_brightness(int percent)
{
    if (percent < 5) percent = 5;      /* never fully dark via the slider */
    if (percent > 100) percent = 100;
    s_brightness = percent;
    board_set_brightness((uint8_t)percent);
    nvs_save("bright", percent);
    os_power_wake();
}

int os_power_brightness(void) { return s_brightness; }

/* --- the keyboard accessory's own backlight ------------------------------
 *
 * It lives beside the screen's because it is the same kind of setting and has
 * the same home in NVS -- and because the accessory can be unplugged, so the
 * LEVEL has to survive somewhere that is not the accessory. Plugging one in
 * should restore what it was set to, not start from nothing.
 *
 * DEFAULT 50, not 0. A keyboard whose backlight is off until somebody finds a
 * slider looks like a keyboard whose backlight does not work; and unlike the
 * screen there is no other way to discover that it has one. */
void os_power_set_kbd_backlight(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_kbd_backlight = percent;
    board_set_keyboard_backlight((uint8_t)percent);
    nvs_save("kbdbl", percent);
}

int os_power_kbd_backlight(void) { return s_kbd_backlight; }

void os_power_kbd_apply(void)
{
    /* Called when an accessory has just come up, and cheap enough to call on a
     * tick: the board layer refuses when there is nothing attached. */
    board_set_keyboard_backlight((uint8_t)s_kbd_backlight);
}

void os_power_wake_lock(void)
{
    s_wake_locks++;
    os_power_wake();
}

void os_power_wake_unlock(void)
{
    if (s_wake_locks > 0) s_wake_locks--;
    /* THE COUNTDOWN RESTARTS WHEN THE HOLD ENDS, not from whenever the screen
     * was last touched.
     *
     * Idle time is LVGL's inactivity counter, and only input resets it -- so a
     * hold released after ten untouched minutes in the Compass handed back a
     * screen that was already ten minutes idle and went dark immediately. The
     * user's timeout is meant to start counting when they stop looking at the
     * thing that was holding it. */
    if (s_wake_locks == 0) {
        /* Guarded like every other lv_* call here, and unlike this one, which
         * was the single exception in the file -- os_power_wake() three lines
         * below makes the identical call under the lock. A wake lock is
         * released wherever the holder finishes, and the recorder and the
         * stopwatch release theirs off the LVGL task. */
        os_ui_lock();
        lv_display_trigger_activity(os_ui_display());
        os_ui_unlock();
    }
}

void os_power_wake(void)
{
    /* Under the UI lock: waking re-creates the display stream LVGL flushes
     * into, and an alarm or a notification wakes from its own task. */
    os_ui_lock();
    if (!s_screen_on) set_screen(true);
    /* THE SECOND HALF OF WHAT THE HEADER PROMISES: "force the screen on and
     * reset the idle timer". It only ever did the first, so anything that woke
     * the device without a finger -- an alarm, a notification -- got a screen
     * that was already past its timeout and went dark at the next poll. */
    lv_display_trigger_activity(os_ui_display());
    os_ui_unlock();
}

bool os_power_screen_is_on(void) { return s_screen_on; }

/* --- the power button ---------------------------------------------------- */
#ifdef ESP_PLATFORM

/* V1'S NUMBER STILL NEEDS THE SCHEMATIC.
 *
 * The T-Display-P4's power key is not on the XL9535 expander — its pins are all
 * accounted for in device/t_display_p4/v1/config.h (t_display_p4_config.h
 * before driver 2.3.0) and none of them is a key — so it is a
 * plain GPIO, and the schematics in hardware/ are what say which. A text search
 * of those PDFs does not find it, because their net labels are placed
 * graphically; somebody has to read the sheet.
 *
 * Everything else here is written so that only this constant changes when they
 * do, and the state machine it feeds is host-tested without any of it.
 *
 * -1 disables the task rather than polling a pin nobody has confirmed. A wrong
 * guess here does not fail loudly: it reads whatever that pin happens to be and
 * opens the power menu when somebody touches a header. */
#ifndef OS_POWER_BUTTON_GPIO
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2) || \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
/* V2 and AIR both declare button::kPower = 11. LILYGO's own HAL configures
 * a pulled-up input and reads low as pressed on both (lilygobox-espidf
 * 1bf385b, each board's power.cpp). Neither board has been measured here. */
#define OS_POWER_BUTTON_GPIO 11
#else
#define OS_POWER_BUTTON_GPIO (-1)
#endif
#endif
/* V2/AIR's reference HAL reads their power key as active-low. */
#ifndef OS_POWER_BUTTON_ACTIVE_LOW
#define OS_POWER_BUTTON_ACTIVE_LOW 1
#endif

#if OS_POWER_BUTTON_GPIO >= 0
static void pwrbtn_task(void *arg)
{
    (void)arg;
    const gpio_num_t pin = (gpio_num_t)OS_POWER_BUTTON_GPIO;

    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << OS_POWER_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = OS_POWER_BUTTON_ACTIVE_LOW ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = OS_POWER_BUTTON_ACTIVE_LOW ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);

    os_pwrbtn_t btn;
    bool down = (gpio_get_level(pin) == 0) == (OS_POWER_BUTTON_ACTIVE_LOW != 0);
    os_pwrbtn_reset(&btn, down, (uint32_t)(esp_timer_get_time() / 1000));

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(OS_PWRBTN_POLL_MS));
        down = (gpio_get_level(pin) == 0) == (OS_POWER_BUTTON_ACTIVE_LOW != 0);
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

        switch (os_pwrbtn_poll(&btn, down, now)) {
        case OS_PWRBTN_SHORT:
            /* The screen, and nothing else. If the menu is open, a short press
             * is how you get rid of it — the same button that opened it. */
            os_ui_lock();
            if (os_powermenu_is_open()) os_powermenu_close();
            else if (os_power_screen_is_on()) set_screen(false);
            else os_power_wake();
            os_ui_unlock();
            break;
        case OS_PWRBTN_LONG:
            /* Wake first: a long press in a pocket should not open a menu onto
             * a dark screen and then act on the next thing that touches it. */
            os_ui_lock();
            os_power_wake();
            os_powermenu_open();
            os_ui_unlock();
            break;
        default:
            break;
        }
    }
}

#endif

void os_power_button_start(void)
{
#if OS_POWER_BUTTON_GPIO < 0
    ESP_LOGW(TAG, "power button GPIO unknown — see hardware/README.md; "
                  "long-press menu disabled");
#else
    xTaskCreatePinnedToCore(pwrbtn_task, "pwrbtn", 3072, NULL, 5, NULL, 1);
#endif
}
#else
void os_power_button_start(void)
{
    /* The simulator has no button. `--shot power` opens the menu directly. */
}
#endif
