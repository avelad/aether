/*
 * os_i18n — the system only owns the *current language*. Each app keeps its own
 * strings and looks them up with os_i18n_lang(); the OS does not hold a central
 * catalog. Changing the language persists it and restarts the device (cold
 * switch — no live re-translation), which keeps every app's text handling simple.
 */
#pragma once

#include <stdbool.h>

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

/* Human-readable language names for the Settings picker. */
extern const char *const OS_LANG_LABELS[OS_LANG_COUNT];

/* Load the saved language (call once at boot, before building any UI). */
void os_i18n_init(void);

/* The active language. Apps index their own string tables with this. */
os_lang_t os_i18n_lang(void);

/* Persist a new language. Returns true if it changed (caller then restarts the
 * device to apply it — see os_i18n_apply_restart). */
bool os_i18n_set_lang(os_lang_t lang);

/* Persist `lang` and reboot to apply it. Does not return on success. */
void os_i18n_apply_restart(os_lang_t lang);

#ifdef __cplusplus
}
#endif
