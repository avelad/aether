/*
 * Level app: a spirit level on the IMU's gravity.
 *
 * GRAVITY COMES FROM svc_motion, not from the accelerometer directly: the
 * filtered "up" of the same fusion the Compass reads, in the same frame
 * board_read_motion() reports (the accelerometer's own, so every sign below is
 * what it was). The gyro carries the attitude through a jolt and gravity pulls
 * it back, which is steadier than a low-pass on raw samples -- that has to
 * choose between shivering and lagging.
 *
 * Two views, picked by which way the case is facing, the way iOS does it:
 *
 *   flat    (screen up or down) — a bubble in a ring; both axes at once, for
 *                                 levelling a table or a shelf you can set the
 *                                 device down on.
 *   surface (held upright)      — a horizon line that rotates with the case,
 *                                 for putting an edge against a frame or a wall.
 *
 * The degrees always sit in the middle of the screen, in both views. The
 * background turns green once the reading has held at 0 for a full second: the
 * dwell is deliberate, because gravity is noisy enough that an instantaneous
 * test flashes green as you sweep past level — exactly the moment you must not
 * trust it.
 *
 * AXES, MEASURED ON V1 AGAINST REAL GRAVITY. svc_motion's `up` is
 * the true up vector in the board frame, and that frame is +X = the top edge in
 * portrait, +Y = the right edge, +Z = INTO the glass -- the same frame Compass
 * reads its bearing in -- not x right, y up, z out, which sends the bubble
 * DOWN with the right edge raised and LEFT with the top raised, and the
 * horizon the wrong way for a lean. Everything is projected onto the SCREEN, by the rotation the
 * display actually applies, before any of it is used: see screen_axes().
 */
#include "app_level.h"

#include <math.h>
#include <stdio.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "esp_timer.h"
#include "nvs.h"
#include "os_core.h"
#include "os_palette.h"
#include "os_ui.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_power.h"
#include "svc_motion.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define RAD2DEG (180.0f / (float)M_PI)

/* How long the reading must hold at zero before the screen commits to green. */
#define LEVEL_DWELL_US (1000 * 1000LL)
/* Displayed to the nearest degree, so "shows 0" is anything under half of one. */
#define LEVEL_EPS_DEG 0.5f

/* Flat view above this |z|, surface view below — with a gap between the two
 * thresholds so a device held near the boundary does not swap between two
 * entirely different screens several times a second. */
#define FLAT_ENTER 0.82f
#define FLAT_EXIT  0.74f

/* Screen travel per degree of lean, for the surface view's line. Set so the
 * line leaves the screen at roughly the same angle the view itself gives up. */
#define PITCH_PX_PER_DEG 13

#include "app_level_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *level_name(void)
{
    return T(T_NAME);
}

/* Palette. The green is iOS's, because this is the one screen where the colour
 * *is* the readout and a muddy green reads as "nearly". */
#define COL_BG      OS_C_BG
#define COL_FILL    OS_C_SHEET
#define COL_EDGE    0x8b949e
#define COL_GREEN   0x30d158
#define COL_GREEN_F 0x26bd4b

static lv_obj_t *s_root;
static lv_obj_t *s_plane;      /* surface view: the tilting half-plane      */
static lv_obj_t *s_edge;       /* its bright top edge — the horizon itself  */
static lv_obj_t *s_ref_l;      /* the two fixed marks the horizon aims for  */
static lv_obj_t *s_ref_r;
static lv_obj_t *s_ring;       /* flat view: the fixed target ring          */
static lv_obj_t *s_bubble;     /* flat view: the bubble that moves          */
static lv_obj_t *s_deg;        /* the number, always dead centre            */
static lv_obj_t *s_hint;
static lv_timer_t *s_timer;

/* Gravity, as svc_motion last reported it: a unit vector, already filtered. */
static float s_ax, s_ay, s_az;
static bool s_flat = true;
static bool s_green;
static int64_t s_zero_since_us;

/* Tap-to-zero. An IMU is soldered to a board inside a case; a couple of degrees
 * of mounting offset is normal, and without this the app would read 2 degrees on
 * a surface a real level calls flat, and never go green. */
static float s_off_flat_x, s_off_flat_y, s_off_surface;
static bool s_zeroed;

static float clampf(float v, float lo, float hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static void zero_load(void)
{
    nvs_handle_t h;
    if (nvs_open("level", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    float buf[3];
    size_t len = sizeof(buf);
    if (nvs_get_blob(h, "zero", buf, &len) == ESP_OK && len == sizeof(buf)) {
        s_off_flat_x = buf[0];
        s_off_flat_y = buf[1];
        s_off_surface = buf[2];
        s_zeroed = (buf[0] != 0.0f || buf[1] != 0.0f || buf[2] != 0.0f);
    }
    nvs_close(h);
}

static void zero_save(void)
{
    nvs_handle_t h;
    if (nvs_open("level", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    float buf[3] = {s_off_flat_x, s_off_flat_y, s_off_surface};
    nvs_set_blob(h, "zero", buf, sizeof(buf));
    nvs_commit(h);
    nvs_close(h);
}

/* A board-frame vector (X top edge, Y right edge, in portrait) as seen on the
 * screen: its component to the right and toward the top, for the rotation the
 * display applies. MEASURED: at 90 the top of the screen is the board's -Y and
 * its right is +X -- the same rule Compass corrects its bearing by. */
static void screen_axes(float bx, float by, float *right, float *top)
{
    const float a = (float)os_ui_rotation_applied() / RAD2DEG;
    const float c = cosf(a);
    const float s = sinf(a);
    *top = bx * c - by * s;
    *right = bx * s + by * c;
}

/* The angles both views are built from. Returns false when there is no IMU. */
static bool read_angles(float *out_flat_tilt, float *out_dx, float *out_dy, float *out_roll, float *out_pitch)
{
    motion_state_t st;
    svc_motion_get(&st);
    if (!st.imu || !st.attitude_valid) {
        return false;
    }
    s_ax = st.up[0];
    s_ay = st.up[1];
    s_az = st.up[2];

    float n = sqrtf(s_ax * s_ax + s_ay * s_ay + s_az * s_az);
    if (n < 0.1f) {
        return false;         /* free fall, or a sensor that gave up */
    }
    float nx = s_ax / n;
    float ny = s_ay / n;
    float nz = s_az / n;

    /* Which view. Hysteresis, so the boundary is sticky. */
    float az_abs = fabsf(nz);
    if (s_flat) {
        if (az_abs < FLAT_EXIT) {
            s_flat = false;
        }
    } else {
        if (az_abs > FLAT_ENTER) {
            s_flat = true;
        }
    }

    /* Flat: how far off horizontal, and which way the bubble runs. The bubble
     * rises to the HIGH side, and `up` leans toward the high side, so it moves
     * with up's on-screen component. The zero offsets are kept in the BOARD
     * frame (tap_cb), so they are removed before the projection and survive a
     * change of rotation. Verified: right edge raised, bubble right; top edge
     * raised, bubble up. */
    *out_flat_tilt = acosf(clampf(az_abs, 0.0f, 1.0f)) * RAD2DEG;
    float r_right;
    float r_top;
    screen_axes(nx - s_off_flat_x, ny - s_off_flat_y, &r_right, &r_top);
    *out_dx = r_right;
    *out_dy = r_top;

    /* Surface: rotation of the case about the screen normal, folded to the
     * nearest quarter turn so portrait and landscape both read 0 -- you should
     * be able to lay any edge against a shelf. Turned clockwise, `up` swings
     * left on the screen, so the angle is negative and the horizon, drawn
     * rotated by it, stays level with the world. Verified at -33 degrees. */
    float right;
    float top;
    screen_axes(nx, ny, &right, &top);
    float roll = atan2f(right, top) * RAD2DEG;
    roll -= 90.0f * roundf(roll / 90.0f);
    *out_roll = roll - s_off_surface;

    /* ...and how far it leans toward or away from you, which is the other thing
     * a surface can be out by. It slides the horizon: screen tipped to face the
     * floor (`up` into the glass) shows more ground, as an attitude indicator
     * does. Out of the glass is -Z. */
    *out_pitch = asinf(clampf(-nz, -1.0f, 1.0f)) * RAD2DEG;
    return true;
}

static void paint(bool green)
{
    if (s_green == green) {
        return;
    }
    s_green = green;
    lv_obj_set_style_bg_color(s_root, lv_color_hex(green ? COL_GREEN : COL_BG), LV_PART_MAIN);
    if (s_plane) {
        lv_obj_set_style_bg_color(s_plane, lv_color_hex(green ? COL_GREEN_F : COL_FILL), LV_PART_MAIN);
    }
    if (s_bubble) {
        lv_obj_set_style_bg_color(s_bubble, lv_color_hex(green ? COL_GREEN_F : COL_FILL), LV_PART_MAIN);
    }
    /* A short tick the instant it commits, so you can read a level you are
     * holding against something above your head. */
    if (green) {
        os_haptic_click();
    }
}

static void update_cb(lv_timer_t *t)
{
    (void)t;
    float tilt;
    float dx;
    float dy;
    float roll;
    float pitch;
    if (!read_angles(&tilt, &dx, &dy, &roll, &pitch)) {
        lv_label_set_text(s_deg, T(T_NOSENSOR));
        /* Prose, so it needs the UI face: Montserrat has no accents, and this
         * string carries one in four of the six languages. */
        lv_obj_set_style_text_font(s_deg, &aether_font_16, LV_PART_MAIN);
        return;
    }

    int32_t w = lv_obj_get_width(s_root);
    int32_t h = lv_obj_get_height(s_root);
    float shown;

    if (s_flat) {
        lv_obj_set_hidden(s_plane, true);
        lv_obj_set_hidden(s_ref_l, true);
        lv_obj_set_hidden(s_ref_r, true);
        lv_obj_set_hidden(s_ring, false);
        lv_obj_set_hidden(s_bubble, false);

        /* A g of lean per full deflection would need the device on its side;
         * scale so a few degrees is a visible move, then stop at the ring. */
        int32_t reach = (w < h ? w : h) / 2 - 40;
        int32_t bx = (int32_t)clampf(dx * 6.0f * reach, -reach, reach);
        int32_t by = (int32_t)clampf(-dy * 6.0f * reach, -reach, reach);
        lv_obj_align(s_bubble, LV_ALIGN_CENTER, bx, by);
        shown = tilt;
    } else {
        lv_obj_set_hidden(s_plane, false);
        lv_obj_set_hidden(s_ref_l, false);
        lv_obj_set_hidden(s_ref_r, false);
        lv_obj_set_hidden(s_ring, true);
        lv_obj_set_hidden(s_bubble, true);

        int32_t dy_px = (int32_t)clampf(pitch * PITCH_PX_PER_DEG, (float)-h / 2.0f, (float)h / 2.0f);
        lv_obj_align(s_plane, LV_ALIGN_TOP_MID, 0, h / 2 + dy_px);
        lv_obj_set_style_transform_rotation(s_plane, (int32_t)(roll * 10.0f), LV_PART_MAIN);
        shown = roll;
    }

    /* Zero is the whole point, so give it the sign-free spelling. */
    char buf[16];
    int deg = (int)lroundf(shown);
    snprintf(buf, sizeof(buf), "%d\xC2\xB0", deg == 0 ? 0 : deg);
    lv_label_set_text(s_deg, buf);
    lv_obj_set_style_text_font(s_deg, &aether_display_48, LV_PART_MAIN);

    /* Green only after it has *stayed* level for a second, and it tracks the
     * number on screen rather than the line's position: in the surface view the
     * rotation can be zero while the case leans, which parks the horizon away
     * from its marks. Deliberate — a colour that disagreed with the digits would
     * be worse than one that ignores the lean, and the lean is still visible as
     * the line's height. See docs/apps/README.md. */
    int64_t now = esp_timer_get_time();
    if (fabsf(shown) < LEVEL_EPS_DEG) {
        if (s_zero_since_us == 0) {
            s_zero_since_us = now;
        }
        paint(now - s_zero_since_us >= LEVEL_DWELL_US);
    } else {
        s_zero_since_us = 0;
        paint(false);
    }
}

/* Tap anywhere: adopt the current attitude as zero, or drop it if already
 * zeroed. Both views share the gesture, each keeps its own offset. */
static void tap_cb(lv_event_t *e)
{
    (void)e;
    if (s_zeroed) {
        s_off_flat_x = s_off_flat_y = s_off_surface = 0.0f;
        s_zeroed = false;
    } else {
        float n = sqrtf(s_ax * s_ax + s_ay * s_ay + s_az * s_az);
        if (n < 0.1f) {
            return;
        }
        s_off_flat_x = s_ax / n;
        s_off_flat_y = s_ay / n;
        float right;
        float top;
        screen_axes(s_ax / n, s_ay / n, &right, &top);
        float roll = atan2f(right, top) * RAD2DEG;
        s_off_surface = roll - 90.0f * roundf(roll / 90.0f);
        s_zeroed = true;
    }
    zero_save();
    os_haptic_tick();
    lv_label_set_text(s_hint, T(s_zeroed ? T_ZEROED : T_TAP_ZERO));
    s_zero_since_us = 0;
    paint(false);
}

static void build_face(lv_obj_t *root)
{
    int32_t w = lv_display_get_horizontal_resolution(NULL);
    int32_t h = lv_display_get_vertical_resolution(NULL);

    lv_obj_set_style_bg_color(root, lv_color_hex(COL_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
    lv_obj_set_clickable(root, true);
    lv_obj_add_event_cb(root, tap_cb, LV_EVENT_CLICKED, NULL);
    s_green = false;

    /* --- surface view -------------------------------------------------- */
    /* Oversized on purpose: it pivots about its own top-centre, and at the 45
     * degrees where this view hands over to the flat one, a screen-sized rect
     * would swing its corners into frame. */
    int32_t pw = (int32_t)(w * 2.6f);
    int32_t ph = (int32_t)(h * 1.8f);
    s_plane = lv_obj_create(root);
    lv_obj_set_size(s_plane, pw, ph);
    lv_obj_set_style_bg_color(s_plane, lv_color_hex(COL_FILL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_plane, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_plane, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_plane, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_plane, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_plane, false);
    lv_obj_set_clickable(s_plane, false);
    lv_obj_set_style_transform_pivot_x(s_plane, pw / 2, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_y(s_plane, 0, LV_PART_MAIN);
    lv_obj_align(s_plane, LV_ALIGN_TOP_MID, 0, h / 2);

    s_edge = lv_obj_create(s_plane);
    lv_obj_set_size(s_edge, pw, 5);
    lv_obj_align(s_edge, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(s_edge, lv_color_hex(COL_EDGE), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_edge, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_edge, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_edge, false);
    lv_obj_set_clickable(s_edge, false);

    /* The target: two fixed marks the horizon has to meet. Without them a
     * level line and a line that merely happens to be near the middle look
     * identical. */
    for (int i = 0; i < 2; i++) {
        lv_obj_t *m = lv_obj_create(root);
        lv_obj_set_size(m, w / 7, 9);
        lv_obj_set_style_bg_color(m, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
        lv_obj_set_style_border_width(m, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(m, 4, LV_PART_MAIN);
        lv_obj_set_scrollable(m, false);
        lv_obj_set_clickable(m, false);
        lv_obj_align(m, i ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, i ? -28 : 28, 0);
        if (i) {
            s_ref_r = m;
        } else {
            s_ref_l = m;
        }
    }

    /* --- flat view ------------------------------------------------------ */
    int32_t ring = (w < h ? w : h) * 5 / 9;
    s_ring = lv_obj_create(root);
    lv_obj_set_size(s_ring, ring, ring);
    lv_obj_center(s_ring);
    lv_obj_set_style_radius(s_ring, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ring, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_ring, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_ring, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(s_ring, false);
    lv_obj_set_clickable(s_ring, false);

    s_bubble = lv_obj_create(root);
    lv_obj_set_size(s_bubble, ring * 4 / 5, ring * 4 / 5);
    lv_obj_center(s_bubble);
    lv_obj_set_style_radius(s_bubble, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bubble, lv_color_hex(COL_FILL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_bubble, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_bubble, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_bubble, 5, LV_PART_MAIN);
    lv_obj_set_scrollable(s_bubble, false);
    lv_obj_set_clickable(s_bubble, false);

    /* --- the readout, over everything ----------------------------------- */
    s_deg = lv_label_create(root);
    lv_obj_set_style_text_color(s_deg, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_deg, &aether_display_48, LV_PART_MAIN);
    lv_label_set_text(s_deg, "\xE2\x80\xA6");
    lv_obj_center(s_deg);

    s_hint = lv_label_create(root);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_opa(s_hint, LV_OPA_70, LV_PART_MAIN);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_label_set_text(s_hint, T(s_zeroed ? T_ZEROED : T_TAP_ZERO));

    if (s_timer) {
        lv_timer_delete(s_timer);
    }
    s_timer = lv_timer_create(update_cb, 50, NULL);
}

static bool s_was_wide;

static void on_resize(lv_event_t *ev)
{
    (void)ev;
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_root) {
        return;
    }
    s_was_wide = wide;
    lv_obj_clean(s_root);
    build_face(s_root);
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
    s_root = root;
    s_was_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    s_flat = true;
    s_zero_since_us = 0;
    zero_load();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    build_face(root);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    svc_motion_release();
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_root = s_plane = s_edge = s_ref_l = s_ref_r = NULL;
    s_ring = s_bubble = s_deg = s_hint = NULL;
    s_green = false;
}

static const os_app_t LEVEL_APP = {
    .id = "level",
    .name = level_name,
    .icon = AETHER_SYM_LEVEL,
    .color = 0x30d158,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_level_register(void)
{
    os_app_register(&LEVEL_APP);
}
