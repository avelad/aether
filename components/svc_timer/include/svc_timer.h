/*
 * svc_timer — the countdown itself, with no UI attached.
 *
 * It lives outside app_timer on purpose: "notify me when it finishes" only
 * means anything if the user can leave the app, and apps are torn down when
 * closed. The Stopwatch has no equivalent because it was decided that closing
 * it stops it.
 *
 * Timing comes from esp_timer_get_time() — monotonic microseconds since boot.
 * Never the wall clock: svc_net moves it on every SNTP sync and svc_gnss moves
 * it on a fix, either of which would make a countdown fire early or late.
 *
 * Nothing survives a power cycle. The device has no sleep support, so it is
 * either on and counting or off; the PCF8563's alarm could change that one day.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SVC_TIMER_IDLE,
    SVC_TIMER_RUNNING,
    SVC_TIMER_PAUSED,
    SVC_TIMER_FIRED,     /* elapsed and still ringing, until acknowledged */
} svc_timer_state_t;

/* Start the worker. Call once at boot, after os_notify and os_audio. */
void svc_timer_init(void);

void svc_timer_start(uint32_t seconds);   /* from idle or anywhere: restarts */
void svc_timer_pause(void);
void svc_timer_resume(void);
void svc_timer_cancel(void);
void svc_timer_ack(void);                 /* silence the alarm, back to idle */

svc_timer_state_t svc_timer_state(void);
int64_t svc_timer_remaining_ms(void);     /* 0 unless running or paused */
int64_t svc_timer_total_ms(void);         /* what it was started with */

/* Run the same duration again -- the ringing screen's Repeat. */
void svc_timer_repeat(void);
/* How long it has been ringing unanswered; 0 unless fired. */
int64_t svc_timer_overtime_ms(void);

/* Called on the timer task the moment it runs out. app_timer installs it at
 * boot and hands the ring to os_ring; the service never touches the screen or
 * the codec itself. */
void svc_timer_set_ring_cb(void (*cb)(void));

#ifdef __cplusplus
}
#endif
