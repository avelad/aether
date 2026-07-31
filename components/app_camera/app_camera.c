/*
 * Camera — MIPI-CSI preview with a shutter that writes JPEG to the microSD.
 *
 * A capture task pulls frames from board_camera_get() and copies the newest one
 * for the UI. Frames are borrowed from the driver's pool, so each is returned
 * with board_camera_put() immediately: the UI never holds a driver buffer, it
 * draws from our own copy. The shutter encodes that copy with the hardware
 * JPEG encoder. Tapping the thumbnail opens the Gallery on the last shot.
 */
#include "app_camera.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "aether_icons.h"
#include "app_gallery.h"
#include "board.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_core.h"
#include "os_i18n.h"

#define DCIM_DIR  "/sdcard/DCIM"
#define PATHBUF   256
#define JPEG_Q    85
#define THUMB_PX  56

enum { C_NAME, C_NOSD, C_NOCAM, C_SAVED, C_FAILED, C_COUNT };
static const char *const STR[OS_LANG_COUNT][C_COUNT] = {
    [OS_LANG_EN] = {[C_NAME] = "Camera", [C_NOSD] = "microSD not mounted", [C_NOCAM] = "Camera unavailable",
                    [C_SAVED] = "Photo saved", [C_FAILED] = "Couldn't save the photo"},
    [OS_LANG_ES] = {[C_NAME] = "Cámara", [C_NOSD] = "microSD no montada", [C_NOCAM] = "Cámara no disponible",
                    [C_SAVED] = "Foto guardada", [C_FAILED] = "No se pudo guardar la foto"},
    [OS_LANG_FR] = {[C_NAME] = "Appareil photo", [C_NOSD] = "microSD non montée", [C_NOCAM] = "Appareil photo indisponible",
                    [C_SAVED] = "Photo enregistrée", [C_FAILED] = "Impossible d'enregistrer la photo"},
    [OS_LANG_DE] = {[C_NAME] = "Kamera", [C_NOSD] = "microSD nicht eingebunden", [C_NOCAM] = "Kamera nicht verfügbar",
                    [C_SAVED] = "Foto gespeichert", [C_FAILED] = "Foto konnte nicht gespeichert werden"},
    [OS_LANG_IT] = {[C_NAME] = "Fotocamera", [C_NOSD] = "microSD non montata", [C_NOCAM] = "Fotocamera non disponibile",
                    [C_SAVED] = "Foto salvata", [C_FAILED] = "Impossibile salvare la foto"},
    [OS_LANG_PT] = {[C_NAME] = "Câmara", [C_NOSD] = "microSD não montada", [C_NOCAM] = "Câmara indisponível",
                    [C_SAVED] = "Foto guardada", [C_FAILED] = "Não foi possível guardar a foto"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *camera_name(void) { return T(C_NAME); }

/* --- capture task --- */

static volatile bool     s_running;
static volatile bool     s_stop_req;
static TaskHandle_t      s_task;
static SemaphoreHandle_t s_lock;

static uint8_t      *s_frame;        /* our RGB565 copy of the newest frame */
static uint32_t      s_fw, s_fh;
static size_t        s_flen;
static volatile bool s_frame_new;
static volatile bool s_cam_failed;

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

static void capture_task(void *arg)
{
    (void)arg;
    if (!board_camera_start()) {
        s_cam_failed = true;
        s_running = false;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    while (!s_stop_req) {
        board_frame_t f;
        if (!board_camera_get(&f)) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }

        lock();
        if (s_frame == NULL || s_flen != f.len) {
            free(s_frame);
            s_frame = heap_caps_malloc(f.len, MALLOC_CAP_SPIRAM);
            if (!s_frame) s_frame = heap_caps_malloc(f.len, MALLOC_CAP_DEFAULT);
            s_flen = s_frame ? f.len : 0;
        }
        if (s_frame) {
            memcpy(s_frame, f.data, f.len);   /* copy, then hand the buffer back */
            s_fw = f.width;
            s_fh = f.height;
            s_frame_new = true;
        }
        unlock();

        board_camera_put(&f);
    }

    board_camera_stop();
    s_running = false;
    s_stop_req = false;
    s_task = NULL;
    vTaskDelete(NULL);
}

/* --- UI --- */

static lv_obj_t      *s_preview;
static lv_obj_t      *s_thumb;
static lv_obj_t      *s_hint;
static lv_timer_t    *s_ui_timer;
static lv_image_dsc_t s_preview_dsc;
static lv_image_dsc_t s_thumb_dsc;
static uint8_t       *s_thumb_buf;
static char           s_last_path[PATHBUF];

static void free_thumb(void)
{
    if (s_thumb_buf) { free(s_thumb_buf); s_thumb_buf = NULL; }
    memset(&s_thumb_dsc, 0, sizeof(s_thumb_dsc));
}

static void set_hint(const char *msg, uint32_t color)
{
    if (!s_hint) return;
    lv_label_set_text(s_hint, msg);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(color), LV_PART_MAIN);
}

static void ui_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_preview) return;
    if (s_cam_failed) { set_hint(T(C_NOCAM), 0xe5484d); return; }
    if (!s_frame_new) return;

    lock();
    s_frame_new = false;
    bool have = (s_frame != NULL && s_fw && s_fh);
    if (have) {
        s_preview_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_preview_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_preview_dsc.header.w = (uint16_t)s_fw;
        s_preview_dsc.header.h = (uint16_t)s_fh;
        s_preview_dsc.header.stride = s_fw * 2;
        s_preview_dsc.data = s_frame;
        s_preview_dsc.data_size = s_flen;
    }
    unlock();
    if (!have) return;

    lv_image_set_src(s_preview, &s_preview_dsc);
    int32_t vw = lv_obj_get_width(lv_obj_get_parent(s_preview));
    int32_t vh = lv_obj_get_height(lv_obj_get_parent(s_preview));
    uint32_t zx = s_fw ? (uint32_t)(256 * vw) / s_fw : 256;
    uint32_t zy = s_fh ? (uint32_t)(256 * vh) / s_fh : 256;
    uint32_t z = zx < zy ? zx : zy;
    lv_image_set_scale(s_preview, z ? z : 1);
    lv_obj_invalidate(s_preview);
}

static void shutter_cb(lv_event_t *e)
{
    (void)e;
    if (!board_sd_mounted()) { set_hint(T(C_NOSD), 0xe5484d); return; }

    /* Snapshot the frame so the encoder isn't racing the capture task. */
    lock();
    uint32_t w = s_fw, h = s_fh;
    size_t len = s_flen;
    uint8_t *shot = NULL;
    if (s_frame && len) {
        shot = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
        if (!shot) shot = heap_caps_malloc(len, MALLOC_CAP_DEFAULT);
        if (shot) memcpy(shot, s_frame, len);
    }
    unlock();
    if (!shot) { set_hint(T(C_FAILED), 0xe5484d); return; }

    uint8_t *jpg = NULL;
    size_t jpg_len = 0;
    bool ok = board_jpeg_encode_rgb565(shot, w, h, JPEG_Q, &jpg, &jpg_len);

    if (ok) {
        mkdir(DCIM_DIR, 0777);
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        char stamp[32];
        strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        snprintf(s_last_path, sizeof(s_last_path), "%s/IMG_%s.jpg", DCIM_DIR, stamp);

        FILE *f = fopen(s_last_path, "wb");
        ok = (f != NULL) && (fwrite(jpg, 1, jpg_len, f) == jpg_len);
        if (f) fclose(f);
        free(jpg);
    }

    if (ok) {
        /* Reuse the snapshot as the thumbnail — no need to decode the JPEG back. */
        free_thumb();
        s_thumb_buf = shot;
        s_thumb_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_thumb_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_thumb_dsc.header.w = (uint16_t)w;
        s_thumb_dsc.header.h = (uint16_t)h;
        s_thumb_dsc.header.stride = w * 2;
        s_thumb_dsc.data = s_thumb_buf;
        s_thumb_dsc.data_size = len;
        lv_image_set_src(s_thumb, &s_thumb_dsc);
        uint32_t z = w ? (256u * THUMB_PX) / w : 256u;
        lv_image_set_scale(s_thumb, z ? z : 1);
        lv_obj_remove_flag(s_thumb, LV_OBJ_FLAG_HIDDEN);
        set_hint(T(C_SAVED), 0x2f9e44);
    } else {
        free(shot);
        set_hint(T(C_FAILED), 0xe5484d);
    }
}

static void thumb_cb(lv_event_t *e)
{
    (void)e;
    if (s_last_path[0]) app_gallery_show(s_last_path);
}

static void message(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 40, LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    if (!board_sd_mounted()) { message(root, T(C_NOSD)); return; }

    lv_obj_t *stage = lv_obj_create(root);
    lv_obj_set_width(stage, LV_PCT(100));
    lv_obj_set_flex_grow(stage, 1);
    lv_obj_set_style_bg_color(stage, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_border_width(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(stage, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(stage, true, LV_PART_MAIN);
    lv_obj_remove_flag(stage, LV_OBJ_FLAG_SCROLLABLE);

    s_preview = lv_image_create(stage);
    lv_obj_center(s_preview);

    s_hint = lv_label_create(root);
    lv_label_set_text(s_hint, "");
    lv_obj_set_style_text_color(s_hint, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *thumb_box = lv_obj_create(bar);
    lv_obj_set_size(thumb_box, THUMB_PX, THUMB_PX);
    lv_obj_set_style_radius(thumb_box, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(thumb_box, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(thumb_box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(thumb_box, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(thumb_box, true, LV_PART_MAIN);
    lv_obj_remove_flag(thumb_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(thumb_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(thumb_box, thumb_cb, LV_EVENT_CLICKED, NULL);

    s_thumb = lv_image_create(thumb_box);
    lv_obj_center(s_thumb);
    lv_obj_add_flag(s_thumb, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *shutter = lv_button_create(bar);
    lv_obj_set_size(shutter, 72, 72);
    lv_obj_set_style_radius(shutter, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(shutter, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_border_color(shutter, lv_color_hex(0x8b98a5), LV_PART_MAIN);
    lv_obj_set_style_border_width(shutter, 4, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shutter, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(shutter, shutter_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *spacer = lv_obj_create(bar);      /* keeps the shutter centred */
    lv_obj_set_size(spacer, THUMB_PX, THUMB_PX);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(spacer, 0, LV_PART_MAIN);
    lv_obj_remove_flag(spacer, LV_OBJ_FLAG_CLICKABLE);

    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    s_cam_failed = false;
    if (!s_running) {
        s_running = true;
        s_stop_req = false;
        xTaskCreate(capture_task, "camera", 4096, NULL, 4, &s_task);
    }
    s_ui_timer = lv_timer_create(ui_tick, 33, NULL);   /* ~30 fps ceiling */
}

static void on_destroy(void)
{
    if (s_ui_timer) { lv_timer_delete(s_ui_timer); s_ui_timer = NULL; }
    if (s_running) s_stop_req = true;          /* the task closes the pipeline */

    lock();
    free(s_frame);
    s_frame = NULL;
    s_flen = 0;
    s_frame_new = false;
    unlock();

    free_thumb();
    memset(&s_preview_dsc, 0, sizeof(s_preview_dsc));
    s_preview = s_thumb = s_hint = NULL;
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

void app_camera_register(void) { os_app_register(&CAMERA_APP); }
