/*
 * Compass app. Reads the magnetometer via board_read_mag() and rotates a needle.
 *
 * NOTE: heading = atan2(y, x) with no calibration or tilt compensation yet — the
 * axis mapping, hard/soft-iron calibration and accel-based tilt correction are a
 * tuning task on real hardware (there's no board attached in CI). The UI and the
 * sensor path are wired; the numbers become trustworthy after calibration.
 */
#include "app_compass.h"

#include <math.h>
#include <stdio.h>

#include "board.h"
#include "os_core.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static lv_obj_t   *s_needle;
static lv_obj_t   *s_heading;
static lv_timer_t *s_timer;

static const char *cardinal(float heading_deg)
{
    static const char *dirs[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    int idx = (int)((heading_deg + 22.5f) / 45.0f) & 7;
    return dirs[idx];
}

static void update_cb(lv_timer_t *t)
{
    (void)t;
    float mx = 0, my = 0, mz = 0;
    if (!board_read_mag(&mx, &my, &mz)) {
        lv_label_set_text(s_heading, "no magnetometer");
        return;
    }

    float heading = atan2f(my, mx) * 180.0f / (float)M_PI;
    if (heading < 0) heading += 360.0f;

    lv_obj_set_style_transform_rotation(s_needle, (int32_t)(heading * 10.0f),
                                        LV_PART_MAIN);

    char buf[32];
    snprintf(buf, sizeof(buf), "%3.0f\xC2\xB0  %s", (double)heading,
             cardinal(heading));
    lv_label_set_text(s_heading, buf);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_t *face = lv_obj_create(root);
    lv_obj_set_size(face, 300, 300);
    lv_obj_align(face, LV_ALIGN_CENTER, 0, -20);
    lv_obj_set_style_radius(face, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(face, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_color(face, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_width(face, 3, LV_PART_MAIN);
    lv_obj_remove_flag(face, LV_OBJ_FLAG_SCROLLABLE);

    const char  *marks[4] = {"N", "E", "S", "W"};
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
    lv_obj_align(s_heading, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_label_set_text(s_heading, "\xE2\x80\xA6");

    s_timer = lv_timer_create(update_cb, 150, NULL);
}

static void on_destroy(void)
{
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_needle = NULL;
    s_heading = NULL;
}

static const os_app_t COMPASS_APP = {
    .id = "compass",
    .name = "Compass",
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_compass_register(void) { os_app_register(&COMPASS_APP); }
