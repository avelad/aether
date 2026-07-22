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

static lv_display_rotation_t rot_map(int deg)
{
    switch (deg) {
        case 90:  return LV_DISPLAY_ROTATION_90;
        case 180: return LV_DISPLAY_ROTATION_180;
        case 270: return LV_DISPLAY_ROTATION_270;
        default:  return LV_DISPLAY_ROTATION_0;
    }
}

static void apply_rotation(int deg)
{
    if (!s_display) return;
    s_applied_deg = deg;
    lv_display_set_rotation(s_display, rot_map(deg));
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
