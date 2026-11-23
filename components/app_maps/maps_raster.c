/* Background composition of a scaled map view.
 *
 * At a scale other than 1:1 the map is not drawn by LVGL: one worker paints
 * the whole viewport into an RGB565 buffer -- a fill, then every tile scaled
 * into place -- and the UI shows that buffer as a single image. Scaling and
 * filling go to the PPA's SRM and fill engines; the CPU loops below are the
 * fallback for when the PPA refuses a job (and the simulator's only path).
 *
 * The queue is one scene deep. A newer scene replaces the one waiting, so the
 * picture always catches up with the fingers rather than replaying gestures.
 * Two output buffers alternate; one stays with the UI while it is on screen
 * (its reference count says so) and the worker paints the other. */
#include "maps_raster.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include "esp_log.h"
#ifdef AETHER_SIM
#include <unistd.h>
#endif
#ifndef AETHER_SIM
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_pthread.h"
#endif

#define TILE_SRC     256
#define IDLE_EXIT_MS 30000          /* the worker's task goes away when unused */
#define BACKGROUND   0x0862         /* RGB565 of (11, 14, 18), the map's backdrop */

struct maps_pixels {
    atomic_uint refs;
    uint8_t *data;
    size_t bytes;
};

maps_pixels_t *maps_pixels_take(uint8_t *data, size_t bytes)
{
    if (!data) {
        return NULL;
    }
    maps_pixels_t *p = malloc(sizeof *p);
    if (!p) {
        free(data);
        return NULL;
    }
    atomic_init(&p->refs, 1);
    p->data = data;
    p->bytes = bytes;
    return p;
}

maps_pixels_t *maps_pixels_ref(maps_pixels_t *p)
{
    if (p) {
        atomic_fetch_add(&p->refs, 1);
    }
    return p;
}

void maps_pixels_unref(maps_pixels_t *p)
{
    if (p && atomic_fetch_sub(&p->refs, 1) == 1) {
        free(p->data);
        free(p);
    }
}

uint8_t *maps_pixels_data(maps_pixels_t *p)
{
    return p ? p->data : NULL;
}

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wake = PTHREAD_COND_INITIALIZER;
static bool s_running, s_pending, s_ready;
static unsigned s_epoch = 1;
static maps_raster_scene_t s_scene;
static maps_raster_frame_t s_frame;

/* WHAT THE WORKER IS DOING, for maps_raster_describe(). Written by the worker
 * as it goes, read by the UI when a frame is overdue: a stall says where. */
static const char *const STAGE_NAMES[] = {
    "idle",
    "waiting for a buffer",
    "allocating",
    "filling",
    "placing tiles",
    "publishing",
};
enum {
    STAGE_IDLE,
    STAGE_BUFFER,
    STAGE_ALLOC,
    STAGE_FILL,
    STAGE_TILES,
    STAGE_PUBLISH
};
static atomic_int s_stage;
static atomic_uint s_tile, s_tiles, s_frames, s_alloc_failures, s_ppa_failures, s_start_failures;
#ifdef AETHER_SIM
static atomic_bool s_sim_stall;
#else
static atomic_int s_ppa_error;
/* The PPA job in flight: when it started (0 for none) and its shape. */
static _Atomic uint64_t s_job_t0;
static atomic_int s_job_w, s_job_h, s_job_scale;
#endif
#define TAG "maps_raster"

static uint64_t micros(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* PPA output must start on, and span whole, 128-byte L2 cache lines. */
static maps_pixels_t *allocate_pixels(size_t bytes)
{
    bytes = (bytes + 127) & ~(size_t)127;
#ifdef AETHER_SIM
    void *p = NULL;
    if (posix_memalign(&p, 128, bytes)) {
        return NULL;
    }
#else
    void *p = heap_caps_aligned_alloc(128, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    maps_pixels_t *pixels = maps_pixels_take(p, bytes);
    if (!pixels && atomic_fetch_add(&s_alloc_failures, 1) == 0) {
        ESP_LOGE(TAG, "no memory for a %u-byte frame", (unsigned)bytes);
    }
    return pixels;
}

static void release_scene(maps_raster_scene_t *scene)
{
    for (unsigned i = 0; i < scene->count; i++) {
        maps_pixels_unref(scene->tiles[i].pixels);
    }
    scene->count = 0;
}

typedef struct {
#ifndef AETHER_SIM
    ppa_client_handle_t srm, fill;
#endif
    maps_pixels_t *scratch;
    /* The rows of the output the CPU wrote, [dirty_y0, dirty_y1): its cache
     * holds lines there that the PPA's invalidate of the output window would
     * otherwise throw away, and that LVGL must read from memory. Only those
     * rows are written back -- a frame whose CPU work is a strip along the
     * top and bottom does not sync the whole 1.2 MB. */
    int dirty_y0, dirty_y1;
} engines_t;

static void mark_dirty(engines_t *en, int y0, int y1)
{
    if (en->dirty_y0 >= en->dirty_y1) {
        en->dirty_y0 = y0;
        en->dirty_y1 = y1;
        return;
    }
    if (y0 < en->dirty_y0) {
        en->dirty_y0 = y0;
    }
    if (y1 > en->dirty_y1) {
        en->dirty_y1 = y1;
    }
}

/* Write the dirty rows of a `w`-pixel-wide output back to memory, widened
 * to whole cache lines (the buffer itself is whole lines, allocate_pixels). */
static void write_back(engines_t *en, maps_pixels_t *out, int w)
{
    if (en->dirty_y0 >= en->dirty_y1) {
        return;
    }
#ifndef AETHER_SIM
    size_t start = (size_t)en->dirty_y0 * w * 2 & ~(size_t)127;
    size_t end = ((size_t)en->dirty_y1 * w * 2 + 127) & ~(size_t)127;
    if (end > out->bytes) {
        end = out->bytes;
    }
    if (start < end) {
        esp_cache_msync(out->data + start, end - start, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }
#else
    (void)out;
    (void)w;
#endif
    en->dirty_y0 = en->dirty_y1 = 0;
}

#ifndef AETHER_SIM
static bool ppa_blit(engines_t *en, maps_pixels_t *in, int iw, int ih, int ix, int iy, int bw, int bh,
    maps_pixels_t *out, int ow, int oh, int ox, int oy, float scale)
{
    if (!en->srm) {
        return false;
    }
    /* The dirty rows are the frame's; scratch is only ever the PPA's. */
    if (out != en->scratch) {
        write_back(en, out, ow);
    }
    ppa_srm_oper_config_t op = {
        .in = {.buffer = in->data,
            .pic_w = iw,
            .pic_h = ih,
            .block_w = bw,
            .block_h = bh,
            .block_offset_x = ix,
            .block_offset_y = iy,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .out = {.buffer = out->data,
            .buffer_size = out->bytes,
            .pic_w = ow,
            .pic_h = oh,
            .block_offset_x = ox,
            .block_offset_y = oy,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
        .scale_x = scale,
        .scale_y = scale,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    atomic_store(&s_job_w, bw);
    atomic_store(&s_job_h, bh);
    atomic_store(&s_job_scale, (int)(scale * 1000.0f));
    atomic_store(&s_job_t0, micros());
    const esp_err_t err = ppa_do_scale_rotate_mirror(en->srm, &op);
    atomic_store(&s_job_t0, 0);
    if (err != ESP_OK) {
        atomic_store(&s_ppa_error, err);
        if (atomic_fetch_add(&s_ppa_failures, 1) == 0) {
            ESP_LOGW(TAG, "PPA scale refused (%s): %dx%d+%d+%d x%.4f into %dx%d+%d+%d; CPU fallback",
                esp_err_to_name(err), bw, bh, ix, iy, (double)scale, ow, oh, ox, oy);
        }
    }
    return err == ESP_OK;
}
#endif

static void fill(engines_t *en, maps_pixels_t *dst, int w, int h, maps_raster_frame_t *frame)
{
#ifndef AETHER_SIM
    if (en->fill) {
        ppa_fill_oper_config_t op = {
            .out = {.buffer = dst->data,
                .buffer_size = dst->bytes,
                .pic_w = w,
                .pic_h = h,
                .fill_cm = PPA_FILL_COLOR_MODE_RGB565},
            .fill_block_w = w,
            .fill_block_h = h,
            .fill_argb_color = {.a = 255, .r = 11, .g = 14, .b = 18},
            .mode = PPA_TRANS_MODE_BLOCKING,
        };
        const esp_err_t err = ppa_do_fill(en->fill, &op);
        if (err == ESP_OK) {
            frame->hardware_ops++;
            return;
        }
        atomic_store(&s_ppa_error, err);
        if (atomic_fetch_add(&s_ppa_failures, 1) == 0) {
            ESP_LOGW(TAG, "PPA fill refused (%s); CPU fallback", esp_err_to_name(err));
        }
    }
#endif
    uint16_t *p = (uint16_t *)dst->data;
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
        p[i] = BACKGROUND;
    }
    mark_dirty(en, 0, h);
    frame->software_ops++;
}

/* A w x h block copied 1:1, row by row: the CPU reads and writes through
 * its cache, so the output is marked for write-back before the PPA's next
 * job or LVGL reads it. */
static void copy_block(engines_t *en, const maps_pixels_t *in, int iw, int ix, int iy, maps_pixels_t *out,
    int ow, int ox, int oy, int w, int h)
{
    const uint16_t *src = (const uint16_t *)in->data + (size_t)iy * iw + ix;
    uint16_t *dst = (uint16_t *)out->data + (size_t)oy * ow + ox;
    for (int y = 0; y < h; y++) {
        memcpy(dst + (size_t)y * ow, src + (size_t)y * iw, (size_t)w * 2);
    }
    mark_dirty(en, oy, oy + h);
}

/* One tile, `edge` screen pixels wide with its top-left at (t->x, t->y),
 * clipped to the w x h output.
 *
 * THE SRM ONLY EVER SCALES A WHOLE 256 x 256 TILE. Cut blocks hang it: a
 * 1:1 copy of a 70 x 304 block into the frame never completed (V1, the
 * worker's watchdog reported the job 1.1 s in and the engine never answered
 * again). Its output ends in a 6-pixel column past the last 64-pixel unit,
 * the shape the driver's DIG-734 workaround is for, and the driver's
 * threshold does not cover it. A whole tile's output is the tile's edge, a
 * multiple of 16 (maps_zoom.h), so its last unit is 16 pixels or wider.
 * Every cut, at 1:1, is a row copy instead. */
static void place_tile(
    engines_t *en, const maps_raster_tile_t *t, maps_pixels_t *dst, int w, int h, maps_raster_frame_t *frame)
{
    const int e = t->edge;
    const int x0 = t->x < 0 ? 0 : t->x;
    const int y0 = t->y < 0 ? 0 : t->y;
    const int x1 = t->x + e > w ? w : t->x + e;
    const int y1 = t->y + e > h ? h : t->y + e;
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    if (e == TILE_SRC) {
        copy_block(en, t->pixels, TILE_SRC, x0 - t->x, y0 - t->y, dst, w, x0, y0, x1 - x0, y1 - y0);
        frame->software_ops++;
        return;
    }
#ifndef AETHER_SIM
    bool done = false;
    if (x0 == t->x && y0 == t->y && x1 == t->x + e && y1 == t->y + e) {
        done = ppa_blit(en, t->pixels, TILE_SRC, TILE_SRC, 0, 0, TILE_SRC, TILE_SRC, dst, w, h, x0, y0,
            (float)e / TILE_SRC);
    } else {
        /* A scaled tile cut by the screen edge: a source offset in whole
         * source pixels would misplace it by up to one scale step, so scale
         * the whole tile into scratch and copy the visible part 1:1. */
        const size_t bytes = (size_t)e * e * 2;
        if (!en->scratch || en->scratch->bytes < bytes) {
            maps_pixels_unref(en->scratch);
            en->scratch = allocate_pixels(bytes);
        }
        if (en->scratch && ppa_blit(en, t->pixels, TILE_SRC, TILE_SRC, 0, 0, TILE_SRC, TILE_SRC, en->scratch,
                               e, e, 0, 0, (float)e / TILE_SRC)) {
            frame->hardware_ops++;
            copy_block(en, en->scratch, e, x0 - t->x, y0 - t->y, dst, w, x0, y0, x1 - x0, y1 - y0);
            frame->software_ops++;
            return;
        }
    }
    if (done) {
        frame->hardware_ops++;
        return;
    }
#endif
    /* Nearest neighbour, the same sampling the PPA's SRM does. */
    const uint16_t *src = (const uint16_t *)t->pixels->data;
    uint16_t *out = (uint16_t *)dst->data;
    for (int y = y0; y < y1; y++) {
        const uint16_t *row = src + (size_t)((y - t->y) * TILE_SRC / e) * TILE_SRC;
        uint16_t *o = out + (size_t)y * w;
        for (int x = x0; x < x1; x++) {
            o[x] = row[(x - t->x) * TILE_SRC / e];
        }
    }
    mark_dirty(en, y0, y1);
    frame->software_ops++;
}

/* Composes the scene into dst: backdrop, tiles, then a cache write-back. */
static void compose(
    engines_t *en, const maps_raster_scene_t *scene, maps_pixels_t *dst, maps_raster_frame_t *frame)
{
    en->dirty_y0 = en->dirty_y1 = 0;
    /* A screen the tiles cover needs no backdrop: that fill is
     * 1.2 MB of PSRAM traffic a frame. */
    atomic_store(&s_stage, STAGE_FILL);
    if (!scene->opaque) {
        fill(en, dst, scene->view.width, scene->view.height, frame);
    }
    atomic_store(&s_tiles, scene->count);
    atomic_store(&s_stage, STAGE_TILES);
    for (unsigned i = 0; i < scene->count; i++) {
        atomic_store(&s_tile, i);
#ifdef AETHER_SIM
        while (atomic_load(&s_sim_stall)) {
            usleep(1000);
        }
#endif
        place_tile(en, &scene->tiles[i], dst, scene->view.width, scene->view.height, frame);
    }
    /* LVGL reads the result through the cache. */
    write_back(en, dst, scene->view.width);
}

static void *worker(void *unused)
{
    (void)unused;
    maps_pixels_t *buffers[2] = {0};
    engines_t en = {0};
#ifndef AETHER_SIM
    ppa_client_config_t cfg = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
    if (ppa_register_client(&cfg, &en.srm) != ESP_OK) {
        en.srm = NULL;
    }
    cfg.oper_type = PPA_OPERATION_FILL;
    if (ppa_register_client(&cfg, &en.fill) != ESP_OK) {
        en.fill = NULL;
    }
#endif
    pthread_mutex_lock(&s_lock);
    for (;;) {
        /* A buffer the UI no longer holds: only ours, or not yet made. */
        maps_pixels_t *dst = NULL;
        int slot = -1;
        if (s_pending) {
            for (int i = 0; i < 2 && slot < 0; i++) {
                if (!buffers[i] || atomic_load(&buffers[i]->refs) == 1) {
                    slot = i;
                }
            }
        }
        if (slot < 0) {
            atomic_store(&s_stage, s_pending ? STAGE_BUFFER : STAGE_IDLE);
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            /* With a scene waiting, the UI is about to release a buffer. */
            const long wait_ms = s_pending ? 4 : IDLE_EXIT_MS;
            until.tv_nsec += wait_ms * 1000000L;
            until.tv_sec += until.tv_nsec / 1000000000L;
            until.tv_nsec %= 1000000000L;
            if (pthread_cond_timedwait(&s_wake, &s_lock, &until) && !s_pending) {
                break;
            }
            continue;
        }

        maps_raster_scene_t scene = s_scene;
        s_scene.count = 0;
        s_pending = false;
        const unsigned epoch = s_epoch;
        pthread_mutex_unlock(&s_lock);

        const int w = scene.view.width;
        const int h = scene.view.height;
        const size_t bytes = (size_t)w * h * 2;
        atomic_store(&s_stage, STAGE_ALLOC);
        if (!buffers[slot] || buffers[slot]->bytes < bytes) {
            maps_pixels_unref(buffers[slot]);
            buffers[slot] = allocate_pixels(bytes);
        }
        dst = buffers[slot];
        maps_raster_frame_t frame = {.view = scene.view};
        const uint64_t start = micros();
        if (dst) {
            compose(&en, &scene, dst, &frame);
        }
        frame.elapsed_us = (uint32_t)(micros() - start);
        atomic_store(&s_stage, STAGE_PUBLISH);
        /* Counted whether or not a reset has made it unwanted: this is the
         * worker's sign of life. */
        if (dst) {
            atomic_fetch_add(&s_frames, 1);
        }
        release_scene(&scene);

        pthread_mutex_lock(&s_lock);
        if (dst && epoch == s_epoch) {
            maps_pixels_unref(s_frame.pixels);
            frame.pixels = maps_pixels_ref(dst);
            s_frame = frame;
            s_ready = true;
        }
    }
    s_running = false;
    atomic_store(&s_stage, STAGE_IDLE);
    pthread_mutex_unlock(&s_lock);
#ifndef AETHER_SIM
    if (en.srm) {
        ppa_unregister_client(en.srm);
    }
    if (en.fill) {
        ppa_unregister_client(en.fill);
    }
#endif
    for (int i = 0; i < 2; i++) {
        maps_pixels_unref(buffers[i]);
    }
    maps_pixels_unref(en.scratch);
    return NULL;
}

bool maps_raster_submit(const maps_raster_scene_t *scene)
{
    if (!scene || scene->count > MAPS_RASTER_TILES || scene->view.width <= 0 || scene->view.height <= 0) {
        return false;
    }
    pthread_mutex_lock(&s_lock);
    release_scene(&s_scene);
    s_scene = *scene;
    for (unsigned i = 0; i < s_scene.count; i++) {
        maps_pixels_ref(s_scene.tiles[i].pixels);
    }
    s_pending = true;
    if (!s_running) {
#ifndef AETHER_SIM
        /* Core 1, below LVGL: the PPA does the pixels, this task only waits on
         * it, and the fallback loops must never take the UI's core. */
        esp_pthread_cfg_t cfg = esp_pthread_get_default_config();
        cfg.stack_size = 8192;
        /* Its stack is in PSRAM: it only calls the PPA driver and the CPU
         * fallback, and an 8 KB internal block is not always there to be
         * had when the worker comes back after idling. */
        cfg.stack_alloc_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
        /* Above the tile downloaders and decoders that share core 1: it
         * spends its time waiting on the PPA, and every job it finishes
         * must go on at once rather than after their time slices. */
        cfg.prio = 3;
        cfg.pin_to_core = 1;
        cfg.thread_name = "maps_raster";
        esp_pthread_set_cfg(&cfg);
#endif
        pthread_t thread;
        const int err = pthread_create(&thread, NULL, worker, NULL);
        if (err) {
            if (atomic_fetch_add(&s_start_failures, 1) == 0) {
                ESP_LOGE(TAG, "worker did not start (%d)", err);
            }
            release_scene(&s_scene);
            s_pending = false;
            pthread_mutex_unlock(&s_lock);
            return false;
        }
        pthread_detach(thread);
        s_running = true;
    }
    pthread_cond_signal(&s_wake);
    pthread_mutex_unlock(&s_lock);
    return true;
}

bool maps_raster_poll(maps_raster_frame_t *frame)
{
    pthread_mutex_lock(&s_lock);
    const bool ready = s_ready;
    if (ready) {
        *frame = s_frame;
        s_frame.pixels = NULL;
        s_ready = false;
    }
    pthread_mutex_unlock(&s_lock);
    return ready;
}

void maps_raster_release(void)
{
    /* The UI dropped a buffer: a worker waiting for one can go on. */
    pthread_mutex_lock(&s_lock);
    pthread_cond_signal(&s_wake);
    pthread_mutex_unlock(&s_lock);
}

void maps_raster_reset(void)
{
    pthread_mutex_lock(&s_lock);
    s_epoch++;
    release_scene(&s_scene);
    s_pending = false;
    s_ready = false;
    maps_pixels_unref(s_frame.pixels);
    s_frame.pixels = NULL;
    pthread_mutex_unlock(&s_lock);
}

void maps_raster_describe(char *out, size_t cap)
{
    int stage = atomic_load(&s_stage);
    if (stage < 0 || stage > STAGE_PUBLISH) {
        stage = STAGE_IDLE;
    }
    pthread_mutex_lock(&s_lock);
    const bool running = s_running;
    const bool pending = s_pending;
    const bool ready = s_ready;
    pthread_mutex_unlock(&s_lock);
#ifdef AETHER_SIM
    const char *err = "";
    char job[1] = "";
#else
    const char *err = esp_err_to_name(atomic_load(&s_ppa_error));
    char job[64] = "";
    const uint64_t t0 = atomic_load(&s_job_t0);
    if (t0) {
        snprintf(job, sizeof job, " in a PPA job for %u ms (%dx%d x%.3f)",
            (unsigned)((micros() - t0) / 1000u), atomic_load(&s_job_w), atomic_load(&s_job_h),
            atomic_load(&s_job_scale) / 1000.0);
    }
#endif
    const int n = snprintf(out, cap,
        "%s (tile %u of %u), worker %s, scene %s, frame %s; %u frames, "
        "%u PPA refusals (last %s), %u allocation and %u start failures",
        STAGE_NAMES[stage], atomic_load(&s_tile) + 1, atomic_load(&s_tiles), running ? "running" : "stopped",
        pending ? "waiting" : "none", ready ? "unread" : "none", atomic_load(&s_frames),
        atomic_load(&s_ppa_failures), err, atomic_load(&s_alloc_failures), atomic_load(&s_start_failures));
    if (n > 0 && (size_t)n < cap) {
        snprintf(out + n, cap - (size_t)n, "%s", job);
    }
}

unsigned maps_raster_frames(void)
{
    return atomic_load(&s_frames);
}

#ifdef AETHER_SIM
void maps_raster_sim_stall(bool stall)
{
    atomic_store(&s_sim_stall, stall);
}
#endif
