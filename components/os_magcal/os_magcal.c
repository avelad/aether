#include "os_magcal.h"

#include <math.h>
#include <string.h>

#include "aether_font.h"
#include "esp_timer.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_power.h"
#include "svc_motion.h"

#include "os_magcal_i18n_M.inc"

static const char *T(int id)
{
    const char *s = M_STR[os_i18n_lang()][id];
    return s ? s : M_STR[OS_LANG_EN][id];
}

void os_magcal_init(void)
{
    svc_motion_init();
}

bool os_magcal_is_calibrated(void)
{
    return svc_motion_calibrated();
}

/* --- the screen ----------------------------------------------------------
 *
 * THE RING IS LILYGO'S IDEA (lilygobox-espidf, compass_view.cpp): a
 * ball that the device's tilt pushes around a track, lighting the part of the
 * track it touches. It is there to teach the gesture, not to measure it --
 * whether the calibration is good is decided by the fit in svc_motion, and the
 * bar under it is the only thing that reports on that. What the ring says is
 * "you have tipped it every way", which is the part people skip: turning a
 * device flat on the spot is the obvious gesture, and it is the one that cannot
 * calibrate a compass that will ever be held at an angle. */

#define RING_PX      280
#define RING_W       14
#define BALL_PX      44
#define SEGMENTS     72
#define TICK_MS      50
#define NOMAG_MS     2500     /* no IMU this long after starting: there is none */
#define DONE_HOLD_MS 1200     /* long enough to read "calibrated" */

static lv_obj_t *s_card;
static lv_obj_t *s_body;       /* the instructions, before a run */
static lv_obj_t *s_status;     /* what to do now, under the ring, during one */
static lv_obj_t *s_track;
static lv_obj_t *s_ball;
static lv_obj_t *s_bar;
static lv_obj_t *s_go;
static lv_obj_t *s_go_label;
static lv_obj_t *s_quit;
static lv_obj_t *s_layout, *s_text, *s_actions;
static lv_timer_t *s_timer;
static bool s_touched[SEGMENTS];
static bool s_running;      /* holding the motion service and the screen */
static bool s_seen_run;     /* the service has reported this run */
static int64_t s_started_us;
static int64_t s_done_us;
static bool s_ok;

/* What the card is doing. The timer runs from the first Start until the card
 * goes, and only RUNNING and DONE give it anything to do. */
static enum {
    PH_READY,
    PH_RUNNING,
    PH_DONE,
    PH_STOPPED
} s_phase;
static void (*s_done)(bool);

static void release(void)
{
    if (s_running) {
        svc_motion_cal_cancel();
        svc_motion_release();
        os_power_wake_unlock();
        s_running = false;
    }
}

/* The card is gone -- a button closed it, or a tap on the scrim did, which
 * os_modal handles without telling anyone. Either way this is where the
 * sensor is given back and the caller hears the outcome, exactly once. */
static void card_deleted(lv_event_t *e)
{
    (void)e;
    release();
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_card = s_body = s_status = s_track = s_ball = s_bar = s_go = s_go_label = s_quit = NULL;
    s_layout = s_text = s_actions = NULL;
    void (*cb)(bool) = s_done;
    s_done = NULL;
    if (cb) {
        cb(s_ok);
    }
}

static void draw_ring(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(s_track, &a);
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.center.x = (a.x1 + a.x2) / 2;
    d.center.y = (a.y1 + a.y2) / 2;
    d.radius = (uint16_t)(lv_area_get_width(&a) / 2);
    d.width = RING_W;
    /* The grey track first, then the touched runs over it. Drawn here and not
     * as the object's border, because LVGL paints a border AFTER the children
     * and it covered both the red runs and the ball. */
    d.color = lv_color_hex(OS_C_LINE);
    d.start_angle = 0;
    d.end_angle = 360;
    lv_draw_arc(layer, &d);
    d.rounded = 1;
    d.color = lv_color_hex(OS_C_BAD);
    /* Contiguous runs, one arc each, rather than a stroke per segment. */
    for (int i = 0; i < SEGMENTS;) {
        if (!s_touched[i]) {
            i++;
            continue;
        }
        const int start = i;
        while (i < SEGMENTS && s_touched[i]) {
            i++;
        }
        d.start_angle = (lv_value_precise_t)((float)start * 360.0f / SEGMENTS);
        d.end_angle = (lv_value_precise_t)((float)i * 360.0f / SEGMENTS);
        lv_draw_arc(layer, &d);
    }
}

static void show_state(const char *text, uint32_t colour)
{
    lv_label_set_text(s_status, text);
    lv_obj_set_style_text_color(s_status, lv_color_hex(colour), LV_PART_MAIN);
}

static void move_ball(const motion_state_t *st)
{
    if (!st->attitude_valid) {
        lv_obj_center(s_ball);
        lv_obj_set_style_bg_color(s_ball, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
        return;
    }
    lv_obj_set_style_bg_color(s_ball, lv_color_hex(OS_C_BAD_FILL), LV_PART_MAIN);
    /* The horizontal part of "up" in the board frame: zero flat, one on edge.
     * The ball reaches the track only when the device is stood on a side,
     * which is the point -- and it turns with the display, so it runs the way
     * the screen in front of the person is tipped. */
    const float rot = (float)lv_display_get_rotation(lv_obj_get_display(s_track)) * 1.5707963f;
    const float x = st->up[1];
    const float y = st->up[0];
    const float dx = x * cosf(rot) - y * sinf(rot);
    const float dy = y * cosf(rot) + x * sinf(rot);
    const float reach = (RING_PX - BALL_PX) * 0.5f - 2.0f;
    const int bx = (int)lroundf(reach * dx);
    const int by = (int)lroundf(reach * dy);
    lv_obj_align(s_ball, LV_ALIGN_CENTER, bx, by);

    if (hypotf((float)bx, (float)by) >= reach - 2.0f) {
        const float ang = atan2f((float)by, (float)bx) * 57.29578f + 360.0f;
        const int seg = (int)lroundf(ang * SEGMENTS / 360.0f) % SEGMENTS;
        bool changed = false;
        for (int k = -1; k <= 1; k++) {
            const int i = (seg + k + SEGMENTS) % SEGMENTS;
            changed |= !s_touched[i];
            s_touched[i] = true;
        }
        if (changed) {
            lv_obj_invalidate(s_track);
        }
    }
}

static void to_retry(const char *why)
{
    release();
    s_phase = PH_STOPPED;
    show_state(why, OS_C_WARN);
    lv_label_set_text(s_go_label, T(M_RETRY));
    lv_obj_set_hidden(s_go, false);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if (!s_card) {
        return;
    }
    const int64_t now = esp_timer_get_time();

    if (s_phase == PH_DONE) {
        if (now - s_done_us >= (int64_t)DONE_HOLD_MS * 1000) {
            os_modal_close();
        }
        return;
    }
    if (s_phase != PH_RUNNING) {
        return;
    }

    motion_state_t st;
    svc_motion_get(&st);

    /* The first snapshots after a start can still describe the PREVIOUS run --
     * the task picks the request up on its next pass. Only a result that
     * follows a "collecting" from this run is this run's result. */
    if (st.cal == MOTION_CAL_COLLECTING) {
        s_seen_run = true;
    }
    if (!s_seen_run) {
        if (!st.imu && now - s_started_us > (int64_t)NOMAG_MS * 1000) {
            to_retry(T(M_NOMAG));
            lv_obj_set_hidden(s_go, true);
        }
        return;
    }

    if (st.cal == MOTION_CAL_DONE) {
        s_ok = true;
        release();
        lv_bar_set_value(s_bar, 100, LV_ANIM_ON);
        show_state(T(M_DONE), OS_C_GOOD);
        os_haptic_click();
        s_done_us = now;
        s_phase = PH_DONE;      /* the timer carries on, for the hold */
        return;
    }
    if (st.cal == MOTION_CAL_FAILED || st.cal == MOTION_CAL_IDLE) {
        /* WHICH FAILURE, because the two want opposite things from the person
         * holding it: one says keep moving, the other says move AWAY from
         * something. Telling somebody beside a speaker to tumble harder is how
         * a calibration screen gets waved at until it is given up on. */
        const bool noisy = st.cal_why == MAGCAL_EVAL_FIT_ERROR || st.cal_why == MAGCAL_EVAL_FIELD_RANGE ||
                           st.cal_why == MAGCAL_EVAL_BAD_SHAPE;
        to_retry(noisy ? T(M_NOISY) : T(M_FAILED));
        return;
    }

    move_ball(&st);
    lv_bar_set_value(s_bar, st.cal_progress, LV_ANIM_ON);

    bool ring_full = true;
    for (int i = 0; i < SEGMENTS && ring_full; i++) {
        ring_full = s_touched[i];
    }
    if (!st.attitude_valid) {
        show_state(T(M_WAIT), OS_C_DIM);
    } else if (st.cal_checking) {
        show_state(T(M_CHECKING), OS_C_TEXT);
    } else if (ring_full) {
        show_state(T(M_TILT_MORE), OS_C_TEXT);
    } else {
        show_state(T(M_TILT), OS_C_TEXT);
    }
}

static void start_cb(lv_event_t *e)
{
    (void)e;
    /* THE SENSOR IS ASLEEP UNLESS SOMETHING ASKS FOR IT. Acquiring the motion
     * service holds it awake (os_power) and the screen must not time out
     * mid-run either. */
    svc_motion_acquire();
    os_power_wake_lock();
    svc_motion_cal_start();
    s_running = true;
    s_phase = PH_RUNNING;
    s_seen_run = false;
    s_ok = false;
    s_done_us = 0;
    s_started_us = esp_timer_get_time();
    memset(s_touched, 0, sizeof s_touched);
    lv_obj_invalidate(s_track);
    lv_bar_set_value(s_bar, 0, LV_ANIM_OFF);
    lv_obj_set_hidden(s_bar, false);
    lv_obj_set_hidden(s_go, true);
    lv_obj_set_hidden(s_body, true);
    lv_obj_set_hidden(s_status, false);
    lv_label_set_text(lv_obj_get_child(s_quit, 0), T(M_CANCEL));
    show_state(T(M_WAIT), OS_C_DIM);
    if (!s_timer) {
        s_timer = lv_timer_create(tick, TICK_MS, NULL);
    }
}

static void quit_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, uint32_t bg, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);   /* §2: a height, not a min */
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 14, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

/* Resize existing widgets only: layout callbacks must not create children. */
static void reflow(lv_event_t *e)
{
    (void)e;
    if (!s_layout) {
        return;
    }
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_style_max_width(s_card, wide ? 1104 : 640, 0);
    lv_obj_set_flex_flow(s_layout, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(s_text, wide ? LV_PCT(60) : LV_PCT(100));
    lv_obj_set_flex_flow(s_actions, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(s_go, wide ? LV_PCT(48) : LV_PCT(100));
    lv_obj_set_width(s_quit, wide ? LV_PCT(48) : LV_PCT(100));
}

static lv_obj_t *container(lv_obj_t *p, lv_flex_flow_t flow)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_row(o, 16, 0);
    lv_obj_set_style_pad_column(o, 24, 0);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(o, false);
    return o;
}

void os_magcal_open(void (*done)(bool ok), bool allow_skip)
{
    if (os_modal_is_open()) {
        return;
    }
    s_done = done;
    s_ok = false;
    s_done_us = 0;
    s_phase = PH_READY;
    memset(s_touched, 0, sizeof s_touched);

    s_card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_flex_flow(s_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_card, 24, LV_PART_MAIN);
    lv_obj_add_event_cb(s_card, card_deleted, LV_EVENT_DELETE, NULL);
    s_layout = container(s_card, LV_FLEX_FLOW_COLUMN);
    s_text = container(s_layout, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *t = lv_label_create(s_text);
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_text(t, T(M_TITLE));
    lv_obj_set_style_text_font(t, &aether_font_32, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

    s_body = lv_label_create(s_text);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_label_set_long_mode(s_body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_body, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_body, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_label_set_text(s_body, T(M_BODY));

    /* The track: a grey circle, with the touched runs drawn over it in red,
     * both by draw_ring(). */
    s_track = lv_obj_create(s_layout);
    lv_obj_set_size(s_track, RING_PX, RING_PX);
    lv_obj_set_style_radius(s_track, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_track, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_track, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_track, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_track, false);
    lv_obj_set_clickable(s_track, false);
    lv_obj_add_event_cb(s_track, draw_ring, LV_EVENT_DRAW_MAIN, NULL);

    s_ball = lv_obj_create(s_track);
    lv_obj_set_size(s_ball, BALL_PX, BALL_PX);
    lv_obj_set_style_radius(s_ball, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_ball, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ball, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_scrollable(s_ball, false);
    lv_obj_set_clickable(s_ball, false);
    lv_obj_center(s_ball);

    s_status = lv_label_create(s_text);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_status, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_hidden(s_status, true);

    s_bar = lv_bar_create(s_text);
    lv_obj_set_size(s_bar, LV_PCT(100), 12);
    lv_bar_set_range(s_bar, 0, 100);
    lv_bar_set_value(s_bar, 0, LV_ANIM_OFF);
    lv_obj_set_hidden(s_bar, true);

    s_actions = container(s_card, LV_FLEX_FLOW_COLUMN);
    s_go = button(s_actions, T(M_START), OS_C_BLUE, start_cb);
    s_go_label = lv_obj_get_child(s_go, 0);
    s_quit = button(s_actions, allow_skip ? T(M_SKIP) : T(M_CANCEL), OS_C_BTN, quit_cb);
    lv_obj_add_event_cb(s_card, reflow, LV_EVENT_SIZE_CHANGED, NULL);
    reflow(NULL);
}
