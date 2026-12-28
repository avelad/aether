#include "os_palette.h"
#include "os_ring.h"

#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "os_audio.h"
#include "os_haptic.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_nowplaying.h"
#include "os_power.h"
#include "ring_queue.h"

#define TICK_MS 200
_Static_assert(RING_Q_SOURCES == OS_RING_SOURCES, "ring priorities must cover every source");

/* --- shared with any task, under s_mtx ------------------------------------ */

static SemaphoreHandle_t s_mtx;
static ring_q_t s_q;
static os_ring_desc_t s_desc[OS_RING_SOURCES];
static bool s_vibrate[OS_RING_SOURCES];

static void lock(void)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
}
static void unlock(void)
{
    xSemaphoreGive(s_mtx);
}

/* Created on first use as well as in init: a service can ring before the first
 * app has registered, in principle, and a NULL mutex there is a crash. The
 * only callers before the scheduler hands out tasks are on the boot task. */
static void ensure_mutex(void)
{
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateMutex();
        ring_q_init(&s_q);
    }
}

/* --- LVGL task only -------------------------------------------------------- */

static lv_timer_t *s_timer;
static lv_obj_t *s_root, *s_big, *s_sub, *s_detail, *s_chip;
static lv_obj_t *s_title, *s_button_label[2];
static int s_on_screen = -1;      /* the source the overlay shows */
static int s_chip_src = -1;       /* the source the chip describes */
static bool s_built_wide;
static bool s_wake_held;
static bool s_tone_pending;        /* waiting for the previous tone to end */
static char s_big_txt[96], s_sub_txt[256], s_detail_txt[96], s_chip_txt[64];
static char s_title_txt[80], s_button_txt[2][96];

static bool is_wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

static void close_overlay(void)
{
    if (s_root) {
        lv_obj_delete(s_root);
    }
    s_root = s_big = s_sub = s_detail = s_chip = NULL;
    s_title = s_button_label[0] = s_button_label[1] = NULL;
    s_title_txt[0] = s_button_txt[0][0] = s_button_txt[1][0] = '\0';
    s_on_screen = s_chip_src = -1;
    s_big_txt[0] = s_sub_txt[0] = s_detail_txt[0] = s_chip_txt[0] = '\0';
}

/* A button press is answered at once, not on the next tick: otherwise the
 * screen that was just dismissed stays up for up to 200 ms and takes a second
 * tap. The source has cleared (or re-raised) itself inside the action. */
static void tick(lv_timer_t *t);

static void button_cb(lv_event_t *e)
{
    void (*action)(void) = (void (*)(void))lv_event_get_user_data(e);
    os_haptic_click();
    if (action) {
        action();
    }
    tick(NULL);
}

static lv_obj_t *ring_button(
    lv_obj_t *parent, const char *txt, uint32_t bg, uint32_t fg, bool wide, void (*action)(void))
{
    lv_obj_t *b = lv_button_create(parent);
    /* §2: COMFORTABLE standing up, STANDARD on its side where height is the
     * scarce axis. They were 78 and 52 px under the alarm clock, both below
     * the 88 px floor -- on the one screen people reach for half asleep. */
    lv_obj_set_size(b, LV_PCT(100), wide ? OS_ROW_MIN : OS_TOUCH_COMFY);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, button_cb, LV_EVENT_CLICKED, (void *)action);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_text(l, txt ? txt : "");
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);   /* §7 body */
    lv_obj_center(l);
    return l;
}

static void set_if_changed(lv_obj_t *label, char *cache, size_t n, const char *txt)
{
    if (!label || strcmp(cache, txt) == 0) {
        return;   /* no redraw for nothing */
    }
    strlcpy(cache, txt, n);
    lv_label_set_text(label, cache);
}

static void refresh(const os_ring_desc_t *top, const os_ring_desc_t *waiting)
{
    char big[sizeof s_big_txt] = "";
    char sub[sizeof s_sub_txt] = "";
    if (top->text) {
        top->text(big, sizeof big, sub, sizeof sub);
    }
    const lv_font_t *font;
    if (top->message) {
        font = &aether_font_32;
    } else if (strlen(big) > 8) {
        font = &aether_display_48;
    } else if (strlen(big) > 5) {
        font = &aether_display_64;
    } else {
        font = &aether_digits_88;
    }
    lv_obj_set_style_text_font(s_big, font, LV_PART_MAIN);
    set_if_changed(s_big, s_big_txt, sizeof s_big_txt, big);
    set_if_changed(s_sub, s_sub_txt, sizeof s_sub_txt, sub);
    if (s_title && top->title) {
        set_if_changed(s_title, s_title_txt, sizeof s_title_txt, top->title());
    }
    for (int i = 0; i < 2; i++) {
        if (top->label[i]) {
            set_if_changed(s_button_label[i], s_button_txt[i], sizeof s_button_txt[i], top->label[i]());
        }
    }
    if (s_detail && top->detail) {
        char detail[sizeof s_detail_txt] = "";
        top->detail(detail, sizeof detail);
        set_if_changed(s_detail, s_detail_txt, sizeof s_detail_txt, detail);
    }
    if (s_chip && waiting && waiting->chip) {
        char chip[sizeof s_chip_txt] = "";
        waiting->chip(chip, sizeof chip);
        set_if_changed(lv_obj_get_child(s_chip, 1), s_chip_txt, sizeof s_chip_txt, chip);
    }
}

static lv_obj_t *ring_pane(lv_obj_t *parent)
{
    lv_obj_t *pane = lv_obj_create(parent);
    lv_obj_remove_style_all(pane);
    lv_obj_set_size(pane, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(pane, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(pane, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(pane, OS_TOUCH_GAP, LV_PART_MAIN);
    return pane;
}

/* Sideways, the readout and actions each get a column. The takeover still
 * covers the full panel, and only the LVGL timer rebuilds after rotation. */
static void build(int src, const os_ring_desc_t *d, int waiting_src, const os_ring_desc_t *waiting)
{
    close_overlay();
    bool wide = is_wide();

    s_root = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_root,
        d->message ? lv_obj_get_style_bg_color(lv_screen_active(), LV_PART_MAIN) : lv_color_hex(OS_C_WELL),
        LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_root, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_root, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_root, false);
    /* Layer-top does not inherit the theme font -- see docs/APP-PATTERN.md. */
    lv_obj_set_style_text_font(s_root, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_root, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_root, 40, LV_PART_MAIN);
    /* §2's gap at both shapes: it is what keeps a half-asleep thumb from
     * snoozing when it meant to dismiss. */
    lv_obj_set_style_pad_row(s_root, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_root, 48, LV_PART_MAIN);

    lv_obj_t *info = ring_pane(s_root);
    if (wide) {
        lv_obj_set_width(info, LV_PCT(45));
    }
    if (d->message) {
        lv_obj_set_style_max_height(info, wide ? LV_PCT(100) : LV_PCT(65), LV_PART_MAIN);
        lv_obj_set_scrollable(info, true);
        lv_obj_set_scroll_dir(info, LV_DIR_VER);
        lv_obj_set_flex_align(info, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }

    lv_obj_t *icon = lv_label_create(info);
    lv_label_set_text(icon, d->icon ? d->icon : AETHER_SYM_BELL);
    lv_obj_set_style_text_font(icon, wide ? &aether_icons_28 : &aether_icons_40, LV_PART_MAIN);
    lv_obj_set_style_text_color(icon, lv_color_hex(d->color), LV_PART_MAIN);

    if (d->title) {
        lv_obj_t *title = s_title = lv_label_create(info);
        lv_label_set_text(title, d->title());
        lv_obj_set_style_text_font(title, &aether_font_32, LV_PART_MAIN);
        lv_obj_set_width(title, LV_PCT(100));
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }

    s_big = lv_label_create(info);
    lv_label_set_text(s_big, "");
    lv_obj_set_style_text_font(s_big, &aether_digits_88, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_big, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    if (d->message) {
        lv_obj_set_width(s_big, LV_PCT(100));
        lv_obj_set_style_text_align(s_big, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_label_set_long_mode(s_big, LV_LABEL_LONG_MODE_WRAP);
    }

    s_sub = lv_label_create(info);
    lv_label_set_text(s_sub, "");
    lv_label_set_long_mode(s_sub, LV_LABEL_LONG_MODE_WRAP);
    if (!d->message) {
        os_label_cut(s_sub);
    }
    lv_obj_set_width(s_sub, LV_PCT(100));
    lv_obj_set_style_text_align(s_sub, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sub, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    if (d->detail) {
        s_detail = lv_label_create(info);
        lv_label_set_text(s_detail, "");
        lv_obj_set_style_text_font(s_detail, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_detail, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
        lv_obj_set_width(s_detail, LV_PCT(100));
        lv_obj_set_style_text_align(s_detail, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }

    /* A gap between what it says and what you can do about it. */
    lv_obj_t *actions = ring_pane(s_root);
    if (wide) {
        lv_obj_set_width(actions, 0);
        lv_obj_set_flex_grow(actions, 1);
    }

    s_button_label[0] =
        ring_button(actions, d->label[0] ? d->label[0]() : "", OS_C_BTN, OS_C_TEXT, wide, d->action[0]);
    s_button_label[1] = ring_button(actions, d->label[1] ? d->label[1]() : "",
        d->action_color ? d->action_color : OS_C_BAD, OS_C_WHITE, wide, d->action[1]);

    /* What is waiting behind this one, so the screen that appears after it is
     * not a surprise. Not a control: it is not tappable, and the source behind
     * is answered when it comes to the front. Floating, so it never pushes the
     * buttons. */
    if (waiting && waiting->chip) {
        s_chip = lv_obj_create(s_root);
        lv_obj_set_floating(s_chip, true);
        lv_obj_set_clickable(s_chip, false);
        lv_obj_set_size(s_chip, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(s_chip, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
        lv_obj_set_style_border_width(s_chip, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(s_chip, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(s_chip, 20, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(s_chip, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_column(s_chip, 10, LV_PART_MAIN);
        lv_obj_set_flex_flow(s_chip, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_chip, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_scrollable(s_chip, false);
        lv_obj_align(s_chip, LV_ALIGN_BOTTOM_MID, 0, wide ? -4 : -24);

        lv_obj_t *ci = lv_label_create(s_chip);
        lv_label_set_text(ci, waiting->icon ? waiting->icon : AETHER_SYM_BELL);
        lv_obj_set_style_text_font(ci, &aether_icons_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(ci, lv_color_hex(waiting->color), LV_PART_MAIN);
        lv_obj_t *ct = lv_label_create(s_chip);
        lv_label_set_text(ct, "");
        lv_obj_set_style_text_font(ct, &aether_font_20, LV_PART_MAIN);   /* §7 caption */
        lv_obj_set_style_text_color(ct, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
        s_chip_src = waiting_src;
    }

    s_on_screen = src;
    s_built_wide = wide;
    lv_obj_move_foreground(s_root);
}

/* Staying in front is not a one-off. lv_layer_top() has other tenants -- the
 * lock screen, the notification banner, the keyboard -- and whoever is created
 * LAST is drawn last. Moving to the front once only wins against what already
 * exists: let the screen time out while an alarm rings and the lock appears
 * straight over it, which is how "it does not come to the front" was reported.
 * The check keeps it from invalidating the screen every tick. */
static void keep_in_front(void)
{
    lv_obj_t *top = lv_layer_top();
    uint32_t n = lv_obj_get_child_count(top);
    if (n && lv_obj_get_child(top, n - 1) == s_root) {
        return;
    }
    lv_obj_move_foreground(s_root);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    os_ring_desc_t top = {0};
    os_ring_desc_t waiting = {0};
    os_ring_desc_t fresh[OS_RING_SOURCES];
    bool vibrate = false;

    lock();
    ring_step_t s = ring_q_step(&s_q);
    if (s.top >= 0) {
        top = s_desc[s.top];
        vibrate = s_vibrate[s.top];
    }
    if (s.waiting >= 0) {
        waiting = s_desc[s.waiting];
    }
    memcpy(fresh, s_desc, sizeof fresh);
    unlock();

    /* Everything below calls out, so none of it holds the lock: a source's
     * callback takes its own service's lock, and that service may be inside
     * os_ring_raise() waiting for ours. */
    for (int i = 0; i < OS_RING_SOURCES; i++) {
        if ((s.fresh & (1u << i)) && fresh[i].notify) {
            fresh[i].notify();
        }
    }

    if (s.silence) {
        s_tone_pending = false;
        os_audio_alert_stop();
        close_overlay();
        /* The screen goes back to the user's timeout, counting from now. */
        if (s_wake_held) {
            os_power_wake_unlock();
            s_wake_held = false;
        }
    }

    if (s.top >= 0) {
        /* AND IT STAYS ON UNTIL SOMEBODY ANSWERS. os_power_wake() only resets
         * the idle countdown, so a ringing alarm went dark again after the
         * timeout -- still audible, with the buttons that stop it behind a
         * screen that had to be woken first. One hold for as long as anything
         * rings, whatever comes and goes underneath. */
        if (!s_wake_held) {
            os_power_wake();
            os_power_wake_lock();
            s_wake_held = true;
        }

        if (s.ring) {
            os_power_wake();
            /* THE PLAYER GIVES UP THE CODEC FIRST. There is one, and taking it
             * from under a running track does not stop that track: it writes
             * into a retuned, slept channel, races through the file in silence
             * and starts the next one. Asking first leaves the device in a
             * state somebody can understand. A no-op when nothing plays. */
            os_nowplaying_stop();
            /* Whatever was sounding -- the source that just lost the front, or
             * a notification's chirp -- ends, and this one starts from the top
             * once that task has gone; os_audio will not start a second. */
            os_audio_alert_stop();
            s_tone_pending = true;
            /* os_haptic still honours the master switch underneath. */
            if (vibrate) {
                os_haptic_alert();
            }
        }

        if (s.rebuild || !s_root || s_on_screen != s.top || s_chip_src != (waiting.chip ? s.waiting : -1) ||
            s_built_wide != is_wide()) {
            build(s.top, &top, s.waiting, s.waiting >= 0 ? &waiting : NULL);
        }
        refresh(&top, s.waiting >= 0 ? &waiting : NULL);
        keep_in_front();
    }

    /* Rings through Silent, like the alarm clock. Anything
     * that takes over the screen until answered has earned it: a timer set
     * for the oven and then a meeting on Silent is the same story as an alarm
     * set for 06:45. Notifications still obey the switch. */
    if (s_tone_pending && !os_audio_alert_busy()) {
        s_tone_pending = false;
        os_audio_alarm_start();
    }
}

/* --- API ------------------------------------------------------------------- */

void os_ring_init(void)
{
    ensure_mutex();
    if (!s_timer) {
        s_timer = lv_timer_create(tick, TICK_MS, NULL);
    }
}

void os_ring_raise(os_ring_source_t src, const os_ring_desc_t *desc, bool vibrate)
{
    if ((int)src < 0 || src >= OS_RING_SOURCES || !desc) {
        return;
    }
    ensure_mutex();
    lock();
    s_desc[src] = *desc;
    s_vibrate[src] = vibrate;
    ring_q_raise(&s_q, (int)src);
    unlock();
}

void os_ring_clear(os_ring_source_t src)
{
    if ((int)src < 0 || src >= OS_RING_SOURCES) {
        return;
    }
    ensure_mutex();
    lock();
    ring_q_clear(&s_q, (int)src);
    unlock();
}

bool os_ring_active(os_ring_source_t src)
{
    ensure_mutex();
    lock();
    bool on = ring_q_active(&s_q, (int)src);
    unlock();
    return on;
}
