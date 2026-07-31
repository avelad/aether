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
#include "svc_gnss.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CAL_DURATION_US (15 * 1000000LL)

/* This app owns its strings; the OS only tells it the language. */
enum { T_NAME, T_CAL, T_ROTATE, T_CALIBRATED, T_NOMAG, T_COUNT };
static const char *const STR[OS_LANG_COUNT][T_COUNT] = {
    [OS_LANG_EN] = {[T_NAME] = "Compass", [T_CAL] = "Calibrate", [T_ROTATE] = "Rotate in a figure-8",
                    [T_CALIBRATED] = "Calibrated", [T_NOMAG] = "no magnetometer"},
    [OS_LANG_ES] = {[T_NAME] = "Brújula", [T_CAL] = "Calibrar", [T_ROTATE] = "Gira en forma de 8",
                    [T_CALIBRATED] = "Calibrado", [T_NOMAG] = "sin magnetómetro"},
    [OS_LANG_FR] = {[T_NAME] = "Boussole", [T_CAL] = "Étalonner", [T_ROTATE] = "Tournez en forme de 8",
                    [T_CALIBRATED] = "Étalonné", [T_NOMAG] = "pas de magnétomètre"},
    [OS_LANG_DE] = {[T_NAME] = "Kompass", [T_CAL] = "Kalibrieren", [T_ROTATE] = "In einer 8 drehen",
                    [T_CALIBRATED] = "Kalibriert", [T_NOMAG] = "kein Magnetometer"},
    [OS_LANG_IT] = {[T_NAME] = "Bussola", [T_CAL] = "Calibra", [T_ROTATE] = "Ruota a forma di 8",
                    [T_CALIBRATED] = "Calibrato", [T_NOMAG] = "nessun magnetometro"},
    [OS_LANG_PT] = {[T_NAME] = "Bússola", [T_CAL] = "Calibrar", [T_ROTATE] = "Gire em forma de 8",
                    [T_CALIBRATED] = "Calibrado", [T_NOMAG] = "sem magnetómetro"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *compass_name(void) { return T(T_NAME); }

static lv_obj_t   *s_dial;      /* the bezel: this is what turns */
static lv_obj_t   *s_heading;
static lv_obj_t   *s_coords;    /* only filled when there is a fix */
static lv_obj_t   *s_alt;
static lv_obj_t   *s_hint;
static lv_obj_t   *s_cal_btn;
static lv_timer_t *s_timer;

static float s_offset[3] = {0, 0, 0};
static float s_scale[3]  = {1, 1, 1};

static bool    s_calibrating;
static int64_t s_cal_end_us;
static float   s_min[3], s_max[3];

static void cal_load(void)
{
    nvs_handle_t h;
    if (nvs_open("compass", NVS_READONLY, &h) != ESP_OK) return;
    float buf[6];
    size_t len = sizeof(buf);
    if (nvs_get_blob(h, "cal", buf, &len) == ESP_OK && len == sizeof(buf)) {
        memcpy(s_offset, buf, sizeof(s_offset));
        memcpy(s_scale, buf + 3, sizeof(s_scale));
    }
    nvs_close(h);
}

static void cal_save(void)
{
    nvs_handle_t h;
    if (nvs_open("compass", NVS_READWRITE, &h) != ESP_OK) return;
    float buf[6];
    memcpy(buf, s_offset, sizeof(s_offset));
    memcpy(buf + 3, s_scale, sizeof(s_scale));
    nvs_set_blob(h, "cal", buf, sizeof(buf));
    nvs_commit(h);
    nvs_close(h);
}

static const char *cardinal(float heading_deg)
{
    static const char *dirs[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return dirs[(int)((heading_deg + 22.5f) / 45.0f) & 7];
}

static void cal_start(lv_event_t *e)
{
    (void)e;
    s_calibrating = true;
    s_cal_end_us = esp_timer_get_time() + CAL_DURATION_US;
    for (int i = 0; i < 3; i++) { s_min[i] = 1e9f; s_max[i] = -1e9f; }
    lv_obj_add_state(s_cal_btn, LV_STATE_DISABLED);
    lv_label_set_text(s_hint, T(T_ROTATE));
}

static void cal_finish(void)
{
    for (int i = 0; i < 3; i++) {
        s_offset[i] = (s_max[i] + s_min[i]) * 0.5f;
        float half = (s_max[i] - s_min[i]) * 0.5f;
        s_scale[i] = (half > 1e-3f) ? half : 1.0f;
    }
    cal_save();
    s_calibrating = false;
    lv_obj_remove_state(s_cal_btn, LV_STATE_DISABLED);
    lv_label_set_text(s_hint, T(T_CALIBRATED));
}

static void update_cb(lv_timer_t *t)
{
    (void)t;
    float m[3] = {0, 0, 0};
    if (!board_read_mag(&m[0], &m[1], &m[2])) {
        lv_label_set_text(s_heading, T(T_NOMAG));
        return;
    }

    if (s_calibrating) {
        for (int i = 0; i < 3; i++) {
            if (m[i] < s_min[i]) s_min[i] = m[i];
            if (m[i] > s_max[i]) s_max[i] = m[i];
        }
        int64_t left = (s_cal_end_us - esp_timer_get_time()) / 1000000LL;
        if (left <= 0) { cal_finish(); }
        else {
            char b[64];
            snprintf(b, sizeof(b), "%s  %llds", T(T_ROTATE), (long long)left);
            lv_label_set_text(s_hint, b);
        }
        return;
    }

    float x = (m[0] - s_offset[0]) / s_scale[0];
    float y = (m[1] - s_offset[1]) / s_scale[1];
    float heading = atan2f(y, x) * 180.0f / (float)M_PI;
    if (heading < 0) heading += 360.0f;

    /* The bezel turns and the pointer stays put -- that is what a real compass
     * does, and it is the only way the number under the pointer is the heading
     * you are actually facing. Negative because the card counter-rotates. */
    lv_obj_set_style_transform_rotation(s_dial, (int32_t)(-heading * 10.0f),
                                        LV_PART_MAIN);

    char buf[32];
    snprintf(buf, sizeof(buf), "%3.0f\xC2\xB0 %s", (double)heading, cardinal(heading));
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

    cal_load();
    s_calibrating = false;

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

    s_cal_btn = lv_button_create(root);
    if (wide) lv_obj_align(s_cal_btn, LV_ALIGN_BOTTOM_RIGHT, -60, -16);
    else      lv_obj_align(s_cal_btn, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_add_event_cb(s_cal_btn, cal_start, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cb_lbl = lv_label_create(s_cal_btn);
    lv_label_set_text(cb_lbl, T(T_CAL));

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
    svc_gnss_release();
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_dial = s_heading = s_hint = s_cal_btn = s_coords = s_alt = NULL;
    s_calibrating = false;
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
