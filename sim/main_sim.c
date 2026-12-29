/* Simulator entry point — mirrors main/app_main.c so the boot path being
 * exercised is the real one: same init order, same splash, same first-boot
 * wizard, same app registrations. If app_main.c gains a step, this needs it
 * too; that duplication is the price of not putting #ifdefs through production
 * code. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "lvgl.h"
#include "lvgl_private.h"   /* obj classes, the slider struct, lv_text_encoded_next */
#include "nvs_flash.h"

#include "app_alarms.h"
#include "app_calculator.h"
#include "app_calendar.h"
#include "app_camera.h"
#include "app_compass.h"
#include "app_files.h"
#include "app_gallery.h"
#include "os_palette.h"
#include "os_fmt.h"
#include "os_appload.h"
#include "os_modal.h"
#include "os_filesvc.h"
#include "os_dirwalk.h"
#include "app_gpsinfo.h"
#include "app_launcher.h"
#include "app_level.h"
#include "app_maps.h"
#include "mesh_nodedb.h"
#include "app_music.h"
#include "app_notes.h"
#include "app_contacts.h"
#include "app_meshtastic.h"
#include "app_recorder.h"
#include "app_traffic.h"
#include "svc_air.h"
#include "app_ble.h"
#include "app_nfc.h"
#include "app_infrared.h"
#include "app_subghz.h"
#include "app_espectro.h"
#include "app_wifi.h"
#include "app_net.h"
#include "app_store.h"
#include "app_updates.h"
#include "os_update.h"
#include "os_words.h"
#include "app_settings.h"
#include "os_codeinfo.h"
#include "app_stopwatch.h"
#include "app_timer.h"
#include "board.h"
#include "os_audio.h"
#include "os_volume.h"
#include "esp_timer.h"
#include "os_core.h"
#include "vendor_db.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_input.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "os_lock.h"
#include "os_list.h"
#include "os_notify.h"
#include "os_front_led.h"
#include "os_power.h"
#include "os_kbdled.h"
#include "os_nowplaying.h"
#include "os_powermenu.h"
#include "os_store.h"
#include "os_setup.h"
#include "os_magcal.h"
#include "os_time.h"
#include "os_ui.h"
#include "svc_scan.h"
#include "svc_gatt.h"
#include "svc_trackers.h"

void os_ui_sim_pump(void);
void os_ui_sim_run_after_refresh(void);
/* What the board stub was told; see sim/board_sim.c. */
bool board_sim_coproc_powered(void);
bool board_sim_lora_asleep(void);
void os_ui_sim_touch(int32_t x, int32_t y, bool pressed);
void os_ui_sim_touch2(int32_t x1, int32_t y1, bool down1, int32_t x2, int32_t y2, bool down2);
bool os_ui_sim_screenshot(const char *path);
#include "os_svc.h"
#include "svc_alarms.h"
#include "svc_gnss.h"
#include "svc_net.h"
#include "os_sort.h"
#include "svc_netscan.h"
#include "svc_tiles.h"
#include "svc_calendar.h"
#include "svc_timer.h"
#include "os_ring.h"

/* Check the real renderer's knob rectangle at both endpoints, including the
 * pressed growth. Run after --shot navigation to exercise production layouts. */
static void check_slider_ends(lv_obj_t *o, int *checked, int *bad)
{
    if (lv_obj_is_hidden(o)) {
        return;
    }
    if (lv_obj_check_type(o, &lv_slider_class)) {
        lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
        lv_obj_update_layout(o);
        int32_t saved = lv_slider_get_value(o);
        lv_state_t state = lv_obj_get_state(o);
        for (int pressed = 0; pressed < 2; pressed++) {
            if (pressed) {
                lv_obj_add_state(o, LV_STATE_PRESSED);
            } else {
                lv_obj_remove_state(o, LV_STATE_PRESSED);
            }
            /* Finish the theme transition before measuring the grown knob. */
            usleep(350000);
            lv_anim_refr_now();
            for (int end = 0; end < 2; end++) {
                lv_slider_set_value(
                    o, end ? lv_slider_get_max_value(o) : lv_slider_get_min_value(o), LV_ANIM_OFF);
                lv_obj_invalidate(o);
                lv_refr_now(NULL);
                lv_area_t knob = ((lv_slider_t *)o)->right_knob_area;
                /* The parent clips at its border box, not its content box. */
                lv_area_t parent;
                lv_obj_get_coords(lv_obj_get_parent(o), &parent);
                (*checked)++;
                if (knob.x1 < parent.x1 || knob.x2 > parent.x2 || knob.y1 < parent.y1 ||
                    knob.y2 > parent.y2) {
                    printf("E slider-ends: end=%d pressed=%d knob=%d,%d..%d,%d parent=%d,%d..%d,%d\n", end,
                        pressed, (int)knob.x1, (int)knob.y1, (int)knob.x2, (int)knob.y2, (int)parent.x1,
                        (int)parent.y1, (int)parent.x2, (int)parent.y2);
                    (*bad)++;
                }
                /* Staying inside the parent is not enough: at zero the knob
                 * can still cover a neighbouring icon or label. */
                lv_obj_t *container = lv_obj_get_parent(o);
                for (uint32_t i = 0; i < lv_obj_get_child_count(container); i++) {
                    lv_obj_t *sibling = lv_obj_get_child(container, i);
                    if (sibling == o || lv_obj_is_hidden(sibling)) {
                        continue;
                    }
                    lv_area_t sibling_coords;
                    lv_obj_get_coords(sibling, &sibling_coords);
                    if (knob.x1 <= sibling_coords.x2 && knob.x2 >= sibling_coords.x1 &&
                        knob.y1 <= sibling_coords.y2 && knob.y2 >= sibling_coords.y1) {
                        printf("E slider-ends: end=%d pressed=%d knob overlaps sibling %u\n", end, pressed,
                            (unsigned)i);
                        (*bad)++;
                    }
                }
            }
        }
        lv_slider_set_value(o, saved, LV_ANIM_OFF);
        if (!(state & LV_STATE_PRESSED)) {
            lv_obj_remove_state(o, LV_STATE_PRESSED);
        }
        usleep(350000);
        lv_anim_refr_now();
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        check_slider_ends(lv_obj_get_child(o, i), checked, bad);
    }
}

/* Largest scroll offset anywhere on the active screen. Reading it back beats
 * any attempt to find a scrollbar in the pixels, and it is exactly what the
 * "a refresh loses my place" bug is about. */
static void walk_scroll(lv_obj_t *o, int32_t *worst)
{
    int32_t y = lv_obj_get_scroll_y(o);
    if (y > *worst) {
        *worst = y;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        walk_scroll(lv_obj_get_child(o, i), worst);
    }
}

/* Every LVGL turn in this file goes through here, holding the same lock the
 * services take. Without it the render loop and a service task walk LVGL's
 * structures at the same time and corrupt the heap.
 *
 * The timing is not curiosity. A single refresh that never returns is what a
 * scaled encoded JPEG did to Music -- the UI stopped dead with the draw lock
 * held, and from outside it looked like the whole simulator had hung. An
 * infinite frame cannot be reported after the fact, but the merely slow one
 * that precedes it can, and that is the warning worth having. */
static int s_slow_frames;

static uint32_t sim_tick(void)
{
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    os_ui_lock();
    uint32_t next = lv_timer_handler();
    os_ui_unlock();
    os_ui_sim_run_after_refresh();   /* outside the handler, as on the board */
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    if (ms > 250) {
        printf("E frame: one refresh took %.0f ms\n", ms);
        s_slow_frames++;
    }
    return next;
}

/* Drive every scrollable thing under `o`, hard, in both directions. The
 * calendar's continuous month scroll crashed on exactly this and nothing
 * automated was exercising it. */
static void thrash_scroll(lv_obj_t *o, int depth)
{
    if (!o || depth > 8) {
        return;
    }
    if (lv_obj_is_scrollable(o)) {
        for (int i = 0; i < 12; i++) {
            lv_obj_scroll_by(o, 0, -400, LV_ANIM_OFF);
            sim_tick();
        }
        for (int i = 0; i < 24; i++) {
            lv_obj_scroll_by(o, 0, 400, LV_ANIM_OFF);
            sim_tick();
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        thrash_scroll(lv_obj_get_child(o, i), depth + 1);
    }
}

/* Scrolling that does not scroll is the failure this misses otherwise.
 *
 * thrash_scroll() proves only that dragging does not crash. If content runs off
 * the bottom of a container and the container will not move — a view root left
 * with SCROLLABLE cleared, say, which is exactly how the alarm editor hid
 * everything below the day circles in landscape — the sweep was silent. So:
 * find containers whose content genuinely overflows, ask them to move, and
 * check they did. */
static int s_scroll_stuck;
static int s_name_bad;
static int s_clip_bad;
static const char *const LANG_NAME[] = {"EN", "ES", "FR", "DE", "IT", "PT"};

/* A label wider than the box it sits in is text the user cannot read, and it
 * looks like a rendering glitch rather than a layout mistake — so it survives
 * review. LONG_DOT and LONG_SCROLL are deliberate, and excluded. */
static void check_clipping(lv_obj_t *o, const char *app)
{
    /* A hidden label is not on screen, so it cannot be read clipped either:
     * the status bar's "EXT" waits in an empty, hidden-only cluster. */
    if (lv_obj_check_type(o, &lv_label_class) && !lv_obj_is_hidden(o)) {
        lv_label_long_mode_t lm = lv_label_get_long_mode(o);
        /* Only text a person reads. An icon is one glyph from the private-use
         * block, and it sits in a box measured to it — flagging those buried
         * the one real finding under four false ones. */
        const char *t = lv_label_get_text(o);
        bool readable = false;
        for (const char *c = t ? t : ""; *c; c++) {
            if ((*c >= 'A' && *c <= 'z') || (*c >= '0' && *c <= '9')) {
                readable = true;
                break;
            }
        }
        if (readable && (lm == LV_LABEL_LONG_MODE_CLIP || lm == LV_LABEL_LONG_MODE_WRAP)) {
            lv_obj_t *par = lv_obj_get_parent(o);
            if (par) {
                int32_t w = lv_obj_get_width(o), pw = lv_obj_get_content_width(par);
                if (pw > 0 && w > pw + 2) {
                    char txt[40];
                    snprintf(txt, sizeof txt, "%s", lv_label_get_text(o));
                    printf("E clip: %-11s label %d px in a %d px box: \"%s\"\n", app, (int)w, (int)pw, txt);
                    s_clip_bad++;
                }
            }
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        check_clipping(lv_obj_get_child(o, i), app);
    }
}

/* TEXT THAT RUNS OFF THE SCREEN.
 *
 * check_clipping() compares a label with its PARENT, and that is a much weaker
 * test than it reads as: most parents are LV_SIZE_CONTENT, so a
 * label that grows simply makes its parent grow with it — off the edge of the
 * panel, where the check is still perfectly happy. Setting the theme font to
 * 32 px, which visibly breaks screens, produces zero findings from it.
 *
 * This one asks the only question that cannot be argued with: is the text
 * inside the display? A label whose ink starts left of zero or ends past the
 * panel is unreadable, full stop.
 *
 * SCROLLABLE ANCESTORS ARE THE EXCEPTION: a horizontally scrollable container
 * is supposed to hold more than fits — Home's pager is one — so walk up and let
 * that through.
 *
 * NOTHING IS EXCUSED FOR HAVING GESTURE_BUBBLE CLEARED: such a clause would
 * excuse the whole OS (a label parked at x = -400 would produce no finding),
 * and Maps' pan surface needs no exemption because its tiles are not labels.
 * The negative control checks exactly this. */
static int s_offscreen;

static bool scrolls_horizontally(lv_obj_t *o)
{
    for (lv_obj_t *p = o; p != NULL; p = lv_obj_get_parent(p)) {
        /* Scrollable is not enough: LVGL's default scroll_dir is LV_DIR_ALL,
         * and almost every container is scrollable, so testing the FLAG excused
         * the entire OS — the negative control's label at x = -400 produced
         * nothing. What matters is whether there is real content to the side,
         * which is what a horizontal scroller actually has. */
        if (lv_obj_is_scrollable(p) && (lv_obj_get_scroll_left(p) > 0 || lv_obj_get_scroll_right(p) > 0)) {
            return true;
        }
    }
    return false;
}

static void check_offscreen(lv_obj_t *o, const char *app, const char *lang)
{
    if (lv_obj_check_type(o, &lv_label_class) && !lv_obj_is_hidden(o)) {
        const char *t = lv_label_get_text(o);
        if (t && t[0] && !scrolls_horizontally(o)) {
            lv_area_t a;
            lv_obj_get_coords(o, &a);
            int32_t scr = lv_display_get_horizontal_resolution(NULL);
            /* 2 px of slack for rounding; a real overflow is never that small. */
            if (a.x1 < -2 || a.x2 > scr + 2) {
                char txt[40];
                snprintf(txt, sizeof txt, "%s", t);
                printf("E offscreen: %-11s %s  x %d..%d of %d: \"%s\"\n", app, lang, (int)a.x1, (int)a.x2,
                    (int)scr, txt);
                s_offscreen++;
            }
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        check_offscreen(lv_obj_get_child(o, i), app, lang);
    }
}

/* A row you cannot tap.
 *
 * lv_obj_create() sets LV_OBJ_FLAG_CLICKABLE, and LVGL hit-tests children
 * before their parent -- so an inert container laid over a button eats the
 * press and the button never hears it. The text column inside a list row is
 * exactly that shape, and it made the whole middle of every Music row dead:
 * the title, the artist, everything but the little icon at the left edge.
 *
 * Nothing caught it. --smoke sends LV_EVENT_CLICKED straight to the object, so
 * it never asked what a finger would have hit; the golden images look right,
 * because the row draws perfectly well. It took a real touch at real
 * coordinates, and then it was invisible for as long as this app has existed.
 *
 * The rule: a clickable object with no handler of its own, sitting inside one
 * that does have a click handler, is a hole in that handler's target. */
/* "Does anything listen to this object at all." LVGL 9 exposes no way to read
 * back an event descriptor's filter, so the question has to be the coarser one
 * -- which is enough, because the shape being hunted is a container nobody ever
 * attached anything to. */
static bool has_any_cb(lv_obj_t *o)
{
    return lv_obj_get_event_count(o) > 0;
}

static int s_dead_zone;

/* `owner` is the nearest ancestor that actually listens for a press. The first
 * version of this passed a bare "somewhere under something clickable" flag and
 * reported 40 boxes an app, because every app root handles the back gesture --
 * so everything on every screen was under something clickable and the one real
 * finding drowned. What matters is proportion and size: an inert box that
 * covers most of a ROW is a row you cannot tap, while the same box over a whole
 * screen is just a layout container with room around it. */
static void check_dead_zones(lv_obj_t *o, const char *app, lv_obj_t *owner, int depth)
{
    if (!o || depth > 12) {
        return;
    }
    bool clickable = lv_obj_is_clickable(o) && !lv_obj_is_hidden(o);
    bool handles = clickable && has_any_cb(o);

    if (owner && clickable && !handles) {
        lv_area_t a, b;
        lv_obj_get_coords(o, &a);
        lv_obj_get_coords(owner, &b);
        long mine = (long)lv_area_get_width(&a) * lv_area_get_height(&a);
        long theirs = (long)lv_area_get_width(&b) * lv_area_get_height(&b);
        /* A control, not a screen; and swallowing half of it or more. The
         * threshold is a screen-width strip 240 px tall, taken from the panel
         * rather than from a hardcoded 540 — the two panels differ by 5 %, and
         * a fixed number would mean this check was subtly stricter on one. */
        long strip = (long)board_info()->screen_w * 240;
        if (theirs > 0 && theirs <= strip && mine * 2 >= theirs) {
            printf("E tap: %-11s %dx%d inert box swallows %ld%% of a %dx%d control\n", app,
                (int)lv_area_get_width(&a), (int)lv_area_get_height(&a), mine * 100 / theirs,
                (int)lv_area_get_width(&b), (int)lv_area_get_height(&b));
            s_dead_zone++;
        }
    }

    lv_obj_t *next = handles ? o : owner;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        check_dead_zones(lv_obj_get_child(o, i), app, next, depth + 1);
    }
}

/* --------------------------------------------------------------- touch
 *
 * UI-DESIGN §9: the floor from §2 is 88 px, which is 7.0 mm on this panel and
 * the smaller of Material's 48 dp and Apple's 44 pt.
 *
 * THE NUMBER IS THE HIT AREA, NOT THE DRAWING. §2's central point is that the
 * two are separate decisions: a 46 px circle with ext_click_area 24 reaches 94
 * and is legal. lv_obj_get_click_area() returns exactly that expanded
 * rectangle, so this asks LVGL the same question the touch layer asks.
 *
 * And the reason this check has to exist at all, from APP-PATTERN §8: LOOKING
 * AT A SCREENSHOT IS NOT CHECKING A TOUCH TARGET. On a desk the panel is three
 * times its real size, and every one of these buttons looks comfortable. */
#define TOUCH_FLOOR 88

static int s_small_target;
static int s_touch_grown;
static int s_off_centre;

/* THE RATCHET, and why the gate is a shape rather than a zero.
 *
 * The first run of this check found 421 controls under the floor. A gate that
 * failed on all of them would be switched off inside a day, and a check that
 * only prints is precisely what §9 calls the weakest kind of document. So the
 * gate is the DEBT AS MEASURED: any app that grows past its number fails.
 *
 * What it catches: every control added below the floor from here on, which is
 * the failure mode that produced 421 in the first place.
 *
 * What it does not: a control shrinking inside an app whose total is unchanged.
 * Said plainly rather than left for someone to discover.
 *
 * LOWER A NUMBER WHEN YOU FIX ONE. The run prints when an app comes in under
 * its baseline, because a ratchet nobody tightens is a ratchet that rots. */
/* WHY THE UNIT IS A SHAPE AND NOT A CONTROL.
 *
 * The first ratchet counted instances, and BLE came back 15, 17, 18 and 22 on
 * four consecutive runs — because its list has one row per Bluetooth device in
 * the room, and how many of those there are is not a property of this code. A
 * gate that fails on a busy café is a gate somebody disables.
 *
 * A list of forty short rows is ONE defect anyway, not forty: the row builder
 * is a single place, and fixing it fixes all of them. So the tally is the set
 * of distinct (app, width, height) pairs, quantised to 8 px so that a 68 px
 * cell and a 69 px cell — the same defect, differing by rounding — count once.
 *
 * The per-instance lines above still print. They are the map of the debt; this
 * is the wall in front of adding to it. */
#define SHAPE_BUCKET 8
#define SHAPE_MAX    256

static struct {
    const char *app;
    int w, h;
} s_shapes[SHAPE_MAX];
static int s_nshapes;

/* True if this (app, size) has not been seen this run. */
static bool shape_is_new(const char *app, int w, int h)
{
    int wb = w / SHAPE_BUCKET, hb = h / SHAPE_BUCKET;
    for (int i = 0; i < s_nshapes; i++) {
        if (s_shapes[i].w == wb && s_shapes[i].h == hb && !strcmp(s_shapes[i].app, app)) {
            return false;
        }
    }
    if (s_nshapes < SHAPE_MAX) {
        s_shapes[s_nshapes++] = (typeof(*s_shapes)){app, wb, hb};
    }
    return true;
}

static struct {
    const char *app;
    int max;
    bool soft;
    int seen;
} TOUCH_BASELINE[] = {
    /* 20 keys, in TWO shapes. Landscape basic is four rows under a header that
     * is itself 88 px, in 520: 74 px keys, and 88 would need 55 px more than the
     * screen has. Portrait basic is five rows in the half of the key area the
     * scientific layout uses for its functions -- left empty on purpose so
     * switching modes never moves a key -- which leaves 83. */
    {"maps", 0},
    {"calculator", 2},
};

static int s_touch_unbaselined;

static void touch_tally(const char *app)
{
    for (size_t i = 0; i < sizeof TOUCH_BASELINE / sizeof *TOUCH_BASELINE; i++) {
        if (!strcmp(TOUCH_BASELINE[i].app, app)) {
            TOUCH_BASELINE[i].seen++;
            return;
        }
    }
    /* No row means this app has never had one under the floor, so its baseline
     * is zero and this is a regression. Counted once per app, not per finding. */
    s_touch_unbaselined++;
}

/* Returns the number of apps that grew. Prints both directions. */
static int touch_verdict(void)
{
    int grown = s_touch_unbaselined ? 1 : 0;
    if (s_touch_unbaselined) {
        printf(
            "E touch: %d control(s) under the floor in app(s) with no "
            "baseline row -- fix them, or add the row and say why\n",
            s_touch_unbaselined);
    }

    if (s_off_centre) {
        printf("E centre: %d button(s) cut, or with the words off the middle\n", s_off_centre);
        grown++;
    }

    for (size_t i = 0; i < sizeof TOUCH_BASELINE / sizeof *TOUCH_BASELINE; i++) {
        int seen = TOUCH_BASELINE[i].seen, max = TOUCH_BASELINE[i].max;
        if (seen > max) {
            printf("E touch: %-11s has %d control(s) under %d px, baseline %d\n", TOUCH_BASELINE[i].app, seen,
                TOUCH_FLOOR, max);
            grown++;
        } else if (seen < max && !TOUCH_BASELINE[i].soft) {
            printf("I touch: %-11s is down to %d from %d -- lower the baseline\n", TOUCH_BASELINE[i].app,
                seen, max);
        }
    }
    return grown;
}

/* What to call the thing in the report. A bare "46x46 button" in an app with
 * nine of them is a finding nobody can act on. */
static const char *touch_name(lv_obj_t *o, char *buf, size_t n)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *c = lv_obj_get_child(o, i);
        if (lv_obj_check_type(c, &lv_label_class)) {
            const char *t = lv_label_get_text(c);
            if (t && t[0]) {
                snprintf(buf, n, "\"%s\"", t);
                return buf;
            }
        }
    }
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char *t = lv_label_get_text(o);
        if (t && t[0]) {
            snprintf(buf, n, "\"%s\"", t);
            return buf;
        }
    }
    return "unlabelled";
}

/* A button's words sit in the middle of its height. LVGL's flex puts a row at
 * the top of a minimum height, and nothing else says so. */
static void check_centred(lv_obj_t *button, const char *app, const char *where)
{
    const lv_flex_flow_t flow = lv_obj_get_style_flex_flow(button, LV_PART_MAIN);
    if (lv_obj_get_style_layout(button, LV_PART_MAIN) == LV_LAYOUT_FLEX && (flow & LV_FLEX_COLUMN)) {
        return;
    }
    /* A tile names itself under its picture. */
    for (uint32_t i = 0; i < lv_obj_get_child_count(button); i++) {
        if (!lv_obj_check_type(lv_obj_get_child(button, i), &lv_label_class)) {
            return;
        }
    }
    lv_area_t b;
    lv_obj_get_coords(button, &b);
    lv_obj_t *bar = lv_obj_get_parent(button);
    lv_area_t p;
    lv_obj_get_coords(bar, &p);
    if (!lv_obj_is_scrollable(bar) && !lv_obj_is_overflow_visible(bar) && lv_obj_get_width(button) > 0 &&
        lv_area_get_height(&p) > 0 && (b.y1 < p.y1 || b.y2 > p.y2 || b.x1 < p.x1 || b.x2 > p.x2)) {
        char nm[64];
        printf("E centre: %-11s %-8s cut by its bar @%d,%d %s\n", app, where, (int)b.x1, (int)b.y1,
            touch_name(button, nm, sizeof nm));
        s_off_centre++;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(button); i++) {
        lv_obj_t *c = lv_obj_get_child(button, i);
        if (lv_obj_is_hidden(c) || lv_obj_is_floating(c)) {
            continue;
        }
        lv_area_t l;
        lv_obj_get_coords(c, &l);
        const int off = (int)((l.y1 + l.y2) - (b.y1 + b.y2)) / 2;
        if (off < -3 || off > 3) {
            char nm[64];
            printf("E centre: %-11s %-8s %+d px @%d,%d %s\n", app, where, off, (int)b.x1, (int)b.y1,
                touch_name(button, nm, sizeof nm));
            s_off_centre++;
        }
    }
}

static void check_touch(lv_obj_t *o, const char *app, const char *where, int depth)
{
    if (!o || depth > 12) {
        return;
    }

    if (!lv_obj_is_hidden(o) && lv_obj_check_type(o, &lv_button_class)) {
        check_centred(o, app, where);
    }
    if (!lv_obj_is_hidden(o) && lv_obj_is_clickable(o) && has_any_cb(o) && !os_touch_is_exempt(o)) {
        lv_area_t a;
        lv_obj_get_click_area(o, &a);
        int32_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        /* Zero-sized means not laid out yet -- a hidden tab's contents, say.
         * Reporting those would bury the real ones. */
        if (w > 0 && h > 0 && (w < TOUCH_FLOOR || h < TOUCH_FLOOR)) {
            char nm[64];
            /* WITH ITS POSITION. "settings 52x30 unlabelled" names a size and
             * nothing else; two apps reported the identical shape and neither
             * could be found from the line. The top-left corner is what lets a
             * reader put a finger on it in a screenshot. */
            printf("E touch: %-11s %-8s %3dx%-3d @%d,%d %s\n", app, where, (int)w, (int)h, (int)a.x1,
                (int)a.y1, touch_name(o, nm, sizeof nm));
            s_small_target++;
            if (shape_is_new(app, (int)w, (int)h)) {
                touch_tally(app);
            }
        }
    }

    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        check_touch(lv_obj_get_child(o, i), app, where, depth + 1);
    }
}

/* "camera" is not enough to act on: the sweep CLICKS, so by the time this runs
 * it may be two screens deep in the app, and which screen depends on where the
 * clicks landed. That is not hypothetical — changing Home's children changed
 * which apps this reported, while the apps themselves rendered pixel for pixel
 * identically. Name the depth so a reader knows whether to look at the app's
 * root or at something it drilled into. */
static const char *scroll_where(const char *app)
{
    static char buf[48];
    int d = os_view_depth();
    if (d <= 1) {
        snprintf(buf, sizeof buf, "%s", app);
    } else {
        snprintf(buf, sizeof buf, "%s (%d deep)", app, d);
    }
    return buf;
}

static void check_scroll(lv_obj_t *o, const char *where, int depth)
{
    if (!o || depth > 8) {
        return;
    }
    if (!lv_obj_is_hidden(o)) {
        /* Measure a settled layout. Idempotent, and free on a screen that is
         * already settled -- but a geometry check has no business reading
         * coordinates it has not asked to be recomputed.
         *
         * It did NOT explain the Meshtastic report that prompted it: that one
         * survives this, and the thread draws correctly in every screenshot
         * taken of it, feed above and compose bar pinned below. Whatever the
         * numbers there describe, it is not what reaches the panel. Left
         * standing rather than silenced, and left unexplained rather than
         * given a cause that was not demonstrated. */
        lv_obj_update_layout(o);
        int32_t w = lv_obj_get_width(o), h = lv_obj_get_height(o);
        int32_t below = lv_obj_get_scroll_bottom(o);
        /* A container big enough to be a screen area, with real content past its
         * bottom edge. The threshold keeps shadows and one-pixel rounding out. */
        /* A surface that PANS is not a surface that scrolls, and a map is the
         * one in this OS. Its tiles are placed by absolute position and the
         * ones at the edge hang past the viewport by design -- LVGL clips them,
         * the drag handler moves them, and making the container scrollable
         * would put a scroll gesture in a fight with the pan (APP-PATTERN §4,
         * which Maps already lost once).
         *
         * This only started firing when the simulator got a network and the map
         * finally had tiles to draw. Silence before that was the check having
         * nothing to look at, not the check passing. */
        bool pans = !lv_obj_is_gesture_bubble(o);

        /* A SCALED IMAGE DOES NOT MEASURE WHAT IT DRAWS, and this check works
         * on geometry. lv_image_set_scale() is a draw-time transform: the
         * object keeps its SOURCE width and height, so a 4000 px photo shrunk
         * to fit a 400 px stage still reports 4000, and
         * lv_obj_get_scroll_bottom() reads that as thousands of pixels of
         * unreachable content.
         *
         * That is what the Camera, the Gallery and the Files preview were all
         * being reported for -- three viewers doing exactly the right thing.
         * The Camera even overflows on purpose: it fills the frame with
         * max(zx, zy), which is what a phone does when the sensor does not
         * match the screen.
         *
         * Same shape of exception as the map above: a container whose overflow
         * is a transformed image cannot be judged by these numbers. */
        bool scaled_child = false;
        for (uint32_t ci = 0; ci < lv_obj_get_child_count(o); ci++) {
            lv_obj_t *c = lv_obj_get_child(o, (int32_t)ci);
            if (lv_obj_check_type(c, &lv_image_class) && lv_image_get_scale(c) != LV_SCALE_NONE) {
                scaled_child = true;
                break;
            }
        }

        if (w >= 200 && h >= 150 && below > 24 && lv_obj_get_child_count(o) > 0 && !pans && !scaled_child) {
            if (!lv_obj_is_scrollable(o)) {
                /* THE bug: content below the fold and no way to reach it. It
                 * is not flagged scrollable, so a check that only looks at
                 * scrollable objects would stay silent on exactly this case. */
                /* NAMING THE OBJECT, because "somewhere in this app" is the
                 * first thing anybody has to work out by hand otherwise. The
                 * class and the geometry are enough to find it in the source. */
                /* GEOMETRY, because "somewhere in this app" is the first
                 * thing anybody has to work out by hand otherwise. Size,
                 * position and child count are enough to find the object in
                 * the source. The class name is not available: lv_obj_class_t
                 * is opaque outside LVGL. */
                printf(
                    "E scroll: %s has %d px below the fold and is not scrollable"
                    "  [%dx%d @%d,%d, %d children]\n",
                    where, (int)below, (int)w, (int)h, (int)lv_obj_get_x(o), (int)lv_obj_get_y(o),
                    (int)lv_obj_get_child_count(o));
                /* The first words found inside, which name the screen faster
                 * than any amount of geometry does. */
                {
                    lv_obj_t *st[24];
                    int sp = 0;
                    st[sp++] = o;
                    while (sp > 0) {
                        lv_obj_t *c = st[--sp];
                        if (lv_obj_check_type(c, &lv_label_class)) {
                            const char *t = lv_label_get_text(c);
                            if (t && t[0]) {
                                printf("        text: \"%.40s\"\n", t);
                                break;
                            }
                        }
                        for (uint32_t k = 0; k < lv_obj_get_child_count(c) && sp < 24; k++) {
                            st[sp++] = lv_obj_get_child(c, (int32_t)k);
                        }
                    }
                }
                /* And what is inside it. The container's own geometry says
                 * where the overflow is; the children say what caused it. */
                for (uint32_t ci = 0; ci < lv_obj_get_child_count(o) && ci < 6; ci++) {
                    lv_obj_t *c = lv_obj_get_child(o, (int32_t)ci);
                    printf("        child %u: %dx%d @%d,%d  %s\n", ci, (int)lv_obj_get_width(c),
                        (int)lv_obj_get_height(c), (int)lv_obj_get_x(c), (int)lv_obj_get_y(c),
                        lv_obj_is_scrollable(c) ? "scrollable" : "fixed");
                }
                s_scroll_stuck++;
            } else {
                int32_t before = lv_obj_get_scroll_y(o);
                lv_obj_scroll_by(o, 0, -below, LV_ANIM_OFF);
                sim_tick();
                if (lv_obj_get_scroll_y(o) == before) {
                    printf("E scroll: %s is scrollable but will not move %d px\n", where, (int)below);
                    s_scroll_stuck++;
                }
                lv_obj_scroll_to_y(o, before, LV_ANIM_OFF);
                sim_tick();
            }
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        check_scroll(lv_obj_get_child(o, i), where, depth + 1);
    }
}

/* Collect clickable descendants, breadth-ish, up to a cap. */
static int collect(lv_obj_t *o, lv_obj_t **out, int n, int max, int depth)
{
    if (!o || n >= max || depth > 8) {
        return n;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o) && n < max; i++) {
        lv_obj_t *c = lv_obj_get_child(o, i);
        if (lv_obj_is_clickable(c)) {
            out[n++] = c;
        }
        n = collect(c, out, n, max, depth + 1);
    }
    return n;
}

static int count_objects(lv_obj_t *o)
{
    if (!o) {
        return 0;
    }
    int n = 1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        n += count_objects(lv_obj_get_child(o, i));
    }
    return n;
}

static void settle(int frames);
static bool harness_boot(void);
static void harness_unlock(void);

static void virtual_list_test_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    lv_obj_t *row = lv_button_create(parent);
    lv_obj_set_size(row, LV_PCT(100), 96);
    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text_fmt(label, "%d", index);
}

static bool virtual_list_has_index(lv_obj_t *list, int index)
{
    char expected[16];
    snprintf(expected, sizeof expected, "%d", index);
    for (uint32_t i = 0; i < lv_obj_get_child_count(list); i++) {
        lv_obj_t *row = lv_obj_get_child(list, i);
        if (lv_obj_get_child_count(row) == 0) {
            continue; /* logical extent */
        }
        lv_obj_t *label = lv_obj_get_child(row, 0);
        if (strcmp(lv_label_get_text(label), expected) == 0) {
            return true;
        }
    }
    return false;
}

static int run_os_list_test(void)
{
    if (!harness_boot()) {
        return 1;
    }
    harness_unlock();
    os_ui_lock();
    lv_obj_t *list = os_list_create(lv_screen_active());
    lv_obj_set_size(list, 400, 500);
    os_list_set_virtual(list, 96);
    os_list_set(list, 5000, virtual_list_test_row, NULL);

    const int checks[] = {0, 500, 2500, 4999};
    int bad = 0;
    for (unsigned i = 0; i < sizeof checks / sizeof checks[0]; i++) {
        lv_obj_scroll_to_y(list, checks[i] * 104, LV_ANIM_OFF);
        lv_obj_update_layout(list);
        int count = (int)lv_obj_get_child_count(list);
        if (count > 40 || !virtual_list_has_index(list, checks[i])) {
            printf("E os-list: index %d missing or %d children mounted\n", checks[i], count);
            bad++;
        }
    }
    os_list_set(list, 10, virtual_list_test_row, NULL);
    if (lv_obj_get_scroll_y(list) != 0 || !virtual_list_has_index(list, 0)) {
        printf("E os-list: new data set did not reset to the first row\n");
        bad++;
    }
    lv_obj_delete(list);
    os_ui_unlock();
    if (!bad) {
        printf("I os-list: 5,000 rows, bounded window, direct jumps and reset passed\n");
    }
    return bad ? 1 : 0;
}

static void start_shell(void)
{
    printf("I sim: splash finished, building the shell\n");
    app_launcher_register();   /* the Home itself; never in the grid */
    /* Home-screen order, grouped by purpose. The grid wraps every four icons,
     * so each group of four IS a row, and with Contacts there are exactly five:
     *   instruments .. what this device is for: where you are, which way, how level
     *   capture, and the people and things you write down
     *   time and tools
     *   the alarm, the sound apps and the card
     *   radios and system .. you go there deliberately, never in a hurry
     * Deliberately not alphabetical: with six languages the order would
     * reshuffle itself whenever the language changed, and positional memory is
     * half the value of a grid. */
    app_maps_register();
    app_compass_register();
    app_level_register();
    app_gpsinfo_register();

    app_camera_register();
    app_gallery_register();
    app_notes_register();
    /* Contacts sits with Notes, not at the end of the grid. The three personal
     * apps -- what you write down, who you know, when you have to be somewhere
     * -- read as one run, and that run is worth more than the row boundary it
     * pushes Calendar across. It also fills the grid to exactly five rows of
     * four and moves Remote ID down beside the two radio apps, which is where
     * it always belonged.
     *
     * The cost of inserting rather than appending is close to zero: the stored
     * home order is a list of app IDS, so anyone who has arranged their icons
     * keeps that arrangement untouched and simply finds Contacts appended.
     * Only a device that has never been rearranged sees this order at all,
     * and that device is accepting our guess anyway. */
    app_contacts_register();
    app_meshtastic_register();

    app_calendar_register();
    app_calculator_register();
    app_stopwatch_register();
    app_timer_register();

    app_alarms_register();
    app_music_register();
    app_recorder_register();
    app_files_register();

    app_traffic_register();  /* Remote ID, and the LR2021's air traffic where one is fitted */
    /* AETHER_SIM_AIR_LR=adsb|fsk|fanet: start with that LR2021 choice made, so
     * --shot can show what it hears (with AETHER_SIM_AIR868=demo) without a
     * click through the sheet. */
    {
        const char *lr = getenv("AETHER_SIM_AIR_LR");
        if (lr && !strcmp(lr, "adsb")) {
            svc_air_set_lr(SVC_AIR_LR_ADSB);
        } else if (lr && !strcmp(lr, "fsk")) {
            svc_air_set_lr(SVC_AIR_LR_FSK);
        } else if (lr && !strcmp(lr, "fanet")) {
            svc_air_set_lr(SVC_AIR_LR_FANET);
        }
    }
    app_ble_register();
    app_wifi_register();
    app_net_register();
    app_nfc_register();
    if (board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR) {
        app_infrared_register();
    }
    app_subghz_register();
    app_espectro_register();
    /* External apps from the card, after the built-ins as on the board. */
    os_appload_init();
    app_store_register();
    app_updates_register();
    app_settings_register();
    /* Last, as on the board: the home grid's order for anything not in the
     * fixed list is registration order. */
    os_powermenu_register_app();

    os_core_start();
    /* Listens only when AETHER_SIM_FILESVC names where to put its terminal. */
    os_filesvc_start();
    /* The radio half of svc_net, made of a clock -- see net_stub.c. Without it
     * every Wi-Fi screen up here says the feature is not built, which is the
     * one state the board can never be in. */
    net_hosted_install();
    os_lock_init();
    svc_tiles_init();
    svc_gnss_start();
    /* The scanner is a service, not an app's side effect. Maps needs the
     * aircraft table too, and a map has no business switching a radio on.
     * It is the user's to switch off, so ask before starting it; os_core
     * watches the same flag and starts or stops it when it changes. */
    if (os_svc_enabled(OS_SVC_RID, OS_SVC_RID_DFLT)) {
        svc_scan_start();
    }
    svc_timer_init();
    svc_alarms_init();  /* alarms ring with the app closed */
    svc_calendar_init(); /* event reminders, and the birthday check */
    /* As on the board, after the receiver. With no carried image it only
     * confirms the (pretend) running slot and stops. */
    os_update_boot();
}

/* --audit-fonts: open every app in every language and ask each label's font for
 * every character it actually draws.
 *
 * This exists because the same bug has now landed three times — the converter's
 * unit picker, the keyboard's accent popover, and the Level app's own sensor
 * message — always the same shape: text that is fine in English, in a font that
 * has no Latin-1, discovered by a human looking at a screenshot. The renderer
 * answers this question with lv_font_get_glyph_dsc(), and so does this, walking
 * the fallback chain exactly as the drawing code does. A missing glyph here is
 * a box on the screen there. */
static int s_audit_bad;

/* One string against one font. Split out because the widgets below hold text in
 * five different places and every one of them draws with the same renderer. */
/* Set while walking lv_layer_top(), so audit_text can apply the extra rule that
 * only holds there. */
static bool s_on_top_layer;
static int s_theme_bad;

static void audit_text(
    const char *txt, const lv_font_t *font, const char *app, const char *lang, const char *where)
{
    if (txt == NULL || font == NULL || txt[0] == '\0') {
        return;
    }

    /* THE CAUSE, not just the symptom.
     *
     * Everything below finds a missing glyph, which only shows up in a language
     * that happens to use one: the PIN modal was fine in English and broken in
     * Spanish, French, Italian and Portuguese, from ONE missing line.
     *
     * The cause is structural and language-independent. An object parented to
     * lv_layer_top() does not inherit the theme's font, so unless somebody sets
     * one it resolves to LVGL's built-in Montserrat, which has no Latin-1.
     * Catching THAT finds the trap the moment it is laid, in any language,
     * without needing a character that exposes it.
     *
     * Checked here rather than in a separate walk because the text is already
     * in hand — and an empty label is not a defect. A version that flagged
     * every top-layer object regardless of its text reported 496 problems on a
     * UI with one. */
    if (s_on_top_layer && font == LV_FONT_DEFAULT && font != &aether_font_16) {
        /* One report per distinct string. The same label is walked on every
         * click of every sweep, and 6976 copies of six problems is a report
         * nobody reads. */
        static char seen[24][48];
        static int seen_n;
        bool dup = false;
        for (int k = 0; k < seen_n; k++) {
            if (strncmp(seen[k], txt, sizeof seen[0] - 1) == 0) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            if (seen_n < 24) {
                snprintf(seen[seen_n++], sizeof seen[0], "%s", txt);
            }
            printf(
                "E theme: %-10s %s  %s on lv_layer_top() uses LVGL's default font, "
                "not ours — Latin-1 renders as boxes: \"%s\"\n",
                app, lang, where, txt);
            s_theme_bad++;
        }
        return;
    }

    uint32_t i = 0;
    while (txt[i]) {
        const uint32_t cp = lv_text_encoded_next(txt, &i);
        if (cp < 0x20) {
            continue;
        }
        lv_font_glyph_dsc_t g;
        if (!lv_font_get_glyph_dsc(font, &g, cp, 0)) {
            printf("E font: %-10s %s  U+%04X missing  in %s \"%s\"\n", app, lang, cp, where, txt);
            s_audit_bad++;
            return;             /* one report per string is enough to act on */
        }
    }
}

/* WHICH PART draws the text, which is not LV_PART_MAIN for everything. A
 * button matrix — and therefore the keyboard — puts its keys through
 * LV_PART_ITEMS, so asking MAIN about it returns the container's font and says
 * "LVGL default" for a widget that is perfectly fine -- hundreds of false
 * findings with nothing wrong. */
static lv_part_t text_part(lv_obj_t *o)
{
    return lv_obj_check_type(o, &lv_buttonmatrix_class) ? LV_PART_ITEMS : LV_PART_MAIN;
}

static void audit_obj(lv_obj_t *o, const char *app, const char *lang)
{
    const lv_font_t *font = lv_obj_get_style_text_font(o, text_part(o));

    /* A LABEL is not the only thing that draws text, and assuming it was is why
     * this audit reported zero while "PIN (6 dígitos)" was rendering as
     * "PIN (6 d□gitos)" in a modal. Every widget below puts characters on the
     * panel through the same renderer, so every one of them can show a box. */
    if (lv_obj_check_type(o, &lv_label_class)) {
        audit_text(lv_label_get_text(o), font, app, lang, "label");

    } else if (lv_obj_check_type(o, &lv_buttonmatrix_class)) {
        /* Keyboards and keypads. Their text lives in a map, not in children,
         * so a walker that only recurses finds nothing at all here. */
        const char *const *map = lv_buttonmatrix_get_map(o);
        for (uint32_t i = 0; map && map[i] && map[i][0] != '\0'; i++) {
            audit_text(map[i], font, app, lang, "key");
        }

    } else if (lv_obj_check_type(o, &lv_dropdown_class)) {
        audit_text(lv_dropdown_get_options(o), font, app, lang, "dropdown");

    } else if (lv_obj_check_type(o, &lv_roller_class)) {
        audit_text(lv_roller_get_options(o), font, app, lang, "roller");

    } else if (lv_obj_check_type(o, &lv_textarea_class)) {
        audit_text(lv_textarea_get_text(o), font, app, lang, "textarea");
        audit_text(lv_textarea_get_placeholder_text(o), font, app, lang, "placeholder");
    }

    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        audit_obj(lv_obj_get_child(o, i), app, lang);
    }
}

/* THE ACTIVE SCREEN IS NOT THE WHOLE UI.
 *
 * Modals, sheets, banners, the keyboard and the control centre all live on
 * lv_layer_top(), and nothing parented there inherits the theme font — a trap
 * this codebase documents in three separate comments and which still produced
 * the PIN modal's boxes, because the audit never looked at that layer.
 *
 * Auditing the screen alone was checking the half of the UI that was already
 * right. */
static void audit_all_layers(const char *app, const char *lang)
{
    s_on_top_layer = false;
    audit_obj(lv_screen_active(), app, lang);
    /* The screen inherits the theme font correctly; only the top layer has the
     * trap, so only there does the extra rule apply. */
    s_on_top_layer = true;
    audit_obj(lv_layer_top(), app, lang);
    audit_obj(lv_layer_sys(), app, lang);
    s_on_top_layer = false;
}

/* --smoke works on a COPY of the card, never the card.
 *
 * The sweep clicks every control it can reach, and some controls delete things:
 * the trash the Gallery, Files, Notes and Recorder reveal behind a swipe row is
 * a button like any other, and the sweep presses it, and a run that quietly
 * removes one file out of four looks exactly like a run that removed nothing.
 *
 * Snapshotting names and deleting the extras would only cover files the sweep
 * CREATED. Nothing would bring back what it destroyed.
 * Pointing /sdcard at a throwaway copy covers both, and needs no list of which
 * buttons are dangerous, which is a list that would go stale the first time
 * somebody added a delete to a fifth app.
 *
 * If the copy cannot be made the sweep runs on the real card as before, and
 * says so, because a smoke test that silently does not run is worse than one
 * that scribbles. */
static void smoke_sandbox_card(void)
{
    const char *tmp = "/tmp/aether-smoke-card";
    char cmd[512];
    snprintf(cmd, sizeof cmd, "rm -rf %s && mkdir -p %s && cp -R sdcard/. %s/", tmp, tmp, tmp);
    if (system(cmd) != 0) {
        printf("E smoke: could not copy the card; running on the real one\n");
        return;
    }
    setenv("AETHER_SIM_SD", tmp, 1);
    printf("I smoke: /sdcard -> %s (a copy; the sweep deletes things)\n", tmp);
}

static void sweep_apps(const char *tag)
{
    /* Open every app, scroll it to pieces, then walk into every subsection
     * it can reach and scroll those too.
     *
     * Stopping at each app's FIRST screen would leave the Settings detail
     * pages, the file viewer, the alarm editor — most of the screens in the
     * OS, in other words — unopened by anything automated. Clicking a control and watching os_view_depth() is how a
     * subsection announces itself; the controls are re-collected after every
     * click because entering one rebuilds the tree. */
    int subs_total = 0;
    for (int i = 0; i < os_app_count(); i++) {
        const os_app_t *a = os_app_at(i);
        printf("I smoke: %-8s %-12s ", tag, a->id);
        fflush(stdout);
        os_app_open(a->id);
        for (int f = 0; f < 60; f++) {
            sim_tick();
            usleep(2000);
        }
        thrash_scroll(lv_screen_active(), 0);
        for (int f = 0; f < 30; f++) {
            sim_tick();
            usleep(2000);
        }
        check_scroll(lv_screen_active(), scroll_where(a->id), 0);
        printf("ok (%d objects)", count_objects(lv_screen_active()));

        int subs = 0;
        for (int slot = 0; slot < 16; slot++) {
        /* Re-collect every time: entering and leaving a subsection
         * rebuilds the tree, so yesterday's pointers are not safe. The
         * app is NOT re-opened per control — that was 24 full app
         * builds each and turned the run into minutes. */
            lv_obj_t *raw[64];
            int rn = collect(lv_screen_active(), raw, 0, 64, 0);
        /* Drop the chrome. The status bar and the nav bar's back button
         * live above y=76, and clicking back would take the sweep straight
         * home to find nothing. */
            lv_obj_t *ctl[64];
            int n = 0;
            for (int c = 0; c < rn; c++) {
                lv_area_t ar;
                lv_obj_get_coords(raw[c], &ar);
                if (ar.y1 >= 76) {
                    ctl[n++] = raw[c];
                }
            }
            if (slot >= n) {
                break;
            }

            lv_obj_send_event(ctl[slot], LV_EVENT_CLICKED, NULL);
            for (int f = 0; f < 25; f++) {
                sim_tick();
                usleep(1000);
            }

        /* After EVERY click, not only when a subsection opened. A click that
         * raises a modal changes no view depth, and the modal is exactly the
         * thing a depth-only audit would never see. */
            audit_all_layers(a->id, "tap");

            if (os_view_depth() <= 1) {
                continue;   /* not a subsection */
            }

            subs++;
            subs_total++;
            thrash_scroll(lv_screen_active(), 0);
            for (int f = 0; f < 15; f++) {
                sim_tick();
                usleep(1000);
            }
            audit_all_layers(a->id, "sub");
            check_scroll(lv_screen_active(), scroll_where(a->id), 0);
            while (os_view_depth() > 1) {
                os_view_pop();
                for (int f = 0; f < 15; f++) {
                    sim_tick();
                    usleep(1000);
                }
            }
        }
        if (subs) {
            printf(" + %d subsection%s", subs, subs == 1 ? "" : "s");
        }
        printf("\n");
    }
    printf("I smoke: %s — %d subsections visited and scrolled.\n", tag, subs_total);
}

/* --frames N renders N iterations and exits, so a build can be smoke-tested
 * without anyone watching the window. */
/* Two 24-bit BMPs of the same size, pixel by pixel.
 *
 * Written here rather than shelled out to a tool so the check runs anywhere the
 * simulator does. Rows are padded to a 4-byte boundary — our widths happen not
 * to need it, which is luck rather than a reason to assume it. */
static bool bmp_diff(const char *a_path, const char *b_path, long *diff, long *total)
{
    FILE *a = fopen(a_path, "rb"), *b = fopen(b_path, "rb");
    if (!a || !b) {
        if (a) {
            fclose(a);
        }
        if (b) {
            fclose(b);
        }
        return false;
    }

    unsigned char ha[54], hb[54];
    bool ok = fread(ha, 1, 54, a) == 54 && fread(hb, 1, 54, b) == 54;
    int w = 0, h = 0;
    if (ok) {
        int wa, wb, hga, hgb;
        memcpy(&wa, ha + 18, 4);
        memcpy(&hga, ha + 22, 4);
        memcpy(&wb, hb + 18, 4);
        memcpy(&hgb, hb + 22, 4);
        if (wa != wb || hga != hgb) {
            /* Names the usual cause. Since the simulator can be either panel,
             * the commonest way to get here is running the goldens against the
             * one they were not recorded on -- which otherwise presents as
             * every scenario failing at once for no stated reason. */
            printf(
                "E compare: %dx%d vs %dx%d — different sizes, so nothing was "
                "compared (wrong --panel?)\n",
                wa, hga, wb, hgb);
            ok = false;
        } else {
            w = wa;
            h = hga < 0 ? -hga : hga;
        }
    }
    if (ok) {
        size_t stride = ((size_t)w * 3 + 3) & ~(size_t)3;
        unsigned char *ra = malloc(stride), *rb = malloc(stride);
        *diff = 0;
        *total = (long)w * h;
        if (!ra || !rb) {
            ok = false;
        }
        for (int y = 0; ok && y < h; y++) {
            if (fread(ra, 1, stride, a) != stride || fread(rb, 1, stride, b) != stride) {
                ok = false;
                break;
            }
            for (int x = 0; x < w; x++) {
                if (memcmp(ra + (size_t)x * 3, rb + (size_t)x * 3, 3) != 0) {
                    (*diff)++;
                }
            }
        }
        free(ra);
        free(rb);
    }
    fclose(a);
    fclose(b);
    return ok;
}

/* ------------------------------------------------------------------ story
 *
 * One run, one device, the sequence a person actually performs: it boots,
 * something flies over, it says so while you are not looking, you go and look,
 * and you follow it onto the map.
 *
 * Every other check here is a slice — a table in isolation, a screen in
 * isolation. This is the only one that fails if the SEAMS between them are
 * wrong, and the seams are where this codebase has been bitten: a service
 * nobody polled, a notification with no path, a map card keyed differently from
 * the list beside it.
 *
 * Assertions are on what is ON SCREEN, by text, not on pixels — "the detail
 * says SYNTH-ALPHA-0001" survives a font change and a colour change, and still
 * fails if the wrong aircraft is shown.
 */
static int s_story_fail;

static void step(const char *what, bool ok)
{
    printf("  %s %s\n", ok ? "✓" : "✗ FAIL:", what);
    if (!ok) {
        s_story_fail++;
    }
}

/* Does anything on screen say this? */
static bool screen_says(lv_obj_t *o, const char *needle)
{
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char *t = lv_label_get_text(o);
        if (t && strstr(t, needle)) {
            return true;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        if (screen_says(lv_obj_get_child(o, i), needle)) {
            return true;
        }
    }
    return false;
}
static bool says(const char *needle)
{
    return screen_says(lv_screen_active(), needle) || screen_says(lv_layer_top(), needle);
}

/* Click whatever carries this text.
 *
 * Scrolling a fixed distance and tapping a fixed point would make every
 * assertion after it depend on how tall the screen above happens to be — and
 * the aircraft with no UAS ID has a shorter detail than the ones with, so the
 * same tap would hit the button for one and miss for the other. Finding the
 * control is what the user does; matching a y coordinate is not. */
static lv_obj_t *find_by_text(lv_obj_t *o, const char *text)
{
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char *t = lv_label_get_text(o);
        if (t && strcmp(t, text) == 0) {
            return o;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_by_text(lv_obj_get_child(o, i), text);
        if (r) {
            return r;
        }
    }
    return NULL;
}

static bool click_text(const char *text)
{
    /* With a modal up its scrim covers the screen, so a finger reaches the
     * card first: a "Delete" on the card, not the row's that opened it. */
    const bool modal = os_modal_is_open();
    lv_obj_t *l = find_by_text(modal ? lv_layer_top() : lv_screen_active(), text);
    if (!l) {
        l = find_by_text(modal ? lv_screen_active() : lv_layer_top(), text);
    }
    /* The label is inside the control; walk up to whatever takes the press. */
    for (lv_obj_t *o = l; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_is_clickable(o)) {
            lv_obj_send_event(o, LV_EVENT_CLICKED, NULL);
            return true;
        }
    }
    return false;
}

static void settle(int frames)
{
    for (int f = 0; f < frames; f++) {
        os_ui_sim_pump();
        sim_tick();
        usleep(2000);
    }
}

/* Wait for the shell and its apps, by the clock and not by frames: a loaded
 * host runs few of them. A test that cannot start says why. */
static bool harness_boot(void)
{
    const uint32_t t0 = lv_tick_get();
    while (!os_app_count() && lv_tick_elaps(t0) < 30000) {
        settle(1);
    }
    if (os_app_count()) {
        return true;
    }
    nvs_handle_t h;
    int32_t done = 0;
    if (nvs_open("setup", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "done", &done);
        nvs_close(h);
    }
    fprintf(stderr, "E harness: no app after 30 s: %s\n",
        done ? "the shell did not start" : "the first start is not done (sim_nvs.txt needs setup/done = 1)");
    return false;
}

/* A TAP IS SHORT IN LVGL'S TIME, NOT IN FRAMES.
 *
 * LVGL's tick here is the wall clock (lv_tick_set_cb(SDL_GetTicks)), and the
 * hold was 40 frames: about 100 ms on an idle host, half a second or more on
 * a loaded one -- a press, not a tap, to anything that times it. The clocks
 * suite failed only while something else was building; slowing
 * just the hold's frames reproduced it idle. Bounding the hold fixed one
 * panel; the other also needed clocks_tests.inc to wait for the alarm list's
 * timed refresh. So the hold is still 40 frames, but never more than 120 ms
 * of LVGL time once the press has been read. */
#define TAP_HOLD_FRAMES 40
#define TAP_HOLD_MAX_MS 120
static void tap(int x, int y, int wait)
{
    os_ui_sim_touch(x, y, true);
    const uint32_t t0 = lv_tick_get();
    for (int f = 0; f < TAP_HOLD_FRAMES; f++) {
        settle(1);
        if (f >= 3 && lv_tick_elaps(t0) >= TAP_HOLD_MAX_MS) {
            break;
        }
    }
    os_ui_sim_touch(x, y, false);
    settle(wait);
}

static void harness_unlock(void);

/* Exercise the app's actual button callbacks, not just calc_engine: the
 * consecutive-digit regression happens before an expression reaches it. */
static lv_obj_t *calculator_button(lv_obj_t *o, const char *text)
{
    if (!lv_obj_is_visible(o)) {
        return NULL;
    }
    /* The readout can say "9" too. It is not the key labelled "9". */
    if (lv_obj_check_type(o, &lv_button_class) && find_by_text(o, text)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *found = calculator_button(lv_obj_get_child(o, i), text);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static void calculator_case(const char *name, const char *const *keys, size_t count, const char *expected)
{
    bool ok = click_text("AC");
    for (size_t i = 0; i < count; i++) {
        lv_obj_t *button = calculator_button(lv_screen_active(), keys[i]);
        if (!button) {
            ok = false;
            continue;
        }
        lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    }
    lv_obj_t *readout = find_by_text(lv_screen_active(), expected);
    step(name, ok && readout && lv_obj_get_style_text_font(readout, LV_PART_MAIN) == &aether_display_48);
}

static int run_calculator_test(void)
{
    if (!harness_boot()) {
        return 1;
    }
    harness_unlock();
    const int rot_was = os_ui_rotation_mode();
    const os_lang_t lang_was = os_i18n_lang();
    os_i18n_set_lang(OS_LANG_EN);
    step("simulator body font matches device", lv_theme_get_font_normal(NULL) == &aether_font_26);
    step("readout fallbacks match device", aether_display_20.fallback == &aether_font_16 &&
                                               aether_display_28.fallback == &aether_font_20 &&
                                               aether_display_48.fallback == &aether_font_32);
    step("all UI sizes have emoji fallback", aether_font_16.fallback &&
                                                 aether_font_16.fallback == aether_font_20.fallback &&
                                                 aether_font_16.fallback == aether_font_26.fallback &&
                                                 aether_font_16.fallback == aether_font_32.fallback);
    for (int wide = 0; wide < 2; wide++) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        os_app_open("calculator");
        settle(40);
        printf("calculator: %s\n", wide ? "landscape" : "portrait");
#define CALC_CASE(name, expected, ...)                                       \
    do {                                                                     \
        const char *const keys[] = {__VA_ARGS__};                            \
        calculator_case(name, keys, sizeof keys / sizeof keys[0], expected); \
    } while (0)
        CALC_CASE("consecutive digits", "999", "9", "9", "9");
        CALC_CASE("evaluate consecutive digits", "999", "9", "9", "9", "=");
        CALC_CASE("decimal literal", "12.34", "1", "2", ".", "3", "4");
        CALC_CASE("decimal arithmetic", "12.5", "1", "2", ".", "3", "+", "0", ".", "2", "=");
        CALC_CASE("backspace removes one digit", "12", "1", "2", "3", "⌫");
        CALC_CASE("sign applies to the full number", "-123", "1", "2", "3", "+/−", "=");
        CALC_CASE("sign and backspace preserve digit joining", "123", "1", "2", "3", "+/−", "⌫", "+/−", "3");
        CALC_CASE("fresh digits replace result", "45", "1", "2", "=", "4", "5");
        CALC_CASE("operator continues result", "15", "1", "2", "=", "+", "3", "=");
        step("open scientific mode", click_text("Basic " LV_SYMBOL_DOWN) && click_text("Scientific"));
        settle(10);
        CALC_CASE("implicit product with pi", "12*pi", "1", "2", "π");
        CALC_CASE("implicit product after parenthesis", "36", "(", "1", "2", ")", "3", "=");
        CALC_CASE("implicit product between parentheses", "6", "(", "2", ")", "(", "3", ")", "=");
        CALC_CASE("implicit product with whole 10 literal", "120", "1", "2", "10ˣ", "1", "=");
        CALC_CASE("scientific exponent digits", "1E12", "1", "EE", "1", "2");
        CALC_CASE("square shortcut stays a value boundary", "12", "2", "x²", "3", "=");
        CALC_CASE("memory recall stays a value boundary", "36", "mc", "1", "2", "m+", "AC", "mr", "3", "=");
        step("open converter mode", click_text("Scientific " LV_SYMBOL_DOWN) && click_text("Converter"));
        settle(10);
        step("return to basic mode", click_text("Converter " LV_SYMBOL_DOWN) && click_text("Basic"));
        settle(10);
        CALC_CASE("basic keypad after converter", "3", "1", "+", "2", "=");
        os_app_home();
#undef CALC_CASE
    }
    os_ui_set_rotation_mode(rot_was);
    os_i18n_set_lang(lang_was);
    printf("calculator: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}

#include "traffic_tests.inc"

static int run_remoteid_test(void)
{
    if (!harness_boot()) {
        return 1;
    }
    harness_unlock();
    int rot_was = os_ui_rotation_mode();
    os_lang_t lang_was = os_i18n_lang();
    bool radio_was = os_radio_on(OS_RADIO_RID);
    const char *env = getenv("AETHER_SCAN_FEED");
    char *feed_was = env ? strdup(env) : NULL;
    os_i18n_set_lang(OS_LANG_EN);
    os_radio_set(OS_RADIO_RID, true);
    setenv("AETHER_SCAN_FEED", "/nonexistent-remoteid-test", 1);
    settle(650);
    for (int wide = 0; wide < 2; wide++) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        os_app_open("traffic");
        settle(650);
        step("empty list explains reception", says("Listening") && says("line of sight"));
        os_app_home();
    }
    /* Use the checked-in, explicitly synthetic corpus. */
    const char *corpus = getenv("AETHER_REMOTEID_TEST_FEED");
    if (!corpus) {
        corpus = "../test/ui/feeds/two.txt";
    }
    setenv("AETHER_SCAN_FEED", corpus, 1);
    settle(1800); /* receiver poll and banner expiry */
    for (int wide = 0; wide < 2; wide++) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        os_app_open("traffic");
        settle(650);
        step("compact summary has separate aircraft and position counters",
            says("Aircraft") && says("With position") && !says("SOURCE:") && !says("Bridge age:"));
        step("aircraft count matches the actual table", svc_scan_aircraft()->n == 2);
        lv_obj_t *first = find_by_text(lv_screen_active(), "SYNTH-ALPHA-0001");
        settle(650);
        step("receiver refresh preserves aircraft rows",
            first && first == find_by_text(lv_screen_active(), "SYNTH-ALPHA-0001"));
        step("aircraft row still opens detail", click_text("SYNTH-ALPHA-0001") && os_view_depth() == 2);
        step("detail shows the declared Remote ID aircraft type", says("Helicopter/Multirotor"));
        os_view_pop();
        app_maps_focus(40.4172, -3.6928, "SYNTH-BRAVO-0002");
        os_app_open("maps");
        settle(650);
        step("map opens full aircraft detail",
            click_text("View aircraft") && !strcmp(os_app_current(), "traffic") && os_view_depth() == 2);
        os_view_pop();
        settle(100);
        step("aircraft Back restores map and selection",
            !strcmp(os_app_current(), "maps") && says("SYNTH-BRAVO-0002") && app_maps_sim_zoom() == 14);
        step("aircraft explicit return restores map",
            click_text("View aircraft") && click_text("Back to map") && !strcmp(os_app_current(), "maps"));
        os_app_open("traffic");
        os_radio_set(OS_RADIO_RID, false);
        settle(650);
        step("with nothing listening the app stays and says so",
            !strcmp(os_app_current(), "traffic") && says("Nothing is listening"));
        os_radio_set(OS_RADIO_RID, true);
        os_app_home();
    }
    if (feed_was) {
        setenv("AETHER_SCAN_FEED", feed_was, 1);
        free(feed_was);
    } else {
        unsetenv("AETHER_SCAN_FEED");
    }
    os_radio_set(OS_RADIO_RID, radio_was);
    os_ui_set_rotation_mode(rot_was);
    os_i18n_set_lang(lang_was);
    printf("remoteid: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}

static int run_story(void)
{
    printf("story: boot -> aircraft -> notification -> app -> map\n");

    /* Boot with an empty sky. The feed arrives mid-story, which is the whole
     * point: "two aircraft were heard" means nothing if they were already there
     * before anything was running. */
    /* The default is relative to sim/, because that is where the binary is run
     * from -- the microSD and the screenshot paths resolve from there too. A
     * path relative to the repo root would never open, and every run without
     * AETHER_SCAN_FEED set would fly through an empty sky and fail steps that
     * say nothing about a missing file. */
    const char *feed = getenv("AETHER_SCAN_FEED");
    if (!feed) {
        feed = "../test/ui/feeds/story.txt";
    }

    /* And say so out loud rather than asserting our way to it. A story that
     * cannot open its corpus is not a failing story, it is a broken harness,
     * and the two should not look the same. */
    FILE *probe = fopen(feed, "r");
    if (!probe) {
        printf(
            "story: cannot open the radio feed '%s' (%s).\n"
            "       Run from sim/, or point AETHER_SCAN_FEED at a corpus in\n"
            "       test/ui/feeds/. Every aircraft step below would fail for\n"
            "       this reason alone.\n",
            feed, strerror(errno));
        return 1;
    }
    fclose(probe);

    setenv("AETHER_SCAN_FEED", "/nonexistent-empty-sky", 1);

    for (int f = 0; f < 3000 && os_app_count() == 0; f++) {
        sim_tick();
        usleep(2000);
    }
    step("the shell starts", os_app_count() > 0);

    /* TURN IT OVER AND BACK WHILE IT IS STILL LOCKED, before anything else.
     *
     * --audit-touch found this and could not test it: rotating the lock screen
     * to landscape and back, THEN unlocking, left the shell mislaid — the
     * calendar came up with 12 tappable shapes instead of 287, its month
     * scroller empty. Rotating once is fine, which is why every landscape
     * screenshot in this repo is correct; it is the return trip, under the
     * overlay, that lost something.
     *
     * UI-DESIGN §17 asked whether a person can reach it. A person can: the lock
     * screen has no rotation control of its own, but auto-rotate is a system
     * setting and the sensor does not stop at the lock. So it goes here, in the
     * scenario harness, where it is a regression test rather than a question. */
    os_ui_set_rotation_mode(90);
    settle(400);
    os_ui_set_rotation_mode(-1);
    settle(400);

    /* AFTER the shell, not before: os_lock_init() runs as part of starting it
     * and puts the lock screen up, so unlocking any earlier unlocks nothing.
     * Every tap from here on was landing on the lock screen. */
    harness_unlock();
    os_app_open("calendar");
    settle(600);
    /* 728 objects when it is right; an empty month scroller loses about six
     * hundred of them, so 200 is a threshold with room on both sides rather
     * than a number that happens to pass. */
    step("a turn and a turn back, while locked, does not mislay the shell",
        count_objects(lv_screen_active()) > 200);
    os_app_home();
    settle(300);
    step("Home is in front", strcmp(os_app_current(), "launcher") == 0);
    step("the sky is empty", svc_scan_aircraft()->n == 0);
    step("...so nothing has been announced", os_notify_unread() == 0);

    /* Something flies over. */
    setenv("AETHER_SCAN_FEED", feed, 1);
    settle(900);

    const rid_table_t *rt = svc_scan_aircraft();
    step("three aircraft were heard", rt->n == 3);
    step("...and neither reached the Bluetooth device list",
        svc_scan_devices()->n == 0 || !screen_says(lv_screen_active(), "SYNTH-"));

    /* The point of the notification: it arrives with the app CLOSED. */
    step("a new aircraft was announced", os_notify_unread() > 0);
    step("...while Home was still in front", strcmp(os_app_current(), "launcher") == 0);

    os_notify_open_shade();
    settle(120);
    step("the shade names the aircraft", says("SYNTH-"));
    os_notify_toggle_shade();
    settle(120);

    os_app_open("traffic");
    settle(400);
    step("Air traffic opens", strcmp(os_app_current(), "traffic") == 0);
    step("...and lists the first aircraft", says("SYNTH-ALPHA-0001"));
    step("...and the second", says("SYNTH-BRAVO-0002"));
    /* The one that has not said its name. It is still an aircraft, and it is
     * the case that caught out three separate screens. */
    step("...and the one with no identity, by its address", says("DE:AD:BE:EF:00:99"));

    /* Row 2: the list is in first-seen order, not signal order, and the feed
     * introduces the nameless one first. Asserting which aircraft the detail is
     * about — rather than assuming the tap landed right — is what makes that
     * survivable. */
    step("select the named aircraft row", click_text("SYNTH-ALPHA-0001"));
    settle(400);
    step("a row opens its detail", os_view_depth() == 2);
    step("...for the aircraft that was tapped", says("SYNTH-ALPHA-0001"));
    step("...showing what it broadcast, not a placeholder", says("40,4168") || says("40.4168"));

    /* Down to the Map button and through it. */
    bool went = click_text("Ver en el mapa") || click_text("View on map");
    settle(500);
    step("the Map button is there and works", went);
    step("the map opens", strcmp(os_app_current(), "maps") == 0);
    step("...and its card is about the aircraft we came from", says("SYNTH-ALPHA-0001"));

    /* Now the same journey for the aircraft with no name. The card has to key
     * itself the way the list does — address until there is a UAS ID — and when
     * it did not, an aircraft had a marker on the map and no card beside it. */
    os_app_open("traffic");
    settle(400);
    step("select the nameless aircraft row", click_text("DE:AD:BE:EF:00:99"));
    settle(400);
    step("the nameless aircraft opens too", os_view_depth() == 2);
    step("...and its detail is about it", says("DE:AD:BE:EF:00:99"));
    bool went2 = click_text("Ver en el mapa") || click_text("View on map");
    settle(500);
    step("...its Map button works too", went2);
    step("...and the map card names it, not nothing",
        strcmp(os_app_current(), "maps") == 0 && says("DE:AD:BE:EF:00:99"));

    /* The tracker watch rides the same scan; the rule itself is host-tested,
     * so what matters here is only that something is driving it. */
    step("the tracker watch is running", svc_trackers_count() == 1);

    /* AIRPLANE MODE, AGAINST THE RAILS AND NOT AGAINST THE PREFERENCE.
     *
     * Writing the NVS keys alone would leave the C6 powered and doing
     * whatever it had last been asked for — the mode would be a note to
     * ourselves. The stub records what board_coproc_power() was told,
     * which is the only way a host build can tell "we cut it" from "we meant
     * to". Both directions, because the interesting failure is not that it
     * never switches off but that it never switches back on. */
    os_radio_set(OS_RADIO_RID, true);
    settle(60);
    step("a radio on powers the co-processor", board_sim_coproc_powered());

    os_airplane_set(true);
    settle(60);
    step("airplane mode cuts the co-processor", !board_sim_coproc_powered());
    step("...and puts LoRa to sleep rather than cutting it", board_sim_lora_asleep());
    step("...and every transmitter preference is off",
        !os_radio_on(OS_RADIO_RID) && !os_radio_on(OS_RADIO_WIFI) && !os_radio_on(OS_RADIO_BT) &&
            !os_radio_on(OS_RADIO_MESH));

    /* GNSS receives and emits nothing, so it is untouched — the reason the mode
     * is useful on a plane at all, where Maps and Compass are what you want. */
    os_radio_set(OS_RADIO_RID, true);
    settle(60);
    step("switching a radio back on powers it again", board_sim_coproc_powered());

    printf("story: %s\n", s_story_fail ? "FAILED" : "all steps passed");
    return s_story_fail ? 1 : 0;
}

/* The lock screen is always there now, so every harness run would otherwise
 * capture and poke at IT instead of the app it asked for. The harness drives
 * apps; a person running the simulator by hand still gets the real boot path
 * and still sees the lock screen. */
static void harness_unlock(void)
{
    os_ui_lock();
    os_lock_unlock();
    os_ui_unlock();
    /* And keep it awake. A --story run is long enough to hit the auto-off
     * timeout, which now really locks -- so halfway through, every remaining
     * tap landed on the lock screen instead of the aircraft detail it was
     * aiming at. Seven steps failed and none of them was about power. */
    os_power_wake_lock();
}

/* Type on the physical keyboard. \t is Tab, \b Backspace, \B a HELD
 * Backspace (which is the only way to reach the auto-repeat), \n Enter,
 * \< \> \^ \v the arrows and \e Esc. Called after the taps, because the field a key types into
 * is the one a tap focused. */
static void type_keys(const char *keys)
{
    void sim_key_push(int key, char ch);
    void sim_key_hold(int key, char ch);
    if (keys == NULL) {
        return;
    }
    for (const char *k = keys; *k; k++) {
        int code = BOARD_KEY_CHAR;
        char c = *k;
        bool hold = false;
        if (c == '\\' && k[1]) {
            k++;
            switch (*k) {
            case 'B':
                code = BOARD_KEY_BACKSPACE;
                c = 0;
                hold = true;
                break;
            case 't':
                code = BOARD_KEY_TAB;
                c = 0;
                break;
            case 'b':
                code = BOARD_KEY_BACKSPACE;
                c = 0;
                break;
            case 'n':
                code = BOARD_KEY_ENTER;
                c = 0;
                break;
            case '<':
                code = BOARD_KEY_LEFT;
                c = 0;
                break;
            case '>':
                code = BOARD_KEY_RIGHT;
                c = 0;
                break;
            case '^':
                code = BOARD_KEY_UP;
                c = 0;
                break;
            case 'v':
                code = BOARD_KEY_DOWN;
                c = 0;
                break;
            case 'e':
                code = BOARD_KEY_ESC;
                c = 0;
                break;
            default:
                c = *k;
                break;
            }
        }
        if (hold) {
            sim_key_hold(code, c);
        } else {
            sim_key_push(code, c);
        }
        /* A few ticks per key, so os_input drains them the way somebody types
         * rather than all inside one 20 ms poll. A held key needs longer --
         * past the repeat delay and into it. */
        const int ticks = hold ? 500 : 30;
        for (int f = 0; f < ticks; f++) {
            sim_tick();
            usleep(2000);
        }
    }
}

#include "lock_tests.inc"
#include "front_led_tests.inc"
#include "radio_owner_tests.inc"
#include "rf_tests.inc"
#include "maps_tests.inc"
#include "os_ctrl.h"
#include "settings_tests.inc"
#include "settings_personal_tests.inc"
#include "settings_details_tests.inc"
#include "control_tests.inc"
#include "usb_tests.inc"
#include "meshtastic_tests.inc"
#include "meshtastic_ui_tests.inc"
#include "launcher_tests.inc"
#include "nfc_tests.inc"
#include "volume_tests.inc"
#include "input_tests.inc"
#include "ring_tests.inc"
#include "clocks_tests.inc"
#include "../components/app_gallery/gallery_image.h"
#include "gallery_tests.inc"
#include "image_decode_tests.inc"
#include "music_tests.inc"
#include "nowplaying_seek_tests.inc"
#include "files_tests.inc"
#include "notes_tests.inc"
#include "subghz_tests.inc"
#include "infrared_tests.inc"
#include "appload_tests.inc"
#include "net_tests.inc"
#include "setup_tests.inc"
#include "espectro_tests.inc"
#include "reopen_tests.inc"
#include "waiting_tests.inc"

/* Swap a calibration into NVS just long enough for os_magcal_init() to load
 * it, then restore whatever was there. Frame 4, identity: the simulated field
 * has no hard iron, so identity IS its calibration. */
static void sim_magcal_seed(bool on)
{
    float was[7];
    size_t was_len = sizeof was;
    bool had = false;
    nvs_handle_t h;
    if (nvs_open("compass", NVS_READWRITE, &h) != ESP_OK) {
        os_magcal_init();
        return;
    }
    had = nvs_get_blob(h, "cal", was, &was_len) == ESP_OK;
    if (on) {
        const float blob[7] = {4, 0, 0, 0, 1, 1, 1};
        nvs_set_blob(h, "cal", blob, sizeof blob);
    } else {
        nvs_erase_key(h, "cal");
    }
    nvs_commit(h);
    os_magcal_init();
    if (had) {
        nvs_set_blob(h, "cal", was, was_len);
    } else {
        nvs_erase_key(h, "cal");
    }
    nvs_commit(h);
    nvs_close(h);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    long limit = 0;
    bool smoke = false, audit = false, shot_wide = false, story = false;
    bool kbd_portrait = false;
    bool shot_rotate_after = false, wait_net_scan = false;
    /* --click <label>, repeatable: see the parser below. */
    const char *click_text_arg[4] = {0};
    bool click_wait[4] = {0};
    long settle_ms = 0, settle_after[4] = {0};
    int click_n = 0;
    bool touch = false;   /* --audit-touch: the §9 check on its own */
    bool slider_ends = false;
    bool calculator_test = false, subghz_test = false, espectro_test = false, reopen_test = false, waiting_test = false,
         infrared_test = false;
    bool appload_test = false;
    bool remoteid_test = false, traffic_test = false, net_test = false;
    bool lock_test = false;
    bool ring_test = false;
    bool clocks_test = false;
    bool gallery_test = false;
    bool images_test = false;
    bool music_test = false;
    bool nowplaying_seek_test = false;
    bool files_test = false;
    bool notes_test = false;
    bool maps_test = false;
    bool settings_test = false, settings_personal_test = false, settings_details_test = false;
    bool control_test = false;
    bool usb_test = false;
    bool front_led_test = false;
    bool radio_owner_test = false;
    bool rf_test = false;
    bool meshtastic_test = false;
    bool mesh_ui_test = false;
    bool launcher_test = false;
    bool nfc_test = false;
    bool volume_test = false;
    bool os_list_test = false;
    bool input_test = false, input_extra_test = false, setup_test = false;
    const char *shot_app = NULL, *shot_out = NULL, *cmp_ref = NULL;
    const char *magcal_seed = NULL, *tilt_arg = NULL;
    const char *wifi_join_ssid = NULL;
    int wifi_join_cred = 1;
    const char *code_payload = NULL;
    const char *joined = NULL;
    bool lock_notes = false, lock_music = false, lock_pin = false, lock_pin_entry = false;
    bool gps_off = false;
    const char *section = NULL;
    const char *keys = NULL;
    /* One ordered list of gestures: --tap and --drag are applied in the order
     * they appear on the command line. Two separate phases, with every drag
     * before every tap, would apply a drag meant for a pushed view to the list
     * still on screen. */
    /* ZEROED. --tap does not set hold_ms and --drag does not set it either, so
     * an uninitialised array left taps inheriting whatever was on the stack --
     * one of them came out as "hold for 0 frames", which is not a press at all
     * and silently swallowed the action. */
    struct {
        bool drag;
        int x1, y1, x2, y2, wait;
        int hold_ms;
    } act[12] = {0};
    int act_n = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            limit = strtol(argv[i + 1], NULL, 10);
        }
        if (!strcmp(argv[i], "--smoke")) {
            smoke = true;
        }
        if (!strcmp(argv[i], "--check-slider-ends")) {
            slider_ends = true;
        }
        if (!strcmp(argv[i], "--story")) {
            story = true;
        }
        if (!strcmp(argv[i], "--test-setup")) {
            setup_test = true;
        }
        if (!strcmp(argv[i], "--test-net")) {
            net_test = true;
            if (!getenv("AETHER_LAN_FIXTURE")) {
                setenv("AETHER_LAN_FIXTURE", AETHER_NET_FIXTURE_PATH, 1);
            }
        }
        if (!strcmp(argv[i], "--test-subghz")) {
            subghz_test = true;
        }
        if (!strcmp(argv[i], "--test-infrared")) {
            infrared_test = true;
        }
        if (!strcmp(argv[i], "--test-appload")) {
            appload_test = true;
        }
        if (!strcmp(argv[i], "--test-espectro")) {
            espectro_test = true;
        }
        if (!strcmp(argv[i], "--test-waiting")) {
            waiting_test = true;
        }
        if (!strcmp(argv[i], "--test-reopen")) {
            reopen_test = true;
        }
        if (!strcmp(argv[i], "--test-calculator")) {
            calculator_test = true;
        }
        if (!strcmp(argv[i], "--test-remoteid")) {
            remoteid_test = true;
        }
        if (!strcmp(argv[i], "--test-traffic")) {
            traffic_test = true;
        }
        if (!strcmp(argv[i], "--test-lock")) {
            lock_test = true;
        }
        if (!strcmp(argv[i], "--test-front-led")) {
            front_led_test = true;
        }
        if (!strcmp(argv[i], "--test-radio-owners")) {
            radio_owner_test = true;
        }
        if (!strcmp(argv[i], "--test-rf")) {
            rf_test = true;
        }
        if (!strcmp(argv[i], "--test-ring")) {
            ring_test = true;
        }
        if (!strcmp(argv[i], "--test-clocks")) {
            clocks_test = true;
        }
        if (!strcmp(argv[i], "--test-gallery")) {
            gallery_test = true;
        }
        if (!strcmp(argv[i], "--test-images")) {
            images_test = true;
        }
        if (!strcmp(argv[i], "--test-music")) {
            music_test = true;
        }
        if (!strcmp(argv[i], "--test-nowplaying-seek")) {
            nowplaying_seek_test = true;
        }
        if (!strcmp(argv[i], "--test-files")) {
            files_test = true;
        }
        if (!strcmp(argv[i], "--test-notes")) {
            notes_test = true;
        }
        if (!strcmp(argv[i], "--test-maps")) {
            maps_test = true;
        }
        if (!strcmp(argv[i], "--test-meshtastic")) {
            meshtastic_test = true;
        }
        if (!strcmp(argv[i], "--test-mesh-ui")) {
            mesh_ui_test = true;
        }
        if (!strcmp(argv[i], "--test-settings")) {
            settings_test = true;
        }
        if (!strcmp(argv[i], "--test-settings-details")) {
            settings_details_test = true;
        }
        if (!strcmp(argv[i], "--test-settings-personal")) {
            settings_personal_test = true;
        }
        if (!strcmp(argv[i], "--test-control")) {
            control_test = true;
        }
        if (!strcmp(argv[i], "--test-usb")) {
            usb_test = true;
        }
        if (!strcmp(argv[i], "--test-launcher")) {
            launcher_test = true;
        }
        if (!strcmp(argv[i], "--test-nfc")) {
            nfc_test = true;
        }
        if (!strcmp(argv[i], "--test-volume")) {
            volume_test = true;
        }
        if (!strcmp(argv[i], "--test-input-extra")) {
            input_extra_test = true;
        }
        if (!strcmp(argv[i], "--test-input")) {
            input_test = true;
        }
        if (!strcmp(argv[i], "--test-os-list")) {
            os_list_test = true;
        }
        if (!strcmp(argv[i], "--audit-fonts")) {
            audit = true;
        }
        if (!strcmp(argv[i], "--audit-touch")) {
            touch = true;
        }
        /* --shot <app-id> <out.bmp> [--landscape] renders one app and writes
         * the frame out. Without it the only way to see whether a screen looks
         * right is to ask someone to look at it, which is not a check. */
        if (!strcmp(argv[i], "--shot") && i + 2 < argc) {
            shot_app = argv[i + 1];
            shot_out = argv[i + 2];
        }
        if (!strcmp(argv[i], "--wait-net-scan")) {
            wait_net_scan = true;
            continue;
        }
        if (!strcmp(argv[i], "--rotate-after")) {
            shot_rotate_after = true;
            continue;
        }
        /* --click <text>, repeatable: press whatever control carries that
         * label before the screenshot is taken. A segmented control, a tab, a
         * row -- anything a person would reach for. Coordinates (--tap) needed
         * a ruler and broke whenever the layout moved; a label is what the
         * screen is FOR, and the smoke run has walked screens by text for
         * months (click_text). */
        /* --settle-ms N: let the app run N ms after the --click it follows
         * (or before the shot, given first) -- a receiver replaying real
         * traffic or a download needs seconds, not the quarter second a click
         * is given. */
        if (!strcmp(argv[i], "--settle-ms") && i + 1 < argc) {
            const long ms = strtol(argv[++i], NULL, 10);
            if (click_n > 0) {
                settle_after[click_n - 1] = ms;
            } else {
                settle_ms = ms;
            }
            continue;
        }
        /* --click-wait <text>: the same, once the control shows up (up to a
         * minute) -- a question that something outside the simulator brings
         * up, such as the file service's request for access. */
        if ((!strcmp(argv[i], "--click") || !strcmp(argv[i], "--click-wait")) && i + 1 < argc) {
            if (click_n < (int)(sizeof(click_text_arg) / sizeof(click_text_arg[0]))) {
                click_wait[click_n] = !strcmp(argv[i], "--click-wait");
                click_text_arg[click_n++] = argv[i + 1];
            }
            i++;
            continue;
        }
        if (!strcmp(argv[i], "--landscape")) {
            shot_wide = true;
        }
        /* With AETHER_KEYBOARD=1 the accessory holds landscape, so a keyboard
         * app's portrait face was unreachable from --shot. This releases the
         * hold, as Settings > Display does on the device. */
        if (!strcmp(argv[i], "--keyboard-portrait")) {
            kbd_portrait = true;
        }
        /* --wifi-join <ssid> [open] pushes Settings' join form for a network
         * without going through the scan list, whose rows move between runs.
         * See app_settings_open_wifi_join(). */
        /* --code <payload> opens the "you scanned this" screen for a payload,
         * without a camera and without a printed code. The scanner is the one
         * screen whose input cannot be scripted at all up here. */
        if (!strcmp(argv[i], "--code") && i + 1 < argc) {
            code_payload = argv[i + 1];
        }
        /* --wifi-connected <ssid> puts the stub radio on a network before the
         * shot, so the Wi-Fi screen's connected state can be photographed. */
        if (!strcmp(argv[i], "--wifi-connected") && i + 1 < argc) {
            joined = argv[i + 1];
        }
        if (!strcmp(argv[i], "--wifi-join") && i + 1 < argc) {
            wifi_join_ssid = argv[i + 1];
            wifi_join_cred = 1;
            if (i + 2 < argc && !strcmp(argv[i + 2], "open")) {
                wifi_join_cred = 0;
            }
            if (i + 2 < argc && !strcmp(argv[i + 2], "ent")) {
                wifi_join_cred = 2;
            }
        }
        /* The lock screen is only interesting with something ON it. Without
         * these it photographs an empty clock, which is the one state that
         * never needed checking. */
        /* The receiver is ON by default, which is the state that cannot show
         * the soft-permission chip or its sheet. This is the only way to reach
         * the other half of Maps from a screenshot. */
        if (!strcmp(argv[i], "--gps-off")) {
            gps_off = true;
        }
        if (!strcmp(argv[i], "--magcal") && i + 1 < argc) {
            magcal_seed = argv[i + 1];
        }
        if (!strcmp(argv[i], "--tilt") && i + 1 < argc) {
            tilt_arg = argv[i + 1];
        }
        /* Type on the physical keyboard. \t is Tab, \b Backspace, \n Enter,
         * and \< \> the left and right arrows. */
        if (!strcmp(argv[i], "--keys") && i + 1 < argc) {
            keys = argv[i + 1];
        }
        /* A settings detail by NAME. The list has momentum, so a scripted drag
         * that lands on a row in one run flings past it in the next -- see
         * app_settings_open_section(). */
        if (!strcmp(argv[i], "--settings") && i + 1 < argc) {
            section = argv[i + 1];
        }
        if (!strcmp(argv[i], "--lock-notes")) {
            lock_notes = true;
        }
        if (!strcmp(argv[i], "--lock-music")) {
            lock_music = true;
        }
        if (!strcmp(argv[i], "--lock-pin")) {
            lock_pin = true;
        }
        if (!strcmp(argv[i], "--lock-pin-entry")) {
            lock_pin = lock_pin_entry = true;
        }
        /* --panel amoled|tft picks which of the two shipping screens this run
         * is. Set into the environment rather than passed down: board_sim and
         * os_ui_sim both need the answer, and the environment is the one place
         * they can both read it without one of them initialising first. */
        if (!strcmp(argv[i], "--panel") && i + 1 < argc) {
            setenv("AETHER_PANEL", argv[i + 1], 1);
        }
        if (!strcmp(argv[i], "--compare") && i + 1 < argc) {
            cmp_ref = argv[i + 1];
        }
        /* --drag x1,y1,x2,y2 is a real finger: press, move in steps, release.
         * A scroll cannot be tested with a tap, and the bug being guarded here
         * is precisely a refresh that throws the scroll away. */
        if (!strcmp(argv[i], "--drag") && i + 1 < argc && act_n < 12) {
            act[act_n].drag = true;
            act[act_n].wait = 300;
            sscanf(argv[i + 1], "%d,%d,%d,%d,%d", &act[act_n].x1, &act[act_n].y1, &act[act_n].x2,
                &act[act_n].y2, &act[act_n].wait);
            act_n++;
        }
        /* --tap x,y[,waitframes] taps before capturing, so a screenshot can
         * reach a tab or a second-level view instead of only ever the first
         * screen. Repeatable: a GATT walk is a row, a button and a modal. */
        /* --hold x,y[,ms] presses and KEEPS PRESSING. A tap holds for 80 ms
         * and LVGL's long-press threshold is 400, so nothing in this harness
         * could reach a long press at all -- which is most of why the accent
         * picker was debugged three times on hardware instead of here. */
        if (!strcmp(argv[i], "--hold") && i + 1 < argc && act_n < 12) {
            act[act_n].drag = false;
            act[act_n].hold_ms = 700;
            act[act_n].wait = 400;
            sscanf(argv[i + 1], "%d,%d,%d", &act[act_n].x1, &act[act_n].y1, &act[act_n].hold_ms);
            act_n++;
        }
        if (!strcmp(argv[i], "--tap") && i + 1 < argc && act_n < 12) {
            act[act_n].drag = false;
            act[act_n].wait = 400;
            sscanf(argv[i + 1], "%d,%d,%d", &act[act_n].x1, &act[act_n].y1, &act[act_n].wait);
            act_n++;
        }
    }

    if ((infrared_test || subghz_test || maps_test || traffic_test || launcher_test || nfc_test ||
            volume_test || meshtastic_test || mesh_ui_test || input_test || input_extra_test || clocks_test ||
            nowplaying_seek_test) &&
        (!getenv("AETHER_SIM_SD") || !strcmp(getenv("AETHER_SIM_SD"), "sim/sdcard") ||
            !strcmp(getenv("AETHER_SIM_SD"), "sdcard"))) {
        fprintf(stderr,
            "--test-subghz/--test-maps/--test-traffic/--test-launcher/--test-nfc/--test-volume/"
            "--test-meshtastic/--test-mesh-ui/--test-nowplaying-seek need an isolated AETHER_SIM_SD; they "
            "modify fixtures and preferences.\n");
        return 2;
    }
    /* Before anything opens the card: the sweep must never touch the real one. */
    if ((clocks_test || volume_test || nowplaying_seek_test || traffic_test) &&
        (!getenv("AETHER_SIM_STORE") || !strcmp(getenv("AETHER_SIM_STORE"), "store") ||
            !strcmp(getenv("AETHER_SIM_STORE"), "sim/store"))) {
        fprintf(stderr,
            "--test-clocks/--test-volume/--test-nowplaying-seek/--test-traffic need an isolated "
            "AETHER_SIM_STORE; they replace fixtures and preferences.\n");
        return 2;
    }
    if (espectro_test) {
        setenv("AETHER_KEYBOARD", "1", 1);
    }
    /* The CC1101 unless AETHER_KEYBOARD=0 asks for V1's SX1262 (or, with
     * AETHER_SIM_LORA=lr2021, the LR2021). */
    if (subghz_test) {
        setenv("AETHER_KEYBOARD", "1", 0);
    }
    if (volume_test && !getenv("AETHER_SIM_BOARD")) {
        setenv("AETHER_SIM_BOARD", "v2", 1);
    }
    if (infrared_test) {
        setenv("AETHER_SIM_BOARD", "air", 1);
    }
    if (smoke) {
        smoke_sandbox_card();
    }

    nvs_flash_init();
    os_store_init();
    vendor_db_init();
    os_i18n_init();
    os_time_init();
    /* --magcal on|off: photograph the compass calibrated or not WITHOUT
     * changing what is stored -- the blob is swapped in for the load and put
     * back straight after, the same rule the rotation follows for --shot. */
    if (magcal_seed) {
        sim_magcal_seed(!strcmp(magcal_seed, "on"));
    } else {
        os_magcal_init();
    }
    os_haptic_init();

    if (board_init() != ESP_OK) {
        return 1;
    }
    os_time_restore_from_rtc(); /* Match the device before background sources start. */
    if (tilt_arg) {
        float tp = 0, tr = 0;
        if (sscanf(tilt_arg, "%f,%f", &tp, &tr) >= 1) {
            board_sim_tilt_nudge(tp, tr);
        }
    }
    if (os_ui_init() != ESP_OK) {
        return 1;
    }
    os_haptic_watch_taps();

    os_power_init();
    os_notify_set_wake(os_power_wake);   /* as app_main does */
    os_front_led_init();
    os_kbdled_init();
    os_audio_init();
    os_input_init();

    const board_info_t *bi = board_info();
    struct stat st;
    bool sd = (stat("/sdcard", &st) == 0);
    printf("I sim: %s — %dx%d\n", bi->model, bi->screen_w, bi->screen_h);
    printf("I sim: /sdcard -> %s (%s).  Rotation is under Settings > Display.\n",
        getenv("AETHER_SIM_SD") ? getenv("AETHER_SIM_SD") : "sim/sdcard",
        sd ? "found" : "MISSING - run from the sim/ directory");

    os_setup_start(start_shell);

    if (setup_test) {
        return run_setup_test(shot_wide);
    }
    if (net_test) {
        return run_net_test();
    }
    if (story) {
        return run_story();
    }
    if (subghz_test) {
        return run_subghz_test();
    }
    if (infrared_test) {
        return run_infrared_test();
    }
    if (appload_test) {
        return run_appload_test();
    }
    if (espectro_test) {
        return run_espectro_test();
    }
    if (waiting_test) {
        return run_waiting_test();
    }
    if (reopen_test) {
        return run_reopen_test();
    }
    if (calculator_test) {
        return run_calculator_test();
    }
    if (remoteid_test) {
        return run_remoteid_test();
    }
    if (traffic_test) {
        return run_traffic_test();
    }
    if (lock_test) {
        return run_lock_test();
    }
    if (front_led_test) {
        return run_front_led_test();
    }
    if (radio_owner_test) {
        return run_radio_owner_test();
    }
    if (rf_test) {
        return run_rf_test();
    }
    if (ring_test) {
        return run_ring_test();
    }
    if (clocks_test) {
        return run_clocks_test();
    }
    if (gallery_test) {
        return run_gallery_test();
    }
    if (images_test) {
        return run_image_decode_test();
    }
    if (music_test) {
        return run_music_test();
    }
    if (nowplaying_seek_test) {
        return run_nowplaying_seek_test();
    }
    if (files_test) {
        return run_files_test();
    }
    if (notes_test) {
        return run_notes_test();
    }
    if (maps_test) {
        return run_maps_test();
    }
    if (settings_test) {
        return run_settings_test();
    }
    if (settings_details_test) {
        return run_settings_details_test();
    }
    if (settings_personal_test) {
        return run_settings_personal_test();
    }
    if (control_test) {
        return run_control_test();
    }
    if (usb_test) {
        return run_usb_test();
    }
    if (meshtastic_test) {
        return run_meshtastic_test();
    }
    if (mesh_ui_test) {
        return run_mesh_ui_test();
    }
    if (launcher_test) {
        return run_launcher_test();
    }
    if (nfc_test) {
        return run_nfc_test();
    }
    if (volume_test) {
        return run_volume_test();
    }
    if (os_list_test) {
        return run_os_list_test();
    }
    if (input_test) {
        return run_input_test();
    }
    if (input_extra_test) {
        return run_input_extra_test();
    }

    if (shot_app) {
        for (int f = 0; f < 3000 && os_app_count() == 0; f++) {
            sim_tick();
            usleep(2000);
        }
        if (os_app_count() == 0) {
            printf("E shot: shell never started\n");
            return 1;
        }
        /* The rotation mode is PERSISTED, so turning the device on its side for
         * one screenshot left it that way for the next process — the scenario
         * after a --landscape one started sideways and compared a 1168x540
         * frame against a 540x1168 golden. Same defect --audit-fonts had with
         * the language: a check must not change your settings. */
        int rot_was = os_ui_rotation_mode();
        if (kbd_portrait) {
            os_ui_set_keyboard_landscape(false);
            os_ui_keyboard_landscape_apply(board_keyboard_attached());
            /* Auto keeps whatever angle is applied, and the hold applied 90. */
            os_ui_set_rotation_mode(0);
            for (int f = 0; f < 30; f++) {
                sim_tick();
                usleep(2000);
            }
        }
        if (shot_wide || !strcmp(shot_app, "banner")) {
            os_ui_set_rotation_mode(shot_wide ? 90 : 0);
            for (int f = 0; f < 30; f++) {
                sim_tick();
                usleep(2000);
            }
        }
        if (!strcmp(shot_app, "volume") || !strcmp(shot_app, "volume-control") ||
            !strcmp(shot_app, "volume-lock")) {
            if (!os_volume_supported() || !board_audio_ready()) {
                fprintf(
                    stderr, "volume screenshots require V2/AIR and an available simulator audio backend\n");
                return 2;
            }
            if (!strcmp(shot_app, "volume-lock")) {
                os_lock_lock();
            } else {
                harness_unlock();
            }
            os_audio_set_volume(50);
            if (!strcmp(shot_app, "volume-control")) {
                os_notify_open_shade();
            }
            volume_wait(80);
            volume_press(true, 160);
            bool written = os_ui_sim_screenshot(shot_out);
            printf("I shot: %s -> %s\n", shot_app, shot_out);
            os_ui_set_rotation_mode(rot_was);
            return written ? 0 : 1;
        }
        /* `--shot lock` photographs the lock screen instead of an app. It is
         * the first thing anybody sees and there was no way to look at it: the
         * shot mode unlocks before it draws anything, which is the same reason
         * --audit-touch never saw the 52 px PIN keys. */
        /* `--shot power` opens the long-press menu. It is not an app, so the
         * ordinary path cannot reach it, and a screen with no way to photograph
         * it is a screen nobody checks. */
        if (!strcmp(shot_app, "power")) {
            harness_unlock();
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
            os_powermenu_open();
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
            for (int t = 0; t < act_n; t++) {          /* --tap arms the row */
                os_ui_sim_touch(act[t].x1, act[t].y1, true);
                for (int f = 0; f < 12; f++) {
                    sim_tick();
                    usleep(2000);
                }
                os_ui_sim_touch(act[t].x1, act[t].y1, false);
                for (int f = 0; f < act[t].wait / 2; f++) {
                    sim_tick();
                    usleep(2000);
                }
            }
            os_ui_sim_screenshot(shot_out);
            printf("I shot: power -> %s\n", shot_out);
            os_ui_set_rotation_mode(rot_was);
            return 0;
        }

        /* `--shot ring-timer|ring-alarm|ring-both`: os_ring's takeover, rung by
         * the real services. It is not an app and only exists while something
         * rings, so nothing else could photograph it. */
        if (!strncmp(shot_app, "ring-", 5)) {
            harness_unlock();
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
            int rc = ring_shot(shot_app, shot_out);
            os_ui_set_rotation_mode(rot_was);
            return rc;
        }

        if (!strcmp(shot_app, "lock")) {
            char pin_was[9] = "";
            nvs_handle_t pin_nvs;
            if (nvs_open("lock", NVS_READONLY, &pin_nvs) == ESP_OK) {
                size_t len = sizeof pin_was;
                nvs_get_str(pin_nvs, "pin", pin_was, &len);
                nvs_close(pin_nvs);
            }
            /* Stable fixtures; live-arrival coverage is in --test-lock. */
            if (lock_notes) {
                os_notify_post_ref("meshtastic", OS_NOTE_INFO, "SFNarrow", "LDVN: nos vemos en 10", "c1");
                os_notify_post_ref("alarms", OS_NOTE_WARN, "07:00", "Mañana", "a0");
            }
            if (lock_music) {
                os_nowplaying_set("Boat Song (Castle Leoch Version)", "Bear McCreary & Raya Yarbrough", true);
            }
            os_lock_set_pin(lock_pin ? "123456" : "");
            os_lock_unlock();
            os_lock_lock();
            for (int f = 0; f < 200; f++) {
                sim_tick();
                usleep(2000);
            }
            if (lock_pin_entry) {
                lock_test_swipe();
            }
            type_keys(keys);
            os_ui_lock();
            lv_obj_invalidate(lv_screen_active());
            lv_obj_invalidate(lv_layer_top());
            lv_refr_now(NULL);
            os_ui_unlock();
            bool written = os_ui_sim_screenshot(shot_out);
            os_lock_set_pin(pin_was);
            printf("I shot: lock -> %s\n", shot_out);
            os_ui_set_rotation_mode(rot_was);
            if (!written) {
                return 1;
            }
            if (cmp_ref) {
                long diff = 0, total = 0;
                if (!bmp_diff(shot_out, cmp_ref, &diff, &total)) {
                    printf("E compare: %s was not compared\n", cmp_ref);
                    return 1;
                }
                printf("I compare: %ld/%ld pixels differ (%.2f%%)\n", diff, total,
                    total ? 100.0 * (double)diff / (double)total : 0.0);
            }
            return 0;
        }
        harness_unlock();
        if (gps_off) {
            svc_gnss_set_enabled(false);
        }
        /* `--shot magcal` opens the calibration card over Home, the way first-
         * run setup does; `--tap` then presses Start. */
        if (!strcmp(shot_app, "magcal")) {
            for (int f = 0; f < 60; f++) {
                sim_tick();
                usleep(2000);
            }
            os_magcal_open(NULL, true);
            for (int f = 0; f < 60; f++) {
                sim_tick();
                usleep(2000);
            }
            for (int t = 0; t < act_n; t++) {
                os_ui_sim_touch(act[t].x1, act[t].y1, true);
                for (int f = 0; f < 12; f++) {
                    sim_tick();
                    usleep(2000);
                }
                os_ui_sim_touch(act[t].x1, act[t].y1, false);
                for (int f = 0; f < act[t].wait / 2; f++) {
                    sim_tick();
                    usleep(2000);
                }
            }
        }
        if (joined) {
            void sim_wifi_join_now(const char *);
            sim_wifi_join_now(joined);
        }
        if (strcmp(shot_app, "banner") != 0 && strcmp(shot_app, "magcal") != 0) {
            os_app_open(shot_app);   /* returns void; a bad id simply does nothing */
        }
        /* Enough frames for the app's own timers to have run at least once —
         * a scanner that fills its list on a 1 s tick is blank before that. */
        for (int f = 0; f < 700; f++) {
            sim_tick();
            usleep(2000);
        }
        /* After the app is up and before any tap, so the form is the thing the
         * taps act on rather than something to be navigated to. */
        /* Before anything that navigates by coordinate, so a --click that
         * changes which screen is up is what the taps then act on. */
        /* The section first, so a --click can act inside it. */
        if (section) {
            app_settings_open_section(section);
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
        }
        for (int c = 0; c < click_n; c++) {
            bool clicked = click_text(click_text_arg[c]);
            for (const uint32_t t0 = lv_tick_get(); !clicked && click_wait[c] && lv_tick_elaps(t0) < 60000;) {
                sim_tick();
                usleep(2000);
                clicked = click_text(click_text_arg[c]);
            }
            if (!clicked) {
                printf("E shot: no control labelled \"%s\"\n", click_text_arg[c]);
                return 1;
            }
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
            if (settle_after[c] > 0) {
                const uint32_t t0 = lv_tick_get();
                while (lv_tick_elaps(t0) < (uint32_t)settle_after[c]) {
                    sim_tick();
                    usleep(2000);
                }
            }
        }
        if (settle_ms > 0) {
            const uint32_t t0 = lv_tick_get();
            while (lv_tick_elaps(t0) < (uint32_t)settle_ms) {
                sim_tick();
                usleep(2000);
            }
        }
        if (wait_net_scan) {
            unsigned waited = 0;
            while (svc_netscan_busy_mask() && waited++ < 30000) {
                sim_tick();
                usleep(2000);
            }
            if (svc_netscan_busy_mask()) {
                printf("E shot: LAN scan did not finish within 60 seconds\n");
                return 1;
            }
            /* Let the app's 500 ms refresh observe the completed snapshot. */
            settle(350);
        }
        if (wifi_join_ssid) {
            app_settings_open_wifi_join(wifi_join_ssid, wifi_join_cred);
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
        }
        if (code_payload) {
            os_codeinfo_show(code_payload);
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
        }
        for (int t = 0; t < act_n; t++) {
            if (act[t].drag) {
                os_ui_sim_touch(act[t].x1, act[t].y1, true);
                for (int f = 0; f < 12; f++) {
                    sim_tick();
                    usleep(2000);
                }
                for (int step = 1; step <= 24; step++) {
                    os_ui_sim_touch(act[t].x1 + (act[t].x2 - act[t].x1) * step / 24,
                        act[t].y1 + (act[t].y2 - act[t].y1) * step / 24, true);
                    for (int f = 0; f < 3; f++) {
                        sim_tick();
                        usleep(2000);
                    }
                }
                os_ui_sim_touch(act[t].x2, act[t].y2, false);
            } else {
                const int frames = act[t].hold_ms > 0 ? act[t].hold_ms / 2 : 40;
                os_ui_sim_touch(act[t].x1, act[t].y1, true);
                for (int f = 0; f < frames; f++) {
                    /* Re-asserted every frame: the read callback samples the
                     * driver, and a press that is not still being reported is
                     * a release. */
                    os_ui_sim_touch(act[t].x1, act[t].y1, true);
                    sim_tick();
                    usleep(2000);
                }
                os_ui_sim_touch(act[t].x1, act[t].y1, false);
            }
            for (int f = 0; f < act[t].wait; f++) {
                sim_tick();
                usleep(2000);
            }
        }

        type_keys(keys);
        if (shot_rotate_after) {
            uint32_t sequence = svc_gatt_seq();
            os_ui_set_rotation_mode(shot_wide ? 0 : 90);
            for (int f = 0; f < 120; f++) {
                sim_tick();
                usleep(2000);
            }
            printf("I ble-rotation: sequence before %u, after %u\n", (unsigned)sequence,
                (unsigned)svc_gatt_seq());
        }

        int slider_checked = 0, slider_bad = 0;
        if (slider_ends) {
            os_ui_lock();
            check_slider_ends(lv_screen_active(), &slider_checked, &slider_bad);
            check_slider_ends(lv_layer_top(), &slider_checked, &slider_bad);
            os_ui_unlock();
            printf("I slider-ends: %d checked, %d clipped\n", slider_checked, slider_bad);
        }

        if (!strcmp(shot_app, "banner")) {
            int banner_secs_was = os_notify_banner_seconds();
            bool mesh_muted_was = os_notify_app_muted("meshtastic");
            os_notify_set_banner_seconds(5);
            os_notify_set_app_muted("meshtastic", false);
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, "SFNarrow", "LDVN: nos vemos en 10", "c1");
            os_notify_set_app_muted("meshtastic", mesh_muted_was);
            os_notify_set_banner_seconds(banner_secs_was);
            for (int f = 0; f < 20; f++) {
                sim_tick();
                usleep(2000);
            }
        }

        /* Snapshot the current tree, not just the dirty areas last flushed.
         * Pointer-driven refreshes can otherwise leave a stale shadow frame. */
        os_ui_lock();
        lv_obj_invalidate(lv_screen_active());
        lv_obj_invalidate(lv_layer_top());
        lv_refr_now(NULL);
        os_ui_unlock();
        if (!os_ui_sim_screenshot(shot_out)) {
            printf("E shot: write failed\n");
            return 1;
        }

        /* --compare <ref.bmp>: how far this frame is from a stored one.
         *
         * Everything visual in this project has been checked by a human looking
         * at a PNG. That finds things green tests cannot — ragged columns, an
         * icon drawn as a blank square, a panel that does not fit landscape —
         * and it catches none of them a second time. This does.
         *
         * Reported as a percentage of differing pixels rather than a verdict:
         * the threshold is the caller's business, because a clock in the status
         * bar changes every minute and a scan list changes every second. */
        if (cmp_ref) {
            long diff = 0, total = 0;
            if (!bmp_diff(shot_out, cmp_ref, &diff, &total)) {
                printf("E compare: %s was not compared\n", cmp_ref);
                return 1;
            }
            printf("I compare: %ld/%ld pixels differ (%.2f%%)\n", diff, total,
                total ? 100.0 * (double)diff / (double)total : 0.0);
        }
        /* Largest scroll offset anywhere on screen. Reading it back beats any
         * attempt to spot a scrollbar in the pixels, and it is what the
         * "refresh loses my place" bug is actually about. */
        int32_t worst = 0;
        walk_scroll(lv_screen_active(), &worst);
        printf("I shot: scroll %d, aircraft %d\n", (int)worst, (int)svc_scan_aircraft()->n);

        /* Depth is the only unambiguous answer to "which screen is this?".
         * Every pixel heuristic tried here produced a false positive: the
         * detail view and the walk view share group and note colours. */
        if (!strcmp(shot_app, "ble")) {
            printf("I ble-session: state %d, sequence %u, busy %d, services %u, characteristics %u\n",
                svc_gatt_result()->state, (unsigned)svc_gatt_seq(), svc_gatt_busy(),
                svc_gatt_result()->svc_count, svc_gatt_result()->chr_count);
        }
        printf("I shot: %s -> %s (view depth %d, showing %s)\n", shot_app, shot_out, os_view_depth(),
            os_app_current());
        if (shot_wide || shot_rotate_after) {
            os_ui_set_rotation_mode(rot_was);
        }
        return slider_ends && (slider_bad || !slider_checked) ? 1 : 0;
    }

    if (audit) {
        harness_unlock();
        for (int f = 0; f < 3000 && os_app_count() == 0; f++) {
            sim_tick();
            usleep(2000);
        }
        if (os_app_count() == 0) {
            printf("E audit: shell never started\n");
            return 1;
        }
        static const char *const LANGS[] = {"EN", "ES", "FR", "DE", "IT", "PT"};
        /* Put it back afterwards. os_i18n_set_lang() persists, so otherwise
         * the sweep would leave the device in Portuguese — a check that
         * silently changes your settings. */
        os_lang_t lang_was = os_i18n_lang();
        for (int l = 0; l < OS_LANG_COUNT; l++) {
            os_i18n_set_lang((os_lang_t)l);
            for (int i = 0; i < os_app_count(); i++) {
                const os_app_t *a = os_app_at(i);
                os_app_open(a->id);
                for (int f = 0; f < 40; f++) {
                    sim_tick();
                    usleep(1000);
                }
                audit_obj(lv_screen_active(), a->id, LANGS[l]);
                audit_obj(lv_layer_top(), a->id, LANGS[l]);
                /* AND IN THIS LANGUAGE. --smoke checks for clipped labels in
                 * whatever language the device is set to, which is one of six,
                 * and never the longest: German's compounds are what overflow.
                 * This loop already opens every app in every language, so the
                 * check costs nothing here and covers the case that matters.
                 *
                 * The type scale is what made it urgent — moving the theme from
                 * 16 px to 26 reported zero clipped labels, and "zero" meant
                 * zero in Spanish. */
                check_clipping(lv_screen_active(), a->id);
                check_offscreen(lv_screen_active(), a->id, LANGS[l]);
            }
            /* The shade and its control centre only EXIST while open, so a
             * sweep of lv_layer_top() with them closed sees nothing — which is
             * exactly how "Bloq. rotação" shipped with two boxes in it. Open
             * them and look. Anything else that is built on demand belongs
             * here too. */
            os_notify_open_shade();
            for (int f = 0; f < 40; f++) {
                sim_tick();
                usleep(1000);
            }
            audit_obj(lv_layer_top(), "control", LANGS[l]);
            os_notify_toggle_shade();
            for (int f = 0; f < 40; f++) {
                sim_tick();
                usleep(1000);
            }
        }
        os_i18n_set_lang(lang_was);
        const int bad = s_audit_bad + s_theme_bad;
        printf(bad ? "\nE audit: %d font problem(s) — %d missing glyph, "
                     "%d on lv_layer_top() with the wrong font.\n"
                   : "\nI audit: every string resolves every glyph, and nothing on "
                     "lv_layer_top() draws in LVGL's font (%d bad, %d %d).\n",
            bad, s_audit_bad, s_theme_bad);
        if (s_clip_bad) {
            printf("E audit: %d label(s) wider than the box they sit in.\n", s_clip_bad);
        }
        if (s_offscreen) {
            printf("E audit: %d label(s) run off the side of the panel.\n", s_offscreen);
        }
        return (bad || s_clip_bad || s_offscreen) ? 1 : 0;
    }

    /* --audit-touch, the mode §9 asks for by name. The same check runs inside
     * --smoke; this is the one you run while fixing them, because it takes
     * seconds instead of minutes and prints nothing else. */
    if (touch) {
        for (int f = 0; f < 3000 && os_app_count() == 0; f++) {
            sim_tick();
            usleep(2000);
        }
        if (os_app_count() == 0) {
            printf("E touch: shell never started\n");
            return 1;
        }

        /* THE LOCK SCREEN FIRST, BEFORE UNLOCKING IT.
         *
         * harness_unlock() dismisses the lock so the rest of the sweep can get
         * at the apps — which means the one surface every user meets before
         * anything else was the one surface no check had ever looked at. The
         * mockup said so in as many words and nothing acted on it; the PIN keys
         * were 52 x 52, and it took somebody noticing by eye.
         *
         * It lives on lv_layer_top(), so the walk starts there. */
        for (int f = 0; f < 30; f++) {
            sim_tick();
            usleep(2000);
        }
        check_touch(lv_layer_top(), "lock", "portrait", 0);
        /* PORTRAIT ONLY, and now for a reason that is measured rather than
         * suspected.
         *
         * Rotating here and back made the app sweep report an empty calendar —
         * two findings instead of 287 — and §17 wrote that up as a possible
         * product bug. IT IS NOT ONE. The story harness now performs exactly
         * that sequence with a real settle and the calendar comes up with all
         * 728 of its objects.
         *
         * What actually happens is a budget: after a rotation the calendar
         * needs roughly 600 ticks to repopulate its month scroller, and this
         * sweep gives every app 90. Paying 600 x 22 apps x 2 orientations to
         * check one screen is not a trade worth making, so the lock screen is
         * checked standing up here and the landscape one is verified by
         * photograph — `--shot lock --landscape`. */

        harness_unlock();

        /* BOTH ORIENTATIONS. Sideways is not a smaller portrait: the rail takes
         * width instead of height, rows reflow, and a control that cleared the
         * floor standing up can drop under it on its side. */
        for (int pass = 0; pass < 2; pass++) {
            if (pass) {
                os_ui_set_rotation_mode(90);
                for (int f = 0; f < 60; f++) {
                    sim_tick();
                    usleep(2000);
                }
            }
            for (int i = 0; i < os_app_count(); i++) {
                os_app_open(os_app_at(i)->id);
                /* LET IT SETTLE. 25 ticks was not enough for an app that
                 * rebuilds its list on a timer: the Recorder was caught
                 * mid-layout and reported 4 x 4 and 24 x 24 "controls" on about
                 * one run in four. Those are not small targets, they are a row
                 * measured before it had a size — and a check that fails at
                 * random is a check people learn to re-run. */
                for (int f = 0; f < 90; f++) {
                    sim_tick();
                    usleep(1000);
                }
                check_touch(lv_screen_active(), os_app_at(i)->id, pass ? "landscape" : "portrait", 0);
            }
        }
        os_ui_set_rotation_mode(-1);
        for (int f = 0; f < 60; f++) {
            sim_tick();
            usleep(2000);
        }

        int grown = touch_verdict();
        printf(
            "\nI touch: %d control(s) under %d px, in %d distinct shape(s); "
            "%s\n",
            s_small_target, TOUCH_FLOOR, s_nshapes,
            grown ? "SOME APP GREW PAST ITS BASELINE" : "no app grew past its baseline");
        return grown ? 1 : 0;
    }

    if (smoke) {
        harness_unlock();
        os_lang_t lang_was_smoke = os_i18n_lang();
        /* The shell only exists after the splash timer fires, so wait for it
         * rather than sweeping an empty registry. */
        for (int f = 0; f < 2000 && os_app_count() == 0; f++) {
            sim_tick();
            usleep(2000);
        }
        if (os_app_count() == 0) {
            printf("E smoke: the shell never started (first-boot wizard is up?)\n");
            return 1;
        }

        int input_failed = run_input_smoke_test();

        /* Every app must have a name in every language.
         *
         * "It opened without crashing" was the whole of this check, and an app
         * whose name() returns "" opens perfectly: the nav bar is simply blank
         * and the Home tile has no caption. Nobody would notice in the language
         * they read. */
        for (int l = 0; l < OS_LANG_COUNT; l++) {
            os_i18n_set_lang((os_lang_t)l);
            for (int i = 0; i < os_app_count(); i++) {
                const os_app_t *a = os_app_at(i);
                const char *n = (a->name || a->name_for) ? os_app_name(a) : NULL;
                if (!n || !n[0]) {
                    printf("E name: %-11s has no name in %s\n", a->id, LANG_NAME[l]);
                    s_name_bad++;
                }
            }
        }
        os_i18n_set_lang(lang_was_smoke);

        for (int i = 0; i < os_app_count(); i++) {
            os_app_open(os_app_at(i)->id);
            /* 90, not 25 — the same settle --audit-touch needs. An app that
             * rebuilds its list on a timer gets measured mid-layout otherwise,
             * and the Recorder duly reported 4 x 4 and 24 x 24 "controls". The
             * two paths run the same check and must wait the same. */
            for (int f = 0; f < 90; f++) {
                sim_tick();
                usleep(1000);
            }
            check_clipping(lv_screen_active(), os_app_at(i)->id);
            check_dead_zones(lv_screen_active(), os_app_at(i)->id, NULL, 0);
            check_touch(lv_screen_active(), os_app_at(i)->id, "portrait", 0);
        }

        /* Upright, explicitly, not whatever the steps above left behind: auto
         * (-1) follows a simulated sensor still on its side from the
         * lock-screen rotation test, so "portrait" would run at 1232x568 and
         * the scroll check would never see portrait at all. */
        os_ui_set_rotation_mode(0);
        for (int f = 0; f < 60; f++) {
            sim_tick();
            usleep(2000);
        }
        sweep_apps("portrait");

        /* Again on its side. Rotation is where layouts that were only ever
         * eyeballed in portrait fall over — the alarm editor became unreachable
         * below the fold and the ringing screen drew its icon on top of the
         * digits, neither of which portrait could have shown. */
        os_ui_set_rotation_mode(90);
        for (int f = 0; f < 60; f++) {
            sim_tick();
            usleep(2000);
        }
        /* The touch floor sideways too, and not as a formality: the rail takes
         * width instead of height, rows reflow, and a control that cleared 88
         * standing up can drop under it on its side. Leaving this out made
         * --smoke and --audit-touch disagree by fourteen shapes, which is worse
         * than either number on its own. */
        for (int i = 0; i < os_app_count(); i++) {
            os_app_open(os_app_at(i)->id);
            for (int f = 0; f < 90; f++) {
                sim_tick();
                usleep(1000);
            }
            check_touch(lv_screen_active(), os_app_at(i)->id, "landscape", 0);
        }
        sweep_apps("landscape");
        os_ui_set_rotation_mode(-1);
        for (int f = 0; f < 60; f++) {
            sim_tick();
            usleep(2000);
        }

        printf("I smoke: all %d apps opened and scrolled without crashing.\n", os_app_count());
        if (s_name_bad) {
            printf("E smoke: %d app name(s) missing.\n", s_name_bad);
        }
        if (s_clip_bad) {
            printf("E smoke: %d label(s) wider than the box they sit in.\n", s_clip_bad);
        }
        if (s_slow_frames) {
            printf("E smoke: %d refresh(es) took longer than 250 ms.\n", s_slow_frames);
        }
        if (s_dead_zone) {
            printf("E smoke: %d inert box(es) sit on top of something clickable.\n", s_dead_zone);
        }
        if (s_scroll_stuck) {
            printf(
                "E smoke: %d container(s) have content below the fold and will "
                "not scroll to it.\n",
                s_scroll_stuck);
        }
        /* Only the count against the baseline fails. The individual lines above
         * are the map of the debt; this is the wall in front of adding to it. */
        s_touch_grown = touch_verdict();
        if (s_touch_grown) {
            printf(
                "E smoke: %d app(s) have more controls under the %d px floor "
                "than the baseline allows.\n",
                s_touch_grown, TOUCH_FLOOR);
        }
        /* The sweep is the only thing that CLICKS, so it is the only thing that
         * ever sees a modal. Reporting a font problem it found without failing
         * on it would be printing a line nobody notices. */
        if (s_audit_bad) {
            printf("E smoke: %d string(s) will draw a box.\n", s_audit_bad);
        }
        if (s_theme_bad) {
            printf("E smoke: %d thing(s) on lv_layer_top() draw in LVGL's font.\n", s_theme_bad);
        }

        /* Open -> back -> open -> back, twice, because "back stops working
         * after the second app" is the sort of thing only a sequence finds. */
        const char *seq[] = {"compass", "calculator", "notes", "timer"};
        int home_objs = 0;
        for (int i = 0; i < 4; i++) {
            os_app_open(seq[i]);
            for (int f = 0; f < 40; f++) {
                sim_tick();
                usleep(2000);
            }
            int in_app = count_objects(lv_screen_active());

            os_view_pop();                       /* what the back button does */
            for (int f = 0; f < 40; f++) {
                sim_tick();
                usleep(2000);
            }
            int back = count_objects(lv_screen_active());

            if (home_objs == 0) {
                home_objs = back;
            }
            printf("I nav: %-11s app=%3d  back=%3d  %s\n", seq[i], in_app, back,
                back == home_objs ? "home" : "*** NOT HOME ***");
        }
        /* Click everything, one control per app-open so state cannot pile up.
         * Crude, but it is how a user finds a crash and nothing else here was
         * pressing buttons at all. */
        printf("I poke: clicking every control, app by app\n");
        for (int i = 0; i < os_app_count(); i++) {
            const os_app_t *a = os_app_at(i);
            for (int k = 0; k < 16; k++) {
                os_app_open(a->id);
                for (int f = 0; f < 8; f++) {
                    os_ui_sim_pump();
                    sim_tick();
                }

                lv_obj_t *targets[64];
                int n = collect(lv_screen_active(), targets, 0, 64, 0);
                if (k >= n) {
                    break;
                }
                printf("I poke: %-12s control %d/%d\r", a->id, k + 1, n);
                fflush(stdout);
                lv_obj_send_event(targets[k], LV_EVENT_CLICKED, NULL);
                for (int f = 0; f < 10; f++) {
                    os_ui_sim_pump();
                    sim_tick();
                }
            }
            printf("I poke: %-12s ok            \n", a->id);
        }
        printf("I poke: no control crashed the UI.\n");

        /* The flat poke above never gets past the gallery's folder list. Open
         * every picture on the card's DCIM through the gallery's own entry
         * point, the way Files and the camera do: clicking down from the list
         * is order-dependent, and once a click leaves the app the sweep would
         * be pressing whatever screen came up instead. */
        printf("I poke: gallery, every picture in DCIM\n");
        DIR *dcim = opendir("/sdcard/DCIM");
        int pictures = 0;
        bool shown = true;
        for (struct dirent *e; dcim && (e = readdir(dcim)) != NULL;) {
            if (!os_dirwalk_ext_is(e->d_name, ".jpg") && !os_dirwalk_ext_is(e->d_name, ".jpeg") &&
                !os_dirwalk_ext_is(e->d_name, ".png")) {
                continue;
            }
            char path[300];
            snprintf(path, sizeof path, "/sdcard/DCIM/%s", e->d_name);
            printf("I poke: picture %s\n", e->d_name);
            fflush(stdout);
            app_gallery_show(path);
            for (int f = 0; f < 60; f++) {
                sim_tick();
            }
            shown = shown && !strcmp(os_app_current(), "gallery");
            pictures++;
        }
        if (dcim) {
            closedir(dcim);
        }
        if (!pictures || !shown) {
            printf("E poke: %d picture(s) in DCIM, gallery %s\n", pictures, shown ? "shown" : "not in front");
            input_failed = 1;
        }
        printf("I poke: gallery survived every image.\n");
        /* A font problem found while clicking is a failure, not a note. This
         * is the only path that opens modals, so it is the only one that can
         * catch the class of bug that put boxes in the PIN screen. */
        return (input_failed || s_audit_bad || s_theme_bad || s_touch_grown) ? 1 : 0;
    }

    for (long frame = 0; !limit || frame < limit; frame++) {
        os_ui_sim_pump();              /* nothing else reads the SDL queue now */
        uint32_t next = sim_tick();
        if (next == LV_NO_TIMER_READY) {
            next = 5;
        }
        if (next > 20) {
            next = 20;      /* keep the SDL event pump responsive */
        }
        usleep(next * 1000);
    }
    if (limit) {
        /* "It did not crash" is not "something is on screen". Count the tree so
         * a smoke run gives evidence rather than silence. */
        printf("I sim: %ld frames rendered. Active screen holds %d objects.\n", limit,
            count_objects(lv_screen_active()));
    }
    return 0;
}
