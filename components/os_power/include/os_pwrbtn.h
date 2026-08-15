/*
 * os_pwrbtn — the power button's state machine, with no hardware in it.
 *
 * A short press turns the screen off and on; a long press opens the power menu.
 * That is two behaviours from one contact, and the whole difficulty is in the
 * middle: how long is long, when does a bounce stop being a press, and what
 * happens to the press that was already down when the device booted.
 *
 * IT IS A PURE FUNCTION OF (pressed, now_ms) SO IT CAN BE TESTED. There is no
 * GPIO here, no task, and no timer — the caller polls the pin and feeds this.
 * The alternative is a state machine that only runs on a board that has not
 * arrived, which is how the interesting cases go untried.
 *
 * The thresholds are LILYGO's, measured on this hardware rather than guessed
 * (lilygobox-espidf 17a7dd2): 20 ms of poll, 40 ms of debounce, 2 s for long.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_PWRBTN_POLL_MS      20
#define OS_PWRBTN_DEBOUNCE_MS  40
#define OS_PWRBTN_LONG_MS      2000

typedef enum {
    OS_PWRBTN_NONE = 0,
    OS_PWRBTN_SHORT,   /* released before the long threshold */
    OS_PWRBTN_LONG,    /* held past it — fires WHILE STILL HELD, see below */
} os_pwrbtn_event_t;

typedef struct {
    bool     raw;            /* last level seen                     */
    bool     stable;         /* level after debouncing              */
    uint32_t raw_change_ms;  /* when `raw` last flipped             */
    uint32_t press_ms;       /* when the stable press began         */
    bool     long_fired;     /* the long event is already out       */
    bool     ignore;         /* a press that was down at init       */
    bool     started;        /* os_pwrbtn_reset() has been called   */
} os_pwrbtn_t;

/* Start tracking. If the button is ALREADY down — which is exactly what happens
 * when somebody powers the device on by holding it — that press is ignored
 * until it is released. Without this the device boots and immediately offers to
 * shut down, because the press that started it is still there. */
void os_pwrbtn_reset(os_pwrbtn_t *b, bool pressed_now, uint32_t now_ms);

/* Feed one poll. Returns at most one event per call.
 *
 * THE LONG EVENT FIRES WHILE THE FINGER IS STILL DOWN, not on release, and that
 * is the point: the menu appears under the thumb at two seconds, so nobody
 * holds a button wondering whether anything is happening. The release that
 * follows produces nothing. */
os_pwrbtn_event_t os_pwrbtn_poll(os_pwrbtn_t *b, bool pressed, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
