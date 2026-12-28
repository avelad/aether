/*
 * Camera — MIPI-CSI preview with a shutter that writes JPEG to the microSD.
 *
 * A capture task pulls frames from board_camera_get() and copies the newest one
 * for the UI. Frames are borrowed from the driver's pool, so each is returned
 * with board_camera_put() immediately: the UI never holds a driver buffer, it
 * draws from our own copy. The shutter encodes that copy with the hardware
 * JPEG encoder. Tapping the thumbnail opens the Gallery on the last shot.
 *
 * A second task reads codes out of the preview. It has to be a task: a scan is
 * tens of milliseconds and the preview runs at 30 fps, so doing it in the UI
 * timer would drop every third frame. Nothing it finds is ever acted on -- it
 * raises a banner, and what happens next is a tap.
 */
#include "os_palette.h"
#include "os_storage.h"
#include "app_camera.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "aether_icons.h"
#include "app_gallery.h"
#include "board.h"
#include "codes.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_codeinfo.h"
#include "os_core.h"
#include "os_ui.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "os_power.h"
#include "os_i18n.h"
#include "os_words.h"
#include "esp_attr.h"

#define DCIM_DIR "/sdcard/DCIM"
#define PATHBUF  256
#define JPEG_Q   85
#define THUMB_PX 56

/* Between scans. Four a second is faster than anyone lines a code up, and it
 * leaves the capture task most of the CPU. */
#define SCAN_GAP_MS 200
/* How many scans in a row must come up empty before the banner goes. A code at
 * arm's length drops out for a frame or two whenever the hand moves, and a
 * banner that flickers is worse than one that lingers. */
#define SCAN_FORGET 8

#include "app_camera_i18n_C.inc"

static const char *T(int id)
{
    const char *s = C_STR[os_i18n_lang()][id];
    return s ? s : C_STR[OS_LANG_EN][id];
}
static const char *camera_name(void)
{
    return T(C_NAME);
}

/* --- capture task --- */

/* Which opening of the app a task belongs to. A task runs while its epoch is
 * still the current one and returns as soon as it is not.
 *
 * This replaces a stop flag, and not for tidiness. board_camera_get waits for a
 * frame before giving up, so a task can take a moment to notice it should
 * stop -- and a plain `if (!s_running) start one` then loses: leave the camera
 * and come straight back, on_create sees the old task still running and starts
 * nothing, the old task then exits, and the preview is dead until the app is
 * left and entered again. With an epoch the new task always starts, and the old
 * one retires on its own without anybody waiting for it on the UI thread. */
static volatile uint32_t s_epoch;

static SemaphoreHandle_t s_lock;

/* ONE CAPTURE TASK OWNS THE SENSOR AT A TIME.
 *
 * on_destroy() only retires the capture task; it exits on its next turn and
 * calls board_camera_stop() on the way out -- and board_camera_start() is
 * "already open, carry on" when the device is up. So reopening the camera
 * before the old task had gone (close, another app, back, inside ~0.1 s; or
 * at any point while the old one was still inside its 3 s startup) handed the
 * new task a device the old one then closed and powered off under it, or put
 * both through startup at once. Measured on V1: SCCB writes failing, the
 * watchdog on cam_scan, then "assert failed: csi_dma_trans_done_callback"
 * and a reboot. The new task waits for the old one here, on its own stack;
 * the LVGL task never waits for anything. */
static SemaphoreHandle_t s_cam_owner;

static uint8_t *s_frame;        /* our RGB565 copy of a recent frame */
static uint32_t s_fw, s_fh;
static size_t s_flen;         /* the pixels: s_fw * s_fh * 2 */
static size_t s_fcap;         /* the allocation, rounded up to the cache line */
static volatile bool s_frame_new;
static volatile bool s_cam_failed;

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}
static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

/* The stage's pixel size, measured once the layout is settled. The capture
 * task needs it and cannot ask LVGL for it. */
/* No turn. The sensor is mounted the same way round as the panel is wide, so
 * its frame is already upright -- it is the DEVICE that is portrait and the
 * picture that is landscape, which is why nothing could make both fill the
 * screen and read the right way up at once. 90 and 270 both filled a portrait
 * stage, and both filled it with a picture lying on its side.
 *
 * If it comes out upside down, this is 180: those are the only two values that
 * leave a landscape frame landscape. */
/* 270, established by showing all four on the device and being told which one
 * looked right -- after four attempts at deducing it from photographs of a
 * screen photographing a screen, all four wrong. The sensor and the panel are
 * a quarter turn apart, so upright and filling the screen cannot both happen:
 * upright is what this buys, and the app is held sideways to give it the
 * better of the two shapes. */
#define CAM_MOUNT_TURN 270

/* The quarter turn that stands the sensor's frame up on the screen as it is
 * held right now -- see the capture task for why it depends on the canvas.
 * The preview and the saved photo both use it, so what is saved is what was
 * framed. */
static int upright_turn(void)
{
    const int applied = os_ui_rotation_applied();
    return (applied == 90 || applied == 270) ? 90 : CAM_MOUNT_TURN;
}

static uint32_t s_out_w = 568, s_out_h = 320;
static bool s_letterbox_clear = true;

/* TWO BUFFERS, BECAUSE THEY ARE TWO DIFFERENT PICTURES.
 *
 * s_frame is the sensor's own frame, and it is what the shutter encodes and
 * what the QR scanner reads -- full resolution, no letterbox. s_view is the
 * preview: rotated, scaled and centred by the PPA to the size of the stage.
 * Collapsing them into one is what made the shutter save a black picture,
 * because it was handed the transformed buffer at the stage's dimensions. */
static uint8_t *s_view;
static size_t s_view_len;   /* the pixels: out_w * out_h * 2 */
static size_t s_view_cap;   /* the allocation, rounded up to the cache line */

/* The scanner's and the shutter's full frame: a copy of `f`, by the PPA. */
static void full_frame_copy(const board_frame_t *f)
{
    const size_t align = board_ppa_align();
    const size_t fcap = (f->len + align - 1) / align * align;
    if (s_frame == NULL || s_fcap != fcap) {
        free(s_frame);
        s_frame = heap_caps_aligned_calloc(align, 1, fcap, MALLOC_CAP_SPIRAM);
        s_fcap = s_frame ? fcap : 0;
        s_flen = 0;
    }
    if (s_frame) {
        /* Scale 1, no turn: a copy. The simulator has no PPA and
         * declines, and there the CPU does it. */
        if (!board_ppa_fit(f->data, f->width, f->height, s_frame, s_fcap, f->width, f->height, 0)) {
            memcpy(s_frame, f->data, f->len);
        }
        s_flen = f->len;
        s_fw = f->width;
        s_fh = f->height;
    }
}

/* The preview: `f` turned by `rot` and fitted into out_w x out_h. */
static void view_update(const board_frame_t *f, uint32_t out_w, uint32_t out_h, int rot)
{
    const size_t need = (size_t)out_w * out_h * 2;
    if (s_view == NULL || s_view_len != need) {
        free(s_view);
        /* BOTH THE ADDRESS AND THE SIZE HAVE TO CLEAR THE CACHE LINE.
         * Rounding the allocation up and then handing the PPA the
         * unrounded length is what it rejected, every frame:
         * "out.buffer addr or out.buffer_size not aligned to cache line
         * size". 1013x497x2 is 1006922, which 128 does not divide. */
        const size_t align = board_ppa_align();
        const size_t cap = (need + align - 1) / align * align;
        s_view = heap_caps_aligned_calloc(align, 1, cap, MALLOC_CAP_SPIRAM);
        s_view_len = s_view ? need : 0;
        s_view_cap = s_view ? cap : 0;
        s_letterbox_clear = true;
    }
    if (s_view) {
        /* Only when the margins are new: the transform writes the picture,
         * not the bars around it. */
        if (s_letterbox_clear) {
            memset(s_view, 0, s_view_cap);
            s_letterbox_clear = false;
        }
        if (board_ppa_fit(f->data, f->width, f->height, s_view, s_view_cap, out_w, out_h, rot)) {
            s_frame_new = true;
        }
    }
}

static void capture_task(void *arg)
{
    uint32_t mine = (uint32_t)(uintptr_t)arg;

    /* THE ACCELEROMETER SHARES THE CAMERA'S I2C BUS. Both the ICM20948 and the
     * camera's SCCB are on port 2, and the auto-rotate poll reads the IMU every
     * 700 ms -- which lands inside esp_video's sensor detection often enough to
     * be the difference between detecting the part and reading nonsense out of
     * it. Rotation is locked while this app is open anyway. */

    while (xSemaphoreTake(s_cam_owner, pdMS_TO_TICKS(50)) != pdTRUE) {
        if (s_epoch != mine) {
            vTaskDelete(NULL);
            return;
        }
    }
    if (s_epoch != mine) {          /* retired while waiting its turn */
        xSemaphoreGive(s_cam_owner);
        vTaskDelete(NULL);
        return;
    }

    if (!board_camera_start()) {
        if (s_epoch == mine) {
            s_cam_failed = true;
        }
        xSemaphoreGive(s_cam_owner);
        vTaskDelete(NULL);
        return;
    }

    int64_t full_at = 0;            /* when s_frame was last refreshed */
    while (s_epoch == mine) {
        board_frame_t f;
        if (!board_camera_get(&f)) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        /* ROTATED AND SCALED HERE, IN HARDWARE, ON THIS TASK.
         *
         * A straight copy plus lv_image_set_scale() would resample 1280x720
         * down to the stage on the LVGL task for every single frame. Turning
         * the app sideways makes the display rotation software too, and
         * between them the interface stops answering -- back and home take
         * seconds, the shutter does nothing, and the preview tears.
         *
         * The PPA does rotate, scale and centre in one pass, which is what
         * LILYGO put their preview through. The result already matches the
         * stage, so LVGL draws it 1:1. */
        /* A QUARTER TURN, AND WHICH QUARTER DEPENDS ON THE CANVAS'S SHAPE.
         *
         * It is not a constant, although the display rotation looks as if it
         * cannot matter -- LVGL renders into a canvas of the rotated shape, so
         * what a buffer holds is what the eye sees. That is true of the CONTENT and
         * false of the turn: 90 and 270 both make a portrait frame landscape,
         * and which of them lands upright flips when the canvas itself flips
         * between portrait and landscape.
         *
         * With a constant, the preview comes out UPSIDE DOWN when the
         * keyboard accessory holds the screen sideways.
         *
         * MEASURED AT TWO ANGLES, which is what fixes the parity: 270 is right
         * at 0 (established by showing all four on the device), and 90 is right
         * at 90 (reported as "180 out" against 270). 180 and 270 follow from
         * the same parity and are NOT verified -- nobody has held the device
         * upside down with a camera open. */
        const int rot = upright_turn();

        lock();
        /* ASKED AGAIN UNDER THE LOCK. on_destroy() bumps the epoch and then
         * frees both buffers under it, and this task is usually inside
         * board_camera_get() at that moment. Filling them now would allocate
         * them again, up to 2.8 MB, with nobody left to free them. */
        if (s_epoch != mine) {
            unlock();
            board_camera_put(&f);
            break;
        }
        /* Read under the lock: ui_tick() writes these when the stage resizes. */
        const uint32_t out_w = s_out_w;
        const uint32_t out_h = s_out_h;
        /* THE FULL FRAME IS COPIED FIVE TIMES A SECOND, AND NOT BY THE CPU.
         *
         * A memcpy of every frame starves the core. Measured on V1 at 720p:
         * 1.8 MB from the driver's buffer to ours takes ~110 ms a frame --
         * PSRAM to PSRAM, with the panel and the CSI DMA on the same bus -- so
         * the loop manages 5-6 frames a second, this task (priority 3) is busy
         * for 90% of every second, the scanner has the rest, and IDLE1 has
         * nothing: "task_wdt: IDLE1 (CPU 1)" every five seconds with
         * "CPU 1: camera" or "cam_scan" holding it.
         *
         * Nothing needs a full frame thirty times a second. The scanner reads
         * one every SCAN_GAP_MS and the shutter one per press, so the copy is
         * made at the scanner's pace, and the 2D engine makes it -- a DMA job
         * this task sleeps through. The preview never needed the copy at all:
         * it is transformed straight out of the driver's buffer below. */
        const int64_t now = esp_timer_get_time();
        if (now - full_at >= (int64_t)SCAN_GAP_MS * 1000) {
            full_at = now;
            full_frame_copy(&f);
        }
        view_update(&f, out_w, out_h, rot);
        unlock();

        board_camera_put(&f);
    }

    board_camera_stop();
    xSemaphoreGive(s_cam_owner);
    vTaskDelete(NULL);
}

/* --- reading codes out of the preview --- */

/* Written by the scan task, read by the UI timer, both under s_lock. The UI
 * never touches the scanner's working buffers and the scanner never touches an
 * LVGL object, which is what makes the teardown safe: a task outliving the
 * screen can still finish its scan, and it checks its epoch under the lock
 * before publishing into these. */
EXT_RAM_BSS_ATTR static char s_code[CODES_MAX_TEXT];
static bool s_have_code;
static int s_misses;
/* The QR button's state. Off, the scanner idles instead of scanning: a scene
 * full of text keeps it busy on core 1 for nothing when no code is wanted.
 * Off until asked for -- the camera opens to take photos. Kept across
 * openings of the app, not across boots. */
static volatile bool s_scan_on = false;

/* SCAN A SMALL FRAME, NOT THE SENSOR'S.
 *
 * This handed the decoder the full 1280x720 -- 921,600 pixels -- and it never
 * finished one. The task watchdog said so plainly: "Task watchdog got
 * triggered... IDLE1 (CPU 1)" with "CPU 1: cam_scan" holding the core for over
 * five seconds at a time. Nothing was ever decoded because nothing was ever
 * decoded to the end, which is why a phone read the same code instantly and
 * this did not.
 *
 * 360x640 is 230,400 pixels, a quarter of the work, and a QR filling a useful
 * part of the frame still has several pixels per module at that size. The 2D
 * engine produces it for nothing on the way past, and it comes out the right
 * way up, which the sensor's own frame is not. */
/* 288x512, not 360x640. The cost is not in the pixels but in what the finder
 * makes of them: a scene full of text produces thousands of small dark blobs,
 * every one a candidate corner, and the grouping that follows grows far faster
 * than linearly. Halving the linear size takes a quarter of the pixels and
 * roughly a sixteenth of the grouping.
 *
 * It has to stay big enough to read: a code filling a third of the frame is
 * ~96 px across here, which is three pixels per module for a 25-module code. */
#define SCAN_W 288
#define SCAN_H 512

/* HOW LONG ONE FRAME MAY TAKE. Measured on V1: a clean code reads in well under
 * 0.2 s, and a strongly tilted one of 57 modules, about as dense as SCAN_W has
 * pixels for, in 1.6 s. Clutter with no code in it would go on for minutes, and
 * by then the camera is looking at something else. */
#define SCAN_BUDGET_MS 2000

typedef struct {
    uint32_t epoch;
    int64_t deadline_us;
} scan_limit_t;

/* Asked throughout a scan: the app closed, the button went off, or the frame
 * has had its time. */
static bool scan_over(void *ctx)
{
    const scan_limit_t *l = ctx;
    return s_epoch != l->epoch || !s_scan_on || esp_timer_get_time() >= l->deadline_us;
}

static void scan_task(void *arg)
{
    uint32_t mine = (uint32_t)(uintptr_t)arg;
    uint8_t *buf = NULL;
    size_t cap = 0;

    while (s_epoch == mine) {
        uint32_t w = 0;
        uint32_t h = 0;
        size_t len = 0;

        if (!s_scan_on) {
            vTaskDelay(pdMS_TO_TICKS(SCAN_GAP_MS));
            continue;
        }

        /* Take a copy rather than scanning s_frame in place: the capture task
         * overwrites it thirty times a second, and a scan reading a buffer
         * being rewritten under it would see half of two frames. */
        lock();
        if (s_frame && s_flen && s_fw && s_fh) {
            const size_t need = (size_t)SCAN_W * SCAN_H * 2;
            const size_t align = board_ppa_align();
            const size_t want = (need + align - 1) / align * align;
            if (cap != want) {
                free(buf);
                buf = heap_caps_aligned_calloc(align, 1, want, MALLOC_CAP_SPIRAM);
                cap = buf ? want : 0;
            }
            if (buf && board_ppa_fit(s_frame, s_fw, s_fh, buf, cap, SCAN_W, SCAN_H, CAM_MOUNT_TURN)) {
                w = SCAN_W;
                h = SCAN_H;
                len = need;
            }
        }
        unlock();

        if (!len || !w || !h) {
            vTaskDelay(pdMS_TO_TICKS(SCAN_GAP_MS));
            continue;
        }

        codes_result_t r;
        scan_limit_t limit = {.epoch = mine, .deadline_us = esp_timer_get_time() + SCAN_BUDGET_MS * 1000LL};
        int n = codes_scan_rgb565(buf, (int)w, (int)h, (int)w * 2, &r, 1, scan_over, &limit);

        lock();
        /* A scan that outlived its opening must not put its code on the next
         * one's banner. */
        if (s_epoch != mine) {
            unlock();
            break;
        }
        if (n > 0) {
            memcpy(s_code, r.text, sizeof(s_code));
            s_code[sizeof(s_code) - 1] = '\0';
            s_have_code = true;
            s_misses = 0;
        } else if (s_have_code && ++s_misses >= SCAN_FORGET) {
            s_have_code = false;
        }
        unlock();

        vTaskDelay(pdMS_TO_TICKS(SCAN_GAP_MS));
    }

    free(buf);
    vTaskDelete(NULL);
}

/* --- UI --- */

static lv_obj_t *s_preview;
static lv_obj_t *s_thumb;
static lv_obj_t *s_thumb_box;
static lv_obj_t *s_toast;
static lv_obj_t *s_toast_icon;
static lv_obj_t *s_toast_text;
static lv_obj_t *s_flash;
static lv_obj_t *s_code_btn;
static lv_obj_t *s_qr_btn;
static lv_timer_t *s_ui_timer;
static lv_timer_t *s_toast_timer;
static lv_timer_t *s_save_timer;
/* The frame the shutter took, waiting for save_cb() to encode it. */
static uint8_t *s_shot;
static uint32_t s_shot_w, s_shot_h;
static size_t s_shot_len;
static lv_image_dsc_t s_preview_dsc;
static lv_image_dsc_t s_thumb_dsc;
static uint8_t *s_thumb_buf;
static char s_last_path[PATHBUF];

static void free_thumb(void)
{
    if (s_thumb_buf) {
        free(s_thumb_buf);
        s_thumb_buf = NULL;
    }
    memset(&s_thumb_dsc, 0, sizeof(s_thumb_dsc));
}

#define TOAST_MS 1500

static void toast_expire(lv_timer_t *t)
{
    (void)t;
    s_toast_timer = NULL;               /* one-shot: LVGL deletes it */
    if (s_toast) {
        lv_obj_set_hidden(s_toast, true);
    }
    if (s_thumb_box) {
        lv_obj_set_style_border_width(s_thumb_box, 0, LV_PART_MAIN);
    }
}

/* ON THE PICTURE, NOT BESIDE IT. A label in the root's flex row, between the
 * stage and the controls, would resize the stage with every message, and the
 * PPA would re-fit the preview to it. A pill floating over the
 * stage moves nothing. A confirmation goes by itself after `ms`; an error
 * (`ms` 0) stays until the next one replaces it. */
static void toast(const char *sym, uint32_t color, const char *msg, uint32_t ms)
{
    if (!s_toast) {
        return;
    }
    /* ui_tick() repeats "camera unavailable" thirty times a second. */
    if (!ms && !s_toast_timer && !lv_obj_is_hidden(s_toast) &&
        !strcmp(lv_label_get_text(s_toast_text), msg)) {
        return;
    }
    if (s_toast_timer) {
        lv_timer_delete(s_toast_timer);
        s_toast_timer = NULL;
    }
    lv_label_set_text(s_toast_icon, sym);
    lv_obj_set_style_text_color(s_toast_icon, lv_color_hex(color), LV_PART_MAIN);
    lv_label_set_text(s_toast_text, msg);
    lv_obj_set_hidden(s_toast, false);
    if (ms) {
        s_toast_timer = lv_timer_create(toast_expire, ms, NULL);
        lv_timer_set_repeat_count(s_toast_timer, 1);
    }
}

static void toast_err(const char *msg)
{
    toast(AETHER_SYM_WARNING, OS_C_BAD, msg, 0);
}

/* The banner follows whatever the scan task last published. Reading it needs
 * the lock and drawing it must not hold one, so the text is copied out first. */
static void refresh_code_btn(void)
{
    if (!s_code_btn) {
        return;
    }

    char text[CODES_MAX_TEXT];
    lock();
    bool have = s_have_code;
    if (have) {
        memcpy(text, s_code, sizeof(text));
    }
    unlock();

    if (!have) {
        lv_obj_set_hidden(s_code_btn, true);
        return;
    }
    lv_obj_set_hidden(s_code_btn, false);
    const char *kind = os_codeinfo_kind(text);
    lv_label_set_text_fmt(
        lv_obj_get_child(s_code_btn, 0), "%s%s%s", T(C_CODE_FOUND), kind ? "  ·  " : "", kind ? kind : "");
}

static void code_btn_cb(lv_event_t *e)
{
    (void)e;
    char text[CODES_MAX_TEXT];
    lock();
    bool have = s_have_code;
    if (have) {
        memcpy(text, s_code, sizeof(text));
    }
    unlock();
    if (have) {
        os_codeinfo_show(text);
    }
}

static void refresh_qr_btn(void)
{
    if (!s_qr_btn) {
        return;
    }
    lv_obj_set_style_bg_color(s_qr_btn, lv_color_hex(s_scan_on ? OS_C_BLUE : OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lv_obj_get_child(s_qr_btn, 0), lv_color_hex(s_scan_on ? OS_C_WHITE : OS_C_DIM), LV_PART_MAIN);
}

static void qr_btn_cb(lv_event_t *e)
{
    (void)e;
    s_scan_on = !s_scan_on;
    if (!s_scan_on) {
        lock();
        s_have_code = false;
        s_misses = 0;
        unlock();
        refresh_code_btn();
    }
    refresh_qr_btn();
    toast(AETHER_SYM_QR, s_scan_on ? OS_C_LINK : OS_C_DIM, T(s_scan_on ? C_SCAN_ON : C_SCAN_OFF), TOAST_MS);
}

static void ui_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_preview) {
        return;
    }
    /* Not over a confirmation that is still up: it comes back once that goes. */
    if (s_cam_failed) {
        if (!s_toast_timer) {
            toast_err(T(C_NOCAM));
        }
        return;
    }

    /* MEASURE THE STAGE EVERY TICK, NOT ONCE AT on_create().
     *
     * Measuring it once is wrong twice over. The rotation is applied at the
     * top of on_create() but the display has not resized by the time the
     * layout is forced, so the stage still measures portrait -- and the PPA
     * would write a portrait picture drawn 1:1 in the middle of a landscape
     * stage, upright and a quarter of the size it should be. And it would
     * stay wrong if the rotation setting changed underneath.
     *
     * Reading it here costs two integers on a timer that already runs, and
     * the capture task reallocates when it sees the number move. */
    {
        lv_obj_t *stage = lv_obj_get_parent(s_preview);
        const int32_t w = lv_obj_get_width(stage) & ~1;
        const int32_t h = lv_obj_get_height(stage) & ~1;
        if (w > 1 && h > 1 && ((uint32_t)w != s_out_w || (uint32_t)h != s_out_h)) {
            lock();
            s_out_w = (uint32_t)w;
            s_out_h = (uint32_t)h;
            unlock();
        }
    }

    refresh_code_btn();
    if (!s_frame_new) {
        return;
    }

    lock();
    s_frame_new = false;
    /* The PREVIEW buffer, already the size of the stage. s_frame is the
     * sensor's frame and belongs to the shutter and the scanner. */
    bool have = (s_view != NULL && s_out_w && s_out_h);
    if (have) {
        s_preview_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_preview_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_preview_dsc.header.w = (uint16_t)s_out_w;
        s_preview_dsc.header.h = (uint16_t)s_out_h;
        s_preview_dsc.header.stride = s_out_w * 2;
        s_preview_dsc.data = s_view;
        s_preview_dsc.data_size = s_view_len;
    }
    unlock();
    if (!have) {
        return;
    }

    lv_image_set_src(s_preview, &s_preview_dsc);
    /* DRAWN 1:1. The PPA already fitted it to the stage, so asking LVGL to
     * scale as well would put the software resampler back in the UI task --
     * which is the thing that made the interface stop answering. */
    lv_image_set_scale(s_preview, 256);
    lv_obj_invalidate(s_preview);
}

static void save_cb(lv_timer_t *t);

static void shutter_cb(lv_event_t *e)
{
    (void)e;
    if (s_save_timer) {
        return;           /* the last shot is still being saved */
    }
    if (!board_sd_mounted()) {
        toast_err(os_word(OS_W_CARD_NOT_MOUNTED));
        return;
    }

    /* Snapshot the frame so the encoder isn't racing the capture task.
     *
     * SAVED THE WAY THE PREVIEW SHOWS IT. The sensor's frame is a quarter
     * turn from the screen, and the preview is turned by the PPA on its way
     * to the stage -- a photo encoded straight from the sensor would open
     * lying on its side. Same turn, same engine, scale 1, and straight out of
     * s_frame: copying it first would be another 1.8 MB memcpy, ~110 ms on
     * this task. The simulator has no PPA and saves the frame as
     * it comes. */
    lock();
    uint32_t w = s_fw;
    uint32_t h = s_fh;
    size_t len = s_flen;
    uint8_t *shot = NULL;
    if (s_frame && len) {
        const int turn = upright_turn();
        const bool swap = (turn == 90 || turn == 270);
        const uint32_t uw = swap ? h : w;
        const uint32_t uh = swap ? w : h;
        const size_t align = board_ppa_align();
        const size_t cap = (len + align - 1) / align * align;
        shot = heap_caps_aligned_calloc(align, 1, cap, MALLOC_CAP_SPIRAM);
        if (shot && board_ppa_fit(s_frame, w, h, shot, cap, uw, uh, turn)) {
            w = uw;
            h = uh;
        } else if (shot) {
            memcpy(shot, s_frame, len);
        }
    }
    unlock();
    /* No frame because there is no camera is not a failed save: saying so
     * sent the last report looking at the card instead of the sensor. */
    if (!shot) {
        toast_err(T(s_cam_failed ? C_NOCAM : C_FAILED));
        return;
    }

    /* FLASH FIRST, ENCODE AFTER. The encode and the write hold this task for
     * a good part of a second, and done here nothing would be drawn until
     * they finished -- the press would look ignored. The flash goes up now,
     * the next refresh draws it, and save_cb() takes it down when the file
     * is written, so it lasts exactly as long as the save. */
    s_shot = shot;
    s_shot_w = w;
    s_shot_h = h;
    s_shot_len = len;
    if (s_flash) {
        lv_obj_set_hidden(s_flash, false);
    }
    s_save_timer = lv_timer_create(save_cb, 40, NULL);
    lv_timer_set_repeat_count(s_save_timer, 1);
}

static void save_cb(lv_timer_t *t)
{
    (void)t;
    s_save_timer = NULL;                /* one-shot: LVGL deletes it */
    uint8_t *shot = s_shot;
    uint32_t w = s_shot_w;
    uint32_t h = s_shot_h;
    size_t len = s_shot_len;
    s_shot = NULL;
    if (!shot) {
        return;
    }

    uint8_t *jpg = NULL;
    size_t jpg_len = 0;
    bool ok = board_jpeg_encode_rgb565(shot, w, h, JPEG_Q, &jpg, &jpg_len);

    if (ok) {
        os_storage_ensure(DCIM_DIR);
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        char stamp[32];
        strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        snprintf(s_last_path, sizeof(s_last_path), "%s/IMG_%s.jpg", DCIM_DIR, stamp);

        FILE *f = fopen(s_last_path, "wb");
        ok = (f != NULL) && (fwrite(jpg, 1, jpg_len, f) == jpg_len);
        if (f) {
            fclose(f);
        }
        free(jpg);
    }

    if (ok) {
        /* The thumbnail is the snapshot, shrunk by the 2D engine -- no need to
         * decode the JPEG back. Keeping the whole frame as a 56 px icon held a
         * full frame of PSRAM for as long as the app was open, which is the
         * margin the NEXT shot's encoder needs. The simulator has no PPA and
         * keeps the frame. */
        free_thumb();
        const size_t align = board_ppa_align();
        /* No smaller than 1/16 of the frame: that is the PPA's floor ("invalid
         * scale" below it), and LVGL takes the last step down to THUMB_PX on
         * an image that small for nothing. The long side is the one that has
         * to fit the box, and the photo is portrait now. */
        const uint32_t lng = w > h ? w : h;
        const uint32_t tl = (lng + 15) / 16 > THUMB_PX ? (lng + 15) / 16 : THUMB_PX;
        const uint32_t tw = w >= h ? tl : (tl * w + h / 2) / h;
        const uint32_t th = w >= h ? (tl * h + w / 2) / w : tl;
        const size_t tlen = (size_t)tw * th * 2;
        const size_t tcap = (tlen + align - 1) / align * align;
        uint8_t *small = heap_caps_aligned_calloc(align, 1, tcap, MALLOC_CAP_SPIRAM);
        if (small && board_ppa_fit(shot, w, h, small, tcap, tw, th, 0)) {
            free(shot);
            shot = small;
            w = tw;
            h = th;
            len = tlen;
        } else {
            free(small);
        }
        s_thumb_buf = shot;
        s_thumb_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_thumb_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_thumb_dsc.header.w = (uint16_t)w;
        s_thumb_dsc.header.h = (uint16_t)h;
        s_thumb_dsc.header.stride = w * 2;
        s_thumb_dsc.data = s_thumb_buf;
        s_thumb_dsc.data_size = len;
        lv_image_set_src(s_thumb, &s_thumb_dsc);
        const uint32_t big = w > h ? w : h;   /* the long side fits the box */
        uint32_t z = big ? (256u * THUMB_PX) / big : 256u;
        lv_image_set_scale(s_thumb, z ? z : 1);
        lv_obj_set_hidden(s_thumb, false);
        /* The thumbnail rings green for as long as the toast is up: the
         * picture that just landed, said without words. */
        lv_obj_set_style_border_width(s_thumb_box, 3, LV_PART_MAIN);
        toast(AETHER_SYM_CHECK, OS_C_GOOD, T(C_SAVED), TOAST_MS);
    } else {
        free(shot);
        toast_err(T(C_FAILED));
    }
    if (s_flash) {
        lv_obj_set_hidden(s_flash, true);
    }
}

static void thumb_cb(lv_event_t *e)
{
    (void)e;
    if (s_last_path[0]) {
        app_gallery_show(s_last_path);
    }
}

static void message(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 40, LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    /* THE SCREEN STAYS ON WHILE THIS APP IS OPEN. It is here to be watched --
     * a reading that changes as you move, or a scan filling in front of you --
     * and a screen that goes dark mid-look is the app failing at its one job.
     * Released on the way out, which restarts the user's own timeout from that
     * moment. */
    os_power_wake_lock();

    /* SIDEWAYS, BECAUSE THE SENSOR IS AND THE DEVICE IS NOT.
     *
     * The camera is landscape and the device is portrait, and no arrangement
     * makes that free: upright in a portrait stage is a letterboxed strip
     * using about 40% of the screen, upright in a landscape one fills about
     * 63%. Filling a portrait screen completely, as this did for a while, only
     * looked better because the picture was lying on its side.
     *
     * Rotation is held for as long as the app is open and the preference is
     * left alone -- os_ui_set_rotation_mode() writes to NVS, which is right
     * for a setting and wrong for this. */
    os_ui_rotation_override(90);

    /* (superseded) PORTRAIT, BECAUSE THE CAMERA IS -- and it is not the same thing as the
     * sensor's buffer being 1280x720.
     *
     * This app was turned sideways on the reasoning that a 16:9 sensor wants a
     * wide screen. The measurement says otherwise: the module is mounted
     * turned, so the picture has to be rotated a quarter turn to be the right
     * way up, and once it is, it is 720x1280. The field of view is portrait.
     *
     *   src 1280x720 -> dst 1012x500, rotated src 720x1280, scale 0.391,
     *   placed 281x500
     *
     * That is a 281 px strip in a 1012 px stage. Upright in a portrait stage
     * it is 543x966 of a 552x966 one. The 82% figure that justified turning
     * the app was computed from the buffer's shape without checking how the
     * sensor sits in the device. */
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(root, 10, LV_PART_MAIN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if (!board_sd_mounted()) {
        message(root, os_word(OS_W_CARD_NOT_MOUNTED));
        return;
    }

    /* Down the side: a bottom bar costs 108 px of a 568 px height once the app
     * is sideways, and that comes out of the picture. Width is the surplus.
     *
     * THE LEFT SIDE, ON EVERY PANEL. At 90 degrees the shell's rail is on the
     * right, and on the V1 TFT the front camera's hole sits in the middle of
     * it -- level with a shutter centred down a right-hand column, a finger's
     * width away. On the left the controls are clear of the hole and of the
     * rail's keys, and one layout everywhere is one layout to test. */
    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_height(bar, LV_PCT(100));
    lv_obj_set_width(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(bar, false);

    s_thumb_box = lv_obj_create(bar);
    lv_obj_set_size(s_thumb_box, THUMB_PX, THUMB_PX);
    /* It shows the last shot and opens the Gallery. The picture stays 56 px —
     * it is a preview, not a button — and the target reaches the floor. */
    os_touch_reach(s_thumb_box, THUMB_PX, THUMB_PX);
    lv_obj_set_style_radius(s_thumb_box, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_thumb_box, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_thumb_box, 0, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_thumb_box, lv_color_hex(OS_C_GOOD), LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_thumb_box, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(s_thumb_box, true, LV_PART_MAIN);
    lv_obj_set_scrollable(s_thumb_box, false);
    lv_obj_set_clickable(s_thumb_box, true);
    lv_obj_add_event_cb(s_thumb_box, thumb_cb, LV_EVENT_CLICKED, NULL);

    s_thumb = lv_image_create(s_thumb_box);
    lv_obj_center(s_thumb);
    lv_obj_set_hidden(s_thumb, true);

    lv_obj_t *shutter = lv_button_create(bar);
    lv_obj_set_size(shutter, 80, 80);
    os_touch_reach(shutter, 80, 80);   /* §2: drawing stays, target reaches */
    lv_obj_set_style_radius(shutter, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(shutter, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_border_color(shutter, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_set_style_border_width(shutter, 4, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shutter, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(shutter, shutter_cb, LV_EVENT_CLICKED, NULL);

    /* Same size as the thumbnail, so the shutter stays centred between them. */
    s_qr_btn = lv_button_create(bar);
    lv_obj_set_size(s_qr_btn, THUMB_PX, THUMB_PX);
    os_touch_reach(s_qr_btn, THUMB_PX, THUMB_PX);
    lv_obj_set_style_radius(s_qr_btn, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_qr_btn, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_qr_btn, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_qr_btn, qr_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *qr_icon = lv_label_create(s_qr_btn);
    lv_obj_set_style_text_font(qr_icon, &aether_icons_28, LV_PART_MAIN);
    lv_label_set_text(qr_icon, AETHER_SYM_QR);
    lv_obj_center(qr_icon);
    refresh_qr_btn();

    lv_obj_t *stage = lv_obj_create(root);
    lv_obj_set_height(stage, LV_PCT(100));
    lv_obj_set_flex_grow(stage, 1);
    lv_obj_set_style_bg_color(stage, lv_color_hex(OS_C_BG), LV_PART_MAIN);
    lv_obj_set_style_border_width(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(stage, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(stage, true, LV_PART_MAIN);
    lv_obj_set_scrollable(stage, false);

    s_preview = lv_image_create(stage);
    lv_obj_center(s_preview);

    /* Over the bottom of the preview, only while a code is in view. Never
     * automatic: it says what was found and waits to be pressed. */
    s_code_btn = lv_button_create(stage);
    lv_obj_set_width(s_code_btn, LV_PCT(90));
    lv_obj_align(s_code_btn, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(s_code_btn, lv_color_hex(OS_C_BLUE), LV_PART_MAIN);
    lv_obj_set_style_radius(s_code_btn, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_code_btn, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_code_btn, code_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_hidden(s_code_btn, true);
    lv_obj_t *code_lbl = lv_label_create(s_code_btn);
    lv_label_set_text(code_lbl, "");
    lv_obj_center(code_lbl);

    /* The shutter's flash, up for as long as the save takes (save_cb()). */
    s_flash = lv_obj_create(stage);
    lv_obj_set_size(s_flash, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_flash, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_flash, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_flash, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_flash, 0, LV_PART_MAIN);
    lv_obj_set_clickable(s_flash, false);
    lv_obj_set_hidden(s_flash, true);

    /* Last, so it draws over the code banner and the flash. Not clickable:
     * a container is, by default, and this one would swallow nothing useful. */
    s_toast = lv_obj_create(stage);
    lv_obj_set_size(s_toast, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(s_toast, LV_ALIGN_TOP_MID, 0, 16);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(OS_C_WELL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_toast, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_toast, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_toast, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_toast, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_toast, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_toast, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_toast, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(s_toast, false);
    lv_obj_set_clickable(s_toast, false);
    lv_obj_set_hidden(s_toast, true);
    s_toast_icon = lv_label_create(s_toast);
    lv_obj_set_style_text_font(s_toast_icon, &aether_icons_28, LV_PART_MAIN);
    lv_label_set_text(s_toast_icon, "");
    s_toast_text = lv_label_create(s_toast);
    lv_obj_set_style_text_color(s_toast_text, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_label_set_text(s_toast_text, "");

    /* The real size comes from ui_tick(), which measures the stage on every
     * turn -- the display has not finished resizing to the rotation by now,
     * and measuring here once is what put a portrait picture in a landscape
     * stage. This only has to be even and non-zero so the first frame has
     * somewhere to go. */
    lv_obj_update_layout(root);
    s_letterbox_clear = true;
    if (!board_ppa_init()) {
        ESP_LOGW("camera", "no PPA client; the preview will not be transformed");
    }

    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_cam_owner) {
        s_cam_owner = xSemaphoreCreateMutex();
    }
    s_cam_failed = false;
    if (!s_cam_owner) {
        s_cam_failed = true;
        return;
    }

    lock();
    s_have_code = false;
    s_misses = 0;
    unlock();

    /* A new epoch retires whatever is left of the last one and starts this
     * one's pair. The scanner sits below the capture task: a dropped frame is
     * visible and a scan arriving 200 ms later is not. */
    /* 8 KB, not 4. The scanner calls the whole QR pipeline, and 4 KB left it
     * no room for the ordinary frames on top of it — the decoder's own buffers
     * are off the stack now, but a task doing real work with 4 KB is a bet
     * rather than a budget. The capture task matches it: both touch the same
     * driver and camera paths. */
    /* CHECKED, BECAUSE A TASK THAT IS NOT CREATED EXPLAINS NOTHING.
     *
     * Both returns were thrown away. Opening the camera while music played
     * produced no log line at all -- not a failure, not a detection, nothing
     * -- which is only possible if the code that logs never ran. These two
     * stacks are 16 KB of internal RAM between them, and internal RAM is what
     * runs short once another app is holding its own.
     *
     * The scanner is optional: no scan task means no codes, not no camera. */
    uint32_t epoch = ++s_epoch;
    /* BELOW THE MUSIC. At the same priority on core 1 they would take turns --
     * and the burst of work that opening the camera is would leave the decoder
     * short often enough to be heard. A dropped preview frame is invisible; an empty
     * audio ring is not. The scanner drops another step for the same reason:
     * it is the least urgent thing on the core by a wide margin. */
    if (xTaskCreatePinnedToCore(capture_task, "camera", 8192, (void *)(uintptr_t)epoch, 3, NULL, 1) !=
        pdPASS) {
        ESP_LOGE("camera", "capture task would not start (%u B internal free)",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        s_cam_failed = true;
        return;
    }
    if (xTaskCreatePinnedToCore(scan_task, "cam_scan", 8192, (void *)(uintptr_t)epoch, 2, NULL, 1) !=
        pdPASS) {
        ESP_LOGW("camera", "no scan task; codes will not be read");
    }

    s_ui_timer = lv_timer_create(ui_tick, 33, NULL);   /* ~30 fps ceiling */
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    os_ui_rotation_override_clear();
    if (s_ui_timer) {
        lv_timer_delete(s_ui_timer);
        s_ui_timer = NULL;
    }
    if (s_toast_timer) {
        lv_timer_delete(s_toast_timer);
        s_toast_timer = NULL;
    }
    if (s_save_timer) {
        lv_timer_delete(s_save_timer);
        s_save_timer = NULL;
    }
    free(s_shot);
    s_shot = NULL;

    /* Both tasks retire on their own and nothing waits for them here: they
     * touch only the state below, under the lock, and no LVGL object at all.
     * THE BUMP COMES BEFORE THE LOCK: each task checks its epoch after taking
     * it, so whoever gets in after this block sees itself retired and leaves
     * the freed buffers alone. */
    s_epoch++;

    lock();
    free(s_view);
    s_view = NULL;
    s_view_len = s_view_cap = 0;
    free(s_frame);
    s_frame = NULL;
    s_flen = s_fcap = 0;
    s_frame_new = false;
    s_have_code = false;
    s_misses = 0;
    unlock();

    free_thumb();
    memset(&s_preview_dsc, 0, sizeof(s_preview_dsc));
    s_preview = s_thumb = s_thumb_box = s_code_btn = s_qr_btn = NULL;
    s_toast = s_toast_icon = s_toast_text = s_flash = NULL;
}

static const os_app_t CAMERA_APP = {
    .id = "camera",
    .name = camera_name,
    .icon = AETHER_SYM_CAMERA,
    .color = 0x4c8dff,
    .needs_sd = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_camera_register(void)
{
    os_app_register(&CAMERA_APP);
}
