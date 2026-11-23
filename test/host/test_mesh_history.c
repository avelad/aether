/* Expectations use the independent wire fixture and elapsed-time arithmetic,
 * not values printed by the checkpoint implementation. */
#include "mesh_history.h"
#include "mesh_pkc.h"
#include "mbedtls/sha256.h"
#include "fixtures/mesh_history_vectors.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static mesh_history_t cache, decoded;
static mesh_router_t router;
static mesh_air_policy_t policy;
static uint8_t bytes[MESH_HISTORY_MAX], key[32];
static const uint64_t epoch = 1704067300;

static void fixture(void)
{
    assert(mesh_history_decode(HISTORY_VECTOR, sizeof HISTORY_VECTOR, &cache));
    mesh_history_entry_t *e = &cache.entries[0];
    assert(e->occupied && e->saved_utc == epoch && e->phase_ms == 1800000);
    assert(e->has_anchor && e->latitude == 404160000 && e->longitude == -36920000);
    assert(e->seed == 0x1234 && e->count == 2 && e->route_count == 1);
    assert(e->records[0] == 0x00091234 && e->records[1] == 0x80025678);
    assert(e->routes[0].expires_utc == epoch + 600);
    for (unsigned i = 0; i < 32; i++) {
        assert(e->key[i] == i);
    }
    memcpy(key, e->key, 32);
    size_t size = mesh_history_encode(&cache, bytes, sizeof bytes);
    assert(size == sizeof HISTORY_VECTOR && !memcmp(bytes, HISTORY_VECTOR, size));

    mesh_router_init(&router, 0xaa11);
    assert(mesh_history_restore(e, epoch + 599, 0, &router, &policy));
    assert(policy.restored && !policy.warm && !policy.congested && policy.smoothed_util == 0);
    assert(router.routes[0].candidate && !router.neighbors[0].peer && !router.route_tx[0].id);
    mesh_history_capture(&decoded, key, &router, &policy, epoch + 599, 0, false, 0, 0);
    assert(decoded.entries[0].routes[0].expires_utc == epoch + 600); /* No TTL renewal. */
    mesh_router_init(&router, 0xaa11);
    assert(mesh_history_restore(e, epoch + 600, 0, &router, &policy) && !router.routes[0].peer);
    assert(!mesh_history_restore(e, epoch - 1, 0, &router, &policy));
    assert(!mesh_history_restore(e, epoch + 13 * 3600, 0, &router, &policy));
    assert(!mesh_history_restore(e, 0, 0, &router, &policy));

    /* 30-minute saved phase + 30-minute downtime crosses one hour. Bit 0
     * becomes bit 1; the 12-hour-old bit leaves the 13-hour window. */
    assert(mesh_history_restore(e, epoch + 1800, 0, &router, &policy));
    assert(policy.count == 1 && policy.records[0] == 0x00111234 && policy.hour_ms == 0);
    assert(mesh_history_restore(e, epoch + 1799, 0, &router, &policy));
    assert(policy.count == 2);
    mesh_air_policy_tick(&policy, 1000, 0); /* Hour began before monotonic zero. */
    assert(policy.records[0] == 0x00111234 && !(policy.records[1] >> 19));
    /* Checkpoint just after an hour boundary, before the next policy tick:
     * retain absolute sample age even though the live bitmap has not rolled. */
    mesh_air_policy_init(&policy, 0, 0x1234);
    policy.count = 2;
    policy.records[0] = 0x00091234;
    policy.records[1] = 0x80025678;
    mesh_history_capture(&decoded, key, &router, &policy, epoch + 3601, 3601000, false, 0, 0);
    assert(decoded.entries[0].count == 1 && decoded.entries[0].records[0] == 0x00111234);
    assert(decoded.entries[0].phase_ms == 1000 && policy.records[0] == 0x00091234);
}

static void candidates(void)
{
    mesh_header_t relay = {.from = 0xcc33, .hop_start = 3, .hop_limit = 3, .relay_node = 0x33};
    mesh_router_init(&router, 0xaa11);
    assert(mesh_router_restore_route(&router, 0xbb22, 0xcc33, 600, false, 0));
    assert(!mesh_router_next_hop(&router, 0xbb22, 0));
    mesh_router_neighbor(&router, &relay, 1);
    assert(!mesh_router_next_hop(&router, 0xbb22, 1)); /* GPS/location gate. */
    router.candidate_location_ok = true;
    assert(!mesh_router_next_hop(&router, 0xbb22, 121)); /* Not fresh enough. */
    mesh_router_neighbor(&router, &relay, 122);
    assert(mesh_router_next_hop(&router, 0xbb22, 122) == 0x33);
    assert(!mesh_router_next_hop(&router, 0xbb22, 122)); /* One probe only. */
    mesh_air_policy_init(&policy, 122000, 0);
    mesh_history_capture(&decoded, key, &router, &policy, epoch + 122, 122000, true, 404160000, -36920000);
    assert(decoded.entries[0].routes[0].probed);
    mesh_router_init(&router, 0xaa11);
    assert(mesh_history_restore(&decoded.entries[0], epoch + 123, 0, &router, &policy));
    router.candidate_location_ok = true;
    mesh_router_neighbor(&router, &relay, 0);
    assert(!mesh_router_next_hop(&router, 0xbb22, 0)); /* Reboot cannot repeat probe. */
    /* An independently confirmed new transmission can replace the candidate. */
    const uint8_t cipher[] = {0x91, 0x82, 0x73};
    mesh_header_t tx = {
        .from = 0xaa11, .to = 0xbb22, .id = 100, .hop_start = 3, .hop_limit = 3, .channel = 0x20};
    mesh_header_t ack = {.from = 0xbb22, .to = 0xaa11, .hop_start = 3, .hop_limit = 2, .relay_node = 0x33};
    mesh_router_track(&router, &tx, cipher, sizeof cipher, 1);
    mesh_router_transmitted(&router, tx.id, 2);
    mesh_router_reply(&router, &ack, tx.id, 3);
    assert(!mesh_router_next_hop(&router, tx.to, 3)); /* Old proof never restored. */
    mesh_header_t echo = tx;
    echo.hop_limit = 2;
    echo.relay_node = 0x33;
    mesh_router_echo(&router, &echo, cipher, sizeof cipher, 4);
    mesh_router_reply(&router, &ack, tx.id, 5);
    assert(!router.routes[0].candidate && mesh_router_next_hop(&router, tx.to, 5) == 0x33);
    assert(mesh_router_next_hop(&router, tx.to, 6) == 0x33);

    mesh_router_init(&router, 0xaa11);
    assert(mesh_router_restore_route(&router, tx.to, relay.from, 600, false, UINT32_MAX - 1));
    router.candidate_location_ok = true;
    relay.via_mqtt = true;
    mesh_router_neighbor(&router, &relay, 0);
    assert(!mesh_router_next_hop(&router, tx.to, 0));
    relay.via_mqtt = false;
    mesh_router_neighbor(&router, &relay, 0);
    mesh_header_t collision = relay;
    collision.from = 0xdd33;
    mesh_router_neighbor(&router, &collision, 0);
    assert(!mesh_router_next_hop(&router, tx.to, 0));
    mesh_router_neighbor(&router, &relay, 200);
    assert(!mesh_router_next_hop(&router, tx.to, 200)); /* Known collision remains relevant. */
    mesh_router_clear_routes(&router);
    assert(!router.routes[0].peer && !router.neighbors[0].peer && !router.candidate_location_ok);
}

static void adaptation(void)
{
    mesh_history_entry_t saved = cache.entries[0];
    mesh_history_entry_t *e = &saved;
    /* Forty nodes at distance one and forty at distance two, all seen in
     * the current hour. The 40-node walk at >=25% utilization suggests one. */
    e->count = 80;
    for (unsigned i = 0; i < 80; i++) {
        e->records[i] = (i + 1) | ((i < 40 ? 1u : 2u) << 16) | (1u << 19);
    }
    mesh_router_init(&router, 0xaa11);
    assert(mesh_history_restore(e, epoch, 0, &router, &policy));
    for (unsigned t = 10000; t <= 1800000; t += 10000) {
        mesh_air_policy_tick(&policy, t, 100);
    }
    assert(policy.congested && mesh_air_policy_hops(&policy, 7, true) == 7);
    for (unsigned i = 0; i < 100; i++) {
        mesh_air_policy_validate_heard(&policy, 0x1234, 1);
    }
    assert(policy.validation_count == 1);
    for (unsigned i = 1; i < 40; i++) {
        mesh_air_policy_validate_heard(&policy, 0x10000 + i, 1);
    }
    mesh_air_policy_tick(&policy, 1810000, 100);
    assert(policy.warm && mesh_air_policy_hops(&policy, 7, true) == 2);
    mesh_air_policy_validate_heard(&policy, 0x2345, 5);
    assert(mesh_air_policy_hops(&policy, 7, true) == 6);
    assert(mesh_air_policy_hops(&policy, 3, true) == 3);
    assert(mesh_air_policy_hops(&policy, 7, false) == 7);
    mesh_air_policy_tick(&policy, 13ULL * 3600000, 0);
    assert(!policy.restored && !policy.warm && mesh_air_policy_hops(&policy, 7, true) == 7);
}

static void contexts(void)
{
    mesh_config_t cfg, other;
    mesh_config_defaults(&cfg, 0x11223344);
    cfg.has_pkc_key = true;
    memset(cfg.pkc_private, 0xa5, 32);
    uint8_t base[32], changed[32];
    assert(mesh_history_fingerprint(&cfg, base));
    other = cfg;
    other.pkc_private[0] ^= 1;
    assert(mesh_history_fingerprint(&other, changed) && memcmp(base, changed, 32));
    other = cfg;
    other.node_num++;
    assert(mesh_history_fingerprint(&other, changed) && memcmp(base, changed, 32));
    other = cfg;
    other.override_freq_hz = 869525001;
    other.use_preset = false;
    other.bandwidth_hz = 62500;
    other.spread_factor = 7;
    other.coding_rate = 5;
    assert(mesh_history_fingerprint(&other, changed) && memcmp(base, changed, 32));
    other = cfg;
    other.channels[0].psk[0] ^= 1;
    assert(mesh_history_fingerprint(&other, changed) && memcmp(base, changed, 32));
    other = cfg;
    other.channels[0].use_aead = !other.channels[0].use_aead;
    assert(mesh_history_fingerprint(&other, changed) && memcmp(base, changed, 32));
    other = cfg;
    strcpy(other.channels[0].name, "Other");
    assert(mesh_history_fingerprint(&other, changed) && memcmp(base, changed, 32));
    other = cfg;
    other.signature_policy++;
    assert(mesh_history_fingerprint(&other, changed) && memcmp(base, changed, 32));
    other = cfg;
    strcpy(other.long_name, "Portable");
    other.telemetry_enabled = true;
    other.position_enabled = true;
    other.hop_limit = 1;
    assert(mesh_history_fingerprint(&other, changed) && !memcmp(base, changed, 32));
    memset(&decoded, 0, sizeof decoded);
    mesh_router_init(&router, 0xaa11);
    mesh_air_policy_init(&policy, 0, 0);
    for (unsigned i = 0; i < 6; i++) {
        key[0] = (uint8_t)i;
        mesh_history_capture(&decoded, key, &router, &policy, epoch, 0, false, 0, 0);
    }
    key[0] = 0;
    assert(mesh_history_find(&decoded, key) < 0);
    for (unsigned i = 2; i < 6; i++) {
        key[0] = (uint8_t)i;
        assert(mesh_history_find(&decoded, key) >= 0);
    }
    mesh_history_forget(&decoded, key);
    assert(mesh_history_find(&decoded, key) < 0);
    assert(mesh_history_coarse(-36928765) == -36920000);
    assert(mesh_history_near(404160000, -36920000, 404200000, -36920000)); /* 445 m */
    assert(!mesh_history_near(404160000, -36920000, 404220000, -36920000)); /* 667 m */
    assert(mesh_history_near(0, 1799990000, 0, -1799990000)); /* Dateline, 222 m. */
    assert(!mesh_history_near(INT32_MAX, 0, 0, 0));
}

static void corrupt(void)
{
    size_t n = sizeof HISTORY_VECTOR;
    memcpy(bytes, HISTORY_VECTOR, n);
    bytes[20] ^= 1;
    assert(!mesh_history_decode(bytes, n, &decoded) && !decoded.entries[0].occupied);
    assert(!mesh_history_decode(HISTORY_VECTOR, n - 1, &decoded));
    memcpy(bytes, HISTORY_VECTOR, n);
    bytes[1] = 2;
    assert(!mbedtls_sha256(bytes, n - 32, bytes + n - 32, 0));
    assert(!mesh_history_decode(bytes, n, &decoded)); /* Valid digest, unknown version. */
    mesh_history_t bad = cache;
    bad.entries[0].admission = 3;
    n = mesh_history_encode(&bad, bytes, sizeof bytes);
    assert(n && !mesh_history_decode(bytes, n, &decoded));
    bad = cache;
    bad.entries[1] = bad.entries[0];
    n = mesh_history_encode(&bad, bytes, sizeof bytes);
    assert(n && !mesh_history_decode(bytes, n, &decoded)); /* Duplicate context. */
    bad = cache;
    bad.entries[0].route_count = 2;
    bad.entries[0].routes[1] = bad.entries[0].routes[0];
    n = mesh_history_encode(&bad, bytes, sizeof bytes);
    assert(n && !mesh_history_decode(bytes, n, &decoded));
    bad = cache;
    bad.entries[0].routes[0].expires_utc = epoch + 1801;
    n = mesh_history_encode(&bad, bytes, sizeof bytes);
    assert(n && !mesh_history_decode(bytes, n, &decoded));
    bad = cache;
    bad.entries[0].latitude++;
    n = mesh_history_encode(&bad, bytes, sizeof bytes);
    assert(n && !mesh_history_decode(bytes, n, &decoded));
    bad = cache;
    for (unsigned i = 0; i < 4; i++) {
        bad.entries[i] = cache.entries[0];
        bad.entries[i].key[0] = (uint8_t)i;
        bad.entries[i].count = 128;
        bad.entries[i].route_count = 64;
        for (unsigned k = 0; k < 128; k++) {
            bad.entries[i].records[k] = 0xfff80000u + k;
        }
        for (unsigned k = 0; k < 64; k++) {
            bad.entries[i].routes[k] =
                (mesh_history_route_t){.peer = 0x10000 + k, .via = 0xcc33, .expires_utc = epoch + 600};
        }
    }
    n = mesh_history_encode(&bad, bytes, sizeof bytes);
    assert(n && n <= MESH_HISTORY_MAX && mesh_history_decode(bytes, n, &decoded));
    assert(!mesh_history_encode(&bad, bytes, 32));
}

int main(void)
{
    fixture();
    candidates();
    adaptation();
    contexts();
    corrupt();
    puts(
        "mesh history: independent wire vector, offline aging, candidate proofs, mobility, contexts and "
        "corruption passed");
    return 0;
}
