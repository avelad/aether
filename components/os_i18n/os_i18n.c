#include "os_i18n.h"

#include <stddef.h>
#include <string.h>

#include "nvs.h"

#define OS_I18N_MAX_CATALOGS 24

const char *const OS_LANG_LABELS[OS_LANG_COUNT] = {
    "English", "Espanol", "Francais", "Deutsch", "Italiano", "Portugues",
};

typedef struct {
    const os_i18n_entry_t *entries;
    int                    count;
} catalog_t;

static catalog_t s_catalogs[OS_I18N_MAX_CATALOGS];
static int       s_catalog_count;
static os_lang_t s_lang = OS_LANG_EN;

/* Core catalog: shell strings. Only EN/ES filled here as a starting point; the
 * rest fall back to English until translated. */
static const os_i18n_entry_t CORE[] = {
    {"app.launcher", {"Aether", "Aether"}},
    {"app.compass",  {"Compass", "Brujula"}},
    {"app.settings", {"Settings", "Ajustes"}},
    {"settings.display",   {"DISPLAY", "PANTALLA"}},
    {"settings.brightness",{"Brightness", "Brillo"}},
    {"settings.screen_off",{"Turn screen off after", "Apagar pantalla tras"}},
    {"settings.rotation",  {"Rotation", "Rotacion"}},
    {"settings.language",  {"Language", "Idioma"}},
    {"settings.info",      {"INFO", "INFO"}},
    {"rotation.auto",      {"Auto", "Auto"}},
};

void os_i18n_add(const os_i18n_entry_t *entries, int count)
{
    if (entries != NULL && count > 0 && s_catalog_count < OS_I18N_MAX_CATALOGS) {
        s_catalogs[s_catalog_count].entries = entries;
        s_catalogs[s_catalog_count].count = count;
        s_catalog_count++;
    }
}

const char *os_tr(const char *key)
{
    if (key == NULL) return "";
    for (int c = 0; c < s_catalog_count; c++) {
        const os_i18n_entry_t *e = s_catalogs[c].entries;
        for (int i = 0; i < s_catalogs[c].count; i++) {
            if (strcmp(e[i].key, key) == 0) {
                const char *t = e[i].text[s_lang];
                if (t != NULL) return t;
                if (e[i].text[OS_LANG_EN] != NULL) return e[i].text[OS_LANG_EN];
                return key;
            }
        }
    }
    return key;  /* unknown key: show it verbatim */
}

void os_i18n_set_lang(os_lang_t lang)
{
    if (lang < 0 || lang >= OS_LANG_COUNT) return;
    s_lang = lang;
    nvs_handle_t h;
    if (nvs_open("i18n", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "lang", (int32_t)lang);
        nvs_commit(h);
        nvs_close(h);
    }
}

os_lang_t os_i18n_lang(void) { return s_lang; }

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
    os_i18n_add(CORE, (int)(sizeof(CORE) / sizeof(CORE[0])));
}
