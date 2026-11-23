#include "os_ui.h"
#include "os_ui_touch.h"

#include <math.h>

#include "aether_font.h"
#include "emoji.h"
#include "board.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "os_ui";

#define OS_UI_TASK_STACK   (16 * 1024)
#define OS_UI_MIN_DELAY_MS 5

static lv_display_t *s_display;
static void *s_draw_buf;
static SemaphoreHandle_t s_lock;
static int s_rot_mode = 0;   /* 0/90/180/270; there is no auto */
static int s_applied_deg = 0;

void os_ui_lock(void)
{
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
}
void os_ui_unlock(void)
{
    xSemaphoreGiveRecursive(s_lock);
}
lv_display_t *os_ui_display(void)
{
    return s_display;
}

static lv_display_rotation_t rot_map(int deg)
{
    switch (deg) {
    case 90:
        return LV_DISPLAY_ROTATION_90;
    case 180:
        return LV_DISPLAY_ROTATION_180;
    case 270:
        return LV_DISPLAY_ROTATION_270;
    default:
        return LV_DISPLAY_ROTATION_0;
    }
}

static void apply_rotation(int deg)
{
    if (deg == s_applied_deg || s_display == NULL) {
        return;
    }
    os_ui_lock();
    lv_display_set_rotation(s_display, rot_map(deg));
    os_ui_unlock();
    s_applied_deg = deg;
}

/* Auto-rotate: pick an orientation from the gravity vector.
 *
 * THE AXIS MAPPING IS MEASURED, not guessed -- the placeholder that shipped
 * here had the two pairs swapped, so a device held normally reported 90 and the
 * screen turned itself sideways in your hands. Held still in each of the four
 * poses, this board reads:
 *
 *     upright        gx=+0.99      90 deg clockwise   gy=-0.99
 *     upside down    gx=-1.00      90 deg counter-cw  gy=+0.98
 *
 * so the IMU's X axis carries the portrait pair and Y carries the landscape
 * one. Which half of Y is which comes from LVGL's own geometry rather than
 * from trying it: under LV_DISPLAY_ROTATION_90, lv_display_rotate_area() sends
 * the logical point (X,Y) to the physical (Y, ver_res-X-1), which puts the
 * content's "up" along the panel's left edge -- the pose you are in after
 * turning the device clockwise. Gravity then lies along the panel's +X, and
 * that is the pose measured at gy=-0.99. */
static int s_rot_override = -2;        /* -2: none */
static bool s_kbd_held;                 /* the keyboard's landscape hold is on */

/* TWO HOLDS, NOT ONE SLOT. If the keyboard's landscape and an app's own angle
 * (the camera's) shared one slot, the camera's clear on exit would release the
 * keyboard's hold too -- and since s_kbd_held still says "held",
 * os_ui_keyboard_landscape_apply() would see nothing to change: Back or Home
 * from the camera with the keyboard on would leave the shell portrait. An app's hold wins while it lasts; under it sits the keyboard's,
 * and under that the stored preference. */
static int resting_angle(void)
{
    if (s_kbd_held) {
        return 90;
    }
    return s_rot_mode >= 0 ? s_rot_mode : s_applied_deg;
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

void os_ui_set_rotation_mode(int mode)
{
    /* FIXED ANGLES ONLY. Auto was -1 and read the accelerometer every 700 ms:
     * a device on a desk flipped on a nudge, the poll shared I2C port 2 with
     * the camera's SCCB and had to be paused around it, and it kept the IMU
     * powered for a feature nobody asked to have decided for them. A screen
     * that turns when you did not ask is worse than one that does not turn.
     *
     * A stored -1 from before this lands here too, and becomes upright. */
    if (mode != 0 && mode != 90 && mode != 180 && mode != 270) {
        mode = 0;
    }
    s_rot_mode = mode;
    nvs_handle_t h;
    if (nvs_open("display", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "rot", mode);
        nvs_commit(h);
        nvs_close(h);
    }
    apply_rotation(mode);
}

int os_ui_rotation_mode(void)
{
    return s_rot_mode;
}

/* --- landscape while the keyboard is attached ---------------------------- */

static bool s_kbd_landscape = true;

void os_ui_set_keyboard_landscape(bool on)
{
    s_kbd_landscape = on;
    nvs_handle_t h;
    if (nvs_open("display", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "kbdrot", on ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
}

bool os_ui_keyboard_landscape(void)
{
    return s_kbd_landscape;
}

void os_ui_keyboard_landscape_apply(bool keyboard_attached)
{
    const bool want = s_kbd_landscape && keyboard_attached;
    if (want == s_kbd_held) {
        return;      /* nothing has changed */
    }
    s_kbd_held = want;
    /* RESOLVE RATHER THAN SET-TO-THE-PREFERENCE. Releasing the hold restores
     * whatever the setting says -- including a setting the person changed
     * while the keyboard was attached. Writing the angle back by hand would
     * overwrite that with a stale copy. An app holding its own angle keeps it;
     * its clear picks this up. */
    if (s_rot_override == -2) {
        apply_rotation(resting_angle());
    }
}
int os_ui_rotation_applied(void)
{
    return s_applied_deg;
}

/* ROTATION IS OURS TO DO, AND NOT DOING IT CRASHED THE BOARD.
 *
 * In LV_DISPLAY_RENDER_MODE_PARTIAL, lv_display_set_rotation() only swaps the
 * logical resolution: call_flush_cb() hands us the area in *logical*
 * coordinates and does not touch a pixel. So at 90 degrees LVGL asks for x up
 * to 1231 on a panel that is 568 wide, and esp_lcd_panel_draw_bitmap copies
 * 2464 bytes into frame-buffer lines that are 1136 — straight past the end of
 * the buffer. Turning the device was memory corruption, every time.
 *
 * LVGL's own drivers all do the same two steps, and so does LILYGO's
 * application: map the area with lv_display_rotate_area(), and rotate the
 * pixels into a second buffer. One buffer is enough because LVGL will not
 * issue the next flush until flush-ready, which the DSI transfer signals.
 *
 * THE PPA TURNS IT, the CPU only when the PPA refuses. LILYGO's application
 * does the same: their flush asks the P4's 2D engine first and falls back to
 * this lv_draw_rotate. In software a full landscape frame cost the LVGL task
 * 18-26 ms of CPU on its core (V1); on the PPA the task sleeps
 * while the engine works. The engine writes its output through DMA, so the
 * buffer is cache-line aligned and sized in whole lines -- the driver refuses
 * anything else. */
static void *s_rot_buf;
static size_t s_rot_cap;

static void *rot_buf(size_t need)
{
    if (s_rot_buf && s_rot_cap >= need) {
        return s_rot_buf;
    }
    const size_t align = board_ppa_align();
    const size_t cap = (need + align - 1) / align * align;
    void *p = heap_caps_aligned_calloc(align, 1, cap, MALLOC_CAP_SPIRAM);
    if (!p) {
        return NULL;
    }
    heap_caps_free(s_rot_buf);
    s_rot_buf = p;
    s_rot_cap = cap;
    return p;
}

/* LVGL's ROTATION_90 turns the picture counter-clockwise and 270 clockwise
 * (rotate270_rgb565 writes src[y][x] to dst[x][h-1-y]); the PPA counts
 * counter-clockwise too, so the angle passes straight through. */
static int rot_ccw_deg(lv_display_rotation_t rot)
{
    switch (rot) {
    case LV_DISPLAY_ROTATION_90:
        return 90;
    case LV_DISPLAY_ROTATION_180:
        return 180;
    case LV_DISPLAY_ROTATION_270:
        return 270;
    default:
        return 0;
    }
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    lv_area_t out = *area;
    uint8_t *src = px;

    lv_display_rotation_t rot = lv_display_get_rotation(disp);
    if (rot != LV_DISPLAY_ROTATION_0) {
        lv_display_rotate_area(disp, &out);

        const lv_color_format_t cf = lv_display_get_color_format(disp);
        const int32_t sw = lv_area_get_width(area);
        const int32_t sh = lv_area_get_height(area);
        const uint32_t sstride = lv_draw_buf_width_to_stride((uint32_t)sw, cf);
        const uint32_t dstride = lv_draw_buf_width_to_stride((uint32_t)lv_area_get_width(&out), cf);
        const size_t need = (size_t)dstride * (size_t)lv_area_get_height(&out);

        void *dest = rot_buf(need);
        if (dest == NULL) {
            /* Dropping the frame is the only safe answer: flushing the
             * unrotated pixels is what wrote off the end of the panel. */
            ESP_LOGE(TAG, "rotation buffer alloc failed (%u bytes)", (unsigned)need);
            lv_display_flush_ready(disp);
            return;
        }
        const uint32_t px_bytes = lv_color_format_get_size(cf);
        if (!board_ppa_rotate(px, (uint32_t)sw, (uint32_t)sh, sstride / px_bytes, dest, s_rot_cap,
                dstride / px_bytes, (int)px_bytes * 8, rot_ccw_deg(rot))) {
            lv_draw_rotate(px, dest, sw, sh, (int32_t)sstride, (int32_t)dstride, rot, cf);
        }
        src = dest;
    }

    if (!board_screen_flush(out.x1, out.y1, out.x2 + 1, out.y2 + 1, src)) {
        lv_display_flush_ready(disp);
    }
}

static void flush_done(void *ctx)
{
    lv_display_flush_ready((lv_display_t *)ctx);
}

/* The furthest the finger has been from where it went down, squared, for the
 * press in progress. Kept across the release so a handler running on the
 * click can still ask. */
static bool s_touch_down;
static int s_press_x, s_press_y, s_drag_px;

static bool s_input_gated;
static bool s_swallow_press;
static void (*s_activity_cb)(void);

void os_ui_gate_input(bool gate)
{
    s_input_gated = gate;
}
void os_ui_set_activity_cb(void (*fn)(void))
{
    s_activity_cb = fn;
}

static void (*s_after_refresh)(void);
void os_ui_after_refresh(void (*fn)(void))
{
    s_after_refresh = fn;
}

/* How often the touchscreen is read: see the INPUT FASTER THAN DRAWING note
 * where the indev is created. While the screen is dark the only thing a read
 * can find is the tap that wakes it, and a tap lasts longer than 40 ms, so the
 * I2C read drops from 83 a second to 25 for as long as the device sits idle. */
#define TOUCH_READ_MS      12
#define TOUCH_READ_DARK_MS 40

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    /* Here and not in os_ui_gate_input(): that is called from os_power's
     * esp_timer, and LVGL's timers belong to this task. */
    static uint32_t period = TOUCH_READ_MS;
    const uint32_t want = s_input_gated ? TOUCH_READ_DARK_MS : TOUCH_READ_MS;
    if (want != period) {
        lv_timer_t *rt = lv_indev_get_read_timer(indev);
        if (rt != NULL) {
            lv_timer_set_period(rt, want);
            period = want;
        }
    }

    int x = 0;
    int y = 0;
    bool down;
    /* With multi-touch on, `any` is any finger and `down` the pointer's; the
     * gating below is about the panel being touched at all. */
    board_touch_point_t fingers[2];
    int nfingers = 0;
    static bool s_fed;                   /* the recognisers hold fingers */
    const bool multi = os_ui_touch_multitouch();
    if (multi) {
        nfingers = board_touch_read_multi(fingers, 2);
        down = nfingers > 0;
    } else {
        down = board_touch_read(&x, &y);
        /* Turned off mid-touch: tell the recognisers those fingers went. */
        if (s_fed) {
            os_ui_touch_feed(indev, data, fingers, 0, &x, &y);
            s_fed = false;
        }
    }

    if (s_input_gated) {
        /* Screen is off: this touch is the wake, and nothing else. */
        if (down) {
            s_swallow_press = true;      /* keep eating it after the ungate */
            if (s_activity_cb) {
                s_activity_cb();
            }
        }
        if (s_fed) {
            os_ui_touch_feed(indev, data, fingers, 0, &x, &y);
            s_fed = false;
        }
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    if (s_swallow_press) {
        /* Still the same finger that woke the device. */
        if (down) {
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }
        s_swallow_press = false;
    }
    if (multi) {
        down = os_ui_touch_feed(indev, data, fingers, nfingers, &x, &y);
        s_fed = true;
    }

    /* HOW FAR THE FINGER HAS TRAVELLED SINCE IT WENT DOWN.
     *
     * LVGL suppresses the click that ends a scroll when it knows the scroll was
     * its own -- and it often does not: a row that translates itself under the
     * finger, or a grid of day cells inside a scrolling month, leave the
     * container's scroll and the child's press disagreeing about what just
     * happened. The result is a flick that lands as a tap on whatever was under
     * the finger when it lifted: a contact opened at random, a day selected
     * with a haptic tick while the list was still moving.
     *
     * The measurement belongs here because this is the one place that sees
     * every touch, before any widget has an opinion about it. What a widget
     * does with the answer is its own business -- see os_ui_drag_px(). */
    if (down) {
        if (!s_touch_down) {
            s_touch_down = true;
            s_press_x = x;
            s_press_y = y;
            s_drag_px = 0;
        } else {
            const int dx = x - s_press_x;
            const int dy = y - s_press_y;
            const int d2 = dx * dx + dy * dy;
            if (d2 > s_drag_px) {
                s_drag_px = d2;      /* squared, to skip a sqrt */
            }
        }
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        s_touch_down = false;
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

bool os_ui_was_drag(void)
{
    return s_drag_px > (OS_UI_TAP_SLOP_PX * OS_UI_TAP_SLOP_PX);
}

/* LVGL asks for the time instead of being told it. Telling it by a 1 ms
 * periodic esp_timer would mean a thousand dispatches a second through the
 * esp_timer task on core 0 -- LVGL's own core -- to count milliseconds the
 * system timer already counts, and every one of them a wake-up for an idle
 * device. */
static uint32_t tick_get_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void lvgl_task(void *arg)
{
    (void)arg;
    for (;;) {
        os_ui_lock();
        uint32_t next_ms = lv_timer_handler();
        /* One-shot work that needed the frame to exist first. Out here, not
         * inside the handler: this is where a refresh has actually finished. */
        void (*after)(void) = s_after_refresh;
        if (after) {
            s_after_refresh = NULL;
            after();
        }
        os_ui_unlock();
        if (next_ms < OS_UI_MIN_DELAY_MS) {
            next_ms = OS_UI_MIN_DELAY_MS;
        }
        vTaskDelay(pdMS_TO_TICKS(next_ms));
    }
}

esp_err_t os_ui_init(void)
{
    if (!board_screen_ready()) {
        ESP_LOGE(TAG, "screen not ready");
        return ESP_FAIL;
    }

    s_lock = xSemaphoreCreateRecursiveMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_init();

    const board_info_t *bi = board_info();
    const int w = bi->screen_w;
    const int h = bi->screen_h;
    const int bpp = board_screen_bpp();

    s_display = lv_display_create(w, h);
    if (s_display == NULL) {
        return ESP_FAIL;
    }
    lv_display_set_color_format(s_display, bpp == 24 ? LV_COLOR_FORMAT_RGB888 : LV_COLOR_FORMAT_RGB565);

    const size_t buf_size = (size_t)w * h * bpp / 8;
    s_draw_buf = heap_caps_malloc(buf_size, MALLOC_CAP_SPIRAM);
    if (s_draw_buf == NULL) {
        ESP_LOGE(TAG, "draw buffer alloc failed (%u bytes)", (unsigned)buf_size);
        return ESP_ERR_NO_MEM;
    }
    lv_display_set_buffers(s_display, s_draw_buf, NULL, buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_display, flush_cb);

    /* The UI face carries the 37 LVGL symbols this OS draws, baked in from the
     * FontAwesome file LVGL vendors, so it needs no Montserrat behind
     * it for those. What it does need is emoji: this one line puts colour emoji
     * into EVERY label in the OS — a note, a contact, a mesh message — because
     * lv_font_get_glyph_dsc() walks the fallback chain for any codepoint the
     * primary face lacks. See components/emoji. */
    emoji_attach(&aether_font_16);
    emoji_attach(&aether_font_20);
    emoji_attach(&aether_font_26);
    emoji_attach(&aether_font_32);
    /* Big readouts carry a deliberate subset of glyphs; falling back to the
     * UI face means an unexpected character is small rather than a box.
     *
     * ALL THREE, WHICH IS WHAT THE COMMENT ALWAYS CLAIMED. Only the 48 px face
     * was ever given one, so the 20 and 28 px readouts -- the Compass dial, a
     * GPS value, the Recorder clock -- drew a box for anything outside ASCII
     * with nothing behind them to catch it. Reported as accents turning into
     * squares in Music, which was a symptom of this rather than of Music.
     *
     * The size below each is deliberate: a fallback glyph should look like a
     * smaller version of the readout, not a different one. */
    aether_display_20.fallback = &aether_font_16;
    aether_display_28.fallback = &aether_font_20;
    aether_display_48.fallback = &aether_font_32;
    aether_display_64.fallback = &aether_font_32;
    aether_digits_88.fallback = &aether_display_64;
    lv_theme_t *theme = lv_theme_default_init(s_display, lv_palette_main(LV_PALETTE_BLUE),
        /* §7's `body` IS THE DEFAULT NOW, not a size screens opt into.
         *
         * Twenty-two screens were audited and the same defect came back from
         * each: a control grown for a finger with 16 px text still in it. The
         * ones that mattered were fixed by hand, and the tail — an Alarms
         * banner, a GPS readout, a Remote ID hint — would have been chased one
         * label at a time forever.
         *
         * A type scale that every screen has to opt into is not a scale, it is
         * a suggestion. This is the opt-out: anything that pins its own font
         * keeps it, and everything else reads at the size the document asked
         * for. What it costs is measured rather than assumed — `--smoke`
         * reports every label wider than its box, in six languages. */
        lv_palette_main(LV_PALETTE_RED), true, &aether_font_26);
    lv_display_set_theme(s_display, theme);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_read_cb);
    os_ui_touch_init(indev);
    /* INPUT FASTER THAN DRAWING.
     *
     * LVGL gives the input device a timer whose period defaults to
     * LV_DEF_REFR_PERIOD -- 33 ms here, so the touchscreen was sampled 30
     * times a second and a drag moved in 33 ms steps. That is the "sliders
     * feel slow" report: not the widget, the sampling.
     *
     * Only the READ timer is shortened. Halving the refresh period as well
     * would double the drawing on a 568x1232 panel to fix an input problem. */
    lv_timer_t *rt = lv_indev_get_read_timer(indev);
    if (rt != NULL) {
        lv_timer_set_period(rt, TOUCH_READ_MS);
    }

    /* TEN PIXELS OF SCROLL LIMIT IS FIVE dp ON THIS PANEL, and that is the
     * same 1 px = 1 dp mistake UI-DESIGN.md records everywhere else -- only
     * here it is LVGL's own default rather than ours.
     *
     * Past this many pixels of travel a press becomes a scroll and the click
     * is cancelled. At 331 ppi, ten pixels is about 0.77 mm: less than a
     * finger moves just being lifted. Inside a scrollable container -- which
     * the notification shade is -- most taps were therefore thrown away. A
     * probe caught it exactly as reported: five presses on the now-playing
     * row, one LV_EVENT_CLICKED.
     *
     * 20 px is the 10 dp LVGL intends at 1x. Deliberate scrolling is
     * unaffected; a finger that means to scroll travels much further. */
    lv_indev_set_scroll_limit(indev, 20);
    lv_indev_set_display(indev, s_display);

    /* This return must not be dropped. It is the only thing that calls
     * lv_display_flush_ready on the normal path, so a failure here is a
     * screen that freezes after one frame with nothing said about why. The
     * board owns the registration because it re-creates the DPI panel when
     * the screen wakes (board_screen_off). */
    if (!board_display_set_flush_done_cb(flush_done, s_display)) {
        ESP_LOGE(TAG, "DPI callbacks failed — flushes will never complete");
    }

    lv_tick_set_cb(tick_get_ms);

    /* RESTORE THE ANGLE BEFORE THE FIRST FRAME, keyboard hold included.
     * Applying only the stored angle, and leaving the keyboard's landscape
     * hold to os_core's first gate tick after the splash, would bring the
     * splash up portrait with an upright preference and the keyboard on, and
     * turn the shell under it. The board
     * has already probed the accessory, so the hold can be resolved here. */
    nvs_handle_t rh;
    if (nvs_open("display", NVS_READONLY, &rh) == ESP_OK) {
        int32_t m = 0;
        /* A device that was on Auto before this build stored -1; upright is
         * the honest reading of "no angle was chosen". */
        if (nvs_get_i32(rh, "rot", &m) == ESP_OK && (m == 0 || m == 90 || m == 180 || m == 270)) {
            s_rot_mode = (int)m;
        }
        int32_t k = 1;
        if (nvs_get_i32(rh, "kbdrot", &k) == ESP_OK) {
            s_kbd_landscape = (k != 0);
        }
        nvs_close(rh);
    }
    s_kbd_held = s_kbd_landscape && bi->has_keyboard;
    apply_rotation(resting_angle());

    board_backlight_on();

    /* Keep LVGL on core 0, away from busy-waiting accessory radios on core 1.
     * Audio tasks share this core at a higher priority so decoding, capture
     * and I2S writes can run before the next screen frame. */
    if (xTaskCreatePinnedToCore(
            lvgl_task, "lvgl", OS_UI_TASK_STACK, NULL, OS_UI_TASK_PRIO, NULL, OS_UI_TASK_CORE) != pdPASS) {
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "LVGL up (%dx%d, %d bpp)", w, h, bpp);
    return ESP_OK;
}
