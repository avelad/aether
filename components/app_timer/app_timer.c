/*
 * Timer — countdown with pause, and a full-screen ring when it finishes.
 *
 * This file owns no timing at all: svc_timer counts, and keeps counting when
 * the app is closed, which is the only way finishing means anything. Here we
 * render its state and send it commands, and describe the ringing screen to
 * os_ring -- which is why app_timer_register() installs that at boot, like the
 * alarm clock does: when the time is up the app is usually not open.
 */
#include "aether_font.h"
#include "app_timer.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "aether_icons.h"
#include "chrono.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_ring.h"
#include "os_time.h"
#include "svc_timer.h"

/* --- i18n ------------------------------------------------------------- */

#include "app_timer_i18n_T.inc"


static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

static char dec_sep(void) { return os_i18n_lang() == OS_LANG_EN ? '.' : ','; }

/* --- state ------------------------------------------------------------ */

static const int PRESETS[] = {1, 3, 5, 10, 30};   /* minutes */
#define PRESET_COUNT ((int)(sizeof(PRESETS) / sizeof(PRESETS[0])))

static lv_obj_t   *s_root;
static lv_obj_t   *s_rh, *s_rm, *s_rs;      /* rollers, idle only */
static lv_obj_t   *s_arc, *s_big, *s_sub;   /* running/paused */
static lv_timer_t *s_tick;
static svc_timer_state_t s_shown = (svc_timer_state_t)-1;

static void build(void);

/* Roller option lists are static because lv_roller does not copy them. */
static char s_opt_24[24 * 3 + 1];
static char s_opt_60[60 * 3 + 1];

static void fill_options(void)
{
    char *p = s_opt_24;
    for (int i = 0; i < 24; i++) p += sprintf(p, i ? "\n%02d" : "%02d", i);
    p = s_opt_60;
    for (int i = 0; i < 60; i++) p += sprintf(p, i ? "\n%02d" : "%02d", i);
}

/* --- actions ---------------------------------------------------------- */

static void start_cb(lv_event_t *ev)
{
    (void)ev;
    if (!s_rh || !s_rm || !s_rs) return;
    uint32_t secs = lv_roller_get_selected(s_rh) * 3600 +
                    lv_roller_get_selected(s_rm) * 60 +
                    lv_roller_get_selected(s_rs);
    if (secs == 0) return;
    os_haptic_click();
    svc_timer_start(secs);
    build();
}

static void preset_cb(lv_event_t *ev)
{
    int mins = (int)(intptr_t)lv_event_get_user_data(ev);
    os_haptic_tick();
    /* Set the rollers rather than starting: the preset is a shortcut to a
     * duration, not a commitment to run it. */
    if (s_rh) lv_roller_set_selected(s_rh, (uint32_t)(mins / 60), LV_ANIM_ON);
    if (s_rm) lv_roller_set_selected(s_rm, (uint32_t)(mins % 60), LV_ANIM_ON);
    if (s_rs) lv_roller_set_selected(s_rs, 0, LV_ANIM_ON);
}

static void pause_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    if (svc_timer_state() == SVC_TIMER_RUNNING) svc_timer_pause();
    else svc_timer_resume();
    build();
}

static void cancel_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    svc_timer_cancel();
    build();
}

/* --- rendering -------------------------------------------------------- */

static lv_obj_t *pill(lv_obj_t *parent, const char *txt, uint32_t bg, uint32_t fg,
                      lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    /* A PILL, NOT A CIRCLE, and the reason is the text.
     *
     * It was a 104 px circle with 16 px text in it, which the audit flagged as
     * reading like a caption in an empty disc. Growing the text to §7's `body`
     * then overflowed it: "Reiniciar" is 99 px at 26 px, in a content box of
     * 64 — and German's "Zurücksetzen" is longer still. A circle can only hold
     * a word that happens to be short in the language you are testing in.
     *
     * So the width comes from the label and the height is §2's COMFORTABLE 112,
     * which these earn: starting and resetting a timer is the primary action on
     * the screen. The radius keeps the round end caps. */
    lv_obj_set_height(b, OS_TOUCH_COMFY);
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(b, OS_TOUCH_COMFY, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 28, LV_PART_MAIN);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    /* §7's `body`. The pill is 104 px across and was carrying 16 px text, which
     * reads as a big empty circle with a caption in it rather than as the
     * primary action on the screen. */
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *button_row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(r, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);
    return r;
}

static void refresh_running(void)
{
    if (!s_big) return;
    int64_t left = svc_timer_remaining_ms();
    int64_t total = svc_timer_total_ms();

    char buf[24];
    /* Ceil so the display never reads 00:00 while time remains. */
    chrono_format(chrono_ceil_seconds(left), buf, sizeof buf, dec_sep(), false);
    lv_label_set_text(s_big, buf);

    if (s_arc && total > 0) {
        lv_arc_set_value(s_arc, (int32_t)(left * 1000 / total));
    }

    if (s_sub) {
        if (svc_timer_state() == SVC_TIMER_RUNNING) {
            time_t now = time(NULL);
            struct tm tm;
            localtime_r(&now, &tm);
            char end[16];
            chrono_end_time(tm.tm_hour, tm.tm_min, left, end, sizeof end, os_time_is_24h());
            lv_label_set_text_fmt(s_sub, "%s %s", T(T_ENDS), end);
        } else {
            lv_label_set_text(s_sub, "");
        }
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    svc_timer_state_t st = svc_timer_state();
    if (st != s_shown) { build(); return; }   /* fired or changed underneath us */
    if (st == SVC_TIMER_RUNNING || st == SVC_TIMER_PAUSED) refresh_running();
}

/* --- screens ---------------------------------------------------------- */

static void build_idle(void)
{
    lv_obj_t *rollers = lv_obj_create(s_root);
    lv_obj_set_width(rollers, LV_PCT(100));
    lv_obj_set_flex_grow(rollers, 1);
    lv_obj_set_style_bg_opa(rollers, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(rollers, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(rollers, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(rollers, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(rollers, 4, LV_PART_MAIN);
    lv_obj_set_scrollable(rollers, false);

    struct { lv_obj_t **out; const char *opts; const char *unit; } cols[] = {
        {&s_rh, s_opt_24, "h"}, {&s_rm, s_opt_60, "min"}, {&s_rs, s_opt_60, "s"},
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *wrap = lv_obj_create(rollers);
        lv_obj_set_size(wrap, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(wrap, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(wrap, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(wrap, 3, LV_PART_MAIN);
        lv_obj_set_scrollable(wrap, false);

        lv_obj_t *r = lv_roller_create(wrap);
        lv_roller_set_options(r, cols[i].opts, LV_ROLLER_MODE_NORMAL);
        lv_roller_set_visible_row_count(r, 3);
        lv_obj_set_style_bg_color(r, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
        lv_obj_set_style_text_color(r, lv_color_hex(0x8a949e), LV_PART_MAIN);
        lv_obj_set_style_text_color(r, lv_color_hex(0xffffff), LV_PART_SELECTED);
        lv_obj_set_style_bg_color(r, lv_color_hex(0x21262d), LV_PART_SELECTED);
        *cols[i].out = r;

        lv_obj_t *u = lv_label_create(wrap);
        lv_label_set_text(u, cols[i].unit);
        lv_obj_set_style_text_color(u, lv_color_hex(0x8a949e), LV_PART_MAIN);
    }

    lv_obj_t *presets = lv_obj_create(s_root);
    lv_obj_set_width(presets, LV_PCT(100));
    lv_obj_set_height(presets, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(presets, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(presets, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(presets, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(presets, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(presets, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(presets, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(presets, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_scrollable(presets, false);

    for (int i = 0; i < PRESET_COUNT; i++) {
        lv_obj_t *b = lv_button_create(presets);
        lv_obj_set_height(b, OS_ROW_MIN);          /* §2: a bar control */
        /* Share the row rather than each taking its content width. At 96 px
         * tall a content-width preset becomes a circle and five of them wrap
         * onto two lines — which is how "bigger target" turned into a worse
         * control. Equal shares keep one row, and 20 px of radius keeps them
         * reading as buttons instead of as tokens. */
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, 20, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(b, 4, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, preset_cb, LV_EVENT_CLICKED, (void *)(intptr_t)PRESETS[i]);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text_fmt(l, "%d min", PRESETS[i]);
        lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);   /* §7 */
        lv_obj_set_style_text_color(l, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
        lv_obj_center(l);
    }

    lv_obj_t *row = button_row(s_root);
    pill(row, T(T_START), 0x123a22, 0x3fb950, start_cb);
}

static void build_running(bool paused)
{
    lv_obj_t *stage = lv_obj_create(s_root);
    lv_obj_set_width(stage, LV_PCT(100));
    lv_obj_set_flex_grow(stage, 1);
    lv_obj_set_style_bg_opa(stage, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(stage, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(stage, false);

    s_arc = lv_arc_create(stage);
    lv_obj_set_size(s_arc, 260, 260);
    lv_obj_center(s_arc);
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_range(s_arc, 0, 1000);
    lv_obj_remove_style(s_arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(s_arc, false);
    lv_obj_set_style_arc_width(s_arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(paused ? 0x8a949e : 0xf59f0b),
                               LV_PART_INDICATOR);

    s_big = lv_label_create(stage);
    lv_obj_set_style_text_font(s_big, &aether_display_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_big, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_align(s_big, LV_ALIGN_CENTER, 0, -10);

    s_sub = lv_label_create(stage);
    lv_obj_set_style_text_color(s_sub, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_align(s_sub, LV_ALIGN_CENTER, 0, 30);

    lv_obj_t *row = button_row(s_root);
    pill(row, paused ? T(T_RESUME) : T(T_PAUSE), 0x21262d, 0xc9d1d9, pause_cb);
    pill(row, T(T_CANCEL), 0x3d1518, 0xf85149, cancel_cb);

    refresh_running();
}

static void build(void)
{
    if (!s_root) return;
    lv_obj_clean(s_root);
    s_rh = s_rm = s_rs = NULL;
    s_arc = s_big = s_sub = NULL;

    s_shown = svc_timer_state();
    switch (s_shown) {
        case SVC_TIMER_RUNNING: build_running(false); break;
        case SVC_TIMER_PAUSED:  build_running(true);  break;
        /* FIRED draws the rollers, ready for the next one: the ringing itself
         * is os_ring's screen, in front of this one and of everything else. */
        default:                build_idle();         break;
    }
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    fill_options();

    lv_obj_set_style_bg_color(root, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);

    build();
    /* 200 ms is enough for a display that only shows whole seconds, and the
     * countdown keeps running in svc_timer whether or not we are here. */
    s_tick = lv_timer_create(tick_cb, 200, NULL);
}

static void on_destroy(void)
{
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    s_root = s_rh = s_rm = s_rs = s_arc = s_big = s_sub = NULL;
    s_shown = (svc_timer_state_t)-1;
}

/* --- the ringing screen ------------------------------------------------
 *
 * os_ring draws it, keeps it in front, rings through Silent and buzzes; these
 * run on the LVGL task and only describe the timer. */

static void ring_duration(char *buf, size_t n)
{
    chrono_duration(svc_timer_total_ms() / 1000, buf, n);
}

/* How long it has been ringing, counting up behind a minus sign: how long it
 * has been ignored is the one new thing this screen can tell you. U+2212, which
 * the display face carries, not a hyphen. */
static void ring_text(char *big, size_t big_n, char *sub, size_t sub_n)
{
    char t[20];
    chrono_format(svc_timer_overtime_ms(), t, sizeof t, dec_sep(), false);
    snprintf(big, big_n, "\xE2\x88\x92%s", t);
    char d[24];
    ring_duration(d, sizeof d);
    snprintf(sub, sub_n, "%s \xC2\xB7 %s", T(T_NAME), d);
}

/* On the alarm's screen while this waits behind it. The caption face is
 * Latin-1 only, so this minus is a hyphen. */
static void ring_chip(char *buf, size_t n)
{
    char t[20];
    chrono_format(svc_timer_overtime_ms(), t, sizeof t, dec_sep(), false);
    snprintf(buf, n, "%s \xC2\xB7 -%s", T(T_NAME), t);
}

static const char *ring_repeat_label(void) { return T(T_REPEAT); }
static const char *ring_stop_label(void)   { return T(T_STOP); }

/* Both answer the ring through the service, which calls os_ring_clear(). */
static void ring_repeat(void) { svc_timer_repeat(); }
static void ring_stop(void)   { svc_timer_ack(); }

/* A quiet record in the shade: the takeover is already the loud part. */
static void ring_notify(void)
{
    char d[24], body[96];
    ring_duration(d, sizeof d);
    snprintf(body, sizeof body, "%s \xC2\xB7 %s", T(T_DONE), d);
    os_notify_post_ref_quiet("timer", OS_NOTE_ALERT, T(T_NAME), body, NULL);
}

static const os_ring_desc_t RING = {
    .icon = AETHER_SYM_TIMER,
    .color = 0xf59f0b,
    .text = ring_text,
    .chip = ring_chip,
    .label = { ring_repeat_label, ring_stop_label },
    .action = { ring_repeat, ring_stop },
    .notify = ring_notify,
};

/* On the timer task, above LVGL's priority: os_ring_raise() takes no UI lock,
 * which is what makes this safe there. A timer always buzzes, as an alarm with
 * vibration on does; os_haptic still honours the master switch. */
static void on_ring(void) { os_ring_raise(OS_RING_TIMER, &RING, true); }

static const char *name(void) { return T(T_NAME); }

static const os_app_t APP = {
    .id = "timer",
    .name = name,
    .icon = AETHER_SYM_TIMER,
    .color = 0xc2410c,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .notifies = true,
};

void app_timer_register(void)
{
    os_app_register(&APP);
    os_ring_init();
    svc_timer_set_ring_cb(on_ring);
}
