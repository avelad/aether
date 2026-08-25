/*
 * Compass app: magnetometer needle + heading, with an in-app calibration flow.
 *
 * Calibration ("Calibrate" button) collects magnetometer min/max while the user
 * rotates the device (figure-8) for a few seconds, then stores hard-iron offsets
 * (center) and soft-iron scale (half-range) per axis in NVS and applies them.
 *
 * NOTE (heading accuracy): heading = atan2(y, x) on the calibrated X/Y. Axis
 * mapping to the case and tilt compensation (using the accelerometer) still need
 * checking on real hardware — there is no board in CI.
 *
 * TODO(phase4, GPS): when the GPS app lands, show **altitude** here from the GNSS
 * fix (and optionally magnetic declination correction from position). Deferred —
 * the L76K driver / fix plumbing arrives in the Maps phase.
 */
#include "app_compass.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_timer.h"
#include "nvs.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_magcal.h"
#include "os_power.h"
#include "svc_gnss.h"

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
static const char *compass_name(void) { return T(T_NAME); }

static lv_obj_t   *s_dial;      /* the bezel: this is what turns */
static lv_obj_t   *s_heading;
static lv_obj_t   *s_coords;    /* only filled when there is a fix */
static lv_obj_t   *s_alt;
static lv_obj_t   *s_hint;
static lv_timer_t *s_timer;


static const char *cardinal(float heading_deg)
{
    static const char *dirs[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return dirs[(int)((heading_deg + 22.5f) / 45.0f) & 7];
}


static void update_cb(lv_timer_t *t)
{
    (void)t;
    float m[3] = {0, 0, 0};
    if (!board_read_mag(&m[0], &m[1], &m[2])) {
        /* A SENTENCE IS NOT A READOUT. aether_display_48 carries ASCII plus
         * five symbols and no accented Latin -- it is sized for "127° NW", not
         * for prose -- so "sin magnetometro" drew its accent through the 16 px
         * fallback: one glyph three sizes smaller than the rest of the line.
         * Body size is both the fix and the right typography. */
        lv_obj_set_style_text_font(s_heading, &aether_font_26, LV_PART_MAIN);
        lv_label_set_text(s_heading, T(T_NOMAG));
        return;
    }
    lv_obj_set_style_text_font(s_heading, &aether_display_48, LV_PART_MAIN);

    /* CALIBRATION IS NOT THIS APP'S JOB ANY MORE. It runs once in first-run
     * setup and again from Settings when it drifts, so the compass is simply
     * correct the first time it is opened instead of pointing at a wall until
     * somebody finds a button in here. See os_magcal. */
    float c[3];
    os_magcal_correct(m, c);
    /* FILTERED AS A VECTOR, NOT AS AN ANGLE.
     *
     * heading was atan2() of the raw reading every tick, so magnetometer noise
     * arrived on screen unattenuated -- the needle never settled, wandering a
     * couple of degrees with the device flat on a table.
     *
     * The smoothing is applied to x and y rather than to the heading, and that
     * is the whole trick: averaging degrees is wrong at the wrap, where 359
     * and 1 average to 180 and the needle flips south. A vector has no seam.
     *
     * 0.15 is roughly a half-second constant at this tick rate: enough to kill
     * the jitter, short enough that turning the device still feels immediate. */
    static float fx, fy;
    static bool  primed;
    if (!primed) { fx = c[0]; fy = c[1]; primed = true; }
    else {
        /* ADAPTIVE, BECAUSE ONE CONSTANT CANNOT DO BOTH JOBS. A fixed 0.15 cut
         * the wander without removing it, and simply lowering it would buy the
         * rest at the price of a needle that lags behind the device.
         *
         * So the constant follows the size of the change: a reading close to
         * where the filter already is looks like noise and is dragged in
         * slowly; one far away looks like the device actually turning and is
         * followed almost at once. `ref` normalises against field strength, so
         * this behaves the same in a strong field as in a weak one. */
        const float dx = c[0] - fx, dy = c[1] - fy;
        const float ref = sqrtf(fx * fx + fy * fy) + 1e-6f;
        const float rel = sqrtf(dx * dx + dy * dy) / ref;
        float a = rel * 2.0f;                 /* 5 % of field -> 0.10 */
        if (a < 0.03f) a = 0.03f;             /* never fully frozen */
        if (a > 0.60f) a = 0.60f;             /* a real turn arrives fast */
        fx += a * dx;
        fy += a * dy;
    }

    float heading = atan2f(fy, fx) * 180.0f / (float)M_PI;
    if (heading < 0) heading += 360.0f;

    /* The bezel turns and the pointer stays put -- that is what a real compass
     * does, and it is the only way the number under the pointer is the heading
     * you are actually facing. Negative because the card counter-rotates. */
    lv_obj_set_style_transform_rotation(s_dial, (int32_t)(-heading * 10.0f),
                                        LV_PART_MAIN);

    /* AND THE NUMBER HOLDS STILL. Even filtered, a heading sitting on a
     * boundary rounds to two different integers on consecutive ticks, so the
     * readout flickers between 181 and 182 while nothing moves. The shown
     * value only changes once the filtered heading is more than a degree and a
     * half away from it -- through the short way round, so the wrap is not a
     * jump of 359. */
    static float shown = -1.0f;
    float delta = heading - shown;
    if (delta > 180.0f)  delta -= 360.0f;
    if (delta < -180.0f) delta += 360.0f;
    if (shown < 0.0f || fabsf(delta) > 2.5f) shown = heading;

    char buf[32];
    snprintf(buf, sizeof(buf), "%3.0f\xC2\xB0 %s", (double)shown, cardinal(shown));
    lv_label_set_text(s_heading, buf);

    /* Position is a bonus, not a requirement: the compass works with no GNSS
     * at all, and simply says nothing when there is no fix. */
    gnss_state_t g;
    svc_gnss_state(&g);
    if (s_coords && g.valid) {
        char c[64];
        snprintf(c, sizeof(c), "%.5f\xC2\xB0 %c   %.5f\xC2\xB0 %c",
                 g.lat < 0 ? -g.lat : g.lat, g.lat < 0 ? 'S' : 'N',
                 g.lon < 0 ? -g.lon : g.lon, g.lon < 0 ? 'W' : 'E');
        lv_label_set_text(s_coords, c);
        if (s_alt) lv_label_set_text_fmt(s_alt, "%d m", (int)g.altitude_m);
    } else if (s_coords) {
        lv_label_set_text(s_coords, "");
        if (s_alt) lv_label_set_text(s_alt, "");
    }
}

static lv_obj_t *s_croot;
static bool      s_was_wide;

static void build_face(lv_obj_t *root);

/* Rotation arrives as a resize of the app root; the dial moves from centred to
 * a left-hand column, so it has to be rebuilt rather than reflowed. */
static void on_resize(lv_event_t *ev)
{
    (void)ev;
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_croot) return;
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
    /* This app reads the IMU, so it says so: with rotation locked the sensor
     * is otherwise asleep. See os_power.h. */
    os_power_imu_hold();
    s_croot = root;
    s_was_wide = lv_display_get_horizontal_resolution(NULL) >
                 lv_display_get_vertical_resolution(NULL);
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


    lv_obj_t *face = lv_obj_create(root);
    lv_obj_set_size(face, 300, 300);
    /* Landscape puts the dial and the readout side by side: stacked, the dial
     * eats the height and the numbers fall off the bottom. */
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    if (wide) lv_obj_align(face, LV_ALIGN_LEFT_MID, 40, 0);
    else      lv_obj_align(face, LV_ALIGN_CENTER, 0, -110);
    lv_obj_set_style_radius(face, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(face, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(face, 0, LV_PART_MAIN);
    lv_obj_remove_flag(face, LV_OBJ_FLAG_SCROLLABLE);

    /* The rotating card. Everything on it is a child so one transform turns
     * the lot; ticks every 15 degrees rather than 5 because each is a live
     * object and the P4 has to redraw them several times a second. */
    s_dial = lv_obj_create(face);
    lv_obj_set_size(s_dial, 300, 300);
    lv_obj_center(s_dial);
    lv_obj_set_style_bg_opa(s_dial, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_dial, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_dial, 0, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_x(s_dial, 150, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_y(s_dial, 150, LV_PART_MAIN);
    lv_obj_remove_flag(s_dial, LV_OBJ_FLAG_SCROLLABLE);

    for (int deg = 0; deg < 360; deg += 15) {
        bool major = (deg % 45) == 0;
        double a = (deg - 90) * M_PI / 180.0;
        int len = major ? 18 : 10;
        int r = 132 - len / 2;

        lv_obj_t *tick = lv_obj_create(s_dial);
        lv_obj_set_size(tick, 3, len);
        lv_obj_set_style_radius(tick, 1, LV_PART_MAIN);
        lv_obj_set_style_bg_color(tick, lv_color_hex(major ? 0xe6edf3 : 0x6b7480),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_width(tick, 0, LV_PART_MAIN);
        lv_obj_remove_flag(tick, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(tick, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(tick, LV_ALIGN_CENTER, (int)(r * cos(a)), (int)(r * sin(a)));
        lv_obj_set_style_transform_pivot_x(tick, 1, LV_PART_MAIN);
        lv_obj_set_style_transform_pivot_y(tick, len / 2, LV_PART_MAIN);
        lv_obj_set_style_transform_rotation(tick, deg * 10, LV_PART_MAIN);
    }

    /* Cardinals, then the degree numbers between them — the markings belong on
     * the card so they turn with it. */
    const char *card[4] = {"N", "E", "S", "W"};
    for (int i = 0; i < 4; i++) {
        double a = (i * 90 - 90) * M_PI / 180.0;
        lv_obj_t *l = lv_label_create(s_dial);
        lv_label_set_text(l, card[i]);
        lv_obj_set_style_text_font(l, &aether_display_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(l, lv_color_hex(i == 0 ? 0xe5484d : 0xe6edf3),
                                    LV_PART_MAIN);
        lv_obj_align(l, LV_ALIGN_CENTER, (int)(96 * cos(a)), (int)(96 * sin(a)));
    }
    for (int deg = 30; deg < 360; deg += 30) {
        if (deg % 90 == 0) continue;               /* a cardinal already sits here */
        double a = (deg - 90) * M_PI / 180.0;
        lv_obj_t *l = lv_label_create(s_dial);
        lv_label_set_text_fmt(l, "%d", deg);
        lv_obj_set_style_text_color(l, lv_color_hex(0x8a949e), LV_PART_MAIN);
        lv_obj_align(l, LV_ALIGN_CENTER, (int)(106 * cos(a)), (int)(106 * sin(a)));
    }

    /* The fixed pointer: it never moves, the card moves under it. */
    lv_obj_t *ptr = lv_obj_create(face);
    lv_obj_set_size(ptr, 4, 30);
    lv_obj_align(ptr, LV_ALIGN_TOP_MID, 0, -6);
    lv_obj_set_style_radius(ptr, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ptr, lv_color_hex(0xe5484d), LV_PART_MAIN);
    lv_obj_set_style_border_width(ptr, 0, LV_PART_MAIN);
    lv_obj_remove_flag(ptr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(ptr, LV_OBJ_FLAG_CLICKABLE);

    s_heading = lv_label_create(root);
    lv_obj_set_style_text_color(s_heading, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_heading, &aether_display_48, LV_PART_MAIN);
    if (wide) lv_obj_align(s_heading, LV_ALIGN_RIGHT_MID, -60, -40);
    else      lv_obj_align(s_heading, LV_ALIGN_CENTER, 0, 80);
    lv_label_set_text(s_heading, "\xE2\x80\xA6");

    s_coords = lv_label_create(root);
    lv_obj_set_style_text_color(s_coords, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
    if (wide) lv_obj_align(s_coords, LV_ALIGN_RIGHT_MID, -60, 20);
    else      lv_obj_align(s_coords, LV_ALIGN_CENTER, 0, 140);
    lv_label_set_text(s_coords, "");

    s_alt = lv_label_create(root);
    lv_obj_set_style_text_color(s_alt, lv_color_hex(0x8a949e), LV_PART_MAIN);
    if (wide) lv_obj_align(s_alt, LV_ALIGN_RIGHT_MID, -60, 50);
    else      lv_obj_align(s_alt, LV_ALIGN_CENTER, 0, 170);
    lv_label_set_text(s_alt, "");

    s_hint = lv_label_create(root);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -64);
    lv_label_set_text(s_hint, "");

    /* build_face() runs again on rotation, so retire the old ticker first --
     * otherwise every rotation leaves another one running. */
    if (s_timer) lv_timer_delete(s_timer);
    s_timer = lv_timer_create(update_cb, 150, NULL);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    os_power_imu_release();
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

void app_compass_register(void) { os_app_register(&COMPASS_APP); }
