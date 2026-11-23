/* The power button's state machine, on the host, where the awkward cases can
 * actually be produced: a bounce, a press that was already down at boot, and
 * the 49.7-day tick wrap. */
#include "os_pwrbtn.h"

#include <stdio.h>

static int fails;
static void ok(const char *what, int cond)
{
    printf("%s %s\n", cond ? "  ok  " : "  FAIL", what);
    if (!cond) {
        fails = 1;
    }
}

/* Poll from `t0` to `t0+span` at the real interval, returning the first event.
 * Real code polls; a test that jumps straight to the interesting millisecond
 * proves something the device never does. */
static os_pwrbtn_event_t run(os_pwrbtn_t *b, bool pressed, uint32_t t0, uint32_t span, uint32_t *at)
{
    for (uint32_t t = t0; t <= t0 + span; t += OS_PWRBTN_POLL_MS) {
        os_pwrbtn_event_t e = os_pwrbtn_poll(b, pressed, t);
        if (e != OS_PWRBTN_NONE) {
            if (at) {
                *at = t;
            }
            return e;
        }
    }
    return OS_PWRBTN_NONE;
}

static void test_short(void)
{
    os_pwrbtn_t b;
    os_pwrbtn_reset(&b, false, 1000);
    ok("idle produces nothing", run(&b, false, 1000, 500, NULL) == OS_PWRBTN_NONE);

    ok("holding briefly produces nothing yet", run(&b, true, 2000, 300, NULL) == OS_PWRBTN_NONE);
    ok("releasing gives a short press", run(&b, false, 2400, 200, NULL) == OS_PWRBTN_SHORT);
}

static void test_long(void)
{
    os_pwrbtn_t b;
    os_pwrbtn_reset(&b, false, 0);

    uint32_t at = 0;
    os_pwrbtn_event_t e = run(&b, true, 1000, 3000, &at);
    ok("holding gives a long press", e == OS_PWRBTN_LONG);
    /* It must arrive AT the threshold, not on release: the menu appears under
     * the thumb. Debounce shifts the start by up to one window. */
    ok("...at about two seconds, while still held",
        at >= 1000 + OS_PWRBTN_LONG_MS &&
            at <= 1000 + OS_PWRBTN_LONG_MS + OS_PWRBTN_DEBOUNCE_MS + 2 * OS_PWRBTN_POLL_MS);

    ok("...and only once while held", run(&b, true, at + OS_PWRBTN_POLL_MS, 2000, NULL) == OS_PWRBTN_NONE);
    ok("...and the release that follows is not a short press",
        run(&b, false, at + 2200, 500, NULL) == OS_PWRBTN_NONE);
}

static void test_bounce(void)
{
    os_pwrbtn_t b;
    os_pwrbtn_reset(&b, false, 0);

    /* A contact that chatters for less than the debounce window is not a press.
     * This is the case the window exists for, and the one a threshold-only
     * implementation gets wrong. */
    os_pwrbtn_event_t e = OS_PWRBTN_NONE;
    uint32_t t = 1000;
    for (int i = 0; i < 4 && e == OS_PWRBTN_NONE; i++) {
        e = os_pwrbtn_poll(&b, true, t);
        t += OS_PWRBTN_POLL_MS;
        if (e != OS_PWRBTN_NONE) {
            break;
        }
        e = os_pwrbtn_poll(&b, false, t);
        t += OS_PWRBTN_POLL_MS;
    }
    ok("a bounce shorter than the debounce window is not a press", e == OS_PWRBTN_NONE);
}

static void test_held_at_boot(void)
{
    /* Powering the device on by holding the button: that press is still down
     * when the firmware starts. Without swallowing it the device boots and
     * immediately offers to shut down. */
    os_pwrbtn_t b;
    os_pwrbtn_reset(&b, true, 0);

    ok("a press held at boot does not become a long press", run(&b, true, 0, 4000, NULL) == OS_PWRBTN_NONE);
    ok("...nor a short one when it is finally released", run(&b, false, 4200, 300, NULL) == OS_PWRBTN_NONE);
    ok("...and the NEXT press works normally", run(&b, true, 6000, 3000, NULL) == OS_PWRBTN_LONG);
}

static void test_tick_wrap(void)
{
    /* 49.7 days in, the millisecond counter wraps. A long press that straddles
     * the wrap must still be 2 s and not 49 days. */
    const uint32_t near = 0xFFFFFF00u;
    os_pwrbtn_t b;
    os_pwrbtn_reset(&b, false, near);

    uint32_t at = 0;
    os_pwrbtn_event_t e = OS_PWRBTN_NONE;
    for (uint32_t i = 0; i < 300 && e == OS_PWRBTN_NONE; i++) {
        uint32_t t = near + i * OS_PWRBTN_POLL_MS;   /* wraps mid-way, on purpose */
        e = os_pwrbtn_poll(&b, true, t);
        if (e != OS_PWRBTN_NONE) {
            at = t;
        }
    }
    ok("a long press across the 49.7-day wrap still fires", e == OS_PWRBTN_LONG);
    ok("...after about two seconds of it, not instantly",
        (uint32_t)(at - near) >= OS_PWRBTN_LONG_MS && (uint32_t)(at - near) <= OS_PWRBTN_LONG_MS + 200);
}

int main(void)
{
    printf("power button\n");
    test_short();
    test_long();
    test_bounce();
    test_held_at_boot();
    test_tick_wrap();
    printf("power button: %s\n", fails ? "FAILED" : "all checks passed");
    return fails;
}
