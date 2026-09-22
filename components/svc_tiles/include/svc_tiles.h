/*
 * svc_tiles — fills the map's SD cache from the network, when there is one.
 *
 * Wadamesh is the default provider. Missing tiles are downloaded only while
 * downloads are enabled, the network is connected and the SD cache is mounted.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TILES_DEFAULT_SOURCE "osm"
#define TILES_DEFAULT_URL "http://tiles.wadamesh.com/{z}/{x}/{y}.jpg"

#define TILES_URL_MAX 160
#define TILES_KEY_MAX 64
#define TILES_SRC_MAX 32

typedef struct {
    int pending;
    int active;      /* in flight right now, 0..TILES_WORKERS */
    int done;
    int failed;
    int rejected;    /* fetched, but not JPEG — see below */
} tiles_stats_t;

/* HOW MANY TILES ARE FETCHED AT ONCE.
 *
 * Two, and the ceiling is a policy one rather than a hardware one. The work per
 * tile is a socket read and a FAT write — the JPEG is decoded by the map, on
 * the other core — so the CPU was never the limit; what a second worker buys is
 * the round trip of one tile overlapped with the transfer of another, and
 * latency is what dominates here. Above two we would be a bulk client against a
 * tile server, which is the thing POLITE_MS exists to avoid being: OSM's usage
 * policy names two connections and everyone else's is stricter. The spacing
 * between REQUESTS stays global, so two workers do not silently halve it. */
#define TILES_WORKERS 2

void svc_tiles_init(void);

/* Preferences, persisted. */
bool        svc_tiles_enabled(void);
void        svc_tiles_set_enabled(bool on);
const char *svc_tiles_url(void);          /* template: {z} {x} {y} {apikey} */
void        svc_tiles_set_url(const char *tmpl);
const char *svc_tiles_apikey(void);
void        svc_tiles_set_apikey(const char *key);
const char *svc_tiles_source(void);       /* cache subdirectory */
void        svc_tiles_set_source(const char *name);

/* True when a usable network path exists and downloads are permitted. */
bool svc_tiles_online(void);

/* Queue a missing tile the map is trying to DRAW RIGHT NOW. Ignored when
 * offline, disabled, already queued, in flight, or already on the card.
 *
 * This goes to the FRONT of the queue, and when the queue is full it evicts
 * from the back. Both are deliberate. Panning queues a screenful per frame, so
 * a plain FIFO serves the view the finger has already left while the
 * visible one waits behind it — and the old code, worse, dropped the NEW
 * request when the queue filled, which is precisely the one on screen. Newest
 * first is the right policy for a queue fed by a viewport: the last thing asked
 * for is the thing being looked at. */
void svc_tiles_request(int z, int x, int y);

/* Queue every tile of a rectangle — the pre-trip prefetch. Returns how many
 * were queued.
 *
 * These go to the BACK, and they are sticky: a deliberate download survives the
 * viewport pruning below, and never displaces a tile that is on screen. */
int svc_tiles_prefetch(int z, int x0, int y0, int x1, int y1);

/* Throw away queued tiles that the viewport has left behind: anything outside
 * zoom [z, z+1], and anything outside the tile rectangle [x0,x1] x [y0,y1]
 * (given at zoom z; the level above is scaled by two). Prefetched tiles are
 * kept whatever the view does. Returns how many went.
 *
 * The queue is fed by whatever is missing on screen, and zooming out from 14 to
 * 5 walks through nine levels, each of which queues a screenful. Nothing used
 * to remove them, so the worker went on fetching a view nobody was looking at —
 * at a quarter of a second per tile, that is minutes of somebody else's
 * bandwidth and a cardful of tiles for a zoom level already left behind.
 *
 * Pruning by zoom alone left the other half of the same bug standing: PANNING
 * never changes the zoom, so a long drag filled the queue with tiles from
 * somewhere the map no longer shows and they were all still fetched.
 *
 * x is compared with the globe's wrap, so the caller passes the unwrapped
 * range its own arithmetic produced and does not have to think about the
 * antimeridian.
 *
 * Only the caller knows what is still wanted, which is why the service cannot
 * do this by itself. A tile already being fetched is not interrupted: it is one
 * request, and cancelling mid-transfer buys nothing but a partial file. */
int svc_tiles_retain_view(int z, int x0, int y0, int x1, int y1);

void     svc_tiles_stats(tiles_stats_t *out);
/* Bumps whenever a tile lands, so the map knows to redraw. */
uint32_t svc_tiles_generation(void);

#ifdef __cplusplus
}
#endif
