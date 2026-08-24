/* See os_nowplaying.h for why this is a component and not a function in the
 * Music app. */
#include "os_nowplaying.h"

#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"

#define TITLE_MAX   64
#define ARTIST_MAX  48

/* Written by the player's task, read by the LVGL task building a bar.
 *
 * Both go through the UI lock in practice -- os_nowplaying_set() is called
 * from the Music app's own callbacks, which run on the LVGL task -- so no
 * additional locking is taken here. If a player ever publishes from a decode
 * task this needs revisiting, and that is worth saying out loud rather than
 * discovering through a torn title. */
static char s_title[TITLE_MAX];
static char s_artist[ARTIST_MAX];
static bool s_active;
static bool s_playing;
static void (*s_open)(void);
static void (*s_toggle)(void);

void os_nowplaying_set(const char *title, const char *artist, bool playing)
{
    if (title == NULL || title[0] == '\0') { os_nowplaying_clear(); return; }
    strlcpy(s_title, title, sizeof s_title);
    strlcpy(s_artist, artist ? artist : "", sizeof s_artist);
    s_playing = playing;
    s_active = true;
}

void os_nowplaying_clear(void)
{
    s_title[0] = s_artist[0] = '\0';
    s_active = false;
    s_playing = false;
}

bool os_nowplaying_active(void)  { return s_active; }
bool os_nowplaying_playing(void) { return s_playing; }

void os_nowplaying_set_controls(void (*open)(void), void (*toggle)(void))
{
    s_open = open;
    s_toggle = toggle;
}

static void open_cb(lv_event_t *e)   { (void)e; if (s_open)   s_open(); }

static void toggle_cb(lv_event_t *e)
{
    (void)e;
    if (s_toggle) s_toggle();
    /* The glyph is corrected by the caller rebuilding the bar. Flipping it
     * here would show "playing" for a player that refused to start. */
}

lv_obj_t *os_nowplaying_bar(lv_obj_t *parent)
{
    if (parent == NULL || !s_active) return NULL;

    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1f3b63), LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 14, LV_PART_MAIN);
    /* Half again the original, which was cramped enough that the artist line
     * read as a footnote rather than as part of the same object. */
    lv_obj_set_style_pad_all(bar, 15, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 15, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    if (s_open != NULL) {
        lv_obj_add_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(bar, open_cb, LV_EVENT_CLICKED, NULL);
    }

    /* A glyph rather than the cover. The artwork lives in the player's own
     * decoded buffer and handing that around would tie this widget's lifetime
     * to a track change; the mark is only here to say "music". */
    lv_obj_t *ic = lv_label_create(bar);
    lv_label_set_text(ic, AETHER_SYM_MUSIC);
    lv_obj_set_style_text_font(ic, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xcddffa), LV_PART_MAIN);

    lv_obj_t *col = lv_obj_create(bar);
    lv_obj_remove_style_all(col);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_width(col, 0);           /* grow decides it; 0 lets it shrink */
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(col);
    lv_label_set_text(t, s_title);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, LV_PCT(100));
    /* The text face, not the display one: titles carry accents. */
    lv_obj_set_style_text_font(t, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    if (s_artist[0] != '\0') {
        lv_obj_t *a = lv_label_create(col);
        lv_label_set_text(a, s_artist);
        lv_label_set_long_mode(a, LV_LABEL_LONG_DOT);
        lv_obj_set_width(a, LV_PCT(100));
        lv_obj_set_style_text_font(a, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(a, lv_color_hex(0x8fb0dd), LV_PART_MAIN);
    }

    if (s_toggle != NULL) {
        lv_obj_t *b = lv_button_create(bar);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(b, 9, LV_PART_MAIN);
        lv_obj_set_ext_click_area(b, 18);
        lv_obj_add_event_cb(b, toggle_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *g = lv_label_create(b);
        lv_label_set_text(g, s_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        lv_obj_set_style_text_font(g, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(g, lv_color_hex(0xcddffa), LV_PART_MAIN);
        lv_obj_center(g);
    }
    return bar;
}
