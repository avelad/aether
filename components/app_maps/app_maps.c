/*
 * Maps — offline slippy map from tiles on the microSD.
 *
 * Tiles live at /sdcard/maps/{source}/{z}/{x}/{y}.jpg (the standard slippy
 * layout, so any tile downloader produces a usable tree). They are decoded
 * with the P4's *hardware* JPEG decoder — a screenful is ~18 tiles and a
 * software decoder would not keep up — and kept in an LRU of decoded RGB565
 * buffers, so panning re-blits rather than re-decodes.
 *
 * Card JPEG and PNG tiles use the shared image worker and the same RGB565 LRU.
 * Reading and decoding them never runs on the UI task. The downloader retains
 * JPEG as its native P4 hardware-codec format.
 *
 * Attribution: OSM's licence (ODbL) requires crediting contributors whenever
 * OSM-derived tiles are shown, however those tiles reached the card.
 */
#include "app_maps.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "aether_icons.h"
#include "board.h"
#include "image_decode.h"
#include "maptile.h"
#include "maps_scale.h"
#include "maps_raster.h"
#include "maps_zoom.h"
#include "esp_log.h"
#include "esp_attr.h"       /* EXT_RAM_BSS_ATTR: keep big caches out of internal RAM */
#include "nvs.h"
#include "os_air_marker.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_map_layers.h"
#include "os_i18n.h"
#include "os_power.h"
#include "os_time.h"
#include "os_ui.h"
#include "svc_gnss.h"
#include "aether_font.h"
#include "rid_table.h"
#include "mesh_nodedb.h"
#include "mesh_waypoints.h"
#include "mesh_position.h"
#include "svc_mesh.h"
#include "emoji.h"
#include "svc_scan.h"
#include "svc_adsb.h"
#include "svc_air.h"
#include "adsb.h"
#include "svc_tiles.h"

#define TAG       "maps"
#define MAPS_ROOT "/sdcard/maps"
#define TILE_PX   256
/* Worst case on screen, portrait: the stage is 540 x 1092 (1168 less the 28 px
 * status bar and the 48 px nav bar). At 1:1 a tile draws at 256 px, so the
 * covering range spans at most 4 columns by 6 rows = 24 tiles. A continuous
 * zoom shrinks tiles to 208 px before changing level (maps_zoom.h): 4 x 7 = 28,
 * still inside the pool. The cache also holds the parents drawn under missing
 * tiles, at most 3 x 5 = 15, so 28 + 15 = 43 of 48. Landscape is wider but
 * much shorter and needs fewer. The limits sit above the worst case ON
 * PURPOSE: with no slack, the pan that crosses a tile boundary would evict a
 * tile that is still on screen. */
#define CACHE_MAX 48            /* 48 x 128 KB = 6 MB: a view plus its parents */
#define POOL_MAX  32            /* live LVGL image objects (no pixels)  */
/* READING AHEAD OF A ZOOM IN. Past this edge a scaled tile is most of the
 * way to MAPS_ZOOM_EDGE_UP (424), where the view changes to the next level;
 * that level's tiles under the view are read from the card now, centre
 * first, so they are decoded when the level changes rather than starting
 * then. Zooming out needs none: the parent level is read already. Only what
 * the cache can hold beside the view and its parents, less PREFETCH_SLACK
 * for the pan that crosses a tile boundary, and never downloaded. */
#define PREFETCH_EDGE  352
#define PREFETCH_SLACK 4
#define PREFETCH_MAX   32
/* 0 and 1 are legitimate zooms: z0 is the built-in world tile and z1 is four
 * tiles. They were excluded when z0 was a special case in the renderer; it no
 * longer is, and refusing to zoom out to the whole planet on a map that ships
 * with exactly that tile made no sense. */
#define ZOOM_MIN 0
#define ZOOM_MAX 19
#define PATHBUF  320

#include "app_maps_i18n_M.inc"

static const char *T(int id)
{
    const char *s = M_STR[os_i18n_lang()][id];
    return s ? s : M_STR[OS_LANG_EN][id];
}
static const char *maps_name(void)
{
    return T(M_NAME);
}

/* --- slippy projection (Web Mercator) --- */

static double lon_to_tilex(double lon, int z)
{
    return (lon + 180.0) / 360.0 * (1 << z);
}

/* THE LATITUDE HALF IS MEMOISED. It is a log, a tan and a cos in double
 * precision, which the P4 does in software (its FPU is single precision),
 * and every overlay asks for it again each frame: up to 2,048 mesh nodes,
 * every aircraft and every point of every track while the map moves. Those
 * latitudes do not change between frames, so a table keyed by the exact
 * value returns the very same number for a lookup. Direct-mapped; a
 * collision only recomputes. Used from the LVGL task alone. */
#define MERC_SLOTS 4096
typedef struct {
    uint64_t key;
    double y;
} merc_t;     /* key: bits + 1, 0 is empty */
EXT_RAM_BSS_ATTR static merc_t s_merc[MERC_SLOTS];

static double merc_unit_y(double lat)
{
    uint64_t bits;
    memcpy(&bits, &lat, sizeof bits);
    uint64_t h = bits * 0x9E3779B97F4A7C15ull;
    merc_t *m = &s_merc[h >> 52];
    if (m->key == bits + 1) {
        return m->y;
    }
    const double r = lat * M_PI / 180.0;
    m->y = (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0;
    m->key = bits + 1;
    return m->y;
}

static double lat_to_tiley(double lat, int z)
{
    return merc_unit_y(lat) * (1 << z);
}

/* --- decoded-tile LRU --- */

typedef struct {
    int z, x, y;
    uint8_t *pixels;          /* RGB565, TILE_PX square */
    maps_pixels_t *shared;
    size_t len;
    uint32_t used;            /* logical clock for eviction */
    bool valid, pending, visible;
    uint32_t request, epoch;
} tile_t;

EXT_RAM_BSS_ATTR static tile_t s_cache[CACHE_MAX];
EXT_RAM_BSS_ATTR static lv_image_dsc_t s_dsc[CACHE_MAX];
static uint32_t s_clock;
static char s_source[32] = TILES_DEFAULT_SOURCE;
static uint32_t s_landed_cursor;                    /* svc_tiles_landed() */
static int s_zoom;                    /* defined with its initial level below */
static uint32_t s_miss_epoch = 1;

static tile_t *cache_find(int z, int x, int y)
{
    for (int i = 0; i < CACHE_MAX; i++) {
        if (s_cache[i].valid && s_cache[i].z == z && s_cache[i].x == x && s_cache[i].y == y) {
            s_cache[i].used = ++s_clock;
            return &s_cache[i];
        }
    }
    return NULL;
}

static void draw(void);
static void miss_record(int z, int x, int y);
static void column_record(int z, int x);
static void tile_submit(tile_t *tile);
static lv_timer_t *s_tile_refresh;

static void draw_soon(void);

static void tile_redraw(lv_timer_t *timer)
{
    (void)timer;
    s_tile_refresh = NULL;
    draw_soon();
}
/* A batch of ready tiles asks for one redraw, rather than repainting the
 * full map once per arrival. */
static void tile_refresh_soon(void)
{
    if (!s_tile_refresh) {
        s_tile_refresh = lv_timer_create(tile_redraw, 80, NULL);
        lv_timer_set_repeat_count(s_tile_refresh, 1);
    }
}

static tile_t *cache_slot(void)
{
    tile_t *victim = NULL;
    for (int i = 0; i < CACHE_MAX; i++) {
        if (s_cache[i].pending || (s_cache[i].valid && s_cache[i].visible)) {
            continue;
        }
        if (!s_cache[i].valid) {
            return &s_cache[i];
        }
        if (!victim || s_cache[i].used < victim->used) {
            victim = &s_cache[i];
        }
    }
    if (victim) {
        maps_pixels_unref(victim->shared);
        victim->shared = NULL;
        victim->pixels = NULL;
        victim->valid = false;
        memset(&s_dsc[victim - s_cache], 0, sizeof s_dsc[0]);
    }
    return victim;
}

static void tile_ready(uint32_t request, image_bitmap_t *bitmap, void *user)
{
    tile_t *tile = user;
    if (tile->request != request || !tile->pending) {
        return;
    }
    tile->request = 0;
    tile->pending = false;
    if (!bitmap->pixels || bitmap->width != TILE_PX || bitmap->height != TILE_PX) {
        if (tile->z == 0 && tile->x == 0 && tile->y == 0) {
            /* One built-in tile remains available without a card/network. */
            uint32_t w = 0;
            uint32_t h = 0;
            if (board_jpeg_decode_rgb565(
                    maptile_z0_jpeg, maptile_z0_jpeg_len, &tile->pixels, &tile->len, &w, &h) &&
                w == TILE_PX && h == TILE_PX) {
                tile->shared = maps_pixels_take(tile->pixels, tile->len);
                tile->pixels = maps_pixels_data(tile->shared);
                tile->used = ++s_clock;
                tile->valid = tile->pixels != NULL;
            } else {
                free(tile->pixels);
                tile->pixels = NULL;
            }
        } else if (tile->epoch == s_miss_epoch) {
            /* A download can land while this read is in flight. A failure
             * from an earlier card generation must not hide the new file. */
            miss_record(tile->z, tile->x, tile->y);
            if (bitmap->directory_absent) {
                column_record(tile->z, tile->x);
            }
            /* The one card lookup for this tile just failed: download it
             * now, not at the next redraw. Parent tiles are never fetched. */
            if (tile->z == s_zoom) {
                svc_tiles_request(tile->z, tile->x, tile->y);
            }
        }
    } else {
        tile->len = bitmap->bytes;
        tile->shared = maps_pixels_take(bitmap->pixels, bitmap->bytes);
        tile->pixels = maps_pixels_data(tile->shared);
        tile->used = ++s_clock;
        tile->valid = tile->pixels != NULL;
        memset(bitmap, 0, sizeof *bitmap);
    }
    tile_refresh_soon();
}

/* --- negative tile cache ---
 *
 * A missing FAT entry can require walking the directory. Remember absent or
 * unusable tiles so redraws do not repeatedly queue the same JPEG/PNG reads.
 * Epoch-stamped: a download, source change or card insertion invalidates all
 * misses in one increment.
 *
 * EIGHT-WAY SETS, NOT ONE SLOT PER KEY. Two absent tiles sharing a slot evict
 * each other on every record, so each redraw read both again from the card,
 * for as long as the map kept redrawing: a direct-mapped table of 512 with a
 * linear hash put the four corners of a 4 x 5 view in two such pairs, read
 * five and six times each while the view downloaded (simulator). 128 sets of
 * eight never overflow for a 48-tile view and its parents (42,728 views
 * swept); an overflow would only cost a re-read. */
#define MISS_SETS 128
#define MISS_WAYS 8

typedef struct {
    int32_t z, x, y;
    uint32_t epoch;
} miss_t;
EXT_RAM_BSS_ATTR static miss_t s_miss[MISS_SETS][MISS_WAYS];
static uint8_t s_miss_next[MISS_SETS];                 /* round-robin victim */

/* Murmur3's finaliser over the three coordinates in turn: every bit of each
 * reaches the set index. */
static uint32_t tile_hash(int z, int x, int y)
{
    uint32_t h = (uint32_t)z;
    h = h * 0x9E3779B1u + (uint32_t)x;
    h = h * 0x9E3779B1u + (uint32_t)y;
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

static miss_t *miss_find(int z, int x, int y)
{
    miss_t *set = s_miss[tile_hash(z, x, y) % MISS_SETS];
    for (int i = 0; i < MISS_WAYS; i++) {
        if (set[i].epoch == s_miss_epoch && set[i].z == z && set[i].x == x && set[i].y == y) {
            return &set[i];
        }
    }
    return NULL;
}

static bool miss_known(int z, int x, int y)
{
    return miss_find(z, x, y) != NULL;
}

static void miss_record(int z, int x, int y)
{
    if (miss_find(z, x, y)) {
        return;
    }
    const uint32_t k = tile_hash(z, x, y) % MISS_SETS;
    miss_t *set = s_miss[k];
    int way = -1;
    for (int i = 0; i < MISS_WAYS && way < 0; i++) {
        if (set[i].epoch != s_miss_epoch) {
            way = i;      /* stale or empty first */
        }
    }
    if (way < 0) {
        way = s_miss_next[k];
        s_miss_next[k] = (uint8_t)((way + 1) % MISS_WAYS);
    }
    set[way] = (miss_t){z, x, y, s_miss_epoch};
}

/* --- absent tile columns ---
 *
 * Ground the card does not cover has no {z}/{x} directory at all. Once one
 * tile's read says so (image_bitmap_t.directory_absent), every other tile in
 * that column is absent without touching the card: one lookup per column
 * instead of a .jpg and a .png per tile, each walking the {z} directory.
 * Same epoch as the misses, so whatever forgets them all forgets these. A
 * column evicted by a collision only goes back to per-tile reads, whose
 * misses are recorded as usual. */
#define COLUMN_SLOTS 128

typedef struct {
    int32_t z, x;
    uint32_t epoch;
} column_t;
EXT_RAM_BSS_ATTR static column_t s_column[COLUMN_SLOTS];

static column_t *column_slot(int z, int x)
{
    return &s_column[tile_hash(z, x, -1) % COLUMN_SLOTS];
}

static bool column_absent(int z, int x)
{
    const column_t *c = column_slot(z, x);
    return c->epoch == s_miss_epoch && c->z == z && c->x == x;
}

static void column_record(int z, int x)
{
    column_t *c = column_slot(z, x);
    c->z = z;
    c->x = x;
    c->epoch = s_miss_epoch;
}

/* Everything not on the card a moment ago might be now: a download landed, the
 * style changed, or a card was put in. Cheaper than reasoning about which. */
static void miss_forget_all(void)
{
    s_miss_epoch++;
}

/* One tile landed on the card: forget only its miss, and keep a card read of
 * it already in flight from recording a fresh one when it fails. */
static void miss_forget(int z, int x, int y)
{
    miss_t *m = miss_find(z, x, y);
    if (m) {
        m->epoch = 0;
    }
    /* The download made the column's directory. */
    column_t *c = column_slot(z, x);
    if (c->z == z && c->x == x) {
        c->epoch = 0;
    }
    for (int i = 0; i < CACHE_MAX; i++) {
        if (s_cache[i].pending && s_cache[i].z == z && s_cache[i].x == x && s_cache[i].y == y) {
            s_cache[i].epoch = 0;
        }
    }
}

/* Return a decoded hit, or queue its card read and return NULL while loading. */
static tile_t *tile_get(int z, int x, int y)
{
    tile_t *hit = cache_find(z, x, y);
    if (hit) {
        return hit;
    }
    for (int i = 0; i < CACHE_MAX; i++) {
        if (s_cache[i].pending && s_cache[i].z == z && s_cache[i].x == x && s_cache[i].y == y) {
            return NULL;
        }
    }
    if (miss_known(z, x, y)) {
        return NULL;
    }
    if (column_absent(z, x)) {
        miss_record(z, x, y);
        if (z == s_zoom) {
            svc_tiles_request(z, x, y);
        }
        return NULL;
    }

    tile_t *tile = cache_slot();
    if (!tile) {
        return NULL;
    }
    *tile = (tile_t){.z = z, .x = x, .y = y, .epoch = s_miss_epoch};
    tile_submit(tile);
    return NULL;
}

/* ONE CARD JOB PER TILE: the worker tries the JPEG and then the PNG at once.
 * Even a failed FAT lookup can walk a large directory, so none belongs on the
 * input task; and a PNG retry submitted from the JPEG's failure would wait
 * behind every other queued read, holding back the download of a tile the
 * card does not have. */
static const char *const TILE_EXTENSIONS[] = {".jpg", ".png"};

static void tile_submit(tile_t *tile)
{
    char path[PATHBUF];
    snprintf(path, sizeof path, "%s/%s/%d/%d/%d", MAPS_ROOT, s_source, tile->z, tile->x, tile->y);
    image_file_options_t options = {.encoded_limit = 512 * 1024,
        .png_format = IMAGE_DECODE_RGB565,
        .source_width = TILE_PX,
        .source_height = TILE_PX,
        .background_rgb = 0,
        .alternate_names = TILE_EXTENSIONS,
        .alternate_count = 2,
        .alternate_suffixes = true};
    tile->request = image_decode_submit(path, &options, tile_ready, tile);
    tile->pending = tile->request != 0;
}

/* A tile the downloader decoded as it saved it (svc_tiles_take_decoded):
 * into the cache without reading it back off the card. A card read of it
 * still in flight is cancelled and its slot reused. */
static void tile_adopt(const tiles_key_t *k, uint8_t *pixels, size_t bytes)
{
    if (cache_find(k->z, k->x, k->y) || strcmp(s_source, svc_tiles_source()) != 0) {
        free(pixels);
        return;
    }
    tile_t *tile = NULL;
    for (int i = 0; i < CACHE_MAX && !tile; i++) {
        if (s_cache[i].pending && s_cache[i].z == k->z && s_cache[i].x == k->x && s_cache[i].y == k->y) {
            tile = &s_cache[i];
            image_decode_cancel(tile->request);
        }
    }
    if (!tile) {
        tile = cache_slot();
    }
    if (!tile) {
        free(pixels);
        return;
    }
    *tile = (tile_t){.z = k->z, .x = k->x, .y = k->y, .epoch = s_miss_epoch};
    tile->shared = maps_pixels_take(pixels, bytes);
    tile->pixels = maps_pixels_data(tile->shared);
    tile->len = bytes;
    tile->used = ++s_clock;
    tile->valid = tile->pixels != NULL;
    tile_refresh_soon();
}

static void cache_clear(void)
{
    maps_raster_reset();
    if (s_tile_refresh) {
        lv_timer_delete(s_tile_refresh);
        s_tile_refresh = NULL;
    }
    for (int i = 0; i < CACHE_MAX; i++) {
        image_decode_cancel(s_cache[i].request);
        s_cache[i].request = 0;
        s_cache[i].pending = false;
        maps_pixels_unref(s_cache[i].shared);
        s_cache[i].shared = NULL;
        s_cache[i].pixels = NULL;
        s_cache[i].valid = false;
    }
    miss_forget_all();
}

/* --- view state --- */

static double s_lat = 40.4168, s_lon = -3.7038;   /* until a fix arrives */
static int s_zoom = 14;
static int s_edge = TILE_PX;
static maps_view_t s_presented;
static lv_obj_t *s_raster_image;
static lv_image_dsc_t s_raster_dsc;
static maps_pixels_t *s_front;
static lv_timer_t *s_frame_timer;
static bool s_raster_mode;
/* A FRAME THAT NEVER COMES MUST NOT FREEZE THE MAP.
 *
 * In a scaled view the picture and every marker move only when a composed
 * frame arrives, so a worker stuck in a PPA job (or out of memory for its
 * buffer) would leave the whole map still while the shell around it answers.
 * When a scene has waited over RASTER_STALL_MS, the log says where the worker
 * is and the map draws with LVGL's own tile widgets, which scale too, until
 * the worker finishes anything again. */
#define RASTER_STALL_MS 1000
static bool s_raster_waiting, s_raster_off;
static uint32_t s_raster_wait_t0;
/* The worker's finished-frame count when the wait began: any frame after it,
 * even one finished while the stall was being reported, ends the fallback. */
static unsigned s_raster_wait_frames;
static bool s_followed;                          /* centred on the fix once */

/* THE SCREEN MUST NOT TIME OUT WHILE THE MAP IS DOING SOMETHING.
 *
 * os_power.h names map navigation as the example of an app that has to stay
 * lit, and Maps was the one app that never took the lock. Two states earn it,
 * and they are the two where the screen changes WITHOUT anybody touching the
 * glass -- which is exactly when LVGL's inactivity timer fires:
 *
 *   - a live GNSS fix. The marker moves on its own; that is navigation, and a
 *     map that blanks while you are walking is a map that is not there.
 *   - tiles still arriving. The view is visibly filling in, and the download
 *     is the thing being waited for.
 *
 * Nothing else. A map left open and still, with no fix and nothing to fetch,
 * is an ordinary screen and gets the ordinary timeout -- a wake lock held
 * because an app happens to be open is a flat battery, and four inches of this
 * panel is not cheap.
 *
 * Level-triggered from one place, because holds nest: the same idiom
 * app_subghz and app_nfc use. */
static bool s_wake_held;

static void wake_sync(bool want)
{
    if (want == s_wake_held) {
        return;
    }
    s_wake_held = want;
    if (want) {
        os_power_wake_lock();
    } else {
        os_power_wake_unlock();
    }
}
static lv_obj_t *s_stage;
static lv_obj_t *s_attrib;
static lv_obj_t *s_marker;
static lv_obj_t *s_air;      /* aircraft and their tracks, drawn over the tiles */
static lv_obj_t *s_mesh;     /* mesh nodes, the same projection one layer up   */
static lv_obj_t *s_wp;       /* waypoints, and the long-press ring, on top of both */
static lv_obj_t *s_layers;   /* the layers sheet, hidden until asked for       */

/* WHAT A LAYER SWITCH MEANS, and it is worth being strict about: it controls
 * what is DRAWN and nothing else. The Remote ID scanner and the mesh radio keep
 * running either way. A control on a map that quietly turned a radio off would
 * be the worst kind of surprise — somebody hides a layer to see the road better
 * and stops receiving messages.
 *
 * Not persisted, deliberately. Hiding a layer is a "while I look at this"
 * action, and a map that opened with somebody's aircraft still hidden a week
 * later would look broken. */
/* ONE LAYER FOR EVERYTHING THAT FLIES: Remote ID, ADS-B and the LR2021's
 * 868 MHz aircraft, as one app lists them. Each keeps its own marker colour. */
static bool s_show_air = true;
static bool s_show_mesh = true;
static bool s_show_wp = true;
static char s_focus_id[ODID_ID_SIZE + 1];   /* the aircraft the card is about */
static lv_obj_t *s_card, *s_card_title, *s_card_sub, *s_card_trk, *s_card_rssi;
static lv_obj_t *s_locate;   /* kept, so the card can be got out from under it */
static lv_obj_t *s_plus, *s_minus, *s_layer_btn, *s_gps_scrim, *s_card_close;
static lv_obj_t *s_card_go;  /* card -> the aircraft's full Remote ID detail   */
static int32_t s_card_off; /* card's offset from the bottom, clear of the credit */
static void (*s_detail_handler)(const char *key);
static void (*s_adsb_handler)(uint32_t icao);
static void (*s_air_handler)(uint8_t proto, uint32_t addr);
static bool adsb_key(const char *key, uint32_t *icao);
static bool app_key_is(const char *key);
static bool app_detail_open(void);
static const adsb_aircraft_t *adsb_focus(const char *key);
static const svc_air_aircraft_t *air_focus(const char *key);

/* Where each aircraft was last drawn, so a tap can be matched to one. Filled by
 * the draw callback because that is the only place the projection has already
 * been done; hit-testing by re-projecting would be a second implementation of
 * the same arithmetic, free to drift from the one that put the dot there. */
/* Remote ID keys by UAS ID; ADS-B by "adsb:" and the ICAO address, so one
 * string says which table to look in. */
#define APP_CHOICES_MAX 40 /* app points in the list of what is under a finger */
#define HIT_MAX  (RID_MAX + ADSB_MAX + SVC_AIR_MAX)
#define ADSB_KEY "adsb:"
#define AIR_KEY  "air:"   /* air:<svc_air_proto_t>:<address> */
typedef struct {
    int32_t x, y;
    char key[ODID_ID_SIZE + 1];
} air_hit_t;
/* The same idea for mesh nodes, keyed on the node number rather than a string:
 * the number IS the identity on a mesh, and it is what the app's detail view
 * wants. Two arrays and not one tagged union, because the two layers are drawn
 * by two callbacks and each owns its own list. */
typedef struct {
    int32_t x, y;
    uint32_t num;
} node_hit_t;
EXT_RAM_BSS_ATTR static air_hit_t s_hit[HIT_MAX];
static size_t s_hit_n;
EXT_RAM_BSS_ATTR static node_hit_t s_nhit[MESH_NODES_MAX];
static size_t s_nhit_n;
/* Waypoints: keyed on the waypoint's own id, drawn by their own callback, and
 * hit-tested where the pin's HEAD is -- the point that is under a fingertip --
 * not where its tip stands on the coordinate. */
typedef struct {
    int32_t x, y;
    uint32_t id;
} wp_hit_t;
EXT_RAM_BSS_ATTR static wp_hit_t s_whit[MESH_WPS_MAX];
static size_t s_whit_n;
/* The waypoint the card is about, 0 for none. Exclusive with s_focus_node and
 * s_focus_id: one card, one subject. */
static uint32_t s_focus_wp;
static void (*s_wp_open)(uint32_t id);
static void (*s_wp_create)(double lat, double lon);
/* How far the finger travelled while down. A map's whole interaction is
 * dragging, so "was that a tap?" cannot be answered by the press alone. Here,
 * not beside its user, because the long-press ring reads it too. */
static int32_t s_drag_px;
/* Raw contacts drive the map before LVGL's gesture recognition threshold. */
static bool s_pinching, s_pinch_changed, s_pinch_tail;
static double s_pinch_distance, s_pinch_world, s_pinch_lat, s_pinch_lon;
static int s_pinch_x, s_pinch_y;
static int s_pinch_last_x, s_pinch_last_y;   /* the previous frame's midpoint */
static double s_pinch_last_distance;
/* A LONG PRESS, ARBITRATED BY US. LVGL's own LV_EVENT_LONG_PRESSED fires at its
 * global 400 ms and does not care that the finger has been dragging the map the
 * whole time; the ring needs the elapsed time anyway, so one timer owns both. */
#define LP_MS      500
#define LP_RING_MS 150      /* the ring only appears once it is clearly a hold */
static bool s_lp_armed, s_lp_fired;
static int32_t s_lp_x, s_lp_y;
static uint32_t s_lp_t0;
static lv_timer_t *s_lp_timer;
/* Which mesh node the card is about, 0 for none. Never set at the same time as
 * s_focus_id: one card, one subject. */
static uint32_t s_focus_node;
static void (*s_mesh_handler)(uint32_t num);
static lv_obj_t *s_hint;
static lv_obj_t *s_wp_help, *s_pick_panel, *s_pick_coords, *s_pick_title;
static bool s_help_done, s_help_visible, s_help_busy, s_help_dismissed;
static mesh_wp_t s_area_draft;
static bool s_area_preview;
static int s_area_corner;
static uint32_t s_help_elapsed, s_help_tick;
static struct {
    bool active;
    int32_t x, y;              /* stage-local centre of the unobscured map */
    double lat, lon;
    maps_view_t origin;
    bool followed;
    uint32_t node, wp;
    char id[ODID_ID_SIZE + 1];
    void (*done)(bool accepted, double lat, double lon);
} s_pick;
static void pick_layout(void);
static void pick_begin(double lat, double lon);
static void pick_update(void);
static void area_fit(const mesh_wp_t *w);
static void bounds_fit(double south, double north, double west, double east, int max_zoom);
static void place_geo_at(double lat, double lon, int32_t sx, int32_t sy);

static void pick_finish(bool accepted);
static void help_sync(bool tiles_busy);
static void help_dismiss(void);
static void map_layout(lv_event_t *e);
/* The soft-permission pair: a chip that says the receiver is off, and the
 * sheet that offers to switch it on. See os_app_t's `wants_gps`. */
static lv_obj_t *s_gpschip;
static lv_obj_t *s_gpssheet;
static lv_obj_t *s_scale_widget;
static maps_scale_t s_scale;
static lv_timer_t *s_timer;
static lv_obj_t *s_choice;
static lv_obj_t *s_layer_air_count, *s_layer_mesh_count, *s_layer_wp_count;
static bool s_reveal_pending;
EXT_RAM_BSS_ATTR static struct {
    uint32_t node;
    uint32_t wp;
    char id[ODID_ID_SIZE + 1];
} s_choices[MESH_NODES_MAX + HIT_MAX + MESH_WPS_MAX + APP_CHOICES_MAX];
typedef struct {
    bool valid, restoring;
    double lat, lon;
    int zoom, edge;
    uint32_t node;
    uint32_t wp;
    char id[ODID_ID_SIZE + 1];
} maps_return_t;
static maps_return_t s_return;

bool app_maps_has_return(void)
{
    return s_return.valid;
}
bool app_maps_return(void)
{
    if (!s_return.valid || !board_sd_mounted()) {
        return false;
    }
    s_return.restoring = true;
    os_app_open("maps");
    return strcmp(os_app_current(), "maps") == 0;
}

static lv_obj_t *s_pool[POOL_MAX];

static bool s_have_tiles;

/* Screen pixels one tile occupies at the camera being built. Drawing,
 * panning and the pinch anchor all read it, so they cannot disagree. */
static int tile_screen_px(void)
{
    return s_edge;
}

/* The narrowest the world may get: the stage's short side, on the PPA's
 * 16 px grid. z0 draws its single tile at this size. */
static int world_fit(void)
{
    int w = lv_obj_get_width(s_stage);
    int h = lv_obj_get_height(s_stage);
    int fit = w < h ? w : h;
    return fit > TILE_PX ? ((fit + 8) / 16) * 16 : TILE_PX;
}
/* The two local-distance rulers share a right edge, with a one-pixel white
 * halo around dark text/lines. No plate, image buffer or clickable surface. */
#define SCALE_MAX_PX 120
#define SCALE_RIGHT  16
#define SCALE_BOTTOM 6

static void scale_text(lv_layer_t *layer, const char *text, const lv_area_t *area)
{
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.font = &aether_font_20;
    label.text = text;
    label.text_local = 1;
    label.align = LV_TEXT_ALIGN_RIGHT;
    label.color = lv_color_white();
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            if (!x && !y) {
                continue;
            }
            lv_area_t halo = *area;
            halo.x1 += x;
            halo.x2 += x;
            halo.y1 += y;
            halo.y2 += y;
            lv_draw_label(layer, &label, &halo);
        }
    }
    label.color = lv_color_hex(0x20252a);
    lv_draw_label(layer, &label, area);
}

static void scale_ruler(lv_layer_t *layer, int32_t right, int32_t y, int pixels, int tick)
{
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    for (int pass = 0; pass < 2; pass++) {
        line.color = pass ? lv_color_hex(0x20252a) : lv_color_white();
        line.width = pass ? 2 : 4;
        line.p1 = (lv_point_precise_t){right - pixels, y};
        line.p2 = (lv_point_precise_t){right, y};
        lv_draw_line(layer, &line);
        line.p2 = (lv_point_precise_t){right - pixels, y + tick};
        lv_draw_line(layer, &line);
    }
}

static void draw_scale(lv_event_t *event)
{
    lv_obj_t *widget = lv_event_get_target(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t a;
    lv_obj_get_coords(widget, &a);
    int32_t right = a.x2 - 2;
    int32_t imperial_y = a.y1 + aether_font_20.line_height + 3;
    int32_t metric_y = imperial_y + 7;
    lv_area_t text = {a.x1 + 2, a.y1 + 1, right, imperial_y - 2};
    scale_text(layer, s_scale.imperial.label, &text);
    scale_ruler(layer, right, imperial_y, s_scale.imperial.pixels, -6);
    scale_ruler(layer, right, metric_y, s_scale.metric.pixels, 6);
    text.y1 = metric_y + 3;
    text.y2 = a.y2 - 1;
    scale_text(layer, s_scale.metric.label, &text);
}

static void scale_update(void)
{
    if (!s_scale_widget) {
        return;
    }
    bool valid =
        maps_scale_compute(s_presented.lat, s_presented.zoom, s_presented.edge, SCALE_MAX_PX, &s_scale);
    lv_obj_set_hidden(s_scale_widget, !valid);
    if (valid) {
        lv_obj_invalidate(s_scale_widget);
    }
}

/* Does this zoom level actually hold a tile?
 *
 * Cheap on purpose: first x directory, first file inside it, stop. A level
 * that exists as an empty tree -- which a cancelled download leaves behind --
 * is not a level you can look at. */
static bool zoom_has_tile(const char *root, int z)
{
    char zp[PATHBUF];
    snprintf(zp, sizeof(zp), "%s/%d", root, z);
    DIR *zd = opendir(zp);
    if (!zd) {
        return false;
    }

    bool found = false;
    struct dirent *xe;
    while (!found && (xe = readdir(zd)) != NULL) {
        if (xe->d_name[0] == '.') {
            continue;
        }
        char xp[PATHBUF];
        if (snprintf(xp, sizeof(xp), "%s/%s", zp, xe->d_name) >= (int)sizeof(xp)) {
            continue;
        }
        DIR *xd = opendir(xp);
        if (!xd) {
            continue;                       /* a stray file, not an x dir */
        }
        struct dirent *ye;
        while ((ye = readdir(xd)) != NULL) {
            if (ye->d_name[0] == '.') {
                continue;
            }
            found = true;                        /* one tile is enough */
            break;
        }
        closedir(xd);
    }
    closedir(zd);
    return found;
}

/* Is the tile under (s_lat, s_lon) at zoom z on the card? JPEG or a
 * hand-filled PNG, the same two names the image worker tries. */
static bool tile_here_on_card(const char *root, int z)
{
    const int n = 1 << z;
    int x = (int)floor(lon_to_tilex(s_lon, z));
    int y = (int)floor(lat_to_tiley(s_lat, z));
    x = ((x % n) + n) % n;
    if (y < 0) {
        y = 0;
    }
    if (y >= n) {
        y = n - 1;
    }

    char p[PATHBUF];
    struct stat st;
    snprintf(p, sizeof(p), "%s/%d/%d/%d.jpg", root, z, x, y);
    if (stat(p, &st) == 0 && st.st_size > 0) {
        return true;
    }
    snprintf(p, sizeof(p), "%s/%d/%d/%d.png", root, z, x, y);
    return stat(p, &st) == 0 && st.st_size > 0;
}

/* THE ZOOM THE CARD CAN ACTUALLY DRAW.
 *
 * s_zoom starts at 14, and with no network that is a guess: a card holding
 * z5 opens on an empty grid and the only clue is "no tiles", with the user
 * left to find the right level by pressing minus. Offline, the cached levels
 * are the only ones that exist, so one of them is the right place to start.
 *
 * Judged at the place being shown, not anywhere on the card: a card with z14
 * for another city and z5 for the world still has nothing at z14 here. Only
 * when no level covers this place does any tile at all count, as before.
 *
 * Nearest to the current zoom rather than the highest or the lowest: it keeps
 * whatever the user last chose when that still works, and moves as little as
 * possible when it does not. Ties go to the closer-in level, which is the one
 * with more detail. */
static void pick_cached_zoom(void)
{
    char root[PATHBUF];
    snprintf(root, sizeof(root), "%s/%s", MAPS_ROOT, s_source);
    if (tile_here_on_card(root, s_zoom)) {
        return;   /* what we have is fine */
    }

    DIR *d = opendir(root);
    if (!d) {
        return;
    }

    int here = -1;
    int here_dist = 99;   /* nearest level covering this place */
    int any = -1;
    int any_dist = 99;     /* nearest level holding any tile */
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char *end = NULL;
        const long z = strtol(e->d_name, &end, 10);
        if (end == e->d_name || *end != '\0' || z < ZOOM_MIN || z > ZOOM_MAX) {
            continue;
        }
        int dist = (int)z - s_zoom;
        if (dist < 0) {
            dist = -dist;
        }
        /* Strictly nearer, or equally near and deeper. */
        if ((dist < here_dist || (dist == here_dist && (int)z > here)) && tile_here_on_card(root, (int)z)) {
            here = (int)z;
            here_dist = dist;
        }
        if (here < 0 && (dist < any_dist || (dist == any_dist && (int)z > any)) &&
            zoom_has_tile(root, (int)z)) {
            any = (int)z;
            any_dist = dist;
        }
    }
    closedir(d);
    if (here >= 0) {
        s_zoom = here;
    } else if (any >= 0 && !zoom_has_tile(root, s_zoom)) {
        s_zoom = any;
    }
}

static void check_tiles_present(void)
{
    char was[sizeof s_source];
    strlcpy(was, s_source, sizeof was);

    /* The download service owns the source name; follow it so cached and
     * freshly fetched tiles land in the same tree. */
    if (svc_tiles_source() && svc_tiles_source()[0]) {
        strlcpy(s_source, svc_tiles_source(), sizeof(s_source));
    }
    s_have_tiles = false;
    char root[PATHBUF];
    snprintf(root, sizeof root, "%s/%s", MAPS_ROOT, s_source);
    struct stat st;
    s_have_tiles = stat(root, &st) == 0 && S_ISDIR(st.st_mode);

    /* A different style is a different tree, so what was absent under the old
     * name says nothing about the new one. */
    if (strcmp(was, s_source) != 0) {
        miss_forget_all();
    }
}

/* Only when the card is all there is. Online, z14 is a reasonable place to
 * start and the missing tiles will arrive; offline -- downloads switched off,
 * or switched on with no network, which is the default since downloads are
 * on out of the box -- an empty grid is all that is ever going to be there. */
static void pick_offline_zoom(void)
{
    if (s_have_tiles && !svc_tiles_online()) {
        pick_cached_zoom();
    }
}

/* Lay the visible tiles out around the centre and blit whatever the card has. */

/* ------------------------------------------------------- aircraft overlay
 *
 * Remote ID aircraft, drawn over the tiles by the same projection the tiles
 * use. One transparent object with a draw callback rather than an lv_line per
 * aircraft: the track is up to 128 points that move every second, and a
 * polyline object would have to be rebuilt each time anyway.
 *
 * They are drawn here rather than in a map of app_traffic's own so that an
 * aircraft inherits the pan, the zoom and the cached tiles that already work.
 */

/* The card the mockup showed and the first build did not: which aircraft the
 * map is following, and how much of a track there is. It is the difference
 * between a red dot and knowing whose red dot it is. */
/* Hand back to app_traffic, which lent us the handler. Nothing happens if it
 * never did — Maps is usable without the Remote ID app being present. */
static void detail_cb(lv_event_t *e)
{
    (void)e;
    s_return.valid = true;
    s_return.lat = s_lat;
    s_return.lon = s_lon;
    s_return.zoom = s_zoom;
    s_return.edge = s_edge;
    s_return.node = s_focus_node;
    s_return.wp = s_focus_wp;
    snprintf(s_return.id, sizeof s_return.id, "%s", s_focus_id);
    if (s_focus_wp != 0) {
        if (s_wp_open) {
            s_wp_open(s_focus_wp);
        }
        return;
    }
    if (s_focus_node != 0) {
        if (s_mesh_handler) {
            s_mesh_handler(s_focus_node);
        }
        return;
    }
    if (app_key_is(s_focus_id)) {
        (void)app_detail_open();
        return;
    }
    uint32_t icao;
    if (adsb_key(s_focus_id, &icao)) {
        if (s_adsb_handler) {
            s_adsb_handler(icao);
        }
        return;
    }
    const svc_air_aircraft_t *air = air_focus(s_focus_id);
    if (air) {
        if (s_air_handler) {
            s_air_handler(air->proto, air->addr);
        }
        return;
    }
    if (s_detail_handler && s_focus_id[0]) {
        s_detail_handler(s_focus_id);
    }
}

void app_maps_set_detail_handler(void (*fn)(const char *key))
{
    s_detail_handler = fn;
}
void app_maps_set_adsb_handler(void (*fn)(uint32_t icao))
{
    s_adsb_handler = fn;
}
void app_maps_set_air_handler(void (*fn)(uint8_t proto, uint32_t addr))
{
    s_air_handler = fn;
}

/* The 868 MHz aircraft a focus key names, or NULL: not one, or gone. */
static void air_key_of(const svc_air_aircraft_t *a, char *out, size_t cap)
{
    snprintf(out, cap, AIR_KEY "%u:%06lX", (unsigned)a->proto, (unsigned long)a->addr);
}
static const svc_air_aircraft_t *air_focus(const char *key)
{
    if (strncmp(key, AIR_KEY, sizeof AIR_KEY - 1) != 0) {
        return NULL;
    }
    char *end = NULL;
    const unsigned long proto = strtoul(key + sizeof AIR_KEY - 1, &end, 10);
    if (!end || *end != ':') {
        return NULL;
    }
    return svc_air_find((uint8_t)proto, (uint32_t)strtoul(end + 1, NULL, 16));
}
static const char *const AIR_PROTO[SVC_AIR_PROTO_COUNT] = {"FLARM", "ADS-L", "FANET"};
/* As the Air traffic app writes them: FANET as vendor:address. */
static void air_name(const svc_air_aircraft_t *a, char *out, size_t cap)
{
    if (a->proto == SVC_AIR_FANET) {
        snprintf(out, cap, "%02lX:%04lX", (unsigned long)(a->addr >> 16), (unsigned long)(a->addr & 0xFFFF));
    } else {
        snprintf(out, cap, "%06lX", (unsigned long)a->addr);
    }
}

/* The ADS-B aircraft a focus key names, or NULL: not one, or gone. */
static bool adsb_key(const char *key, uint32_t *icao)
{
    if (strncmp(key, ADSB_KEY, sizeof ADSB_KEY - 1) != 0) {
        return false;
    }
    *icao = (uint32_t)strtoul(key + sizeof ADSB_KEY - 1, NULL, 16);
    return true;
}
static const adsb_aircraft_t *adsb_focus(const char *key)
{
    uint32_t icao;
    if (!adsb_key(key, &icao)) {
        return NULL;
    }
    return adsb_table_find_c(svc_adsb_table(), icao);
}
static void adsb_name(const adsb_aircraft_t *a, char *out, size_t cap)
{
    if (a->callsign[0]) {
        snprintf(out, cap, "%s", a->callsign);
    } else {
        snprintf(out, cap, "%06lX", (unsigned long)a->icao);
    }
}

/* app_meshtastic plugs in here, the same way app_traffic plugs into the one
 * above: the map knows where a node is, the app knows everything else about it,
 * and neither has to include the other's screens. */
void app_maps_set_mesh_handler(void (*fn)(uint32_t num))
{
    s_mesh_handler = fn;
}

/* Same seam for waypoints, two-way: the card's button opens a waypoint's detail,
 * and a long press asks for a new one at a place. Registered, not called, for
 * the reason above -- app_meshtastic already includes this header. */
void app_maps_set_waypoint_handler(void (*open)(uint32_t id), void (*create)(double lat, double lon))
{
    s_wp_open = open;
    s_wp_create = create;
}

void app_maps_waypoint_created(void)
{
    s_help_done = true;
    nvs_handle_t nvs;
    if (nvs_open("maps", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    if (nvs_set_i32(nvs, "wp_help_done", 1) == ESP_OK) {
        nvs_commit(nvs);
    }
    nvs_close(nvs);
}

bool app_maps_pick_location(double lat, double lon, void (*done)(bool accepted, double lat, double lon))
{
    if (!done || !board_sd_mounted() || !isfinite(lat) || !isfinite(lon) || fabs(lat) > 85.0511 ||
        fabs(lon) > 180.0) {
        return false;
    }
    /* Opening Maps destroys the editor's widgets. Its caller owns a saved
     * draft and restores it from the callback, including on Cancel. */
    const maps_return_t back = s_return;
    app_maps_focus(lat, lon, NULL);
    os_app_open("maps");
    if (!s_stage || strcmp(os_app_current(), "maps") != 0) {
        return false;
    }
    s_return = back;
    s_pick.done = done;
    pick_begin(lat, lon);
    return true;
}

bool app_maps_pick_area(const mesh_wp_t *draft, int corner, double lat, double lon,
    void (*done)(bool accepted, double lat, double lon))
{
    if (!draft) {
        return false;
    }
    /* Copy before opening Maps destroys the calling editor. */
    const mesh_wp_t copy = *draft;
    if (!app_maps_pick_location(lat, lon, done)) {
        return false;
    }
    s_area_draft = copy;
    s_area_preview = true;
    s_area_corner = corner;
    if (mesh_wp_has_area(&copy)) {
        area_fit(&copy);
        lv_area_t stage;
        lv_obj_get_coords(s_stage, &stage);
        place_geo_at(lat, lon, stage.x1 + s_pick.x, stage.y1 + s_pick.y);
    }
    if (s_pick_title) {
        int title_id;
        if (corner == 1) {
            title_id = M_ZONE_FIRST;
        } else if (corner == 2) {
            title_id = M_ZONE_OTHER;
        } else {
            title_id = M_ZONE_CENTER;
        }
        lv_label_set_text(s_pick_title, T(title_id));
    }
    if (s_wp) {
        lv_obj_invalidate(s_wp);
    }
    draw();
    return true;
}

static void card_update(void);

/* Nothing is selected any more. Both focuses, always: leaving one set would put
 * the card straight back up on the next frame. */
static void card_forget(void)
{
    s_focus_id[0] = '\0';
    s_focus_node = 0;
    s_focus_wp = 0;
    card_update();
}

static void card_close_cb(lv_event_t *e)
{
    (void)e;
    card_forget();
}

/* Is the point on the card itself? The card is not clickable -- a clickable
 * container here swallowed the press meant for the button inside it -- so taps
 * on it fall through to the stage, and without this touching the card would
 * dismiss it. */
static bool card_covers(const lv_point_t *p)
{
    if (!s_card || lv_obj_is_hidden(s_card)) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(s_card, &a);
    return p->x >= a.x1 && p->x <= a.x2 && p->y >= a.y1 && p->y <= a.y2;
}

static void card_hide(void)
{
    lv_obj_set_hidden(s_card, true);
}

/* The card, about a mesh node. Deliberately the SAME card as the aircraft's:
 * one thing on screen that describes whatever you last tapped, rather than two
 * that can both be up at once and disagree about which dot you meant. */
static void card_update_node(void)
{
    const mesh_node_t *nd = mesh_nodedb_find(s_focus_node);
    /* Pruned, or it stopped reporting a position: hide rather than describe a
     * node the map is no longer drawing. */
    if (nd == NULL || !nd->has_pos) {
        card_hide();
        return;
    }
    lv_obj_set_hidden(s_card, false);
    /* IN FRONT OF THE DOTS IT DESCRIBES.
     *
     * The card is created before the mesh layer, so the node dots drew over
     * the card that names one of them -- reported with a photograph, green dots
     * sitting on top of the text. Raised on every reveal rather than reordered
     * once at build time: the aircraft and mesh layers are rebuilt as their
     * data changes, and each rebuild would put them back on top. */
    lv_obj_move_foreground(s_card);

    char nm[MESH_LONG_NAME_MAX + 8];
    lv_label_set_text(s_card_title, mesh_nodedb_name(nd, nm, sizeof nm));

    /* The number, because that is what every other node list keys on and what
     * makes two devices with the same long name tellable apart. */
    char buf[96];
    int k = snprintf(buf, sizeof buf, "!%08x", (unsigned)nd->num);
    if (nd->has_battery && k > 0 && (size_t)k < sizeof buf) {
        snprintf(buf + k, sizeof buf - (size_t)k, " · %u%%", nd->battery_pct);
    }
    lv_label_set_text(s_card_sub, buf);

    /* Contact age is available; the protocol has no position-age field here. */
    uint32_t now = (uint32_t)time(NULL);
    if (nd->last_heard_s && now >= nd->last_heard_s) {
        unsigned age = now - nd->last_heard_s;
        char duration[24];
        if (age < 3600) {
            snprintf(duration, sizeof duration, "%u min", age / 60);
        } else if (age < 86400) {
            snprintf(duration, sizeof duration, "%u h", age / 3600);
        } else {
            snprintf(duration, sizeof duration, "%u d", age / 86400);
        }
        snprintf(buf, sizeof buf, T(M_SEEN_AGE), duration);
    } else {
        snprintf(buf, sizeof buf, "%s", T(M_SEEN_UNKNOWN));
    }
    lv_label_set_text(s_card_trk, buf);
    lv_obj_set_style_text_color(s_card_trk,
        lv_color_hex(nd->last_heard_s && now >= nd->last_heard_s && now - nd->last_heard_s > 86400
                         ? 0xf0b429
                         : 0xaab6c4),
        0);
    lv_label_set_text(lv_obj_get_child(s_card_go, 0), T(M_VIEW_NODE));

    /* Only a reading somebody actually took. A node read back from the card
     * file with no RSSI would otherwise claim a confident 0 dBm. */
    buf[0] = '\0';
    if (nd->rssi_dbm != 0) {
        snprintf(buf, sizeof buf, "%d dBm", (int)nd->rssi_dbm);
    }
    char hops[32] = "";
    if (nd->hops == 0) {
        snprintf(hops, sizeof hops, "%s", T(M_NODE_DIRECT));
    } else if (nd->hops == 1) {
        snprintf(hops, sizeof hops, "%s", T(M_NODE_HOP1));
    } else if (nd->hops > 1) {
        snprintf(hops, sizeof hops, T(M_NODE_HOPS), (int)nd->hops);
    }
    if (hops[0]) {
        size_t len = strlen(buf);
        snprintf(buf + len, sizeof buf - len, "%s%s", len ? " · " : "", hops);
    }
    lv_label_set_text(s_card_rssi, buf);
    lv_obj_set_hidden(s_card_rssi, buf[0] == '\0');
}

/* The pin's glyph: what the sender chose when this device can draw it, the
 * pushpin when it cannot -- a codepoint outside our set would be a box. */
static uint32_t wp_glyph(uint32_t icon)
{
    const uint32_t cp = icon ? icon : 0x1F4CD;
    return emoji_image(cp, false) ? cp : 0x1F4CD;
}

static void utf8_put(char *out, uint32_t cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        out[1] = 0;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 63));
        out[2] = 0;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 63));
        out[2] = (char)(0x80 | (cp & 63));
        out[3] = 0;
    } else {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 63));
        out[2] = (char)(0x80 | ((cp >> 6) & 63));
        out[3] = (char)(0x80 | (cp & 63));
        out[4] = 0;
    }
}

/* The card, about a waypoint: the same card, a third kind of subject. */
static void card_update_wp(void)
{
    const uint32_t now = (uint32_t)time(NULL);
    const mesh_wp_t *w = mesh_wps_find(s_focus_wp);
    /* Retracted or expired while selected: stop describing it. */
    if (w == NULL || !mesh_wp_active(w, now)) {
        card_hide();
        return;
    }
    lv_obj_set_hidden(s_card, false);
    lv_obj_move_foreground(s_card);     /* in front of the pins it describes */

    char glyph[8];
    char buf[192];
    char ch[48];
    char who[64];
    char fb[48];
    utf8_put(glyph, wp_glyph(w->icon));
    snprintf(buf, sizeof buf, "%s %s", glyph, w->name);
    lv_label_set_text(s_card_title, buf);

    if (w->local_only) {
        snprintf(ch, sizeof ch, "%s", T(M_ZONE_LOCAL));
    } else if (w->dm_node) {
        snprintf(ch, sizeof ch, "!%08x", (unsigned)w->dm_node);
    } else if (w->source_channel[0]) {
        snprintf(ch, sizeof ch, "%s", w->source_channel);
    } else {
        svc_mesh_channel_name(w->channel, ch, sizeof ch);
    }
    buf[0] = '\0';
    if (w->from != 0) {
        const mesh_node_t *nd = mesh_nodedb_find(w->from);
        char name[MESH_LONG_NAME_MAX + 8];
        if (nd) {
            snprintf(who, sizeof who, "%s", mesh_nodedb_name(nd, name, sizeof name));
        } else {
            snprintf(who, sizeof who, "!%08x", (unsigned)w->from);
        }
        snprintf(buf, sizeof buf, T(M_WP_FROM), who);
        strncat(buf, " \xC2\xB7 ", sizeof buf - strlen(buf) - 1);
    }
    strncat(buf, ch, sizeof buf - strlen(buf) - 1);
    if (w->changed_s && now >= w->changed_s) {
        char age[32];
        svc_mesh_fmt_age(age, sizeof age, now - w->changed_s);
        strncat(buf, " \xC2\xB7 ", sizeof buf - strlen(buf) - 1);
        strncat(buf, age, sizeof buf - strlen(buf) - 1);
    }
    lv_label_set_text(s_card_sub, buf);

    char rel[64];
    svc_mesh_fmt_relative(rel, sizeof rel, w->lat, w->lon);
    snprintf(buf, sizeof buf, "%s%s%s", w->desc, (w->desc[0] && rel[0]) ? "\n" : "", rel);
    if (mesh_wp_has_area(w)) {
        char shape[100];
        if (w->radius_m) {
            snprintf(shape, sizeof shape, T(M_ZONE_RADIUS), (unsigned)w->radius_m);
        } else {
            snprintf(shape, sizeof shape, "%s", T(M_ZONE_BOX));
        }
        snprintf(buf, sizeof buf, "%s%s%s\n%s", shape, w->radius_m && w->has_box ? " + " : "",
            w->radius_m && w->has_box ? T(M_ZONE_BOX) : "",
            T(w->alerts & MESH_GF_ENABLED ? M_ZONE_ALERT_ON : M_ZONE_ALERT_OFF));
    }
    lv_label_set_text(s_card_trk, buf);
    lv_obj_set_style_text_color(s_card_trk, lv_color_hex(0xaab6c4), 0);
    lv_obj_set_hidden(s_card_trk, buf[0] == '\0');

    char exp[64];
    svc_mesh_fmt_expiry(exp, sizeof exp, w->expire_s, now);
    if (w->locked_to == 0) {
        snprintf(buf, sizeof buf, "%s", exp);
    } else if (w->locked_to == svc_mesh_node_num()) {
        snprintf(buf, sizeof buf, "%s \xC2\xB7 %s", exp, T(M_WP_LOCKED_YOU));
    } else {
        const mesh_node_t *nd = mesh_nodedb_find(w->locked_to);
        char name[MESH_LONG_NAME_MAX + 8];
        if (nd) {
            snprintf(who, sizeof who, "%s", mesh_nodedb_name(nd, name, sizeof name));
        } else {
            snprintf(who, sizeof who, "!%08x", (unsigned)w->locked_to);
        }
        char lock[96];
        snprintf(lock, sizeof lock, T(M_WP_LOCKED_TO), who);
        snprintf(buf, sizeof buf, "%s \xC2\xB7 %s", exp, lock);
    }
    (void)fb;
    lv_label_set_text(s_card_rssi, buf);
    lv_obj_set_hidden(s_card_rssi, false);
    lv_label_set_text(lv_obj_get_child(s_card_go, 0), T(M_DETAIL));
}

/* The card, about an ADS-B aircraft: the same card, a fourth kind of subject. */
static void card_update_adsb(const adsb_aircraft_t *a)
{
    if (!a || !a->has_pos) {
        card_hide();
        return;
    }
    lv_obj_set_hidden(s_card, false);
    lv_obj_move_foreground(s_card);
    char buf[96];
    char alt[40];
    adsb_name(a, buf, sizeof buf);
    lv_label_set_text(s_card_title, buf);
    /* Feet and metres, thousands with a no-break space, as the ADS-B app. */
    long m = lround(a->has_alt ? a->alt_ft * 0.3048 : 0);
    /* Beyond any aircraft either way; it bounds the text below to ms[]. */
    if (m > 99999) {
        m = 99999;
    } else if (m < -9999) {
        m = -9999;
    }
    char ms[16];
    if (m >= 1000) {
        snprintf(ms, sizeof ms, "%ld\xC2\xA0%03ld m", m / 1000, m % 1000);
    } else {
        snprintf(ms, sizeof ms, "%ld m", m);
    }
    if (!a->has_alt) {
        snprintf(alt, sizeof alt, "\xE2\x80\x94 ft");
    } else if (a->alt_ft >= 18000) {
        snprintf(alt, sizeof alt, "FL%03d \xC2\xB7 %s", (int)((a->alt_ft + 50) / 100), ms);
    } else {
        snprintf(alt, sizeof alt, "%d ft \xC2\xB7 %s", (int)a->alt_ft, ms);
    }
    if (a->has_speed) {
        snprintf(buf, sizeof buf, "%s \xC2\xB7 %.0f kt", alt, a->speed_kt);
    } else {
        snprintf(buf, sizeof buf, "%s", alt);
    }
    lv_label_set_text(s_card_sub, buf);
    const char *cc = adsb_country(a->icao);
    adsb_operator_t op;
    if (a->callsign[0] && svc_adsb_operator(a->callsign, &op)) {
        snprintf(buf, sizeof buf, "%s \xC2\xB7 ICAO %06lX", op.radio[0] ? op.radio : op.name,
            (unsigned long)a->icao);
    } else {
        snprintf(
            buf, sizeof buf, "ICAO %06lX%s%s", (unsigned long)a->icao, cc ? " \xC2\xB7 " : "", cc ? cc : "");
    }
    lv_label_set_text(s_card_trk, buf);
    lv_obj_set_style_text_color(s_card_trk, lv_color_hex(0xaab6c4), 0);
    snprintf(buf, sizeof buf, "ADS-B \xC2\xB7 %.1f dBm", a->rssi_x2 / 2.0);
    if (os_i18n_lang() != OS_LANG_EN) {
        for (char *p = buf; *p; p++) {
            if (*p == '.') {
                *p = ',';
            }
        }
    }
    lv_label_set_text(s_card_rssi, buf);
    lv_obj_set_hidden(s_card_rssi, false);
    lv_label_set_text(lv_obj_get_child(s_card_go, 0), T(M_VIEW_AIR));
}

/* The card, about an 868 MHz aircraft (svc_air): what its protocol carries. */
static void card_update_air(const svc_air_aircraft_t *a)
{
    if (!a || !a->has_pos) {
        card_hide();
        return;
    }
    lv_obj_set_hidden(s_card, false);
    lv_obj_move_foreground(s_card);
    char buf[96];
    char alt[24];
    char spd[24];
    air_name(a, buf, sizeof buf);
    lv_label_set_text(s_card_title, buf);
    if (a->has_alt) {
        snprintf(alt, sizeof alt, "%ld m", (long)a->alt_m);
    } else {
        snprintf(alt, sizeof alt, "\xE2\x80\x94 m");
    }
    if (a->has_track) {
        snprintf(spd, sizeof spd, " \xC2\xB7 %.0f km/h", a->speed_ms * 3.6);
    } else {
        spd[0] = '\0';
    }
    snprintf(buf, sizeof buf, "%s%s", alt, spd);
    lv_label_set_text(s_card_sub, buf);
    snprintf(buf, sizeof buf, T(M_MSGS_FMT), (unsigned)a->frames);
    lv_label_set_text(s_card_trk, buf);
    lv_obj_set_style_text_color(s_card_trk, lv_color_hex(0xaab6c4), 0);
    snprintf(buf, sizeof buf, "%s \xC2\xB7 %.1f dBm", AIR_PROTO[a->proto], a->rssi_x2 / 2.0);
    if (os_i18n_lang() != OS_LANG_EN) {
        for (char *p = buf; *p; p++) {
            if (*p == '.') {
                *p = ',';
            }
        }
    }
    lv_label_set_text(s_card_rssi, buf);
    lv_obj_set_hidden(s_card_rssi, false);
    lv_label_set_text(lv_obj_get_child(s_card_go, 0), T(M_VIEW_AIR));
}

#include "maps_apps.inc"

static void card_update(void)
{
    if (!s_card) {
        return;
    }
    if ((s_layers && !lv_obj_is_hidden(s_layers)) || (s_gps_scrim && !lv_obj_is_hidden(s_gps_scrim)) ||
        s_choice) {
        card_hide();
        help_sync(s_help_busy);
        return;
    }
    if (s_focus_wp != 0) {
        card_update_wp();
        return;
    }
    if (s_focus_node != 0) {
        card_update_node();
        return;
    }
    if (app_key_is(s_focus_id)) {
        card_update_app();
        return;
    }
    uint32_t adsb_icao;
    if (adsb_key(s_focus_id, &adsb_icao)) {
        card_update_adsb(adsb_focus(s_focus_id));
        return;
    }
    if (!strncmp(s_focus_id, AIR_KEY, sizeof AIR_KEY - 1)) {
        card_update_air(air_focus(s_focus_id));
        return;
    }
    const rid_table_t *t = svc_scan_aircraft();
    const rid_aircraft_t *a = NULL;
    for (size_t i = 0; i < t->n; i++) {
        char key[ODID_ID_SIZE + 1];
        rid_key(&t->e[i], key, sizeof key);
        if (s_focus_id[0] && strcmp(key, s_focus_id) == 0) {
            a = &t->e[i];
            break;
        }
    }
    /* No focus, or it has gone: hide rather than show a stale aircraft. */
    if (!a) {
        card_hide();
        return;
    }
    lv_obj_set_hidden(s_card, false);
    /* IN FRONT OF THE DOTS IT DESCRIBES.
     *
     * The card is created before the mesh layer, so the node dots drew over
     * the card that names one of them -- reported with a photograph, green dots
     * sitting on top of the text. Raised on every reveal rather than reordered
     * once at build time: the aircraft and mesh layers are rebuilt as their
     * data changes, and each rebuild would put them back on top. */
    lv_obj_move_foreground(s_card);

    char key[ODID_ID_SIZE + 1];
    rid_key(a, key, sizeof key);
    lv_label_set_text(s_card_title, key);
    lv_obj_set_style_text_color(s_card_trk, lv_color_hex(0xaab6c4), 0);
    lv_label_set_text(lv_obj_get_child(s_card_go, 0), T(M_VIEW_AIR));

    char buf[96];
    if (rid_has_position(a)) {
        char height[24];
        char speed[24];
        double h = a->odid.Location.Height;
        double v = a->odid.Location.SpeedHorizontal;
        if (isfinite(h) && h > INV_ALT && h <= MAX_ALT) {
            snprintf(height, sizeof height, "%.0f m", h);
        } else {
            snprintf(height, sizeof height, "— m");
        }
        if (isfinite(v) && v >= MIN_SPEED_H && v <= MAX_SPEED_H) {
            snprintf(speed, sizeof speed, "%.1f m/s", v);
        } else {
            snprintf(speed, sizeof speed, "— m/s");
        }
        snprintf(buf, sizeof buf, "%s · %s", height, speed);
        if (os_i18n_lang() != OS_LANG_EN) {
            for (char *p = buf; *p; p++) {
                if (*p == '.') {
                    *p = ',';
                }
            }
        }
    } else {
        snprintf(buf, sizeof buf, "%s", odid_tech_name((odid_tech_t)a->tech));
    }
    lv_label_set_text(s_card_sub, buf);

    snprintf(buf, sizeof buf, T(M_TRACK_FMT), (int)a->track_len);
    lv_label_set_text(s_card_trk, buf);

    snprintf(buf, sizeof buf, "%s · %d dBm", T(M_DECLARED_HEIGHT), a->rssi);
    lv_label_set_text(s_card_rssi, buf);
    lv_obj_set_hidden(s_card_rssi, false);
}

/* Mesh nodes. The same projection as the tiles and the aircraft, because a
 * second implementation of it would be a second thing to get wrong — and the
 * one that drifted would be the one nobody was looking at.
 *
 * A node with no position is not drawn AT ALL rather than drawn at (0,0): null
 * island is a real place, and a cluster of nodes in the Gulf of Guinea is a
 * bug that looks like data. mesh_node_t.has_pos is what says which. */
static void draw_mesh(lv_event_t *ev)
{
    /* The camera of the picture on screen, which a background frame can
     * leave a step behind the one being composed. */
    const maps_view_t *view = &s_presented;
    if (!s_show_mesh) {
        s_nhit_n = 0;
        return;
    }

    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    /* Rebuilt every frame, like the aircraft's: a node that moved or went away
     * must not leave a tappable ghost behind. Cleared before the early return
     * so an emptied list clears the targets too. */
    s_nhit_n = 0;

    const int n = mesh_nodedb_count();
    if (n == 0) {
        return;
    }

    const double ppt = view->edge;
    const double cx = lon_to_tilex(view->lon, view->zoom);
    const double cy = lat_to_tiley(view->lat, view->zoom);
    const int32_t vw = lv_area_get_width(&a);
    const int32_t vh = lv_area_get_height(&a);

    for (int i = 0; i < n; i++) {
        const mesh_node_t *nd = mesh_nodedb_at(i);
        if (nd == NULL || !nd->has_pos) {
            continue;
        }

        const double lat = nd->lat / 1e7;
        const double lon = nd->lon / 1e7;
        const double mx = (lon_to_tilex(lon, view->zoom) - cx) * ppt + vw / 2.0;
        const double my = (lat_to_tiley(lat, view->zoom) - cy) * ppt + vh / 2.0;
        /* Off screen after a pan: skipped, not clamped to the edge, which would
         * claim the node is somewhere it is not. Same rule as the aircraft. */
        if (mx < -40 || my < -40 || mx > vw + 40 || my > vh + 40) {
            continue;
        }

        const int32_t px = a.x1 + (int32_t)lround(mx);
        const int32_t py = a.y1 + (int32_t)lround(my);
        int32_t r;
        if (view->zoom <= 3) {
            r = 3;
        } else if (view->zoom <= 7) {
            r = 5;
        } else {
            r = 7;
        }

        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        /* Green circles, against the aircraft silhouettes: different shape
         * as well as different colour, so the two layers stay apart for anybody
         * who cannot rely on the colour. A favourite gets the amber it has in
         * the node list. */
        d.bg_color = lv_color_hex(nd->favourite ? 0xd29922 : 0x2f9e44);
        d.bg_opa = LV_OPA_COVER;
        d.radius = LV_RADIUS_CIRCLE;
        d.border_color = lv_color_hex(0x0d1117);
        d.border_width = 2;
        d.border_opa = LV_OPA_COVER;
        const lv_area_t dot = {px - r, py - r, px + r, py + r};
        lv_draw_rect(layer, &d, &dot);

        if (nd->num == s_focus_node) {
            d.bg_opa = LV_OPA_TRANSP;
            d.border_color = lv_color_white();
            d.border_width = 3;
            lv_area_t halo = {px - r - 8, py - r - 8, px + r + 8, py + r + 8};
            lv_draw_rect(layer, &d, &halo);
            char name[MESH_LONG_NAME_MAX + 8];
            lv_draw_label_dsc_t label;
            lv_draw_label_dsc_init(&label);
            label.font = &aether_font_20;
            label.color = lv_color_white();
            label.text = mesh_nodedb_name(nd, name, sizeof name);
            label.text_local = 1; /* LVGL draw tasks must own this stack text. */
            lv_point_t size;
            lv_text_get_size(&size, label.text, label.font, 0, 0, vw - 24, LV_TEXT_FLAG_NONE);
            int32_t left = px + 18;
            if (left + size.x + 8 > a.x2 - 4) {
                left = px - 18 - size.x - 8;
            }
            if (left < a.x1 + 4) {
                left = a.x1 + 4;
            }
            lv_area_t plate = {left, py - size.y / 2 - 4, left + 8 + size.x, py + size.y / 2 + 4};
            d.bg_opa = LV_OPA_COVER;
            d.bg_color = lv_color_hex(0x161b22);
            d.border_width = 0;
            d.radius = 4;
            lv_draw_rect(layer, &d, &plate);
            plate.x1 += 4;
            lv_draw_label(layer, &label, &plate);
        }
        if (s_nhit_n < MESH_NODES_MAX) {
            s_nhit[s_nhit_n].x = px;
            s_nhit[s_nhit_n].y = py;
            s_nhit[s_nhit_n].num = nd->num;
            s_nhit_n++;
        }
    }
}

/* WAYPOINTS. A teardrop pin whose TIP stands on the coordinate -- a pin drawn
 * centred on its point would sit half a pin-height off the place it names --
 * with the glyph in a white disc at its head. Purple, so it reads apart from the
 * green node dots and red aircraft for anybody who cannot rely on shape alone.
 *
 * Only ACTIVE waypoints are drawn: an expired one is not on the map, whether or
 * not the store has pruned it yet. Rebuilt every frame, like the other layers'
 * hit lists, so a retracted pin leaves no tappable ghost. */
#define WP_HEAD_R 20
#define WP_TIP    34            /* head centre is this far above the tip */
#define WP_PURPLE 0x8957e5

static void draw_pin(lv_layer_t *layer, const lv_area_t *a, int32_t vw, int32_t px, int32_t py,
    const mesh_wp_t *w, bool selected)
{
    const int32_t hy = py - WP_TIP;

    if (selected) {
        lv_draw_rect_dsc_t halo;
        lv_draw_rect_dsc_init(&halo);
        halo.bg_opa = LV_OPA_TRANSP;
        halo.radius = LV_RADIUS_CIRCLE;
        halo.border_color = lv_color_white();
        halo.border_width = 3;
        halo.border_opa = LV_OPA_COVER;
        const lv_area_t ring = {
            px - WP_HEAD_R - 10, hy - WP_HEAD_R - 10, px + WP_HEAD_R + 10, hy + WP_HEAD_R + 10};
        lv_draw_rect(layer, &halo, &ring);
    }

    /* The tip: a white triangle a little larger than the purple one, so the
     * outline that the head has runs on down to the point. */
    lv_draw_triangle_dsc_t tri;
    lv_draw_triangle_dsc_init(&tri);
    tri.color = lv_color_white();
    tri.opa = LV_OPA_COVER;
    tri.p[0].x = px - 17;
    tri.p[0].y = hy + 8;
    tri.p[1].x = px + 17;
    tri.p[1].y = hy + 8;
    tri.p[2].x = px;
    tri.p[2].y = py + 3;
    lv_draw_triangle(layer, &tri);
    tri.color = lv_color_hex(WP_PURPLE);
    tri.p[0].x = px - 14;
    tri.p[1].x = px + 14;
    tri.p[2].y = py - 1;
    lv_draw_triangle(layer, &tri);

    lv_draw_rect_dsc_t head;
    lv_draw_rect_dsc_init(&head);
    head.bg_color = lv_color_hex(WP_PURPLE);
    head.bg_opa = LV_OPA_COVER;
    head.radius = LV_RADIUS_CIRCLE;
    head.border_color = lv_color_white();
    head.border_width = 3;
    head.border_opa = LV_OPA_COVER;
    const lv_area_t hd = {px - WP_HEAD_R, hy - WP_HEAD_R, px + WP_HEAD_R, hy + WP_HEAD_R};
    lv_draw_rect(layer, &head, &hd);
    head.bg_color = lv_color_white();
    head.border_width = 0;
    const lv_area_t disc = {px - 15, hy - 15, px + 15, hy + 15};
    lv_draw_rect(layer, &head, &disc);

    const lv_image_dsc_t *img = emoji_image(wp_glyph(w->icon), true);
    if (img) {
        lv_draw_image_dsc_t id;
        lv_draw_image_dsc_init(&id);
        id.src = img;
        const lv_area_t at = {px - 14, hy - 14, px + 13, hy + 13};
        lv_draw_image(layer, &id, &at);
    }

    /* Names only when there is room for them, or for the chosen one. At the
     * world view sixty-four plates are a wall of text. */
    if ((selected || s_presented.zoom >= 12) && px > a->x1 && px < a->x2) {
        lv_draw_label_dsc_t label;
        lv_draw_label_dsc_init(&label);
        label.font = &aether_font_20;
        label.color = lv_color_white();
        label.text = w->name;
        label.text_local = 1;
        lv_point_t size;
        lv_text_get_size(&size, label.text, label.font, 0, 0, vw - 24, LV_TEXT_FLAG_NONE);
        int32_t left = px + WP_HEAD_R + 8;
        if (left + size.x + 8 > a->x2 - 4) {
            left = px - WP_HEAD_R - 8 - size.x - 8;
        }
        if (left < a->x1 + 4) {
            left = a->x1 + 4;
        }
        lv_area_t plate = {left, hy - size.y / 2 - 4, left + 8 + size.x, hy + size.y / 2 + 4};
        lv_draw_rect_dsc_t pl;
        lv_draw_rect_dsc_init(&pl);
        pl.bg_color = lv_color_hex(0x161b22);
        pl.bg_opa = LV_OPA_90;
        pl.radius = 4;
        lv_draw_rect(layer, &pl, &plate);
        plate.x1 += 4;
        lv_draw_label(layer, &label, &plate);
    }
}

#include "maps_geofence.inc"

/* The waypoint layer's projection: where map coordinates land on the canvas. */
typedef struct {
    const maps_view_t *view;
    lv_area_t a;
    double ppt;
    double cx;
    double cy;
    int32_t vw;
    int32_t vh;
} wp_proj_t;

/* Every active waypoint's area, then the one being drawn. */
static void wp_areas_draw(lv_layer_t *layer, const lv_area_t *area, const maps_view_t *view)
{
    const lv_area_t a = *area;
    /* Areas are clipped independently of their pin; an offscreen centre must
     * not hide a boundary passing through the visible map. */
    if (s_show_wp) {
        for (int i = mesh_wps_count() - 1; i >= 0; i--) {
            const mesh_wp_t *w = mesh_wps_at(i);
            if (s_pick.active && s_area_preview && w->id == s_area_draft.id) {
                continue;
            }
            if (mesh_wp_active(w, (uint32_t)time(NULL)) && mesh_wp_has_area(w)) {
                area_draw(layer, &a, view, w, w->id == s_focus_wp);
            }
        }
    }
    if (s_pick.active && s_area_preview) {
        mesh_wp_t preview = s_area_draft;
        const int32_t lat = (int32_t)llround(s_pick.lat * 1e7);
        const int32_t lon = (int32_t)llround(s_pick.lon * 1e7);
        if (!s_area_corner) {
            preview.lat = lat;
            preview.lon = lon;
        } else {
            const int32_t other_lat = s_area_corner == 1 ? preview.box.north : preview.box.south;
            const int32_t other_lon = s_area_corner == 1 ? preview.box.east : preview.box.west;
            preview.box = (mesh_box_t){lon < other_lon ? lon : other_lon, lat < other_lat ? lat : other_lat,
                lon > other_lon ? lon : other_lon, lat > other_lat ? lat : other_lat};
        }
        area_draw(layer, &a, view, &preview, true);
    }
}

/* The way from us to the chosen pin: a dashed line, and in `chip` how far it
 * is, centred at (*chip_x, *chip_y). */
static void wp_route_draw(lv_layer_t *layer, const wp_proj_t *pr, const mesh_wp_t *sel, const gnss_state_t *f,
    char *chip, size_t chip_size, int32_t *chip_x, int32_t *chip_y)
{
    const gnss_state_t fix = *f;
    const double ox = (lon_to_tilex(fix.lon, pr->view->zoom) - pr->cx) * pr->ppt + pr->vw / 2.0;
    const double oy = (lat_to_tiley(fix.lat, pr->view->zoom) - pr->cy) * pr->ppt + pr->vh / 2.0;
    const double sx = (lon_to_tilex(sel->lon / 1e7, pr->view->zoom) - pr->cx) * pr->ppt + pr->vw / 2.0;
    const double sy = (lat_to_tiley(sel->lat / 1e7, pr->view->zoom) - pr->cy) * pr->ppt + pr->vh / 2.0;
    lv_draw_line_dsc_t dl;
    lv_draw_line_dsc_init(&dl);
    dl.color = lv_color_hex(0x1f6feb);
    dl.width = 3;
    dl.dash_width = 10;
    dl.dash_gap = 8;
    dl.p1.x = (float)(pr->a.x1 + ox);
    dl.p1.y = (float)(pr->a.y1 + oy);
    dl.p2.x = (float)(pr->a.x1 + sx);
    dl.p2.y = (float)(pr->a.y1 + sy);
    lv_draw_line(layer, &dl);
    svc_mesh_fmt_distance(chip, chip_size,
        mesh_position_distance_m(
            (int32_t)llround(fix.lat * 1e7), (int32_t)llround(fix.lon * 1e7), sel->lat, sel->lon));
    *chip_x = pr->a.x1 + (int32_t)lround((ox + sx) / 2.0);
    *chip_y = pr->a.y1 + (int32_t)lround((oy + sy) / 2.0);
}

/* One pass of the pins: the chosen one alone (pass 1) or all the others. */
static void wp_pins_draw(lv_layer_t *layer, const wp_proj_t *pr, int n, uint32_t now, int pass)
{
    for (int i = n - 1; i >= 0; i--) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w == NULL || !mesh_wp_active(w, now)) {
            continue;
        }
        if (s_pick.active && s_area_preview && w->id == s_area_draft.id) {
            continue;
        }
        if ((w->id == s_focus_wp) != (pass == 1)) {
            continue;
        }
        const double mx = (lon_to_tilex(w->lon / 1e7, pr->view->zoom) - pr->cx) * pr->ppt + pr->vw / 2.0;
        const double my = (lat_to_tiley(w->lat / 1e7, pr->view->zoom) - pr->cy) * pr->ppt + pr->vh / 2.0;
        if (mx < -60 || my < -20 || mx > pr->vw + 60 || my > pr->vh + 90) {
            continue;
        }
        const int32_t px = pr->a.x1 + (int32_t)lround(mx);
        const int32_t py = pr->a.y1 + (int32_t)lround(my);
        draw_pin(layer, &pr->a, pr->vw, px, py, w, w->id == s_focus_wp);
        if (s_whit_n < MESH_WPS_MAX) {
            s_whit[s_whit_n].x = px;
            s_whit[s_whit_n].y = py - WP_TIP;
            s_whit[s_whit_n].id = w->id;
            s_whit_n++;
        }
    }
}

/* The distance chip, on a dark plate. */
static void wp_chip_draw(lv_layer_t *layer, char *chip, int32_t chip_x, int32_t chip_y, int32_t vw)
{
    lv_draw_label_dsc_t cl;
    lv_draw_label_dsc_init(&cl);
    cl.font = &aether_font_20;
    cl.color = lv_color_white();
    cl.text = chip;
    cl.text_local = 1;
    lv_point_t sz;
    lv_text_get_size(&sz, cl.text, cl.font, 0, 0, vw, LV_TEXT_FLAG_NONE);
    lv_area_t plate = {
        chip_x - sz.x / 2 - 8, chip_y - sz.y / 2 - 5, chip_x + sz.x / 2 + 8, chip_y + sz.y / 2 + 5};
    lv_draw_rect_dsc_t pd;
    lv_draw_rect_dsc_init(&pd);
    pd.bg_color = lv_color_hex(0x0d1117);
    pd.bg_opa = LV_OPA_90;
    pd.radius = 8;
    lv_draw_rect(layer, &pd, &plate);
    plate.x1 += 8;
    plate.y1 += 5;
    lv_draw_label(layer, &cl, &plate);
}

/* The picker's crosshair. */
static void wp_crosshair_draw(lv_layer_t *layer, const lv_area_t *area)
{
    const lv_area_t a = *area;
    /* The open centre shows the exact map feature. A dark halo keeps the
     * crosshair legible over both pale roads and dark satellite tiles. */
    const int32_t x = a.x1 + s_pick.x;
    const int32_t y = a.y1 + s_pick.y;
    for (int pass = 0; pass < 2; pass++) {
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_hex(pass ? 0xffffff : 0x0b0e12);
        line.width = pass ? 3 : 7;
        const int arms[4][4] = {{-30, 0, -12, 0}, {12, 0, 30, 0}, {0, -30, 0, -12}, {0, 12, 0, 30}};
        for (int i = 0; i < 4; i++) {
            line.p1 = (lv_point_precise_t){x + arms[i][0], y + arms[i][1]};
            line.p2 = (lv_point_precise_t){x + arms[i][2], y + arms[i][3]};
            lv_draw_line(layer, &line);
        }
    }
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center = (lv_point_t){x, y};
    arc.radius = 10;
    arc.width = 3;
    arc.color = lv_color_hex(WP_PURPLE);
    arc.start_angle = 0;
    arc.end_angle = 359;
    lv_draw_arc(layer, &arc);
}

static void wp_longpress_ring_draw(lv_layer_t *layer)
{
    /* THE LONG-PRESS RING. Not drawn for the first moments of a touch -- every
     * pan starts as a press -- and never once the finger has moved: it fills in
     * step with the timer that will act, so what is on screen is what will
     * happen. */
    if (!s_lp_armed || s_lp_fired || s_drag_px > 10) {
        return;
    }
    const uint32_t el = lv_tick_elaps(s_lp_t0);
    if (el >= LP_RING_MS) {
        int32_t sweep = (int32_t)(360u * (el - LP_RING_MS) / (LP_MS - LP_RING_MS));
        if (sweep > 359) {
            sweep = 359;
        }
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        arc.center.x = s_lp_x;
        arc.center.y = s_lp_y;
        arc.radius = 56;
        arc.width = 8;
        arc.color = lv_color_hex(WP_PURPLE);
        arc.opa = LV_OPA_40;
        arc.start_angle = 0;
        arc.end_angle = 359;
        lv_draw_arc(layer, &arc);
        arc.opa = LV_OPA_COVER;
        arc.color = lv_color_white();
        arc.start_angle = 270;
        arc.end_angle = (270 + sweep) % 360;
        if (sweep > 0) {
            lv_draw_arc(layer, &arc);
        }
    }
}

static void draw_wp(lv_event_t *ev)
{
    /* The camera of the picture on screen, which a background frame can
     * leave a step behind the one being composed. */
    const maps_view_t *view = &s_presented;
    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);
    s_whit_n = 0;

    wp_areas_draw(layer, &a, view);

    const int n = mesh_wps_count();
    if (s_show_wp && n > 0) {
        const uint32_t now = (uint32_t)time(NULL);
        const wp_proj_t pr = {view, a, view->edge, lon_to_tilex(view->lon, view->zoom),
            lat_to_tiley(view->lat, view->zoom), lv_area_get_width(&a), lv_area_get_height(&a)};
        /* The way from us to the chosen pin: a dashed line and how far it is.
         * Only for the selected one -- a web of lines to every pin is noise --
         * and only with a fix. The chip is drawn after the pins so no pin
         * covers the number. */
        int32_t chip_x = 0;
        int32_t chip_y = 0;
        char chip[24] = "";
        const mesh_wp_t *sel = s_focus_wp ? mesh_wps_find(s_focus_wp) : NULL;
        gnss_state_t fix;
        svc_gnss_state(&fix);
        if (sel && mesh_wp_active(sel, now) && fix.valid && fix.fix != GNSS_FIX_NONE) {
            wp_route_draw(layer, &pr, sel, &fix, chip, sizeof chip, &chip_x, &chip_y);
        }
        /* Two passes so the chosen pin is never under a neighbour; oldest
         * first within a pass, so the newest is on top. */
        for (int pass = 0; pass < 2; pass++) {
            wp_pins_draw(layer, &pr, n, now, pass);
        }
        if (chip[0]) {
            wp_chip_draw(layer, chip, chip_x, chip_y, pr.vw);
        }
    }

    if (s_pick.active) {
        wp_crosshair_draw(layer, &a);
    }
    wp_longpress_ring_draw(layer);
}

static void draw_air_label(
    lv_layer_t *layer, const lv_area_t *a, int32_t px, int32_t py, bool selected, const char *name)
{
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.font = &aether_font_20;
    label.color = lv_color_white();
    label.text = name;
    label.text_local = 1;
    lv_point_t size;
    lv_text_get_size(&size, name, label.font, 0, 0, lv_area_get_width(a), LV_TEXT_FLAG_NONE);
    const int32_t gap = AIR_MARK_SIZE / 2 + (selected ? 14 : 10);
    int32_t left = px + gap;
    if (left + size.x + 8 > a->x2 - 4) {
        left = px - gap - size.x - 8;
    }
    lv_draw_rect_dsc_t plate;
    lv_draw_rect_dsc_init(&plate);
    plate.bg_color = lv_color_hex(0x161b22);
    plate.bg_opa = LV_OPA_80;
    plate.radius = 4;
    if (selected) {
        plate.border_color = lv_color_white();
        plate.border_width = 2;
    }
    lv_area_t pa = {left, py - size.y / 2 - 4, left + size.x + 8, py + size.y / 2 + 4};
    lv_draw_rect(layer, &plate, &pa);
    pa.x1 += 4;
    lv_draw_label(layer, &label, &pa);
}

static void draw_adsb(const lv_area_t *a, lv_layer_t *layer)
{
    /* The camera of the picture on screen, which a background frame can
     * leave a step behind the one being composed. */
    const maps_view_t *view = &s_presented;
    const adsb_table_t *t = svc_adsb_table();
    if (!t || t->n == 0) {
        return;
    }
    const double ppt = view->edge;
    const double cx = lon_to_tilex(view->lon, view->zoom);
    const double cy = lat_to_tiley(view->lat, view->zoom);
    const int32_t vw = lv_area_get_width(a);
    const int32_t vh = lv_area_get_height(a);
    for (size_t i = 0; i < t->n; i++) {
        const adsb_aircraft_t *ac = &t->e[i];
        if (!ac->has_pos) {
            continue;
        }
        const uint32_t col = air_mark_adsb_colour(ac);
        adsb_point_t pts[ADSB_TRACK_POINTS];
        const size_t n = adsb_track_read(ac, pts, ADSB_TRACK_POINTS);
        lv_draw_line_dsc_t l;
        lv_draw_line_dsc_init(&l);
        l.color = lv_color_hex(col);
        l.width = 3;
        l.opa = LV_OPA_70;
        l.round_start = l.round_end = 1;
        for (size_t k = 1; k < n; k++) {
            l.p1.x = (float)(a->x1 + (lon_to_tilex(pts[k - 1].lon, view->zoom) - cx) * ppt + vw / 2.0);
            l.p1.y = (float)(a->y1 + (lat_to_tiley(pts[k - 1].lat, view->zoom) - cy) * ppt + vh / 2.0);
            l.p2.x = (float)(a->x1 + (lon_to_tilex(pts[k].lon, view->zoom) - cx) * ppt + vw / 2.0);
            l.p2.y = (float)(a->y1 + (lat_to_tiley(pts[k].lat, view->zoom) - cy) * ppt + vh / 2.0);
            lv_draw_line(layer, &l);
        }
        const double mx = (lon_to_tilex(ac->lon, view->zoom) - cx) * ppt + vw / 2.0;
        const double my = (lat_to_tiley(ac->lat, view->zoom) - cy) * ppt + vh / 2.0;
        if (mx < -40 || my < -40 || mx > vw + 40 || my > vh + 40) {
            continue;
        }
        const int32_t px = a->x1 + (int32_t)lround(mx);
        const int32_t py = a->y1 + (int32_t)lround(my);
        char key[16];
        snprintf(key, sizeof key, ADSB_KEY "%06lX", (unsigned long)ac->icao);
        if (s_hit_n < HIT_MAX) {
            s_hit[s_hit_n].x = px;
            s_hit[s_hit_n].y = py;
            snprintf(s_hit[s_hit_n].key, sizeof s_hit[s_hit_n].key, "%s", key);
            s_hit_n++;
        }
        const bool selected = s_focus_id[0] && !strcmp(key, s_focus_id);
        air_mark_draw(layer, px, py, view->zoom <= 5 ? 16 : AIR_MARK_SIZE, air_mark_adsb(ac->category),
            ac->has_track ? ac->track_deg : AIR_MARK_NO_TRACK, col, selected);
        if (selected || view->zoom >= 9) {
            char name[16];
            adsb_name(ac, name, sizeof name);
            draw_air_label(layer, a, px, py, selected, name);
        }
    }
}

/* 868 MHz markers use their Air traffic protocol colour. The receiver does
 * not decode FLARM positions. The table retains one fix per ADS-L/FANET target. */
static void draw_air868(const lv_area_t *a, lv_layer_t *layer)
{
    /* The camera of the picture on screen, which a background frame can
     * leave a step behind the one being composed. */
    const maps_view_t *view = &s_presented;
    svc_air_poll();
    const svc_air_table_t *t = svc_air_table();
    if (!t || t->n == 0) {
        return;
    }
    const double ppt = view->edge;
    const double cx = lon_to_tilex(view->lon, view->zoom);
    const double cy = lat_to_tiley(view->lat, view->zoom);
    const int32_t vw = lv_area_get_width(a);
    const int32_t vh = lv_area_get_height(a);
    for (size_t i = 0; i < t->n; i++) {
        const svc_air_aircraft_t *ac = &t->e[i];
        if (!ac->has_pos) {
            continue;
        }
        const double mx = (lon_to_tilex(ac->lon, view->zoom) - cx) * ppt + vw / 2.0;
        const double my = (lat_to_tiley(ac->lat, view->zoom) - cy) * ppt + vh / 2.0;
        if (mx < -40 || my < -40 || mx > vw + 40 || my > vh + 40) {
            continue;
        }
        const int32_t px = a->x1 + (int32_t)lround(mx);
        const int32_t py = a->y1 + (int32_t)lround(my);
        char key[ODID_ID_SIZE + 1];
        air_key_of(ac, key, sizeof key);
        if (s_hit_n < HIT_MAX) {
            s_hit[s_hit_n].x = px;
            s_hit[s_hit_n].y = py;
            snprintf(s_hit[s_hit_n].key, sizeof s_hit[s_hit_n].key, "%s", key);
            s_hit_n++;
        }
        const bool selected = s_focus_id[0] && !strcmp(key, s_focus_id);
        air_mark_draw(layer, px, py, view->zoom <= 5 ? 16 : AIR_MARK_SIZE, air_mark_868(ac),
            ac->has_track ? ac->track_deg : AIR_MARK_NO_TRACK, air_mark_868_colour(ac->proto), selected);
        if (selected || view->zoom >= 9) {
            char name[16];
            air_name(ac, name, sizeof name);
            draw_air_label(layer, a, px, py, selected, name);
        }
    }
}

static void draw_aircraft(lv_event_t *ev)
{
    /* The camera of the picture on screen, which a background frame can
     * leave a step behind the one being composed. */
    const maps_view_t *view = &s_presented;
    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    s_hit_n = 0;
    const rid_table_t *t = svc_scan_aircraft();
    if (!s_show_air) {
        return;
    }
    draw_adsb(&a, layer);
    draw_air868(&a, layer);
    if (t->n == 0) {
        return;
    }

    double ppt = view->edge;
    double cx = lon_to_tilex(view->lon, view->zoom);
    double cy = lat_to_tiley(view->lat, view->zoom);
    int32_t vw = lv_area_get_width(&a);
    int32_t vh = lv_area_get_height(&a);

    for (size_t i = 0; i < t->n; i++) {
        const rid_aircraft_t *ac = &t->e[i];
        if (!rid_has_position(ac)) {
            continue;
        }

        /* The track first, so the marker sits on top of its own line. */
        rid_point_t pts[RID_TRACK_POINTS];
        size_t n = rid_track_read(ac, pts, RID_TRACK_POINTS);
        if (n >= 2) {
            lv_draw_line_dsc_t l;
            lv_draw_line_dsc_init(&l);
            l.color = lv_color_hex(AIR_MARK_RID_COLOUR);
            l.width = 3;
            l.opa = LV_OPA_80;
            l.round_start = l.round_end = 1;
            for (size_t k = 1; k < n; k++) {
                double x0 = (lon_to_tilex(pts[k - 1].lon, view->zoom) - cx) * ppt + vw / 2.0;
                double y0 = (lat_to_tiley(pts[k - 1].lat, view->zoom) - cy) * ppt + vh / 2.0;
                double x1 = (lon_to_tilex(pts[k].lon, view->zoom) - cx) * ppt + vw / 2.0;
                double y1 = (lat_to_tiley(pts[k].lat, view->zoom) - cy) * ppt + vh / 2.0;
                l.p1.x = (float)(a.x1 + x0);
                l.p1.y = (float)(a.y1 + y0);
                l.p2.x = (float)(a.x1 + x1);
                l.p2.y = (float)(a.y1 + y1);
                lv_draw_line(layer, &l);
            }
        }

        double mx = (lon_to_tilex(ac->odid.Location.Longitude, view->zoom) - cx) * ppt + vw / 2.0;
        double my = (lat_to_tiley(ac->odid.Location.Latitude, view->zoom) - cy) * ppt + vh / 2.0;
        /* Off screen after a pan: skip rather than draw at the edge, which
         * would claim the aircraft is somewhere it is not. */
        if (mx < -40 || my < -40 || mx > vw + 40 || my > vh + 40) {
            continue;
        }

        int32_t px = a.x1 + (int32_t)lround(mx);
        int32_t py = a.y1 + (int32_t)lround(my);

        char key[ODID_ID_SIZE + 1];
        rid_key(ac, key, sizeof key);
        if (s_hit_n < HIT_MAX) {
            s_hit[s_hit_n].x = px;
            s_hit[s_hit_n].y = py;
            snprintf(s_hit[s_hit_n].key, sizeof s_hit[s_hit_n].key, "%s", key);
            s_hit_n++;
        }
        const bool selected = s_focus_id[0] && !strcmp(key, s_focus_id);
        air_mark_draw(layer, px, py, view->zoom <= 5 ? 16 : AIR_MARK_SIZE, air_mark_rid(ac),
            ac->odid.Location.Direction, AIR_MARK_RID_COLOUR, selected);

        /* Declared operator position and the first retained track point.
         * The latter is not necessarily a takeoff position. */
        if (ac->odid.SystemValid && view->zoom >= 6) {
            double ox = (lon_to_tilex(ac->odid.System.OperatorLongitude, view->zoom) - cx) * ppt + vw / 2.0;
            double oy = (lat_to_tiley(ac->odid.System.OperatorLatitude, view->zoom) - cy) * ppt + vh / 2.0;
            if (ox > -20 && oy > -20 && ox < vw + 20 && oy < vh + 20) {
                lv_draw_rect_dsc_t o;
                lv_draw_rect_dsc_init(&o);
                o.bg_color = lv_color_hex(0xf0b849);
                o.bg_opa = LV_OPA_COVER;
                o.radius = LV_RADIUS_CIRCLE;
                lv_area_t om = {a.x1 + (int32_t)ox - 5, a.y1 + (int32_t)oy - 5, a.x1 + (int32_t)ox + 5,
                    a.y1 + (int32_t)oy + 5};
                lv_draw_rect(layer, &o, &om);

                lv_draw_label_dsc_t ol;
                lv_draw_label_dsc_init(&ol);
                ol.text = T(M_OPERATOR);
                ol.font = &aether_font_16;
                ol.color = lv_color_hex(0xf0b849);
                lv_area_t ola = {a.x1 + (int32_t)ox + 10, a.y1 + (int32_t)oy - 10, a.x1 + (int32_t)ox + 200,
                    a.y1 + (int32_t)oy + 10};
                lv_draw_label(layer, &ol, &ola);
            }
        }
        if (n >= 2 && view->zoom >= 6) {
            double tx = (lon_to_tilex(pts[0].lon, view->zoom) - cx) * ppt + vw / 2.0;
            double ty = (lat_to_tiley(pts[0].lat, view->zoom) - cy) * ppt + vh / 2.0;
            if (tx > -20 && ty > -20 && tx < vw + 20 && ty < vh + 20) {
                lv_draw_rect_dsc_t o;
                lv_draw_rect_dsc_init(&o);
                o.bg_opa = LV_OPA_TRANSP;
                o.radius = LV_RADIUS_CIRCLE;
                o.border_color = lv_color_hex(AIR_MARK_RID_COLOUR);
                o.border_width = 2;
                o.border_opa = LV_OPA_COVER;
                lv_area_t tm = {a.x1 + (int32_t)tx - 6, a.y1 + (int32_t)ty - 6, a.x1 + (int32_t)tx + 6,
                    a.y1 + (int32_t)ty + 6};
                lv_draw_rect(layer, &o, &tm);
            }
        }

        /* Only the selected Remote ID target gets a label: UAS IDs are long. */
        if (ac->uas_id[0] && view->zoom >= 6 && selected) {
            draw_air_label(layer, &a, px, py, selected, ac->uas_id);
        }
    }
}

/* Move the CAMERA once, never the received coordinate, when a new selection
 * would be hidden by its own card. Manual panning is not continuously corrected. */
static void reveal_selection(void)
{
    if (!s_reveal_pending) {
        return;
    }
    s_reveal_pending = false;
    if (!s_card || lv_obj_is_hidden(s_card)) {
        return;
    }
    double lat = 0;
    double lon = 0;
    if (s_focus_wp) {
        const mesh_wp_t *w = mesh_wps_find(s_focus_wp);
        if (!w) {
            return;
        }
        lat = w->lat / 1e7;
        lon = w->lon / 1e7;
    } else if (s_focus_node) {
        const mesh_node_t *node = mesh_nodedb_find(s_focus_node);
        if (!node || !node->has_pos) {
            return;
        }
        lat = node->lat / 1e7;
        lon = node->lon / 1e7;
    } else if (app_focus(s_focus_id, NULL)) {
        const os_map_point_t *point = app_focus(s_focus_id, NULL);
        lat = point->lat;
        lon = point->lon;
    } else if (adsb_focus(s_focus_id)) {
        const adsb_aircraft_t *ac = adsb_focus(s_focus_id);
        if (!ac->has_pos) {
            return;
        }
        lat = ac->lat;
        lon = ac->lon;
    } else if (air_focus(s_focus_id)) {
        const svc_air_aircraft_t *ac = air_focus(s_focus_id);
        if (!ac->has_pos) {
            return;
        }
        lat = ac->lat;
        lon = ac->lon;
    } else {
        const rid_table_t *table = svc_scan_aircraft();
        bool found = false;
        for (size_t i = 0; i < table->n; i++) {
            char key[ODID_ID_SIZE + 1];
            rid_key(&table->e[i], key, sizeof key);
            if (!strcmp(key, s_focus_id) && rid_has_position(&table->e[i])) {
                lat = table->e[i].odid.Location.Latitude;
                lon = table->e[i].odid.Location.Longitude;
                found = true;
                break;
            }
        }
        if (!found) {
            return;
        }
    }
    lv_obj_update_layout(s_stage);
    lv_area_t stage;
    lv_area_t card;
    lv_obj_get_coords(s_stage, &stage);
    lv_obj_get_coords(s_card, &card);
    if (s_focus_wp) {
        const mesh_wp_t *w = mesh_wps_find(s_focus_wp);
        if (w && mesh_wp_has_area(w)) {
            area_fit(w);
            draw();
            return;
        }
    }
    double ppt = tile_screen_px();
    double cx = lon_to_tilex(s_lon, s_zoom);
    double cy = lat_to_tiley(s_lat, s_zoom);
    double x = stage.x1 + (lon_to_tilex(lon, s_zoom) - cx) * ppt + lv_area_get_width(&stage) / 2.0;
    double y = stage.y1 + (lat_to_tiley(lat, s_zoom) - cy) * ppt + lv_area_get_height(&stage) / 2.0;
    if (x < card.x1 - 40 || x > card.x2 + 40 || y < card.y1 - 40 || y > card.y2 + 40) {
        return;
    }
    double dx = 0;
    double dy = 0;
    if (lv_area_get_width(&stage) > lv_area_get_height(&stage)) {
        dx = card.x2 + 64 - x;
    } else {
        dy = card.y1 - 52 - y;
    }
    s_lon -= dx * 360.0 / ((1 << s_zoom) * ppt);
    double target_y = cy - dy / ppt;
    s_lat = atan(sinh(M_PI - 2 * M_PI * target_y / (1 << s_zoom))) * 180 / M_PI;
    s_followed = true;
    draw();
}

/* Centre the map on a point, for another app to hand over to. Applied on the
 * next create when Maps is not up, which is the normal case: the caller opens
 * Maps immediately afterwards. */
static bool s_focus_pending;
static double s_focus_lat, s_focus_lon;

void app_maps_focus(double lat, double lon, const char *uas_id)
{
    s_reveal_pending = true;
    s_focus_node = 0;
    s_focus_wp = 0;
    snprintf(s_focus_id, sizeof s_focus_id, "%s", uas_id ? uas_id : "");
    s_focus_lat = lat;
    s_focus_lon = lon;
    s_focus_pending = true;
    if (s_stage) {
        s_lat = lat;
        s_lon = lon;
        s_focus_pending = false;
        s_followed = true;
        draw();
    }
}

void app_maps_focus_adsb(uint32_t icao, double lat, double lon)
{
    char key[16];
    snprintf(key, sizeof key, ADSB_KEY "%06lX", (unsigned long)icao);
    app_maps_focus(lat, lon, key);
    s_show_air = true;
    if (s_stage) {
        draw();
    }
}

void app_maps_focus_air(uint8_t proto, uint32_t addr, double lat, double lon)
{
    char key[ODID_ID_SIZE + 1];
    snprintf(key, sizeof key, AIR_KEY "%u:%06lX", (unsigned)proto, (unsigned long)addr);
    app_maps_focus(lat, lon, key);
    s_show_air = true;
    if (s_stage) {
        draw();
    }
}

void app_maps_focus_waypoint(uint32_t id, double lat, double lon)
{
    app_maps_focus(lat, lon, NULL);
    s_focus_wp = id;
    s_show_wp = true;
    const mesh_wp_t *w = mesh_wps_find(id);
    if (w && mesh_wp_has_area(w)) {
        area_fit(w);
    }
    if (s_stage) {
        draw();
    }
}

void app_maps_focus_mesh_node(uint32_t node, double lat, double lon)
{
    app_maps_focus(lat, lon, NULL);
    s_focus_node = node;
    s_show_mesh = true;
    if (s_stage) {
        draw();
    }
}

/* Everything drawn over the map, placed for the camera of the picture on
 * screen (s_presented). A composed frame shows the camera of the moment it was
 * submitted, a frame or two behind the gesture, so markers follow the picture
 * the user sees rather than the one still being made. */
static void present_geometry(void)
{
    const maps_view_t *view = &s_presented;
    const double cx = lon_to_tilex(view->lon, view->zoom);
    const double cy = lat_to_tiley(view->lat, view->zoom);

    /* Own position marker, when the fix is on screen. */
    gnss_state_t st;
    svc_gnss_state(&st);
    if (st.valid) {
        double mx = lon_to_tilex(st.lon, view->zoom);
        double my = lat_to_tiley(st.lat, view->zoom);
        int px = (int)lround((mx - cx) * view->edge) + view->width / 2;
        int py = (int)lround((my - cy) * view->edge) + view->height / 2;
        lv_obj_set_pos(s_marker, px - 8, py - 8);
        lv_obj_set_hidden(s_marker, false);
    } else {
        lv_obj_set_hidden(s_marker, true);
    }

    /* The overlay projects with the same numbers the tiles just used, so it
     * has to be invalidated by the same function that moved them. */
    if (s_air) {
        lv_obj_invalidate(s_air);
    }
    if (s_apps) {
        lv_obj_invalidate(s_apps);
    }
    if (s_mesh) {
        lv_obj_invalidate(s_mesh);
    }
    if (s_wp) {
        lv_obj_invalidate(s_wp);
    }
    card_update();

    pick_update();

    scale_update();
}

/* Show the newest composed frame, if one has finished. The tile widgets stay
 * up until it has, so a level change never flashes an empty map. */
static void raster_poll(void)
{
    maps_raster_frame_t frame;
    if (!maps_raster_poll(&frame)) {
        return;
    }
    s_raster_waiting = false;
    if (!s_stage || !s_raster_mode || frame.view.width != lv_obj_get_width(s_stage) ||
        frame.view.height != lv_obj_get_height(s_stage)) {
        maps_pixels_unref(frame.pixels);
        maps_raster_release();
        return;
    }
    maps_pixels_t *previous = s_front;
    s_front = frame.pixels;
    s_raster_dsc = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RGB565,
            .w = frame.view.width,
            .h = frame.view.height,
            .stride = frame.view.width * 2},
        .data = maps_pixels_data(s_front),
        .data_size = (uint32_t)frame.view.width * frame.view.height * 2,
    };
    lv_image_set_src(s_raster_image, &s_raster_dsc);
    lv_obj_set_hidden(s_raster_image, false);
    for (int i = 0; i < POOL_MAX; i++) {
        lv_obj_set_hidden(s_pool[i], true);
    }
    s_presented = frame.view;
    present_geometry();
    /* LVGL has not read the old buffer since set_src invalidated the image:
     * the next refresh draws only the new one. */
    maps_pixels_unref(previous);
    maps_raster_release();
}

/* ONE DRAW A FRAME. A drag event, a pinch sample, landed tiles and the
 * second's tick each move or refill the map, and several of them can fall
 * between two refreshes: each draw() walks the covering cells, sorts the
 * card reads and prunes the download queue under its lock. They ask with
 * draw_soon() instead, and the display's REFR_START -- before LVGL lays out
 * and renders the frame -- runs the one draw() they share. The refresh
 * timer pauses itself while nothing is invalid, so asking resumes it. */
static bool s_draw_wanted;

static void draw_soon(void)
{
    if (!s_stage) {
        return;
    }
    s_draw_wanted = true;
    lv_timer_t *refresh = lv_display_get_refr_timer(lv_obj_get_display(s_stage));
    if (refresh) {
        lv_timer_resume(refresh);
    }
}

static void refresh_start_cb(lv_event_t *e)
{
    (void)e;
    if (s_draw_wanted) {
        draw();
    }
}

/* What one redraw of the map works from: the stage, the camera in tile
 * coordinates and the tile range the viewport covers. */
typedef struct {
    int vw;
    int vh;
    double cx;
    double cy;
    double half_w;
    double half_h;
    int px_per_tile;
    int tx0;
    int tx1;
    int ty0;
    int ty1;
    bool raster;
    int world;
    int first;
    /* The parent level's columns, wrapped the same way. */
    int parents;
    int parent_first;
    int parent_cols;
} frame_t;

/* A tile cell and its distance from the view's centre, in tiles squared. */
typedef struct {
    int x, y;
    double distance;
} cell_t;

/* The next level's cells under the view, nearest the centre first, as many
 * as the cache has room for (PREFETCH_EDGE). Returns how many. */
static int prefetch_cells(const frame_t *f, cell_t *ahead)
{
    int aheads = 0;
    const int n2 = 1 << (s_zoom + 1);
    const double ccx = f->cx * 2.0;
    const double ccy = f->cy * 2.0;
    const int cx0 = (int)floor(ccx - f->half_w * 2.0);
    const int cx1 = (int)floor(ccx + f->half_w * 2.0);
    const int cy0 = (int)floor(ccy - f->half_h * 2.0);
    const int cy1 = (int)floor(ccy + f->half_h * 2.0);
    const int parent_rows = f->ty1 / 2 - (f->ty0 < 0 ? 0 : f->ty0 / 2) + 1;
    int budget = CACHE_MAX - (f->tx1 - f->tx0 + 1) * (f->ty1 - f->ty0 + 1) - f->parent_cols * parent_rows -
                 PREFETCH_SLACK;
    if (budget > PREFETCH_MAX) {
        budget = PREFETCH_MAX;
    }
    for (int y = cy0 < 0 ? 0 : cy0; y <= cy1 && y < n2; y++) {
        for (int x = cx0; x <= cx1; x++) {
            const double dx = x + 0.5 - ccx;
            const double dy = y + 0.5 - ccy;
            const cell_t cell = {((x % n2) + n2) % n2, y, dx * dx + dy * dy};
            if (aheads < budget) {
                ahead[aheads++] = cell;
                continue;
            }
            int farthest = -1;
            for (int i = 0; i < aheads; i++) {
                if (farthest < 0 || ahead[i].distance > ahead[farthest].distance) {
                    farthest = i;
                }
            }
            if (farthest >= 0 && cell.distance < ahead[farthest].distance) {
                ahead[farthest] = cell;
            }
        }
    }
    for (int i = 0; i < aheads; i++) {            /* nearest f->first */
        for (int j = i + 1; j < aheads; j++) {
            if (ahead[j].distance < ahead[i].distance) {
                const cell_t t = ahead[i];
                ahead[i] = ahead[j];
                ahead[j] = t;
            }
        }
    }
    return aheads;
}

static void cache_mark_visible(const frame_t *f, const cell_t *ahead, int aheads)
{
    /* Protect every resident tile in the view before reserving jobs for its
     * missing neighbours; traversal order must not evict a visible cache hit. */
    for (int i = 0; i < CACHE_MAX; i++) {
        tile_t *tile = &s_cache[i];
        bool covered = tile->z == s_zoom && tile->y >= f->ty0 && tile->y <= f->ty1 &&
                       ((tile->x - f->first + f->world) % f->world) < f->tx1 - f->tx0 + 1;
        /* Retain the immediate parent for zoom-out and coarse coverage. */
        bool parent = s_zoom > 0 && tile->z == s_zoom - 1 && tile->y >= (f->ty0 < 0 ? 0 : f->ty0 / 2) &&
                      tile->y <= f->ty1 / 2 &&
                      ((tile->x - f->parent_first + f->parents) % f->parents) < f->parent_cols;
        bool next = false;
        for (int a = 0; a < aheads && !next; a++) {
            next = tile->z == s_zoom + 1 && tile->x == ahead[a].x && tile->y == ahead[a].y;
        }
        tile->visible = covered || parent || next;
        if (tile->pending && !tile->visible) {
            image_decode_cancel(tile->request);
            memset(tile, 0, sizeof *tile);
        }
    }
}

/* Under any tile not yet decoded, its parent at twice the size. A level
 * reached by a pinch therefore shows the level it came from, scaled, until
 * the sharper tiles land -- never an empty square. Drawn first, so the
 * children cover it as they arrive. True when a parent did not fit. */
static bool parents_underlay(const frame_t *f, maps_raster_scene_t *scene)
{
    bool dropped = false;
    const int n = 1 << (s_zoom - 1);
    for (int y = f->ty0 < 0 ? 0 : f->ty0 / 2; y <= f->ty1 / 2 && y < n; y++) {
        for (int x = (int)floor(f->tx0 / 2.0); x <= (int)floor(f->tx1 / 2.0); x++) {
            const int wrapped = ((x % n) + n) % n;
            tile_t *p = cache_find(s_zoom - 1, wrapped, y);
            if (!p) {
                continue;
            }
            if (scene->count >= MAPS_RASTER_TILES) {
                dropped = true;
                continue;
            }
            bool covered = true;
            for (int dy = 0; dy < 2 && covered; dy++) {
                for (int dx = 0; dx < 2 && covered; dx++) {
                    covered = cache_find(s_zoom, wrapped * 2 + dx, y * 2 + dy) != NULL;
                }
            }
            if (covered) {
                continue;
            }
            scene->tiles[scene->count++] =
                (maps_raster_tile_t){p->shared, (int)lround((x * 2 - f->cx) * f->px_per_tile) + f->vw / 2,
                    (int)lround((y * 2 - f->cy) * f->px_per_tile) + f->vh / 2, f->px_per_tile * 2};
        }
    }
    return dropped;
}

/* The grid walk's running state. */
typedef struct {
    /* Every grid cell is drawn, by its tile or by its parent underneath: the
     * compositor can skip the backdrop. */
    bool opaque;
    int outside;
    int loads;
    int slot;
    int missing;
    cell_t load[POOL_MAX];
} grid_t;

/* A 1:1 tile, as an LVGL image at (px, py). */
static void tile_place(const frame_t *f, lv_obj_t *img, const tile_t *t, int px, int py)
{
    lv_image_dsc_t *dsc = &s_dsc[t - s_cache];
    bool changed = dsc->data != t->pixels;
    if (changed) {
        *dsc = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC,
                                    .cf = LV_COLOR_FORMAT_RGB565,
                                    .w = TILE_PX,
                                    .h = TILE_PX,
                                    .stride = TILE_PX * 2},
            .data = t->pixels,
            .data_size = t->len};
    }
    if (changed || lv_image_get_src(img) != dsc) {
        lv_image_set_src(img, dsc);
    }
    /* LVGL scales an image around its pivot, and the default pivot is
     * the CENTRE -- so a tile blown up to fill the screen was drawn
     * 142 px up and left of where this code placed it, while the
     * position marker used the arithmetic. Pin the pivot to the corner
     * so "position" means the same thing for both. */
    lv_image_set_pivot(img, 0, 0);
    /* 256 in LVGL's fixed-point scale means 1:1. A scaled tile's
     * outermost pixels are blended against what is under them, so
     * scaled tiles overlap by one pixel: edge to edge, the seams
     * showed the backdrop as a dark grid. */
    const int drawn = f->px_per_tile == TILE_PX ? TILE_PX : f->px_per_tile + 2;
    lv_image_set_scale(img, (uint32_t)(256 * drawn / TILE_PX));
    lv_obj_set_pos(img, px, py);
    lv_obj_set_hidden(img, false);
}

/* One cell of the grid: its tile placed, queued for the compositor, or
 * noted as missing. */
static void grid_cell(const frame_t *f, maps_raster_scene_t *scene, grid_t *gr, int tx_i, int ty)
{
    int tx = tx_i;
    int n = 1 << s_zoom;
    if (ty < 0 || ty >= n) {
        gr->opaque = false;
        gr->outside++;
        return;
    }
    tx = ((tx % n) + n) % n;                 /* wrap around the globe */

    /* Where this tile's top-left lands on screen. Position uses the
     * UNWRAPPED index and the lookup uses the wrapped one: they differ
     * only either side of the antimeridian, and using the wrapped index
     * for both put those tiles a whole world away from where they
     * belong. */
    int px = (int)lround((tx_i - f->cx) * f->px_per_tile) + f->vw / 2;
    int py = (int)lround((ty - f->cy) * f->px_per_tile) + f->vh / 2;

    /* One widget per grid cell, including a cell still loading. An
     * arriving tile must not move every later tile to another widget. */
    lv_obj_t *img = s_pool[gr->slot++];
    tile_t *t = cache_find(s_zoom, tx, ty);
    if (!t) {
        lv_obj_set_hidden(img, true);
        gr->missing++;
        if (s_zoom == 0 || !cache_find(s_zoom - 1, tx / 2, ty / 2)) {
            gr->opaque = false;
        }
        double dx = tx_i + 0.5 - f->cx;
        double dy = ty + 0.5 - f->cy;
        gr->load[gr->loads].x = tx;
        gr->load[gr->loads].y = ty;
        gr->load[gr->loads++].distance = dx * dx + dy * dy;
        return;
    }

    /* Descriptor identity follows the cached tile, not the widget.
     * A descriptor's pixel address stays fixed while its tile lives. */
    if (f->raster) {
        if (scene->count < MAPS_RASTER_TILES) {
            scene->tiles[scene->count++] = (maps_raster_tile_t){t->shared, px, py, f->px_per_tile};
        } else {
            gr->opaque = false;
        }
        return;
    }
    tile_place(f, img, t, px, py);
}

/* Asks for what the view lacks: its missing tiles nearest first, the parent
 * level, and the level a zoom in is heading for. */
static void tiles_request(const frame_t *f, grid_t *gr, const cell_t *ahead, int aheads)
{
    /* Card reads and downloads both start at the centre, so the place
     * being examined appears before the corners. Sorting <=32 cells is
     * cheap. Card reads are FIFO. */
    for (int i = 0; i < gr->loads; i++) {
        int nearest = i;
        for (int j = i + 1; j < gr->loads; j++) {
            if (gr->load[j].distance < gr->load[nearest].distance) {
                nearest = j;
            }
        }
        const cell_t cell = gr->load[nearest];
        gr->load[nearest] = gr->load[i];
        gr->load[i] = cell;
        tile_get(s_zoom, cell.x, cell.y);
    }
    /* A tile the card has said it lacks is (re)offered to the downloader on
     * every redraw: the view may have pruned it from the queue. The first
     * offer goes out from tile_ready() the moment the read fails. */
    for (int i = 0; i < gr->loads; i++) {
        if (miss_known(s_zoom, gr->load[i].x, gr->load[i].y)) {
            svc_tiles_request(s_zoom, gr->load[i].x, gr->load[i].y);
        }
    }
    svc_tiles_request_margin(s_zoom, f->tx0, f->ty0, f->tx1, f->ty1);
    /* The parent level, read from the card after every visible job and never
     * downloaded: it is what a pinch out shows at once, and what covers a
     * scaled view's holes. At 1:1 with holes the card has better work. */
    if ((f->raster || !gr->missing) && s_zoom > 0) {
        const int n = 1 << (s_zoom - 1);
        for (int y = f->ty0 < 0 ? 0 : f->ty0 / 2; y <= f->ty1 / 2 && y < n; y++) {
            for (int x = (int)floor(f->tx0 / 2.0); x <= (int)floor(f->tx1 / 2.0); x++) {
                tile_get(s_zoom - 1, ((x % n) + n) % n, y);
            }
        }
    }
    /* And the level a zoom in is heading for, behind both. */
    for (int i = 0; i < aheads; i++) {
        tile_get(s_zoom + 1, ahead[i].x, ahead[i].y);
    }
}

/* The tile hint ("fetching", "no tiles") and where it sits. */
static void hint_update(int missing)
{
    tiles_stats_t ts;
    svc_tiles_stats(&ts);
    int tile_pending = 0;
    for (int i = 0; i < CACHE_MAX; i++) {
        if (s_cache[i].pending) {
            tile_pending++;
        }
    }
    if (missing > 0 && ts.pending > 0) {
        lv_label_set_text_fmt(s_hint, "%s %d", T(M_FETCHING), ts.pending);
    } else if (missing > 0 && tile_pending == 0) {
        lv_label_set_text(s_hint, T(M_NOTILES));
    } else {
        /* Nothing missing, or tiles still being read from the card: those say
         * nothing, they are a moment away. */
        lv_label_set_text(s_hint, "");
    }
    /* Hidden rather than emptied: the plate above would otherwise sit on the
     * map as a small dark smudge with nothing in it. */
    int hint_y = s_gpschip && !lv_obj_is_hidden(s_gpschip) ? 10 + lv_obj_get_height(s_gpschip) + 12 : 24;
    if (s_pick.active && lv_obj_get_width(s_stage) > lv_obj_get_height(s_stage)) {
        hint_y = 24 + OS_ROW_MIN + OS_TOUCH_GAP;
    }
    lv_obj_align(s_hint, LV_ALIGN_TOP_LEFT, 16, hint_y);
    const char *ht = lv_label_get_text(s_hint);
    if (ht != NULL && ht[0] != '\0') {
        lv_obj_set_hidden(s_hint, false);
    } else {
        lv_obj_set_hidden(s_hint, true);
    }
    help_sync(missing > 0);
}

static void draw(void)
{
    s_draw_wanted = false;          /* whatever asked is answered */
    if (!s_stage) {
        return;
    }

    int vw = lv_obj_get_width(s_stage);
    int vh = lv_obj_get_height(s_stage);
    if (vw <= 0 || vh <= 0) {
        return;
    }

    /* z0 is the whole planet in one tile: fit it to the screen. */
    if (s_zoom == 0 && s_edge == TILE_PX) {
        s_edge = world_fit();
    }
    /* At 1:1 the tiles are LVGL images, drawn where they are. At any other
     * scale, and throughout a pinch, the background compositor scales them
     * with the PPA into one full-screen picture (maps_raster.c). */
    const bool raster = !s_raster_off && (s_edge != TILE_PX || s_pinching);
    if (raster != s_raster_mode) {
        maps_raster_reset();
        s_raster_mode = raster;
    }
    maps_raster_scene_t scene = {.view = {s_lat, s_lon, s_zoom, s_edge, vw, vh}};
    frame_t fr = {.vw = vw, .vh = vh, .raster = raster};
    frame_t *f = &fr;
    f->cx = lon_to_tilex(s_lon, s_zoom);
    f->cy = lat_to_tiley(s_lat, s_zoom);
    f->px_per_tile = tile_screen_px();

    /* The tiles that actually touch the viewport, derived from its edges.
     *
     * A symmetric guess -- cols = vw/px + 2, then dx sweeping -cols/2..+cols/2
     * -- yields cols+1 values, not cols. In portrait that asks for 25 tiles
     * from a pool of 24, and since dy is the outer loop the sweep runs out of
     * slots partway through the LAST row: a band of missing tiles along the
     * bottom edge. Computing the covering range instead means the count is what the screen
     * needs and nothing is left over to truncate. */
    f->half_w = (double)vw / 2.0 / f->px_per_tile;
    f->half_h = (double)vh / 2.0 / f->px_per_tile;
    f->tx0 = (int)floor(f->cx - f->half_w);
    f->tx1 = (int)floor(f->cx + f->half_w);
    f->ty0 = (int)floor(f->cy - f->half_h);
    f->ty1 = (int)floor(f->cy + f->half_h);

    /* Anything still queued that this view no longer covers is no longer
     * wanted. Zooming from 14 out to 5 walks through nine levels and each one
     * queues a screenful; without this the worker would go on fetching views
     * nobody is looking at, a quarter of a second apiece.
     *
     * The rectangle matters as much as the zoom, and it is why this sits down
     * here: panning never changes the level, so pruning by zoom alone would
     * leave a long drag queueing screenful after screenful of ground already
     * gone past -- all of it fetched, ahead of what the map is showing. */
    svc_tiles_retain_view(s_zoom, f->tx0, f->ty0, f->tx1, f->ty1);
    f->world = 1 << s_zoom;
    f->first = ((f->tx0 % f->world) + f->world) % f->world;
    f->parents = s_zoom > 0 ? 1 << (s_zoom - 1) : 1;
    const int parent_x0 = (int)floor(f->tx0 / 2.0);
    f->parent_first = ((parent_x0 % f->parents) + f->parents) % f->parents;
    f->parent_cols = (int)floor(f->tx1 / 2.0) - parent_x0 + 1;
    cell_t ahead[PREFETCH_MAX];
    int aheads = 0;
    if (raster && s_edge >= PREFETCH_EDGE && s_zoom < ZOOM_MAX) {
        aheads = prefetch_cells(f, ahead);
    }
    cache_mark_visible(f, ahead, aheads);

    bool parents_dropped = false;
    if (raster && s_zoom > 0) {
        parents_dropped = parents_underlay(f, &scene);
    }
    grid_t gr = {.opaque = true};
    for (int ty = f->ty0; ty <= f->ty1 && gr.slot < POOL_MAX; ty++) {
        for (int tx_i = f->tx0; tx_i <= f->tx1 && gr.slot < POOL_MAX; tx_i++) {
            grid_cell(f, &scene, &gr, tx_i, ty);
        }
    }
    tiles_request(f, &gr, ahead, aheads);
    if (raster) {
        /* Only a grid walked to its end, with no parent left out. */
        scene.opaque = gr.opaque && !parents_dropped &&
                       gr.slot == (f->tx1 - f->tx0 + 1) * (f->ty1 - f->ty0 + 1) - gr.outside;
        if (maps_raster_submit(&scene) && !s_raster_waiting) {
            s_raster_waiting = true;
            s_raster_wait_t0 = lv_tick_get();
            s_raster_wait_frames = maps_raster_frames();
        }
        raster_poll();
    } else {
        s_raster_waiting = false;
        lv_obj_set_hidden(s_raster_image, true);
        for (int i = gr.slot; i < POOL_MAX; i++) {
            lv_obj_set_hidden(s_pool[i], true);
        }
        s_presented = scene.view;
        present_geometry();
        maps_pixels_unref(s_front);
        s_front = NULL;
    }

    hint_update(gr.missing);

    reveal_selection();
}

/* --- interaction --- */

/* How far the finger travelled while down. A map's whole interaction is
 * dragging, so "was that a tap?" cannot be answered by the press alone. */
static void lp_stop(void)
{
    s_lp_armed = false;
    if (s_lp_timer) {
        lv_timer_delete(s_lp_timer);
        s_lp_timer = NULL;
    }
    if (s_wp) {
        lv_obj_invalidate(s_wp);
    }
}

/* Screen point -> coordinates: the inverse of the projection every layer uses,
 * written from the same helpers so the pin lands where the ring was. */
static void view_to_geo(const maps_view_t *view, int32_t sx, int32_t sy, double *lat, double *lon)
{
    lv_area_t st;
    lv_obj_get_coords(s_stage, &st);
    const double ppt = view->edge;
    const double n = (double)(1 << view->zoom);
    const double tx = lon_to_tilex(view->lon, view->zoom) + (sx - st.x1 - lv_area_get_width(&st) / 2.0) / ppt;
    const double ty =
        lat_to_tiley(view->lat, view->zoom) + (sy - st.y1 - lv_area_get_height(&st) / 2.0) / ppt;
    *lon = tx / n * 360.0 - 180.0;
    *lat = atan(sinh(M_PI * (1.0 - 2.0 * ty / n))) * 180.0 / M_PI;
}

/* The camera of the picture on screen, which a background frame can leave a
 * step behind the one being composed. */
static void screen_to_geo(int32_t sx, int32_t sy, double *lat, double *lon)
{
    view_to_geo(&s_presented, sx, sy, lat, lon);
}

/* And the other way: move the camera so (lat, lon) sits under screen point
 * (sx, sy) at the current zoom. What keeps the place between two pinching
 * fingers where it was as the zoom steps. */
static void place_geo_at(double lat, double lon, int32_t sx, int32_t sy)
{
    if (s_zoom == 0) {
        return;                    /* the planet does not pan */
    }
    if (lat > 85.0511) {
        lat = 85.0511;           /* Web Mercator's edge */
    }
    if (lat < -85.0511) {
        lat = -85.0511;
    }
    lv_area_t st;
    lv_obj_get_coords(s_stage, &st);
    const double ppt = tile_screen_px();
    const double n = (double)(1 << s_zoom);
    const double tx = lon_to_tilex(lon, s_zoom) - (sx - st.x1 - lv_area_get_width(&st) / 2.0) / ppt;
    const double ty = lat_to_tiley(lat, s_zoom) - (sy - st.y1 - lv_area_get_height(&st) / 2.0) / ppt;
    s_lon = tx / n * 360.0 - 180.0;
    s_lat = atan(sinh(M_PI * (1.0 - 2.0 * ty / n))) * 180.0 / M_PI;
    if (s_lon > 180.0) {
        s_lon -= 360.0;
    }
    if (s_lon < -180.0) {
        s_lon += 360.0;
    }
}

static void pick_geo(double *lat, double *lon)
{
    lv_area_t stage;
    lv_obj_get_coords(s_stage, &stage);
    screen_to_geo(stage.x1 + s_pick.x, stage.y1 + s_pick.y, lat, lon);
    *lat = fmax(-85.0511, fmin(85.0511, *lat));
    *lon = remainder(*lon, 360.0);
}

static void pick_update(void)
{
    if (!s_pick.active || !s_pick_coords) {
        return;
    }
    double lat;
    double lon;
    pick_geo(&lat, &lon);
    s_pick.lat = lat;
    s_pick.lon = lon;
    lv_label_set_text_fmt(s_pick_coords, "%.5f  %.5f", lat, lon);
}

static void pick_begin(double lat, double lon)
{
    s_pick.lat = lat;
    s_pick.lon = lon;
    s_pick.origin =
        (maps_view_t){s_lat, s_lon, s_zoom, s_edge, lv_obj_get_width(s_stage), lv_obj_get_height(s_stage)};
    s_pick.followed = s_followed;
    s_pick.node = s_focus_node;
    s_pick.wp = s_focus_wp;
    snprintf(s_pick.id, sizeof s_pick.id, "%s", s_focus_id);
    s_pick.active = true;
    s_followed = true;
    help_dismiss();
    /* The fitted world view has no pan. Enter an adjustable level before
     * moving the pressed coordinate under the crosshair. */
    if (s_zoom == 0) {
        s_zoom = 1;
        s_edge = TILE_PX;
    }
    card_forget();
    lv_obj_set_hidden(s_layers, true);
    lv_obj_set_hidden(s_pick_panel, false);
    pick_layout();
    lv_area_t stage;
    lv_obj_get_coords(s_stage, &stage);
    place_geo_at(lat, lon, stage.x1 + s_pick.x, stage.y1 + s_pick.y);
    os_haptic_tick();
    draw();
}

static void pick_finish(bool accepted)
{
    if (!s_pick.active) {
        return;
    }
    double lat;
    double lon;
    pick_geo(&lat, &lon);
    void (*done)(bool, double, double) = s_pick.done;
    s_pick.active = false;
    s_area_preview = false;
    s_pick.done = NULL;
    lv_obj_set_hidden(s_pick_panel, true);
    pick_layout();
    if (done) {
        done(accepted, lat, lon);
        return;
    }
    if (!accepted) {
        s_lat = s_pick.origin.lat;
        s_lon = s_pick.origin.lon;
        s_zoom = s_pick.origin.zoom;
        s_edge = s_pick.origin.edge;
        s_followed = s_pick.followed;
        s_focus_node = s_pick.node;
        s_focus_wp = s_pick.wp;
        snprintf(s_focus_id, sizeof s_focus_id, "%s", s_pick.id);
        draw();
        return;
    }
    s_return.valid = true;
    s_return.lat = s_lat;
    s_return.lon = s_lon;
    s_return.zoom = s_zoom;
    s_return.edge = s_edge;
    s_return.node = 0;
    s_return.wp = 0;
    s_return.id[0] = '\0';
    s_show_wp = true;
    if (s_wp_create) {
        s_wp_create(lat, lon);
    }
}

/* Is the point within a fingertip of anything already tappable? A hold on an
 * existing pin, node or aircraft is a hold on that, not a request for a new pin. */
static bool hit_near(const lv_point_t *p)
{
    area_hits(p);
    const int32_t reach = OS_TOUCH_FLOOR / 2;
    for (size_t i = 0; i < s_hit_n; i++) {
        const int32_t dx = p->x - s_hit[i].x;
        const int32_t dy = p->y - s_hit[i].y;
        if (dx * dx + dy * dy <= reach * reach) {
            return true;
        }
    }
    for (size_t i = 0; i < s_nhit_n; i++) {
        const int32_t dx = p->x - s_nhit[i].x;
        const int32_t dy = p->y - s_nhit[i].y;
        if (dx * dx + dy * dy <= reach * reach) {
            return true;
        }
    }
    for (size_t i = 0; i < s_whit_n; i++) {
        const int32_t dx = p->x - s_whit[i].x;
        const int32_t dy = p->y - s_whit[i].y;
        if (dx * dx + dy * dy <= reach * reach) {
            return true;
        }
    }
    for (size_t i = 0; i < s_phit_n; i++) {
        const int32_t dx = p->x - s_phit[i].x;
        const int32_t dy = p->y - s_phit[i].y;
        if (dx * dx + dy * dy <= reach * reach) {
            return true;
        }
    }
    return false;
}

static void lp_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_lp_armed || s_drag_px > 10) {
        lp_stop();
        return;
    }
    if (s_wp) {
        lv_obj_invalidate(s_wp);          /* the ring fills */
    }
    if (lv_tick_elaps(s_lp_t0) < LP_MS) {
        return;
    }

    lp_stop();
    s_lp_fired = true;                          /* the release that follows is not a tap */
    double lat;
    double lon;
    screen_to_geo(s_lp_x, s_lp_y, &lat, &lon);
    if (!s_wp_create || fabs(lat) > 90.0) {
        return;
    }
    pick_begin(lat, lon);
}

static void press_cb(lv_event_t *e)
{
    (void)e;
    s_drag_px = 0;
    /* One finger going down on its own is a new gesture, even if the 0-finger
     * moment between it and a pinch fell between two frame_tick samples. */
    if (os_ui_touch_points(NULL, 0) <= 1) {
        s_pinch_tail = false;
    }
    s_lp_fired = false;
    lp_stop();
    lv_indev_t *indev = lv_indev_active();
    if (!indev || !s_wp_create || s_pick.active) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    /* Not under an open sheet or the card, and not on something tappable. */
    if ((s_layers && !lv_obj_is_hidden(s_layers)) || (s_gps_scrim && !lv_obj_is_hidden(s_gps_scrim)) ||
        s_choice || card_covers(&p) || hit_near(&p)) {
        return;
    }
    s_lp_armed = true;
    s_lp_x = p.x;
    s_lp_y = p.y;
    s_lp_t0 = lv_tick_get();
    s_lp_timer = lv_timer_create(lp_tick, 50, NULL);
}

static void press_lost_cb(lv_event_t *e)
{
    (void)e;
    lp_stop();
}

/* Tapping an aircraft makes the card about that one. With several overhead the
 * card could otherwise only ever describe whichever the Remote ID list handed
 * over, which is the case where knowing whose dot is whose matters most. */
static void choice_cb(lv_event_t *e)
{
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index >= 0) {
        s_reveal_pending = true;
        s_focus_node = s_choices[index].node;
        s_focus_wp = s_choices[index].wp;
        snprintf(s_focus_id, sizeof s_focus_id, "%s", s_choices[index].id);
    }
    lv_obj_delete(s_choice);
    s_choice = NULL;
    draw();
}

static void choice_add(int index, uint32_t node, const char *key, uint32_t wp)
{
    s_choices[index].node = node;
    s_choices[index].wp = wp;
    snprintf(s_choices[index].id, sizeof s_choices[index].id, "%s", key ? key : "");
    lv_obj_t *button = lv_button_create(s_choice);
    lv_obj_set_size(button, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(button, OS_ROW_MIN, 0);
    lv_obj_add_event_cb(button, choice_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    lv_obj_t *label = lv_label_create(button);
    char name[MESH_LONG_NAME_MAX + 8];
    char text[96];
    if (wp) {
        const mesh_wp_t *w = mesh_wps_find(wp);
        char glyph[8];
        utf8_put(glyph, w ? wp_glyph(w->icon) : 0x1F4CD);
        snprintf(text, sizeof text, "%s %s", glyph, w ? w->name : "?");
    } else if (node) {
        snprintf(text, sizeof text, "%s · !%08x", mesh_nodedb_name(mesh_nodedb_find(node), name, sizeof name),
            (unsigned)node);
    } else if (key && app_focus(key, NULL)) {
        const os_map_layer_t *l = NULL;
        const os_map_point_t *p = app_focus(key, &l);
        snprintf(text, sizeof text, "%s \xC2\xB7 %s", p->name[0] ? p->name : p->id, l->name);
    } else if (key && adsb_focus(key)) {
        char nm[16];
        adsb_name(adsb_focus(key), nm, sizeof nm);
        snprintf(text, sizeof text, "%s \xC2\xB7 ADS-B", nm);
    } else if (key && air_focus(key)) {
        const svc_air_aircraft_t *ac = air_focus(key);
        char nm[16];
        air_name(ac, nm, sizeof nm);
        snprintf(text, sizeof text, "%s \xC2\xB7 %s", nm, AIR_PROTO[ac->proto]);
    } else {
        snprintf(text, sizeof text, "%s", key);
    }
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(label, text);
    lv_obj_center(label);
}

/* Squared distance from the touch to a marker. */
static int32_t touch_d2(const lv_point_t *p, int32_t x, int32_t y)
{
    const int32_t dx = p->x - x;
    const int32_t dy = p->y - y;
    return dx * dx + dy * dy;
}

/* How many markers of every layer lie within `reach` of the touch. */
static size_t touch_candidates(const lv_point_t *p, int32_t reach)
{
    size_t candidates = 0;
    for (size_t i = 0; i < s_whit_n; i++) {
        candidates += touch_d2(p, s_whit[i].x, s_whit[i].y) <= reach * reach;
    }
    for (size_t i = 0; i < s_hit_n; i++) {
        candidates += touch_d2(p, s_hit[i].x, s_hit[i].y) <= reach * reach;
    }
    for (size_t i = 0; i < s_nhit_n; i++) {
        candidates += touch_d2(p, s_nhit[i].x, s_nhit[i].y) <= reach * reach;
    }
    for (size_t i = 0; i < s_phit_n; i++) {
        candidates += touch_d2(p, s_phit[i].x, s_phit[i].y) <= reach * reach;
    }
    return candidates;
}

/* Several markers under one fingertip: a list to choose from. */
static void choice_open(const lv_point_t *p, int32_t reach)
{
    s_choice = lv_obj_create(s_stage);
    lv_obj_set_width(s_choice, LV_PCT(94));
    lv_obj_set_style_max_width(s_choice, 560, 0);
    lv_obj_set_height(s_choice, LV_PCT(80));
    lv_obj_center(s_choice);
    lv_obj_set_flex_flow(s_choice, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(s_choice, lv_color_hex(0x161b22), 0);
    lv_obj_set_style_bg_opa(s_choice, LV_OPA_COVER, 0);
    lv_obj_set_scroll_dir(s_choice, LV_DIR_VER);
    lv_obj_t *close = lv_button_create(s_choice);
    lv_obj_set_size(close, LV_PCT(100), OS_ROW_MIN);
    lv_obj_add_event_cb(close, choice_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_t *label = lv_label_create(close);
    lv_label_set_text_fmt(label, "%s  %s", T(M_CHOOSE), LV_SYMBOL_CLOSE);
    lv_obj_center(label);
    int index = 0;
    for (size_t i = 0; i < s_whit_n; i++) {
        if (touch_d2(p, s_whit[i].x, s_whit[i].y) <= reach * reach) {
            choice_add(index++, 0, NULL, s_whit[i].id);
        }
    }
    for (size_t i = 0; i < s_hit_n; i++) {
        if (touch_d2(p, s_hit[i].x, s_hit[i].y) <= reach * reach) {
            choice_add(index++, 0, s_hit[i].key, 0);
        }
    }
    for (size_t i = 0; i < s_nhit_n; i++) {
        if (touch_d2(p, s_nhit[i].x, s_nhit[i].y) <= reach * reach) {
            choice_add(index++, s_nhit[i].num, NULL, 0);
        }
    }
    int points = 0;
    for (size_t i = 0; i < s_phit_n && points < APP_CHOICES_MAX; i++) {
        if (touch_d2(p, s_phit[i].x, s_phit[i].y) <= reach * reach) {
            const os_map_layer_t *l = &s_app_layers[s_phit[i].layer];
            char key[sizeof s_focus_id];
            app_key(l, &l->points[s_phit[i].point], key, sizeof key);
            choice_add(index++, 0, key, 0);
            points++;
        }
    }
    card_hide();
    help_sync(s_help_busy);
}

/* The nearest marker of each layer: its index, and its squared distance,
 * which is reach^2 + 1 when the layer is empty. */
typedef struct {
    size_t index;
    int32_t d2;
} nearest_t;

static nearest_t nearest_aircraft(const lv_point_t *p, int32_t reach)
{
    nearest_t n = {0, reach * reach + 1};
    for (size_t i = 0; i < s_hit_n; i++) {
        const int32_t d2 = touch_d2(p, s_hit[i].x, s_hit[i].y);
        if (d2 < n.d2) {
            n = (nearest_t){i, d2};
        }
    }
    return n;
}

static nearest_t nearest_node(const lv_point_t *p, int32_t reach)
{
    nearest_t n = {0, reach * reach + 1};
    for (size_t i = 0; i < s_nhit_n; i++) {
        const int32_t d2 = touch_d2(p, s_nhit[i].x, s_nhit[i].y);
        if (d2 < n.d2) {
            n = (nearest_t){i, d2};
        }
    }
    return n;
}

static nearest_t nearest_waypoint(const lv_point_t *p, int32_t reach)
{
    nearest_t n = {0, reach * reach + 1};
    for (size_t i = 0; i < s_whit_n; i++) {
        const int32_t d2 = touch_d2(p, s_whit[i].x, s_whit[i].y);
        if (d2 < n.d2) {
            n = (nearest_t){i, d2};
        }
    }
    return n;
}

static nearest_t nearest_point(const lv_point_t *p, int32_t reach)
{
    nearest_t n = {0, reach * reach + 1};
    for (size_t i = 0; i < s_phit_n; i++) {
        const int32_t d2 = touch_d2(p, s_phit[i].x, s_phit[i].y);
        if (d2 < n.d2) {
            n = (nearest_t){i, d2};
        }
    }
    return n;
}

static void tap_cb(lv_event_t *e)
{
    (void)e;
    lp_stop();
    if (s_lp_fired) {
        s_lp_fired = false;
        return;
    }   /* the release of a long press */
    if (s_pick.active) {
        return;
    }
    if (s_drag_px > 10) {
        return;          /* that was a pan, not a tap */
    }
    lv_indev_t *indev = lv_indev_active();
    if (!indev || (s_hit_n == 0 && s_nhit_n == 0 && s_whit_n == 0 && s_phit_n == 0)) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);

    /* Nearest within a fingertip. The marker is 8-20 px across depending on
     * zoom, which is smaller than a finger, so the target is deliberately
     * larger than the dot. */
    const int32_t reach = OS_TOUCH_FLOOR / 2;
    area_hits(&p);
    if (touch_candidates(&p, reach) > 1) {
        choice_open(&p, reach);
        return;
    }
    const nearest_t best = nearest_aircraft(&p, reach);
    /* Mesh nodes compete on the same distance rather than being checked only
     * when no aircraft matched: with a node and an aircraft near each other,
     * "whichever layer I wrote first" is not what the thumb meant. */
    const nearest_t nbest = nearest_node(&p, reach);
    /* And waypoints, on the same distance. A tie goes to the pin: it is the
     * larger thing and the one drawn on top. */
    const nearest_t wbest = nearest_waypoint(&p, reach);
    const nearest_t pbest = nearest_point(&p, reach);

    if (best.d2 > reach * reach && nbest.d2 > reach * reach && wbest.d2 > reach * reach &&
        pbest.d2 > reach * reach) {
        /* Empty map: that IS how you put the card away, the way it works on
         * every other map. A pan cannot reach here -- s_drag_px stopped it
         * above -- so this is a deliberate tap on nothing. */
        if (!card_covers(&p)) {
            card_forget();
        }
        return;
    }

    if (pbest.d2 < wbest.d2 && pbest.d2 < nbest.d2 && pbest.d2 < best.d2) {
        const os_map_layer_t *l = &s_app_layers[s_phit[pbest.index].layer];
        app_key(l, &l->points[s_phit[pbest.index].point], s_focus_id, sizeof s_focus_id);
        s_focus_node = 0;
        s_focus_wp = 0;
    } else if (wbest.d2 <= nbest.d2 && wbest.d2 <= best.d2) {
        s_focus_wp = s_whit[wbest.index].id;
        s_focus_node = 0;
        s_focus_id[0] = '\0';
    } else if (nbest.d2 < best.d2) {
        s_focus_node = s_nhit[nbest.index].num;
        s_focus_id[0] = '\0';              /* one card, one subject */
        s_focus_wp = 0;
    } else {
        snprintf(s_focus_id, sizeof s_focus_id, "%s", s_hit[best.index].key);
        s_focus_node = 0;
        s_focus_wp = 0;
    }
    os_haptic_tick();
    s_reveal_pending = true;
    draw();
}

static void drag_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) {
        return;
    }
    if (s_lp_fired) {
        return;  /* finish the hold before adjusting the map */
    }
    /* Two fingers are a pinch, not a pan. Marked as a long drag so neither
     * the long-press ring nor the tap on release fires either. */
    if (s_pinch_tail || os_ui_touch_points(NULL, 0) >= 2) {
        s_drag_px = 1000;
        lp_stop();
        return;
    }
    lv_point_t v;
    lv_indev_get_vect(indev, &v);
    s_drag_px += (v.x < 0 ? -v.x : v.x) + (v.y < 0 ? -v.y : v.y);
    if (v.x == 0 && v.y == 0) {
        return;
    }
    /* A FINGER DOES NOT TELEPORT. One read to the next, a fling covers tens
     * of pixels; a third of the screen in one step is the pointer changing
     * fingers or a contact the controller misreported, and at a low zoom
     * panning by it throws the map a country away. */
    const int32_t jump = LV_MIN(lv_obj_get_width(s_stage), lv_obj_get_height(s_stage)) / 3;
    if (LV_ABS(v.x) > jump || LV_ABS(v.y) > jump) {
        ESP_LOGW(
            TAG, "drag step %d,%d px ignored (%d contacts)", (int)v.x, (int)v.y, os_ui_touch_points(NULL, 0));
        return;
    }
    if (s_drag_px > 10) {
        help_dismiss();
    }

    /* At zoom 0 the whole planet is on screen, so there is nowhere to pan to
     * and dragging only threw the view off centre. */
    if (s_zoom == 0) {
        return;
    }

    /* Screen pixels -> tile units -> degrees, at the size a tile is actually
     * drawn rather than its native 256. */
    int ppt = tile_screen_px();
    double scale = (double)(1 << s_zoom) * ppt;
    s_lon -= (double)v.x * 360.0 / scale;

    double cy = lat_to_tiley(s_lat, s_zoom) - (double)v.y / ppt;
    double n = M_PI - 2.0 * M_PI * cy / (1 << s_zoom);
    s_lat = 180.0 / M_PI * atan(0.5 * (exp(n) - exp(-n)));
    if (s_lat > 85.0511) {
        s_lat = 85.0511;       /* Web Mercator's edge */
    }
    if (s_lat < -85.0511) {
        s_lat = -85.0511;
    }

    if (s_lon > 180.0) {
        s_lon -= 360.0;
    }
    if (s_lon < -180.0) {
        s_lon += 360.0;
    }
    s_followed = true;             /* the user took over; stop re-centring */
    (void)e;
    draw_soon();
}

/* The continuous zoom level on screen: z + log2(edge / 256). */
static double zoom_level(void)
{
    return s_zoom == 0 ? 0.0 : s_zoom + log2((double)s_edge / TILE_PX);
}

/* The buttons go to the next whole level from wherever a pinch left the map,
 * so + after a partial pinch is a small step to sharp 1:1 tiles, not a jump
 * past them. */
static void zoom_cb(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    const double level = zoom_level();
    int z = delta > 0 ? (int)floor(level + 1e-6) + 1 : (int)ceil(level - 1e-6) - 1;
    if (z < ZOOM_MIN) {
        z = ZOOM_MIN;
    }
    if (s_pick.active && z == 0) {
        z = 1;
    }
    if (z > ZOOM_MAX) {
        z = ZOOM_MAX;
    }
    if (z == s_zoom && s_edge == TILE_PX) {
        return;
    }
    help_dismiss();
    double lat = 0;
    double lon = 0;
    if (s_pick.active) {
        pick_geo(&lat, &lon);
    }
    s_zoom = z;
    s_edge = TILE_PX;
    if (s_pick.active) {
        lv_area_t stage;
        lv_obj_get_coords(s_stage, &stage);
        place_geo_at(lat, lon, stage.x1 + s_pick.x, stage.y1 + s_pick.y);
    }
    /* Zoom is manual navigation even before the receiver gets its first fix. */
    s_followed = true;
    draw();
}

/* PINCH TO ZOOM, CONTINUOUSLY.
 *
 * Read from the raw contacts every frame rather than from LVGL's pinch
 * recogniser, which only reports once the fingers have moved to 150 % or 75 %
 * of where they started: the map has to follow from the first pixel. The
 * world's width on screen scales with the distance between the fingers, and
 * the place under their midpoint stays under it, as on a phone. maps_zoom.h
 * picks the tile level and edge for that width; the view is composed off the
 * LVGL task (maps_raster.c).
 *
 * A 4 px dead band before the first change keeps two resting fingers from
 * zooming or panning the map. */
#define PINCH_DEAD_PX 4

/* The waypoint help hides after eight seconds on screen. */
static void help_age(void)
{
    const uint32_t help_now = lv_tick_get();
    if (s_help_visible) {
        s_help_elapsed += help_now - s_help_tick;
    }
    s_help_tick = help_now;
    if (s_help_elapsed >= 8000 && s_wp_help) {
        s_help_visible = false;
        lv_obj_set_hidden(s_wp_help, true);
    }
}

static void tiles_landed_poll(void)
{
    /* TILES THAT LANDED are no longer absent: forget just their misses, and
     * the next redraw reads only them from the card. Watched every frame, so
     * each tile appears as it arrives. */
    /* Downloads the service decoded for us go straight into the cache. */
    {
        tiles_key_t key;
        uint8_t *pixels;
        size_t bytes;
        while (svc_tiles_take_decoded(&key, &pixels, &bytes)) {
            tile_adopt(&key, pixels, bytes);
        }
    }
    tiles_key_t landed[8];
    int n_landed;
    while ((n_landed = svc_tiles_landed(&s_landed_cursor, landed, 8)) != 0) {
        if (n_landed < 0) {
            miss_forget_all();
        }
        for (int i = 0; i < n_landed; i++) {
            miss_forget(landed[i].z, landed[i].x, landed[i].y);
        }
        tile_refresh_soon();
    }
}

/* A compositor that stalls hands the map to tile widgets until it recovers. */
static void raster_watchdog(void)
{
    if (s_raster_waiting && lv_tick_elaps(s_raster_wait_t0) > RASTER_STALL_MS) {
        char why[256];
        maps_raster_describe(why, sizeof why);
        ESP_LOGE(TAG, "compositor stalled %u ms: %s; drawing with tile widgets",
            (unsigned)lv_tick_elaps(s_raster_wait_t0), why);
        s_raster_waiting = false;
        s_raster_off = true;
        draw();
    } else if (s_raster_off && maps_raster_frames() != s_raster_wait_frames) {
        ESP_LOGW(TAG, "compositor finished a frame again; scaled views use it");
        s_raster_off = false;
        draw();
    }
}

static bool pinch_blocked(const lv_point_t *f)
{
    /* Contacts on sheets or controls belong to those controls. */
    if ((s_layers && !lv_obj_is_hidden(s_layers)) || (s_gps_scrim && !lv_obj_is_hidden(s_gps_scrim)) ||
        s_choice) {
        return true;
    }
    if (s_pick.active) {
        lv_area_t panel;
        lv_obj_get_coords(s_pick_panel, &panel);
        for (int i = 0; i < 2; i++) {
            if (f[i].x >= panel.x1 && f[i].x <= panel.x2 && f[i].y >= panel.y1 && f[i].y <= panel.y2) {
                return true;
            }
        }
    }
    return false;
}

static void pinch_restart_on_leap(int mx, int my, double distance)
{
    /* A midpoint that leaps between two frames is a contact that changed
     * fingers, not a hand that moved: start the pinch again from here rather
     * than carry the map along with the leap. */
    if (s_pinching) {
        const int jump = LV_MIN(lv_obj_get_width(s_stage), lv_obj_get_height(s_stage)) / 3;
        if (abs(mx - s_pinch_last_x) > jump || abs(my - s_pinch_last_y) > jump ||
            fabs(distance - s_pinch_last_distance) > jump) {
            ESP_LOGW(TAG, "pinch contacts leapt (%d,%d)->(%d,%d), %.0f->%.0f px; restarting", s_pinch_last_x,
                s_pinch_last_y, mx, my, s_pinch_last_distance, distance);
            /* From the camera being composed, which the presented picture
             * has not caught up with mid-pinch. */
            s_pinch_distance = distance;
            s_pinch_x = mx;
            s_pinch_y = my;
            s_pinch_world = ldexp((double)s_edge, s_zoom);
            const maps_view_t now = {s_lat, s_lon, s_zoom, s_edge, 0, 0};
            view_to_geo(&now, mx, my, &s_pinch_lat, &s_pinch_lon);
        }
    }
}

/* Zooms and moves the map so the pinched place stays under the fingers. */
static void pinch_apply(int mx, int my, double distance)
{
    const int previous_z = s_zoom;
    const int previous_edge = s_edge;
    const double previous_lat = s_lat;
    const double previous_lon = s_lon;
    int z = s_zoom;
    int edge = s_edge;
    maps_zoom_resolve(s_pinch_world * distance / s_pinch_distance, world_fit(), &z, &edge);
    if (s_pick.active && z == 0) {
        z = 1;
        edge = TILE_PX;
    }
    s_zoom = z;
    s_edge = edge;
    place_geo_at(s_pinch_lat, s_pinch_lon, mx, my);
    if (edge != previous_edge || z != previous_z || fabs(previous_lat - s_lat) > 1e-10 ||
        fabs(previous_lon - s_lon) > 1e-10) {
        s_followed = true;          /* the user took over; stop re-centring */
        draw_soon();
    }
}

static void frame_tick(lv_timer_t *timer)
{
    (void)timer;
    help_age();
    raster_poll();
    tiles_landed_poll();
    raster_watchdog();
    lv_point_t f[2];
    const int n = os_ui_touch_points(f, 2);
    if (n < 2) {
        if (s_pinching) {
            s_pinching = false;
            /* A pinch that ended at exactly 1:1 goes back to tile widgets. */
            draw_soon();
        }
        /* Until every finger lifts, the one left is not a pan. */
        if (n == 0) {
            s_pinch_tail = false;
        }
        return;
    }
    /* Any moment with two contacts makes the rest of the gesture a pinch's
     * tail, whether or not it zooms: the finger left after it is not a pan. */
    s_pinch_tail = true;
    if (pinch_blocked(f)) {
        return;
    }
    const int mx = (f[0].x + f[1].x) / 2;
    const int my = (f[0].y + f[1].y) / 2;
    const double distance = hypot(f[1].x - f[0].x, f[1].y - f[0].y);
    if (distance < 8) {
        return;
    }
    s_drag_px = 1000;               /* neither a tap nor a long press */
    lp_stop();
    pinch_restart_on_leap(mx, my, distance);
    s_pinch_last_x = mx;
    s_pinch_last_y = my;
    s_pinch_last_distance = distance;
    if (!s_pinching) {
        s_pinching = true;
        s_pinch_changed = false;
        s_pinch_distance = distance;
        s_pinch_x = mx;
        s_pinch_y = my;
        s_pinch_world = ldexp((double)s_presented.edge, s_presented.zoom);
        screen_to_geo(mx, my, &s_pinch_lat, &s_pinch_lon);
    }
    if (!s_pinch_changed && fabs(distance - s_pinch_distance) < PINCH_DEAD_PX &&
        abs(mx - s_pinch_x) < PINCH_DEAD_PX && abs(my - s_pinch_y) < PINCH_DEAD_PX) {
        return;
    }
    s_pinch_changed = true;
    help_dismiss();

    pinch_apply(mx, my, distance);
}

static void gps_sheet_show(bool on)
{
    if (!s_gps_scrim) {
        return;
    }
    if (on) {
        lv_obj_set_hidden(s_gps_scrim, false);
        lv_obj_move_foreground(s_gps_scrim);
    } else {
        lv_obj_set_hidden(s_gps_scrim, true);
    }
    help_sync(s_help_busy);
}

static void gps_on_cb(lv_event_t *e)
{
    (void)e;
    /* THE APP ASKS; THE SERVICE DECIDES WHAT THAT COSTS. This is the one place
     * a map is allowed to touch a receiver, and only because a person just
     * tapped a button that says so in words. Compare the aircraft layers,
     * which switch a DRAWING on and never a radio. */
    svc_gnss_set_enabled(true);
    gps_sheet_show(false);
}

static void gps_dismiss_cb(lv_event_t *e)
{
    (void)e;
    gps_sheet_show(false);
}

/* Built once, hidden, and shown when somebody asks for the one thing the map
 * cannot do. Two buttons and no third option: turning it on is the answer, and
 * "not now" leaves the chip in the corner rather than hiding the offer. */
static void build_gps_sheet(void)
{
    s_gps_scrim = lv_obj_create(s_stage);
    lv_obj_remove_style_all(s_gps_scrim);
    lv_obj_set_size(s_gps_scrim, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_gps_scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_gps_scrim, LV_OPA_60, 0);
    lv_obj_set_clickable(s_gps_scrim, true);
    lv_obj_set_gesture_bubble(s_gps_scrim, false);
    lv_obj_set_hidden(s_gps_scrim, true);
    s_gpssheet = lv_obj_create(s_gps_scrim);
    lv_obj_set_width(s_gpssheet, LV_PCT(94));
    lv_obj_set_style_max_width(s_gpssheet, 560, 0);
    lv_obj_set_style_max_height(s_gpssheet, LV_PCT(94), 0);
    lv_obj_set_scroll_dir(s_gpssheet, LV_DIR_VER);
    lv_obj_set_height(s_gpssheet, LV_SIZE_CONTENT);
    lv_obj_center(s_gpssheet);
    lv_obj_set_style_bg_color(s_gpssheet, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_gpssheet, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_gpssheet, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_gpssheet, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_gpssheet, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_gpssheet, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(s_gpssheet, true);

    lv_obj_t *h = lv_label_create(s_gpssheet);
    lv_label_set_text(h, T(M_GPS_OFF_TITLE));
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_text_color(h, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *b = lv_label_create(s_gpssheet);
    lv_label_set_text(b, T(M_GPS_OFF_BODY));
    lv_label_set_long_mode(b, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_text_color(b, lv_color_hex(0x8b949e), LV_PART_MAIN);

    lv_obj_t *go = lv_button_create(s_gpssheet);
    lv_obj_set_width(go, LV_PCT(100));
    lv_obj_set_height(go, OS_ROW_MIN);
    lv_obj_set_style_bg_color(go, lv_color_hex(0x2f9e44), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(go, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(go, gps_on_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(go));
    lv_label_set_text(lv_obj_get_child(go, 0), T(M_GPS_ON_BTN));

    lv_obj_t *no = lv_button_create(s_gpssheet);
    lv_obj_set_width(no, LV_PCT(100));
    lv_obj_set_height(no, OS_ROW_MIN);
    lv_obj_set_style_bg_color(no, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(no, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(no, gps_dismiss_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(no));
    lv_label_set_text(lv_obj_get_child(no, 0), T(M_NOT_NOW));

    /* Visibility belongs to the input-blocking scrim. */
}

static void locate_cb(lv_event_t *e)
{
    (void)e;
    /* THE BUTTON ANSWERS INSTEAD OF IGNORING YOU. With the receiver off it has
     * no coordinates and never will until somebody switches it on, so this is
     * where that offer belongs -- at the moment somebody asks for the one
     * thing the map cannot do without it. */
    if (!svc_gnss_enabled()) {
        gps_sheet_show(true);
        return;
    }
    gnss_state_t st;
    svc_gnss_state(&st);
    if (!st.valid) {
        lv_label_set_text(s_gpschip, T(M_NOFIX));
        lv_obj_set_hidden(s_gpschip, false);
        os_haptic_tick();
        return;
    }
    help_dismiss();
    s_followed = true;
    s_lat = st.lat;
    s_lon = st.lon;
    draw();
}

/* The layer sheet's counts: aircraft and nodes with a position, active waypoints. */
static void layer_counts_paint(void)
{
    /* Every aircraft with a position, whichever radio heard it: one layer. */
    unsigned air_count = 0;
    unsigned node_count = 0;
    const rid_table_t *aircraft = svc_scan_aircraft();
    for (size_t i = 0; i < aircraft->n; i++) {
        if (rid_has_position(&aircraft->e[i])) {
            air_count++;
        }
    }
    const adsb_table_t *at = svc_adsb_table();
    for (size_t i = 0; at && i < at->n; i++) {
        if (at->e[i].has_pos) {
            air_count++;
        }
    }
    app_counts_paint();
    svc_air_poll();
    const svc_air_table_t *nt = svc_air_table();
    for (size_t i = 0; nt && i < nt->n; i++) {
        if (nt->e[i].has_pos) {
            air_count++;
        }
    }
    for (int i = 0; i < mesh_nodedb_count(); i++) {
        const mesh_node_t *node = mesh_nodedb_at(i);
        if (node && node->has_pos) {
            node_count++;
        }
    }
    if (s_layer_air_count) {
        lv_label_set_text_fmt(s_layer_air_count, T(M_WITH_POSITION), air_count);
    }
    if (s_layer_mesh_count) {
        lv_label_set_text_fmt(s_layer_mesh_count, T(M_WITH_POSITION), node_count);
    }
    if (s_layer_wp_count) {
        lv_label_set_text_fmt(
            s_layer_wp_count, T(M_WP_ACTIVE), (unsigned)mesh_wps_active_count((uint32_t)time(NULL)));
    }
}

static void gps_controls_paint(const gnss_state_t *st, bool gps_on)
{
    if (s_gpschip != NULL) {
        if (gps_on && st->valid) {
            lv_obj_set_hidden(s_gpschip, true);
        } else {
            lv_label_set_text(s_gpschip, gps_on ? T(M_NOFIX) : T(M_NOGPS));
            lv_obj_set_hidden(s_gpschip, false);
        }
    }
    if (gps_on && s_gpssheet != NULL) {
        gps_sheet_show(false);
    }
    if (s_locate != NULL) {
        if (!gps_on) {
            lv_obj_set_hidden(s_locate, false);
            lv_obj_set_style_text_opa(s_locate, LV_OPA_40, LV_PART_MAIN);
        } else {
            lv_obj_set_style_text_opa(s_locate, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_hidden(s_locate, false);
            lv_obj_set_style_text_opa(s_locate, st->valid ? LV_OPA_COVER : LV_OPA_40, 0);
        }
        if (s_pick.active) {
            lv_obj_set_hidden(s_locate, true);
        }
    }
}

static void tick(lv_timer_t *t)
{
    /* Keep the aircraft moving while the map is up. The service itself is
     * started at boot; this only drives its poll, and does not turn anything
     * on. */
    svc_scan_poll(lv_tick_get());
    svc_adsb_poll(lv_tick_get());
    layer_counts_paint();

    (void)t;
    gnss_state_t st;
    svc_gnss_state(&st);
    /* Off offers enablement; on without a fix explains the wait; a valid fix
     * can recenter. The target stays in one place in every state. */
    const bool gps_on = svc_gnss_enabled();
    gps_controls_paint(&st, gps_on);
    if (st.valid && !s_followed) {      /* centre once, on the first fix */
        s_lat = st.lat;
        s_lon = st.lon;
        s_followed = true;
        pick_offline_zoom();            /* the card may cover here differently */
    }
    tiles_stats_t ts;
    svc_tiles_stats(&ts);
    wake_sync((gps_on && st.valid) || ts.pending > 0 || ts.active > 0);
    draw_soon();
}

/* --- UI --- */

/* THE MAP CONTROLS, and the arithmetic §2 asks for.
 *
 * These were 44 px drawn with a 22 px ext_click_area, and the comment that used
 * to sit here claimed the hit areas did not steal from each other because the
 * controls "are stacked with a gap". THEY DID STEAL. The stack was 52 px apart,
 * so each 88 px hit box overlapped its neighbour's by 36 px, and LVGL hit-tests
 * the topmost child first -- which is the one added LAST. The consequences were
 * not subtle:
 *
 *   * the bottom 14 px of the visible + zoomed OUT;
 *   * the bottom 14 px of the visible - opened the layers sheet;
 *   * the top 14 px of "locate me" started a tile DOWNLOAD.
 *
 * Reported as "the buttons are too small", which is what a control that does
 * its neighbour's job feels like from the outside.
 *
 * So the numbers are derived now instead of chosen. §2's standard target is 96,
 * and its rule that two targets closer than OS_TOUCH_GAP merge under a thumb is
 * what sets the spacing: hit boxes 96 tall, 16 apart, so anchors go every 112.
 * The drawing grows 44 -> 64 (OS_CHIP_H, the same chip metric the rest of the
 * OS uses for a floating control) because you aim at what you can SEE, and an
 * invisible hit area only helps once the finger is already close. */
#define MAP_BTN      OS_CHIP_H                        /* 64, drawn           */
#define MAP_BTN_EXT  ((OS_ROW_MIN - MAP_BTN) / 2)     /* 16, -> 96 target    */
#define MAP_BTN_STEP (OS_ROW_MIN + OS_TOUCH_GAP)      /* 112 between anchors */

static lv_obj_t *round_btn(lv_obj_t *parent, const char *sym, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, MAP_BTN, MAP_BTN);
    lv_obj_set_ext_click_area(b, MAP_BTN_EXT);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_90, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_center(l);
    return b;
}

static void help_dismiss(void)
{
    /* Manual navigation ends introductory help for this visit, including
     * help still waiting for tiles. Tile arrival must not interrupt a pan. */
    s_help_dismissed = true;
    s_help_visible = false;
    if (s_wp_help) {
        lv_obj_set_hidden(s_wp_help, true);
    }
}

static void help_sync(bool tiles_busy)
{
    if (!s_wp_help) {
        return;
    }
    s_help_busy = tiles_busy;
    const bool covered = s_pick.active || s_choice || (s_card && !lv_obj_is_hidden(s_card)) ||
                         (s_layers && !lv_obj_is_hidden(s_layers)) ||
                         (s_gps_scrim && !lv_obj_is_hidden(s_gps_scrim));
    s_help_visible = s_wp_create && s_show_wp && !s_help_done && !s_help_dismissed && s_help_elapsed < 8000 &&
                     !tiles_busy && !covered;
    lv_obj_set_hidden(s_wp_help, !s_help_visible);
    const int y = s_gpschip && !lv_obj_is_hidden(s_gpschip) ? 10 + lv_obj_get_height(s_gpschip) + 16 : 24;
    lv_obj_align(s_wp_help, LV_ALIGN_TOP_LEFT, 16, y);
}

static void build_wp_help(void)
{
    s_wp_help = lv_obj_create(s_stage);
    lv_obj_remove_style_all(s_wp_help);
    lv_obj_set_height(s_wp_help, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_wp_help, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_color(s_wp_help, lv_color_hex(0x161b22), 0);
    lv_obj_set_style_bg_opa(s_wp_help, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_wp_help, 16, 0);
    lv_obj_set_style_pad_all(s_wp_help, 20, 0);
    lv_obj_set_style_pad_column(s_wp_help, 16, 0);
    lv_obj_set_clickable(s_wp_help, false);
    lv_obj_set_scrollable(s_wp_help, false);
    lv_obj_t *pin = lv_label_create(s_wp_help);
    lv_obj_set_style_text_font(pin, &aether_icons_28, 0);
    lv_obj_set_style_text_color(pin, lv_color_hex(0xbf8aff), 0);
    lv_label_set_text(pin, AETHER_SYM_PIN);
    lv_obj_t *copy = lv_obj_create(s_wp_help);
    lv_obj_remove_style_all(copy);
    lv_obj_set_width(copy, 0);
    lv_obj_set_flex_grow(copy, 1);
    lv_obj_set_height(copy, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(copy, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(copy, 8, 0);
    lv_obj_set_clickable(copy, false);
    lv_obj_set_scrollable(copy, false);
    const int keys[] = {M_WP_ADD, M_WP_HINT};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *label = lv_label_create(copy);
        lv_obj_set_width(label, LV_PCT(100));
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_font(label, &aether_font_26, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(i ? 0xbac2ce : 0xf0f3f6), 0);
        lv_label_set_text(label, T(keys[i]));
    }
    lv_obj_set_hidden(s_wp_help, true);
}

static void pick_action_cb(lv_event_t *event)
{
    pick_finish((bool)(intptr_t)lv_event_get_user_data(event));
}

static void build_pick_panel(void)
{
    s_pick_panel = lv_obj_create(s_stage);
    lv_obj_set_height(s_pick_panel, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_pick_panel, lv_color_hex(0x161b22), 0);
    lv_obj_set_style_bg_opa(s_pick_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_pick_panel, 0, 0);
    lv_obj_set_style_radius(s_pick_panel, 16, 0);
    lv_obj_set_style_pad_all(s_pick_panel, 16, 0);
    lv_obj_set_style_pad_row(s_pick_panel, 12, 0);
    lv_obj_set_flex_flow(s_pick_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(s_pick_panel, false);
    const int keys[] = {M_WP_ADD, M_WP_ADJUST};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *label = lv_label_create(s_pick_panel);
        if (!i) {
            s_pick_title = label;
        }
        lv_obj_set_width(label, LV_PCT(100));
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_font(label, i ? &aether_font_26 : &aether_font_32, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(i ? 0xbac2ce : 0xf0f3f6), 0);
        lv_label_set_text(label, T(keys[i]));
    }
    s_pick_coords = lv_label_create(s_pick_panel);
    lv_obj_set_width(s_pick_coords, LV_PCT(100));
    lv_obj_set_style_text_font(s_pick_coords, &aether_font_20, 0);
    lv_obj_set_style_text_color(s_pick_coords, lv_color_hex(0xbac2ce), 0);
    lv_label_set_text(s_pick_coords, "");
    lv_obj_t *buttons = lv_obj_create(s_pick_panel);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_size(buttons, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(buttons, OS_TOUCH_GAP, 0);
    lv_obj_set_clickable(buttons, false);
    lv_obj_set_scrollable(buttons, false);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *button = lv_button_create(buttons);
        lv_obj_set_size(button, 0, OS_ROW_MIN);
        lv_obj_set_flex_grow(button, 1);
        lv_obj_set_style_bg_color(button, lv_color_hex(i ? WP_PURPLE : 0x30363d), 0);
        lv_obj_set_style_shadow_width(button, 0, 0);
        lv_obj_set_style_pad_all(button, 8, 0);
        lv_obj_add_event_cb(button, pick_action_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *label = lv_label_create(button);
        lv_obj_set_width(label, LV_PCT(100));
        lv_obj_set_style_text_font(label, &aether_font_26, 0);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
        lv_label_set_text(label, T(i ? M_WP_USE : M_WP_CANCEL));
        lv_obj_center(label);
    }
    lv_obj_set_hidden(s_pick_panel, true);
}

static void pick_layout(void)
{
    map_layout(NULL);
}

/* --- the layers sheet --- */

static void layer_switch_set(lv_event_t *e, bool on)
{
    lv_obj_t *sw = lv_obj_get_child(lv_event_get_target(e), -1);
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
    }
}

static void app_layer_toggle_cb(lv_event_t *e)
{
    const os_map_layer_t *l = &s_app_layers[(intptr_t)lv_event_get_user_data(e)];
    const bool on = !app_shown(l);
    app_show(l, on);
    layer_switch_set(e, on);
    const os_map_layer_t *of = NULL;
    if (!on && app_focus(s_focus_id, &of) && of == l) {
        card_forget();
    }
    lv_obj_invalidate(s_apps);
}

static void layer_toggle_cb(lv_event_t *e)
{
    bool *flag = (bool *)lv_event_get_user_data(e);
    *flag = !*flag;
    layer_switch_set(e, *flag);
    if (!*flag && ((flag == &s_show_mesh && s_focus_node) || (flag == &s_show_wp && s_focus_wp) ||
                      (flag == &s_show_air && s_focus_id[0] && !app_key_is(s_focus_id)))) {
        card_forget();
    }
    /* Only the drawing changes. Nothing here touches a radio or a service --
     * see the comment on s_show_air. */
    if (s_air) {
        lv_obj_invalidate(s_air);
    }
    if (s_mesh) {
        lv_obj_invalidate(s_mesh);
    }
    if (s_wp) {
        lv_obj_invalidate(s_wp);
    }
}

static void layers_cb(lv_event_t *e)
{
    (void)e;
    if (s_layers == NULL) {
        return;
    }
    if (lv_obj_is_hidden(s_layers)) {
        lv_obj_set_hidden(s_layers, false);
    } else {
        lv_obj_set_hidden(s_layers, true);
    }
    lv_obj_move_foreground(s_layers);
    card_update();
    help_sync(s_help_busy);
}

/* Returns the second line, for the caller to fill. */
static lv_obj_t *layer_row(
    lv_obj_t *parent, const char *label, uint32_t dot, bool on, lv_event_cb_t toggle, void *user, bool last)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_clickable(row, true);
    lv_obj_add_event_cb(row, toggle, LV_EVENT_CLICKED, user);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);

    lv_obj_t *d = lv_obj_create(row);
    lv_obj_set_size(d, 12, 12);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(d, lv_color_hex(dot), LV_PART_MAIN);
    lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(d, false);
    lv_obj_set_clickable(d, false);

    lv_obj_t *text = lv_obj_create(row);
    lv_obj_remove_style_all(text);
    lv_obj_set_clickable(text, false);
    lv_obj_set_scrollable(text, false);
    lv_obj_set_size(text, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(text, 6, LV_PART_MAIN);
    lv_obj_t *l = lv_label_create(text);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, label);
    lv_obj_set_style_text_font(l, &aether_font_26, 0);
    lv_obj_t *count = lv_label_create(text);
    lv_obj_set_style_text_font(count, &aether_font_20, 0);
    lv_obj_set_style_text_color(count, lv_color_hex(0xaab6c4), 0);
    lv_label_set_text_fmt(count, T(M_WITH_POSITION), 0u);

    lv_obj_t *sw = lv_switch_create(row);
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_set_clickable(sw, false);
    lv_obj_set_size(sw, 64, 36);
    if (!last) {
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x2b323b), 0);
    }
    return count;
}

static void build_layers_sheet(void)
{
    s_layers = lv_obj_create(s_stage);
    lv_obj_set_width(s_layers, 448);
    lv_obj_set_style_max_width(s_layers, LV_PCT(94), 0);
    lv_obj_set_style_max_height(s_layers, LV_PCT(80), 0);
    lv_obj_set_scroll_dir(s_layers, LV_DIR_VER);
    lv_obj_set_height(s_layers, LV_SIZE_CONTENT);
    /* map_layout positions this independently of its opening control. */
    lv_obj_center(s_layers);
    lv_obj_set_style_bg_color(s_layers, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_layers, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_layers, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_layers, lv_color_hex(0x303740), 0);
    lv_obj_set_style_radius(s_layers, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_layers, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_layers, 0, 0);
    lv_obj_set_style_pad_bottom(s_layers, 16, 0);
    lv_obj_set_style_pad_row(s_layers, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_layers, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(s_layers, true);
    lv_obj_set_hidden(s_layers, true);

    lv_obj_t *header = lv_obj_create(s_layers);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_clickable(header, false);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_border_width(header, 1, 0);
    lv_obj_set_style_border_side(header, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(header, lv_color_hex(0x2b323b), 0);
    lv_obj_t *title = lv_label_create(header);
    lv_obj_set_width(title, 0);
    lv_obj_set_flex_grow(title, 1);
    lv_obj_set_style_text_font(title, &aether_font_32, 0);
    lv_label_set_text(title, T(M_LAYERS));
    lv_obj_t *close = lv_button_create(header);
    lv_obj_set_size(close, OS_ROW_MIN, OS_ROW_MIN);
    lv_obj_set_style_bg_opa(close, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(close, 0, 0);
    lv_obj_set_style_shadow_width(close, 0, 0);
    lv_obj_set_style_text_color(close, lv_color_hex(0xaab6c4), 0);
    lv_obj_add_event_cb(close, layers_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *icon = lv_label_create(close);
    lv_obj_set_style_text_font(icon, &aether_icons_28, 0);
    lv_label_set_text(icon, AETHER_SYM_CLOSE);
    lv_obj_center(icon);
    s_layer_air_count =
        layer_row(s_layers, T(M_LYR_AIR), 0x0a84ff, s_show_air, layer_toggle_cb, &s_show_air, false);
    s_layer_mesh_count =
        layer_row(s_layers, T(M_LYR_MESH), 0x2f9e44, s_show_mesh, layer_toggle_cb, &s_show_mesh, false);
    s_layer_wp_count = layer_row(
        s_layers, T(M_LYR_WP), WP_PURPLE, s_show_wp, layer_toggle_cb, &s_show_wp, s_app_layer_n == 0);
    s_app_counts = s_app_layer_n ? lv_malloc(s_app_layer_n * sizeof(lv_obj_t *)) : NULL;
    for (size_t i = 0; s_app_counts && i < s_app_layer_n; i++) {
        const os_map_layer_t *l = &s_app_layers[i];
        s_app_counts[i] = layer_row(s_layers, l->name, l->color, app_shown(l), app_layer_toggle_cb,
            (void *)(intptr_t)i, i + 1 == s_app_layer_n);
    }
    app_counts_paint();
}

static void map_layout(lv_event_t *e)
{
    if (e) {
        s_reveal_pending = true;
    }
    if (!s_stage || !s_plus) {
        return;
    }
    bool wide = lv_obj_get_width(s_stage) > lv_obj_get_height(s_stage);
    if (s_attrib) {
        lv_obj_align(s_attrib, LV_ALIGN_BOTTOM_LEFT, wide ? OS_CORNER_INSET + 6 : 6, -4);
    }
    if (wide) {
        lv_obj_t *buttons[] = {s_locate, s_layer_btn, s_minus, s_plus};
        for (int i = 0; i < 4; i++) {
            if (buttons[i]) {
                lv_obj_align(buttons[i], LV_ALIGN_TOP_RIGHT, -16 - i * MAP_BTN_STEP, 24);
            }
        }
        lv_obj_set_width(s_card, 376);
        lv_obj_align(s_card, LV_ALIGN_BOTTOM_LEFT, 16, -s_card_off);
        lv_obj_align(s_layers, LV_ALIGN_TOP_LEFT, 16, 24);
    } else {
        lv_obj_align(s_plus, LV_ALIGN_TOP_RIGHT, -16, 24);
        lv_obj_align(s_minus, LV_ALIGN_TOP_RIGHT, -16, 24 + MAP_BTN_STEP);
        lv_obj_align(s_locate, LV_ALIGN_BOTTOM_RIGHT, -16, -(s_card_off + 32));
        lv_obj_align(s_layer_btn, LV_ALIGN_BOTTOM_LEFT, 16, -(s_card_off + 32));
        lv_obj_set_width(s_card, LV_PCT(94));
        lv_obj_align(s_card, LV_ALIGN_BOTTOM_MID, 0, -(s_card_off + OS_ROW_MIN + OS_TOUCH_GAP + 32));
        lv_obj_align(s_layers, LV_ALIGN_CENTER, 0, 0);
    }
    lv_obj_set_style_max_height(s_layers, wide ? lv_obj_get_height(s_stage) - 48 : LV_PCT(80), 0);
    lv_obj_set_style_max_height(s_card, wide ? LV_PCT(76) : LV_PCT(60), 0);
    lv_obj_set_scrollable(s_card, true);
    lv_obj_set_scroll_dir(s_card, LV_DIR_VER);
    if (s_hint) {
        lv_obj_set_width(s_hint,
            wide ? lv_obj_get_width(s_stage) - 4 * MAP_BTN_STEP - 64 : lv_obj_get_width(s_stage) - 128);
        lv_obj_align(s_hint, LV_ALIGN_TOP_LEFT, 16, 24);
    }
    if (s_wp_help) {
        lv_obj_set_width(s_wp_help, wide ? LV_MIN(480, lv_obj_get_width(s_stage) - 4 * MAP_BTN_STEP - 64)
                                         : lv_obj_get_width(s_stage) - 128);
    }
    if (!s_pick_panel) {
        return;
    }
    lv_obj_set_hidden(s_layer_btn, s_pick.active);
    lv_obj_set_hidden(s_locate, s_pick.active);
    /* Sized while hidden too, so its buttons never sit at LVGL's default width. */
    const int32_t width = lv_obj_get_width(s_stage);
    lv_obj_set_width(s_pick_panel, wide ? 360 : width - 32);
    if (s_pick.active) {
        const int32_t height = lv_obj_get_height(s_stage);
        const int32_t bottom = LV_MAX(s_card_off,
            s_scale_widget ? lv_obj_get_height(s_scale_widget) + SCALE_BOTTOM + OS_TOUCH_GAP : s_card_off);
        lv_obj_update_layout(s_pick_panel);
        lv_obj_align(
            s_pick_panel, wide ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_BOTTOM_MID, wide ? -16 : 0, -bottom);
        s_pick.x = wide ? (width - 360 - 48) / 2 : width / 2;
        s_pick.y = wide ? height / 2 : (height - bottom - lv_obj_get_height(s_pick_panel)) / 2;
        if (wide) {
            lv_obj_align(s_plus, LV_ALIGN_TOP_LEFT, 24, 24);
            lv_obj_align(s_minus, LV_ALIGN_TOP_LEFT, 24 + MAP_BTN_STEP, 24);
        }
        if (e) {
            lv_area_t stage;
            lv_obj_get_coords(s_stage, &stage);
            place_geo_at(s_pick.lat, s_pick.lon, stage.x1 + s_pick.x, stage.y1 + s_pick.y);
            draw();
        }
        lv_obj_move_foreground(s_pick_panel);
    }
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
    svc_gnss_acquire();
    svc_tiles_set_handoff(true);
    const bool fit_app = apps_open();
    const bool restoring = s_return.restoring;
    if (s_return.restoring) {
        s_lat = s_return.lat;
        s_lon = s_return.lon;
        s_zoom = s_return.zoom;
        s_edge = s_return.edge;
        s_focus_node = s_return.node;
        s_focus_wp = s_return.wp;
        snprintf(s_focus_id, sizeof s_focus_id, "%s", s_return.id);
        s_followed = true;
    }
    s_return.valid = s_return.restoring = false;

    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    if (!board_sd_mounted()) {
        message(root, T(M_NOSD));
        return;
    }
    check_tiles_present();

    /* With no cached tiles and no way to fetch any, zoom 14 is a grey void --
     * the only level we can actually draw is 0, where the tile baked into the
     * firmware is the whole planet. Start there instead of at nothing. */
    if (restoring) {
        s_zoom = s_return.zoom;
    } else {
        s_edge = TILE_PX;
        if (!s_have_tiles && !svc_tiles_online()) {
            s_zoom = 0;
        }
    }

    s_stage = lv_obj_create(root);
    lv_obj_set_size(s_stage, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_stage, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_stage, false);
    lv_obj_set_clickable(s_stage, true);
    /* Swallow gestures instead of letting them bubble to the shell. LVGL turns
     * a drag into an LV_EVENT_GESTURE and, with this flag set (it is
     * on by default), passes it up to the screen — where os_core reads a
     * downward flick as "open the shade". On a full-screen pan surface every
     * drag belongs to the map. The nav bar's back button and the status bar's
     * tap remain available. */
    lv_obj_set_gesture_bubble(s_stage, false);
    lv_obj_add_event_cb(s_stage, drag_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_stage, press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_stage, tap_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_stage, press_lost_cb, LV_EVENT_PRESS_LOST, NULL);

    os_ui_set_multitouch(true);
    lv_obj_add_event_cb(s_stage, map_layout, LV_EVENT_SIZE_CHANGED, NULL);

    for (int i = 0; i < POOL_MAX; i++) {
        s_pool[i] = lv_image_create(s_stage);
        lv_obj_set_hidden(s_pool[i], true);
    }

    s_raster_image = lv_image_create(s_stage);
    lv_obj_set_hidden(s_raster_image, true);

    s_marker = lv_obj_create(s_stage);
    lv_obj_set_size(s_marker, 16, 16);
    lv_obj_set_style_radius(s_marker, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_marker, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_marker, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_marker, 3, LV_PART_MAIN);
    lv_obj_set_scrollable(s_marker, false);
    lv_obj_set_clickable(s_marker, false);
    lv_obj_set_hidden(s_marker, true);

    /* Aircraft go above the tiles and the own-position marker, and below the
     * controls, so a zoom button is never hidden under a drone. */
    s_air = lv_obj_create(s_stage);
    lv_obj_set_size(s_air, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_air, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_air, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_air, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_air, false);
    lv_obj_set_clickable(s_air, false);
    lv_obj_add_event_cb(s_air, draw_aircraft, LV_EVENT_DRAW_MAIN, NULL);

    if (s_focus_pending) {
        s_lat = s_focus_lat;
        s_lon = s_focus_lon;
        s_focus_pending = false;
        /* And do not let the first GNSS fix drag the map away from it a second
         * later. Somebody asked to look at a particular place; "centre once on
         * the first fix" is for when nobody did. */
        s_followed = true;
    }
    /* Now that the place is known. Coming back from a card keeps the zoom
     * it was left at. */
    if (!restoring) {
        pick_offline_zoom();
    }

    s_card = lv_obj_create(s_stage);
    lv_obj_set_height(s_card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_card, lv_color_hex(0x161b22), 0);
    lv_obj_set_style_bg_opa(s_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_card, 0, 0);
    lv_obj_set_style_radius(s_card, 16, 0);
    lv_obj_set_style_pad_all(s_card, 16, 0);
    lv_obj_set_style_pad_row(s_card, 8, 0);
    lv_obj_set_flex_flow(s_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_hidden(s_card, true);
    lv_obj_t *header = lv_obj_create(s_card);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(header, OS_TOUCH_FLOOR, 0);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    s_card_title = lv_label_create(header);
    lv_obj_set_width(s_card_title, 0);
    lv_obj_set_flex_grow(s_card_title, 1);
    lv_label_set_long_mode(s_card_title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_card_title, &aether_font_32, 0);
    s_card_close = lv_button_create(header);
    lv_obj_set_size(s_card_close, OS_TOUCH_FLOOR, OS_TOUCH_FLOOR);
    lv_obj_set_style_bg_opa(s_card_close, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(s_card_close, 0, 0);
    lv_obj_add_event_cb(s_card_close, card_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *xl = lv_label_create(s_card_close);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_center(xl);
    s_card_sub = lv_label_create(s_card);
    s_card_trk = lv_label_create(s_card);
    s_card_rssi = lv_label_create(s_card);
    lv_obj_t *labels[] = {s_card_sub, s_card_trk, s_card_rssi};
    for (int i = 0; i < 3; i++) {
        lv_obj_set_width(labels[i], LV_PCT(100));
        lv_label_set_long_mode(labels[i], LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_color(labels[i], lv_color_hex(0xaab6c4), 0);
        lv_obj_set_style_text_font(labels[i], i ? &aether_font_20 : &aether_font_26, 0);
    }
    s_card_go = lv_button_create(s_card);
    lv_obj_set_size(s_card_go, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(s_card_go, lv_color_hex(0x1f3b63), 0);
    lv_obj_set_style_shadow_width(s_card_go, 0, 0);
    lv_obj_add_event_cb(s_card_go, detail_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *gl = lv_label_create(s_card_go);
    lv_label_set_text(gl, T(M_DETAIL));
    lv_obj_center(gl);

    /* Restore once through the service, which migrates direct chats before
     * pruning and maintains the same 30-day policy for every screen. Never
     * reload the card over live traffic: it can lag reception by a minute and
     * overwrite a peer's newly received public key. */
    svc_mesh_history_load();
    svc_mesh_nodes_prune();
    svc_mesh_waypoints_load();
    s_help_elapsed = 0;
    s_help_tick = lv_tick_get();
    s_help_visible = false;
    s_help_dismissed = false;
    nvs_handle_t nvs;
    if (nvs_open("maps", NVS_READONLY, &nvs) == ESP_OK) {
        int32_t done = 0;
        if (nvs_get_i32(nvs, "wp_help_done", &done) == ESP_OK && done == 1) {
            s_help_done = true;
        }
        nvs_close(nvs);
    }

    /* What apps from the card put on the map. */
    s_apps = lv_obj_create(s_stage);
    lv_obj_remove_style_all(s_apps);
    lv_obj_set_size(s_apps, LV_PCT(100), LV_PCT(100));
    lv_obj_set_clickable(s_apps, false);
    lv_obj_set_scrollable(s_apps, false);
    lv_obj_add_event_cb(s_apps, draw_apps, LV_EVENT_DRAW_MAIN, NULL);

    /* The mesh layer, above the tiles and below the controls. Its own canvas
     * rather than a branch inside draw_aircraft(): two layers that share a
     * draw callback share a redraw, and a mesh node moving would repaint every
     * aircraft track for nothing. */
    s_mesh = lv_obj_create(s_stage);
    lv_obj_remove_style_all(s_mesh);
    lv_obj_set_size(s_mesh, LV_PCT(100), LV_PCT(100));
    lv_obj_set_clickable(s_mesh, false);
    lv_obj_set_scrollable(s_mesh, false);
    lv_obj_add_event_cb(s_mesh, draw_mesh, LV_EVENT_DRAW_MAIN, NULL);

    /* Waypoints above the nodes, for the same reason nodes are above aircraft:
     * the newest thing somebody put on the map is the one they want to see. */
    s_wp = lv_obj_create(s_stage);
    lv_obj_remove_style_all(s_wp);
    lv_obj_set_size(s_wp, LV_PCT(100), LV_PCT(100));
    lv_obj_set_clickable(s_wp, false);
    lv_obj_set_scrollable(s_wp, false);
    lv_obj_add_event_cb(s_wp, draw_wp, LV_EVENT_DRAW_MAIN, NULL);

    s_plus = round_btn(s_stage, LV_SYMBOL_PLUS, zoom_cb, (void *)(intptr_t)1);
    s_minus = round_btn(s_stage, LV_SYMBOL_MINUS, zoom_cb, (void *)(intptr_t)-1);
    s_locate = round_btn(s_stage, LV_SYMBOL_GPS, locate_cb, NULL);
    s_layer_btn = round_btn(s_stage, LV_SYMBOL_LIST, layers_cb, NULL);
    build_layers_sheet();

    /* Download and tile availability messages have their own warning plate. */
    s_hint = lv_label_create(s_stage);
    lv_obj_set_style_text_font(s_hint, &aether_font_20, 0);
    lv_label_set_long_mode(s_hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_align(s_hint, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(0xf0d9a8), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_hint, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_hint, LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_hint, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_hint, 4, LV_PART_MAIN);
    lv_obj_set_style_radius(s_hint, 6, LV_PART_MAIN);
    lv_obj_set_hidden(s_hint, true);   /* nothing to say yet */

    /* The location chip occupies the top-left corner. */
    s_gpschip = lv_label_create(s_stage);
    lv_label_set_text(s_gpschip, T(M_NOGPS));
    lv_obj_align(s_gpschip, LV_ALIGN_TOP_LEFT, 10, 10);
    lv_obj_set_style_text_color(s_gpschip, lv_color_hex(0xf0b429), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_gpschip, lv_color_hex(0x241f12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_gpschip, LV_OPA_90, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_gpschip, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_gpschip, 5, LV_PART_MAIN);
    lv_obj_set_style_radius(s_gpschip, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    /* Tappable, and with the ext area §2 asks of anything under a thumb: the
     * chip is smaller than a target and is the most obvious thing to press
     * once you have read it. */
    lv_obj_set_clickable(s_gpschip, true);
    lv_obj_update_layout(s_gpschip);
    os_touch_reach(s_gpschip, lv_obj_get_width(s_gpschip), lv_obj_get_height(s_gpschip));
    lv_obj_add_event_cb(s_gpschip, locate_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_hidden(s_gpschip, true);   /* tick() decides */

    build_gps_sheet();
    build_wp_help();
    build_pick_panel();

    /* ODbL: credit contributors whenever OSM-derived tiles are on screen. */
    lv_obj_t *attrib = lv_label_create(s_stage);
    s_attrib = attrib;
    lv_label_set_text(attrib, T(M_ATTRIB));
    lv_obj_align(attrib, LV_ALIGN_BOTTOM_LEFT,
        lv_obj_get_width(s_stage) > lv_obj_get_height(s_stage) ? OS_CORNER_INSET + 6 : 6, -4);
    lv_obj_set_style_text_color(attrib, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    lv_obj_set_style_bg_color(attrib, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(attrib, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_pad_all(attrib, 3, LV_PART_MAIN);

    s_scale_widget = lv_obj_create(s_stage);
    lv_obj_remove_style_all(s_scale_widget);
    lv_obj_set_size(s_scale_widget, SCALE_MAX_PX + 4, 2 * aether_font_20.line_height + 15);
    lv_obj_set_clickable(s_scale_widget, false);
    lv_obj_set_scrollable(s_scale_widget, false);
    lv_obj_align(s_scale_widget, LV_ALIGN_BOTTOM_RIGHT, -SCALE_RIGHT, -SCALE_BOTTOM);
    lv_obj_add_event_cb(s_scale_widget, draw_scale, LV_EVENT_DRAW_MAIN, NULL);

    /* And now lift the card clear of it. ODbL requires the credit be VISIBLE,
     * and a card pinned 14 px from the bottom sat on top of it. Measured
     * rather than guessed: the credit is one line of a font that changes. */
    lv_obj_update_layout(attrib);
    s_card_off = lv_obj_get_height(attrib) + 10;
    lv_obj_align(s_card, LV_ALIGN_BOTTOM_MID, 0, -s_card_off);
    /* And the location sheet with it, for the same reason and by the same
     * measurement: the credit has to stay VISIBLE, and a sheet pinned to the
     * bottom sat on top of it. */
    map_layout(NULL);

    /* Pinch contacts and finished frames, at LVGL's refresh period. */
    s_frame_timer = lv_timer_create(frame_tick, LV_DEF_REFR_PERIOD, NULL);
    s_timer = lv_timer_create(tick, 1000, NULL);
    lv_display_add_event_cb(lv_obj_get_display(root), refresh_start_cb, LV_EVENT_REFR_START, NULL);
    lv_obj_update_layout(root);
    if (!restoring && s_focus_wp) {
        const mesh_wp_t *w = mesh_wps_find(s_focus_wp);
        if (w && mesh_wp_has_area(w)) {
            area_fit(w);
        }
    }
    if (fit_app) {
        apps_fit();
    }
    draw();
}

static void on_destroy(void)
{
    os_ui_set_multitouch(false);
    svc_tiles_set_handoff(false);
    if (s_frame_timer) {
        lv_timer_delete(s_frame_timer);
        s_frame_timer = NULL;
    }
    lv_display_remove_event_cb_with_user_data(lv_display_get_default(), refresh_start_cb, NULL);
    s_draw_wanted = false;
    /* The worker may still be painting; it drops its frame when it sees the
     * reset, and its buffers go with its task. */
    maps_raster_reset();
    maps_pixels_unref(s_front);
    s_front = NULL;
    s_raster_image = NULL;
    s_raster_mode = false;
    s_raster_waiting = false;
    s_pinching = s_pinch_tail = false;
    wake_sync(false);           /* never leave the screen pinned on behind us */
    lp_stop();
    s_lp_fired = false;
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    svc_gnss_release();
    cache_clear();
    memset(s_dsc, 0, sizeof(s_dsc));
    memset(s_pool, 0, sizeof(s_pool));
    s_stage = s_marker = s_hint = s_scale_widget = s_air = s_attrib = NULL;
    s_mesh = s_wp = s_layers = NULL;
    s_wp_help = s_pick_panel = s_pick_coords = s_pick_title = NULL;
    s_area_preview = false;
    s_pick.active = false;
    s_pick.done = NULL;
    s_help_visible = false;
    s_plus = s_minus = s_layer_btn = s_gps_scrim = s_gpssheet = s_gpschip = NULL;
    s_choice = NULL;
    s_layer_air_count = s_layer_mesh_count = s_layer_wp_count = NULL;
    apps_close();
    /* The hit lists point at nothing now, and a focus kept across a close would
     * pop the card up over the next map the moment it was built. */
    s_hit_n = s_nhit_n = s_whit_n = 0;
    s_focus_node = 0;
    s_focus_wp = 0;
    s_focus_id[0] = '\0';
    s_card = s_locate = s_card_go = NULL;
    s_hit_n = 0;
    s_card_off = 14;
    s_card = s_card_title = s_card_sub = s_card_trk = s_card_rssi = NULL;
    s_followed = false;
}

static bool on_back(void)
{
    if (s_gps_scrim && !lv_obj_is_hidden(s_gps_scrim)) {
        gps_sheet_show(false);
        draw();
        return true;
    }
    if (s_layers && !lv_obj_is_hidden(s_layers)) {
        lv_obj_set_hidden(s_layers, true);
        draw();
        return true;
    }
    if (s_choice) {
        lv_obj_delete(s_choice);
        s_choice = NULL;
        draw();
        return true;
    }
    if (s_pick.active) {
        pick_finish(false);
        return true;
    }
    if (s_from_app[0]) {
        char app[sizeof s_from_app];
        snprintf(app, sizeof app, "%s", s_from_app);
        return os_map_layers_open_app(app, NULL);
    }
    return false;
}

static const os_app_t MAPS_APP = {
    .id = "maps",
    .name = maps_name,
    .icon = AETHER_SYM_MAPS,
    .color = 0x6a9e1f,
    .needs_sd = true,
    /* WANTS, NOT NEEDS. The map draws tiles from the card, pans under a finger
     * and plots the aircraft Remote ID hears, none of which is a position of
     * its own -- so a hard gate was refusing to open a map that works. What it
     * cannot do without a fix is centre on you, and that is one button's
     * problem. See os_app_t. */
    .wants_gps = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};

void app_maps_register(void)
{
    os_app_register(&MAPS_APP);
}

#ifdef AETHER_SIM
/* What the last frame drew and hit-tested, for the simulator's tests: the hit
 * list is the only place the projection has already been done. */
size_t app_maps_sim_app_hits(int32_t *x, int32_t *y, const char **id, size_t cap)
{
    for (size_t i = 0; i < s_phit_n && i < cap; i++) {
        x[i] = s_phit[i].x;
        y[i] = s_phit[i].y;
        id[i] = s_app_layers[s_phit[i].layer].points[s_phit[i].point].id;
    }
    return s_phit_n;
}
size_t app_maps_sim_wp_hits(int32_t *x, int32_t *y, uint32_t *id, size_t cap)
{
    for (size_t i = 0; i < s_whit_n && i < cap; i++) {
        x[i] = s_whit[i].x;
        y[i] = s_whit[i].y;
        id[i] = s_whit[i].id;
    }
    return s_whit_n;
}
uint32_t app_maps_sim_focus_wp(void)
{
    return s_focus_wp;
}
bool app_maps_sim_area_preview(void)
{
    return s_area_preview && s_pick.active;
}
int app_maps_sim_zoom(void)
{
    return s_zoom;
}
double app_maps_sim_world(void)
{
    return (double)s_presented.edge * (1 << s_presented.zoom);
}
bool app_maps_sim_raster_off(void)
{
    return s_raster_off;
}
int app_maps_sim_cached(int z)
{
    int n = 0;
    for (int i = 0; i < CACHE_MAX; i++) {
        n += (s_cache[i].valid || s_cache[i].pending) && s_cache[i].z == z;
    }
    return n;
}
#endif
