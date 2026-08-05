/*
 * svc_tiles — fills the map's SD cache from the network, when there is one.
 *
 * Policy, deliberately conservative: nothing is downloaded until the user
 * supplies a tile URL. The default is empty, so out of the box Aether renders
 * only what is already on the card and touches no third-party service. See
 * docs/ROADMAP.md Phase 4 for why (tile usage policies are the operator's to
 * accept, not ours to assume).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TILES_URL_MAX 160
#define TILES_KEY_MAX 64
#define TILES_SRC_MAX 32

typedef struct {
    int pending;
    int done;
    int failed;
    int rejected;    /* fetched, but not JPEG — see below */
} tiles_stats_t;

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

/* Queue a missing tile. Ignored when offline, disabled, already queued, or
 * already on the card. */
void svc_tiles_request(int z, int x, int y);

/* Queue every tile of a rectangle — the pre-trip prefetch. Returns how many
 * were queued. */
int svc_tiles_prefetch(int z, int x0, int y0, int x1, int y1);

/* Throw away queued tiles for zoom levels outside [z_lo, z_hi]. Returns how
 * many went.
 *
 * The queue is fed by whatever is missing on screen, and zooming out from 14 to
 * 5 walks through nine levels, each of which queues a screenful. Nothing used
 * to remove them, so the worker went on fetching a view nobody was looking at —
 * at a quarter of a second per tile, that is minutes of somebody else's
 * bandwidth and a cardful of tiles for a zoom level already left behind.
 *
 * Only the caller knows what is still wanted, which is why the service cannot
 * do this by itself. A tile already being fetched is not interrupted: it is one
 * request, and cancelling mid-transfer buys nothing but a partial file. */
int svc_tiles_retain_zoom(int z_lo, int z_hi);

void     svc_tiles_stats(tiles_stats_t *out);
/* Bumps whenever a tile lands, so the map knows to redraw. */
uint32_t svc_tiles_generation(void);

#ifdef __cplusplus
}
#endif
