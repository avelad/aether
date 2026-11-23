#include "os_kbdled_policy.h"

#include <string.h>

/* "Is `a` still ahead of `now`", correct across the u32 wrap (~49 days). */
static bool before(uint32_t now, uint32_t a)
{
    return (int32_t)(a - now) > 0;
}

void os_kbdled_policy_reset(os_kbdled_policy_t *p)
{
    memset(p, 0, sizeof *p);
}

static bool radio_led(os_kbdled_policy_t *p, int i, const os_kbdled_input_t *in, uint32_t now)
{
    if (in->state[i] == OS_KBDLED_R_TX) {
        p->tx_until[i] = now + OS_KBDLED_TX_HOLD_MS;
        p->tx_seen[i] = true;
    }
    if (p->tx_seen[i] && before(now, p->tx_until[i])) {
        return ((now / OS_KBDLED_TX_HALF_MS) & 1u) == 0;
    }
    p->tx_seen[i] = false;

    const bool base = in->state[i] != OS_KBDLED_R_IDLE;
    if (p->winking[i] && (uint32_t)(now - p->wink_at[i]) < OS_KBDLED_WINK_MS) {
        return !base;
    }
    return base;
}

uint8_t os_kbdled_policy_step(
    os_kbdled_policy_t *p, os_kbdled_mode_t mode, const os_kbdled_input_t *in, uint32_t now)
{
    /* EVENTS FIRST, AND ALWAYS. The first sample only learns the counters:
     * whatever they read at boot is history, not news. */
    for (int i = 0; i < 3; i++) {
        const bool fresh = p->primed && in->events[i] != p->last_events[i];
        p->last_events[i] = in->events[i];
        if (p->winking[i] && (uint32_t)(now - p->wink_at[i]) >= OS_KBDLED_WINK_PERIOD_MS) {
            p->winking[i] = false;
        }
        /* A burst inside the period is folded into the wink already showing. */
        if (fresh && !p->winking[i]) {
            p->winking[i] = true;
            p->wink_at[i] = now;
        }
    }
    p->primed = true;

    if (!in->screen_on) {
        return 0;
    }

    uint8_t out = 0;
    switch (mode) {
    case OS_KBDLED_RADIO:
        for (int i = 0; i < 3; i++) {
            if (radio_led(p, i, in, now)) {
                out |= (uint8_t)(1u << i);
            }
        }
        break;
    case OS_KBDLED_KEYS:
        if (in->caps) {
            out |= 1u << OS_KBDLED_GREEN;
        }
        if (in->fn) {
            out |= 1u << OS_KBDLED_RED;
        }
        if (in->alt) {
            out |= 1u << OS_KBDLED_ORANGE;
        }
        break;
    default:
        break;
    }
    return out;
}
