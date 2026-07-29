#include "os_svc.h"

#include "nvs.h"

bool os_svc_enabled(const char *key, bool dflt)
{
    nvs_handle_t h;
    int32_t v = 0;
    bool on = dflt;
    if (nvs_open("svc", NVS_READONLY, &h) == ESP_OK) {
        /* Untouched must mean `dflt`, not off — hence the return code rather
         * than a zero-initialised out-parameter. */
        if (nvs_get_i32(h, key, &v) == ESP_OK) on = (v != 0);
        nvs_close(h);
    }
    return on;
}

void os_svc_set_enabled(const char *key, bool on)
{
    nvs_handle_t h;
    if (nvs_open("svc", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, key, on ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
}
