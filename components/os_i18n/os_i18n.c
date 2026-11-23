#include "os_i18n.h"

#include <stdbool.h>

#include "esp_system.h"
#include "nvs.h"

const char *const OS_LANG_LABELS[OS_LANG_COUNT] = {
    "English",
    "Español",
    "Français",
    "Deutsch",
    "Italiano",
    "Português",
};

static os_lang_t s_lang = OS_LANG_EN;

os_lang_t os_i18n_lang(void)
{
    return s_lang;
}

void os_i18n_preview_lang(os_lang_t lang)
{
    if (lang >= 0 && lang < OS_LANG_COUNT) {
        s_lang = lang;
    }
}

bool os_i18n_set_lang(os_lang_t lang)
{
    if (lang < 0 || lang >= OS_LANG_COUNT || lang == s_lang) {
        return false;
    }
    s_lang = lang;
    nvs_handle_t h;
    if (nvs_open("i18n", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "lang", (int32_t)lang);
        nvs_commit(h);
        nvs_close(h);
    }
    return true;
}

void os_i18n_init(void)
{
    nvs_handle_t h;
    if (nvs_open("i18n", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = OS_LANG_EN;
        if (nvs_get_i32(h, "lang", &v) == ESP_OK && v >= 0 && v < OS_LANG_COUNT) {
            s_lang = (os_lang_t)v;
        }
        nvs_close(h);
    }
}
