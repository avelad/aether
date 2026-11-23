/* UI owns catalog creation; the supervisor alone retunes; RX only accumulates.
 * The normal radio/config/router stay untouched throughout the passive lease. */
static bool s_discovery_screen_held; /* Supervisor-owned, independent of views. */
static void discovery_screen_hold(bool hold)
{
    if (hold == s_discovery_screen_held) {
        return;
    }
    /* Never called with the mesh mutex held: a view can read mesh state while
     * owning the UI. Serialize the shared wake-lock count with other UI users. */
    os_ui_lock();
    if (hold) {
        os_power_wake_lock();
    } else {
        os_power_wake_unlock();
    }
    s_discovery_screen_held = hold;
    os_ui_unlock();
}
static bool discovery_supported(const mesh_radio_cfg_t *r)
{
    return board_lora_supports_region(r->region) &&
           board_lora_supports_frequency(r->freq_hz, r->bandwidth_hz) &&
           board_lora_supports_bandwidth(r->freq_hz, r->bandwidth_hz);
}
static bool discovery_busy_locked(void)
{
    if (s_tx_preparing || s_txq_count || flight_available() != MESH_ACCESS_SLOTS) {
        return true;
    }
    for (unsigned i = 0; i < DM_PENDING_SLOTS; i++) {
        if (s_dm_pending[i].active) {
            return true;
        }
    }
    for (unsigned i = 0; i < SVC_MESH_QUERY_COUNT; i++) {
        if (s_queries[i].state == SVC_MESH_QUERY_QUEUED || s_queries[i].state == SVC_MESH_QUERY_WAITING) {
            return true;
        }
    }
    return s_trace.state == SVC_MESH_TRACE_QUEUED || s_trace.state == SVC_MESH_TRACE_WAITING;
}
svc_mesh_tx_t svc_mesh_discovery_prepare(void)
{
    EXT_RAM_BSS_ATTR static mesh_config_t home;
    lock();
    const bool active = s_discovery_state.active;
    unlock();
    if (active) {
        return SVC_MESH_TX_BUSY;
    }
    if (!mesh_config_load(&home)) {
        return SVC_MESH_TX_NO_CHANNEL;
    }
    const mesh_config_t *saved[MESH_PROFILES_MAX];
    const unsigned count = (unsigned)mesh_profiles_count();
    for (unsigned i = 0; i < count && i < MESH_PROFILES_MAX; i++) {
        saved[i] = mesh_profiles_at((int)i);
    }
    lock();
    if (s_discovery_state.active) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    mesh_discovery_catalog(&s_discovery, &home, saved, count, discovery_supported);
    const uint32_t generation = s_discovery_state.generation + 1;
    memset(&s_discovery_state, 0, sizeof s_discovery_state);
    s_discovery_state.generation = generation ? generation : 1;
    s_discovery_state.state = SVC_MESH_DISCOVERY_READY;
    s_discovery_state.count = s_discovery.count;
    s_discovery_state.dwell_s = 300;
    s_discovery_state.restored = true;
    snprintf(s_discovery_state.home, sizeof s_discovery_state.home, "%s", mesh_config_display_name(&home));
    for (unsigned i = 0; i < s_discovery.count; i++) {
        if (s_discovery.entries[i].target.selected) {
            s_discovery_state.selected |= 1u << i;
        }
    }
    s_discovery_state.revision++;
    unlock();
    return s_discovery.count ? SVC_MESH_TX_OK : SVC_MESH_TX_NO_CHANNEL;
}
svc_mesh_tx_t svc_mesh_discovery_start(uint32_t selected, uint32_t dwell_s)
{
    if (!mesh_discovery_dwell_valid(dwell_s)) {
        return SVC_MESH_TX_NOT_ALLOWED;
    }
    if (os_airplane() || !os_radio_on(OS_RADIO_MESH) || !s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    if (board_lora_lent() && !board_lora_lent_to_background()) {
        return SVC_MESH_TX_BUSY;
    }
    lock();
    const uint32_t valid = s_discovery.count == 32 ? UINT32_MAX : (1u << s_discovery.count) - 1;
    if (!selected || (selected & ~valid)) {
        unlock();
        return SVC_MESH_TX_NO_CHANNEL;
    }
    if (s_discovery_state.active || s_want_reconfigure || discovery_busy_locked()) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    if (s_discovery.home_profile != s_radio_profile) {
        unlock();
        return SVC_MESH_TX_NO_CHANNEL;
    }
    for (unsigned i = 0; i < s_discovery.count; i++) {
        mesh_discovery_entry_t *e = &s_discovery.entries[i];
        memset(&e->result, 0, sizeof e->result);
        memset(e->nodes, 0, sizeof e->nodes);
        memset(e->seen, 0, sizeof e->seen);
        e->seen_count = e->seen_next = e->sample_next = 0;
    }
    board_lora_session_reserve(true);
    s_discovery_home_radio = s_radio;
    s_discovery_state.selected = selected;
    s_discovery_state.dwell_s = dwell_s;
    s_discovery_state.current = 0;
    while (!(selected & (1u << s_discovery_state.current))) {
        s_discovery_state.current++;
    }
    s_discovery_state.active = true;
    s_discovery_state.restored = false;
    s_discovery_state.state = SVC_MESH_DISCOVERY_TUNING;
    s_discovery_state.revision++;
    s_discovery_cancel = s_discovery_error = false;
    s_discovery_retry_us = 0;
    unlock();
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
    return SVC_MESH_TX_OK;
}
void svc_mesh_discovery_stop(void)
{
    lock();
    if (s_discovery_state.active) {
        s_discovery_cancel = true;
    }
    unlock();
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
}
bool svc_mesh_discovery_active(void)
{
    lock();
    const bool active = s_discovery_state.active;
    unlock();
    return active;
}
void svc_mesh_discovery_snapshot(svc_mesh_discovery_t *out)
{
    if (!out) {
        return;
    }
    const bool radio_on = !os_airplane() && os_radio_on(OS_RADIO_MESH);
    const bool lent = board_lora_lent() && !board_lora_lent_to_background();
    lock();
    *out = s_discovery_state;
    out->start_error = !s_configured || !radio_on                              ? SVC_MESH_TX_NO_RADIO
                       : lent || s_want_reconfigure || discovery_busy_locked() ? SVC_MESH_TX_BUSY
                                                                               : SVC_MESH_TX_OK;
    out->remaining_s =
        out->state == SVC_MESH_DISCOVERY_LISTENING && s_discovery_deadline_us > esp_timer_get_time()
            ? (uint32_t)((s_discovery_deadline_us - esp_timer_get_time() + 999999) / 1000000)
            : 0;
    unlock();
}
bool svc_mesh_discovery_item(unsigned index, mesh_discovery_target_t *target, mesh_discovery_result_t *result)
{
    lock();
    const bool found = index < s_discovery.count;
    if (found) {
        const mesh_discovery_entry_t *e = &s_discovery.entries[index];
        if (target) {
            *target = e->target;
        }
        if (result) {
            mesh_discovery_result(e, result);
            if (s_discovery_state.state == SVC_MESH_DISCOVERY_LISTENING &&
                index == s_discovery_state.current) {
                result->elapsed_s = (uint32_t)((esp_timer_get_time() - s_discovery_started_us) / 1000000);
            }
        }
    }
    unlock();
    return found;
}
unsigned svc_mesh_discovery_rank(uint8_t out[MESH_DISCOVERY_MAX])
{
    lock();
    const unsigned count = mesh_discovery_rank(&s_discovery, out);
    unlock();
    return count;
}
bool svc_mesh_discovery_config(
    unsigned index, uint32_t generation, const mesh_config_t *latest, mesh_config_t *out)
{
    lock();
    bool unchanged = latest && mesh_config_profile_id(latest) == s_discovery.home_profile;
    /* A revoked/replaced channel key must not be resurrected from the scan's
     * snapshot merely because the radio-profile ID stayed the same. */
    const mesh_discovery_entry_t *home =
        s_discovery.count && s_discovery.entries[0].target.kind == MESH_DISCOVERY_CURRENT
            ? &s_discovery.entries[0]
            : NULL;
    unchanged = unchanged && home;
    for (unsigned c = 0; unchanged && c < MESH_CHANNEL_SLOTS; c++) {
        unchanged = mesh_channel_same(&latest->channels[c], &home->config.channels[c]);
    }
    if (unchanged && index < s_discovery.count &&
        s_discovery.entries[index].target.kind == MESH_DISCOVERY_SAVED) {
        const mesh_config_t *kept = mesh_profiles_find(s_discovery.entries[index].target.profile);
        unchanged = kept != NULL;
        for (unsigned c = 0; unchanged && c < MESH_CHANNEL_SLOTS; c++) {
            mesh_channel_t primary;
            const mesh_channel_t *channel = &kept->channels[c];
            if (c == 0 && !channel->enabled) {
                mesh_config_default_primary(kept, &primary);
                channel = &primary;
            }
            unchanged = mesh_channel_same(channel, &s_discovery.entries[index].config.channels[c]);
        }
    }
    const bool ok = !s_discovery_state.active && s_discovery_state.restored && index < s_discovery.count &&
                    s_discovery_state.generation == generation && latest && unchanged &&
                    mesh_discovery_config(&s_discovery.entries[index], latest, out);
    unlock();
    return ok;
}
static bool discovery_receive(const uint8_t *buf, size_t len, int rssi, float snr)
{
    lock();
    const bool active = s_discovery_state.active;
    if (active && s_discovery_state.state == SVC_MESH_DISCOVERY_LISTENING &&
        esp_timer_get_time() < s_discovery_deadline_us &&
        mesh_discovery_receive(&s_discovery, s_discovery_state.current, buf, len, rssi, snr)) {
        s_discovery_state.revision++;
    }
    unlock();
    return active;
}
static void discovery_tick(bool want)
{
    lock();
    if (!s_discovery_state.active) {
        unlock();
        return;
    }
    unlock();
    discovery_screen_hold(true);
    lock();
    const int64_t now = esp_timer_get_time();
    if (!want || s_want_reconfigure || (board_lora_lent() && !board_lora_lent_to_background())) {
        s_discovery_cancel = true;
    }
    unsigned index = s_discovery_state.current;
    mesh_discovery_entry_t *e = &s_discovery.entries[index];
    if (s_discovery_state.state == SVC_MESH_DISCOVERY_LISTENING &&
        (s_discovery_cancel || now >= s_discovery_deadline_us)) {
        e->result.elapsed_s = (uint32_t)((now - s_discovery_started_us) / 1000000);
        if (e->result.elapsed_s > s_discovery_state.dwell_s) {
            e->result.elapsed_s = s_discovery_state.dwell_s;
        }
        e->result.complete = !s_discovery_cancel;
        unsigned next = index + 1;
        while (next < s_discovery.count && !(s_discovery_state.selected & (1u << next))) {
            next++;
        }
        if (!s_discovery_cancel && next < s_discovery.count) {
            s_discovery_state.current = next;
            s_discovery_state.state = SVC_MESH_DISCOVERY_TUNING;
        } else {
            s_discovery_state.state = SVC_MESH_DISCOVERY_RESTORING;
        }
        s_discovery_state.revision++;
    }
    if (s_discovery_cancel) {
        s_discovery_state.state = SVC_MESH_DISCOVERY_RESTORING;
    }
    const svc_mesh_discovery_state_t state = s_discovery_state.state;
    index = s_discovery_state.current;
    const mesh_radio_cfg_t radio = state == SVC_MESH_DISCOVERY_RESTORING
                                       ? s_discovery_home_radio
                                       : s_discovery.entries[index].target.radio;
    const bool wait = board_lora_lent() || now < s_discovery_retry_us;
    unlock();
    if (state != SVC_MESH_DISCOVERY_TUNING && state != SVC_MESH_DISCOVERY_RESTORING) {
        return;
    }
    if (wait) {
        return;
    }
    mesh_phy()->listen_only(true);
    const bool ok = mesh_phy()->configure(&radio);
    if (state == SVC_MESH_DISCOVERY_RESTORING && ok) {
        mesh_phy()->listen_only(false);
        board_lora_session_reserve(false);
    }
    lock();
    if (state == SVC_MESH_DISCOVERY_TUNING) {
        if (ok) {
            s_discovery.entries[index].result.started = true;
            s_discovery_started_us = esp_timer_get_time();
            s_discovery_deadline_us = s_discovery_started_us + (int64_t)s_discovery_state.dwell_s * 1000000;
            s_discovery_state.state = SVC_MESH_DISCOVERY_LISTENING;
        } else {
            s_discovery.entries[index].result.failed = true;
            s_discovery_error = true;
            s_discovery_state.state = SVC_MESH_DISCOVERY_RESTORING;
        }
    } else if (ok) {
        s_discovery_state.state = s_discovery_error    ? SVC_MESH_DISCOVERY_FAILED
                                  : s_discovery_cancel ? SVC_MESH_DISCOVERY_STOPPED
                                                       : SVC_MESH_DISCOVERY_DONE;
        s_discovery_state.active = false;
        s_discovery_state.restored = true;
        ESP_LOGI(TAG, "discovery: home radio restored");
    } else {
        s_discovery_error = true;
        s_discovery_retry_us = esp_timer_get_time() + 2000000LL;
    }
    s_discovery_state.revision++;
    const bool finished = !s_discovery_state.active;
    unlock();
    if (finished) {
        discovery_screen_hold(false);
    }
}
#ifdef AETHER_SIM
void svc_mesh_test_discovery_due(void)
{
    lock();
    if (s_discovery_state.state == SVC_MESH_DISCOVERY_LISTENING) {
        s_discovery_started_us = esp_timer_get_time() - (int64_t)s_discovery_state.dwell_s * 1000000;
        s_discovery_deadline_us = esp_timer_get_time() - 1;
    }
    unlock();
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
}
#endif
