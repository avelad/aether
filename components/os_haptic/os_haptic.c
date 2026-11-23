#include "os_haptic.h"

#include "board.h"
#include "nvs.h"
#include "os_audio.h"

static bool s_enabled = true;
static bool s_keys = true;
static int s_strength = 60;      /* percent */

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("haptic", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "en", s_enabled ? 1 : 0);
        nvs_set_i32(h, "keys", s_keys ? 1 : 0);
        nvs_set_i32(h, "str", s_strength);
        nvs_commit(h);
        nvs_close(h);
    }
}

void os_haptic_init(void)
{
    nvs_handle_t h;
    if (nvs_open("haptic", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "en", &v) == ESP_OK) {
            s_enabled = v != 0;
        }
        if (nvs_get_i32(h, "keys", &v) == ESP_OK) {
            s_keys = v != 0;
        }
        if (nvs_get_i32(h, "str", &v) == ESP_OK && v >= 0 && v <= 100) {
            s_strength = v;
        }
        nvs_close(h);
    }
}

bool os_haptic_available(void)
{
    return board_haptic_available();
}

/* Silent means silent: no sound and no buzz. */
static bool allowed(void)
{
    return s_enabled && os_audio_vibrate_allowed() && board_haptic_available();
}

static uint8_t gain_for(int scale_pct)
{
    int g = s_strength * scale_pct / 100;          /* strength then per-effect */
    g = g * 255 / 100;
    if (g < 0) {
        g = 0;
    }
    if (g > 255) {
        g = 255;
    }
    return (uint8_t)g;
}

void os_haptic_tick(void)
{
    if (!allowed() || !s_keys) {
        return;
    }
    board_haptic_play(BOARD_HAPTIC_TICK, gain_for(55));   /* keys stay subtle */
}

void os_haptic_click(void)
{
    if (!allowed()) {
        return;
    }
    board_haptic_play(BOARD_HAPTIC_CLICK, gain_for(80));
}

void os_haptic_alert(void)
{
    if (!allowed()) {
        return;
    }
    board_haptic_play(BOARD_HAPTIC_ALERT, gain_for(100));
}

bool os_haptic_enabled(void)
{
    return s_enabled;
}
void os_haptic_set_enabled(bool on)
{
    s_enabled = on;
    save();
}
bool os_haptic_keys_enabled(void)
{
    return s_keys;
}
void os_haptic_set_keys_enabled(bool on)
{
    s_keys = on;
    save();
}
int os_haptic_strength(void)
{
    return s_strength;
}
void os_haptic_set_strength(int pct)
{
    if (pct < 0) {
        pct = 0;
    }
    if (pct > 100) {
        pct = 100;
    }
    s_strength = pct;
    save();
}
