/* os_ui for the simulator: same public API, SDL instead of MIPI-DSI.
 *
 * The theme and font setup is copied from the real os_ui deliberately -- the
 * whole value of this build is that text and layout render the way they will on
 * the device, so aether_font_16 with its Montserrat fallback and the same
 * lv_theme_default_init call have to match exactly. If os_ui.c changes those,
 * this file has to follow.
 *
 * Rotation is by keyboard here (R), not the accelerometer.
 */
#include <stdio.h>
#include <stdlib.h>

#include "aether_font.h"
#include "esp_err.h"
#include <SDL2/SDL.h>

#include "lvgl.h"
#include "nvs.h"
#include "os_ui.h"

#define SCREEN_W 540
#define SCREEN_H 1168

/* Largest zoom that leaves the window inside the usable desktop, so it fits
 * without anyone having to reach for an environment variable. */
static float fit_zoom(void)
{
    SDL_Rect r;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 0.65f;
    if (SDL_GetDisplayUsableBounds(0, &r) != 0 || r.h <= 0) return 0.65f;

    float by_h = (float)(r.h - 80) / (float)SCREEN_H;   /* title bar + margin */
    float by_w = (float)(r.w - 80) / (float)SCREEN_W;
    float z = by_h < by_w ? by_h : by_w;
    if (z > 1.0f) z = 1.0f;      /* never magnify: pixels would lie about size */
    if (z < 0.3f) z = 0.3f;
    return z;
}

static lv_display_t *s_display;
static int32_t s_res_w = SCREEN_W, s_res_h = SCREEN_H;
static int  s_rot_mode = -1;
static int  s_applied_deg;

void os_ui_lock(void) { }      /* the simulator runs LVGL on the main thread */
void os_ui_unlock(void) { }
lv_display_t *os_ui_display(void) { return s_display; }

/* Deliberately NOT lv_display_set_rotation(): the SDL driver renders into a
 * texture created at the original size, so rotating produced a torn mess.
 *
 * Resizing is also the more faithful test. What the apps actually react to is
 * the resolution -- lv_display_get_horizontal_resolution() and the resulting
 * LV_EVENT_SIZE_CHANGED -- and that is identical either way. The framebuffer
 * rotation itself is a display-port concern that only the board can exercise.
 */
static void apply_rotation(int deg)
{
    if (!s_display) return;
    s_applied_deg = deg;
    bool landscape = (deg == 90 || deg == 270);
    s_res_w = landscape ? SCREEN_H : SCREEN_W;
    s_res_h = landscape ? SCREEN_W : SCREEN_H;

    /* lv_sdl_window_set_size() takes WINDOW pixels and ignores the zoom, so
     * passing the resolution straight in left the window and the resolution
     * disagreeing by the zoom factor -- which is why clicks landed in the wrong
     * place after rotating. Scale it here; LVGL's own resize handler then
     * divides by the same zoom and arrives back at exactly s_res_w/h. */
    float zoom = lv_sdl_window_get_zoom(s_display);
    if (zoom <= 0.0f) zoom = 1.0f;
    lv_sdl_window_set_size(s_display, (int32_t)((float)s_res_w * zoom),
                           (int32_t)((float)s_res_h * zoom));
}

void os_ui_set_rotation_mode(int mode)
{
    s_rot_mode = mode;
    if (mode >= 0) apply_rotation(mode);
}

int  os_ui_rotation_mode(void) { return s_rot_mode; }
bool os_ui_rotation_locked(void) { return s_rot_mode != -1; }

void os_ui_toggle_rotation_lock(void)
{
    if (s_rot_mode == -1) os_ui_set_rotation_mode(s_applied_deg);
    else                  os_ui_set_rotation_mode(-1);
}

/* LVGL turns a window drag into a resolution change. Undo that: read the size
 * the user dragged to, express it as zoom, and put the resolution back. The
 * aspect ratio is then locked by construction, because zoom scales both axes. */
void os_ui_sim_keep_aspect(void)
{
    if (!s_display) return;
    int32_t w = lv_display_get_horizontal_resolution(s_display);
    int32_t h = lv_display_get_vertical_resolution(s_display);
    if (w == s_res_w && h == s_res_h) return;

    float zoom = lv_sdl_window_get_zoom(s_display);
    if (zoom <= 0.0f) zoom = 1.0f;

    /* What LVGL saw was window_pixels / zoom, so this recovers the window. */
    float win_w = (float)w * zoom;
    float win_h = (float)h * zoom;
    float zw = win_w / (float)s_res_w;
    float zh = win_h / (float)s_res_h;
    float nz = zw < zh ? zw : zh;      /* fit inside, never crop */
    if (nz < 0.25f) nz = 0.25f;
    if (nz > 3.0f)  nz = 3.0f;

    lv_display_set_resolution(s_display, s_res_w, s_res_h);
    lv_sdl_window_set_zoom(s_display, nz);
}

/* Cycle portrait -> landscape -> portrait, for the R key. */
void os_ui_sim_cycle_rotation(void)
{
    int next = (s_applied_deg == 0) ? 90 : 0;
    apply_rotation(next);
    printf("I sim: rotated to %d degrees (%s)\n", next,
           next == 0 ? "portrait" : "landscape");
}

esp_err_t os_ui_init(void)
{
    lv_init();

    s_display = lv_sdl_window_create(SCREEN_W, SCREEN_H);
    if (!s_display) {
        fprintf(stderr, "E sim: could not open an SDL window\n");
        return ESP_FAIL;
    }
    lv_sdl_window_set_title(s_display, "Aether — simulator");

    /* The window resizes, but the resolution must not: LVGL's SDL driver
     * answers a drag with lv_display_set_resolution(), which would quietly put
     * the simulator on a screen size that does not exist. os_ui_sim_keep_aspect()
     * catches that every frame and turns it back into zoom, so dragging the
     * corner scales the view and the 540x1168 under test never changes.
     *
     * The starting zoom is whatever fits this monitor. */
    float zoom = fit_zoom();
    const char *z = getenv("AETHER_SIM_ZOOM");
    if (z) {
        float v = (float)atof(z);
        if (v >= 0.2f && v <= 3.0f) zoom = v;
    }
    lv_sdl_window_set_zoom(s_display, zoom);
    lv_sdl_window_set_resizeable(s_display, true);
    printf("I sim: zoom %.2f — %dx%d in a %dx%d window "
           "(AETHER_SIM_ZOOM overrides; the window is fixed on purpose)\n",
           (double)zoom, SCREEN_W, SCREEN_H,
           (int)(SCREEN_W * zoom), (int)(SCREEN_H * zoom));

    /* Identical to os_ui.c: Latin-1 accents with a Montserrat fallback for the
     * LVGL symbols still used by the shell. */
    aether_font_16.fallback = &lv_font_montserrat_14;
    lv_theme_t *theme = lv_theme_default_init(
        s_display, lv_palette_main(LV_PALETTE_BLUE),
        lv_palette_main(LV_PALETTE_RED), true, &aether_font_16);
    lv_display_set_theme(s_display, theme);

    lv_indev_t *mouse = lv_sdl_mouse_create();
    lv_indev_set_display(mouse, s_display);

    apply_rotation(0);
    return ESP_OK;
}
