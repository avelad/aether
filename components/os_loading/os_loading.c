#include "os_loading.h"

#include <string.h>

#include "aether_font.h"
#include "os_fmt.h"
#include "os_palette.h"

#define TURN_MS  1200
#define DELAY_MS 300
/* Fifteen steps a second and not one a frame: a radio app decodes while it
 * shows this, on the core that draws. */
#define STEP_MS 66
#define TOP     270 /* twelve o'clock, in LVGL's degrees */
#define SWEEP   97  /* how much of the ring turns, in degrees */

/* When a turning ring was last on screen: one built within a moment of it is
 * the same wait on a rebuilt screen, and does not start by disappearing. */
static uint32_t s_seen;

static void turn_cb(void *obj, int32_t v)
{
    (void)v;
    /* From the clock and not from the animation, so a rebuilt ring goes on
     * from the angle the last one had. */
    const uint32_t now = lv_tick_get();
    const int32_t at = (int32_t)(now % TURN_MS / STEP_MS * STEP_MS * 360 / TURN_MS);
    if ((int32_t)lv_arc_get_angle_start(obj) != at) {
        /* The angles and not the rotation: LVGL then redraws the two ends that
         * moved, and not the whole square. */
        lv_arc_set_angles(obj, at, (at + SWEEP) % 360);
    }
    if (lv_obj_get_style_opa(obj, LV_PART_MAIN) && lv_obj_is_visible(obj)) {
        s_seen = now;
    }
}

static void show_cb(void *obj, int32_t v)
{
    lv_obj_set_style_opa(obj, (lv_opa_t)v, LV_PART_MAIN);
}

/* `obj` appears after the delay; at once when a ring was just there. */
static void appear(lv_obj_t *obj)
{
    if (s_seen && lv_tick_elaps(s_seen) < DELAY_MS) {
        return;
    }
    show_cb(obj, LV_OPA_TRANSP);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, show_cb);
    lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_delay(&a, DELAY_MS);
    lv_anim_set_duration(&a, 120);
    lv_anim_start(&a);
}

static void turn(lv_obj_t *ring)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, ring);
    lv_anim_set_exec_cb(&a, turn_cb);
    lv_anim_set_values(&a, 0, 360);
    lv_anim_set_duration(&a, TURN_MS);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

lv_obj_t *os_loading(lv_obj_t *parent, os_loading_size_t size, uint32_t color)
{
    static const struct {
        uint8_t side, width;
        const lv_font_t *font;
    } SIZES[] = {{28, 4, NULL}, {88, 7, &aether_font_20}, {128, 10, &aether_font_32}};

    lv_obj_t *ring = lv_arc_create(parent);
    lv_obj_remove_style(ring, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(ring, false);
    lv_obj_set_size(ring, SIZES[size].side, SIZES[size].side);
    lv_obj_set_style_pad_all(ring, 0, LV_PART_MAIN);
    lv_arc_set_rotation(ring, TOP);
    lv_arc_set_bg_angles(ring, 0, 360);
    for (int i = 0; i < 2; i++) {
        const lv_part_t part = i ? LV_PART_INDICATOR : LV_PART_MAIN;
        lv_obj_set_style_arc_width(ring, SIZES[size].width, part);
        lv_obj_set_style_arc_color(ring, lv_color_hex(i ? color : OS_C_BTN), part);
    }
    if (SIZES[size].font) {
        lv_obj_t *figure = lv_label_create(ring);
        lv_label_set_text(figure, "");
        lv_obj_set_style_text_font(figure, SIZES[size].font, LV_PART_MAIN);
        lv_obj_set_style_text_color(figure, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
        lv_obj_center(figure);
    }
    appear(ring); /* first: a turn on screen is what appear() asks about */
    turn(ring);
    turn_cb(ring, 0);
    return ring;
}

void os_loading_set(lv_obj_t *ring, int pct)
{
    if (!ring) {
        return;
    }
    const bool turning = lv_anim_get(ring, turn_cb) != NULL;
    lv_obj_t *figure = lv_obj_get_child(ring, 0);
    if (pct < 0) {
        if (!turning) {
            if (figure) {
                lv_label_set_text(figure, "");
            }
            turn(ring);
        }
        return;
    }
    if (turning) {
        lv_anim_delete(ring, NULL);
        show_cb(ring, LV_OPA_COVER);
    }
    pct = LV_MIN(pct, 100);
    const int32_t end = pct * 360 / 100;
    lv_arc_set_angles(ring, 0, end);
    if (figure) {
        char t[16];
        os_fmt_percent(t, sizeof t, pct, 0);
        if (strcmp(lv_label_get_text(figure), t) != 0) {
            lv_label_set_text(figure, t);
        }
    }
}

static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int32_t gap)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    return o;
}

static void word(lv_obj_t *parent, const lv_font_t *font, uint32_t color, lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, align, LV_PART_MAIN);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
}

static lv_obj_t *box_make(lv_obj_t *parent, bool page, const char *title, const char *line, uint32_t color)
{
    lv_obj_t *box = flex(parent, page ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW, 24);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (page) {
        lv_obj_set_style_pad_hor(box, 32, LV_PART_MAIN);
        lv_obj_set_style_pad_top(box, 48, LV_PART_MAIN);
    }
    os_loading(box, page ? OS_LOADING_LARGE : OS_LOADING_MEDIUM, color);
    lv_obj_t *words = flex(box, LV_FLEX_FLOW_COLUMN, page ? 16 : 4);
    if (!page) {
        lv_obj_set_width(words, 0);
        lv_obj_set_flex_grow(words, 1);
    }
    const lv_text_align_t align = page ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT;
    word(words, &aether_font_26, OS_C_TEXT, align);
    word(words, &aether_font_20, OS_C_DIM, align);
    os_loading_update(box, OS_LOADING_UNKNOWN, title, line ? line : "");
    appear(words);
    return box;
}

lv_obj_t *os_loading_page(lv_obj_t *parent, const char *title, const char *line, uint32_t color)
{
    return box_make(parent, true, title, line, color);
}

lv_obj_t *os_loading_row(lv_obj_t *parent, const char *title, const char *line, uint32_t color)
{
    return box_make(parent, false, title, line, color);
}

void os_loading_update(lv_obj_t *box, int pct, const char *title, const char *line)
{
    if (!box) {
        return;
    }
    os_loading_set(lv_obj_get_child(box, 0), pct);
    lv_obj_t *words = lv_obj_get_child(box, 1);
    if (pct >= 0) {
        lv_anim_delete(words, show_cb);
        show_cb(words, LV_OPA_COVER);
    }
    const char *t[] = {title, line};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *l = lv_obj_get_child(words, i);
        if (t[i] && strcmp(lv_label_get_text(l), t[i]) != 0) {
            lv_label_set_text(l, t[i]);
        }
        lv_obj_set_hidden(l, !lv_label_get_text(l)[0]);
    }
}
