/* The keyboard LED policy, against the timings a person would see. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "os_kbdled_policy.h"

#define G (1u << OS_KBDLED_GREEN)
#define R (1u << OS_KBDLED_RED)
#define O (1u << OS_KBDLED_ORANGE)

static os_kbdled_input_t lit(void)
{
    os_kbdled_input_t in;
    memset(&in, 0, sizeof in);
    in.screen_on = true;
    return in;
}

static void test_listen_is_solid(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 0) == 0);
    in.state[OS_KBDLED_GREEN] = OS_KBDLED_R_LISTEN;
    in.state[OS_KBDLED_ORANGE] = OS_KBDLED_R_LISTEN;
    for (uint32_t t = 25; t < 2000; t += 25) {
        assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, t) == (G | O));
    }
}

/* Counters that are already non-zero at boot are history, not news. */
static void test_first_sample_does_not_wink(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_LISTEN;
    in.events[OS_KBDLED_RED] = 41;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 1000) == R);
}

static void test_event_winks_once(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_LISTEN;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 0) == R);
    in.events[OS_KBDLED_RED] = 1;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 25) == 0);   /* dark */
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 100) == 0);
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 125) == R);  /* back */
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 1000) == R);
}

/* A remote held down decodes every ~100 ms. It must read as a flicker, not as
 * the LED going out for as long as the button is held. */
static void test_held_remote_flickers(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_LISTEN;
    os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 0);
    int on = 0, off = 0;
    for (uint32_t t = 25; t <= 3000; t += 25) {
        if (t % 100 == 0) {
            in.events[OS_KBDLED_RED]++;
        }
        if (os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, t) & R) {
            on++;
        } else {
            off++;
        }
    }
    /* ~100 ms dark in every 500: a fifth of the time, give or take a tick. */
    assert(off > 0 && on > 3 * off);
}

/* An event while idle (a write that finished as the task ended) is a flash. */
static void test_idle_event_flashes(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 0);
    in.events[OS_KBDLED_GREEN] = 1;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 25) == G);
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 200) == 0);
}

/* A replay is over inside one poll; it is still shown for TX_HOLD_MS, at 5 Hz. */
static void test_short_tx_is_held_and_blinks(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_TX;
    os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 1000);
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_LISTEN;
    int toggles = 0;
    uint8_t prev = os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 1025);
    for (uint32_t t = 1050; t < 1000 + OS_KBDLED_TX_HOLD_MS; t += 25) {
        const uint8_t cur = os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, t);
        if (cur != prev) {
            toggles++;
        }
        prev = cur;
    }
    assert(toggles >= 4);
    /* And then it is simply listening again. */
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 1000 + OS_KBDLED_TX_HOLD_MS + 50) == R);
}

static void test_keys_mode(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_TX;   /* ignored in this mode */
    assert(os_kbdled_policy_step(&p, OS_KBDLED_KEYS, &in, 0) == 0);
    in.caps = true;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_KEYS, &in, 25) == G);
    in.fn = true;
    in.alt = true;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_KEYS, &in, 50) == (G | R | O));
}

static void test_off_and_screen_off(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    in.state[OS_KBDLED_GREEN] = OS_KBDLED_R_LISTEN;
    in.caps = true;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_OFF, &in, 0) == 0);
    in.screen_on = false;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 25) == 0);
    assert(os_kbdled_policy_step(&p, OS_KBDLED_KEYS, &in, 50) == 0);
    /* An event while dark does not wink on waking, long after. */
    in.events[OS_KBDLED_GREEN] = 7;
    os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 75);
    in.screen_on = true;
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, 5000) == G);
}

static void test_clock_wrap(void)
{
    os_kbdled_policy_t p;
    os_kbdled_policy_reset(&p);
    os_kbdled_input_t in = lit();
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_TX;
    const uint32_t t0 = 0xFFFFFFFFu - 100u;
    os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, t0);
    in.state[OS_KBDLED_RED] = OS_KBDLED_R_IDLE;
    /* Still inside the hold on the far side of the wrap: blinking, not stuck. */
    int lit_n = 0;
    for (uint32_t k = 1; k <= 16; k++) {
        if (os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, t0 + k * 25u) & R) {
            lit_n++;
        }
    }
    assert(lit_n > 0 && lit_n < 16);
    assert(os_kbdled_policy_step(&p, OS_KBDLED_RADIO, &in, t0 + 2000u) == 0);
}

int main(void)
{
    test_listen_is_solid();
    test_first_sample_does_not_wink();
    test_event_winks_once();
    test_held_remote_flickers();
    test_idle_event_flashes();
    test_short_tx_is_held_and_blinks();
    test_keys_mode();
    test_off_and_screen_off();
    test_clock_wrap();
    printf("kbdled policy: ok\n");
    return 0;
}
