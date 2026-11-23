#include "os_pwrbtn.h"

#include <stddef.h>

/* Wrap-safe elapsed time. The tick counter is 32-bit milliseconds and rolls
 * over every 49.7 days; unsigned subtraction gives the right answer across the
 * wrap, `a - b` compared as signed does not. */
static inline uint32_t since(uint32_t now, uint32_t then)
{
    return now - then;
}

void os_pwrbtn_reset(os_pwrbtn_t *b, bool pressed_now, uint32_t now_ms)
{
    if (b == NULL) {
        return;
    }
    b->raw = b->stable = pressed_now;
    b->raw_change_ms = now_ms;
    b->press_ms = now_ms;
    b->long_fired = false;
    /* A press that is already down at startup is the one that turned the device
     * on. Swallow it until release. */
    b->ignore = pressed_now;
    b->started = true;
}

os_pwrbtn_event_t os_pwrbtn_poll(os_pwrbtn_t *b, bool pressed, uint32_t now_ms)
{
    if (b == NULL) {
        return OS_PWRBTN_NONE;
    }
    if (!b->started) {
        os_pwrbtn_reset(b, pressed, now_ms);
        return OS_PWRBTN_NONE;
    }

    if (pressed != b->raw) {
        b->raw = pressed;
        b->raw_change_ms = now_ms;
        return OS_PWRBTN_NONE;          /* not settled yet */
    }

    /* The level has to hold for the debounce window before it counts. */
    if (pressed == b->stable) {
        /* No edge. The only thing that can happen without one is the long
         * press maturing under a finger that has not moved. */
        if (b->stable && !b->ignore && !b->long_fired && since(now_ms, b->press_ms) >= OS_PWRBTN_LONG_MS) {
            b->long_fired = true;
            return OS_PWRBTN_LONG;
        }
        return OS_PWRBTN_NONE;
    }
    if (since(now_ms, b->raw_change_ms) < OS_PWRBTN_DEBOUNCE_MS) {
        return OS_PWRBTN_NONE;
    }

    b->stable = pressed;

    if (pressed) {                       /* press begins */
        b->press_ms = now_ms;
        b->long_fired = false;
        return OS_PWRBTN_NONE;
    }

    /* Release. */
    if (b->ignore) {
        b->ignore = false;
        return OS_PWRBTN_NONE;
    }
    if (b->long_fired) {
        return OS_PWRBTN_NONE;   /* the menu already opened */
    }
    return OS_PWRBTN_SHORT;
}
