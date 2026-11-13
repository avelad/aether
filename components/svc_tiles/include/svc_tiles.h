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
 * Four from the default source, two from any other, and the ceiling is a
 * policy one rather than a hardware one. The work per tile is a socket read
 * and a FAT write — the JPEG is decoded by the map, on the other core — so
 * the CPU is not the limit; what more workers buy is round trips overlapped,
 * and latency is what dominates here: measured from a desktop against the
 * default source (behind Cloudflare) the first byte takes ~150 ms from an
 * edge cache and over a second on a miss, while connecting takes a few. The
 * default source is run for this firmware and takes four; eight did worse on
 * the V1. Any other server gets two: OSM's usage policy names two
 * connections and everyone else's is stricter. Request starts are 50 ms
 * apart across all workers (svc_tiles.c). Each worker keeps its connection
 * alive between tiles. */
#define TILES_WORKERS       4
#define TILES_WORKERS_OTHER 2

void svc_tiles_init(void);

/* Preferences, persisted. */
bool        svc_tiles_enabled(void);
void        svc_tiles_set_enabled(bool on);
/* Persisted opt-in: two extra tile rows around each visible edge, same zoom. */
bool        svc_tiles_extended(void);
void        svc_tiles_set_extended(bool on);
const char *svc_tiles_url(void);          /* template: {z} {x} {y} {apikey} */
void        svc_tiles_set_url(const char *tmpl);
const char *svc_tiles_apikey(void);
void        svc_tiles_set_apikey(const char *key);
const char *svc_tiles_source(void);       /* cache subdirectory */
void        svc_tiles_set_source(const char *name);

/* True when a usable network path exists and downloads are permitted. */
bool svc_tiles_online(void);

/* Queue a missing tile the map is trying to DRAW RIGHT NOW, after its own
 * read of the card found nothing: the worker does not look again. Ignored
 * when offline, disabled, already queued or in flight. Workers take the
 * visible job nearest the centre of the view retain_view() last kept.
 *
 * This goes to the FRONT of the queue, and when the queue is full it evicts
 * from the back. Both are deliberate. Panning queues a screenful per frame, so
 * a plain FIFO serves the view the finger has already left while the
 * visible one waits behind it — and dropping the NEW request when the queue
 * fills would drop precisely the one on screen. Newest
 * first is the right policy for a queue fed by a viewport: the last thing asked
 * for is the thing being looked at. */
void svc_tiles_request(int z, int x, int y);

/* Queue the two surrounding rings behind visible requests, nearest first.
 * Call after requesting visible tiles. Bounds are unwrapped, at zoom z.
 * The map never reads margin tiles, so the worker looks for each on the card
 * before fetching it; no SD scan on the UI task. */
void svc_tiles_request_margin(int z, int x0, int y0, int x1, int y1);

/* Throw away queued tiles that the viewport has left behind: anything outside
 * zoom z or the tile rectangle [x0,x1] x [y0,y1], enlarged by two when extended
 * downloading is enabled. Retained visible jobs precede the margin. Returns how
 * many went.
 *
 * The queue is fed by whatever is missing on screen, and zooming out from 14 to
 * 5 walks through nine levels, each of which queues a screenful. Left alone,
 * the worker would go on fetching a view nobody is looking at — at a quarter
 * of a second per tile, minutes of somebody else's bandwidth and a cardful of
 * tiles for a zoom level already left behind.
 *
 * Pruning by zoom alone is not enough: PANNING never changes the zoom, so a
 * long drag would fill the queue with tiles from somewhere the map does not
 * show, and they would all be fetched.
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

/* WHICH TILES LANDED, one by one.
 *
 * Every tile a download saves to the card is logged; one a worker finds
 * already there is not, because the map is reading it from the card anyway. The map reads the log with its own cursor and looks again for just
 * those tiles: forgetting everything it knew was absent put every missing
 * tile back through the card reader on each arrival, ahead of the one that
 * had arrived. Copies up to `cap` keys after `*cursor`, oldest first, and
 * advances it; 0 when nothing is new. -1 when the cursor fell further behind
 * than the log keeps: anything may have landed. */
typedef struct { int z, x, y; } tiles_key_t;
int svc_tiles_landed(uint32_t *cursor, tiles_key_t *out, int cap);

/* DOWNLOADED TILES, ALREADY DECODED, while a consumer wants them.
 *
 * With handoff on, a worker decodes each tile it saves (the hardware JPEG
 * decoder, 256 x 256 RGB565) and keeps the pixels for the map, which would
 * otherwise read the file it just wrote back off the card and decode it
 * again. Up to eight wait; an older one is dropped for a newer (the map then
 * reads it from the card, as it does for anything not handed over). Turning
 * handoff off frees what is waiting. take() moves the oldest out, and the
 * caller owns and frees the pixels (heap_caps/malloc); false when none. A
 * handed-over tile is still in the landed log. */
void svc_tiles_set_handoff(bool on);
bool svc_tiles_take_decoded(tiles_key_t *key, uint8_t **pixels, size_t *bytes);

/* Save the provider form before applying its live configuration. */
bool svc_tiles_set_provider(const char *url, const char *key);

#ifdef __cplusplus
}
#endif
