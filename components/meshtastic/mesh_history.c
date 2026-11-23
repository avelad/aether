#include "mesh_history.h"
#include "mesh_presets.h"
#include "mesh_position.h"
#include "mesh_proto.h"
#include "mbedtls/sha256.h"
#include <limits.h>
#include <string.h>

static bool coordinate_ok(int32_t lat, int32_t lon)
{
    return lat >= -900000000 && lat <= 900000000 && lon >= -1800000000 && lon <= 1800000000;
}
static bool denominator(unsigned value)
{
    return value && value <= 128 && !(value & (value - 1));
}

bool mesh_history_fingerprint(const mesh_config_t *cfg, uint8_t out[32])
{
    if (!cfg || !out || !cfg->has_pkc_key || !cfg->node_num) {
        return false;
    }
    const uint32_t values[] = {cfg->node_num, cfg->region, mesh_config_frequency_hz(cfg),
        mesh_config_bandwidth_hz(cfg), mesh_config_spread_factor(cfg), mesh_config_coding_rate(cfg),
        cfg->signature_policy};
    if (!values[2] || !values[3]) {
        return false;
    }
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    bool ok = mbedtls_sha256_starts(&ctx, 0) == 0 &&
              mbedtls_sha256_update(&ctx, (const uint8_t *)"Aether mesh history 1", 21) == 0 &&
              mbedtls_sha256_update(&ctx, cfg->pkc_private, 32) == 0;
    for (unsigned i = 0; ok && i < sizeof values / sizeof values[0]; i++) {
        uint8_t bytes[4];
        for (unsigned b = 0; b < 4; b++) {
            bytes[b] = (uint8_t)(values[i] >> (8 * b));
        }
        ok = mbedtls_sha256_update(&ctx, bytes, sizeof bytes) == 0;
    }
    for (unsigned i = 0; ok && i < MESH_CHANNEL_SLOTS; i++) {
        const mesh_channel_t *ch = &cfg->channels[i];
        uint8_t flags[] = {(uint8_t)i, ch->enabled, ch->use_aead, (uint8_t)ch->psk_len};
        ok = ch->psk_len <= MESH_KEY_MAX && mbedtls_sha256_update(&ctx, flags, sizeof flags) == 0;
        if (!ok || !ch->enabled) {
            continue;
        }
        const char *name = mesh_channel_effective_name(ch);
        ok = mbedtls_sha256_update(&ctx, (const uint8_t *)name, strlen(name) + 1) == 0 &&
             mbedtls_sha256_update(&ctx, ch->psk, ch->psk_len) == 0;
    }
    ok = ok && mbedtls_sha256_finish(&ctx, out) == 0;
    mbedtls_sha256_free(&ctx);
    return ok;
}

int mesh_history_find(const mesh_history_t *cache, const uint8_t key[32])
{
    if (!cache || !key) {
        return -1;
    }
    for (unsigned i = 0; i < MESH_HISTORY_PROFILES; i++) {
        if (cache->entries[i].occupied && !memcmp(cache->entries[i].key, key, 32)) {
            return (int)i;
        }
    }
    return -1;
}
void mesh_history_forget(mesh_history_t *cache, const uint8_t key[32])
{
    const int slot = mesh_history_find(cache, key);
    if (slot >= 0) {
        memset(&cache->entries[slot], 0, sizeof cache->entries[slot]);
    }
}
int32_t mesh_history_coarse(int32_t coordinate)
{
    return (coordinate / 10000) * 10000;
}
bool mesh_history_near(int32_t a, int32_t b, int32_t lat, int32_t lon)
{
    return coordinate_ok(a, b) && coordinate_ok(lat, lon) &&
           mesh_position_distance_m(a, b, lat, lon) <= MESH_HISTORY_MOVE_M;
}

void mesh_history_capture(mesh_history_t *cache, const uint8_t key[32], const mesh_router_t *r,
    const mesh_air_policy_t *p, uint64_t utc, uint64_t now_ms, bool anchor, int32_t lat, int32_t lon)
{
    if (!cache || !key || !r || !p || utc < MESH_HISTORY_MIN_UTC ||
        utc > INT64_MAX - MESH_HISTORY_MAX_AGE_S) {
        return;
    }
    int slot = mesh_history_find(cache, key);
    if (slot < 0) {
        for (unsigned i = 0; i < MESH_HISTORY_PROFILES; i++) {
            if (!cache->entries[i].occupied) {
                slot = (int)i;
                break;
            }
        }
    }
    if (slot < 0) {
        slot = cache->replace++ % MESH_HISTORY_PROFILES;
        cache->replace %= MESH_HISTORY_PROFILES;
    }
    mesh_history_entry_t *e = &cache->entries[slot];
    memset(e, 0, sizeof *e);
    memcpy(e->key, key, 32);
    e->occupied = true;
    e->saved_utc = utc;
    const uint64_t elapsed_ms = now_ms - p->hour_ms;
    const uint64_t hours = elapsed_ms / 3600000u;
    e->phase_ms = (uint32_t)(elapsed_ms % 3600000u);
    e->has_anchor = anchor && coordinate_ok(lat, lon);
    if (e->has_anchor) {
        e->latitude = mesh_history_coarse(lat);
        e->longitude = mesh_history_coarse(lon);
    }
    e->seed = p->seed;
    e->admission = p->admission;
    e->filtering = p->filtering;
    e->hold = p->hold;
    e->recommendation = p->recommendation;
    /* A checkpoint can precede the next ten-second policy tick at an hour
     * boundary. Normalize its bitmaps too, rather than saving unaged bits
     * with the new UTC and accidentally extending their retention. */
    for (unsigned i = 0; i < p->count && i < 128; i++) {
        const uint32_t bits = hours < 13 ? ((p->records[i] >> 19) << hours) & 0x1fffu : 0;
        if (bits) {
            e->records[e->count++] = (p->records[i] & 0x7ffffu) | (bits << 19);
        }
    }
    const uint32_t now = (uint32_t)(now_ms / 1000u);
    for (unsigned i = 0; i < MESH_ROUTE_SLOTS; i++) {
        const mesh_route_entry_t *route = &r->routes[i];
        const uint32_t age = now - route->heard_s;
        if (!route->peer || !route->via || age >= MESH_ROUTE_TTL_S) {
            continue;
        }
        e->routes[e->route_count++] = (mesh_history_route_t){.peer = route->peer,
            .via = route->via,
            .expires_utc = utc + MESH_ROUTE_TTL_S - age,
            .probed = route->candidate && route->probed};
    }
}

bool mesh_history_restore(
    const mesh_history_entry_t *e, uint64_t utc, uint64_t now_ms, mesh_router_t *r, mesh_air_policy_t *p)
{
    if (!e || !e->occupied || !r || !p || utc < MESH_HISTORY_MIN_UTC || utc < e->saved_utc ||
        utc - e->saved_utc >= MESH_HISTORY_MAX_AGE_S || e->count > 128 || e->route_count > MESH_ROUTE_SLOTS ||
        e->phase_ms >= 3600000u || !denominator(e->admission) || !denominator(e->filtering) ||
        e->filtering < e->admission || e->hold > 13 || e->recommendation > 7) {
        return false;
    }
    mesh_air_policy_init(p, now_ms, e->seed);
    const uint64_t elapsed = (utc - e->saved_utc) * 1000u + e->phase_ms;
    const unsigned hours = (unsigned)(elapsed / 3600000u);
    /* Unsigned subtraction represents an hour beginning before this boot;
     * tick() uses the same bounded modular elapsed-time arithmetic. */
    p->hour_ms = now_ms - elapsed % 3600000u;
    p->admission = e->admission;
    p->filtering = e->filtering;
    p->hold = e->hold;
    p->recommendation = e->recommendation;
    for (unsigned i = 0; i < e->count; i++) {
        const uint32_t bits = hours < 13 ? ((e->records[i] >> 19) << hours) & 0x1fffu : 0;
        if (bits) {
            p->records[p->count++] = (e->records[i] & 0x7ffffu) | (bits << 19);
        }
    }
    p->restored = p->count != 0;
    p->restored_hours = (uint8_t)hours;
    p->warm = false; /* Stored congestion/EMA and current-peer evidence are never trusted. */
    for (unsigned i = 0; i < e->route_count; i++) {
        const mesh_history_route_t *route = &e->routes[i];
        if (route->expires_utc > utc && route->expires_utc - utc <= MESH_ROUTE_TTL_S) {
            mesh_router_restore_route(r, route->peer, route->via, (uint32_t)(route->expires_utc - utc),
                route->probed, (uint32_t)(now_ms / 1000u));
        }
    }
    return true;
}

static size_t policy_encode(const mesh_history_entry_t *e, uint8_t *out, size_t cap)
{
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, out, cap);
    mesh_pb_put_varint(&w, 1, e->seed);
    mesh_pb_put_varint(&w, 2, e->admission);
    mesh_pb_put_varint(&w, 3, e->filtering);
    mesh_pb_put_varint(&w, 4, e->hold);
    mesh_pb_put_varint(&w, 5, e->recommendation);
    for (unsigned i = 0; i < e->count; i++) {
        mesh_pb_put_fixed32(&w, 6, e->records[i]);
    }
    return mesh_pb_writer_ok(&w) ? w.len : 0;
}

size_t mesh_history_encode(const mesh_history_t *cache, uint8_t *out, size_t cap)
{
    if (!cache || !out || cap < 32 || cap > MESH_HISTORY_MAX) {
        return 0;
    }
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, out, cap - 32);
    mesh_pb_put_varint(&w, 1, 1);
    for (unsigned i = 0; i < MESH_HISTORY_PROFILES; i++) {
        const mesh_history_entry_t *e = &cache->entries[i];
        if (!e->occupied) {
            continue;
        }
        if (e->count > 128 || e->route_count > MESH_ROUTE_SLOTS) {
            return 0;
        }
        uint8_t sub[3072];
        uint8_t policy[672];
        mesh_pb_writer_t sw;
        mesh_pb_writer_init(&sw, sub, sizeof sub);
        mesh_pb_put_bytes(&sw, 1, e->key, 32);
        mesh_pb_put_varint(&sw, 2, e->saved_utc);
        mesh_pb_put_varint(&sw, 3, e->phase_ms);
        if (e->has_anchor) {
            mesh_pb_put_fixed32(&sw, 4, (uint32_t)e->latitude);
            mesh_pb_put_fixed32(&sw, 5, (uint32_t)e->longitude);
        }
        const size_t n = policy_encode(e, policy, sizeof policy);
        if (!n) {
            return 0;
        }
        mesh_pb_put_bytes(&sw, 6, policy, n);
        for (unsigned k = 0; k < e->route_count; k++) {
            uint8_t bytes[32];
            mesh_pb_writer_t rw;
            mesh_pb_writer_init(&rw, bytes, sizeof bytes);
            mesh_pb_put_fixed32(&rw, 1, e->routes[k].peer);
            mesh_pb_put_fixed32(&rw, 2, e->routes[k].via);
            mesh_pb_put_varint(&rw, 3, e->routes[k].expires_utc);
            mesh_pb_put_varint(&rw, 4, e->routes[k].probed);
            if (!mesh_pb_writer_ok(&rw)) {
                return 0;
            }
            mesh_pb_put_bytes(&sw, 7, bytes, rw.len);
        }
        if (!mesh_pb_writer_ok(&sw)) {
            return 0;
        }
        mesh_pb_put_bytes(&w, 2, sub, sw.len);
    }
    if (!mesh_pb_writer_ok(&w) || mbedtls_sha256(out, w.len, out + w.len, 0)) {
        return 0;
    }
    return w.len + 32;
}

/* Policy fields 1..5: the seed, then four byte-sized fractions of 128. */
static bool policy_value(mesh_history_entry_t *e, uint32_t f, uint64_t value)
{
    if (f == 1) {
        e->seed = (uint16_t)value;
        return value <= UINT16_MAX;
    }
    uint8_t *fields[] = {&e->admission, &e->filtering, &e->hold, &e->recommendation};
    *fields[f - 2] = (uint8_t)value;
    return value <= 128;
}
static bool policy_decode(const uint8_t *data, size_t size, mesh_history_entry_t *e)
{
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, data, size);
    uint32_t f;
    uint32_t mask = 0;
    uint8_t wire;
    while (mesh_pb_tag(&r, &f, &wire)) {
        uint64_t value;
        if (f >= 1 && f <= 5) {
            if (wire != MESH_PB_VARINT || (mask & (1u << f)) || !mesh_pb_varint(&r, &value) ||
                !policy_value(e, f, value)) {
                return false;
            }
            mask |= 1u << f;
        } else if (f != 6 || wire != MESH_PB_I32 || e->count >= 128 ||
                   !mesh_pb_fixed32(&r, &e->records[e->count])) {
            return false;
        } else {
            e->count++;
        }
    }
    return mesh_pb_ok(&r) && mask == 62 && denominator(e->admission) && denominator(e->filtering) &&
           e->filtering >= e->admission && e->hold <= 13 && e->recommendation <= 7;
}
static bool route_decode(const uint8_t *data, size_t size, mesh_history_route_t *out)
{
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, data, size);
    uint32_t f;
    uint32_t mask = 0;
    uint8_t wire;
    while (mesh_pb_tag(&r, &f, &wire)) {
        if (f < 1 || f > 4 || (mask & (1u << f))) {
            return false;
        }
        mask |= 1u << f;
        if (f <= 2) {
            uint32_t value;
            if (wire != MESH_PB_I32 || !mesh_pb_fixed32(&r, &value)) {
                return false;
            }
            if (f == 1) {
                out->peer = value;
            } else {
                out->via = value;
            }
        } else {
            uint64_t value;
            if (wire != MESH_PB_VARINT || !mesh_pb_varint(&r, &value)) {
                return false;
            }
            if (f == 3) {
                out->expires_utc = value;
            } else {
                if (value > 1) {
                    return false;
                }
                out->probed = value != 0;
            }
        }
    }
    return mesh_pb_ok(&r) && mask == 30 && out->peer && out->via && out->peer != UINT32_MAX &&
           out->via != UINT32_MAX;
}
static bool entry_varint(mesh_pb_reader_t *r, uint32_t f, uint8_t wire, mesh_history_entry_t *e)
{
    uint64_t value;
    if (wire != MESH_PB_VARINT || !mesh_pb_varint(r, &value)) {
        return false;
    }
    if (f == 2) {
        e->saved_utc = value;
        return true;
    }
    e->phase_ms = (uint32_t)value;
    return value < 3600000u;
}
static bool entry_coordinate(mesh_pb_reader_t *r, uint32_t f, uint8_t wire, mesh_history_entry_t *e)
{
    uint32_t coordinate;
    if (wire != MESH_PB_I32 || !mesh_pb_fixed32(r, &coordinate)) {
        return false;
    }
    *(f == 4 ? &e->latitude : &e->longitude) = (int32_t)coordinate;
    return true;
}
/* A repeated route, at most one per peer. */
static bool entry_route(const uint8_t *bytes, size_t len, mesh_history_entry_t *e)
{
    if (e->route_count >= MESH_ROUTE_SLOTS || !route_decode(bytes, len, &e->routes[e->route_count])) {
        return false;
    }
    const mesh_history_route_t *route = &e->routes[e->route_count];
    for (unsigned k = 0; k < e->route_count; k++) {
        if (e->routes[k].peer == route->peer) {
            return false;
        }
    }
    e->route_count++;
    return true;
}
static bool entry_bytes(mesh_pb_reader_t *r, uint32_t f, uint8_t wire, mesh_history_entry_t *e)
{
    const uint8_t *bytes;
    size_t len;
    if (wire != MESH_PB_BYTES || !mesh_pb_bytes(r, &bytes, &len)) {
        return false;
    }
    if (f == 1) {
        if (len != 32) {
            return false;
        }
        memcpy(e->key, bytes, 32);
        return true;
    }
    return f == 6 ? policy_decode(bytes, len, e) : entry_route(bytes, len, e);
}
static bool entry_valid(const mesh_history_entry_t *e, uint32_t mask)
{
    if ((mask & 78u) != 78u || ((mask & 48u) != 0 && !e->has_anchor) ||
        !coordinate_ok(e->latitude, e->longitude) || e->latitude % 10000 || e->longitude % 10000 ||
        e->saved_utc < MESH_HISTORY_MIN_UTC || e->saved_utc > INT64_MAX - MESH_HISTORY_MAX_AGE_S) {
        return false;
    }
    for (unsigned i = 0; i < e->route_count; i++) {
        if (e->routes[i].expires_utc <= e->saved_utc ||
            e->routes[i].expires_utc - e->saved_utc > MESH_ROUTE_TTL_S) {
            return false;
        }
    }
    return true;
}
static bool entry_decode(const uint8_t *data, size_t size, mesh_history_entry_t *e)
{
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, data, size);
    uint32_t f;
    uint32_t mask = 0;
    uint8_t wire;
    while (mesh_pb_tag(&r, &f, &wire)) {
        if (f < 1 || f > 7 || (f != 7 && (mask & (1u << f)))) {
            return false;
        }
        mask |= 1u << f;
        bool ok;
        if (f == 2 || f == 3) {
            ok = entry_varint(&r, f, wire, e);
        } else if (f == 4 || f == 5) {
            ok = entry_coordinate(&r, f, wire, e);
        } else {
            ok = entry_bytes(&r, f, wire, e);
        }
        if (!ok) {
            return false;
        }
    }
    e->has_anchor = (mask & 48u) == 48u;
    if (!mesh_pb_ok(&r) || !entry_valid(e, mask)) {
        return false;
    }
    e->occupied = true;
    return true;
}

bool mesh_history_decode(const uint8_t *data, size_t size, mesh_history_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!data || size < 34 || size > MESH_HISTORY_MAX) {
        return false;
    }
    uint8_t hash[32];
    if (mbedtls_sha256(data, size - 32, hash, 0) || memcmp(hash, data + size - 32, 32) != 0) {
        return false;
    }
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, data, size - 32);
    uint32_t f;
    uint8_t wire;
    bool version = false;
    unsigned count = 0;
    while (mesh_pb_tag(&r, &f, &wire)) {
        if (f == 1) {
            uint64_t value;
            if (version || wire != MESH_PB_VARINT || !mesh_pb_varint(&r, &value) || value != 1) {
                goto bad;
            }
            version = true;
        } else if (f == 2) {
            const uint8_t *entry;
            size_t len;
            if (wire != MESH_PB_BYTES || count >= MESH_HISTORY_PROFILES || !mesh_pb_bytes(&r, &entry, &len) ||
                !entry_decode(entry, len, &out->entries[count])) {
                goto bad;
            }
            for (unsigned i = 0; i < count; i++) {
                if (!memcmp(out->entries[i].key, out->entries[count].key, 32)) {
                    goto bad;
                }
            }
            count++;
        } else {
            goto bad;
        }
    }
    if (version && mesh_pb_ok(&r)) {
        return true;
    }
bad:
    memset(out, 0, sizeof *out);
    return false;
}
