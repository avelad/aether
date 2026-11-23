/* The supervisor owns checkpoints and filesystem I/O. RX only updates the
 * locked live router/policy; neither RX nor LVGL writes this file. */
EXT_RAM_BSS_ATTR static mesh_history_t s_checkpoint, s_checkpoint_read;
EXT_RAM_BSS_ATTR static uint8_t s_checkpoint_bytes[MESH_HISTORY_MAX];
static uint8_t s_checkpoint_key[32];
static bool s_checkpoint_keyed, s_checkpoint_loaded, s_checkpoint_dirty, s_checkpoint_force;
static bool s_checkpoint_anchor, s_checkpoint_gps_recent;
static int32_t s_checkpoint_lat, s_checkpoint_lon;
static uint32_t s_checkpoint_route_revision, s_checkpoint_policy_revision;
static int64_t s_checkpoint_due_us, s_checkpoint_written_us;
static uint64_t s_checkpoint_clock_utc, s_checkpoint_clock_ms;
static bool s_checkpoint_clock_valid;
#ifdef AETHER_SIM
static bool s_checkpoint_sim_parsed, s_checkpoint_sim_override, s_checkpoint_sim_trusted,
    s_checkpoint_sim_flush;
static uint64_t s_checkpoint_sim_epoch, s_checkpoint_sim_ms;
static uint32_t s_checkpoint_sim_reads, s_checkpoint_sim_writes;
#endif

static uint64_t history_utc(uint64_t now_ms)
{
#ifdef AETHER_SIM
    lock();
    if (!s_checkpoint_sim_parsed) {
        s_checkpoint_sim_parsed = true;
        const char *value = getenv("AETHER_MESH_HISTORY_CLOCK");
        if (value) {
            char *end;
            s_checkpoint_sim_override = true;
            s_checkpoint_sim_epoch = strtoull(value, &end, 10);
            s_checkpoint_sim_trusted = *value && !*end && s_checkpoint_sim_epoch >= MESH_HISTORY_MIN_UTC;
            s_checkpoint_sim_ms = now_ms;
        }
    }
    const bool override = s_checkpoint_sim_override, trusted = s_checkpoint_sim_trusted;
    const uint64_t epoch = s_checkpoint_sim_epoch, origin = s_checkpoint_sim_ms;
    unlock();
    if (override) {
        return trusted && epoch >= MESH_HISTORY_MIN_UTC && epoch <= INT64_MAX - MESH_HISTORY_MAX_AGE_S
                   ? epoch + (now_ms - origin) / 1000u
                   : 0;
    }
#endif
    const time_t wall = (time_t)os_time_now();
    return os_time_is_trusted() && wall >= (time_t)MESH_HISTORY_MIN_UTC &&
                   (uint64_t)wall <= INT64_MAX - MESH_HISTORY_MAX_AGE_S
               ? (uint64_t)wall
               : 0;
}

static bool history_load(uint64_t utc)
{
    if (s_checkpoint_loaded || !utc || !os_store_ready()) {
        return false;
    }
    s_checkpoint_loaded = true;
    const int size = os_store_read(MESH_HISTORY_PATH, s_checkpoint_bytes, sizeof s_checkpoint_bytes);
    if (size < 0) {
        return false;
    }
    if (!mesh_history_decode(s_checkpoint_bytes, (size_t)size, &s_checkpoint_read)) {
        ESP_LOGW(TAG, "mesh history checkpoint rejected; using fresh observations");
        return false;
    }
    lock();
    s_checkpoint = s_checkpoint_read;
    for (unsigned i = 0; i < MESH_HISTORY_PROFILES; i++) {
        mesh_history_entry_t *entry = &s_checkpoint.entries[i];
        if (entry->occupied && (utc < entry->saved_utc || utc - entry->saved_utc >= MESH_HISTORY_MAX_AGE_S)) {
            memset(entry, 0, sizeof *entry);
            s_checkpoint_dirty = true;
        }
    }
#ifdef AETHER_SIM
    s_checkpoint_sim_reads++; /* Completed, validated physical file reads only. */
#endif
    unlock();
    return true;
}

/* Caller holds the mesh mutex. Neighbours, dedup IDs and TX proofs remain
 * fresh-session data even when candidates and the histogram are recovered. */
static bool history_restore_locked(uint64_t utc, uint64_t now_ms)
{
    const int slot = mesh_history_find(&s_checkpoint, s_checkpoint_key);
    if (!s_checkpoint_keyed || !utc || slot < 0) {
        return false;
    }
    const mesh_history_entry_t *entry = &s_checkpoint.entries[slot];
    if (!mesh_history_restore(entry, utc, now_ms, &s_router, &s_air_policy)) {
        mesh_history_forget(&s_checkpoint, s_checkpoint_key);
        s_checkpoint_dirty = true;
        return false;
    }
    s_checkpoint_anchor = entry->has_anchor;
    s_checkpoint_lat = entry->latitude;
    s_checkpoint_lon = entry->longitude;
    s_checkpoint_route_revision = s_router.route_revision;
    s_checkpoint_policy_revision = s_air_policy.revision;
    ESP_LOGI(TAG, "mesh history recovered: %u route candidates, %u histogram samples; fresh RF required",
        (unsigned)entry->route_count, (unsigned)s_air_policy.count);
    return true;
}

static bool history_position(int32_t *lat, int32_t *lon)
{
    if (!svc_gnss_enabled() || !svc_gnss_recent_fix(5000)) {
        return false;
    }
    gnss_state_t fix;
    svc_gnss_state(&fix);
    if (!fix.valid || fix.fix == GNSS_FIX_NONE || fix.sats_used < 4 || !isfinite(fix.hdop) || fix.hdop <= 0 ||
        fix.hdop > 5 || !isfinite(fix.lat) || !isfinite(fix.lon) || fabs(fix.lat) > 90 ||
        fabs(fix.lon) > 180) {
        return false;
    }
    *lat = (int32_t)llround(fix.lat * 1e7);
    *lon = (int32_t)llround(fix.lon * 1e7);
    return true;
}

static void history_guard(uint64_t utc, uint64_t now_ms)
{
    int32_t lat = 0;
    int32_t lon = 0;
    const bool recent = history_position(&lat, &lon);
    lock();
    s_checkpoint_gps_recent = recent;
    if (recent && s_checkpoint_keyed &&
        (!s_checkpoint_anchor || !mesh_history_near(s_checkpoint_lat, s_checkpoint_lon, lat, lon))) {
        /* The anchor stays fixed, so gradual movement cannot carry the old
         * cache indefinitely. An initial fix also separates unlocated data. */
        mesh_router_clear_routes(&s_router);
        mesh_air_policy_init(&s_air_policy, now_ms, (uint16_t)esp_random());
        mesh_history_forget(&s_checkpoint, s_checkpoint_key);
        s_checkpoint_lat = mesh_history_coarse(lat);
        s_checkpoint_lon = mesh_history_coarse(lon);
        s_checkpoint_anchor = true;
        s_checkpoint_force = true;
        s_online_nodes = 0;
        s_air_tick_us = 0;
    }
    s_router.candidate_location_ok = utc && recent && s_checkpoint_anchor &&
                                     mesh_history_near(s_checkpoint_lat, s_checkpoint_lon, lat, lon);
    unlock();
}

static void history_capture(uint64_t utc, uint64_t now_ms)
{
    if (!utc || !s_checkpoint_keyed) {
        return;
    }
    lock();
    if (s_checkpoint_force || s_checkpoint_route_revision != s_router.route_revision ||
        s_checkpoint_policy_revision != s_air_policy.revision) {
        mesh_history_capture(&s_checkpoint, s_checkpoint_key, &s_router, &s_air_policy, utc, now_ms,
            s_checkpoint_anchor && s_checkpoint_gps_recent, s_checkpoint_lat, s_checkpoint_lon);
        s_checkpoint_route_revision = s_router.route_revision;
        s_checkpoint_policy_revision = s_air_policy.revision;
        s_checkpoint_force = false;
        s_checkpoint_dirty = true;
    }
    unlock();
}

static void history_begin(const mesh_config_t *cfg)
{
    const uint64_t now_ms = (uint64_t)esp_timer_get_time() / 1000u;
    const uint64_t utc = history_utc(now_ms);
    history_load(utc);
    uint8_t key[32];
    const bool keyed = mesh_history_fingerprint(cfg, key);
    lock();
    s_checkpoint_keyed = keyed;
    if (keyed) {
        memcpy(s_checkpoint_key, key, sizeof key);
    }
    s_checkpoint_anchor = s_checkpoint_gps_recent = false;
    mesh_air_policy_init(&s_air_policy, now_ms, (uint16_t)esp_random());
    if (keyed) {
        history_restore_locked(utc, now_ms);
    }
    s_checkpoint_route_revision = s_router.route_revision;
    s_checkpoint_policy_revision = s_air_policy.revision;
    unlock();
    history_guard(utc, now_ms);
}

static void history_before_down(void)
{
    const uint64_t now_ms = (uint64_t)esp_timer_get_time() / 1000u;
    const uint64_t utc = history_utc(now_ms);
    history_guard(utc, now_ms);
    history_capture(utc, now_ms);
}

static void history_tick(void)
{
    const int64_t now_us = esp_timer_get_time();
    const uint64_t now_ms = (uint64_t)now_us / 1000u;
    const uint64_t utc = history_utc(now_ms);
    if (s_checkpoint_clock_valid && (!utc || utc < s_checkpoint_clock_utc ||
                                        llabs((int64_t)(utc - s_checkpoint_clock_utc) -
                                              (int64_t)((now_ms - s_checkpoint_clock_ms) / 1000u)) > 60)) {
        lock();
        memset(&s_checkpoint, 0, sizeof s_checkpoint);
        mesh_router_clear_routes(&s_router);
        mesh_air_policy_init(&s_air_policy, now_ms, (uint16_t)esp_random());
        s_checkpoint_anchor = false;
        s_checkpoint_force = s_checkpoint_dirty = true;
        unlock();
    }
    s_checkpoint_clock_valid = utc != 0;
    if (utc) {
        s_checkpoint_clock_utc = utc;
        s_checkpoint_clock_ms = now_ms;
    }
    const bool loaded = history_load(utc);
    if (loaded && s_checkpoint_keyed) {
        lock();
        bool live_routes = false;
        for (unsigned i = 0; i < MESH_ROUTE_SLOTS; i++) {
            if (s_router.routes[i].peer) {
                live_routes = true;
            }
        }
        if (!s_air_policy.count && !live_routes) {
            history_restore_locked(utc, now_ms);
        } else {
            s_checkpoint_force = true; /* A delayed clock cannot overwrite fresh live learning. */
        }
        unlock();
    }
    if (s_configured) {
        history_guard(utc, now_ms);
        history_capture(utc, now_ms);
    } else {
        lock();
        s_router.candidate_location_ok = false;
        unlock();
    }
    if (!utc || !s_checkpoint_loaded || !s_checkpoint_dirty || !os_store_ready()) {
        return;
    }
    if (!s_checkpoint_due_us) {
        s_checkpoint_due_us = now_us + 30000000LL;
    }
#ifdef AETHER_SIM
    lock();
    const bool flush = s_checkpoint_sim_flush;
    s_checkpoint_sim_flush = false;
    unlock();
    if (flush) {
        s_checkpoint_due_us = now_us;
    }
#else
    const bool flush = false;
#endif
    if (now_us < s_checkpoint_due_us ||
        (!flush && s_checkpoint_written_us && now_us - s_checkpoint_written_us < 60000000LL)) {
        return;
    }
    const size_t size = mesh_history_encode(&s_checkpoint, s_checkpoint_bytes, sizeof s_checkpoint_bytes);
    const bool ok = size && os_store_write(MESH_HISTORY_PATH, s_checkpoint_bytes, size);
    if (ok) {
        s_checkpoint_dirty = false;
        s_checkpoint_due_us = 0;
        s_checkpoint_written_us = now_us;
#ifdef AETHER_SIM
        lock();
        s_checkpoint_sim_writes++;
        unlock(); /* Successful atomic writes only. */
#endif
    } else {
        ESP_LOGW(TAG, "mesh history checkpoint save failed; retained in RAM");
        s_checkpoint_due_us = now_us + 300000000LL;
    }
}

#ifdef AETHER_SIM
void svc_mesh_test_history_clock(bool trusted, uint64_t utc)
{
    lock();
    s_checkpoint_sim_parsed = s_checkpoint_sim_override = true;
    s_checkpoint_sim_trusted = trusted;
    s_checkpoint_sim_epoch = utc;
    s_checkpoint_sim_ms = (uint64_t)esp_timer_get_time() / 1000u;
    unlock();
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
}
void svc_mesh_test_history_flush(void)
{
    lock();
    s_checkpoint_sim_flush = true;
    s_checkpoint_force = true;
    unlock();
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
}
void svc_mesh_test_history_state(
    unsigned *candidates, unsigned *samples, bool *restored, uint32_t *reads, uint32_t *writes)
{
    lock();
    if (candidates) {
        *candidates = 0;
        for (unsigned i = 0; i < MESH_ROUTE_SLOTS; i++) {
            if (s_router.routes[i].peer && s_router.routes[i].candidate) {
                (*candidates)++;
            }
        }
    }
    if (samples) {
        *samples = s_air_policy.count;
    }
    if (restored) {
        *restored = s_air_policy.restored;
    }
    if (reads) {
        *reads = s_checkpoint_sim_reads;
    }
    if (writes) {
        *writes = s_checkpoint_sim_writes;
    }
    unlock();
}
#endif
