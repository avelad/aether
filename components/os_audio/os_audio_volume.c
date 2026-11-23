/* V2/AIR adapter: keep V1's compiled source and line tables unchanged. */
#define os_audio_init       os_audio_base_init
#define os_audio_volume     os_audio_base_volume
#define os_audio_set_volume os_audio_base_set_volume
#include "os_audio.c" // NOLINT(bugprone-suspicious-include): this file is that unit, renamed
#undef os_audio_init
#undef os_audio_volume
#undef os_audio_set_volume
#include "os_volume.h"
static bool persist_volume(int percent)
{
    nvs_handle_t handle;
    if (nvs_open("audio", NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t result = nvs_set_i32(handle, "vol", percent);
    if (result == ESP_OK) {
        result = nvs_commit(handle);
    }
    nvs_close(handle);
    return result == ESP_OK;
}
void os_audio_init(void)
{
    os_audio_base_init();
    if (os_volume_supported()) {
        os_volume_init(os_audio_base_volume(), persist_volume);
    }
}
int os_audio_volume(void)
{
    return os_volume_supported() ? os_volume_value() : os_audio_base_volume();
}
void os_audio_set_volume(int percent)
{
    if (os_volume_supported()) {
        os_volume_set(percent);
    } else {
        os_audio_base_set_volume(percent);
    }
}
