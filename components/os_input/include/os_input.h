/* Shared text input: registration is inert; touch, Tab or the physical-only
 * entry policy begins editing. Navigation supplies the current view. */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Navigation scopes exclude fields covered by another view or modal. */
void os_input_set_view(lv_obj_t *root);
void os_input_set_overlay(lv_obj_t *root);
void os_input_focus(lv_obj_t *textarea);

/* Create the shared (hidden) keyboard on the top layer. Call once from the shell. */
void os_input_init(void);

/* Register without focusing. Rebinding changes type without adding handlers. */
void os_input_bind(lv_obj_t *textarea);

/* Like os_input_bind(), but the keyboard opens as a numeric keypad (0-9, ⌫, OK)
 * — for PIN and number fields. */
void os_input_bind_number(lv_obj_t *textarea);

/* Bind a multi-line field (a note body). Same keyboard, except the bottom-right
 * key becomes a newline instead of "done" — dismissing is then the app's job,
 * since a note has no other way to type a line break. Never use this for a PIN
 * or a name field, where a newline is nonsense. */
void os_input_bind_multiline(lv_obj_t *textarea);

/* Opt in a bound name/message field to sentence capitalization (multiline
 * fields opt in by default). Call after binding; rebinding resets the policy.
 * Passwords and numeric fields never capitalize. Only typed letters change;
 * programmatic text and clipboard contents keep their case. */
void os_input_set_autocap(lv_obj_t *textarea, bool enabled);

/* End editing, clear focus and binding, and restore the viewport.
 * Single-line fields do this from their own "done" key;
 * a multiline field has no such key, so its app must offer the control. */
void os_input_hide(void);

/* Optional composer layout. The default shrinks the active view above the
 * keyboard and scrolls its field into view. A composer can reserve overlap
 * itself instead. The callback belongs to the view that registered it and
 * receives zero when the keyboard closes. NULL unregisters. */
void os_input_set_kb_cb(void (*fn)(int32_t height));

/* --- the physical keyboard -----------------------------------------------
 *
 * The expansion-board QWERTY (board_read_key()). It types into the SAME focused
 * field the on-screen keyboard does, which is why it lives here: there is one
 * answer to "where does a character go", and two modules holding it would
 * disagree the first time a screen did something unusual.
 *
 * WHICH KEYBOARDS ARE ALLOWED is a setting, because on a device that has both
 * neither answer is right for everybody: the on-screen one costs half the
 * screen, and the physical one is not there when the accessory is unplugged. */
typedef enum {
    OS_KB_ONSCREEN = 0,   /* the drawn keyboard only; physical keys type nothing */
    OS_KB_PHYSICAL = 1,   /* accessory preferred; virtual fallback when absent */
    OS_KB_BOTH     = 2,   /* default                                             */
} os_kb_mode_t;

void         os_input_set_kb_mode(os_kb_mode_t mode);   /* persisted */
os_kb_mode_t os_input_kb_mode(void);

/* THE TWO KEYS THAT ARE NOT TEXT. The logo key and the microphone key mean
 * something to the OS and nothing to a text field, and os_input cannot call
 * os_core -- os_core already requires this component. So it registers a
 * handler, the same seam os_core_set_aircraft_notifier() uses. NULL unregisters.
 *
 * The callback runs on the LVGL task and is only given key-DOWN. */
void os_input_set_key_action_cb(void (*fn)(int key));

/* A CLAIM ON THE KEYS, for a screen that is not a text field.
 *
 * The lock screen is the case: it has a PIN pad and no textarea, so every
 * routing rule below it -- type into the focused field, logo goes Home -- is
 * wrong while it is up. A sink is asked first and answers whether it took the
 * key; anything it does not take carries on as usual.
 *
 * Exactly one sink, because two things claiming the keyboard at once is a bug
 * rather than a feature. NULL removes it, and whoever sets it must. */
void os_input_set_key_sink(bool (*fn)(int key, char ch));

#ifdef __cplusplus
}
#endif
