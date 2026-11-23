/* os_ui for the simulator: same public API, SDL instead of MIPI-DSI.
 *
 * The window is built here rather than with lv_sdl_window_create(), for one
 * reason: LVGL hardcodes its SDL window flags and cannot be asked for
 * SDL_WINDOW_ALLOW_HIGHDPI. Without that flag a 540x1168 display does not fit
 * on a laptop — this desktop is 1512x862 *points* — so it had to be zoomed, and
 * zooming means SDL rescales the texture, which is what made everything soft.
 *
 * With the flag, a 270x584-point window has a 540x1168-pixel drawable: the
 * panel's exact resolution, one LVGL pixel per physical pixel, no filtering.
 * It also lands at roughly the physical size of the real screen, which is a
 * far better way to judge whether a touch target is big enough than a blown-up
 * window ever was.
 *
 * The theme and font setup is copied from the real os_ui deliberately — the
 * whole value of this build is that text renders the way it will on the device.
 * If os_ui.c changes those, this file has to follow.
 */
#include <SDL2/SDL.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "aether_font.h"
#include "emoji.h"
#include "board_sim.h"
#include "esp_err.h"
#include "lvgl.h"
#include "os_power.h"
#include "nvs.h"
#include "os_ui.h"
#include "../components/os_ui/os_ui_touch.h"

/* The larger of the two panels, for anything that has to be sized at compile
 * time. Which one this run actually is comes from sim_panel_size(). */
#define PANEL_MAX_W 568
#define PANEL_MAX_H 1232
#define BUF_ROWS    120

static lv_display_t *s_display;
static SDL_Window *s_window;
static SDL_Renderer *s_renderer;
static SDL_Texture *s_texture;
static int32_t s_pw = PANEL_MAX_W, s_ph = PANEL_MAX_H;  /* this panel, portrait */
static int32_t s_res_w = PANEL_MAX_W, s_res_h = PANEL_MAX_H;
static float s_backing = 1.0f;   /* drawable pixels per window point */
static lv_color_t *s_buf;
static int s_rot_mode = -1;
static int s_applied_deg;

/* A REAL lock, recursive like the device's.
 *
 * The simulator does not run LVGL on one thread alone: the FreeRTOS shim
 * creates actual pthreads, so svc_timer and svc_alarms call into LVGL
 * concurrently with the render loop. Without a real lock the result is heap
 * corruption — "pointer being freed was not allocated" — that looks like an
 * alarm bug and is really the simulator not honouring a contract the device
 * does.
 *
 * Recursive because callers nest: os_notify_post takes it and calls into code
 * that takes it again. */
static pthread_mutex_t s_ui_lock;
static pthread_once_t s_ui_lock_once = PTHREAD_ONCE_INIT;

static void ui_lock_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_ui_lock, &a);
    pthread_mutexattr_destroy(&a);
}

void os_ui_lock(void)
{
    pthread_once(&s_ui_lock_once, ui_lock_init);
    pthread_mutex_lock(&s_ui_lock);
}
void os_ui_unlock(void)
{
    pthread_once(&s_ui_lock_once, ui_lock_init);
    pthread_mutex_unlock(&s_ui_lock);
}
lv_display_t *os_ui_display(void)
{
    return s_display;
}

/* --- rendering -------------------------------------------------------- */

/* A full-frame shadow of everything LVGL has drawn, so a screenshot does not
 * depend on an SDL window existing. The draw buffer itself is only BUF_ROWS
 * tall, so there is nothing else to read a whole frame out of — and without a
 * whole frame there is no way to check what a screen actually looks like
 * except by asking a human to look at it. */
static uint16_t s_shadow[PANEL_MAX_W * PANEL_MAX_H];

/* The panel's backlight, as far as this simulator can have one.
 *
 * The auto-off timeout is the one behaviour on this device that cannot be
 * checked by reading code, so the window really goes black: with the whole path is visible:
 * idle, blank, touch, lock screen. */
static bool s_blank;

void os_ui_sim_set_blank(bool blank)
{
    if (blank == s_blank) {
        return;
    }
    s_blank = blank;
    if (!s_renderer) {
        return;
    }
    if (blank) {
        SDL_SetRenderDrawColor(s_renderer, 0, 0, 0, 255);
        SDL_RenderClear(s_renderer);
        SDL_RenderPresent(s_renderer);
    } else {
        /* Repaint from the shadow rather than waiting for LVGL to notice:
         * nothing has changed on screen, so nothing would be redrawn and the
         * window would stay black until the first animation. */
        SDL_UpdateTexture(
            s_texture, NULL, s_shadow, (int)lv_display_get_horizontal_resolution(s_display) * 2);
        SDL_RenderClear(s_renderer);
        SDL_RenderCopy(s_renderer, s_texture, NULL, NULL);
        SDL_RenderPresent(s_renderer);
    }
}

bool os_ui_sim_is_blank(void)
{
    return s_blank;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    SDL_Rect r = {area->x1, area->y1, lv_area_get_width(area), lv_area_get_height(area)};

    /* Stride is the DISPLAY's width, which is not the panel's once rotated. */
    int32_t stride = lv_display_get_horizontal_resolution(disp);
    const uint16_t *src = (const uint16_t *)px_map;
    for (int32_t y = 0; y < r.h; y++) {
        int32_t dy = area->y1 + y;
        if (dy < 0 || dy >= lv_display_get_vertical_resolution(disp)) {
            continue;
        }
        for (int32_t x = 0; x < r.w; x++) {
            int32_t dx = area->x1 + x;
            if (dx < 0 || dx >= stride) {
                continue;
            }
            size_t off = (size_t)dy * (size_t)stride + (size_t)dx;
            if (off < sizeof s_shadow / sizeof *s_shadow) {
                s_shadow[off] = src[(size_t)y * (size_t)r.w + (size_t)x];
            }
        }
    }

    SDL_UpdateTexture(s_texture, &r, px_map, r.w * 2);

    /* Drawing carries on while blank -- LVGL has no idea the panel is off, and
     * the device behaves the same way -- but nothing is presented, so the
     * window stays black. The shadow keeps up, which is what lets the wake
     * repaint be instant. */
    if (lv_display_flush_is_last(disp) && !s_blank) {
        SDL_RenderClear(s_renderer);
        SDL_RenderCopy(s_renderer, s_texture, NULL, NULL);
        SDL_RenderPresent(s_renderer);
    }
    lv_display_flush_ready(disp);
}

/* --- input ------------------------------------------------------------ */

static int32_t s_mx, s_my;
static bool s_pressed;
static bool s_injected_pointer;

/* THE TOUCH-TO-WAKE API.
 *
 * The simulator supplies its own os_ui with "the same API", which is only true
 * for as long as somebody keeps it that way: os_ui_gate_input(),
 * os_ui_set_activity_cb() and os_ui_after_refresh() must be here or the
 * simulator does not link. Implemented rather than stubbed, because the behaviour they
 * carry (a tap on a dark panel wakes and is swallowed) is exactly the sort of
 * thing the simulator exists to exercise. */
static bool s_input_gated;
static void (*s_activity_cb)(void);
static void (*s_after_refresh)(void);

void os_ui_gate_input(bool gate)
{
    s_input_gated = gate;
}
void os_ui_set_activity_cb(void (*fn)(void))
{
    s_activity_cb = fn;
}
void os_ui_after_refresh(void (*fn)(void))
{
    s_after_refresh = fn;
}

/* Run whatever was deferred, from OUTSIDE lv_timer_handler(). On the board the
 * equivalent call sits in the LVGL task loop for the same reason: doing it from
 * inside the handler re-enters LVGL's refresh and freezes the UI. */
void os_ui_sim_run_after_refresh(void)
{
    void (*fn)(void) = s_after_refresh;
    if (!fn) {
        return;
    }
    s_after_refresh = NULL;
    fn();
}

static bool s_down;
static int32_t s_px, s_py, s_drag;

/* A SECOND FINGER, which a mouse does not have.
 *
 * Scripted: os_ui_sim_touch2() places both fingers. By hand: hold Alt (Option)
 * while dragging, and the second finger is the pointer mirrored through the
 * middle of the display -- moving away from the centre pinches out, towards
 * it pinches in. Only reaches LVGL while a screen has multi-touch on, exactly
 * like the board. */
static bool s_f1 = true, s_f2;
static int32_t s_x2, s_y2;

static void mouse_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    /* Gated means the screen is dark: the press that wakes it is consumed here
     * rather than delivered to whatever app was open when it went out. */
    if (s_input_gated) {
        if (s_pressed && s_activity_cb) {
            s_activity_cb();
        }
        int ux, uy;
        os_ui_touch_feed(indev, data, NULL, 0, &ux, &uy);
        data->point.x = s_mx;
        data->point.y = s_my;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    int32_t x = s_mx, y = s_my;
    bool pressed = s_pressed;
    if (os_ui_touch_multitouch()) {
        board_touch_point_t f[2];
        int n = 0;
        const bool alt = !s_injected_pointer && (SDL_GetModState() & KMOD_ALT);
        if (s_pressed && s_f1) {
            f[n++] = (board_touch_point_t){1, s_mx, s_my};
        }
        if (s_pressed && alt) {
            f[n++] = (board_touch_point_t){2, s_res_w - 1 - s_mx, s_res_h - 1 - s_my};
        } else if (s_f2) {
            f[n++] = (board_touch_point_t){2, s_x2, s_y2};
        }
        int px = s_mx, py = s_my;
        pressed = os_ui_touch_feed(indev, data, f, n, &px, &py);
        x = px;
        y = py;
    } else {
        int ux, uy;
        os_ui_touch_feed(indev, data, NULL, 0, &ux, &uy);   /* release any tracked */
    }

    /* The same measurement the board makes, for the same reason: this is the
     * one place that sees every pointer sample before a widget forms an
     * opinion about it. See os_ui_was_drag(). */
    if (pressed) {
        if (!s_down) {
            s_down = true;
            s_px = x;
            s_py = y;
            s_drag = 0;
        } else {
            const int32_t dx = x - s_px, dy = y - s_py;
            const int32_t d2 = dx * dx + dy * dy;
            if (d2 > s_drag) {
                s_drag = d2;
            }
        }
    } else {
        s_down = false;
    }

    data->point.x = x;
    data->point.y = y;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

bool os_ui_was_drag(void)
{
    return s_drag > (OS_UI_TAP_SLOP_PX * OS_UI_TAP_SLOP_PX);
}

/* Inject a touch, for the smoke run.
 *
 * Gestures — swipe to reveal a delete, pan a map, pull the shade — can only be
 * exercised by actually moving a pointer: LVGL derives the direction from the
 * movement, so a synthetic LV_EVENT_GESTURE carries no direction and reaches a
 * handler with no input device behind it. This drives the same fields SDL does,
 * so the code under test cannot tell the difference. */
void os_ui_sim_touch(int32_t x, int32_t y, bool pressed)
{
    /* A harness owns the pointer for this process. Window resize/focus motion
     * and the user's desktop mouse must not turn a scripted tap into a drag. */
    s_injected_pointer = true;
    s_mx = x;
    s_my = y;
    s_pressed = pressed;
    s_f1 = true;
    s_f2 = false;
}

/* Two fingers, for the pinch tests. Each one is down or not on its own, so a
 * test can lift either first. The first is the pointer LVGL's widgets see. */
void os_ui_sim_touch2(int32_t x1, int32_t y1, bool down1, int32_t x2, int32_t y2, bool down2)
{
    s_injected_pointer = true;
    s_mx = x1;
    s_my = y1;
    s_f1 = down1;
    s_x2 = x2;
    s_y2 = y2;
    s_f2 = down2;
    s_pressed = down1 || down2;
}

/* Pump SDL. Called every frame from main_sim.c, because nothing else reads the
 * event queue now that LVGL's own window is not in use. */
void os_ui_sim_pump(void)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT:
            exit(0);
            break;
        case SDL_MOUSEMOTION:
            if (s_injected_pointer) {
                break;
            }
                /* Mouse coordinates arrive in window points; the display is in
                 * drawable pixels, twice as many on a Retina panel. */
            s_mx = (int32_t)((float)e.motion.x * s_backing);
            s_my = (int32_t)((float)e.motion.y * s_backing);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if (s_injected_pointer) {
                break;
            }
            if (e.button.button != SDL_BUTTON_LEFT) {
                break;
            }
                /* A press on a dark panel wakes it and goes no further. Passed
                 * through, it would land on whatever app was open in the
                 * instant before the lock screen appears — pressing a button
                 * nobody could see. The wake is asked for directly rather than
                 * left to the inactivity poll, because reporting no press
                 * means LVGL registers no activity to notice. */
            if (s_blank) {
                if (e.type == SDL_MOUSEBUTTONDOWN) {
                    os_power_wake();
                }
                s_pressed = false;
                break;
            }
            s_mx = (int32_t)((float)e.button.x * s_backing);
            s_my = (int32_t)((float)e.button.y * s_backing);
            s_pressed = (e.type == SDL_MOUSEBUTTONDOWN);
            break;
        case SDL_KEYDOWN:
                /* Tip the imaginary device. Up/Down stand it from face-up to
                 * upright in coarse steps; Left/Right roll it a degree at a
                 * time, because the reading that matters is the one either side
                 * of zero. 0 puts it back on the table. */
            switch (e.key.keysym.sym) {
            case SDLK_UP:
                board_sim_tilt_nudge(+5, 0);
                break;
            case SDLK_DOWN:
                board_sim_tilt_nudge(-5, 0);
                break;
            case SDLK_LEFT:
                board_sim_tilt_nudge(0, -1);
                break;
            case SDLK_RIGHT:
                board_sim_tilt_nudge(0, +1);
                break;
            case SDLK_0:
                board_sim_tilt_reset();
                break;
            default:
                break;
            }
            break;
        default:
            break;
        }
    }
}

/* --- window sizing ---------------------------------------------------- */

/* Size the window in points so its drawable is exactly the display resolution.
 * False when even that will not fit, in which case the caller settles for a
 * scaled — and softer — window. */
static bool size_window_1to1(void)
{
    int pts_w = (int)((float)s_res_w / s_backing);
    int pts_h = (int)((float)s_res_h / s_backing);

    SDL_Rect ub;
    if (SDL_GetDisplayUsableBounds(0, &ub) == 0) {
        if (pts_w > ub.w || pts_h > ub.h - 40) {
            return false;   /* 40 = title bar */
        }
    }
    SDL_SetWindowSize(s_window, pts_w, pts_h);
    return true;
}

static void rebuild_texture(void)
{
    if (s_texture) {
        SDL_DestroyTexture(s_texture);
    }
    s_texture =
        SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, s_res_w, s_res_h);
}

/* THE CAMERA HOLE, DRAWN. The V1 TFT's glass has a front camera in it
 * (os_ui.h); the host window has none, so a screenshot would show text the
 * device hides. A black ring on the system layer, above everything, puts it
 * back where the glass has it for the applied angle. */
static lv_obj_t *s_cutout;

static void place_cutout(int deg)
{
    if (!os_ui_camera_cutout()) {
        return;
    }
    if (s_cutout == NULL) {
        s_cutout = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(s_cutout);
        lv_obj_set_size(s_cutout, OS_CUTOUT_D, OS_CUTOUT_D);
        lv_obj_set_style_radius(s_cutout, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(s_cutout, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(s_cutout, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_cutout, lv_color_hex(0x2a2a2a), 0);
        lv_obj_set_style_border_width(s_cutout, 3, 0);
        lv_obj_set_clickable(s_cutout, false);
    }
    /* Native portrait centre, turned the way the panel is. 90 is the one
     * landscape Settings offers, with the hole at the right edge. */
    int32_t cx = OS_CUTOUT_CX, cy = OS_CUTOUT_CY;
    int32_t x, y;
    switch (deg) {
    case 90:
        x = s_ph - cy;
        y = cx;
        break;
    case 180:
        x = s_pw - cx;
        y = s_ph - cy;
        break;
    case 270:
        x = cy;
        y = s_pw - cx;
        break;
    default:
        x = cx;
        y = cy;
        break;
    }
    lv_obj_set_pos(s_cutout, x - OS_CUTOUT_D / 2, y - OS_CUTOUT_D / 2);
}

/* Deliberately NOT lv_display_set_rotation(): what the apps react to is the
 * resolution, and rotating the framebuffer is a display-port concern only the
 * board can exercise. */
static void apply_rotation(int deg)
{
    if (!s_display) {
        return;
    }
    s_applied_deg = deg;
    bool landscape = (deg == 90 || deg == 270);
    s_res_w = landscape ? s_ph : s_pw;
    s_res_h = landscape ? s_pw : s_ph;

    lv_display_set_resolution(s_display, s_res_w, s_res_h);
    rebuild_texture();
    size_window_1to1();
    place_cutout(deg);
}

/* The board persists this in os_ui.c; the simulator was not, which is why the
 * rotation reset on every run while brightness and volume survived. */
void os_ui_set_rotation_mode(int mode)
{
    s_rot_mode = mode;
    nvs_handle_t h;
    if (nvs_open("display", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "rot", mode);
        nvs_commit(h);
        nvs_close(h);
    }
    if (mode >= 0) {
        apply_rotation(mode);
    }
}

/* The firmware's temporary, non-persisting hold -- see os_ui.h. The simulator
 * keeps no preference to protect, so this is just an apply and a restore. */
void os_ui_rotation_poll_pause(bool pause)
{
    (void)pause;
}

static int s_rot_override = -2;

/* The keyboard's landscape hold. The Mac has no expansion header, so
 * `attached` is whatever the board stub says -- which is how the setting and
 * its wiring get exercised up here at all. Layered under an app's own hold,
 * as on the board (os_ui.c, resting_angle()). */
static bool s_kbd_landscape = true;
static bool s_kbd_held;

static int resting_angle(void)
{
    if (s_kbd_held) {
        return 90;
    }
    return s_rot_mode >= 0 ? s_rot_mode : s_applied_deg;
}

void os_ui_set_keyboard_landscape(bool on)
{
    s_kbd_landscape = on;
}
bool os_ui_keyboard_landscape(void)
{
    return s_kbd_landscape;
}

void os_ui_keyboard_landscape_apply(bool keyboard_attached)
{
    const bool want = s_kbd_landscape && keyboard_attached;
    if (want == s_kbd_held) {
        return;
    }
    s_kbd_held = want;
    if (s_rot_override == -2) {
        apply_rotation(resting_angle());
    }
}

void os_ui_rotation_override(int deg)
{
    s_rot_override = deg;
    apply_rotation(deg);
}

void os_ui_rotation_override_clear(void)
{
    if (s_rot_override == -2) {
        return;
    }
    s_rot_override = -2;
    apply_rotation(resting_angle());
}

int os_ui_rotation_mode(void)
{
    return s_rot_mode;
}
int os_ui_rotation_applied(void)
{
    return s_applied_deg;
}
bool os_ui_rotation_locked(void)
{
    return s_rot_mode != -1;
}

void os_ui_toggle_rotation_lock(void)
{
    if (s_rot_mode == -1) {
        os_ui_set_rotation_mode(s_applied_deg);
    } else {
        os_ui_set_rotation_mode(-1);
    }
}

/* --- bring-up --------------------------------------------------------- */

esp_err_t os_ui_init(void)
{
    /* Ask which panel before anything is sized to it. Everything below —
     * window, texture, draw buffer, LVGL display — follows these two numbers,
     * so a run pinned to the other panel is a different screen all the way
     * down rather than a stretched copy of this one. */
    int pw = 0, ph = 0;
    sim_panel_size(&pw, &ph);
    s_pw = pw;
    s_ph = ph;
    s_res_w = s_pw;
    s_res_h = s_ph;

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "E sim: SDL_Init failed: %s\n", SDL_GetError());
        return ESP_FAIL;
    }
    /* Nearest-neighbour, so that if the fallback scale ever kicks in it looks
     * honestly blocky rather than smeared into resembling a real panel. */
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

    s_window = SDL_CreateWindow("Aether — simulator", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        s_pw / 2, s_ph / 2, SDL_WINDOW_ALLOW_HIGHDPI);
    if (!s_window) {
        fprintf(stderr, "E sim: could not open a window: %s\n", SDL_GetError());
        return ESP_FAIL;
    }
    s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_ACCELERATED);
    if (!s_renderer) {
        s_renderer = SDL_CreateRenderer(s_window, -1, 0);
    }
    if (!s_renderer) {
        fprintf(stderr, "E sim: no renderer: %s\n", SDL_GetError());
        return ESP_FAIL;
    }

    /* Measure the backing ratio rather than assume 2: it is 1 on a plain
     * monitor and 2 on this laptop, and the whole scheme rests on it. */
    int wp = 0, hp = 0, dw = 0, dh = 0;
    SDL_GetWindowSize(s_window, &wp, &hp);
    SDL_GetRendererOutputSize(s_renderer, &dw, &dh);
    s_backing = (wp > 0) ? (float)dw / (float)wp : 1.0f;

    if (!size_window_1to1()) {
        /* No 1:1 fit on this desktop. Keep the aspect and let SDL scale, but
         * say so — a soft simulator lies about how legible small text is. */
        SDL_Rect ub;
        if (SDL_GetDisplayUsableBounds(0, &ub) == 0) {
            float f = (float)(ub.h - 40) / (float)s_res_h;
            float fw = (float)ub.w / (float)s_res_w;
            if (fw < f) {
                f = fw;
            }
            SDL_SetWindowSize(
                s_window, (int)((float)s_res_w * f / s_backing), (int)((float)s_res_h * f / s_backing));
        }
        printf(
            "I sim: no 1:1 fit here — the window is scaled, so small text "
            "will look worse than it does on the panel\n");
    }

    SDL_GetWindowSize(s_window, &wp, &hp);
    SDL_GetRendererOutputSize(s_renderer, &dw, &dh);
    printf("I sim: %dx%d points, %dx%d drawable, %dx%d display — %s\n", wp, hp, dw, dh, s_res_w, s_res_h,
        (dw == s_res_w && dh == s_res_h) ? "1:1, no filtering" : "scaled");

    lv_init();
    rebuild_texture();

    s_display = lv_display_create(s_res_w, s_res_h);
    if (!s_display) {
        return ESP_FAIL;
    }
    lv_display_set_color_format(s_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(s_display, flush_cb);

    /* Sized for the longer edge so a rotation needs no reallocation. */
    s_buf = malloc((size_t)s_ph * BUF_ROWS * 2);
    if (!s_buf) {
        return ESP_FAIL;
    }
    lv_display_set_buffers(
        s_display, s_buf, NULL, (uint32_t)(s_ph * BUF_ROWS * 2), LV_DISPLAY_RENDER_MODE_PARTIAL);

    /* Match the device port in components/os_ui/os_ui.c: every UI size has
     * emoji fallback, each readout falls back to a proportionate UI face, and
     * unstyled labels inherit the 26 px body font. Otherwise screenshots and
     * layout audits measure a different UI from the one on the device. */
    emoji_attach(&aether_font_16);
    emoji_attach(&aether_font_20);
    emoji_attach(&aether_font_26);
    emoji_attach(&aether_font_32);
    aether_display_20.fallback = &aether_font_16;
    aether_display_28.fallback = &aether_font_20;
    aether_display_48.fallback = &aether_font_32;
    aether_display_64.fallback = &aether_font_32;
    aether_digits_88.fallback = &aether_display_64;
    lv_theme_t *theme = lv_theme_default_init(
        s_display, lv_palette_main(LV_PALETTE_BLUE), lv_palette_main(LV_PALETTE_RED), true, &aether_font_26);
    lv_display_set_theme(s_display, theme);

    lv_indev_t *mouse = lv_indev_create();
    lv_indev_set_type(mouse, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(mouse, mouse_read_cb);
    os_ui_touch_init(mouse);
    lv_indev_set_display(mouse, s_display);

    nvs_handle_t rh;
    if (nvs_open("display", NVS_READONLY, &rh) == ESP_OK) {
        int32_t m;
        if (nvs_get_i32(rh, "rot", &m) == ESP_OK) {
            s_rot_mode = (int)m;
        }
        nvs_close(rh);
    }
    if (s_rot_mode >= 0) {
        apply_rotation(s_rot_mode);
    } else {
        place_cutout(0);
    }

    lv_tick_set_cb(SDL_GetTicks);
    return ESP_OK;
}

/* --- screenshot ------------------------------------------------------- */

/* Write the shadow frame as a 24-bit BMP: no library, no compression, and
 * every viewer opens it. RGB565 is widened to RGB888 by replicating the high
 * bits, which is what the panel does anyway. */
bool os_ui_sim_screenshot(const char *path)
{
    int32_t w = lv_display_get_horizontal_resolution(s_display);
    int32_t h = lv_display_get_vertical_resolution(s_display);
    if (w <= 0 || h <= 0) {
        return false;
    }

    const int32_t row = (w * 3 + 3) & ~3;          /* BMP rows are 4-byte aligned */
    const uint32_t data = (uint32_t)(row * h);
    const uint32_t total = 54u + data;

    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }

    uint8_t hdr[54] = {0};
    hdr[0] = 'B';
    hdr[1] = 'M';
    hdr[2] = (uint8_t)total;
    hdr[3] = (uint8_t)(total >> 8);
    hdr[4] = (uint8_t)(total >> 16);
    hdr[5] = (uint8_t)(total >> 24);
    hdr[10] = 54;
    hdr[14] = 40;
    hdr[18] = (uint8_t)w;
    hdr[19] = (uint8_t)(w >> 8);
    hdr[20] = (uint8_t)(w >> 16);
    hdr[21] = (uint8_t)(w >> 24);
    hdr[22] = (uint8_t)h;
    hdr[23] = (uint8_t)(h >> 8);
    hdr[24] = (uint8_t)(h >> 16);
    hdr[25] = (uint8_t)(h >> 24);
    hdr[26] = 1;
    hdr[28] = 24;
    hdr[34] = (uint8_t)data;
    hdr[35] = (uint8_t)(data >> 8);
    hdr[36] = (uint8_t)(data >> 16);
    hdr[37] = (uint8_t)(data >> 24);
    fwrite(hdr, 1, sizeof hdr, f);

    uint8_t *line = calloc(1, (size_t)row);
    if (!line) {
        fclose(f);
        return false;
    }
    for (int32_t y = h - 1; y >= 0; y--) {        /* BMP is bottom-up */
        for (int32_t x = 0; x < w; x++) {
            uint16_t c = s_shadow[(size_t)y * (size_t)w + (size_t)x];
            uint8_t r5 = (uint8_t)((c >> 11) & 0x1f);
            uint8_t g6 = (uint8_t)((c >> 5) & 0x3f);
            uint8_t b5 = (uint8_t)(c & 0x1f);
            line[x * 3 + 0] = (uint8_t)((b5 << 3) | (b5 >> 2));   /* BMP is BGR */
            line[x * 3 + 1] = (uint8_t)((g6 << 2) | (g6 >> 4));
            line[x * 3 + 2] = (uint8_t)((r5 << 3) | (r5 >> 2));
        }
        fwrite(line, 1, (size_t)row, f);
    }
    free(line);
    fclose(f);
    return true;
}
