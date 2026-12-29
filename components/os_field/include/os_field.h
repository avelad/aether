/*
 * os_field — where something is typed: a field, and the search over a list.
 *
 * One look for all of them, 96 px high, with its name over it and its border in
 * the app's accent while it is being typed in. The kind decides the keyboard,
 * the capitals and whether the text is hidden, so no caller binds it to
 * os_input itself.
 *
 * Both return the textarea: read it with lv_textarea_get_text(), and listen to
 * LV_EVENT_VALUE_CHANGED and LV_EVENT_READY (Enter) on it.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_FIELD_NAME,   /* a name, a message, a description: sentence capitals */
    OS_FIELD_TEXT,   /* taken literally: an address, a file, a key, a user */
    OS_FIELD_NUMBER, /* the numeric keypad */
    OS_FIELD_SECRET, /* hidden, with an eye that shows it */
    OS_FIELD_PIN,    /* digits only, and hidden with no eye */
    OS_FIELD_LONG,   /* prose on several lines */
} os_field_kind_t;

/* `caption`, over the field, may be NULL; `value` too. `max` is in letters, 0 for
 * no limit. The field and its caption are a column, the textarea's parent, as
 * wide as `parent`; in a row they share the width. Hide that parent, not the
 * textarea. */
lv_obj_t *os_field(lv_obj_t *parent, const char *caption, os_field_kind_t kind, const char *value,
    uint32_t max, uint32_t accent);

/* A unit at the end of the field: "MHz". */
void os_field_unit(lv_obj_t *field, const char *unit);

/* What is wrong with it, in red under it, until it is typed in again or this is
 * called with NULL. */
void os_field_error(lv_obj_t *field, const char *why);

/* The search over a list, with a magnifier, and a cross once it holds something.
 * `changed` gets LV_EVENT_VALUE_CHANGED, from the cross too. It has no caption:
 * `hint` says what is searched. */
lv_obj_t *os_search(lv_obj_t *parent, const char *hint, const char *query, uint32_t max, uint32_t accent,
    lv_event_cb_t changed, void *user_data);

#ifdef __cplusplus
}
#endif
