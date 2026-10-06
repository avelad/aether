/*
 * Gallery — views JPEG/PNG off the microSD.
 *
 * LVGL's FS drivers are disabled, so images are read into PSRAM and handed over
 * in memory. PNG goes to LODEPNG still encoded (LV_COLOR_FORMAT_RAW); JPEG is
 * decoded to RGB565 up front by board_jpeg_decode_rgb565(), because the viewer
 * always scales and LVGL's TJPGD decoder works in areas -- a scaled RAW jpeg
 * makes the transform re-decode the file for every strip, and the refresh never
 * finishes. Dimensions are parsed here because LVGL needs w/h in the descriptor
 * before it opens a VARIABLE source.
 */
#include "app_gallery.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lvgl_private.h"   /* lv_image_cache_drop(): private API since LVGL 9.6 */
#include "esp_timer.h"
#include "esp_log.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_heap_caps.h"
#include "os_empty.h"
#include "os_dirwalk.h"
#include "os_text.h"
#include "os_core.h"
#include "os_metrics.h"
#include "os_i18n.h"
#include "os_list.h"
#include "codes.h"
#include "os_codeinfo.h"
#include "os_swipe.h"
#include "esp_attr.h"

#define DCIM_DIR    "/sdcard/DCIM"
#define ROOT_DIR    "/sdcard"
/* A FAT long name, not a guess. 64 truncated a real album folder and
 * left this app browsing a directory that does not exist. */
#define NAME_LEN    OS_DIR_NAME_MAX
#define PATHBUF     256
#define IMG_MAX     (4 * 1024 * 1024)   /* refuse absurd files */
/* And what a file may become once decoded: 12 MB is a little over 6 megapixels,
 * comfortably past anything this camera produces, and still something PSRAM can
 * hold without starving the rest of the system. */
#define DECODED_MAX (12u * 1024 * 1024)

#include "app_gallery_i18n_G.inc"


static const char *T(int id)
{
    const char *s = G_STR[os_i18n_lang()][id];
    return s ? s : G_STR[OS_LANG_EN][id];
}
static const char *gallery_name(void) { return T(G_NAME); }

/* --- library --- */

typedef struct {
    char name[NAME_LEN];
    bool isdir;
    long size;
} entry_t;

static entry_t  *s_entries;            /* grown on demand; no fixed ceiling */
static int       s_count, s_ecap;      /* entries (folders + images) */

static entry_t *entry_push(void)
{
    if (s_count == s_ecap) {
        int cap = s_ecap ? s_ecap * 2 : 64;
        entry_t *n = realloc(s_entries, (size_t)cap * sizeof(entry_t));
        if (!n) return NULL;
        s_entries = n;
        s_ecap = cap;
    }
    return &s_entries[s_count++];
}
static int       s_images;             /* image entries only */
static char      s_dir[PATHBUF] = ROOT_DIR;
static bool      s_fresh_open = true;   /* opening, not returning */
static int       s_index;              /* entry index open in the viewer */
static char      s_pending[PATHBUF * 2];
static lv_obj_t *s_list;
static lv_obj_t *s_path_lbl;

static bool is_image(const char *name)
{
    return os_dirwalk_ext_is(name, ".jpg") || os_dirwalk_ext_is(name, ".jpeg") ||
           os_dirwalk_ext_is(name, ".png");
}

static void take_entry(const os_dir_entry_t *de, void *user)
{
    (void)user;
    /* Folders, and only pictures. That filter is the whole difference between
     * this app's listing and the Files app's. */
    if (!de->isdir && !is_image(de->name)) return;
    entry_t *en = entry_push();
    if (!en) return;
    strlcpy(en->name, de->name, NAME_LEN);
    en->isdir = de->isdir;
    en->size = de->size;
    if (!de->isdir) s_images++;
}

static void scan_dir(void)
{
    s_count = 0;
    s_images = 0;
    if (!board_sd_mounted()) return;
    os_dirwalk(s_dir, take_entry, NULL);
}

/* Start in DCIM when it exists — that's where the Camera saves. */
static void scan_start_dir(void)
{
    struct stat st;
    strlcpy(s_dir, (stat(DCIM_DIR, &st) == 0 && S_ISDIR(st.st_mode)) ? DCIM_DIR : ROOT_DIR,
            sizeof(s_dir));
    scan_dir();
}

/* --- image loading --- */

static uint8_t       *s_buf;
/* The decoded photo fitted to the stage by the 2D engine and drawn 1:1. Kept
 * across images; only reallocated when the stage changes size. */
static uint32_t       s_full_w, s_full_h;   /* the decoded picture's own size */
static uint8_t       *s_fit;
static size_t         s_fit_cap;
static lv_image_dsc_t s_dsc;

/* What the picture on screen holds, refreshed whenever the picture changes. */
EXT_RAM_BSS_ATTR static codes_result_t s_codes[4];
static int            s_ncodes;
/* What the button last showed. Reset with every scan, not kept for the life
 * of the firmware: it was a function static, so after one QR had been shown a
 * second one scanned in under the 300 ms poll (89-96 ms for a clean code on
 * V1) went from 1 to 1 as far as this could tell -- the scan found the code
 * and the button over the NEW viewer stayed hidden. */
static int s_code_last = -1;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static bool image_size(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    if (n > 24 && d[0] == 0x89 && memcmp(d + 1, "PNG", 3) == 0) {
        *w = be32(d + 16);
        *h = be32(d + 20);
        return *w && *h;
    }
    if (n > 4 && d[0] == 0xFF && d[1] == 0xD8) {
        size_t i = 2;
        while (i + 9 < n) {
            if (d[i] != 0xFF) { i++; continue; }
            uint8_t m = d[i + 1];
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
            uint32_t seg = ((uint32_t)d[i + 2] << 8) | d[i + 3];
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                *h = ((uint32_t)d[i + 5] << 8) | d[i + 6];
                *w = ((uint32_t)d[i + 7] << 8) | d[i + 8];
                return *w && *h;
            }
            if (seg < 2) break;
            i += 2 + seg;
        }
    }
    return false;
}

/* The grey a PNG's scan reads, made from the same decode as its pixels
 * (png_decode) and handed to the scan task when the picture is shown. */
static uint8_t *s_png_gray;
static int      s_png_gw, s_png_gh;

static bool png_decode(size_t len);

static void free_image(void)
{
    s_ncodes = 0;
    free(s_png_gray);
    s_png_gray = NULL;
    if (s_buf) { free(s_buf); s_buf = NULL; }
    /* s_fit is not freed here: it is sized by the stage, not by the picture,
     * and the next image wants the same one. It goes with the app. */
    memset(&s_dsc, 0, sizeof(s_dsc));
}

static bool load_image(int idx)
{
    free_image();
    if (idx < 0 || idx >= s_count || s_entries[idx].isdir) return false;
    if (s_entries[idx].size <= 0 || s_entries[idx].size > IMG_MAX) return false;

    char path[PATHBUF * 2];
    snprintf(path, sizeof(path), "%s/%s", s_dir, s_entries[idx].name);
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    size_t len = (size_t)s_entries[idx].size;
    s_buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (!s_buf) s_buf = heap_caps_malloc(len, MALLOC_CAP_DEFAULT);
    if (!s_buf) { fclose(f); return false; }

    size_t got = fread(s_buf, 1, len, f);
    fclose(f);

    uint32_t w = 0, h = 0;
    if (got != len || !image_size(s_buf, got, &w, &h)) { free_image(); return false; }

    /* Decode JPEG here rather than letting LVGL do it while drawing.
     *
     * The viewer always scales -- a photo is never exactly the size of the
     * stage -- and a scaled LV_COLOR_FORMAT_RAW image is a trap. LVGL's TJPGD
     * decoder works in areas, not whole frames, so the transform asks it for a
     * strip, then another, and the whole JPEG is decoded again for each one. It
     * does not deadlock; the refresh simply never finishes, with the draw lock
     * held, so the device stops dead and the simulator has to be killed. Every
     * JPEG did it, not just large ones: opening a photo from the Camera's
     * thumbnail was enough. Music had the identical bug in its cover art.
     *
     * board_jpeg_decode_rgb565() is the decoder Maps already leans on: hardware
     * on the P4, TJPGD on the host. One decode, one bitmap, and the scale is
     * then an ordinary transform over real pixels.
     *
     * PNG goes the same way (png_decode), for a different reason: LVGL's image
     * cache is off, so a PNG handed over encoded was decoded again on EVERY
     * redraw -- measured on V1, 0.85 s each for a 1480 px one, half a dozen
     * times in ten seconds of just looking at it. */
    if (w && h && s_buf[0] == 0xFF && s_buf[1] == 0xD8) {
        /* IMG_MAX bounds the FILE; this bounds what it becomes. A 4 MB JPEG can
         * be 24 megapixels, which is 48 MB of RGB565 and nowhere to put it. Say
         * so through the viewer's existing "cannot show this" state rather than
         * failing an allocation halfway down. */
        if ((uint64_t)w * h * 2 > DECODED_MAX) { free_image(); return false; }

        uint8_t *px = NULL;
        size_t   px_len = 0;
        uint32_t dw = 0, dh = 0;
        if (!board_jpeg_decode_rgb565(s_buf, got, &px, &px_len, &dw, &dh) || !px) {
            free_image();
            return false;
        }
        free(s_buf);
        s_buf = px;
        s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_dsc.header.w = (uint16_t)dw;
        s_dsc.header.h = (uint16_t)dh;
        s_dsc.header.stride = dw * 2;
        s_dsc.data = s_buf;
        s_dsc.data_size = (uint32_t)px_len;
        s_full_w = dw;
        s_full_h = dh;
        return true;
    }

    /* lodepng decodes to ARGB8888 before it becomes RGB565 here, so that is
     * the size to bound. */
    if ((uint64_t)w * h * 4 > DECODED_MAX || !png_decode(got)) { free_image(); return false; }
    return true;
}

/* --- viewer --- */

static lv_obj_t *s_img;
static lv_obj_t *s_fail;
static lv_obj_t *s_caption;

/* Viewer navigation walks entries but skips folders. */
static int step_image(int from, int dir)
{
    if (s_images == 0) return -1;
    int i = from;
    for (int n = 0; n < s_count + 1; n++) {
        i += dir;
        if (i < 0) i = s_count - 1;
        if (i >= s_count) i = 0;
        if (!s_entries[i].isdir) return i;
    }
    return -1;
}

static int image_ordinal(int idx)          /* 1-based position among images */
{
    int n = 0;
    for (int i = 0; i <= idx && i < s_count; i++) if (!s_entries[i].isdir) n++;
    return n;
}

/* --- codes in the picture ---
 *
 * Free, or nearly: the viewer has already decoded the image to RGB565, so the
 * scanner reads the buffer that is on screen rather than touching the file
 * again. A PNG's grey is made in the same pass as its pixels (png_decode). */
static lv_obj_t      *s_code_btn;

static void code_btn_cb(lv_event_t *e)
{
    (void)e;
    if (s_ncodes > 0) os_codeinfo_show(s_codes[0].text);
}

/* Small enough to finish, big enough to read. See the camera's scan task: the
 * decoder handed a full frame never returns at all -- the task watchdog fired
 * with "CPU 1: cam_scan" holding the core past five seconds -- so nothing was
 * ever decoded, in either app. */
#define GAL_SCAN_W 360
#define GAL_SCAN_H 640


/* OFF THE UI TASK, AND ON ITS OWN COPY. Measured on a photograph of a
 * screenful of text:
 *
 *   gallery open: decode 286 ms, fit 57 ms, scan 8938 ms
 *
 * Nine seconds of it, on the task that draws. The picture is ready after the
 * first 343 ms and there is no reason to make it wait.
 *
 * THE TASK OWNS ITS BUFFER. The first version of this read s_buf from the
 * scanning task while the UI task was free to call free_image() on it the
 * moment another picture was opened -- a use-after-free with a nine-second
 * window to hit. So the shrink happens here, on the UI task, into a buffer
 * handed over outright: the scanner then touches nothing anyone else can
 * free, and closing the viewer or moving to the next photo needs no
 * cancellation at all. The epoch only decides whether the answer is still
 * wanted. */
static SemaphoreHandle_t s_code_lock;
static volatile uint32_t s_scan_epoch;

/* `px` is the RGB565 the viewer already shrank, at GAL_SCAN_W x GAL_SCAN_H;
 * or NULL, and `gray` is a PNG's grey, made when it was decoded (png_decode). */
typedef struct { uint8_t *px; uint8_t *gray; int gw, gh; uint32_t epoch; } scan_job_t;

/* The pixel budget the JPEG path scans at (GAL_SCAN_W x GAL_SCAN_H), kept for
 * any shape: aspect is preserved rather than letterboxed into a portrait box. */
#define GAL_SCAN_PIXELS ((uint32_t)GAL_SCAN_W * GAL_SCAN_H)
/* White added round the picture. A QR needs a quiet zone of four modules, and
 * a PNG cropped to the symbol's edge -- what generators and screenshots of
 * one often are -- has none. */
#define GAL_SCAN_PAD 16

/* A PNG, DECODED ONCE, ON THE UI TASK, through LVGL's own decoder, into the
 * same RGB565 a JPEG becomes and the grey its scan will read.
 *
 * On the UI task because that is where the viewer's own decodes ran, and two
 * at once do not fit: MEASURED on V1 with a 1480 x 1480 PNG, a scan task
 * decoding while the viewer drew put two 8.8 MB ARGB buffers (plus lodepng's
 * scanlines) in PSRAM at once, and both failed with lodepng error 83.
 *
 * Pixels go over black, the stage they are drawn on, which is how a
 * transparent PNG has always looked here. The grey goes over WHITE: black
 * modules on a transparent background is the usual QR export, and over black
 * it would be black on black. It is box-filtered to the scan budget with a
 * quiet zone round it. */
static bool png_decode(size_t len)
{
    lv_image_dsc_t raw = {0};
    raw.header.magic = LV_IMAGE_HEADER_MAGIC;
    raw.header.cf = LV_COLOR_FORMAT_RAW;
    raw.data = s_buf;
    raw.data_size = (uint32_t)len;

    lv_image_decoder_dsc_t dsc;
    if (lv_image_decoder_open(&dsc, &raw, NULL) != LV_RESULT_OK) return false;
    const lv_draw_buf_t *db = dsc.decoded;
    if (!db || !db->data) { lv_image_decoder_close(&dsc); return false; }
    const uint32_t w = db->header.w, h = db->header.h, stride = db->header.stride;
    const lv_color_format_t cf = db->header.cf;
    const int bpp = (cf == LV_COLOR_FORMAT_ARGB8888 || cf == LV_COLOR_FORMAT_XRGB8888) ? 4
                  : cf == LV_COLOR_FORMAT_RGB888 ? 3 : cf == LV_COLOR_FORMAT_RGB565 ? 2 : 0;
    if (!bpp || !w || !h || w > 0xFFFF || h > 0xFFFF) { lv_image_decoder_close(&dsc); return false; }

    uint32_t f = 1;
    while ((uint64_t)(w / f) * (h / f) > GAL_SCAN_PIXELS) f++;
    const int dw = (int)(w / f), dh = (int)(h / f);
    const int gw = dw + 2 * GAL_SCAN_PAD, gh = dh + 2 * GAL_SCAN_PAD;
    uint16_t *px = heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM);
    uint8_t *gray = heap_caps_malloc((size_t)gw * gh, MALLOC_CAP_SPIRAM);
    if (!px || !gray) { free(px); free(gray); lv_image_decoder_close(&dsc); return false; }
    memset(gray, 255, (size_t)gw * gh);

    /* One pass for both: each pixel's colour lands in px, and its luma over
     * white is summed into the grey cell its box falls in. */
    uint32_t *acc = calloc((size_t)dw, sizeof *acc);
    if (!acc) { free(px); free(gray); lv_image_decoder_close(&dsc); return false; }
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *p = db->data + (size_t)y * stride;
        uint16_t *out = px + (size_t)y * w;
        for (uint32_t x = 0; x < w; x++, p += bpp) {
            uint32_t r, g, b, a = 255;
            if (bpp == 2) {
                const uint16_t v = (uint16_t)(p[0] | (p[1] << 8));
                out[x] = v;
                r = (v >> 8) & 0xF8; g = (v >> 3) & 0xFC; b = (v << 3) & 0xF8;
            } else {
                b = p[0]; g = p[1]; r = p[2];      /* LVGL's order in memory */
                if (cf == LV_COLOR_FORMAT_ARGB8888) a = p[3];
                const uint32_t rr = r * a / 255u, gg = g * a / 255u, bb = b * a / 255u;
                out[x] = (uint16_t)(((rr & 0xF8) << 8) | ((gg & 0xFC) << 3) | (bb >> 3));
            }
            const uint32_t gx = x / f;
            if (gx < (uint32_t)dw) {
                const uint32_t l = (77u * r + 150u * g + 29u * b) >> 8;   /* BT.601 */
                acc[gx] += (l * a + 255u * (255u - a)) / 255u;           /* over white */
            }
        }
        if ((y + 1) % f == 0 && y / f < (uint32_t)dh) {
            uint8_t *row = gray + (size_t)(y / f + GAL_SCAN_PAD) * gw + GAL_SCAN_PAD;
            for (int gx = 0; gx < dw; gx++) { row[gx] = (uint8_t)(acc[gx] / (f * f)); acc[gx] = 0; }
        }
    }
    free(acc);
    lv_image_decoder_close(&dsc);

    free(s_buf);
    s_buf = (uint8_t *)px;
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = (uint16_t)w;
    s_dsc.header.h = (uint16_t)h;
    s_dsc.header.stride = w * 2;
    s_dsc.data = s_buf;
    s_dsc.data_size = (uint32_t)(w * h * 2);
    s_full_w = w;
    s_full_h = h;
    s_png_gray = gray;
    s_png_gw = gw;
    s_png_gh = gh;
    return true;
}

static void scan_task_entry(void *arg)
{
    scan_job_t *job = (scan_job_t *)arg;
    /* ONE CODE, NOT FOUR. Asking for four is what took nine seconds and held
     * CPU 1 long enough that IDLE1 never ran and the task watchdog fired --
     * "CPU 1: gal_scan", over and over, with the screen flashing. On a photo
     * of a screenful of text the search has hundreds of false candidates to
     * group, and asking for more answers makes it explore all of them. The
     * viewer has only ever shown s_codes[0]. And one result, not four: at
     * ~1 KB each, four made a 4,176-byte frame on this 8 KB task before the
     * decoder below it had used a byte (-Wframe-larger-than=4096, 2026-09-30). */
    codes_result_t found[1];
    const int n = job->px ? codes_scan_rgb565(job->px, GAL_SCAN_W, GAL_SCAN_H,
                                              GAL_SCAN_W * 2, found, 1)
                          : codes_scan_gray(job->gray, job->gw, job->gh, job->gw, found, 1);
    if (s_code_lock) xSemaphoreTake(s_code_lock, portMAX_DELAY);
    if (job->epoch == s_scan_epoch) {         /* still the picture on screen */
        memcpy(s_codes, found, sizeof(found));
        s_ncodes = n;
    }
    if (s_code_lock) xSemaphoreGive(s_code_lock);
    free(job->px);
    free(job->gray);
    free(job);
    vTaskDelete(NULL);
}

static void scan_for_codes(void)
{
    const uint32_t mine = ++s_scan_epoch;
    if (s_code_lock) xSemaphoreTake(s_code_lock, portMAX_DELAY);
    s_ncodes = 0;
    s_code_last = -1;   /* whatever this scan finds, the next poll shows it */
    if (s_code_lock) xSemaphoreGive(s_code_lock);

    if (!s_buf) return;

    if (s_png_gray) {
        /* A PNG: its grey was made with its pixels, and the task takes it. */
        scan_job_t *job = calloc(1, sizeof *job);
        if (!job) return;
        job->gray = s_png_gray;
        job->gw = s_png_gw;
        job->gh = s_png_gh;
        job->epoch = mine;
        s_png_gray = NULL;
        if (xTaskCreatePinnedToCore(scan_task_entry, "gal_scan", 8192, job, 3, NULL, 1)
                != pdPASS) { free(job->gray); free(job); }
        return;
    }

    if (s_dsc.header.cf != LV_COLOR_FORMAT_RGB565) return;
    if (!s_full_w || !s_full_h || !board_ppa_init()) return;

    const size_t need = (size_t)GAL_SCAN_W * GAL_SCAN_H * 2;
    const size_t align = board_ppa_align();
    const size_t cap = (need + align - 1) / align * align;
    uint8_t *px = heap_caps_aligned_calloc(align, 1, cap, MALLOC_CAP_SPIRAM);
    if (!px) return;
    if (!board_ppa_fit(s_buf, s_full_w, s_full_h, px, cap,
                       GAL_SCAN_W, GAL_SCAN_H, 0)) { free(px); return; }

    scan_job_t *job = calloc(1, sizeof *job);
    if (!job) { free(px); return; }
    job->px = px;
    job->epoch = mine;
    if (xTaskCreatePinnedToCore(scan_task_entry, "gal_scan", 8192, job, 3, NULL, 1)
            != pdPASS) { free(px); free(job); }
}

static lv_timer_t *s_code_timer;

/* The scan finishes on its own task, so the button has to be told to look
 * again rather than being told once at open time. */
static void code_poll_cb(lv_timer_t *t);

static void refresh_code_btn(void)
{
    if (!s_code_btn) return;
    if (s_ncodes <= 0) { lv_obj_set_hidden(s_code_btn, true); return; }
    lv_obj_set_hidden(s_code_btn, false);
    const char *kind = os_codeinfo_kind(s_codes[0].text);
    lv_label_set_text_fmt(lv_obj_get_child(s_code_btn, 0), "%s%s%s",
                          T(G_CODE_FOUND), kind ? "  ·  " : "", kind ? kind : "");
}

static void code_poll_cb(lv_timer_t *t)
{
    (void)t;
    if (s_ncodes != s_code_last) { s_code_last = s_ncodes; refresh_code_btn(); }
}

static void show_index(int idx)
{
    if (!s_img || idx < 0 || idx >= s_count || s_entries[idx].isdir) return;
    s_index = idx;

    if (load_image(idx)) {
        /* THE SOURCE IS SET ONCE, AT THE END, AND THE CACHE IS DROPPED FIRST.
         *
         * This handed s_img the descriptor here and then handed it the SAME
         * POINTER again after fitting, with a different width, height, stride
         * and buffer behind it. LVGL 9 caches decoded images by source
         * pointer, so the second call found the first call's entry and drew a
         * 1280x720 picture out of a 548x932 buffer -- off the end of it. That
         * is the crash on opening a photo.
         *
         * Dropping the entry is needed even with one call, because every
         * picture in the folder arrives through this same &s_dsc. */

        /* On the first open the stage has not been laid out yet, so its size
         * reads 0 and the zoom below collapses the image to nothing -- which is
         * why it only appeared after some other interaction forced a relayout. */
        lv_obj_t *stage = lv_obj_get_parent(s_img);
        lv_obj_update_layout(stage);
        int32_t vw = lv_obj_get_width(stage);
        int32_t vh = lv_obj_get_height(stage);

        /* FIT IT ONCE, IN HARDWARE, AND THEN DRAW IT 1:1.
         *
         * lv_image_set_scale() leaves the resampling to the LVGL task, which
         * redoes it for every redraw of a 1280x720 bitmap. That is what made
         * opening a photo crawl and flash -- the same fault the camera preview
         * had before the PPA, and it looks the same from the outside.
         *
         * The scale is only ever down: a photo smaller than the stage is left
         * alone, which is what the old `z > 256` guard said. */
        bool fitted = false;
        /* Only pixels can be fitted. A PNG is still encoded in s_buf, and
         * handing it to the PPA as w x h of RGB565 reads megabytes past the end
         * of a file-sized buffer; LVGL scales it in software instead, which
         * LODEPNG's whole-frame decode has always been fine with. */
        if (s_dsc.header.cf == LV_COLOR_FORMAT_RGB565 &&
            ((int32_t)s_dsc.header.w > vw || (int32_t)s_dsc.header.h > vh)) {
            const uint32_t ow = (uint32_t)(vw & ~1), oh = (uint32_t)(vh & ~1);
            const size_t need = (size_t)ow * oh * 2;
            const size_t align = board_ppa_align();
            const size_t cap = (need + align - 1) / align * align;
            if (ow > 1 && oh > 1 && board_ppa_init()) {
                if (s_fit == NULL || s_fit_cap != cap) {
                    free(s_fit);
                    s_fit = heap_caps_aligned_calloc(align, 1, cap, MALLOC_CAP_SPIRAM);
                    s_fit_cap = s_fit ? cap : 0;
                }
                if (s_fit) {
                    memset(s_fit, 0, s_fit_cap);       /* the letterbox */
                    if (board_ppa_fit(s_buf, s_dsc.header.w, s_dsc.header.h,
                                      s_fit, s_fit_cap, ow, oh, 0)) {
                        s_dsc.header.w = (uint16_t)ow;
                        s_dsc.header.h = (uint16_t)oh;
                        s_dsc.header.stride = ow * 2;
                        s_dsc.data = s_fit;
                        s_dsc.data_size = (uint32_t)need;
                        fitted = true;
                    }
                }
            }
        }
        lv_image_cache_drop(&s_dsc);
        lv_image_set_src(s_img, &s_dsc);
        if (fitted) {
            lv_image_set_scale(s_img, 256);       /* already stage-sized */
        } else {
            /* No 2D engine, or it declined: the software path, unchanged. */
            uint32_t zx = s_dsc.header.w ? (uint32_t)(256 * vw) / s_dsc.header.w : 256;
            uint32_t zy = s_dsc.header.h ? (uint32_t)(256 * vh) / s_dsc.header.h : 256;
            uint32_t z = zx < zy ? zx : zy;
            if (z > 256) z = 256;                 /* never upscale past 1:1 */
            lv_image_set_scale(s_img, z ? z : 1);
        }
        lv_obj_set_hidden(s_img, false);
        lv_obj_set_hidden(s_fail, true);
        scan_for_codes();
    } else {
        lv_obj_set_hidden(s_img, true);
        lv_obj_set_hidden(s_fail, false);
        s_ncodes = 0;
    }
    refresh_code_btn();
    lv_label_set_text_fmt(s_caption, "%s  (%d/%d)", s_entries[idx].name,
                          image_ordinal(idx), s_images);
}

static void prev_cb(lv_event_t *e)
{
    (void)e;
    int i = step_image(s_index, -1);
    if (i >= 0) show_index(i);
}
static void next_cb(lv_event_t *e)
{
    (void)e;
    int i = step_image(s_index, +1);
    if (i >= 0) show_index(i);
}

static void del_cb(lv_event_t *e)
{
    (void)e;
    if (s_count == 0 || s_entries[s_index].isdir) return;
    char path[PATHBUF * 2];
    snprintf(path, sizeof(path), "%s/%s", s_dir, s_entries[s_index].name);
    free_image();
    remove(path);

    int was = s_index;
    scan_dir();                                /* indices shift after removal */
    if (s_images == 0) { os_view_pop(); return; }
    int i = was < s_count ? was : s_count - 1;
    if (i < 0 || s_entries[i].isdir) i = step_image(i, +1);
    if (i >= 0) show_index(i);
    else os_view_pop();
}

static lv_obj_t *bar_btn(lv_obj_t *row, const char *sym, uint32_t bg, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(row);
    lv_obj_set_size(b, 46, 46);
    os_touch_reach(b, 46, 46);   /* §2: drawing stays, target reaches */
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_center(l);
    return b;
}

static void viewer(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *stage = lv_obj_create(root);
    lv_obj_set_width(stage, LV_PCT(100));
    lv_obj_set_flex_grow(stage, 1);
    lv_obj_set_style_bg_color(stage, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_border_width(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(stage, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(stage, true, LV_PART_MAIN);
    lv_obj_set_scrollable(stage, false);

    s_img = lv_image_create(stage);
    lv_obj_center(s_img);

    s_fail = lv_label_create(stage);
    lv_label_set_text(s_fail, T(G_LOADFAIL));
    lv_obj_set_style_text_color(s_fail, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_center(s_fail);
    lv_obj_set_hidden(s_fail, true);

    /* A banner over the bottom of the picture, only while there is a code in
     * it. Never automatic: it says what was found and waits to be pressed. */
    s_code_btn = lv_button_create(root);
    lv_obj_set_width(s_code_btn, LV_PCT(100));
    lv_obj_set_style_bg_color(s_code_btn, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_radius(s_code_btn, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_code_btn, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_code_btn, code_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_hidden(s_code_btn, true);
    lv_obj_t *cbl = lv_label_create(s_code_btn);
    lv_label_set_text(cbl, T(G_CODE_FOUND));
    lv_obj_center(cbl);

    s_caption = lv_label_create(root);
    lv_label_set_long_mode(s_caption, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s_caption, LV_PCT(100));
    lv_obj_set_style_text_align(s_caption, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_caption, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(bar, false);
    bar_btn(bar, LV_SYMBOL_LEFT, 0x21262d, prev_cb);
    bar_btn(bar, LV_SYMBOL_TRASH, 0x8e2a2a, del_cb);
    bar_btn(bar, LV_SYMBOL_RIGHT, 0x21262d, next_cb);

    show_index(s_index);
}

static void viewer_destroy(void)
{
    free_image();
    /* s_code_btn belongs here too. It was left dangling, which cost nothing
     * while refresh_code_btn() only ever ran immediately after an image was
     * opened -- the button was alive by construction. Polling for a result
     * that now arrives on another task made the window real, and the poll
     * walked into a freed object: "Load access fault" in lv_obj_invalidate
     * by way of lv_obj_get_parent. */
    s_img = s_fail = s_caption = s_code_btn = NULL;
}

static void open_viewer(int idx)
{
    s_index = idx;
    static os_view_t v;
    v.on_create = viewer;
    v.on_destroy = viewer_destroy;
    os_view_push(&v);
}

/* --- browser (folders + images), paged by os_list --- */

static void refresh_view(void);


static void row_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_count) return;
    if (s_entries[i].isdir) {
        char nd[PATHBUF * 2];
        snprintf(nd, sizeof(nd), "%s/%s", s_dir, s_entries[i].name);
        strlcpy(s_dir, nd, sizeof(s_dir));
        scan_dir();
        refresh_view();
    } else {
        open_viewer(i);
    }
}

/* The trash the swipe reveals. Only ever reached on an image row. */
static void swipe_delete_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_count || s_entries[i].isdir) return;
    char path[PATHBUF * 2];
    snprintf(path, sizeof(path), "%s/%s", s_dir, s_entries[i].name);
    remove(path);
    scan_dir();
    refresh_view();
}

static void build_row(lv_obj_t *parent, int i, void *user)
{
    (void)user;
    const entry_t *en = &s_entries[i];

    /* Images swipe aside to reveal a trash; folders do not, for the same reason
     * as in Files — deleting one takes everything inside with it.
     *
     * The viewer keeps its own trash button. Swiping is for sweeping the list;
     * deleting the photo you are looking at is a different moment and deserves
     * its own deliberate route. */
    lv_obj_t *row;
    if (en->isdir) {
        row = lv_obj_create(parent);
        lv_obj_set_width(row, LV_PCT(100));
        /* §2's floor, which this row was the only one of the three browsers
         * missing. File rows go through os_swipe and inherit it; folder rows do
         * not -- deleting a folder is not a gesture -- so it has to be stated,
         * exactly as Files states it. Without it a folder row was as tall as
         * its text happened to be, so the same list looked different depending
         * on which app was showing it. */
        lv_obj_set_height(row, OS_ROW_MIN);
        lv_obj_set_clickable(row, true);
        lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    } else {
        row = os_swipe_row_create(parent, swipe_delete_cb, row_cb,
                                  (void *)(intptr_t)i);
    }
    lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);   /* §6 */
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_style_text_font(row, &aether_font_26, LV_PART_MAIN);   /* §7: body */

    lv_obj_t *ic = lv_label_create(row);
    lv_label_set_text(ic, en->isdir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_IMAGE);
    lv_obj_set_style_text_color(ic, lv_color_hex(0x4c8dff), LV_PART_MAIN);

    lv_obj_t *nm = lv_label_create(row);
    char label[OS_DIR_NAME_MAX];
    os_text_label(en->name, label, sizeof label);
    lv_label_set_text(nm, label);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(nm, 1);
    lv_obj_set_style_text_color(nm, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *tr = lv_label_create(row);
    if (en->isdir) {
        lv_label_set_text(tr, LV_SYMBOL_RIGHT);
    } else {
        char sz[24];
        os_dirwalk_size_text(en->size, sz, sizeof(sz));
        lv_label_set_text(tr, sz);
    }
    lv_obj_set_style_text_color(tr, lv_color_hex(0x7d8590), LV_PART_MAIN);
}

static void update_header(void)
{
    if (!s_path_lbl) return;
    lv_label_set_text(s_path_lbl, s_dir);
}

static void refresh_view(void)
{
    os_swipe_close_open();
    update_header();
    if (!s_list) return;
    os_list_set(s_list, s_count, build_row, NULL);

    /* INSIDE the list, not beside it, and here rather than in on_create. Two
     * bugs older than os_empty, both found by opening the app against an empty
     * card rather than by reading it:
     *
     *   os_list_create() takes flex_grow 1, so it eats every remaining pixel
     *   and a sibling added after it is pushed off the bottom of the screen.
     *   The "no images" message has never once been visible.
     *
     *   It was drawn once, when the app opened. Walking into an empty folder
     *   gave a blank screen with no message at all.
     *
     * os_list_set() cleans the list before rendering, so this is rebuilt on
     * every navigation and never accumulates. */
    if (s_count == 0) os_empty(s_list, T(G_EMPTY), NULL);
}

/* Back means "up one folder" while there is one to go up to. The rail's Back
 * used to close the app, because browsing never leaves view depth 1, and the
 * dedicated up button existed only to work around that. Both fixed together. */
static bool on_back(void)
{
    if (strcmp(s_dir, ROOT_DIR) == 0) return false;
    char *slash = strrchr(s_dir, '/');
    if (slash && slash != s_dir) *slash = '\0';
    if (strlen(s_dir) < strlen(ROOT_DIR)) strcpy(s_dir, ROOT_DIR);
    scan_dir();
    refresh_view();
    return true;
}

static void message(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 24, LV_PART_MAIN);
}

/* The list root, kept so returning to it can redraw it. */
static lv_obj_t *s_grid_root;

static void on_create(lv_obj_t *root);

/* DELETING A PICTURE AND PRESSING BACK LEFT IT IN THE GRID.
 *
 * The viewer removes the file and rescans, so the model was right the whole
 * time -- the list underneath simply kept the thumbnails it had built when it
 * was opened, and os_view_pop() reveals a screen rather than rebuilding one.
 * Rescanned and redrawn here, which is also correct for a photo arriving from
 * the camera while the app sat open. */
static void on_resume(void)
{
    if (s_grid_root == NULL) return;
    s_fresh_open = false;
    lv_obj_clean(s_grid_root);
    scan_dir();
    on_create(s_grid_root);
}

static void on_create(lv_obj_t *root)
{
    if (!s_code_lock) s_code_lock = xSemaphoreCreateMutex();
    if (!s_code_timer) s_code_timer = lv_timer_create(code_poll_cb, 300, NULL);
    s_grid_root = root;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);

    if (!board_sd_mounted()) { message(root, T(G_NOSD)); return; }

    lv_obj_t *hdr = lv_obj_create(root);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(hdr, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(hdr, false);

    s_path_lbl = lv_label_create(hdr);
    lv_label_set_long_mode(s_path_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(s_path_lbl, 1);
    lv_obj_set_style_text_color(s_path_lbl, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    s_list = os_list_create(root);
    os_list_set_virtual(s_list, OS_ROW_MIN);

    /* Only on a fresh open -- on_resume() rebuilds through here and would
     * otherwise walk the user back out of whatever folder they opened. */
    if (s_fresh_open) { scan_start_dir(); s_fresh_open = false; }
    else              scan_dir();
    refresh_view();      /* draws the empty state too, and on every navigation */

    /* Opened via app_gallery_show(): jump straight to that image. */
    if (s_pending[0]) {
        const char *base = strrchr(s_pending, '/');
        base = base ? base + 1 : s_pending;
        for (int i = 0; i < s_count; i++) {
            if (!s_entries[i].isdir && strcmp(s_entries[i].name, base) == 0) {
                open_viewer(i);
                break;
            }
        }
        s_pending[0] = '\0';
    }
}

static void on_destroy(void)
{
    if (s_code_timer) { lv_timer_delete(s_code_timer); s_code_timer = NULL; }
    s_scan_epoch++;                     /* retire any scan still running */
    /* Next time the app is OPENED it starts at its own folder again; only a
     * return from a pushed view keeps where the user was. */
    s_fresh_open = true;
    viewer_destroy();
    free(s_entries);
    s_entries = NULL;
    s_count = s_ecap = 0;
    s_list = NULL;
    s_path_lbl = NULL;
    /* The root is gone; on_resume() must not clean a freed object. */
    s_grid_root = NULL;
}

static const os_app_t GALLERY_APP = {
    .id = "gallery",
    .name = gallery_name,
    .icon = AETHER_SYM_GALLERY,
    .color = 0x1f9e6e,
    .needs_sd = true,
    .on_create = on_create,
    .on_back = on_back,
    .on_resume = on_resume,
    .on_destroy = on_destroy,
    .notifies = true,
};

void app_gallery_register(void) { os_app_register(&GALLERY_APP); }

void app_gallery_show(const char *path)
{
    if (path) strlcpy(s_pending, path, sizeof(s_pending));
    os_app_open("gallery");
}
