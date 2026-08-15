#include "os_power.h"

#include "board.h"
#include "os_ui.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "nvs.h"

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
static int  s_wake_locks;
static bool s_screen_on = true;
static esp_timer_handle_t s_timer;
static void (*s_wake_cb)(void);

void os_power_set_wake_cb(void (*cb)(void)) { s_wake_cb = cb; }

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

static void set_screen(bool on)
{
    if (on == s_screen_on) return;
    s_screen_on = on;
    board_screen_off(!on);
    /* THE IMU FOLLOWS THE SCREEN. Auto-rotate reads the accelerometer from
     * os_ui continuously, whatever is on screen, so the IMU cannot be slept
     * when "no app needs it" — os_ui always does. What it can be is asleep
     * whenever the screen is: a device in a pocket has nothing to rotate, and
     * this was the one sensor running around the clock for no reader. */
    board_imu_sleep(!on);
    if (on) {
        board_set_brightness((uint8_t)s_brightness);
        if (s_wake_cb != NULL) s_wake_cb();  /* re-lock on wake */
    }
    ESP_LOGI(TAG, "screen %s", on ? "on" : "off");
}

static uint32_t idle_ms(void)
{
    os_ui_lock();
    uint32_t idle = lv_display_get_inactive_time(os_ui_display());
    os_ui_unlock();
    return idle;
}

static void poll_cb(void *arg)
{
    (void)arg;
    uint32_t idle = idle_ms();
    if (s_screen_on) {
        if (s_timeout_s > 0 && s_wake_locks == 0 &&
            idle >= (uint32_t)s_timeout_s * 1000u) {
            set_screen(false);
        }
    } else if (idle < OS_POWER_POLL_MS) {
        /* Fresh input arrived while off — wake up. */
        set_screen(true);
    }
}

esp_err_t os_power_init(void)
{
    s_timeout_s = nvs_load("timeout", OS_POWER_DEFAULT_TIMEOUT_S);
    s_brightness = nvs_load("bright", OS_POWER_DEFAULT_BRIGHTNESS);
    board_set_brightness((uint8_t)s_brightness);

    const esp_timer_create_args_t args = {
        .callback = poll_cb,
        .name = "os_power",
    };
    esp_err_t err = esp_timer_create(&args, &s_timer);
    if (err != ESP_OK) return err;
    return esp_timer_start_periodic(s_timer, OS_POWER_POLL_MS * 1000);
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

void os_power_wake_lock(void)
{
    s_wake_locks++;
    os_power_wake();
}

void os_power_wake_unlock(void)
{
    if (s_wake_locks > 0) s_wake_locks--;
}

void os_power_wake(void)
{
    if (!s_screen_on) set_screen(true);
}

bool os_power_screen_is_on(void) { return s_screen_on; }
