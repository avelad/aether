/* os_ring through the real services and the real buttons: svc_timer runs out
 * on its own thread, svc_alarms rings through its own fire(), and the presses
 * go to the controls os_ring built. Included after the simulator's helpers.
 *
 *   --test-ring                       the flow, in English, both orientations
 *   --shot ring-timer|ring-alarm|ring-both <out.bmp> [--landscape]
 */
#include "os_metrics.h"

/* A one-shot that is switched off, so it can never ring by itself while the
 * simulator runs; svc_alarms_ring_now() does not consult the schedule. */
static int ring_alarm_fixture(const char *label)
{
    alarm_t a = {.hour = 7, .minute = 0, .days = 0, .enabled = false, .vibrate = true};
    strlcpy(a.label, label, sizeof a.label);
    return svc_alarms_add(&a);
}

/* Until the timer has run out: real time, because svc_timer counts on its own
 * thread against the monotonic clock. */
static bool ring_wait_fired(void)
{
    for (int f = 0; f < 3000 && svc_timer_state() != SVC_TIMER_FIRED; f++) {
        settle(1);
    }
    return svc_timer_state() == SVC_TIMER_FIRED;
}

/* os_ring looks every 200 ms of real time. */
static void ring_settle(void)
{
    settle(160);
}

static lv_obj_t *ring_label(const char *text)
{
    return find_by_text(lv_layer_top(), text);
}

static lv_obj_t *ring_label_prefix(lv_obj_t *o, const char *prefix)
{
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char *t = lv_label_get_text(o);
        if (t && strncmp(t, prefix, strlen(prefix)) == 0) {
            return o;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = ring_label_prefix(lv_obj_get_child(o, i), prefix);
        if (r) {
            return r;
        }
    }
    return NULL;
}

/* The ring's buttons against §2, and inside the panel. */
static int ring_check_button(const char *text, const char *shape)
{
    lv_obj_t *l = ring_label(text);
    if (!l) {
        printf("E ring %s: no \"%s\" button\n", shape, text);
        return 1;
    }
    lv_obj_t *b = lv_obj_get_parent(l);
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    int h = lv_area_get_height(&a);
    int sw = lv_display_get_horizontal_resolution(NULL);
    int sh = lv_display_get_vertical_resolution(NULL);
    int bad = 0;
    if (h < OS_TOUCH_FLOOR) {
        printf("E ring %s: \"%s\" is %d px tall, under the %d px floor\n", shape, text, h, OS_TOUCH_FLOOR);
        bad++;
    }
    if (a.x1 < 0 || a.y1 < 0 || a.x2 >= sw || a.y2 >= sh) {
        printf("E ring %s: \"%s\" at %d,%d-%d,%d is off a %dx%d screen\n", shape, text, (int)a.x1, (int)a.y1,
            (int)a.x2, (int)a.y2, sw, sh);
        bad++;
    }
    return bad;
}

static int run_ring_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    os_lang_t lang_was = os_i18n_lang();
    int rot_was = os_ui_rotation_mode();
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(30);
    int bad = 0;
    int notes_before = os_notify_count();
#define RING_EXPECT(cond, ...)              \
    do {                                    \
        if (!(cond)) {                      \
            printf("E ring: " __VA_ARGS__); \
            printf("\n");                   \
            bad++;                          \
        }                                   \
    } while (0)

    /* 1. The timer runs out with nothing open. */
    svc_timer_start(1);
    RING_EXPECT(ring_wait_fired(), "the 1 s timer never fired");
    ring_settle();
    RING_EXPECT(os_ring_active(OS_RING_TIMER), "timer fired but os_ring is not ringing it");
    RING_EXPECT(ring_label("Repeat") && ring_label("Stop"), "no Repeat/Stop on the takeover");
    RING_EXPECT(ring_label("Time is up") && ring_label("Duration \xC2\xB7 1 s"),
        "timer heading/duration are missing");
    RING_EXPECT(os_notify_count() == notes_before, "timer added a notification card");
    bad += ring_check_button("Stop", "portrait");
    /* Option A: the big line counts how long it has been ignored. */
    settle(700);
    RING_EXPECT(ring_label_prefix(lv_layer_top(),
                    "\xE2\x88\x92"
                    "00:01") ||
                    ring_label_prefix(lv_layer_top(),
                        "\xE2\x88\x92"
                        "00:02"),
        "the overtime did not count up to 00:01");

    /* 2. An alarm goes off on top of it: the alarm takes the screen, the
     * timer waits behind it in the chip. */
    int idx = ring_alarm_fixture("Work");
    RING_EXPECT(idx >= 0, "could not add the alarm fixture");
    svc_alarms_ring_now(idx);
    ring_settle();
    RING_EXPECT(ring_label("Dismiss") && ring_label("Work"), "the alarm did not take the screen");
    RING_EXPECT(os_notify_count() == notes_before, "alarm added a notification card");
    RING_EXPECT(!ring_label("Repeat"), "the timer's buttons are still showing under the alarm");
    RING_EXPECT(ring_label_prefix(lv_layer_top(), "Timer \xC2\xB7 -00:"),
        "no \"Timer \xC2\xB7 -00:ss\" chip for the waiting timer");

    /* Turned on its side while ringing: rebuilt, and still inside the panel. */
    os_ui_set_rotation_mode(90);
    settle(30);
    ring_settle();
    bad += ring_check_button("Dismiss", "landscape");
    os_ui_set_rotation_mode(0);
    settle(30);
    ring_settle();

    /* 3. Dismissing the alarm brings the timer back. */
    RING_EXPECT(click_text("Dismiss"), "could not press Dismiss");
    ring_settle();
    RING_EXPECT(!os_ring_active(OS_RING_ALARM), "the alarm still rings after Dismiss");
    RING_EXPECT(ring_label("Repeat"), "the timer did not come back after the alarm");

    /* 4. Repeat runs the same duration again and clears the screen. */
    RING_EXPECT(click_text("Repeat"), "could not press Repeat");
    ring_settle();
    RING_EXPECT(svc_timer_state() == SVC_TIMER_RUNNING, "Repeat did not restart the timer");
    RING_EXPECT(svc_timer_total_ms() == 1000, "Repeat ran %lld ms, not the same 1000",
        (long long)svc_timer_total_ms());
    RING_EXPECT(
        !ring_label("Repeat") && !os_ring_active(OS_RING_TIMER), "the takeover stayed up after Repeat");

    /* 5. It runs out again, and Stop puts it away. */
    RING_EXPECT(ring_wait_fired(), "the repeated timer never fired");
    ring_settle();
    RING_EXPECT(click_text("Stop"), "could not press Stop");
    ring_settle();
    RING_EXPECT(
        svc_timer_state() == SVC_TIMER_IDLE, "Stop left the timer in state %d", (int)svc_timer_state());
    RING_EXPECT(!ring_label("Stop") && !ring_label("Repeat"), "the takeover stayed up after Stop");

    /* 6. The alarm alone, snoozed: it stops ringing and nothing is left up. */
    svc_alarms_ring_now(idx);
    ring_settle();
    char snooze[40];
    snprintf(snooze, sizeof snooze, "Snooze %d min", svc_alarms_snooze_minutes());
    RING_EXPECT(click_text(snooze), "could not press \"%s\"", snooze);
    ring_settle();
    RING_EXPECT(!os_ring_active(OS_RING_ALARM) && !ring_label("Dismiss"),
        "the alarm's takeover stayed up after Snooze");
    svc_alarms_dismiss();   /* drop the pending snooze */
    RING_EXPECT(os_notify_count() == notes_before, "Repeat or Snooze added a notification card");

#undef RING_EXPECT
    if (idx >= 0) {
        svc_alarms_remove(idx);
    }
    os_i18n_set_lang(lang_was);
    os_ui_set_rotation_mode(rot_was);
    if (!bad) {
        printf("I ring: timer, alarm over timer, rotation, Repeat, Stop and Snooze passed\n");
    }
    return bad ? 1 : 0;
}

/* `--shot ring-*`: the takeover as a person would find it. Leaves no timer
 * running and no alarm behind. */
static int ring_shot(const char *which, const char *out)
{
    bool timer = !strcmp(which, "ring-timer") || !strcmp(which, "ring-both");
    bool alarm = !strcmp(which, "ring-alarm") || !strcmp(which, "ring-both");
    int idx = -1;
    if (timer) {
        svc_timer_start(1);   /* a real run-out, on svc_timer's own thread */
        ring_wait_fired();
        settle(1500);         /* so the overtime has something to show */
    }
    if (alarm) {
        idx = ring_alarm_fixture("Trabajo");
        svc_alarms_ring_now(idx);
    }
    settle(300);
    os_ui_lock();
    lv_obj_invalidate(lv_layer_top());
    lv_refr_now(NULL);
    os_ui_unlock();
    bool written = os_ui_sim_screenshot(out);
    printf("I shot: %s -> %s\n", which, out);
    if (alarm) {
        svc_alarms_dismiss();
        if (idx >= 0) {
            svc_alarms_remove(idx);
        }
    }
    if (timer) {
        svc_timer_ack();
    }
    settle(160);
    return written ? 0 : 1;
}
