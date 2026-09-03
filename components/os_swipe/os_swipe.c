#include "os_swipe.h"
#include "os_metrics.h"

#include "aether_font.h"
#include "os_haptic.h"

/* How far the row slides, which is also the trash button's width. Wide enough
 * to be a comfortable target on glass rather than a decoration. */
#define REVEAL_PX   88
#define SLIDE_MS    160

/* The one open row, so the screen never carries two armed deletes. Weak by
 * design: it is cleared whenever the row is deleted, and os_swipe_close_open()
 * exists so a list rebuild can drop it before the object goes away. */
static lv_obj_t *s_open;

/* The row whose gesture we just handled. LVGL delivers LV_EVENT_CLICKED on the
 * release that ENDS a swipe — press and release land on the same object, so as
 * far as the click machinery is concerned it was a tap. Without swallowing that
 * one click, every swipe-to-open was immediately followed by a tap-to-close and
 * the row snapped shut: the animation ran out to -77 px and straight back. */
static lv_obj_t *s_gesture_row;

/* WHERE THE FINGER WENT DOWN, so a drag can be told from a tap.
 *
 * LVGL suppresses the click that ends a scroll -- when it knows the scroll was
 * its own. These rows translate themselves under the finger to reveal the
 * delete panel, and that movement is enough to leave the list's scroll and the
 * row's gesture disagreeing about what just happened: a flick down the contact
 * list would land as a tap on whichever row the finger lifted from, and open
 * somebody at random.
 *
 * A tap is a press and a release in the same place. Sixteen pixels is under a
 * millimetre and a half on this panel -- more than a finger wobbles holding
 * still, far less than any deliberate drag. */
#define TAP_SLOP_PX 16
static lv_point_t s_press_at;

static void front_press(lv_event_t *e)
{
    (void)e;
    lv_indev_t *ind = lv_indev_active();
    if (ind) lv_indev_get_point(ind, &s_press_at);
}

/* True when the pointer has travelled far enough since the press that this was
 * a drag, whatever LVGL decided to call it. */
static bool moved_since_press(void)
{
    lv_indev_t *ind = lv_indev_active();
    if (!ind) return false;
    lv_point_t now;
    lv_indev_get_point(ind, &now);
    const int32_t dx = now.x - s_press_at.x, dy = now.y - s_press_at.y;
    return (dx * dx + dy * dy) > (TAP_SLOP_PX * TAP_SLOP_PX);
}

static void slide_exec(void *obj, int32_t v)
{
    lv_obj_set_style_translate_x((lv_obj_t *)obj, v, LV_PART_MAIN);
}

/* Keep the red panel exactly the shape and height of the front, whatever the
 * caller styled it to be.
 *
 * Two bugs lived here, and both showed as red pixels leaking out below a closed
 * row. The trash was LV_PCT(100) of a parent sized LV_SIZE_CONTENT -- a circular
 * dependency LVGL resolves against the height of the *previous* layout, so on
 * any pass where the front grew the red panel was left a few pixels taller. And
 * the outer clipped with radius 0 while every caller rounds the front to 10, so
 * the square corners of the panel behind showed past the rounded ones in front.
 *
 * Deriving both from the front, on the event that fires when the front settles,
 * is what makes it hold for any row height and any radius. */
static void front_settled_cb(lv_event_t *e)
{
    lv_obj_t *front = lv_event_get_target(e);
    lv_obj_t *outer = lv_obj_get_parent(front);
    lv_obj_t *trash = lv_obj_get_child(outer, 0);
    if (!trash || trash == front) return;

    int32_t h = lv_obj_get_height(front);
    if (h > 0 && lv_obj_get_height(trash) != h) lv_obj_set_height(trash, h);

    int32_t r = lv_obj_get_style_radius(front, LV_PART_MAIN);
    if (lv_obj_get_style_radius(outer, LV_PART_MAIN) != r)
        lv_obj_set_style_radius(outer, r, LV_PART_MAIN);
}

static void slide_to(lv_obj_t *front, int32_t to)
{
    lv_anim_delete(front, slide_exec);
    int32_t from = lv_obj_get_style_translate_x(front, LV_PART_MAIN);
    if (from == to) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, front);
    lv_anim_set_exec_cb(&a, slide_exec);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, SLIDE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void close_row(lv_obj_t *front)
{
    if (!front) return;
    slide_to(front, 0);
    if (s_open == front) s_open = NULL;
}

void os_swipe_close_open(void)
{
    s_gesture_row = NULL;
    if (!s_open) return;
    /* No animation here: the caller is usually about to delete the object, and
     * animating something that is about to be freed is how a use-after-free
     * gets written. */
    lv_anim_delete(s_open, slide_exec);
    lv_obj_set_style_translate_x(s_open, 0, LV_PART_MAIN);
    s_open = NULL;
}

static void open_row(lv_obj_t *front)
{
    if (s_open && s_open != front) close_row(s_open);
    s_open = front;
    slide_to(front, -REVEAL_PX);
    os_haptic_tick();
}

static void front_gesture_cb(lv_event_t *e)
{
    lv_obj_t *front = lv_event_get_target(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;    /* a synthetic event has no input device behind it */
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) return;
    s_gesture_row = front;          /* swallow the click this release will raise */
    if (dir == LV_DIR_LEFT) open_row(front);
    else                    close_row(front);
}

/* A tap closes an open row instead of activating it: a revealed delete must not
 * be dismissable straight into opening the thing it was about to remove.
 *
 * Registered BEFORE the app's own click handler and stopping the event when it
 * consumes the tap. That ordering is why the app's callback keeps its own
 * user-data — wrapping it would have meant this component owning the event's
 * user-data field, and every caller reading its list index out of somewhere
 * else. */
static void front_click_guard(lv_event_t *e)
{
    lv_obj_t *front = lv_event_get_target(e);
    if (moved_since_press()) {
        /* Scrolled past, not tapped. */
        s_gesture_row = NULL;
        lv_event_stop_processing(e);
        return;
    }
    if (s_gesture_row == front) {
        /* This "click" is only the end of the swipe. */
        s_gesture_row = NULL;
        lv_event_stop_processing(e);
        return;
    }
    if (s_open == front) {
        close_row(front);
        lv_event_stop_processing(e);   /* the app's handler must not also run */
    }
}

static void trash_guard(lv_event_t *e)
{
    /* You can only delete what you have revealed. The trash sits in the tree
     * whether or not the row is open — hidden behind an opaque front panel, so
     * a finger can never reach it — but a synthetic click can, and the smoke
     * run's click-fuzz duly deleted the simulator's sample files on every pass.
     * A closed row swallows the click rather than acting on it. */
    lv_obj_t *outer = lv_obj_get_parent(lv_event_get_target(e));
    lv_obj_t *front = lv_obj_get_child(outer, 1);
    if (s_open != front) {
        lv_event_stop_processing(e);
        return;
    }
    /* The row is about to be deleted by the app's handler; forget it first so
     * nothing animates a freed object afterwards. */
    s_open = NULL;
    os_haptic_click();
}

lv_obj_t *os_swipe_row_create(lv_obj_t *parent, lv_event_cb_t on_delete,
                              lv_event_cb_t on_click, void *user)
{
    lv_obj_t *outer = lv_obj_create(parent);
    lv_obj_set_width(outer, LV_PCT(100));
    lv_obj_set_height(outer, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(outer, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(outer, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(outer, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(outer, 0, LV_PART_MAIN);
    lv_obj_remove_flag(outer, LV_OBJ_FLAG_SCROLLABLE);
    /* The front slides past the edge; without clipping it would draw over the
     * row beside it. */
    lv_obj_set_style_clip_corner(outer, true, LV_PART_MAIN);

    /* The trash, revealed. Created first so it sits behind the front panel, and
     * so front_settled_cb can find it as child 0. Its height is set from the
     * front rather than as a percentage of a SIZE_CONTENT parent. */
    lv_obj_t *trash = lv_button_create(outer);
    lv_obj_set_size(trash, REVEAL_PX, 1);
    lv_obj_align(trash, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(trash, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(trash, lv_color_hex(0xb3272b), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(trash, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(trash, trash_guard, LV_EVENT_CLICKED, NULL);
    if (on_delete) lv_obj_add_event_cb(trash, on_delete, LV_EVENT_CLICKED, user);

    lv_obj_t *ti = lv_label_create(trash);
    lv_label_set_text(ti, LV_SYMBOL_TRASH);
    lv_obj_set_style_text_color(ti, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(ti);

    /* The front panel: opaque, so the trash is genuinely hidden when closed. */
    lv_obj_t *front = lv_obj_create(outer);
    lv_obj_set_width(front, LV_PCT(100));
    lv_obj_set_height(front, LV_SIZE_CONTENT);
    /* §2's floor, in the one place that covers five apps. Contacts, Files,
     * Gallery, Notes and the Recorder all build their rows through here, and
     * every one was between 41 and 72 px tall — the height its text happened to
     * need, never a decision about a finger.
     *
     * ON THE FRONT, NOT THE OUTER. front_settled_cb copies the FRONT's height
     * onto the trash button, so a minimum on the container would have grown the
     * row and left the revealed delete exactly as short as it was — which is
     * what --audit-touch was reporting as "88 x 41": 88 wide by design, and as
     * tall as whatever it hangs off. The outer is SIZE_CONTENT around this, so
     * it follows. */
    lv_obj_set_height(front, OS_ROW_MIN);   /* §2's floor -- a HEIGHT, see os_metrics.h */
    lv_obj_set_style_bg_color(front, lv_color_hex(0x0e1116), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(front, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(front, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(front, 0, LV_PART_MAIN);
    lv_obj_remove_flag(front, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(front, LV_OBJ_FLAG_CLICKABLE);
    /* Without clearing this the gesture is delivered to the layer, not here —
     * the same trap that makes Maps close itself when you pan. */
    lv_obj_remove_flag(front, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(front, front_settled_cb, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_add_event_cb(front, front_settled_cb, LV_EVENT_STYLE_CHANGED, NULL);
    lv_obj_add_event_cb(front, front_gesture_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(front, front_press, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(front, front_click_guard, LV_EVENT_CLICKED, NULL);
    if (on_click) lv_obj_add_event_cb(front, on_click, LV_EVENT_CLICKED, user);

    return front;
}
