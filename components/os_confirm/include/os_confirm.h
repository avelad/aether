/*
 * os_confirm — the question before something is deleted for good.
 *
 * One look for all of them: what will happen, to what, and Cancel beside the
 * verb, in red. The verb is the action, never "OK".
 *
 * It asks only about what a tap cannot bring back. Taking a favourite off the
 * list needs no question, and neither does the red button a swiped row shows
 * (os_swipe): the swipe was the first of its two steps.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The red button's word, the same one in every app. */
typedef enum {
    OS_CONFIRM_DELETE, /* it is gone from the device */
    OS_CONFIRM_REMOVE, /* it leaves this list; what it stands for stays */
    OS_CONFIRM_FORGET, /* a network, a device, a profile */
    OS_CONFIRM_CLEAR,  /* the contents go, the thing stays */
    OS_CONFIRM_DISCARD, /* what was typed and not saved; question and detail may be NULL.
                         * An editor asks it with os_view_ask() */
    OS_CONFIRM_FORMAT, /* a card: everything on it goes */
} os_confirm_verb_t;

typedef struct {
    const char *question;    /* "Delete this alarm?" */
    const char *name;       /* the thing, as its row shows it; NULL when the question names it */
    const char *detail;     /* what goes with it; NULL is "This cannot be undone." */
    os_confirm_verb_t verb; /* OS_CONFIRM_DELETE when left out */
    void (*yes)(void *arg); /* on the LVGL task, with the question already closed */
    void *arg;
} os_confirm_t;

/* The texts are copied. Closing it any other way is a no, and calls nothing. */
void os_confirm(const os_confirm_t *q);

/* Says that it could not be done, with a Close button. `detail` may be NULL. */
void os_confirm_failed(const char *title, const char *detail);

#ifdef __cplusplus
}
#endif
