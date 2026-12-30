/*
 * os_words — the general texts every app says the same way: the verbs on the
 * buttons, a few states, and the failures that are nobody's in particular.
 *
 *     lv_obj_t *l = os_label(b, os_word(OS_W_CANCEL), &aether_font_26, OS_C_TEXT);
 *
 * Only these. A text that belongs to one app, or the name of a figure (Signal,
 * Battery…), stays in that app's own i18n/: the shell keeps no catalogue.
 *
 * The ids start at OS_W_FIRST, so an app that passes text ids around may mix
 * them with its own, and its T() hands on whatever is not below it.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Card apps carry these numbers: add at the end, never reorder or remove. */
enum {
    OS_W_FIRST = 0x4000, /* clear of any app's own ids */
    OS_W_CANCEL = OS_W_FIRST, /* Cancel */
    OS_W_SAVE, /* Save */
    OS_W_CLOSE, /* Close */
    OS_W_DELETE, /* Delete */
    OS_W_EDIT, /* Edit */
    OS_W_COPY, /* Copy */
    OS_W_SEARCH, /* Search */
    OS_W_TRY_AGAIN, /* Try again */
    OS_W_STOP, /* Stop */
    OS_W_START, /* Start */
    OS_W_INSTALL, /* Install */
    OS_W_DONE, /* Done */
    OS_W_PAUSED, /* Paused */
    OS_W_NOW, /* now */
    OS_W_NOW_CAP, /* Now */
    OS_W_LOADING, /* Loading… */
    OS_W_CONNECTING, /* Connecting… */
    OS_W_NEVER, /* Never */
    OS_W_NO_NAME, /* No name */
    OS_W_NO_CARD, /* No microSD card */
    OS_W_CARD_NOT_MOUNTED, /* microSD not mounted */
    OS_W_NO_MEMORY, /* Not enough memory */
    OS_W_NO_MEMORY_CLOSE_APPS, /* Not enough memory. Close other apps and try again. */
    OS_W_RADIO_FAILED, /* The radio did not answer. Try again. */
    OS_W_CARD_WRITE_FAILED, /* Couldn't write to the card. */
    OS_W_CARD_EXFAT, /* This microSD is exFAT. Format it as FAT32 on a computer. */
    OS_W_END,
    OS_W_COUNT = OS_W_END - OS_W_FIRST,
};

/* The text in the current language. "" for an id that is not one of these. */
const char *os_word(int id);

#ifdef __cplusplus
}
#endif
