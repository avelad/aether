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
#include "lvgl.h"
#include "nvs.h"
#include "os_ui.h"

#define SCREEN_W 540
#define SCREEN_H 1168

static lv_display_t *s_display;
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
    lv_sdl_window_set_size(s_display,
                           landscape ? SCREEN_H : SCREEN_W,
                           landscape ? SCREEN_W : SCREEN_H);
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

    /* 1168 px tall does not fit under a menu bar on most laptops. Zoom scales
     * the window without changing the resolution being tested, and the SDL
     * mouse driver divides input by the same factor. */
    const char *z = getenv("AETHER_SIM_ZOOM");
    float zoom = z ? (float)atof(z) : 0.65f;
    if (zoom < 0.2f || zoom > 3.0f) zoom = 0.65f;
    lv_sdl_window_set_zoom(s_display, zoom);
    lv_sdl_window_set_resizeable(s_display, true);
    printf("I sim: window zoom %.2f (set AETHER_SIM_ZOOM to change)\n", (double)zoom);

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
