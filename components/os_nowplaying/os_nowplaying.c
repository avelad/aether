/* See os_nowplaying.h for why this is a component and not a function in the
 * Music app. */
#include "os_nowplaying.h"

#include <string.h>
#include <stdlib.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_lock.h"
#include "os_metrics.h"
#include "os_notify.h"
#include "os_swipe.h"
#include "os_ui.h"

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
static void (*s_prev)(void);
static void (*s_next)(void);
static void (*s_stop)(void);
static lv_obj_t *s_row;      /* the swipe row, so stopping can take it away */

typedef struct step_binding {
    struct step_binding *next;
    lv_obj_t *prev, *forward;
} step_binding_t;
static step_binding_t *s_steps;

static void steps_gone(lv_event_t *e)
{
    step_binding_t *binding = lv_event_get_user_data(e);
    step_binding_t **p = &s_steps;
    while (*p && *p != binding) p = &(*p)->next;
    if (*p) *p = binding->next;
    free(binding);
}

/* Defined with the widget below; os_nowplaying_set() needs it above. */
static void push_state(void);

void os_nowplaying_set(const char *title, const char *artist, bool playing)
{
    if (title == NULL || title[0] == '\0') { os_nowplaying_clear(); return; }
    strlcpy(s_title, title, sizeof s_title);
    strlcpy(s_artist, artist ? artist : "", sizeof s_artist);
    s_playing = playing;
    s_active = true;
    push_state();
}

void os_nowplaying_clear(void)
{
    s_title[0] = s_artist[0] = '\0';
    s_active = false;
    s_playing = false;
}

void os_nowplaying_set_controls(void (*open)(void), void (*toggle)(void))
{
    s_open = open;
    s_toggle = toggle;
}

static void step_available(lv_obj_t *button, bool available)
{
    /* Retain the hit target: clearing CLICKABLE would let a disabled tap
     * open the bar underneath. LVGL suppresses input for a disabled object. */
    if (available) lv_obj_remove_state(button, LV_STATE_DISABLED);
    else lv_obj_add_state(button, LV_STATE_DISABLED);
    lv_obj_set_style_opa(button, available ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
}

void os_nowplaying_set_steps(void (*prev)(void), void (*next)(void))
{
    s_prev = prev;
    s_next = next;
    /* Existing bars survive track changes. Update their availability without
     * rebuilding either the bar or its parent screen. */
    for (step_binding_t *b = s_steps; b; b = b->next) {
        step_available(b->prev, prev != NULL);
        step_available(b->forward, next != NULL);
    }
}

static void prev_cb(lv_event_t *e) { (void)e; if (s_prev) s_prev(); }
static void next_cb(lv_event_t *e) { (void)e; if (s_next) s_next(); }

void os_nowplaying_set_stop(void (*stop)(void)) { s_stop = stop; }
void os_nowplaying_stop(void) { if (s_stop) s_stop(); }

static void row_gone(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_row) s_row = NULL;
}

static void row_delete_async(void *p)
{
    lv_obj_t *row = (lv_obj_t *)p;
    if (row != NULL && lv_obj_is_in_widget_tree(row)) lv_obj_delete(row);
}

static void stop_cb(lv_event_t *e)
{
    (void)e;
    if (s_stop) s_stop();
    /* AND THE BAR GOES WITH IT. The player publishes "nothing is playing" and
     * every screen that builds a bar from scratch will then not build one --
     * but this one is already on screen, and the lock screen builds its cards
     * once. Removing it here is what makes the gesture look like it worked.
     *
     * Deferred, because this runs from a button INSIDE the row being removed. */
    if (s_row != NULL) lv_async_call(row_delete_async, s_row);
}

/* The glyph of the bar most recently built, so a toggle can correct it.
 *
 * Cleared when that label dies: the control centre's bar is destroyed with the
 * shade, and a stale pointer here would be written into freed memory the next
 * time somebody pressed pause. */
static lv_obj_t *s_glyph;
/* The labels of the bar currently on screen, so a track change or a pause
 * reaches it without anybody rebuilding anything. */
static lv_obj_t *s_title_lbl;
static lv_obj_t *s_artist_lbl;

static void glyph_gone(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_glyph) s_glyph = NULL;
}

static void label_gone(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    if (o == s_title_lbl)  s_title_lbl = NULL;
    if (o == s_artist_lbl) s_artist_lbl = NULL;
}

/* Push the current state into whatever bar is on screen.
 *
 * A BAR IS NOT REBUILT WHEN THE MUSIC CHANGES. The control centre and the lock
 * screen each build one and leave it standing, so pausing from elsewhere -- or
 * a track simply ending and the next starting -- left them showing a name
 * nobody was playing and a glyph pointing the wrong way. The lock screen is
 * the worst of it: built once and up for hours. */
static void push_state(void)
{
    if (s_title_lbl)  lv_label_set_text(s_title_lbl, s_title);
    if (s_artist_lbl) lv_label_set_text(s_artist_lbl, s_artist);
    if (s_glyph)      lv_label_set_text(s_glyph,
                          s_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

/* THE SHADE HAS TO GET OUT OF THE WAY FIRST.
 *
 * Tapping this row in the control centre opened Music UNDERNEATH the shade,
 * which from the front looks like nothing happening -- so it was tapped again,
 * and again, and the app only appeared when the shade was finally dismissed by
 * hand. Reported as "either nothing happens or it takes ages".
 *
 * Done asynchronously because this callback belongs to an object INSIDE the
 * shade: closing it here would delete the widget whose event is still being
 * dispatched. One deferred call does the close and the open in the right
 * order, after the event has finished. */
static bool s_open_pending;

static void open_async(void *p)
{
    (void)p;
    s_open_pending = false;
    os_notify_close_shade();          /* no-op when it is not up */
    /* AND THE LOCK SCREEN -- the same trap one overlay along. Tapping the bar
     * there opened Music UNDERNEATH a full-screen lock overlay, so from the
     * front nothing happened at all.
     *
     * Only without a PIN. With one, a tap on a music bar must not be a way
     * into the device: the glyph still pauses, and that is all it may do. */
    if (os_lock_is_locked()) {
        if (os_lock_has_pin()) return;
        os_lock_unlock();
    }
    if (s_open) s_open();
}

/* A TAP WE JUDGE OURSELVES, rather than LV_EVENT_CLICKED.
 *
 * LVGL cancels a click as soon as the press travels past the scroll limit,
 * and this bar sits inside the notification shade, which scrolls. Raising the
 * limit to a sane figure for a 2x panel helped and did not finish the job: a
 * press that drifts while a finger lifts is still a scroll to LVGL, and four
 * taps in five were being thrown away.
 *
 * So the whole surface is a target and the rule is ours: press here, release
 * within TAP_SLOP of where it started, and that is a tap -- whatever the
 * ancestors thought was happening. Deliberate scrolling still travels much
 * further and is still ignored.
 *
 * The play/pause button is untouched: it is a real button, it sits on top,
 * and its own handler runs first. */
#define TAP_SLOP 40         /* 20 dp on this panel */

static lv_point_t s_press;
static bool       s_pressed;

static void press_lost_cb(lv_event_t *e) { (void)e; s_pressed = false; }

static void press_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *in = lv_indev_active();
    if (in == NULL) return;
    lv_indev_get_point(in, &s_press);
    s_pressed = true;
}

static void release_cb(lv_event_t *e)
{
    (void)e;
    if (!s_pressed) return;
    s_pressed = false;
    if (s_open == NULL || s_open_pending) return;

    lv_indev_t *in = lv_indev_active();
    if (in != NULL) {
        lv_point_t p;
        lv_indev_get_point(in, &p);
        const int32_t dx = p.x - s_press.x, dy = p.y - s_press.y;
        if (dx * dx + dy * dy > TAP_SLOP * TAP_SLOP) return;   /* a drag */
    }
    s_open_pending = true;
    lv_async_call(open_async, NULL);
}

static void toggle_cb(lv_event_t *e)
{
    (void)e;
    if (!s_toggle) return;
    s_toggle();
    /* READ BACK, NOT FLIPPED. s_toggle() publishes the state it actually
     * reached, so a player that refused to start does not get drawn as
     * playing. Without this the control centre's bar kept showing "pause"
     * after pausing -- the widget is not rebuilt while the shade is open. */
    if (s_glyph != NULL)
        lv_label_set_text(s_glyph, s_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

/* Same shape as the play/pause button, so the three read as one control. */
static lv_obj_t *step_button(lv_obj_t *bar, const char *sym, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    /* §2's floor, stated as a SIZE. These were sized by their glyph plus
     * padding and came out at 57x66 -- and an ext_click_area cannot rescue a
     * transport control: unlike an icon inside a list row, this IS the thing
     * you aim at, and three of them sit side by side where a near-miss hits
     * the wrong one. os_touch_reach() would compute a SMALLER pad than the one
     * already set here, which is how an earlier attempt made them worse. */
    lv_obj_set_size(b, OS_TOUCH_FLOOR, OS_TOUCH_FLOOR);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *g = lv_label_create(b);
    lv_label_set_text(g, sym);
    /* THE SAME FACE AS PLAY/PAUSE. At font_20 these came out 72x79 -- under
     * §2's 88 px floor, which the sweep flagged, and visibly smaller than the
     * button between them. Three transport controls of two different sizes is
     * the opposite of the uniformity this widget exists to provide. */
    lv_obj_set_style_text_font(g, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(g, lv_color_hex(0xcddffa), LV_PART_MAIN);
    lv_obj_center(g);
    return b;
}

static lv_obj_t *build_bar(lv_obj_t *parent, bool with_steps)
{
    if (parent == NULL || !s_active) return NULL;

    /* With somewhere to stop, the bar rides in a swipe row and the caller is
     * handed the ROW: it is what has to be sized and positioned, and handing
     * back the inner panel would leave callers styling something inside a
     * container they did not know existed. */
    lv_obj_t *host = parent, *row = NULL;
    if (s_stop != NULL) {
        lv_obj_t *front = os_swipe_row_create(parent, stop_cb, NULL, NULL);
        if (front != NULL) {
            host = front;
            row = lv_obj_get_parent(front);
            s_row = row;
            lv_obj_add_event_cb(row, row_gone, LV_EVENT_DELETE, NULL);
            /* The front is opaque by default so a closed row genuinely hides
             * its trash. Here the bar itself is opaque and fills the front, so
             * that job is already done -- and leaving the panel visible put a
             * dark frame around the bar, which the simulator showed plainly.
             * Stripped to nothing, and the bar below is told to fill it. */
            lv_obj_set_style_bg_opa(front, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_border_width(front, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(front, 0, LV_PART_MAIN);
            /* The row clips to its own corners, and the trash behind is
             * square: without matching the bar's radius, red showed along the
             * edge where the bar curved away from it. */
            lv_obj_set_style_radius(row, 14, LV_PART_MAIN);
            lv_obj_set_style_radius(front, 14, LV_PART_MAIN);
        }
    }

    lv_obj_t *bar = lv_obj_create(host);
    lv_obj_set_width(bar, LV_PCT(100));
    /* Inside a swipe row the bar must FILL it, not hug its text: os_swipe
     * gives its front OS_ROW_MIN as a floor and copies that height onto the
     * revealed trash, so a shorter bar leaves a red sliver showing along the
     * bottom of a row that is supposed to look closed. Seen in the simulator,
     * which is the only reason it was seen at all. */
    lv_obj_set_height(bar, row ? LV_PCT(100) : LV_SIZE_CONTENT);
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
    lv_obj_set_scrollable(bar, false);
    if (s_open != NULL) {
        lv_obj_set_clickable(bar, true);
        lv_obj_add_event_cb(bar, press_cb, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(bar, release_cb, LV_EVENT_RELEASED, NULL);
        /* LV_EVENT_PRESS_LOST fires when the press is stolen -- by a scroll,
         * or by the finger leaving the object. Either way it is not a tap. */
        lv_obj_add_event_cb(bar, press_lost_cb, LV_EVENT_PRESS_LOST, NULL);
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
    lv_obj_set_scrollable(col, false);
    /* AND NOT CLICKABLE, WHICH IS WHY THE MIDDLE OF THE BAR WAS DEAD.
     *
     * lv_obj_create() sets LV_OBJ_FLAG_CLICKABLE by default -- lv_obj.c:584 --
     * and this container has flex_grow 1, so it covers everything between the
     * icon and the button and swallowed every press that landed on the title.
     * What still worked was the narrow icon and the padding either side of it,
     * which is exactly the one-in-five that got through.
     *
     * The bubble flag is belt and braces: anything that does reach a child is
     * passed up to the bar rather than stopping here. */
    lv_obj_set_clickable(col, false);
    lv_obj_set_event_bubble(col, true);

    lv_obj_t *t = lv_label_create(col);
    s_title_lbl = t;
    lv_obj_add_event_cb(t, label_gone, LV_EVENT_DELETE, NULL);
    lv_label_set_text(t, s_title);
    os_ui_label_scroll_circular(t);
    lv_obj_set_width(t, LV_PCT(100));
    /* The text face, not the display one: titles carry accents. */
    lv_obj_set_style_text_font(t, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    if (s_artist[0] != '\0') {
        lv_obj_t *a = lv_label_create(col);
        s_artist_lbl = a;
        lv_obj_add_event_cb(a, label_gone, LV_EVENT_DELETE, NULL);
        lv_label_set_text(a, s_artist);
        os_ui_label_scroll_circular(a);
        lv_obj_set_width(a, LV_PCT(100));
        lv_obj_set_style_text_font(a, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(a, lv_color_hex(0x8fb0dd), LV_PART_MAIN);
    }

    /* Previous sits BEFORE play/pause, which is the order every transport has
     * had since cassette decks; drawing it after would put the button that
     * goes back on the right of the one that goes forward. */
    step_binding_t *steps = with_steps ? calloc(1, sizeof *steps) : NULL;
    if (steps) {
        steps->prev = step_button(bar, LV_SYMBOL_PREV, prev_cb);
        step_available(steps->prev, s_prev != NULL);
    }

    if (s_toggle != NULL) {
        lv_obj_t *b = lv_button_create(bar);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        /* Same floor as the two beside it -- see step_button(). */
        lv_obj_set_size(b, OS_TOUCH_FLOOR, OS_TOUCH_FLOOR);
        lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, toggle_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *g = lv_label_create(b);
        lv_label_set_text(g, s_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        lv_obj_set_style_text_font(g, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(g, lv_color_hex(0xcddffa), LV_PART_MAIN);
        lv_obj_center(g);
        s_glyph = g;
        lv_obj_add_event_cb(g, glyph_gone, LV_EVENT_DELETE, NULL);
    }

    if (steps) {
        steps->forward = step_button(bar, LV_SYMBOL_NEXT, next_cb);
        step_available(steps->forward, s_next != NULL);
        steps->next = s_steps;
        s_steps = steps;
        lv_obj_add_event_cb(bar, steps_gone, LV_EVENT_DELETE, steps);
    }
    return row ? row : bar;
}

lv_obj_t *os_nowplaying_bar(lv_obj_t *parent) { return build_bar(parent, true); }
