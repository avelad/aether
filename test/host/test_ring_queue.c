/* Host test for os_ring's queue: which ringing source gets the screen and when
 * its tone starts again. Every expectation is written from the behaviour that
 * was decided (alarm over timer, a returning timer rings again), step by step,
 * not read back from the code. Build+run with test/host/run.sh. */
#include <stdio.h>

#include "ring_queue.h"

enum { TIMER = 0, PAGE = 1, MESH = 2, ALARM = 3 }; /* public priority order */

static int fails;

static void expect(const char *what, ring_step_t s, int top, int waiting,
                   bool rebuild, bool ring, bool silence, unsigned fresh)
{
    if (s.top == top && s.waiting == waiting && s.rebuild == rebuild &&
        s.ring == ring && s.silence == silence && s.fresh == fresh) return;
    printf("  FAIL: %s -> top %d waiting %d rebuild %d ring %d silence %d fresh %u;"
           " want %d %d %d %d %d %u\n", what, s.top, s.waiting, s.rebuild, s.ring,
           s.silence, s.fresh, top, waiting, rebuild, ring, silence, fresh);
    fails++;
}

static void test_idle(void)
{
    printf("nothing ringing\n");
    ring_q_t q;
    ring_q_init(&q);
    expect("idle", ring_q_step(&q), -1, -1, false, false, false, 0);
    ring_q_clear(&q, TIMER);   /* clearing what is not there changes nothing */
    expect("idle after a stray clear", ring_q_step(&q), -1, -1, false, false, false, 0);
}

static void test_timer_alone(void)
{
    printf("a timer on its own\n");
    ring_q_t q;
    ring_q_init(&q);
    ring_q_raise(&q, TIMER);
    expect("timer fires", ring_q_step(&q), TIMER, -1, true, true, false, 1u << TIMER);
    expect("next tick: nothing new", ring_q_step(&q), TIMER, -1, false, false, false, 0);
    ring_q_clear(&q, TIMER);
    expect("stopped", ring_q_step(&q), -1, -1, true, false, true, 0);
    expect("and stays quiet", ring_q_step(&q), -1, -1, false, false, false, 0);
}

static void test_alarm_preempts_timer(void)
{
    printf("an alarm arrives while the timer rings\n");
    ring_q_t q;
    ring_q_init(&q);
    ring_q_raise(&q, TIMER);
    ring_q_step(&q);
    ring_q_raise(&q, ALARM);
    expect("alarm takes the front and rings", ring_q_step(&q),
           ALARM, TIMER, true, true, false, 1u << ALARM);
    expect("steady", ring_q_step(&q), ALARM, TIMER, false, false, false, 0);
    ring_q_clear(&q, ALARM);   /* dismissed or snoozed */
    expect("timer returns and rings again", ring_q_step(&q),
           TIMER, -1, true, true, false, 0);
    ring_q_clear(&q, TIMER);
    expect("all quiet", ring_q_step(&q), -1, -1, true, false, true, 0);
}

static void test_timer_waits_behind_alarm(void)
{
    printf("a timer finishes while the alarm rings\n");
    ring_q_t q;
    ring_q_init(&q);
    ring_q_raise(&q, ALARM);
    ring_q_step(&q);
    ring_q_raise(&q, TIMER);
    /* Fresh (so it lands in the shade) but it neither takes the screen nor
     * restarts the alarm's tone. */
    expect("timer queues silently", ring_q_step(&q),
           ALARM, TIMER, false, false, false, 1u << TIMER);
    ring_q_clear(&q, ALARM);
    expect("then it comes forward ringing", ring_q_step(&q),
           TIMER, -1, true, true, false, 0);
}

static void test_both_in_one_tick(void)
{
    printf("both raised between two looks\n");
    ring_q_t q;
    ring_q_init(&q);
    ring_q_raise(&q, TIMER);
    ring_q_raise(&q, ALARM);
    expect("alarm in front, both fresh", ring_q_step(&q),
           ALARM, TIMER, true, true, false, (1u << TIMER) | (1u << ALARM));
}

static void test_raised_again(void)
{
    printf("the source on screen is raised again\n");
    ring_q_t q;
    ring_q_init(&q);
    ring_q_raise(&q, TIMER);
    ring_q_step(&q);
    /* Repeat, run out, ring once more -- all before the next look. */
    ring_q_clear(&q, TIMER);
    ring_q_raise(&q, TIMER);
    expect("same screen, new tone", ring_q_step(&q),
           TIMER, -1, false, true, false, 1u << TIMER);
}

static void test_bad_source(void)
{
    printf("out-of-range sources are ignored\n");
    ring_q_t q;
    ring_q_init(&q);
    ring_q_raise(&q, -1);
    ring_q_raise(&q, RING_Q_SOURCES);
    expect("nothing", ring_q_step(&q), -1, -1, false, false, false, 0);
    if (ring_q_active(&q, RING_Q_SOURCES)) { printf("  FAIL: active(out of range)\n"); fails++; }
}

int main(void)
{
    ring_q_t q;
    ring_q_init(&q);
    ring_q_raise(&q, TIMER);
    ring_q_raise(&q, PAGE);
    ring_q_raise(&q, MESH);
    ring_q_raise(&q, ALARM);
    expect("alarm wins over critical alert and page", ring_q_step(&q),
           ALARM, MESH, true, true, false, 15);
    ring_q_clear(&q, ALARM);
    expect("critical alert precedes page", ring_q_step(&q),
           MESH, PAGE, true, true, false, 0);
    ring_q_clear(&q, MESH);
    expect("page precedes timer", ring_q_step(&q),
           PAGE, TIMER, true, true, false, 0);
    test_idle();
    test_timer_alone();
    test_alarm_preempts_timer();
    test_timer_waits_behind_alarm();
    test_both_in_one_tick();
    test_raised_again();
    test_bad_source();
    if (fails) { printf("ring_queue: %d failure(s)\n", fails); return 1; }
    printf("ring_queue: all passed\n");
    return 0;
}
