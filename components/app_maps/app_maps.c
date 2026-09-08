/*
 * Maps — offline slippy map from tiles on the microSD.
 *
 * Tiles live at /sdcard/maps/{source}/{z}/{x}/{y}.jpg (the standard slippy
 * layout, so any tile downloader produces a usable tree). They are decoded
 * with the P4's *hardware* JPEG decoder — a screenful is ~18 tiles and a
 * software decoder would not keep up — and kept in an LRU of decoded RGB565
 * buffers, so panning re-blits rather than re-decodes.
 *
 * PNG tiles are read too, from .png beside .jpg. They are NOT the preferred
 * format and never will be: PNG has no hardware path on this chip, so each one
 * goes through lodepng on the CPU and costs perhaps twenty times a JPEG, which
 * is why the downloader still refuses to fetch them. But refusing to *display*
 * them was a different decision wearing the same justification — plenty of tile
 * sets exist only as PNG, and a card someone filled by hand deserves to draw,
 * slowly, rather than show grey.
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

#include "aether_icons.h"
#include "board.h"
#include "draw/lv_image_decoder_private.h"   /* dsc.decoded — the pixels we want */
#include "maptile.h"
#include "esp_heap_caps.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "svc_gnss.h"
#include "aether_font.h"
#include "rid_table.h"
#include "mesh_nodedb.h"
#include "svc_scan.h"
#include "svc_tiles.h"

#define MAPS_ROOT   "/sdcard/maps"
#define TILE_PX     256
/* Worst case on screen, portrait: the stage is 540 x 1092 (1168 less the 28 px
 * status bar and the 48 px nav bar) and a tile draws at 256 px, so the covering
 * range spans at most 4 columns by 6 rows = 24 tiles. Landscape is wider but
 * much shorter and needs fewer. Both limits sit above that worst case ON
 * PURPOSE: at exactly 24 the pool has no slack, and the pan that crosses a tile
 * boundary would evict a tile that is still on screen. */
#define CACHE_MAX   32            /* 32 x 128 KB = ~4 MB of decoded tiles */
#define POOL_MAX    32            /* live LVGL image objects (no pixels)  */
/* 0 and 1 are legitimate zooms: z0 is the built-in world tile and z1 is four
 * tiles. They were excluded when z0 was a special case in the renderer; it no
 * longer is, and refusing to zoom out to the whole planet on a map that ships
 * with exactly that tile made no sense. */
#define ZOOM_MIN    0
#define ZOOM_MAX    19
#define PATHBUF     320

#include "app_maps_i18n_M.inc"


static const char *T(int id)
{
    const char *s = M_STR[os_i18n_lang()][id];
    return s ? s : M_STR[OS_LANG_EN][id];
}
static const char *maps_name(void) { return T(M_NAME); }

/* --- slippy projection (Web Mercator) --- */

static double lon_to_tilex(double lon, int z) { return (lon + 180.0) / 360.0 * (1 << z); }
static double lat_to_tiley(double lat, int z)
{
    double r = lat * M_PI / 180.0;
    return (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0 * (1 << z);
}

/* --- decoded-tile LRU --- */

typedef struct {
    int       z, x, y;
    uint8_t  *pixels;          /* RGB565, TILE_PX square */
    size_t    len;
    uint32_t  used;            /* logical clock for eviction */
    bool      valid;
} tile_t;

static tile_t   s_cache[CACHE_MAX];
static uint32_t s_clock;
static char     s_source[32] = "osm";
static uint32_t s_seen_gen;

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

static tile_t *cache_slot(void)
{
    tile_t *victim = &s_cache[0];
    for (int i = 0; i < CACHE_MAX; i++) {
        if (!s_cache[i].valid) return &s_cache[i];
        if (s_cache[i].used < victim->used) victim = &s_cache[i];
    }
    free(victim->pixels);          /* evict the least recently drawn */
    victim->pixels = NULL;
    victim->valid = false;
    return victim;
}

/* Decode a PNG tile to RGB565 on the CPU, through LVGL's lodepng.
 *
 * There is no hardware path for PNG on this chip, so this is as slow as it
 * sounds and is the reason the tile downloader still rejects PNG: filling a
 * card with them over the network would be a trap. Reading one that is already
 * there is a different matter, and the LRU means each tile pays this once.
 *
 * lodepng hands back 8-bit-per-channel pixels; narrowing to RGB565 here keeps
 * every tile in the cache one format wide, whatever it arrived as. */
static bool png_decode_rgb565(const uint8_t *raw, size_t len, uint8_t **out,
                              size_t *out_len, uint32_t *w, uint32_t *h)
{
    lv_image_dsc_t src = {0};
    src.header.magic = LV_IMAGE_HEADER_MAGIC;
    src.header.cf    = LV_COLOR_FORMAT_RAW;
    src.data         = raw;
    src.data_size    = (uint32_t)len;

    lv_image_decoder_dsc_t dsc;
    if (lv_image_decoder_open(&dsc, &src, NULL) != LV_RESULT_OK) return false;

    const lv_draw_buf_t *db = dsc.decoded;
    if (!db || !db->data) { lv_image_decoder_close(&dsc); return false; }

    uint32_t iw = db->header.w, ih = db->header.h;
    uint32_t stride = db->header.stride;
    lv_color_format_t cf = db->header.cf;
    uint8_t bpp = (cf == LV_COLOR_FORMAT_ARGB8888 || cf == LV_COLOR_FORMAT_XRGB8888) ? 4
                : (cf == LV_COLOR_FORMAT_RGB888) ? 3
                : (cf == LV_COLOR_FORMAT_RGB565) ? 2 : 0;
    if (bpp == 0 || iw == 0 || ih == 0) { lv_image_decoder_close(&dsc); return false; }

    uint8_t *px = heap_caps_malloc((size_t)iw * ih * 2, MALLOC_CAP_SPIRAM);
    if (!px) px = malloc((size_t)iw * ih * 2);
    if (!px) { lv_image_decoder_close(&dsc); return false; }

    for (uint32_t yy = 0; yy < ih; yy++) {
        const uint8_t *s = db->data + (size_t)yy * stride;
        uint16_t *d = (uint16_t *)px + (size_t)yy * iw;
        for (uint32_t xx = 0; xx < iw; xx++) {
            uint16_t v;
            if (bpp == 2) {
                v = (uint16_t)(s[0] | (s[1] << 8));   /* already RGB565 */
            } else {
                /* LVGL orders these channels blue, green, red in memory. */
                v = (uint16_t)(((s[2] & 0xF8) << 8) |
                               ((s[1] & 0xFC) << 3) |
                                (s[0] >> 3));
            }
            *d++ = v;
            s += bpp;
        }
    }

    lv_image_decoder_close(&dsc);
    *out = px;
    if (out_len) *out_len = (size_t)iw * ih * 2;
    if (w) *w = iw;
    if (h) *h = ih;
    return true;
}

/* --- tiles the card does NOT have ---------------------------------------
 *
 * A MISS COSTS MORE THAN A HIT, AND IT WAS PAID ON EVERY FRAME.
 *
 * The LRU above only remembers tiles that loaded. A tile the card does not
 * have was looked for again on every redraw -- two failed fopen()s, .jpg then
 * .png -- and draw() runs on the one-second tick AND on every touch event of a
 * pan. With a screenful of eighteen tiles mostly missing that is some seventy
 * failed opens a second, on the LVGL task, against a FAT filesystem.
 *
 * A failed open is the expensive kind. FatFs walks five directory levels and
 * then, to prove the name is absent, reads the whole directory -- so the more
 * tiles you have at that zoom, the SLOWER the missing one fails. Which is
 * exactly the report: panning is worst where the card has neighbouring tiles
 * but not this one.
 *
 * Direct-mapped and stamped with an epoch, so forgetting the lot is one
 * increment: a collision costs one extra look at the card, and there is
 * nothing here worth a chain. */
#define MISS_SLOTS 512

typedef struct { int32_t z, x, y; uint32_t epoch; } miss_t;
static miss_t   s_miss[MISS_SLOTS];
static uint32_t s_miss_epoch = 1;

static uint32_t miss_slot(int z, int x, int y)
{
    uint32_t h = (uint32_t)z * 2654435761u ^ (uint32_t)x * 2246822519u
               ^ (uint32_t)y * 3266489917u;
    h ^= h >> 15;
    return h % MISS_SLOTS;
}

static bool miss_known(int z, int x, int y)
{
    const miss_t *m = &s_miss[miss_slot(z, x, y)];
    return m->epoch == s_miss_epoch && m->z == z && m->x == x && m->y == y;
}

static void miss_record(int z, int x, int y)
{
    miss_t *m = &s_miss[miss_slot(z, x, y)];
    m->z = z; m->x = x; m->y = y; m->epoch = s_miss_epoch;
}

/* Everything not on the card a moment ago might be now: a download landed, the
 * style changed, or a card was put in. Cheaper than reasoning about which. */
static void miss_forget_all(void) { s_miss_epoch++; }

/* Load and decode one tile, or NULL when the card has no such tile. */
static tile_t *tile_get(int z, int x, int y)
{
    tile_t *hit = cache_find(z, x, y);
    if (hit) return hit;
    if (miss_known(z, x, y)) return NULL;

    /* JPEG first — it is the format the hardware decoder eats and the only one
     * the downloader will write. PNG is the fallback for a hand-filled card. */
    bool is_png = false;
    char path[PATHBUF];
    snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.jpg", MAPS_ROOT, s_source, z, x, y);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.png", MAPS_ROOT, s_source, z, x, y);
        f = fopen(path, "rb");
        is_png = (f != NULL);
    }

    if (!f) {
        /* The one tile that ships in the firmware. Without it a device with no
         * card and no network shows nothing at all; z0 is the only level where
         * a single tile is the whole planet. A cached copy on the card wins,
         * since it may come from a different style. */
        if (z != 0 || x != 0 || y != 0) { miss_record(z, x, y); return NULL; }

        uint8_t *px = NULL;
        size_t px_len = 0;
        uint32_t bw = 0, bh = 0;
        if (!board_jpeg_decode_rgb565(maptile_z0_jpeg, maptile_z0_jpeg_len,
                                      &px, &px_len, &bw, &bh)) return NULL;
        if (bw != TILE_PX || bh != TILE_PX) { free(px); return NULL; }

        tile_t *slot = cache_slot();
        slot->z = 0; slot->x = 0; slot->y = 0;
        slot->pixels = px;
        slot->len = px_len;
        slot->used = ++s_clock;
        slot->valid = true;
        return slot;
    }

    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    /* A FILE THAT IS THERE AND UNUSABLE IS WORSE THAN ONE THAT IS ABSENT, so
     * these count as misses too. Re-reading and re-decoding a truncated tile on
     * every frame costs more than the failed opens this exists to stop. */
    if (len <= 0 || len > 512 * 1024) { fclose(f); miss_record(z, x, y); return NULL; }

    uint8_t *raw = heap_caps_malloc((size_t)len, MALLOC_CAP_SPIRAM);
    if (!raw) raw = malloc((size_t)len);
    /* Out of memory is NOT a miss: the tile is on the card and the next frame
     * may well have room. Recording it would hide a good tile until something
     * else invalidated the epoch. */
    if (!raw) { fclose(f); return NULL; }
    size_t got = fread(raw, 1, (size_t)len, f);
    fclose(f);

    uint8_t *px = NULL;
    size_t px_len = 0;
    uint32_t w = 0, h = 0;
    bool ok = (got == (size_t)len) &&
              (is_png ? png_decode_rgb565(raw, got, &px, &px_len, &w, &h)
                      : board_jpeg_decode_rgb565(raw, got, &px, &px_len, &w, &h));
    free(raw);
    if (!ok) { miss_record(z, x, y); return NULL; }
    if (w != TILE_PX || h != TILE_PX) { free(px); miss_record(z, x, y); return NULL; }

    tile_t *slot = cache_slot();
    slot->z = z; slot->x = x; slot->y = y;
    slot->pixels = px;
    slot->len = px_len;
    slot->used = ++s_clock;
    slot->valid = true;
    return slot;
}

static void cache_clear(void)
{
    for (int i = 0; i < CACHE_MAX; i++) {
        free(s_cache[i].pixels);
        s_cache[i].pixels = NULL;
        s_cache[i].valid = false;
    }
    miss_forget_all();
}

/* --- view state --- */

static double     s_lat = 40.4168, s_lon = -3.7038;   /* until a fix arrives */
static int        s_zoom = 14;
static bool       s_followed;                          /* centred on the fix once */
static lv_obj_t  *s_stage;
static lv_obj_t  *s_marker;
static lv_obj_t  *s_air;      /* aircraft and their tracks, drawn over the tiles */
static lv_obj_t  *s_mesh;     /* mesh nodes, the same projection one layer up   */
static lv_obj_t  *s_layers;   /* the layers sheet, hidden until asked for       */

/* WHAT A LAYER SWITCH MEANS, and it is worth being strict about: it controls
 * what is DRAWN and nothing else. The Remote ID scanner and the mesh radio keep
 * running either way. A control on a map that quietly turned a radio off would
 * be the worst kind of surprise — somebody hides a layer to see the road better
 * and stops receiving messages.
 *
 * Not persisted, deliberately. Hiding a layer is a "while I look at this"
 * action, and a map that opened with somebody's aircraft still hidden a week
 * later would look broken. */
static bool s_show_air  = true;
static bool s_show_mesh = true;
static char       s_focus_id[ODID_ID_SIZE + 1];   /* the aircraft the card is about */
static lv_obj_t  *s_prefetch; /* moves with the card, like s_locate */
static lv_obj_t  *s_card, *s_card_title, *s_card_sub, *s_card_trk, *s_card_rssi;
static lv_obj_t  *s_locate;   /* kept, so the card can be got out from under it */
static lv_obj_t  *s_card_go;  /* card -> the aircraft's full Remote ID detail   */
static int32_t    s_card_off; /* card's offset from the bottom, clear of the credit */
static void (*s_detail_handler)(const char *key);

/* Where each aircraft was last drawn, so a tap can be matched to one. Filled by
 * the draw callback because that is the only place the projection has already
 * been done; hit-testing by re-projecting would be a second implementation of
 * the same arithmetic, free to drift from the one that put the dot there. */
#define HIT_MAX 24
typedef struct { int32_t x, y; char key[ODID_ID_SIZE + 1]; } air_hit_t;
/* The same idea for mesh nodes, keyed on the node number rather than a string:
 * the number IS the identity on a mesh, and it is what the app's detail view
 * wants. Two arrays and not one tagged union, because the two layers are drawn
 * by two callbacks and each owns its own list. */
typedef struct { int32_t x, y; uint32_t num; } node_hit_t;
static air_hit_t s_hit[HIT_MAX];
static size_t    s_hit_n;
static node_hit_t s_nhit[HIT_MAX];
static size_t     s_nhit_n;
/* Which mesh node the card is about, 0 for none. Never set at the same time as
 * s_focus_id: one card, one subject. */
static uint32_t   s_focus_node;
static void (*s_mesh_handler)(uint32_t num);
static lv_obj_t  *s_hint;
/* The soft-permission pair: a chip that says the receiver is off, and the
 * sheet that offers to switch it on. See os_app_t's `wants_gps`. */
static lv_obj_t  *s_gpschip;
static lv_obj_t  *s_gpssheet;
static lv_obj_t  *s_zlabel;
static lv_timer_t *s_timer;

static lv_obj_t      *s_pool[POOL_MAX];
static lv_image_dsc_t s_dsc[POOL_MAX];

static bool s_have_tiles;

/* Screen pixels one tile occupies. Only zoom 0 differs: there the single tile
 * is the whole planet, and 256 px of it on a 540 px screen is unreadable. Both
 * the drawing and the panning must agree on this -- they did not, which put the
 * position marker in the Indian Ocean and made a drag move twice as far as the
 * finger. */
static int tile_screen_px(void)
{
    if (s_zoom != 0 || !s_stage) return TILE_PX;
    int vw = lv_obj_get_width(s_stage);
    int vh = lv_obj_get_height(s_stage);
    int fit = vw < vh ? vw : vh;
    return fit > TILE_PX ? fit : TILE_PX;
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
    if (!zd) return false;

    bool found = false;
    struct dirent *xe;
    while (!found && (xe = readdir(zd)) != NULL) {
        if (xe->d_name[0] == '.') continue;
        char xp[PATHBUF];
        if (snprintf(xp, sizeof(xp), "%s/%s", zp, xe->d_name) >= (int)sizeof(xp)) continue;
        DIR *xd = opendir(xp);
        if (!xd) continue;                       /* a stray file, not an x dir */
        struct dirent *ye;
        while ((ye = readdir(xd)) != NULL) {
            if (ye->d_name[0] == '.') continue;
            found = true;                        /* one tile is enough */
            break;
        }
        closedir(xd);
    }
    closedir(zd);
    return found;
}

/* THE ZOOM THE CARD CAN ACTUALLY DRAW.
 *
 * s_zoom starts at 14, and with no network that is a guess: a card holding
 * z8-z11 opens on an empty grid and the only clue is "no tiles", with the
 * user left to find the right level by pressing minus. Offline, the cached
 * levels are the only ones that exist, so one of them is the right place to
 * start.
 *
 * Nearest to the current zoom rather than the highest or the lowest: it keeps
 * whatever the user last chose when that still works, and moves as little as
 * possible when it does not. Ties go to the closer-in level, which is the one
 * with more detail. */
static void pick_cached_zoom(void)
{
    char root[PATHBUF];
    snprintf(root, sizeof(root), "%s/%s", MAPS_ROOT, s_source);
    if (zoom_has_tile(root, s_zoom)) return;     /* what we have is fine */

    DIR *d = opendir(root);
    if (!d) return;

    int best = -1, best_dist = 99;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char *end = NULL;
        const long z = strtol(e->d_name, &end, 10);
        if (end == e->d_name || *end != '\0' || z < 0 || z > 22) continue;
        int dist = (int)z - s_zoom;
        if (dist < 0) dist = -dist;
        /* Strictly nearer, or equally near and deeper. */
        if (dist < best_dist || (dist == best_dist && (int)z > best)) {
            if (!zoom_has_tile(root, (int)z)) continue;
            best = (int)z;
            best_dist = dist;
        }
    }
    closedir(d);
    if (best >= 0) s_zoom = best;
}

static void check_tiles_present(void)
{
    char was[sizeof s_source];
    strlcpy(was, s_source, sizeof was);

    /* The download service owns the source name; follow it so cached and
     * freshly fetched tiles land in the same tree. */
    if (svc_tiles_source() && svc_tiles_source()[0])
        strlcpy(s_source, svc_tiles_source(), sizeof(s_source));
    s_have_tiles = false;
    DIR *d = opendir(MAPS_ROOT);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char sub[PATHBUF];
        snprintf(sub, sizeof(sub), "%s/%s", MAPS_ROOT, e->d_name);
        struct stat st;
        if (stat(sub, &st) == 0 && S_ISDIR(st.st_mode)) {
            strlcpy(s_source, e->d_name, sizeof(s_source));   /* first source wins */
            s_have_tiles = true;
            break;
        }
    }
    closedir(d);

    /* A different style is a different tree, so what was absent under the old
     * name says nothing about the new one. */
    if (strcmp(was, s_source) != 0) miss_forget_all();

    /* Only when the card is all there is. With downloads on, z14 is a
     * reasonable place to start and the missing tiles will arrive; with them
     * off, an empty grid is all that is ever going to be there. */
    if (s_have_tiles && !svc_tiles_enabled()) pick_cached_zoom();
}

/* Lay the visible tiles out around the centre and blit whatever the card has. */

/* ------------------------------------------------------- aircraft overlay
 *
 * Remote ID aircraft, drawn over the tiles by the same projection the tiles
 * use. One transparent object with a draw callback rather than an lv_line per
 * aircraft: the track is up to 128 points that move every second, and a
 * polyline object would have to be rebuilt each time anyway.
 *
 * They are drawn here rather than in a map of app_remoteid's own so that an
 * aircraft inherits the pan, the zoom and the cached tiles that already work.
 */

/* The card the mockup showed and the first build did not: which aircraft the
 * map is following, and how much of a track there is. It is the difference
 * between a red dot and knowing whose red dot it is. */
/* Hand back to app_remoteid, which lent us the handler. Nothing happens if it
 * never did — Maps is usable without the Remote ID app being present. */
static void detail_cb(lv_event_t *e)
{
    (void)e;
    if (s_focus_node != 0) {
        if (s_mesh_handler) s_mesh_handler(s_focus_node);
        return;
    }
    if (s_detail_handler && s_focus_id[0]) s_detail_handler(s_focus_id);
}

void app_maps_set_detail_handler(void (*fn)(const char *key)) { s_detail_handler = fn; }

/* app_meshtastic plugs in here, the same way app_remoteid plugs into the one
 * above: the map knows where a node is, the app knows everything else about it,
 * and neither has to include the other's screens. */
void app_maps_set_mesh_handler(void (*fn)(uint32_t num)) { s_mesh_handler = fn; }

static void card_update(void);

/* Get the locate button out from under the card rather than letting it sit on
 * top: on top it covered the signal reading, and a control that hides the thing
 * it is next to is worse than one that has moved. The card's height is not
 * fixed -- the lines differ between an aircraft and a node, and between a node
 * with a hop count and one without -- so ask for it after layout. */
static void card_shift_locate(void)
{
    if (!s_locate) return;
    lv_obj_update_layout(s_card);
    int32_t h = lv_obj_get_height(s_card);
    lv_obj_align(s_locate, LV_ALIGN_BOTTOM_RIGHT, -10, -(h + s_card_off + 12));
    /* The prefetch button moves too. It used to stay put and sit ON the card,
     * covering the right-hand column -- "-71 dBm" read as "-71 dP". Same 52 px
     * apart as when there is no card. */
    if (s_prefetch)
        lv_obj_align(s_prefetch, LV_ALIGN_BOTTOM_RIGHT, -10, -(h + s_card_off + 12 + 52));
}

/* Nothing is selected any more. Both focuses, always: leaving one set would put
 * the card straight back up on the next frame. */
static void card_forget(void)
{
    s_focus_id[0] = '\0';
    s_focus_node = 0;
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
    if (!s_card || lv_obj_has_flag(s_card, LV_OBJ_FLAG_HIDDEN)) return false;
    lv_area_t a;
    lv_obj_get_coords(s_card, &a);
    return p->x >= a.x1 && p->x <= a.x2 && p->y >= a.y1 && p->y <= a.y2;
}

static void card_hide(void)
{
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_HIDDEN);
    if (s_locate)   lv_obj_align(s_locate, LV_ALIGN_BOTTOM_RIGHT, -10, -40);
    if (s_prefetch) lv_obj_align(s_prefetch, LV_ALIGN_BOTTOM_RIGHT, -10, -92);
}

/* The card, about a mesh node. Deliberately the SAME card as the aircraft's:
 * one thing on screen that describes whatever you last tapped, rather than two
 * that can both be up at once and disagree about which dot you meant. */
static void card_update_node(void)
{
    const mesh_node_t *nd = mesh_nodedb_find(s_focus_node);
    /* Pruned, or it stopped reporting a position: hide rather than describe a
     * node the map is no longer drawing. */
    if (nd == NULL || !nd->has_pos) { card_hide(); return; }
    lv_obj_remove_flag(s_card, LV_OBJ_FLAG_HIDDEN);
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
    if (nd->has_battery && k > 0 && (size_t)k < sizeof buf)
        snprintf(buf + k, sizeof buf - (size_t)k, " · %u%%", nd->battery_pct);
    lv_label_set_text(s_card_sub, buf);

    /* -1 is "the sender told us nothing", which is not the same as 0 hops. */
    if (nd->hops < 0)       lv_label_set_text(s_card_trk, "");
    else if (nd->hops == 0) lv_label_set_text(s_card_trk, T(M_NODE_DIRECT));
    else if (nd->hops == 1) lv_label_set_text(s_card_trk, T(M_NODE_HOP1));
    else {
        snprintf(buf, sizeof buf, T(M_NODE_HOPS), (int)nd->hops);
        lv_label_set_text(s_card_trk, buf);
    }

    /* Only a reading somebody actually took. A node read back from the card
     * file with no RSSI would otherwise claim a confident 0 dBm. */
    if (nd->rssi_dbm != 0) {
        snprintf(buf, sizeof buf, "%d dBm", (int)nd->rssi_dbm);
        lv_label_set_text(s_card_rssi, buf);
    } else {
        lv_label_set_text(s_card_rssi, "");
    }
    card_shift_locate();
}

static void card_update(void)
{
    if (!s_card) return;
    if (s_focus_node != 0) { card_update_node(); return; }
    const rid_table_t *t = svc_scan_aircraft();
    const rid_aircraft_t *a = NULL;
    for (size_t i = 0; i < t->n; i++) {
        char key[ODID_ID_SIZE + 1];
        rid_key(&t->e[i], key, sizeof key);
        if (s_focus_id[0] && strcmp(key, s_focus_id) == 0) { a = &t->e[i]; break; }
    }
    /* No focus, or it has gone: hide rather than show a stale aircraft. */
    if (!a) { card_hide(); return; }
    lv_obj_remove_flag(s_card, LV_OBJ_FLAG_HIDDEN);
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

    char buf[96];
    if (rid_has_position(a)) {
        snprintf(buf, sizeof buf, "%.0f m · %.1f m/s",
                 (double)a->odid.Location.Height, (double)a->odid.Location.SpeedHorizontal);
    } else {
        snprintf(buf, sizeof buf, "%s", odid_tech_name((odid_tech_t)a->tech));
    }
    lv_label_set_text(s_card_sub, buf);

    snprintf(buf, sizeof buf, T(M_TRACK_FMT), (int)a->track_len);
    lv_label_set_text(s_card_trk, buf);

    snprintf(buf, sizeof buf, "%d dBm", a->rssi);
    lv_label_set_text(s_card_rssi, buf);

    card_shift_locate();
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
    if (!s_show_mesh) { s_nhit_n = 0; return; }

    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    /* Rebuilt every frame, like the aircraft's: a node that moved or went away
     * must not leave a tappable ghost behind. Cleared before the early return
     * so an emptied list clears the targets too. */
    s_nhit_n = 0;

    const int n = mesh_nodedb_count();
    if (n == 0) return;

    const double ppt = tile_screen_px();
    const double cx = lon_to_tilex(s_lon, s_zoom);
    const double cy = lat_to_tiley(s_lat, s_zoom);
    const int32_t vw = lv_area_get_width(&a), vh = lv_area_get_height(&a);

    for (int i = 0; i < n; i++) {
        const mesh_node_t *nd = mesh_nodedb_at(i);
        if (nd == NULL || !nd->has_pos) continue;

        const double lat = nd->lat / 1e7, lon = nd->lon / 1e7;
        const double mx = (lon_to_tilex(lon, s_zoom) - cx) * ppt + vw / 2.0;
        const double my = (lat_to_tiley(lat, s_zoom) - cy) * ppt + vh / 2.0;
        /* Off screen after a pan: skipped, not clamped to the edge, which would
         * claim the node is somewhere it is not. Same rule as the aircraft. */
        if (mx < -40 || my < -40 || mx > vw + 40 || my > vh + 40) continue;

        const int32_t px = a.x1 + (int32_t)lround(mx);
        const int32_t py = a.y1 + (int32_t)lround(my);
        const int32_t r = s_zoom <= 3 ? 3 : s_zoom <= 7 ? 5 : 7;

        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        /* Green circles, against the aircraft's red triangles: different shape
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

        if (s_nhit_n < HIT_MAX) {
            s_nhit[s_nhit_n].x = px;
            s_nhit[s_nhit_n].y = py;
            s_nhit[s_nhit_n].num = nd->num;
            s_nhit_n++;
        }
    }
}

static void draw_aircraft(lv_event_t *ev)
{
    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    s_hit_n = 0;
    const rid_table_t *t = svc_scan_aircraft();
    if (t->n == 0 || !s_show_air) return;

    double ppt = tile_screen_px();
    double cx = lon_to_tilex(s_lon, s_zoom);
    double cy = lat_to_tiley(s_lat, s_zoom);
    int32_t vw = lv_area_get_width(&a), vh = lv_area_get_height(&a);

    for (size_t i = 0; i < t->n; i++) {
        const rid_aircraft_t *ac = &t->e[i];
        if (!rid_has_position(ac)) continue;

        /* The track first, so the marker sits on top of its own line. */
        rid_point_t pts[RID_TRACK_POINTS];
        size_t n = rid_track_read(ac, pts, RID_TRACK_POINTS);
        if (n >= 2) {
            lv_draw_line_dsc_t l;
            lv_draw_line_dsc_init(&l);
            l.color = lv_color_hex(0xe5484d);
            l.width = 3;
            l.opa   = LV_OPA_80;
            l.round_start = l.round_end = 1;
            for (size_t k = 1; k < n; k++) {
                double x0 = (lon_to_tilex(pts[k-1].lon, s_zoom) - cx) * ppt + vw / 2.0;
                double y0 = (lat_to_tiley(pts[k-1].lat, s_zoom) - cy) * ppt + vh / 2.0;
                double x1 = (lon_to_tilex(pts[k].lon,   s_zoom) - cx) * ppt + vw / 2.0;
                double y1 = (lat_to_tiley(pts[k].lat,   s_zoom) - cy) * ppt + vh / 2.0;
                l.p1.x = (float)(a.x1 + x0); l.p1.y = (float)(a.y1 + y0);
                l.p2.x = (float)(a.x1 + x1); l.p2.y = (float)(a.y1 + y1);
                lv_draw_line(layer, &l);
            }
        }

        double mx = (lon_to_tilex(ac->odid.Location.Longitude, s_zoom) - cx) * ppt + vw / 2.0;
        double my = (lat_to_tiley(ac->odid.Location.Latitude,  s_zoom) - cy) * ppt + vh / 2.0;
        /* Off screen after a pan: skip rather than draw at the edge, which
         * would claim the aircraft is somewhere it is not. */
        if (mx < -40 || my < -40 || mx > vw + 40 || my > vh + 40) continue;

        int32_t px = a.x1 + (int32_t)lround(mx);
        int32_t py = a.y1 + (int32_t)lround(my);

        if (s_hit_n < HIT_MAX) {
            s_hit[s_hit_n].x = px;
            s_hit[s_hit_n].y = py;
            rid_key(ac, s_hit[s_hit_n].key, sizeof s_hit[s_hit_n].key);
            s_hit_n++;
        }

        /* The marker grows with the zoom. A fixed 20 px dot is the convention
         * for a map pin, but a drone is a THING WITH A SIZE and at z1 the whole
         * world is on screen: a full-size marker there claims a footprint of a
         * thousand kilometres. Small and plain when zoomed out, full detail when
         * the zoom means something. */
        int32_t r = s_zoom <= 3 ? 4 : s_zoom <= 7 ? 6 : s_zoom <= 11 ? 8 : 10;

        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color    = lv_color_hex(0xe5484d);
        d.bg_opa      = LV_OPA_COVER;
        d.radius      = LV_RADIUS_CIRCLE;
        d.border_color = lv_color_hex(0xffffff);
        d.border_width = s_zoom <= 3 ? 1 : s_zoom <= 7 ? 2 : 3;
        d.border_opa   = LV_OPA_COVER;
        lv_area_t m = { px - r, py - r, px + r, py + r };
        lv_draw_rect(layer, &d, &m);

        /* A ring round the one the card is about. With a single aircraft it is
         * redundant; with several it is the whole point of being able to tap
         * one, because otherwise the card names an aircraft and nothing on the
         * map says which dot that is. */
        bool selected = (s_focus_id[0] && s_hit_n > 0 &&
                         strcmp(s_hit[s_hit_n - 1].key, s_focus_id) == 0);
        if (selected) {
            lv_draw_rect_dsc_t sel;
            lv_draw_rect_dsc_init(&sel);
            sel.bg_opa       = LV_OPA_TRANSP;
            sel.radius       = LV_RADIUS_CIRCLE;
            sel.border_color = lv_color_hex(0xffffff);
            sel.border_width = 2;
            sel.border_opa   = LV_OPA_70;
            int32_t rr = r + 7;
            lv_area_t s = { px - rr, py - rr, px + rr, py + rr };
            lv_draw_rect(layer, &sel, &s);
        }

        /* A stub in the direction of travel: a drone's heading is the thing a
         * still marker cannot show, and it is in every Location message.
         *
         * Hidden below z8. At world scale a 26 px line spans several thousand
         * kilometres and reads as a track rather than a heading — which is
         * exactly how it looked at z1. */
        if (s_zoom >= 8 && ac->odid.Location.Direction <= 360.0f) {
            double rad = (ac->odid.Location.Direction - 90.0) * M_PI / 180.0;
            lv_draw_line_dsc_t h;
            lv_draw_line_dsc_init(&h);
            h.color = lv_color_hex(0xffffff);
            h.width = 3;
            h.round_start = h.round_end = 1;
            h.p1.x = (float)px; h.p1.y = (float)py;
            h.p2.x = (float)(px + cos(rad) * (r + 16.0));
            h.p2.y = (float)(py + sin(rad) * (r + 16.0));
            lv_draw_line(layer, &h);
        }

        /* The operator, when the aircraft declared one, and the point it left
         * the ground. Both are in the mockup and both are in the messages; a
         * track without its origin is half the picture. */
        if (ac->odid.SystemValid && s_zoom >= 6) {
            double ox = (lon_to_tilex(ac->odid.System.OperatorLongitude, s_zoom) - cx) * ppt + vw / 2.0;
            double oy = (lat_to_tiley(ac->odid.System.OperatorLatitude,  s_zoom) - cy) * ppt + vh / 2.0;
            if (ox > -20 && oy > -20 && ox < vw + 20 && oy < vh + 20) {
                lv_draw_rect_dsc_t o;
                lv_draw_rect_dsc_init(&o);
                o.bg_color = lv_color_hex(0xf0b849);
                o.bg_opa   = LV_OPA_COVER;
                o.radius   = LV_RADIUS_CIRCLE;
                lv_area_t om = { a.x1 + (int32_t)ox - 5, a.y1 + (int32_t)oy - 5,
                                 a.x1 + (int32_t)ox + 5, a.y1 + (int32_t)oy + 5 };
                lv_draw_rect(layer, &o, &om);

                lv_draw_label_dsc_t ol;
                lv_draw_label_dsc_init(&ol);
                ol.text  = T(M_OPERATOR);
                ol.font  = &aether_font_16;
                ol.color = lv_color_hex(0xf0b849);
                lv_area_t ola = { a.x1 + (int32_t)ox + 10, a.y1 + (int32_t)oy - 10,
                                  a.x1 + (int32_t)ox + 200, a.y1 + (int32_t)oy + 10 };
                lv_draw_label(layer, &ol, &ola);
            }
        }
        if (n >= 2 && s_zoom >= 6) {
            double tx = (lon_to_tilex(pts[0].lon, s_zoom) - cx) * ppt + vw / 2.0;
            double ty = (lat_to_tiley(pts[0].lat, s_zoom) - cy) * ppt + vh / 2.0;
            if (tx > -20 && ty > -20 && tx < vw + 20 && ty < vh + 20) {
                lv_draw_rect_dsc_t o;
                lv_draw_rect_dsc_init(&o);
                o.bg_opa = LV_OPA_TRANSP;
                o.radius = LV_RADIUS_CIRCLE;
                o.border_color = lv_color_hex(0xe5484d);
                o.border_width = 2;
                o.border_opa = LV_OPA_COVER;
                lv_area_t tm = { a.x1 + (int32_t)tx - 6, a.y1 + (int32_t)ty - 6,
                                 a.x1 + (int32_t)tx + 6, a.y1 + (int32_t)ty + 6 };
                lv_draw_rect(layer, &o, &tm);
            }
        }

        /* The name beside the dot — for the SELECTED aircraft only.
         *
         * Every aircraft used to be labelled, which reads fine with one and
         * falls apart with two: at 880 m apart the names overlapped each
         * other, one ran off the right edge, and the label of the near one was
         * drawn across the marker of the far one. Naming just the selected one
         * costs nothing, because the card names it too and tapping any dot
         * moves the selection — that is what makes the others reachable. */
        if (ac->uas_id[0] && s_zoom >= 6 && selected) {
            lv_draw_label_dsc_t lab;
            lv_draw_label_dsc_init(&lab);
            lab.text  = ac->uas_id;
            lab.font  = &aether_font_16;
            lab.color = lv_color_hex(0xffffff);
            /* Flip to the left of the marker rather than run off the edge. */
            int32_t tw = (int32_t)strlen(ac->uas_id) * 9 + 8;
            int32_t lx = px + r + 6;
            if (lx + tw > a.x2 - 4) lx = px - r - 6 - tw;
            if (lx < a.x1 + 4) lx = a.x1 + 4;
            lv_area_t la = { lx, py - 10, lx + tw, py + 10 };
            lv_draw_label(layer, &lab, &la);
        }
    }
}

static void draw(void);

/* Centre the map on a point, for another app to hand over to. Applied on the
 * next create when Maps is not up, which is the normal case: the caller opens
 * Maps immediately afterwards. */
static bool   s_focus_pending;
static double s_focus_lat, s_focus_lon;

void app_maps_focus(double lat, double lon, const char *uas_id)
{
    snprintf(s_focus_id, sizeof s_focus_id, "%s", uas_id ? uas_id : "");
    s_focus_lat = lat;
    s_focus_lon = lon;
    s_focus_pending = true;
    if (s_stage) { s_lat = lat; s_lon = lon; s_focus_pending = false; s_followed = true; draw(); }
}

static void draw(void)
{
    if (!s_stage) return;

    int vw = lv_obj_get_width(s_stage);
    int vh = lv_obj_get_height(s_stage);
    if (vw <= 0 || vh <= 0) return;

    /* Anything still queued for a zoom level we have left is no longer wanted.
     * Zooming from 14 out to 5 walks through nine levels and each one queues a
     * screenful; nothing dropped them, so the worker went on fetching views
     * nobody was looking at, a quarter of a second apiece.
     *
     * The window is this level and the next, because that is exactly what the
     * download button queues -- a deliberate prefetch must survive a redraw. */
    svc_tiles_retain_zoom(s_zoom, s_zoom + 1);

    double cx = lon_to_tilex(s_lon, s_zoom);
    double cy = lat_to_tiley(s_lat, s_zoom);

    int px_per_tile = tile_screen_px();

    /* The tiles that actually touch the viewport, derived from its edges.
     *
     * This used to be a symmetric guess -- cols = vw/px + 2, then dx swept
     * -cols/2..+cols/2 -- which yields cols+1 values, not cols. In portrait
     * that asked for 25 tiles from a pool of 24, and since dy is the outer
     * loop the sweep ran out of slots partway through the LAST row: the map
     * drew fine except for a band of missing tiles along the bottom edge.
     * Computing the covering range instead means the count is what the screen
     * needs and nothing is left over to truncate. */
    double half_w = (double)vw / 2.0 / px_per_tile;
    double half_h = (double)vh / 2.0 / px_per_tile;
    int tx0 = (int)floor(cx - half_w), tx1 = (int)floor(cx + half_w);
    int ty0 = (int)floor(cy - half_h), ty1 = (int)floor(cy + half_h);

    int slot = 0;
    int missing = 0;
    for (int ty = ty0; ty <= ty1 && slot < POOL_MAX; ty++) {
        for (int tx_i = tx0; tx_i <= tx1 && slot < POOL_MAX; tx_i++) {
            int tx = tx_i;
            int n = 1 << s_zoom;
            if (ty < 0 || ty >= n) continue;
            tx = ((tx % n) + n) % n;                 /* wrap around the globe */

            /* Where this tile's top-left lands on screen. Position uses the
             * UNWRAPPED index and the lookup uses the wrapped one: they differ
             * only either side of the antimeridian, and using the wrapped index
             * for both put those tiles a whole world away from where they
             * belong. */
            int px = (int)lround((tx_i - cx) * px_per_tile) + vw / 2;
            int py = (int)lround((ty - cy) * px_per_tile) + vh / 2;

            tile_t *t = tile_get(s_zoom, tx, ty);
            if (!t) {
                missing++;
                svc_tiles_request(s_zoom, tx, ty);   /* no-op when offline */
                continue;
            }

            lv_obj_t *img = s_pool[slot];
            s_dsc[slot].header.magic = LV_IMAGE_HEADER_MAGIC;
            s_dsc[slot].header.cf = LV_COLOR_FORMAT_RGB565;
            s_dsc[slot].header.w = TILE_PX;
            s_dsc[slot].header.h = TILE_PX;
            s_dsc[slot].header.stride = TILE_PX * 2;
            s_dsc[slot].data = t->pixels;
            s_dsc[slot].data_size = t->len;
            lv_image_set_src(img, &s_dsc[slot]);
            /* LVGL scales an image around its pivot, and the default pivot is
             * the CENTRE -- so a tile blown up to fill the screen was drawn
             * 142 px up and left of where this code placed it, while the
             * position marker used the arithmetic. Pin the pivot to the corner
             * so "position" means the same thing for both. */
            lv_image_set_pivot(img, 0, 0);
            /* 256 in LVGL's fixed-point scale means 1:1. */
            lv_image_set_scale(img, (uint32_t)(256 * px_per_tile / TILE_PX));
            lv_obj_set_pos(img, px, py);
            lv_obj_remove_flag(img, LV_OBJ_FLAG_HIDDEN);
            slot++;
        }
    }
    for (int i = slot; i < POOL_MAX; i++) lv_obj_add_flag(s_pool[i], LV_OBJ_FLAG_HIDDEN);

    /* Own position marker, when the fix is on screen. */
    gnss_state_t st;
    svc_gnss_state(&st);
    if (st.valid) {
        double mx = lon_to_tilex(st.lon, s_zoom);
        double my = lat_to_tiley(st.lat, s_zoom);
        int px = (int)lround((mx - cx) * px_per_tile) + vw / 2;
        int py = (int)lround((my - cy) * px_per_tile) + vh / 2;
        lv_obj_set_pos(s_marker, px - 8, py - 8);
        lv_obj_remove_flag(s_marker, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_marker, LV_OBJ_FLAG_HIDDEN);
    }

    /* The overlay projects with the same numbers the tiles just used, so it
     * has to be invalidated by the same function that moved them. */
    if (s_air) lv_obj_invalidate(s_air);
    card_update();

    tiles_stats_t ts;
    svc_tiles_stats(&ts);
    if (missing > 0 && ts.pending > 0) lv_label_set_text_fmt(s_hint, "%s %d", T(M_FETCHING), ts.pending);
    else if (missing > 0)              lv_label_set_text(s_hint, T(M_NOTILES));
    /* "Waiting for a fix" is a statement about a receiver that is RUNNING.
     * With the receiver switched off nothing is waiting, and the chip in the
     * corner is what has something to say. */
    else if (!st.valid && svc_gnss_enabled())
                                       lv_label_set_text(s_hint, T(M_NOFIX));
    else                               lv_label_set_text(s_hint, "");
    /* Hidden rather than emptied: the plate above would otherwise sit on the
     * map as a small dark smudge with nothing in it. */
    const char *ht = lv_label_get_text(s_hint);
    if (ht != NULL && ht[0] != '\0') lv_obj_remove_flag(s_hint, LV_OBJ_FLAG_HIDDEN);
    else                             lv_obj_add_flag(s_hint, LV_OBJ_FLAG_HIDDEN);

    lv_label_set_text_fmt(s_zlabel, "z%d", s_zoom);
}

/* --- interaction --- */

/* How far the finger travelled while down. A map's whole interaction is
 * dragging, so "was that a tap?" cannot be answered by the press alone. */
static int32_t s_drag_px;

static void press_cb(lv_event_t *e) { (void)e; s_drag_px = 0; }

/* Tapping an aircraft makes the card about that one. With several overhead the
 * card could otherwise only ever describe whichever the Remote ID list handed
 * over, which is the case where knowing whose dot is whose matters most. */
static void tap_cb(lv_event_t *e)
{
    (void)e;
    if (s_drag_px > 10) return;          /* that was a pan, not a tap */
    lv_indev_t *indev = lv_indev_active();
    if (!indev || (s_hit_n == 0 && s_nhit_n == 0)) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);

    /* Nearest within a fingertip. The marker is 8-20 px across depending on
     * zoom, which is smaller than a finger, so the target is deliberately
     * larger than the dot. */
    const int32_t reach = 34;
    size_t best = 0;
    int32_t best_d2 = reach * reach + 1;
    for (size_t i = 0; i < s_hit_n; i++) {
        int32_t dx = p.x - s_hit[i].x, dy = p.y - s_hit[i].y;
        int32_t d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; best = i; }
    }

    /* Mesh nodes compete on the same distance rather than being checked only
     * when no aircraft matched: with a node and an aircraft near each other,
     * "whichever layer I wrote first" is not what the thumb meant. */
    size_t nbest = 0;
    int32_t nbest_d2 = reach * reach + 1;
    for (size_t i = 0; i < s_nhit_n; i++) {
        int32_t dx = p.x - s_nhit[i].x, dy = p.y - s_nhit[i].y;
        int32_t d2 = dx * dx + dy * dy;
        if (d2 < nbest_d2) { nbest_d2 = d2; nbest = i; }
    }

    if (best_d2 > reach * reach && nbest_d2 > reach * reach) {
        /* Empty map: that IS how you put the card away, the way it works on
         * every other map. A pan cannot reach here -- s_drag_px stopped it
         * above -- so this is a deliberate tap on nothing. */
        if (!card_covers(&p)) card_forget();
        return;
    }

    if (nbest_d2 < best_d2) {
        s_focus_node = s_nhit[nbest].num;
        s_focus_id[0] = '\0';              /* one card, one subject */
    } else {
        snprintf(s_focus_id, sizeof s_focus_id, "%s", s_hit[best].key);
        s_focus_node = 0;
    }
    os_haptic_tick();
    card_update();
}

static void drag_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t v;
    lv_indev_get_vect(indev, &v);
    s_drag_px += (v.x < 0 ? -v.x : v.x) + (v.y < 0 ? -v.y : v.y);
    if (v.x == 0 && v.y == 0) return;

    /* At zoom 0 the whole planet is on screen, so there is nowhere to pan to
     * and dragging only threw the view off centre. */
    if (s_zoom == 0) return;

    /* Screen pixels -> tile units -> degrees, at the size a tile is actually
     * drawn rather than its native 256. */
    int ppt = tile_screen_px();
    double scale = (double)(1 << s_zoom) * ppt;
    s_lon -= (double)v.x * 360.0 / scale;

    double cy = lat_to_tiley(s_lat, s_zoom) - (double)v.y / ppt;
    double n = M_PI - 2.0 * M_PI * cy / (1 << s_zoom);
    s_lat = 180.0 / M_PI * atan(0.5 * (exp(n) - exp(-n)));

    if (s_lon > 180.0) s_lon -= 360.0;
    if (s_lon < -180.0) s_lon += 360.0;
    s_followed = true;             /* the user took over; stop re-centring */
    (void)e;
    draw();
}

static void zoom_cb(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    int z = s_zoom + delta;
    if (z < ZOOM_MIN || z > ZOOM_MAX) return;
    s_zoom = z;
    draw();
}

static void gps_sheet_show(bool on)
{
    if (s_gpssheet == NULL) return;
    if (on) lv_obj_remove_flag(s_gpssheet, LV_OBJ_FLAG_HIDDEN);
    else    lv_obj_add_flag(s_gpssheet, LV_OBJ_FLAG_HIDDEN);
}

static void gps_on_cb(lv_event_t *e)
{
    (void)e;
    /* THE APP ASKS; THE SERVICE DECIDES WHAT THAT COSTS. This is the one place
     * a map is allowed to touch a receiver, and only because a person just
     * tapped a button that says so in words. Compare the aircraft layers,
     * which switch a DRAWING on and never a radio. */
    svc_gnss_set_enabled(true);
    svc_gnss_acquire();
    gps_sheet_show(false);
}

static void gps_dismiss_cb(lv_event_t *e) { (void)e; gps_sheet_show(false); }

/* Built once, hidden, and shown when somebody asks for the one thing the map
 * cannot do. Two buttons and no third option: turning it on is the answer, and
 * "not now" leaves the chip in the corner rather than hiding the offer. */
static void build_gps_sheet(void)
{
    s_gpssheet = lv_obj_create(s_stage);
    lv_obj_set_width(s_gpssheet, LV_PCT(92));
    lv_obj_set_height(s_gpssheet, LV_SIZE_CONTENT);
    lv_obj_align(s_gpssheet, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(s_gpssheet, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_gpssheet, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_gpssheet, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_gpssheet, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_gpssheet, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_gpssheet, 8, LV_PART_MAIN);
    lv_obj_remove_flag(s_gpssheet, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *h = lv_label_create(s_gpssheet);
    lv_label_set_text(h, T(M_GPS_OFF_TITLE));
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_text_color(h, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *b = lv_label_create(s_gpssheet);
    lv_label_set_text(b, T(M_GPS_OFF_BODY));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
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

    lv_obj_add_flag(s_gpssheet, LV_OBJ_FLAG_HIDDEN);
}

static void locate_cb(lv_event_t *e)
{
    (void)e;
    /* THE BUTTON ANSWERS INSTEAD OF IGNORING YOU. With the receiver off it has
     * no coordinates and never will until somebody switches it on, so this is
     * where that offer belongs -- at the moment somebody asks for the one
     * thing the map cannot do without it. */
    if (!svc_gnss_enabled()) { gps_sheet_show(true); return; }
    gnss_state_t st;
    svc_gnss_state(&st);
    if (!st.valid) return;
    s_lat = st.lat;
    s_lon = st.lon;
    draw();
}

static void prefetch_cb(lv_event_t *e)
{
    (void)e;
    if (!svc_tiles_online()) return;
    /* The visible area plus one level in — the pre-trip top-up that matters
     * when Remote ID later takes the radio and only the cache is left. */
    int vw = lv_obj_get_width(s_stage), vh = lv_obj_get_height(s_stage);
    for (int dz = 0; dz <= 1; dz++) {
        int z = s_zoom + dz;
        if (z > ZOOM_MAX) break;
        double cx = lon_to_tilex(s_lon, z), cy = lat_to_tiley(s_lat, z);
        int rx = (vw / TILE_PX / 2 + 1) << dz;
        int ry = (vh / TILE_PX / 2 + 1) << dz;
        svc_tiles_prefetch(z, (int)cx - rx, (int)cy - ry, (int)cx + rx, (int)cy + ry);
    }
}

static void tick(lv_timer_t *t)
{
    /* Keep the aircraft moving while the map is up. The service itself is
     * started at boot; this only drives its poll, and does not turn anything
     * on. */
    svc_scan_poll(lv_tick_get());

    (void)t;
    /* A DOWNLOAD LANDED, so what was absent may not be. This flag was computed
     * and thrown away; it is exactly the signal the miss table needs, and
     * without it a tile fetched while the map is open would never be looked
     * for again. */
    uint32_t gen = svc_tiles_generation();
    if (gen != s_seen_gen) miss_forget_all();
    s_seen_gen = gen;
    gnss_state_t st;
    svc_gnss_state(&st);
    /* THREE STATES, NOT TWO, now that the receiver being off is a state the
     * map is allowed to be in:
     *
     *   off        the chip explains, and the button is there but dimmed --
     *              it has an answer (the sheet), so hiding it would hide the
     *              only way back;
     *   on, no fix the button stays hidden. It genuinely cannot do anything
     *              yet and there is nothing to offer;
     *   fixed      the button appears and stays. A receiver that loses lock
     *              still has a last known position worth returning to, and a
     *              button that comes and goes under a thumb is worse than one
     *              that is briefly stale. */
    const bool gps_on = svc_gnss_enabled();
    if (s_gpschip != NULL) {
        if (gps_on) lv_obj_add_flag(s_gpschip, LV_OBJ_FLAG_HIDDEN);
        else        lv_obj_remove_flag(s_gpschip, LV_OBJ_FLAG_HIDDEN);
    }
    if (gps_on && s_gpssheet != NULL) gps_sheet_show(false);
    if (s_locate != NULL) {
        if (!gps_on) {
            lv_obj_remove_flag(s_locate, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_opa(s_locate, LV_OPA_40, LV_PART_MAIN);
        } else {
            lv_obj_set_style_text_opa(s_locate, LV_OPA_COVER, LV_PART_MAIN);
            if (st.valid) lv_obj_remove_flag(s_locate, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (st.valid && !s_followed) {      /* centre once, on the first fix */
        s_lat = st.lat;
        s_lon = st.lon;
        s_followed = true;
    }
    draw();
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
#define MAP_BTN         OS_CHIP_H                        /* 64, drawn           */
#define MAP_BTN_EXT     ((OS_ROW_MIN - MAP_BTN) / 2)     /* 16, -> 96 target    */
#define MAP_BTN_STEP    (OS_ROW_MIN + OS_TOUCH_GAP)      /* 112 between anchors */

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

/* --- the layers sheet --- */

static void layer_toggle_cb(lv_event_t *e)
{
    bool *flag = (bool *)lv_event_get_user_data(e);
    *flag = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    /* Only the drawing changes. Nothing here touches a radio or a service --
     * see the comment on s_show_air. */
    if (s_air)  lv_obj_invalidate(s_air);
    if (s_mesh) lv_obj_invalidate(s_mesh);
}

static void layers_cb(lv_event_t *e)
{
    (void)e;
    if (s_layers == NULL) return;
    if (lv_obj_has_flag(s_layers, LV_OBJ_FLAG_HIDDEN))
        lv_obj_remove_flag(s_layers, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_layers, LV_OBJ_FLAG_HIDDEN);
}

static void layer_row(lv_obj_t *parent, const char *label, uint32_t dot,
                      bool on, bool *flag)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *d = lv_obj_create(row);
    lv_obj_set_size(d, 12, 12);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(d, lv_color_hex(dot), LV_PART_MAIN);
    lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
    lv_obj_remove_flag(d, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, label);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_pad_left(l, 8, LV_PART_MAIN);

    lv_obj_t *sw = lv_switch_create(row);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, layer_toggle_cb, LV_EVENT_VALUE_CHANGED, flag);
}

static void build_layers_sheet(void)
{
    s_layers = lv_obj_create(s_stage);
    lv_obj_set_width(s_layers, 300);
    lv_obj_set_height(s_layers, LV_SIZE_CONTENT);
    /* BELOW the button column, not beside it. At 158 the sheet covered the
     * zoom and layers buttons in portrait -- including the very button that
     * closes it. 246 clears the third button's bottom edge. */
    lv_obj_align(s_layers, LV_ALIGN_TOP_RIGHT, -10, 246);
    lv_obj_set_style_bg_color(s_layers, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_layers, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_layers, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_layers, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_layers, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_layers, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_layers, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s_layers, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_layers, LV_OBJ_FLAG_HIDDEN);

    layer_row(s_layers, T(M_LYR_AIR),  0xe5484d, s_show_air,  &s_show_air);
    layer_row(s_layers, T(M_LYR_MESH), 0x2f9e44, s_show_mesh, &s_show_mesh);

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

    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    if (!board_sd_mounted()) { message(root, T(M_NOSD)); return; }
    check_tiles_present();

    /* With no cached tiles and no way to fetch any, zoom 14 is a grey void --
     * the only level we can actually draw is 0, where the tile baked into the
     * firmware is the whole planet. Start there instead of at nothing. */
    if (!s_have_tiles && !svc_tiles_online()) s_zoom = 0;

    s_stage = lv_obj_create(root);
    lv_obj_set_size(s_stage, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_stage, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_stage, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_stage, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_stage, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_stage, LV_OBJ_FLAG_CLICKABLE);
    /* Swallow gestures instead of letting them bubble to the shell. LVGL turns
     * a drag into an LV_EVENT_GESTURE on release and, with this flag set (it is
     * on by default), passes it up to the screen — where os_core reads a
     * rightward flick as "go back" and a downward one as "open the shade". So
     * panning the map west closed the map, and panning south opened the control
     * centre. On a full-screen pan surface every drag belongs to the map; the
     * nav bar's back button and the status bar's tap still reach both. */
    lv_obj_remove_flag(s_stage, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_stage, drag_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_stage, press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_stage, tap_cb, LV_EVENT_RELEASED, NULL);

    for (int i = 0; i < POOL_MAX; i++) {
        s_pool[i] = lv_image_create(s_stage);
        lv_obj_add_flag(s_pool[i], LV_OBJ_FLAG_HIDDEN);
    }

    s_marker = lv_obj_create(s_stage);
    lv_obj_set_size(s_marker, 16, 16);
    lv_obj_set_style_radius(s_marker, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_marker, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_marker, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_marker, 3, LV_PART_MAIN);
    lv_obj_remove_flag(s_marker, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_marker, LV_OBJ_FLAG_HIDDEN);

    /* Aircraft go above the tiles and the own-position marker, and below the
     * controls, so a zoom button is never hidden under a drone. */
    s_air = lv_obj_create(s_stage);
    lv_obj_set_size(s_air, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_air, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_air, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_air, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_air, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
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

    s_card = lv_obj_create(s_stage);
    lv_obj_set_width(s_card, LV_PCT(94));
    lv_obj_set_height(s_card, LV_SIZE_CONTENT);
    lv_obj_align(s_card, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(s_card, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_card, LV_OPA_90, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_card, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_card, 12, LV_PART_MAIN);
    lv_obj_remove_flag(s_card, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(s_card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *cl = lv_obj_create(s_card);
    lv_obj_set_height(cl, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(cl, 1);
    lv_obj_set_style_bg_opa(cl, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(cl, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cl, 0, LV_PART_MAIN);
    lv_obj_remove_flag(cl, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(cl, LV_FLEX_FLOW_COLUMN);

    s_card_title = lv_label_create(cl);
    lv_obj_set_style_text_color(s_card_title, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_long_mode(s_card_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_card_title, LV_PCT(100));
    s_card_sub = lv_label_create(cl);
    lv_obj_set_style_text_color(s_card_sub, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_card_sub, 3, LV_PART_MAIN);
    s_card_trk = lv_label_create(cl);
    lv_obj_set_style_text_color(s_card_trk, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_card_trk, 3, LV_PART_MAIN);

    /* Right-hand column: the signal, and the way back to everything the map
     * cannot show. Reaching the full detail otherwise meant Home, Remote ID,
     * find the row again — for the aircraft already named on screen. */
    lv_obj_t *cr = lv_obj_create(s_card);
    lv_obj_set_size(cr, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(cr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(cr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cr, 0, LV_PART_MAIN);
    /* Not clickable: a clickable container swallows the press meant for the
     * button inside it. */
    lv_obj_remove_flag(cr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(cr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_END);

    /* The X. Tapping the map off the card does the same thing, but that gesture
     * is invisible, and the card can arrive without anybody having tapped
     * anything -- app_remoteid hands an aircraft over and the map opens with it
     * already selected. Someone landing there needs a way out they can see. */
    lv_obj_t *cx = lv_button_create(cr);
    lv_obj_set_size(cx, 30, 30);
    os_touch_reach(cx, 30, 30);   /* §2: drawing stays, target reaches */
    lv_obj_set_style_bg_opa(cx, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(cx, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cx, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(cx, card_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *xl = lv_label_create(cx);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(xl, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_center(xl);

    s_card_rssi = lv_label_create(cr);
    lv_obj_set_style_text_color(s_card_rssi, lv_color_hex(0x3fb950), LV_PART_MAIN);

    s_card_go = lv_button_create(cr);
    lv_obj_set_size(s_card_go, LV_SIZE_CONTENT, OS_CHIP_H);
    lv_obj_set_ext_click_area(s_card_go, OS_CHIP_EXT);   /* it sits on the map */
    lv_obj_set_style_pad_hor(s_card_go, 12, LV_PART_MAIN);
    lv_obj_set_style_margin_top(s_card_go, 8, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_card_go, lv_color_hex(0x1f3b63), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_card_go, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_card_go, detail_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *gl = lv_label_create(s_card_go);
    lv_label_set_text(gl, T(M_DETAIL));
    lv_obj_set_style_text_font(gl, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(gl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
    lv_obj_center(gl);

    /* The node list has to be READ here. Maps draws from mesh_nodedb, and
     * nothing had loaded it unless somebody had already opened the Meshtastic
     * app — so the layer was empty on a fresh boot and looked like a mesh with
     * no nodes rather than a list nobody had opened. Found by looking at the
     * map, not by reading the code. Zero for the clock: the map has no business
     * pruning somebody's node list as a side effect of being opened. */
    mesh_nodedb_load(0);

    /* The mesh layer, above the tiles and below the controls. Its own canvas
     * rather than a branch inside draw_aircraft(): two layers that share a
     * draw callback share a redraw, and a mesh node moving would repaint every
     * aircraft track for nothing. */
    s_mesh = lv_obj_create(s_stage);
    lv_obj_remove_style_all(s_mesh);
    lv_obj_set_size(s_mesh, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(s_mesh, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_mesh, draw_mesh, LV_EVENT_DRAW_MAIN, NULL);

    /* controls */
    round_btn(s_stage, LV_SYMBOL_PLUS, zoom_cb, (void *)(intptr_t)1);
    lv_obj_align(lv_obj_get_child(s_stage, lv_obj_get_child_count(s_stage) - 1),
                 LV_ALIGN_TOP_RIGHT, -10, 10);
    round_btn(s_stage, LV_SYMBOL_MINUS, zoom_cb, (void *)(intptr_t)-1);
    lv_obj_align(lv_obj_get_child(s_stage, lv_obj_get_child_count(s_stage) - 1),
                 LV_ALIGN_TOP_RIGHT, -10, 10 + MAP_BTN_STEP);
    round_btn(s_stage, LV_SYMBOL_GPS, locate_cb, NULL);
    s_locate = lv_obj_get_child(s_stage, lv_obj_get_child_count(s_stage) - 1);
    lv_obj_align(s_locate, LV_ALIGN_BOTTOM_RIGHT, -10, -40);
    /* HIDDEN UNTIL THERE IS SOMEWHERE TO GO. Without a fix this button has no
     * coordinates to centre on, so it does nothing -- the same argument the
     * download button beside it already makes for itself. The tick below shows
     * it the moment a fix lands. */
    {
        gnss_state_t st0;
        svc_gnss_state(&st0);
        /* Only while the receiver is ON and has nothing yet. Switched off it
         * stays visible and dimmed -- see tick(). */
        if (svc_gnss_enabled() && !st0.valid)
            lv_obj_add_flag(s_locate, LV_OBJ_FLAG_HIDDEN);
    }
    /* Only when there is somewhere to download FROM. Offline — no URL set, or
     * downloading switched off — the button does nothing at all, and a control
     * that silently ignores you is worse than one that is not there. */
    if (svc_tiles_online())
        round_btn(s_stage, LV_SYMBOL_DOWNLOAD, prefetch_cb, NULL);
    s_prefetch = svc_tiles_online()
               ? lv_obj_get_child(s_stage, lv_obj_get_child_count(s_stage) - 1) : NULL;
    lv_obj_align(lv_obj_get_child(s_stage, lv_obj_get_child_count(s_stage) - 1),
                 LV_ALIGN_BOTTOM_RIGHT, -10, -(40 + MAP_BTN_STEP));

    round_btn(s_stage, LV_SYMBOL_LIST, layers_cb, NULL);
    lv_obj_align(lv_obj_get_child(s_stage, lv_obj_get_child_count(s_stage) - 1),
                 LV_ALIGN_TOP_RIGHT, -10, 10 + 2 * MAP_BTN_STEP);
    build_layers_sheet();

    s_zlabel = lv_label_create(s_stage);
    lv_obj_align(s_zlabel, LV_ALIGN_TOP_LEFT, 10, 10);
    lv_obj_set_style_text_color(s_zlabel, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_zlabel, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_zlabel, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_zlabel, 4, LV_PART_MAIN);
    lv_obj_set_style_radius(s_zlabel, 4, LV_PART_MAIN);

    /* THE SAME PLATE THE ATTRIBUTION ALREADY HAD.
     *
     * Pale gold on nothing is legible over the empty stage and invisible over
     * a rendered map, which is the only time the message matters -- "waiting
     * for a fix" printed across a village is a colour, not a sentence. The
     * label below this one solved it years ago; this is that solution. */
    s_hint = lv_label_create(s_stage);
    lv_obj_align(s_hint, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(0xf0d9a8), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_hint, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_hint, LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_hint, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_hint, 4, LV_PART_MAIN);
    lv_obj_set_style_radius(s_hint, 6, LV_PART_MAIN);
    lv_obj_add_flag(s_hint, LV_OBJ_FLAG_HIDDEN);   /* nothing to say yet */

    /* THE CHIP, which is the whole of the soft permission on screen.
     *
     * It is small, it is in a corner, and it does not go away on its own --
     * because unlike the hint above it is not describing a moment, it is
     * describing a setting. A banner across the map would cover the thing
     * somebody opened the app to look at; this says why there is no blue dot
     * and where to fix it, and costs one line of the corner to do it.
     *
     * Under the zoom plate rather than beside it, and MEASURED rather than
     * guessed -- the same reason the card lifts itself clear of the credit. */
    lv_obj_update_layout(s_zlabel);
    s_gpschip = lv_label_create(s_stage);
    lv_label_set_text(s_gpschip, T(M_NOGPS));
    lv_obj_align(s_gpschip, LV_ALIGN_TOP_LEFT, 10,
                 10 + lv_obj_get_height(s_zlabel) + 8);
    lv_obj_set_style_text_color(s_gpschip, lv_color_hex(0xf0b429), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_gpschip, lv_color_hex(0x241f12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_gpschip, LV_OPA_90, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_gpschip, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_gpschip, 5, LV_PART_MAIN);
    lv_obj_set_style_radius(s_gpschip, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    /* Tappable, and with the ext area §2 asks of anything under a thumb: the
     * chip is smaller than a target and is the most obvious thing to press
     * once you have read it. */
    lv_obj_add_flag(s_gpschip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_gpschip, MAP_BTN_EXT);
    lv_obj_add_event_cb(s_gpschip, locate_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_gpschip, LV_OBJ_FLAG_HIDDEN);   /* tick() decides */

    build_gps_sheet();

    /* ODbL: credit contributors whenever OSM-derived tiles are on screen. */
    lv_obj_t *attrib = lv_label_create(s_stage);
    lv_label_set_text(attrib, T(M_ATTRIB));
    lv_obj_align(attrib, LV_ALIGN_BOTTOM_LEFT, 6, -4);
    lv_obj_set_style_text_color(attrib, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    lv_obj_set_style_bg_color(attrib, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(attrib, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_pad_all(attrib, 3, LV_PART_MAIN);

    /* And now lift the card clear of it. ODbL requires the credit be VISIBLE,
     * and a card pinned 14 px from the bottom sat on top of it. Measured
     * rather than guessed: the credit is one line of a font that changes. */
    lv_obj_update_layout(attrib);
    s_card_off = lv_obj_get_height(attrib) + 10;
    lv_obj_align(s_card, LV_ALIGN_BOTTOM_MID, 0, -s_card_off);
    /* And the location sheet with it, for the same reason and by the same
     * measurement: the credit has to stay VISIBLE, and a sheet pinned to the
     * bottom sat on top of it. */
    if (s_gpssheet != NULL)
        lv_obj_align(s_gpssheet, LV_ALIGN_BOTTOM_MID, 0, -s_card_off);

    s_timer = lv_timer_create(tick, 1000, NULL);
    lv_obj_update_layout(root);
    draw();
}

static void on_destroy(void)
{
    if (s_timer) { lv_timer_delete(s_timer); s_timer = NULL; }
    svc_gnss_release();
    cache_clear();
    memset(s_dsc, 0, sizeof(s_dsc));
    memset(s_pool, 0, sizeof(s_pool));
    s_stage = s_marker = s_hint = s_zlabel = s_air = NULL;
    s_mesh = s_layers = NULL;
    /* The hit lists point at nothing now, and a focus kept across a close would
     * pop the card up over the next map the moment it was built. */
    s_hit_n = s_nhit_n = 0;
    s_focus_node = 0;
    s_card = s_locate = s_card_go = s_prefetch = NULL;
    s_hit_n = 0;
    s_card_off = 14;
    s_card = s_card_title = s_card_sub = s_card_trk = s_card_rssi = NULL;
    s_followed = false;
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
};

void app_maps_register(void) { os_app_register(&MAPS_APP); }
