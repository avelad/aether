/*
 * os_ring — the one thing in the OS that rings: the full-screen takeover, the
 * tone that goes through Silent, the buzz, and the screen held on until
 * somebody answers.
 *
 * WHY IT IS ITS OWN COMPONENT. The alarm clock had all of this inside it, and
 * the timer had none of it: it beeped only when the ringer allowed and nothing
 * was playing, and its screen went dark again after the timeout. Copying the
 * alarm's half into the timer would have made two owners of ONE tone — there is
 * a single alert task in os_audio, so dismissing either would have silenced
 * both — and two overlays fighting to stay in front on lv_layer_top(). One owner
 * settles both, and is where "the alarm wins" can be written down once.
 *
 * WHAT IT DOES NOT DO: count. svc_alarms keeps the wall clock and svc_timer the
 * monotonic one, deliberately (see their headers); they only tell this when they
 * start and stop ringing.
 *
 * THREADING. os_ring_raise() and os_ring_clear() are safe from any task and take
 * no UI lock — only os_ring's own mutex, never held while it calls back out.
 * Everything else happens on the LVGL task, in a 200 ms lv_timer: building the
 * screen, the tone, the buzz and the wake hold. That is why a
 * service above LVGL's priority (svc_timer runs at 5) can ring without taking
 * os_ui_lock(), which AGENTS.md forbids for exactly that kind of task.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The number is the priority: a higher one takes the screen and the lower one
 * waits behind it, then rings again when it comes back to the front. */
typedef enum {
    OS_RING_TIMER = 0,
    OS_RING_PAGING = 1,
    OS_RING_MESH  = 2,   /* critical alerts outrank an ordinary page */
    OS_RING_ALARM = 3,
    OS_RING_SOURCES
} os_ring_source_t;

/* What a source shows. Every callback runs on the LVGL task, with no os_ring
 * lock held, so it may read its own service freely. */
typedef struct {
    const char *icon;      /* aether_icons symbol */
    uint32_t    color;     /* the icon's colour */
    uint32_t    action_color; /* 0 keeps the default red primary action */
    bool        message;  /* prose heading and full wrapped body, not digits */
    const char *(*title)(void); /* optional heading above the reading */
    /* The big line (display face, ASCII plus U+2212) and the caption (body
     * face). Asked again every 200 ms, so a count can move. */
    void (*text)(char *big, size_t big_n, char *sub, size_t sub_n);
    void (*detail)(char *buf, size_t n); /* optional smaller duration/context */
    /* One line for the chip on ANOTHER source's screen while this one waits
     * behind it. NULL: no chip. */
    void (*chip)(char *buf, size_t n);
    /* [0] the quiet button, [1] the red one. The action must end with the
     * source calling os_ring_clear() (or raising again); os_ring does not
     * clear on its behalf, because "snooze" and "repeat" both stop this ring
     * and start something else, and only the source knows which. */
    const char *(*label[2])(void);
    void (*action[2])(void);
    /* Put the shade entry up. Called once per raise, on the LVGL task, even
     * while the source waits behind another. Use the _quiet post: os_ring has
     * already done the waking, and a notification chirp would only delay the
     * real tone. NULL: none. */
    void (*notify)(void);
} os_ring_desc_t;

/* Create the lv_timer. Idempotent; call from the LVGL task (an app's
 * register function is fine). */
void os_ring_init(void);

/* Start ringing. `desc` is copied. Raising a source that is already ringing
 * starts its tone again. Any task. */
void os_ring_raise(os_ring_source_t src, const os_ring_desc_t *desc, bool vibrate);

/* Stop. The tone stops and the screen goes back to its timeout once nothing
 * else rings. Any task. */
void os_ring_clear(os_ring_source_t src);

bool os_ring_active(os_ring_source_t src);

#ifdef __cplusplus
}
#endif
