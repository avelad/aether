#include "os_kbdled.h"

#include "board.h"
#include "os_power.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "os_kbdled";
static const char *NVS_NS = "kbdled";

/* 25 ms: fine enough for the 100 ms wink and the 5 Hz blink to come out even,
 * and it costs nothing when nothing changes -- the getters are a few loads and
 * the bus is only touched on a change. */
#define TICK_MS 25
/* With no keyboard there are no LEDs to drive, so the task only has to notice
 * one arriving. The AIR never carries the accessory at all. */
#define ABSENT_MS 500
/* After a failed write, leave the bus alone for a second. The expander is
 * shared, and a failure means somebody else had it. */
#define BACKOFF_TICKS (1000 / TICK_MS)
#define UNKNOWN       0xFFu

static volatile os_kbdled_mode_t s_mode = OS_KBDLED_RADIO;
static bool s_started;

static void nvs_put(int32_t v)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, "mode", v);
    nvs_commit(h);
    nvs_close(h);
}

static int32_t nvs_get(int32_t fallback)
{
    nvs_handle_t h;
    int32_t v = fallback;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return fallback;
    }
    if (nvs_get_i32(h, "mode", &v) != ESP_OK) {
        v = fallback;
    }
    nvs_close(h);
    return v;
}

static os_kbdled_radio_t radio_of(board_radio_state_t s)
{
    switch (s) {
    case BOARD_RADIO_LISTENING:
        return OS_KBDLED_R_LISTEN;
    case BOARD_RADIO_TRANSMITTING:
        return OS_KBDLED_R_TX;
    default:
        return OS_KBDLED_R_IDLE;
    }
}

static void led_task(void *arg)
{
    (void)arg;
    os_kbdled_policy_t pol;
    os_kbdled_policy_reset(&pol);
    /* What the LEDs were last told. UNKNOWN whenever that cannot be trusted --
     * at boot (the expander's power-on state is not ours), after a failed
     * write, and while the accessory is away (a new one knows nothing). */
    uint8_t written = UNKNOWN;
    int backoff = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(board_keyboard_present() ? TICK_MS : ABSENT_MS));

        os_kbdled_input_t in = {0};
        board_radio_state_t st;
        st = board_nfc_activity(&in.events[OS_KBDLED_GREEN]);
        in.state[OS_KBDLED_GREEN] = radio_of(st);
        st = board_subghz_activity(&in.events[OS_KBDLED_RED]);
        in.state[OS_KBDLED_RED] = radio_of(st);
        st = board_nrf_activity(&in.events[OS_KBDLED_ORANGE]);
        in.state[OS_KBDLED_ORANGE] = radio_of(st);
        const uint8_t mods = board_keyboard_modifiers();
        in.caps = mods & BOARD_MOD_CAPS;
        in.fn = mods & BOARD_MOD_FN;
        in.alt = mods & BOARD_MOD_ALT;
        in.screen_on = os_power_screen_is_on();

        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        const uint8_t want = os_kbdled_policy_step(&pol, s_mode, &in, now);

        /* board_keyboard_present(), not _attached(): the attach line doubles
         * as the matrix's interrupt and reads "gone" while a key is pending. */
        if (!board_keyboard_present()) {
            written = UNKNOWN;
            continue;
        }
        if (backoff > 0) {
            backoff--;
            continue;
        }
        if (want == written) {
            continue;
        }

        bool ok = true;
        for (int i = 0; i < 3; i++) {
            const bool on = want & (1u << i);
            if (written != UNKNOWN && on == (bool)(written & (1u << i))) {
                continue;
            }
            if (!board_set_keyboard_led(i, on)) {
                ok = false;
            }
        }
        if (ok) {
            written = want;
        } else {
            written = UNKNOWN;
            backoff = BACKOFF_TICKS;
            ESP_LOGW(TAG, "LED write failed; retrying in 1 s");
        }
    }
}

void os_kbdled_init(void)
{
    if (s_started) {
        return;
    }
    const int32_t m = nvs_get(OS_KBDLED_RADIO);
    s_mode = (m >= 0 && m < OS_KBDLED_MODE_COUNT) ? (os_kbdled_mode_t)m : OS_KBDLED_RADIO;
    /* 3 KB is plenty: the policy is a few dozen bytes and there is no
     * formatting except the one warning. Priority 2, under everything that
     * owns a radio -- a late LED is harmless, a late radio worker is not. */
    if (xTaskCreate(led_task, "kbdled", 3072, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "task would not start");
        return;
    }
    s_started = true;
}

void os_kbdled_set_mode(os_kbdled_mode_t mode)
{
    if ((int)mode < 0 || (int)mode >= OS_KBDLED_MODE_COUNT) {
        return;
    }
    if (mode == s_mode) {
        return;
    }
    s_mode = mode;
    nvs_put((int32_t)mode);
}

os_kbdled_mode_t os_kbdled_mode(void)
{
    return s_mode;
}
