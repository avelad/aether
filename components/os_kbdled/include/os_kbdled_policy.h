/*
 * os_kbdled_policy — what the three keyboard LEDs should show, as a pure
 * function of what the radios and the modifiers are doing and of the time.
 *
 * Portable on purpose (no board, no FreeRTOS) so it is host-tested:
 * test/host/test_kbdled_policy.c. os_kbdled.c is the part that samples the
 * board and writes the answer to the XL9555.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_KBDLED_RADIO = 0,   /* default: one LED per chip on the accessory */
    OS_KBDLED_KEYS,        /* Caps Lock, Fn, Alt                          */
    OS_KBDLED_OFF,
    OS_KBDLED_MODE_COUNT,
} os_kbdled_mode_t;

/* Same values as board_radio_state_t; restated so this header needs no board. */
typedef enum {
    OS_KBDLED_R_IDLE = 0,
    OS_KBDLED_R_LISTEN,
    OS_KBDLED_R_TX,
} os_kbdled_radio_t;

/* LED index, left to right on the accessory -- and its colour, which is what
 * decided the mapping: red is Sub-GHz because a CC1101 replay is the thing
 * most worth noticing. */
enum { OS_KBDLED_GREEN = 0, OS_KBDLED_RED = 1, OS_KBDLED_ORANGE = 2 };

/* A wink is the base state inverted for WINK_MS, and a new one cannot start
 * until WINK_PERIOD_MS after the last began. Without that floor a remote held
 * down -- which decodes every ~100 ms -- would keep the LED dark for as long
 * as it was held, which reads as "the radio stopped". With it, it reads as a
 * steady ~2 Hz flicker, clearly slower than transmitting. */
#define OS_KBDLED_WINK_MS        100u
#define OS_KBDLED_WINK_PERIOD_MS 500u
/* Transmitting blinks at 5 Hz, and a burst is shown for at least TX_HOLD_MS:
 * a short replay is over well inside one poll of the service. */
#define OS_KBDLED_TX_HALF_MS     100u
#define OS_KBDLED_TX_HOLD_MS     600u

typedef struct {
    os_kbdled_radio_t state[3];   /* per LED: NFC, Sub-GHz, 2.4 GHz */
    uint32_t          events[3];  /* free-running counters          */
    bool              caps, fn, alt;
    bool              screen_on;
} os_kbdled_input_t;

typedef struct {
    bool     primed;
    uint32_t last_events[3];
    uint32_t wink_at[3];
    bool     winking[3];
    uint32_t tx_until[3];
    bool     tx_seen[3];
} os_kbdled_policy_t;

void os_kbdled_policy_reset(os_kbdled_policy_t *p);

/* Bit i set = LED i on. `now_ms` is any monotonic millisecond clock; it may
 * wrap. Call it steadily -- it is where events are noticed, and it keeps
 * noticing them in every mode, so switching to RADIO or waking the screen does
 * not replay a wink for something that happened while nobody could see it. */
uint8_t os_kbdled_policy_step(os_kbdled_policy_t *p, os_kbdled_mode_t mode,
                              const os_kbdled_input_t *in, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
