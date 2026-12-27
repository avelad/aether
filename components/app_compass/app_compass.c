/*
 * Compass: a magnetic bearing, and nothing it cannot justify.
 *
 * The bearing comes from svc_motion, which fuses gyroscope, gravity and field
 * on its own task (LILYGO's filter, see mag_fusion.h) and owns the stored
 * calibration. This app draws it and says when it cannot: uncalibrated, or no
 * sensor. It does no arithmetic on the sensors itself -- a bearing computed
 * from each raw sample on the UI task is where everything goes wrong.
 *
 *   CALIBRATION is os_magcal's, run from first-boot setup and from Settings.
 *   A compass with no calibration is not a compass, so this says so rather
 *   than drawing a plausible needle.
 *
 *   THE BEARING IS OF THE TOP OF THE SCREEN. svc_motion reports the board's
 *   +X, which is the top in portrait; with the display turned, the top is a
 *   quarter turn away and the reading is corrected by the applied rotation.
 *
 *   DECLINATION is not applied: this is MAGNETIC north and a phone shows TRUE
 *   north. Under a degree apart in Spain, tens of degrees at high latitudes.
 *   It needs a position and a model, and both are absent.
 */
#include "app_compass.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_core.h"
#include "os_fmt.h"
#include "os_i18n.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_ui.h"
#include "svc_gnss.h"
#include "svc_motion.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* This app owns its strings; the OS only tells it the language. */
#include "app_compass_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *compass_name(void)
{
    return T(T_NAME);
}

static lv_obj_t *s_dial;      /* the bezel: this is what turns */
static lv_obj_t *s_heading;
static lv_obj_t *s_coords;    /* only filled when there is a fix */
static lv_obj_t *s_alt;
static lv_obj_t *s_hint;
static lv_timer_t *s_timer;

static const char *cardinal(float heading_deg)
{
    static const char *dirs[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return dirs[(int)((heading_deg + 22.5f) / 45.0f) & 7];
}

static void say(const char *text, uint32_t colour)
{
    /* A SENTENCE IS NOT A READOUT. aether_display_48 carries ASCII plus five
     * symbols and no accented Latin -- it is sized for "127° NW", not for
     * prose -- so a message in it would draw its accents through the 16 px
     * fallback. Body size is the right typography. */
    lv_obj_set_style_text_font(s_heading, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_heading, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(s_heading, text);
}

static void update_cb(lv_timer_t *t)
{
    (void)t;
    motion_state_t st;
    svc_motion_get(&st);

    /* NO CALIBRATION, NO BEARING. The hard iron on these boards is bigger than
     * the earth's field, so an uncalibrated reading is not a rough compass --
     * it is a needle that barely moves while the device turns. */
    if (!st.calibrated) {
        say(T(T_NOCAL), OS_C_WARN);
        lv_label_set_text(s_hint, T(T_WHERE));
        return;
    }
    lv_label_set_text(s_hint, "");
    if (!st.imu || !st.heading_valid) {
        /* Briefly true on every open while the filter takes its first field
         * sample; for good only when there is no sensor. */
        say(st.imu ? "\xE2\x80\xA6" : T(T_NOMAG), OS_C_WHITE);
        return;
    }
    lv_obj_set_style_text_font(s_heading, &aether_display_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_heading, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);

    /* The filter is already smooth -- the gyro carries it and the field pulls
     * it with a 0.6 s time constant -- so no smoothing is stacked on top. */
    float heading = st.heading_deg - (float)os_ui_rotation_applied();
    heading = fmodf(heading + 720.0f, 360.0f);

    /* The bezel turns and the pointer stays put -- that is what a real compass
     * does, and it is the only way the number under the pointer is the heading
     * you are actually facing. Negative because the card counter-rotates. */
    lv_obj_set_style_transform_rotation(s_dial, (int32_t)(-heading * 10.0f), LV_PART_MAIN);

    /* AND THE NUMBER HOLDS STILL. Even filtered, a heading sitting on a
     * boundary rounds to two different integers on consecutive ticks, so the
     * readout flickers between 181 and 182 while nothing moves. The shown
     * value only changes once the filtered heading is more than a degree and a
     * half away from it -- through the short way round, so the wrap is not a
     * jump of 359. */
    static float shown = -1.0f;
    float delta = heading - shown;
    if (delta > 180.0f) {
        delta -= 360.0f;
    }
    if (delta < -180.0f) {
        delta += 360.0f;
    }
    /* A degree and a half: svc_motion's fusion leaves no jitter to hide, so
     * all it has to beat is the rounding, which flickers only when the true value sits
     * on a half degree. */
    if (shown < 0.0f || fabsf(delta) > 1.5f) {
        shown = heading;
    }

    char buf[32];
    snprintf(buf, sizeof(buf), "%3.0f\xC2\xB0 %s", (double)shown, cardinal(shown));
    lv_label_set_text(s_heading, buf);

    /* Position is a bonus, not a requirement: the compass works with no GNSS
     * at all, and simply says nothing when there is no fix. */
    gnss_state_t g;
    svc_gnss_state(&g);
    if (s_coords && g.valid) {
        char c[64];
        char lat[16];
        char lon[16];
        os_fmt_num(lat, sizeof lat, fabs(g.lat), 5, 5);
        os_fmt_num(lon, sizeof lon, fabs(g.lon), 5, 5);
        snprintf(c, sizeof(c), "%s° %c   %s° %c", lat, g.lat < 0 ? 'S' : 'N', lon, g.lon < 0 ? 'W' : 'E');
        lv_label_set_text(s_coords, c);
        if (s_alt) {
            lv_label_set_text_fmt(s_alt, "%d m", (int)g.altitude_m);
        }
    } else if (s_coords) {
        lv_label_set_text(s_coords, "");
        if (s_alt) {
            lv_label_set_text(s_alt, "");
        }
    }
}

static lv_obj_t *s_croot;
static bool s_was_wide;

static void build_face(lv_obj_t *root);

/* Rotation arrives as a resize of the app root; the dial moves from centred to
 * a left-hand column, so it has to be rebuilt rather than reflowed. */
static void on_resize(lv_event_t *ev)
{
    (void)ev;
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_croot) {
        return;
    }
    s_was_wide = wide;
    lv_obj_clean(s_croot);
    build_face(s_croot);
}

static void on_create(lv_obj_t *root)
{
    /* THE SCREEN STAYS ON WHILE THIS APP IS OPEN. It is here to be watched --
     * a reading that changes as you move, or a scan filling in front of you --
     * and a screen that goes dark mid-look is the app failing at its one job.
     * Released on the way out, which restarts the user's own timeout from that
     * moment. */
    os_power_wake_lock();
    /* The motion service holds the IMU awake while anyone acquires it. */
    svc_motion_acquire();
    s_croot = root;
    s_was_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    build_face(root);
}

static void build_face(lv_obj_t *root)
{
    /* Ask for the receiver so the coordinates below are ours, not a leftover
     * from whichever GPS app happened to run first. The app is NOT gps-gated:
     * a compass is a magnetometer, and it has to work on a board with no
     * receiver at all -- position is a bonus that simply stays blank. */
    svc_gnss_acquire();

    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    const int dial_size = wide ? 300 : 360;
    const int pivot = dial_size / 2;

    lv_obj_t *face = lv_obj_create(root);
    lv_obj_set_size(face, dial_size, dial_size);
    /* Landscape puts the dial and the readout side by side: stacked, the dial
     * eats the height and the numbers fall off the bottom. */
    if (wide) {
        lv_obj_align(face, LV_ALIGN_LEFT_MID, 60, 0);
    } else {
        lv_obj_align(face, LV_ALIGN_CENTER, 0, -90);
    }
    lv_obj_set_style_radius(face, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(face, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(face, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(face, false);

    /* The rotating card. Everything on it is a child so one transform turns
     * the lot; ticks every 15 degrees rather than 5 because each is a live
     * object and the P4 has to redraw them several times a second. */
    s_dial = lv_obj_create(face);
    lv_obj_set_size(s_dial, dial_size, dial_size);
    lv_obj_center(s_dial);
    lv_obj_set_style_bg_opa(s_dial, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_dial, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_dial, 0, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_x(s_dial, pivot, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_y(s_dial, pivot, LV_PART_MAIN);
    lv_obj_set_scrollable(s_dial, false);

    for (int deg = 0; deg < 360; deg += 15) {
        bool major = (deg % 45) == 0;
        double a = (deg - 90) * M_PI / 180.0;
        int len;
        if (major) {
            if (wide) {
                len = 18;
            } else {
                len = 22;
            }
        } else if (wide) {
            len = 10;
        } else {
            len = 14;
        }
        int r = (pivot - 18) - len / 2;

        lv_obj_t *tick = lv_obj_create(s_dial);
        lv_obj_set_size(tick, 3, len);
        lv_obj_set_style_radius(tick, 1, LV_PART_MAIN);
        lv_obj_set_style_bg_color(tick, lv_color_hex(major ? OS_C_TEXT : OS_C_FAINT), LV_PART_MAIN);
        lv_obj_set_style_border_width(tick, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(tick, false);
        lv_obj_set_clickable(tick, false);
        lv_obj_align(tick, LV_ALIGN_CENTER, (int)(r * cos(a)), (int)(r * sin(a)));
        lv_obj_set_style_transform_pivot_x(tick, 1, LV_PART_MAIN);
        lv_obj_set_style_transform_pivot_y(tick, len / 2, LV_PART_MAIN);
        lv_obj_set_style_transform_rotation(tick, deg * 10, LV_PART_MAIN);
    }

    /* Cardinals, then the degree numbers between them — the markings belong on
     * the card so they turn with it. */
    const char *card[4] = {"N", "E", "S", "W"};
    const int card_r = wide ? 96 : 116;
    for (int i = 0; i < 4; i++) {
        double a = (i * 90 - 90) * M_PI / 180.0;
        lv_obj_t *l = lv_label_create(s_dial);
        lv_label_set_text(l, card[i]);
        lv_obj_set_style_text_font(l, wide ? &aether_display_20 : &aether_display_28, LV_PART_MAIN);
        lv_obj_set_style_text_color(l, lv_color_hex(i == 0 ? OS_C_BAD : OS_C_TEXT), LV_PART_MAIN);
        lv_obj_align(l, LV_ALIGN_CENTER, (int)(card_r * cos(a)), (int)(card_r * sin(a)));
    }
    const int deg_r = wide ? 106 : 128;
    for (int deg = 30; deg < 360; deg += 30) {
        if (deg % 90 == 0) {
            continue;               /* a cardinal already sits here */
        }
        double a = (deg - 90) * M_PI / 180.0;
        lv_obj_t *l = lv_label_create(s_dial);
        lv_label_set_text_fmt(l, "%d", deg);
        lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
        lv_obj_align(l, LV_ALIGN_CENTER, (int)(deg_r * cos(a)), (int)(deg_r * sin(a)));
    }

    /* The fixed pointer: it never moves, the card moves under it. */
    lv_obj_t *ptr = lv_obj_create(face);
    lv_obj_set_size(ptr, 4, wide ? 30 : 36);
    lv_obj_align(ptr, LV_ALIGN_TOP_MID, 0, -6);
    lv_obj_set_style_radius(ptr, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ptr, lv_color_hex(OS_C_BAD_FILL), LV_PART_MAIN);
    lv_obj_set_style_border_width(ptr, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(ptr, false);
    lv_obj_set_clickable(ptr, false);

    s_heading = lv_label_create(root);
    lv_obj_set_style_text_color(s_heading, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_heading, &aether_display_48, LV_PART_MAIN);
    if (wide) {
        lv_obj_align(s_heading, LV_ALIGN_RIGHT_MID, -80, -40);
    } else {
        lv_obj_align(s_heading, LV_ALIGN_CENTER, 0, 120);
    }
    lv_label_set_text(s_heading, "\xE2\x80\xA6");

    s_coords = lv_label_create(root);
    lv_obj_set_style_text_color(s_coords, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    if (wide) {
        lv_obj_align(s_coords, LV_ALIGN_RIGHT_MID, -80, 20);
    } else {
        lv_obj_align(s_coords, LV_ALIGN_CENTER, 0, 180);
    }
    lv_label_set_text(s_coords, "");

    s_alt = lv_label_create(root);
    lv_obj_set_style_text_color(s_alt, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    if (wide) {
        lv_obj_align(s_alt, LV_ALIGN_RIGHT_MID, -80, 50);
    } else {
        lv_obj_align(s_alt, LV_ALIGN_CENTER, 0, 210);
    }
    lv_label_set_text(s_alt, "");

    s_hint = lv_label_create(root);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_set_width(s_hint, LV_PCT(90));
    lv_label_set_long_mode(s_hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -64);
    lv_label_set_text(s_hint, "");

    /* build_face() runs again on rotation, so retire the previous ticker first --
     * otherwise every rotation leaves another one running. */
    if (s_timer) {
        lv_timer_delete(s_timer);
    }
    s_timer = lv_timer_create(update_cb, 150, NULL);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    svc_motion_release();
    svc_gnss_release();
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_dial = s_heading = s_hint = s_coords = s_alt = NULL;
}

static const os_app_t COMPASS_APP = {
    .id = "compass",
    .name = compass_name,
    .icon = AETHER_SYM_COMPASS,
    .color = 0xe5484d,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_compass_register(void)
{
    os_app_register(&COMPASS_APP);
}
