/* os_sort — see os_sort.h. One NVS namespace, one key per app. */
#include "os_sort.h"

#include <stdint.h>

#include "nvs.h"

#define NS "sort"

int os_sort_load(const char *app, int count)
{
    nvs_handle_t h;
    int32_t by = 0;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_i32(h, app, &by) != ESP_OK || by < 0 || by >= count) {
            by = 0;
        }
        nvs_close(h);
    }
    return (int)by;
}

void os_sort_save(const char *app, int by)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, app, by);
        nvs_commit(h);
        nvs_close(h);
    }
}
