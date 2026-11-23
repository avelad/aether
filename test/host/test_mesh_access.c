/* Expected numbers are worked from Meshtastic v2.8.2 RadioInterface.cpp and
 * HopScalingModule.cpp, not obtained from the implementation under test. */
#include "mesh_access.h"
#include "mesh_air_policy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static mesh_cad_result_t verdict;
static unsigned charged, scans, canceled;
static bool budget_ok = true, polite = true;
static mesh_cad_result_t access_radio(void *ctx, const uint8_t *f, size_t n, uint32_t timeout)
{
    (void)ctx;
    assert(n == 3 && f[0] == 0xa5 && timeout == 1100);
    scans++;
    return verdict;
}
static bool budget(void *ctx, uint32_t air)
{
    (void)ctx;
    assert(air == 100);
    return budget_ok;
}
static bool routine(void *ctx)
{
    (void)ctx;
    return polite;
}
static void charge(void *ctx, uint32_t air)
{
    (void)ctx;
    charged += air;
}
static void cancel(void *ctx)
{
    (void)ctx;
    canceled++;
}
static const mesh_access_ops_t ops = {.access = access_radio,
    .budget = budget,
    .routine_allowed = routine,
    .charge = charge,
    .cancel_cad = cancel};
static const uint8_t frame[] = {0xa5, 2, 3};
static void tick(mesh_access_t *s, uint64_t now)
{
    mesh_access_tick(s, &ops, now, 0, 16, 0);
}
static mesh_access_job_t result(mesh_access_t *s, uint32_t token)
{
    mesh_access_job_t j;
    assert(mesh_access_result(s, token, &j, false));
    return j;
}
int main(void)
{
    assert(mesh_access_slot_ms(7, 62500, false) == 16);
    assert(mesh_access_slot_ms(12, 125000, false) == 155);
    assert(mesh_access_backoff_ms(100, 16, 255) == 4080);
    assert(mesh_access_backoff_ms(50, 16, 31) == 496);
    assert(mesh_access_ack_ms(100, 16, 0, 0) == 3096);
    assert(mesh_access_ack_ms(100, 16, 0, 3) == 12384);
    mesh_access_t s;
    mesh_access_init(&s);
    assert(!mesh_access_submit(&s, 0, frame, 3, 2, 100, 0));
    assert(mesh_access_submit(&s, 1, frame, 3, 3, 100, 0));
    assert(!mesh_access_submit(&s, 1, frame, 3, 3, 100, 0));
    verdict = MESH_CAD_BUSY;
    tick(&s, 0);
    assert(charged == 0 && result(&s, 1).state == MESH_ACCESS_BACKOFF);
    assert(mesh_access_wait_ms(&s, 0, 1000, true) == 16);
    assert(mesh_access_submit(&s, 2, frame, 3, 0, 100, 1));
    verdict = MESH_CAD_WAIT;
    tick(&s, 1);
    assert(result(&s, 2).state == MESH_ACCESS_CAD && charged == 0);
    assert(mesh_access_wait_ms(&s, 1, 1000, true) == 5);
    tick(&s, 2);
    assert(charged == 0);
    /* RX detected during CAD returns to backoff, consumes no attempt/airtime. */
    verdict = MESH_CAD_BUSY;
    tick(&s, 3);
    assert(charged == 0);
    verdict = MESH_CAD_STARTED;
    tick(&s, 19);
    assert(charged == 100 && result(&s, 2).transmitted);
    assert(mesh_access_wait_ms(&s, 20, 1000, true) == 1000);
    assert(mesh_access_wait_ms(&s, 20, 50, false) == 5);
    tick(&s, 200);
    assert(charged == 100); /* no double start while TX */
    mesh_access_complete(&s, true);
    mesh_access_job_t j;
    assert(mesh_access_result(&s, 2, &j, true) && j.state == MESH_ACCESS_SENT);
    assert(!mesh_access_result(&s, 2, &j, true)); /* exactly once */
    mesh_access_complete(&s, true);
    assert(charged == 100);
    verdict = MESH_CAD_FAULT;
    tick(&s, 201);
    assert(result(&s, 1).state == MESH_ACCESS_BACKOFF && charged == 100);
    tick(&s, 120000);
    assert(result(&s, 1).state == MESH_ACCESS_EXPIRED);
    assert(mesh_access_result(&s, 1, &j, true));
    /* Regional budget is checked immediately before access, not on enqueue. */
    assert(mesh_access_submit(&s, 3, frame, 3, 2, 100, 120000));
    budget_ok = false;
    unsigned before = scans;
    tick(&s, 120000);
    assert(result(&s, 3).state == MESH_ACCESS_DUTY && scans == before && charged == 100);
    mesh_access_result(&s, 3, NULL, true);
    budget_ok = true;
    assert(mesh_access_submit(&s, 4, frame, 3, 3, 100, 120001));
    polite = false;
    tick(&s, 120001);
    assert(scans == before);
    assert(mesh_access_submit(&s, 5, frame, 3, 0, 100, 120002));
    verdict = MESH_CAD_STARTED;
    tick(&s, 120002);
    assert(charged == 200);
    mesh_access_complete(&s, false);
    assert(result(&s, 5).state == MESH_ACCESS_FAILED && result(&s, 5).transmitted);
    mesh_access_result(&s, 5, NULL, true);
    polite = true;
    verdict = MESH_CAD_WAIT;
    tick(&s, 130001);
    assert(mesh_access_withdraw(&s, &ops, 4) && canceled == 1);
    assert(result(&s, 4).state == MESH_ACCESS_CANCELED);
    mesh_access_result(&s, 4, NULL, true);
    assert(mesh_access_submit(&s, 6, frame, 3, 2, 100, 140000));
    verdict = MESH_CAD_STARTED;
    tick(&s, 140000);
    assert(!mesh_access_withdraw(&s, &ops, 6)); /* cannot cut an RF frame */
    mesh_access_cancel(&s, &ops);
    assert(result(&s, 6).state == MESH_ACCESS_CANCELED && result(&s, 6).transmitted);
    mesh_access_complete(&s, true);
    assert(result(&s, 6).state == MESH_ACCESS_CANCELED);

    mesh_air_policy_t p;
    mesh_air_policy_init(&p, 0, 0);
    assert(mesh_air_policy_hops(&p, 3, true) == 3); /* cold start */
    /* Forty nodes one hop away, forty two hops away. At >=25% utilization,
     * the 40-node walk cannot extend into an 80-node total (ceiling is 50). */
    for (unsigned i = 1; i <= 80; i++) {
        mesh_air_policy_heard(&p, i, i <= 40 ? 1 : 2);
    }
    for (unsigned t = 10000; t <= 3600000; t += 10000) {
        mesh_air_policy_tick(&p, t, 100);
    }
    assert(p.congested && p.warm && p.estimated_nodes == 80);
    assert(mesh_air_policy_hops(&p, 3, true) == 1);
    assert(mesh_air_policy_hops(&p, 0, true) == 0);
    assert(mesh_air_policy_hops(&p, 3, false) == 3);
    /* Density alone must not lower hops. */
    mesh_air_policy_t quiet;
    mesh_air_policy_init(&quiet, 0, 0);
    for (unsigned i = 1; i <= 80; i++) {
        mesh_air_policy_heard(&quiet, i, 1);
    }
    for (unsigned t = 10000; t <= 3600000; t += 10000) {
        mesh_air_policy_tick(&quiet, t, 0);
    }
    assert(!quiet.congested && mesh_air_policy_hops(&quiet, 3, true) == 3);
    for (uint64_t t = 3610000; t <= 7200000; t += 10000) {
        mesh_air_policy_tick(&p, t, 0);
    }
    assert(!p.congested && mesh_air_policy_hops(&p, 3, true) == 2); /* gradual recovery */
    mesh_air_policy_tick(&p, 15ULL * 3600000, 0);
    assert(!p.warm && mesh_air_policy_hops(&p, 3, true) == 3);
    /* SFNarrow: 10 nodes over 40, 2^7/(62.5*100)=0.02048 per node. */
    assert(mesh_air_policy_interval(1800, 50, 7, 62500, true) == 2168);
    assert(mesh_air_policy_interval(1800, 500, 7, 62500, false) == 1800);
    assert(mesh_air_policy_polite(24.9f, 179999, 360000, true));
    assert(!mesh_air_policy_polite(25, 0, 360000, true));
    assert(!mesh_air_policy_polite(0, 180000, 360000, true));
    puts("mesh access: contention, priorities, faults, cancellation, timing and adaptation passed");
    return 0;
}
