#include "os_audio.h"

#include "board.h"
#include "nvs.h"

#define OS_AUDIO_DEFAULT_VOLUME 60

static int         s_volume = OS_AUDIO_DEFAULT_VOLUME;
static os_ringer_t s_ringer = OS_RINGER_SOUND;

static void save(const char *key, int32_t v)
{
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, key, v);
        nvs_commit(h);
        nvs_close(h);
    }
}
static int32_t load(const char *key, int32_t fallback)
{
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READONLY, &h) != ESP_OK) return fallback;
    int32_t v = fallback;
    nvs_get_i32(h, key, &v);
    nvs_close(h);
    return v;
}

void os_audio_init(void)
{
    s_volume = load("vol", OS_AUDIO_DEFAULT_VOLUME);
    if (s_volume < 0) s_volume = 0;
    if (s_volume > 100) s_volume = 100;
    int32_t r = load("ring", OS_RINGER_SOUND);
    s_ringer = (r >= 0 && r < OS_RINGER_COUNT) ? (os_ringer_t)r : OS_RINGER_SOUND;
    board_set_volume((uint8_t)s_volume);
}

int os_audio_volume(void) { return s_volume; }

void os_audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
    board_set_volume((uint8_t)percent);
    save("vol", percent);
}

os_ringer_t os_audio_ringer(void) { return s_ringer; }

void os_audio_set_ringer(os_ringer_t mode)
{
    if (mode < 0 || mode >= OS_RINGER_COUNT) return;
    s_ringer = mode;
    save("ring", (int32_t)mode);
}

void os_audio_cycle_ringer(void)
{
    os_audio_set_ringer((os_ringer_t)((s_ringer + 1) % OS_RINGER_COUNT));
}

bool os_audio_sound_allowed(void)   { return s_ringer == OS_RINGER_SOUND; }
bool os_audio_vibrate_allowed(void) { return s_ringer != OS_RINGER_SILENT; }
