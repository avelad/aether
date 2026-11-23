/*
 * The tile download queue's POLICY, which is the whole of what changed when
 * panning stopped being served last.
 *
 * White-box on purpose: the only way out of the queue is a worker task, and
 * what these tests are about is the ORDER things would leave in. Including the
 * translation unit gives the ring itself, which is what is under test.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static unsigned card_lookups;
static int counted_stat(const char *path, struct stat *out)
{
    card_lookups++;
    return stat(path, out);
}
#define stat(path, out) counted_stat(path, out)

#include "../../components/svc_tiles/svc_tiles.c"
#undef stat

/* Wipe the service back to empty between cases. */
static void reset(void)
{
    lock();
    s_head = s_len = 0;
    s_extended = false;
    s_margin.valid = false;
    memset(s_busy, 0, sizeof s_busy);
    memset(&s_stats, 0, sizeof s_stats);
    unlock();
    if (s_work) {
        while (xSemaphoreTake(s_work, 0) == pdTRUE) {
        }
    }
}

static const job_t *at(int i)
{
    return &s_queue[(s_head + i) % QUEUE_MAX];
}

static bool is(int i, int z, int x, int y)
{
    const job_t *j = at(i);
    return j->z == z && j->x == x && j->y == y;
}

static void test_request_does_not_scan_card(void)
{
    reset();
    card_lookups = 0;
    svc_tiles_request(14, 1, 2);
    assert(s_len == 1 && card_lookups == 0);
    /* The worker still has the same JPEG/PNG check before a network fetch. */
    (void)tile_on_card(14, 1, 2);
    assert(card_lookups == 2);
    printf("  input-side requests defer card scans to the worker ok\n");
}

/* --- the visible tile is served first ------------------------------------- */

static void test_newest_first(void)
{
    reset();
    /* Three redraws' worth, oldest asked for first. */
    svc_tiles_request(14, 100, 200);
    svc_tiles_request(14, 101, 200);
    svc_tiles_request(14, 102, 200);
    assert(s_len == 3);
    /* The last request is the view on screen now, so it leaves first. A FIFO
     * would answer 100 — the view the finger has already left. */
    assert(is(0, 14, 102, 200));
    assert(is(1, 14, 101, 200));
    assert(is(2, 14, 100, 200));
    printf("  newest-first ordering ok\n");
}

static void test_dedup(void)
{
    reset();
    svc_tiles_request(14, 1, 1);
    svc_tiles_request(14, 1, 1);
    assert(s_len == 1);

    /* And against a tile a worker is already fetching: the map re-requests
     * every miss on every redraw, and a redraw lands mid-download. */
    lock();
    s_active[0] = (job_t){14, 9, 9, false};
    s_busy[0] = true;
    unlock();
    svc_tiles_request(14, 9, 9);
    assert(s_len == 1);
    printf("  duplicate and in-flight suppression ok\n");
}

/* --- a full queue drops the oldest, never the arrival --------------------- */

static void test_full_evicts_oldest(void)
{
    reset();
    for (int i = 0; i < QUEUE_MAX; i++) {
        svc_tiles_request(14, i, 0);
    }
    assert(s_len == QUEUE_MAX);
    assert(is(0, 14, QUEUE_MAX - 1, 0));
    assert(is(QUEUE_MAX - 1, 14, 0, 0));

    /* One more. Refusing it would refuse the tile the map is drawing, and keep
     * a full queue the map has left behind. */
    svc_tiles_request(14, 999, 0);
    assert(s_len == QUEUE_MAX);
    assert(is(0, 14, 999, 0));                 /* the arrival is next out */
    assert(is(QUEUE_MAX - 1, 14, 1, 0));       /* and x=0, the oldest, is gone */
    printf("  full queue evicts the oldest ok\n");
}

/* --- the view prunes what it has left behind ------------------------------ */

static void test_retain_view(void)
{
    reset();
    svc_tiles_request(14, 100, 100);   /* inside  */
    svc_tiles_request(14, 900, 100);   /* panned away from */
    svc_tiles_request(5, 10, 10);    /* zoomed away from */
    svc_tiles_request(15, 201, 201);   /* one level in, inside */
    svc_tiles_request(15, 999, 999);   /* one level in, outside */
    assert(s_len == 5);

    int dropped = svc_tiles_retain_view(14, 99, 99, 101, 101);
    assert(dropped == 4);
    assert(s_len == 1);

    assert(is(0, 14, 100, 100));

    /* PANNING IS THE CASE A ZOOM-ONLY FILTER MISSES: same zoom throughout,
     * so it would keep every one of these. */
    reset();
    for (int x = 0; x < 20; x++) {
        svc_tiles_request(14, x, 50);
    }
    assert(svc_tiles_retain_view(14, 17, 49, 19, 51) == 17);
    assert(s_len == 3);
    printf("  view pruning by rectangle and zoom ok\n");
}

/* The map's x arithmetic is unwrapped and the queue's is wrapped; either side
 * of the antimeridian those disagree, and the tiles on screen would be pruned
 * the instant they were queued. */
static void test_retain_view_wraps(void)
{
    reset();
    const int n = 1 << 14;
    svc_tiles_request(14, 0, 50);       /* what the map wrapped x=16384 into */
    svc_tiles_request(14, n - 1, 50);   /* ... and x=-1 */
    svc_tiles_request(14, 8000, 50);    /* half a world away */
    assert(svc_tiles_retain_view(14, -1, 49, 1, 51) == 1);
    assert(s_len == 2);

    /* A negative y edge at the north pole still retains valid visible tiles. */
    reset();
    svc_tiles_request(14, 0, 0);
    svc_tiles_request(14, n - 1, 1);
    svc_tiles_request(14, 0, 2);
    svc_tiles_request(15, 0, 0);       /* a zoom level no longer visible */
    assert(svc_tiles_retain_view(14, -1, -1, 1, 1) == 2);
    assert(s_len == 2);
    printf("  antimeridian wrap ok\n");
}

/* --- the wake-ups a worker is given --------------------------------------- */

static void test_wakeups(void)
{
    reset();
    for (int i = 0; i < 3; i++) {
        svc_tiles_request(14, i, 7);
    }
    assert(stub_sem_count(s_work) == 3);       /* one per queued tile */

    while (s_len < QUEUE_MAX) {
        svc_tiles_request(14, 100 + s_len, 7);
    }
    const int before = stub_sem_count(s_work);
    svc_tiles_request(14, 4242, 7);            /* adds one, evicts one */
    assert(stub_sem_count(s_work) == before);  /* so: no new work to wake for */
    printf("  wake-up accounting ok\n");
}

/* Known bounds: 4x6 visible tiles plus two rings form exactly 8x10. */
static void test_extended_area(void)
{
    reset();
    assert(QUEUE_MAX == 128);
    assert(!svc_tiles_extended());
    svc_tiles_request_margin(14, 10, 20, 13, 25);
    assert(s_len == 0);
    svc_tiles_set_extended(true);
    for (int y = 20; y <= 25; ++y) {
        for (int x = 10; x <= 13; ++x) {
            svc_tiles_request(14, x, y);
        }
    }
    svc_tiles_request_margin(14, 10, 20, 13, 25);
    assert(s_len == 80);
    for (int y = 18; y <= 27; ++y) {
        for (int x = 8; x <= 15; ++x) {
            int count = 0;
            for (int i = 0; i < s_len; ++i) {
                if (is(i, 14, x, y)) {
                    ++count;
                }
            }
            assert(count == 1);
        }
    }
    for (int i = 0; i < 80; ++i) {
        const job_t *j = at(i);
        assert(j->background == (i >= 24));
        if (i >= 24 && i < 48) {
            assert(j->x >= 9 && j->x <= 14 && j->y >= 19 && j->y <= 26);
        }
    }
    /* Repainting the same view neither duplicates nor restarts finished work. */
    svc_tiles_request_margin(14, 10, 20, 13, 25);
    assert(s_len == 80);
    s_head = s_len = 0;
    svc_tiles_request_margin(14, 10, 20, 13, 25);
    assert(s_len == 0);
    printf("  extended 8x10 coverage, nearest-first and repaint stability ok\n");
}

static void test_margin_priority_and_pruning(void)
{
    reset();
    svc_tiles_set_extended(true);
    svc_tiles_request_margin(14, 10, 20, 13, 25);
    assert(s_len == 56);
    svc_tiles_request(14, 8, 18); /* outer-ring tile becomes visible */
    assert(s_len == 56 && is(0, 14, 8, 18) && !at(0)->background);
    svc_tiles_request(14, 10, 20);
    assert(is(0, 14, 10, 20) && !at(0)->background);
    svc_tiles_retain_view(14, 8, 18, 11, 23);
    bool background_seen = false;
    for (int i = 0; i < s_len; ++i) {
        const job_t *j = at(i);
        assert(j->x >= 6 && j->x <= 13 && j->y >= 16 && j->y <= 25);
        if (j->background) {
            background_seen = true;
        } else {
            assert(!background_seen);
        }
    }
    svc_tiles_set_extended(false);
    svc_tiles_retain_view(14, 8, 18, 11, 23);
    for (int i = 0; i < s_len; ++i) {
        const job_t *j = at(i);
        assert(!j->background && j->x >= 8 && j->x <= 11 && j->y >= 18 && j->y <= 23);
    }
    int before = s_len;
    assert(svc_tiles_retain_view(15, 8, 18, 11, 23) == before);
    assert(s_len == 0);
    printf("  visible promotion, pan, disabling and zoom pruning ok\n");
}

static void test_margin_yields_to_full_queue(void)
{
    reset();
    svc_tiles_set_extended(true);
    for (int x = 0; x < QUEUE_MAX; ++x) {
        svc_tiles_request(14, x, 50);
    }
    svc_tiles_request_margin(14, 10, 20, 13, 25);
    assert(s_len == QUEUE_MAX);
    for (int i = 0; i < s_len; ++i) {
        assert(!at(i)->background && at(i)->y == 50);
        assert(at(i)->x == QUEUE_MAX - 1 - i);
    }
    assert(!s_margin.valid); /* retry scheduling when space becomes available */
    printf("  full queue preserves visible requests ahead of margin ok\n");
}

static void test_margin_world_edges(void)
{
    reset();
    svc_tiles_set_extended(true);
    svc_tiles_request(2, 0, 0);
    svc_tiles_request_margin(2, 0, 0, 0, 0);
    /* Four wrapped columns, three valid rows at the north pole. */
    assert(s_len == 12);
    for (int y = 0; y <= 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            int count = 0;
            for (int i = 0; i < s_len; ++i) {
                if (is(i, 2, x, y)) {
                    ++count;
                }
            }
            assert(count == 1);
        }
    }
    reset();
    svc_tiles_set_extended(true);
    svc_tiles_request(0, 0, 0);
    svc_tiles_request_margin(0, 0, 0, 0, 0);
    assert(s_len == 1);
    printf("  margin wraps longitude, clips poles and deduplicates low zoom ok\n");
}

/* --- the landed-tile log ---------------------------------------------------- */

static void land(int z, int x, int y)
{
    lock();
    landed(&(job_t){z, x, y, false});
    unlock();
}

static void test_landed_log(void)
{
    lock();
    s_landed_count = 0;
    unlock();
    uint32_t cursor = 0;
    tiles_key_t out[4];
    assert(svc_tiles_landed(&cursor, out, 4) == 0);

    /* Oldest first, in batches of the caller's size, each key exactly once. */
    land(14, 1, 2);
    land(14, 3, 4);
    land(15, 5, 6);
    assert(svc_tiles_landed(&cursor, out, 2) == 2);
    assert(out[0].z == 14 && out[0].x == 1 && out[0].y == 2);
    assert(out[1].z == 14 && out[1].x == 3 && out[1].y == 4);
    assert(svc_tiles_landed(&cursor, out, 2) == 1);
    assert(out[0].z == 15 && out[0].x == 5 && out[0].y == 6);
    assert(svc_tiles_landed(&cursor, out, 2) == 0);

    /* A reader exactly LANDED_MAX behind still gets every key; one more and
     * it is told to look at everything, then carries on from the present. */
    for (int i = 0; i < LANDED_MAX; i++) {
        land(16, i, 0);
    }
    int seen = 0, n;
    while ((n = svc_tiles_landed(&cursor, out, 4)) > 0) {
        for (int i = 0; i < n; i++) {
            assert(out[i].x == seen + i);
        }
        seen += n;
    }
    assert(n == 0 && seen == LANDED_MAX);
    for (int i = 0; i < LANDED_MAX + 1; i++) {
        land(17, i, 0);
    }
    assert(svc_tiles_landed(&cursor, out, 4) == -1);
    assert(svc_tiles_landed(&cursor, out, 4) == 0);
    land(18, 7, 8);
    assert(svc_tiles_landed(&cursor, out, 4) == 1 && out[0].z == 18 && out[0].x == 7);
    printf("  the landed log hands each tile over once, in order, and flags overflow ok\n");
}

/* --- which job a worker takes ---------------------------------------------- */

static void test_next_job_nearest_centre(void)
{
    reset();
    /* View z14 x 10..14, y 20..24: centre at (12.5, 22.5). Requests arrive in
     * card order, corners first. */
    svc_tiles_retain_view(14, 10, 20, 14, 24);
    svc_tiles_request(14, 10, 20);
    svc_tiles_request(14, 14, 24);
    svc_tiles_request(14, 12, 22);   /* the centre cell */
    svc_tiles_request(14, 11, 21);
    lock();
    int pick = next_job();
    unlock();
    assert(is(pick, 14, 12, 22));

    /* Background jobs wait behind every visible one, whatever their place. */
    reset();
    svc_tiles_retain_view(14, 10, 20, 14, 24);
    lock();
    s_queue[0] = (job_t){14, 12, 22, true};
    s_queue[1] = (job_t){14, 10, 20, false};
    s_head = 0;
    s_len = 2;
    pick = next_job();
    unlock();
    assert(pick == 1);

    /* Across the antimeridian, the short way round: at z3 (8 columns) a view
     * of x 7..8 is centred on the seam, so column 0 is next to it and
     * column 4 is the far side of the globe. */
    reset();
    svc_tiles_retain_view(3, 7, 2, 8, 3);
    svc_tiles_request(3, 0, 2);
    svc_tiles_request(3, 4, 2);
    lock();
    pick = next_job();
    unlock();
    assert(is(pick, 3, 0, 2));
    printf("  workers take the visible job nearest the centre, the short way round ok\n");
}

/* --- kept-alive connections ----------------------------------------------- */

extern unsigned stub_http_closes;

static void test_idle_connection_closes(void)
{
    s_client[0] = (esp_http_client_handle_t)1;   /* any handle: the stub ignores it */
    s_open[0] = true;
    s_used_ms[0] = 1000;
    const unsigned before = stub_http_closes;
    client_rest(0, 1000 + CONN_REST_MS - 1);
    assert(stub_http_closes == before && s_open[0]);       /* still reusable */
    client_rest(0, 1000 + CONN_REST_MS);
    assert(stub_http_closes == before + 1 && !s_open[0]);  /* rested: closed */
    client_rest(0, 1000 + 10 * CONN_REST_MS);
    assert(stub_http_closes == before + 1);                 /* closed once */
    /* Inside TCP keepalive's abort horizon: 5 s idle + 3 probes x 5 s. */
    assert(CONN_REST_MS < (5 + 3 * 5) * 1000);
    s_client[0] = NULL;
    printf("  an idle connection closes before keepalive can abort it ok\n");
}

int main(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_work = xSemaphoreCreateCounting(QUEUE_MAX, 0);

    printf("svc_tiles queue:\n");
    test_request_does_not_scan_card();
    test_newest_first();
    test_dedup();
    test_full_evicts_oldest();
    test_retain_view();
    test_retain_view_wraps();
    test_wakeups();
    test_extended_area();
    test_margin_priority_and_pruning();
    test_margin_world_edges();
    test_margin_yields_to_full_queue();
    test_landed_log();
    test_next_job_nearest_centre();
    test_idle_connection_closes();
    printf("svc_tiles: all ok\n");
    return 0;
}
