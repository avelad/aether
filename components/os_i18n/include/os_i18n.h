/*
 * os_i18n — string catalogs + runtime language. Each component registers a
 * catalog of {key, translations}; UI text is looked up with os_tr(key), never
 * hardcoded. Missing translations fall back to English, then to the key itself,
 * so partial coverage is safe while the corpus grows.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_LANG_EN,
    OS_LANG_ES,
    OS_LANG_FR,
    OS_LANG_DE,
    OS_LANG_IT,
    OS_LANG_PT,
    OS_LANG_COUNT,
} os_lang_t;

typedef struct {
    const char *key;
    const char *text[OS_LANG_COUNT];  /* NULL entries fall back to English */
} os_i18n_entry_t;

/* Human-readable language names for the Settings picker. */
extern const char *const OS_LANG_LABELS[OS_LANG_COUNT];

/* Load the saved language (call once at boot). */
void os_i18n_init(void);

/* Register a catalog (the array must be static). */
void os_i18n_add(const os_i18n_entry_t *entries, int count);

/* Translate a key into the active language. */
const char *os_tr(const char *key);

/* Change and persist the active language. */
void os_i18n_set_lang(os_lang_t lang);
os_lang_t os_i18n_lang(void);

#ifdef __cplusplus
}
#endif
