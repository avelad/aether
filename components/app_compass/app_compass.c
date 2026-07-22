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

#include "aether_icons.h"
#include "board.h"
#include "esp_timer.h"
#include "nvs.h"
#include "os_core.h"
#include "os_i18n.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CAL_DURATION_US (15 * 1000000LL)

/* This app owns its strings; the OS only tells it the language. */
enum { T_NAME, T_CAL, T_ROTATE, T_CALIBRATED, T_NOMAG, T_COUNT };
static const char *const STR[OS_LANG_COUNT][T_COUNT] = {
    [OS_LANG_EN] = {"Compass", "Calibrate", "Rotate in a figure-8",
                    "Calibrated", "no magnetometer"},
    [OS_LANG_ES] = {"Brújula", "Calibrar", "Gira en forma de 8",
                    "Calibrado", "sin magnetómetro"},
    [OS_LANG_FR] = {"Boussole", "Étalonner", "Tournez en forme de 8",
                    "Étalonné", "pas de magnétomètre"},
    [OS_LANG_DE] = {"Kompass", "Kalibrieren", "In einer 8 drehen",
                    "Kalibriert", "kein Magnetometer"},
    [OS_LANG_IT] = {"Bussola", "Calibra", "Ruota a forma di 8",
                    "Calibrato", "nessun magnetometro"},
    [OS_LANG_PT] = {"Bússola", "Calibrar", "Gire em forma de 8",
                    "Calibrado", "sem magnetómetro"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *compass_name(void) { return T(T_NAME); }

static lv_obj_t   *s_needle;
static lv_obj_t   *s_heading;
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

    lv_obj_set_style_transform_rotation(s_needle, (int32_t)(heading * 10.0f),
                                        LV_PART_MAIN);
    char buf[32];
    snprintf(buf, sizeof(buf), "%3.0f\xC2\xB0  %s", (double)heading, cardinal(heading));
    lv_label_set_text(s_heading, buf);
}

static void on_create(lv_obj_t *root)
{
    cal_load();
    s_calibrating = false;

    lv_obj_t *face = lv_obj_create(root);
    lv_obj_set_size(face, 300, 300);
    lv_obj_align(face, LV_ALIGN_CENTER, 0, -30);
    lv_obj_set_style_radius(face, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(face, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_color(face, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_width(face, 3, LV_PART_MAIN);
    lv_obj_remove_flag(face, LV_OBJ_FLAG_SCROLLABLE);

    const char      *marks[4] = {"N", "E", "S", "W"};
    const lv_align_t at[4] = {LV_ALIGN_TOP_MID, LV_ALIGN_RIGHT_MID,
                              LV_ALIGN_BOTTOM_MID, LV_ALIGN_LEFT_MID};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *m = lv_label_create(face);
        lv_label_set_text(m, marks[i]);
        lv_obj_set_style_text_color(m, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
        lv_obj_align(m, at[i], 0, 0);
    }

    s_needle = lv_obj_create(face);
    lv_obj_set_size(s_needle, 8, 200);
    lv_obj_center(s_needle);
    lv_obj_set_style_radius(s_needle, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_needle, lv_color_hex(0xe5484d), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_needle, 0, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_x(s_needle, 4, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_y(s_needle, 100, LV_PART_MAIN);
    lv_obj_remove_flag(s_needle, LV_OBJ_FLAG_SCROLLABLE);

    s_heading = lv_label_create(root);
    lv_obj_set_style_text_color(s_heading, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_align(s_heading, LV_ALIGN_CENTER, 0, 150);
    lv_label_set_text(s_heading, "\xE2\x80\xA6");

    s_cal_btn = lv_button_create(root);
    lv_obj_align(s_cal_btn, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_add_event_cb(s_cal_btn, cal_start, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cb_lbl = lv_label_create(s_cal_btn);
    lv_label_set_text(cb_lbl, T(T_CAL));

    s_hint = lv_label_create(root);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -64);
    lv_label_set_text(s_hint, "");

    s_timer = lv_timer_create(update_cb, 150, NULL);
}

static void on_destroy(void)
{
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_needle = s_heading = s_hint = s_cal_btn = NULL;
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
