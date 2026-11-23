/* Shared system card; playback and file decoding stay with their owners. */
#include "os_nowplaying.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "image_decode.h"
#include "lvgl_private.h"
#include "os_lock.h"
#include "os_metrics.h"
#include "os_notify.h"
#include "os_ui.h"

#define TITLE_MAX    64
#define ARTIST_MAX   64
#define ART_PATH_MAX 768
#define ART_LIMIT    (2 * 1024 * 1024)
#define NP_SURFACE   0x30252a
#define NP_ACTION    0x493a41
#define NP_ACCENT    0xe48860
#define NP_INK       0xf6eee9
#define NP_MUTED     0xc5b4bb

/* All setters run on LVGL's task. The audio worker publishes through Music's
 * UI timer, never by taking the UI lock from a higher-priority task. */
static char s_title[TITLE_MAX], s_artist[ARTIST_MAX], s_art_path[ART_PATH_MAX];
static bool s_active, s_playing;
static uint32_t s_elapsed, s_duration, s_art_offset, s_art_length, s_art_revision;
static void (*s_open)(void), (*s_toggle)(void), (*s_prev)(void), (*s_next)(void), (*s_stop)(void);
static void (*s_seek)(uint32_t elapsed);

typedef struct card_binding {
    struct card_binding *next;
    lv_obj_t *card, *head, *art, *image, *note, *copy, *title, *artist;
    lv_obj_t *progress, *track, *elapsed, *remaining, *transport;
    lv_obj_t *prev, *play, *glyph, *forward, *stop;
    bool compact, art_known, seeking;
    uint32_t seek_duration;
    int art_side;
    uint32_t art_revision, request;
    image_bitmap_t bitmap;
    lv_image_dsc_t descriptor;
} card_binding_t;
static card_binding_t *s_cards;
static void push_state(void);

static void set_text(lv_obj_t *label, const char *text)
{
    /* Reassigning an unchanged label restarts its circular animation. */
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void available(lv_obj_t *button, bool on)
{
    /* Keep the hit target: a disabled tap must not open the card below it. */
    if (on) {
        lv_obj_remove_state(button, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    lv_obj_set_style_opa(button, on ? LV_OPA_COVER : LV_OPA_40, 0);
}

static void art_clear(card_binding_t *b)
{
    image_decode_cancel(b->request);
    b->request = 0;
    lv_obj_set_hidden(b->image, true);
    lv_obj_set_hidden(b->note, false);
    lv_image_set_src(b->image, NULL);
    lv_image_cache_drop(&b->descriptor);
    image_bitmap_free(&b->bitmap);
    memset(&b->descriptor, 0, sizeof b->descriptor);
    b->art_known = false;
}

static void art_ready(uint32_t request, image_bitmap_t *bitmap, void *user)
{
    card_binding_t *b = user;
    if (request != b->request) {
        return;
    }
    b->request = 0;
    b->art_known = true;
    b->bitmap = *bitmap;
    memset(bitmap, 0, sizeof *bitmap);
    if (!b->bitmap.pixels) {
        return;
    }
    lv_image_dsc_t *d = &b->descriptor;
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf =
        b->bitmap.format == IMAGE_DECODE_RGB565 ? LV_COLOR_FORMAT_RGB565 : LV_COLOR_FORMAT_ARGB8888;
    d->header.w = b->bitmap.width;
    d->header.h = b->bitmap.height;
    d->header.stride = b->bitmap.stride;
    d->data = b->bitmap.pixels;
    d->data_size = b->bitmap.bytes;
    lv_image_set_src(b->image, d);
    lv_obj_center(b->image);
    lv_obj_set_hidden(b->image, false);
    lv_obj_set_hidden(b->note, true);
}

static void art_update(card_binding_t *b)
{
    if (b->art_revision != s_art_revision) {
        art_clear(b);
        b->art_revision = s_art_revision;
    }
    if (!s_active || !s_art_length || !s_art_path[0] || b->request || b->art_known) {
        return;
    }
    image_file_options_t options = {
        .offset = s_art_offset,
        .length = s_art_length,
        .encoded_limit = ART_LIMIT,
        .fit_width = b->art_side,
        .fit_height = b->art_side,
        .upscale = true,
        .png_format = IMAGE_DECODE_ARGB8888,
    };
    b->request = image_decode_submit(s_art_path, &options, art_ready, b);
    /* A saturated queue returns zero; the playback UI timer retries. */
}

void os_nowplaying_set(const char *title, const char *artist, bool playing)
{
    if (!title || !title[0]) {
        os_nowplaying_clear();
        return;
    }
    if (strcmp(s_title, title) != 0 || strcmp(s_artist, artist ? artist : "") != 0) {
        for (card_binding_t *b = s_cards; b; b = b->next) {
            b->seeking = false;
        }
    }
    strlcpy(s_title, title, sizeof s_title);
    strlcpy(s_artist, artist ? artist : "", sizeof s_artist);
    s_active = true;
    s_playing = playing;
    push_state();
}

void os_nowplaying_set_artwork(const char *path, uint32_t offset, uint32_t length)
{
    if (!path || !length || length > ART_LIMIT) {
        path = "";
        offset = length = 0;
    }
    if (s_art_offset == offset && s_art_length == length && !strcmp(s_art_path, path)) {
        return;
    }
    strlcpy(s_art_path, path, sizeof s_art_path);
    s_art_offset = offset;
    s_art_length = length;
    ++s_art_revision;
    for (card_binding_t *b = s_cards; b; b = b->next) {
        art_update(b);
    }
}

void os_nowplaying_set_progress(uint32_t elapsed, uint32_t duration)
{
    s_duration = duration;
    s_elapsed = duration && elapsed > duration ? duration : elapsed;
    push_state();
}

void os_nowplaying_set_seek(void (*seek)(uint32_t elapsed))
{
    for (card_binding_t *b = s_cards; b; b = b->next) {
        b->seeking = false;
    }
    s_seek = seek;
    push_state();
}

void os_nowplaying_clear(void)
{
    s_active = s_playing = false;
    s_title[0] = s_artist[0] = '\0';
    s_elapsed = s_duration = 0;
    os_nowplaying_set_artwork(NULL, 0, 0);
    push_state();
}

void os_nowplaying_set_controls(void (*open)(void), void (*toggle)(void))
{
    s_open = open;
    s_toggle = toggle;
    push_state();
}

void os_nowplaying_set_steps(void (*prev)(void), void (*next)(void))
{
    s_prev = prev;
    s_next = next;
    for (card_binding_t *b = s_cards; b; b = b->next) {
        available(b->prev, prev != NULL);
        available(b->forward, next != NULL);
    }
}

void os_nowplaying_set_stop(void (*stop)(void))
{
    s_stop = stop;
    for (card_binding_t *b = s_cards; b; b = b->next) {
        available(b->stop, stop != NULL);
    }
}
void os_nowplaying_stop(void)
{
    if (s_stop) {
        s_stop();
    }
}
static void prev_cb(lv_event_t *e)
{
    (void)e;
    if (s_prev) {
        s_prev();
    }
}
static void next_cb(lv_event_t *e)
{
    (void)e;
    if (s_next) {
        s_next();
    }
}
static void stop_cb(lv_event_t *e)
{
    (void)e;
    os_nowplaying_stop();
}
static void toggle_cb(lv_event_t *e)
{
    (void)e;
    if (s_toggle) {
        s_toggle();
    }
}

static void time_text(char *out, size_t size, uint32_t seconds, bool remaining)
{
    snprintf(out, size, "%s%lu:%02lu", remaining ? "−" : "", (unsigned long)(seconds / 60),
        (unsigned long)(seconds % 60));
}

static void progress_text(card_binding_t *b, uint32_t elapsed)
{
    char text[32];
    time_text(text, sizeof text, elapsed, false);
    set_text(b->elapsed, text);
    time_text(text, sizeof text, s_duration > elapsed ? s_duration - elapsed : 0, true);
    set_text(b->remaining, text);
}

static uint32_t seek_position(card_binding_t *b)
{
    return (uint32_t)((uint64_t)lv_slider_get_value(b->track) * b->seek_duration / 1000);
}

static void seek_cb(lv_event_t *e)
{
    card_binding_t *b = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        b->seeking = s_active && s_seek && s_duration;
        b->seek_duration = s_duration;
    } else if (code == LV_EVENT_VALUE_CHANGED && b->seeking) {
        progress_text(b, seek_position(b));
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        bool commit = b->seeking && code == LV_EVENT_RELEASED;
        uint32_t elapsed = seek_position(b);
        b->seeking = false;
        if (commit && s_active && s_seek && s_duration == b->seek_duration) {
            s_elapsed = elapsed;
            s_seek(elapsed);
        }
        push_state();
    }
}

static void push_state(void)
{
    for (card_binding_t *b = s_cards; b; b = b->next) {
        bool was_hidden = lv_obj_is_hidden(b->card);
        lv_obj_set_hidden(b->card, !s_active);
        if (was_hidden != !s_active) {
            lv_obj_send_event(b->card, LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (!s_active) {
            b->seeking = false;
            continue;
        }
        set_text(b->title, s_title);
        set_text(b->artist, s_artist);
        lv_obj_set_hidden(b->artist, !s_artist[0]);
        set_text(b->glyph, s_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        available(b->play, s_toggle != NULL);
        bool seekable = s_seek && s_duration;
        if (!seekable || b->seek_duration != s_duration) {
            b->seeking = false;
        }
        available(b->track, seekable);
        if (!b->seeking) {
            progress_text(b, s_elapsed);
            lv_slider_set_value(
                b->track, s_duration ? (int)((uint64_t)s_elapsed * 1000 / s_duration) : 0, LV_ANIM_OFF);
        }
        art_update(b);
    }
}

/* Opening is deferred: closing the shade/lock deletes the tapped widget.
 * A PIN-protected card can control playback but never bypass authentication. */
static bool s_open_pending;
static void open_async(void *p)
{
    (void)p;
    s_open_pending = false;
    os_notify_close_shade();
    if (os_lock_is_locked()) {
        if (os_lock_has_pin()) {
            return;
        }
        os_lock_unlock();
    }
    if (s_open) {
        s_open();
    }
}

#define TAP_SLOP 40
static lv_point_t s_press;
static bool s_pressed;
static void press_lost_cb(lv_event_t *e)
{
    (void)e;
    s_pressed = false;
}
static void press_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *in = lv_indev_active();
    if (!in) {
        return;
    }
    lv_indev_get_point(in, &s_press);
    s_pressed = true;
}
static void release_cb(lv_event_t *e)
{
    (void)e;
    if (!s_pressed) {
        return;
    }
    s_pressed = false;
    if (!s_open || s_open_pending) {
        return;
    }
    lv_indev_t *in = lv_indev_active();
    if (in) {
        lv_point_t p;
        lv_indev_get_point(in, &p);
        int32_t dx = p.x - s_press.x;
        int32_t dy = p.y - s_press.y;
        if (dx * dx + dy * dy > TAP_SLOP * TAP_SLOP) {
            return;
        }
    }
    s_open_pending = true;
    lv_async_call(open_async, NULL);
}

static lv_obj_t *flat_box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static lv_obj_t *round_button(
    lv_obj_t *parent, const char *symbol, int side, uint32_t color, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, side, side);
    lv_obj_set_style_bg_color(button, lv_color_hex(color), 0);
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *glyph = label(button, side == OS_TOUCH_COMFY ? &aether_font_32 : &aether_font_26,
        side == OS_TOUCH_COMFY ? 0x291b16 : NP_INK);
    lv_label_set_text(glyph, symbol);
    lv_obj_center(glyph);
    return button;
}

static void layout_card(card_binding_t *b)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    int pad = wide || b->compact ? 16 : 20;
    /* Move 5 px from each row gap into progress so the knob fits without
     * increasing the card's height on the landscape control centre. */
    int base;
    if (b->compact) {
        base = 16;
    } else if (wide) {
        base = 8;
    } else {
        base = 20;
    }
    int gap = (base)-5;
    int side;
    if (b->compact) {
        side = 80;
    } else if (wide) {
        side = 96;
    } else {
        side = 104;
    }
    int head_h = side > OS_ROW_MIN ? side : OS_ROW_MIN;
    int progress_h = 16 + aether_font_20.line_height + (wide ? 0 : 10);
    lv_obj_set_style_pad_all(b->card, pad, 0);
    lv_obj_set_style_pad_row(b->card, gap, 0);
    lv_obj_set_height(b->card, pad * 2 + head_h + progress_h + OS_TOUCH_COMFY + gap * 2);
    lv_obj_set_height(b->head, head_h);
    lv_obj_set_size(b->art, side, side);
    lv_obj_set_style_text_font(b->title, b->compact ? &aether_font_26 : &aether_font_32, 0);
    lv_obj_set_style_text_font(b->artist, b->compact ? &aether_font_20 : &aether_font_26, 0);
    lv_obj_set_height(b->progress, progress_h);
    lv_obj_align(b->elapsed, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_align(b->remaining, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    if (b->art_side != side) {
        art_clear(b);
        b->art_side = side;
    }
    art_update(b);
}

static void card_resized(lv_event_t *e)
{
    layout_card(lv_event_get_user_data(e));
}
static void card_gone(lv_event_t *e)
{
    card_binding_t *b = lv_event_get_user_data(e);
    card_binding_t **p = &s_cards;
    while (*p && *p != b) {
        p = &(*p)->next;
    }
    if (*p) {
        *p = b->next;
    }
    /* DELETE is delivered before children die; release references first. */
    art_clear(b);
    free(b);
}

lv_obj_t *os_nowplaying_bar(lv_obj_t *parent, bool compact)
{
    if (!parent || !s_active) {
        return NULL;
    }
    card_binding_t *b = calloc(1, sizeof *b);
    if (!b) {
        return NULL;
    }
    b->compact = compact;
    b->art_revision = s_art_revision;
    b->card = lv_obj_create(parent);
    lv_obj_set_width(b->card, LV_PCT(100));
    lv_obj_set_style_bg_color(b->card, lv_color_hex(NP_SURFACE), 0);
    lv_obj_set_style_bg_opa(b->card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b->card, 0, 0);
    lv_obj_set_style_radius(b->card, 24, 0);
    lv_obj_set_scrollable(b->card, false);
    lv_obj_set_flex_flow(b->card, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(b->card, press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(b->card, release_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(b->card, press_lost_cb, LV_EVENT_PRESS_LOST, NULL);

    b->head = flat_box(b->card);
    lv_obj_set_width(b->head, LV_PCT(100));
    lv_obj_set_flex_flow(b->head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b->head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b->head, 0, 0);
    b->art = flat_box(b->head);
    lv_obj_set_style_margin_right(b->art, 24, 0);
    lv_obj_set_style_bg_color(b->art, lv_color_hex(0x44383f), 0);
    lv_obj_set_style_bg_opa(b->art, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b->art, 14, 0);
    lv_obj_set_style_clip_corner(b->art, true, 0);
    b->note = label(b->art, &aether_icons_28, NP_MUTED);
    lv_label_set_text(b->note, AETHER_SYM_MUSIC);
    lv_obj_center(b->note);
    b->image = lv_image_create(b->art);
    lv_obj_set_hidden(b->image, true);

    b->copy = flat_box(b->head);
    lv_obj_set_style_margin_right(b->copy, 16, 0);
    lv_obj_set_width(b->copy, 0);
    lv_obj_set_height(b->copy, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(b->copy, 1);
    lv_obj_set_flex_flow(b->copy, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b->copy, 8, 0);
    b->title = label(b->copy, &aether_font_32, NP_INK);
    b->artist = label(b->copy, &aether_font_26, NP_MUTED);
    lv_obj_set_width(b->title, LV_PCT(100));
    lv_obj_set_width(b->artist, LV_PCT(100));
    os_ui_label_scroll_circular(b->title);
    os_ui_label_scroll_circular(b->artist);

    b->stop = round_button(b->head, LV_SYMBOL_STOP, OS_ROW_MIN, NP_ACTION, stop_cb);
    lv_obj_set_style_bg_opa(b->stop, LV_OPA_TRANSP, 0);
    /* A small visible circle inside the full 96 px target. */
    lv_obj_t *mark = flat_box(b->stop);
    lv_obj_set_size(mark, 64, 64);
    lv_obj_set_style_bg_color(mark, lv_color_hex(NP_ACTION), 0);
    lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mark, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(mark);
    lv_obj_t *stop_glyph = lv_obj_get_child(b->stop, 0);
    lv_obj_set_parent(stop_glyph, mark);
    lv_obj_center(stop_glyph);

    b->progress = flat_box(b->card);
    lv_obj_set_width(b->progress, LV_PCT(100));
    lv_obj_set_style_pad_top(b->progress, 5, 0);
    lv_obj_set_style_pad_hor(b->progress, 5, 0);
    b->track = lv_slider_create(b->progress);
    lv_obj_set_size(b->track, LV_PCT(100), 6);
    lv_obj_set_gesture_bubble(b->track, false);
    os_touch_reach(b->track, 200, 6);
    lv_obj_add_event_cb(b->track, seek_cb, LV_EVENT_PRESSED, b);
    lv_obj_add_event_cb(b->track, seek_cb, LV_EVENT_VALUE_CHANGED, b);
    lv_obj_add_event_cb(b->track, seek_cb, LV_EVENT_RELEASED, b);
    lv_obj_add_event_cb(b->track, seek_cb, LV_EVENT_PRESS_LOST, b);
    lv_obj_set_style_bg_color(b->track, lv_color_hex(0x67535c), 0);
    lv_obj_set_style_bg_color(b->track, lv_color_hex(NP_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_border_width(b->track, 0, 0);
    lv_obj_set_style_radius(b->track, 8, 0);
    lv_obj_set_style_radius(b->track, 8, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(b->track, lv_color_hex(NP_ACCENT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(b->track, 5, LV_PART_KNOB);
    lv_obj_set_style_transform_width(b->track, 0, LV_PART_KNOB | LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(b->track, 0, LV_PART_KNOB | LV_STATE_PRESSED);
    lv_slider_set_range(b->track, 0, 1000);
    b->elapsed = label(b->progress, &aether_font_20, NP_MUTED);
    b->remaining = label(b->progress, &aether_font_20, NP_MUTED);
    b->transport = flat_box(b->card);
    lv_obj_set_size(b->transport, LV_PCT(100), OS_TOUCH_COMFY);
    lv_obj_set_flex_flow(b->transport, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b->transport, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b->transport, OS_TOUCH_GAP, 0);
    b->prev = round_button(b->transport, LV_SYMBOL_PREV, OS_ROW_MIN, NP_ACTION, prev_cb);
    b->play = round_button(b->transport, LV_SYMBOL_PAUSE, OS_TOUCH_COMFY, NP_ACCENT, toggle_cb);
    b->glyph = lv_obj_get_child(b->play, 0);
    b->forward = round_button(b->transport, LV_SYMBOL_NEXT, OS_ROW_MIN, NP_ACTION, next_cb);
    available(b->prev, s_prev != NULL);
    available(b->forward, s_next != NULL);
    available(b->stop, s_stop != NULL);
    b->next = s_cards;
    s_cards = b;
    layout_card(b);
    lv_obj_add_event_cb(b->card, card_resized, LV_EVENT_SIZE_CHANGED, b);
    lv_obj_add_event_cb(b->card, card_gone, LV_EVENT_DELETE, b);
    push_state();
    return b->card;
}
