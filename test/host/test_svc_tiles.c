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

#include "../../components/svc_tiles/svc_tiles.c"

/* Wipe the service back to empty between cases. */
static void reset(void)
{
    lock();
    s_head = s_tail = s_len = 0;
    memset(s_busy, 0, sizeof s_busy);
    memset(&s_stats, 0, sizeof s_stats);
    unlock();
    if (s_work) while (xSemaphoreTake(s_work, 0) == pdTRUE) { }
}

static const job_t *at(int i) { return &s_queue[(s_head + i) % QUEUE_MAX]; }

static bool is(int i, int z, int x, int y)
{
    const job_t *j = at(i);
    return j->z == z && j->x == x && j->y == y;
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
    /* The last request is the view on screen now, so it leaves first. Under
     * the old FIFO this was 100 — the view the finger had already left. */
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
    for (int i = 0; i < QUEUE_MAX; i++) svc_tiles_request(14, i, 0);
    assert(s_len == QUEUE_MAX);
    assert(is(0, 14, QUEUE_MAX - 1, 0));
    assert(is(QUEUE_MAX - 1, 14, 0, 0));

    /* One more. The old code refused it — which is to say it refused the tile
     * the map was drawing, and kept 64 the map had left behind. */
    svc_tiles_request(14, 999, 0);
    assert(s_len == QUEUE_MAX);
    assert(is(0, 14, 999, 0));                 /* the arrival is next out */
    assert(is(QUEUE_MAX - 1, 14, 1, 0));       /* and x=0, the oldest, is gone */
    printf("  full queue evicts the oldest ok\n");
}

/* --- prefetch sits behind the screen and is sticky ------------------------ */

static void test_prefetch_is_background(void)
{
    reset();
    int n = svc_tiles_prefetch(14, 10, 10, 11, 11);
    assert(n == 4);
    assert(s_len == 4);
    svc_tiles_request(14, 500, 500);
    /* The viewport jumps the queue; the deliberate download waits. */
    assert(is(0, 14, 500, 500));
    assert(s_len == 5);

    /* And a prefetch does not shove a visible tile out to get in. */
    reset();
    for (int i = 0; i < QUEUE_MAX; i++) svc_tiles_request(14, i, 0);
    assert(svc_tiles_prefetch(9, 0, 0, 3, 3) == 0);
    assert(s_len == QUEUE_MAX);
    printf("  prefetch is background and yields ok\n");
}

/* --- the view prunes what it has left behind ------------------------------ */

static void test_retain_view(void)
{
    reset();
    svc_tiles_request(14, 100, 100);   /* inside  */
    svc_tiles_request(14, 900, 100);   /* panned away from */
    svc_tiles_request(5,  10,  10);    /* zoomed away from */
    svc_tiles_request(15, 201, 201);   /* one level in, inside */
    svc_tiles_request(15, 999, 999);   /* one level in, outside */
    svc_tiles_prefetch(3, 0, 0, 0, 0); /* deliberate: untouchable */
    assert(s_len == 6);

    int dropped = svc_tiles_retain_view(14, 99, 99, 101, 101);
    assert(dropped == 3);
    assert(s_len == 3);

    bool saw_view = false, saw_deep = false, saw_sticky = false;
    for (int i = 0; i < s_len; i++) {
        const job_t *j = at(i);
        if (j->z == 14 && j->x == 100) saw_view = true;
        if (j->z == 15 && j->x == 201) saw_deep = true;
        if (j->sticky && j->z == 3)    saw_sticky = true;
    }
    assert(saw_view && saw_deep && saw_sticky);

    /* PANNING IS THE CASE THAT USED TO SURVIVE PRUNING: same zoom throughout,
     * so a zoom-only filter kept every one of these. */
    reset();
    for (int x = 0; x < 20; x++) svc_tiles_request(14, x, 50);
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

    /* And the same rectangle one level in, where the negative edge is doubled:
     * x0 = -1 at z14 is -2 at z15, which wraps to the last two columns. */
    reset();
    const int n15 = 1 << 15;
    svc_tiles_request(15, n15 - 1, 99);   /* -1 at z15: inside */
    svc_tiles_request(15, 3, 99);         /*  3 at z15: outside [-2, 3]... just inside */
    svc_tiles_request(15, 4, 99);         /*  4 at z15: outside */
    svc_tiles_request(15, 500, 0);        /* and the top of the world, outside */
    assert(svc_tiles_retain_view(14, -1, 49, 1, 51) == 2);
    assert(s_len == 2);
    printf("  antimeridian wrap ok\n");
}

/* --- the wake-ups a worker is given --------------------------------------- */

static void test_wakeups(void)
{
    reset();
    for (int i = 0; i < 3; i++) svc_tiles_request(14, i, 7);
    assert(stub_sem_count(s_work) == 3);       /* one per queued tile */

    while (s_len < QUEUE_MAX) svc_tiles_request(14, 100 + s_len, 7);
    const int before = stub_sem_count(s_work);
    svc_tiles_request(14, 4242, 7);            /* adds one, evicts one */
    assert(stub_sem_count(s_work) == before);  /* so: no new work to wake for */
    printf("  wake-up accounting ok\n");
}

int main(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_work = xSemaphoreCreateCounting(QUEUE_MAX, 0);

    printf("svc_tiles queue:\n");
    test_newest_first();
    test_dedup();
    test_full_evicts_oldest();
    test_prefetch_is_background();
    test_retain_view();
    test_retain_view_wraps();
    test_wakeups();
    printf("svc_tiles: all ok\n");
    return 0;
}
