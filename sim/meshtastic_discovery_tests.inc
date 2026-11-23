static bool discovery_wait_state(svc_mesh_discovery_state_t wanted)
{
    svc_mesh_discovery_t state;
    for (unsigned i = 0; i < 800; i++) {
        svc_mesh_discovery_snapshot(&state);
        if (state.state == wanted) {
            return true;
        }
        settle(5);
    }
    return false;
}
static void discovery_wait_ready(void)
{
    svc_mesh_discovery_t state;
    for (unsigned i = 0; i < 800; i++) {
        svc_mesh_discovery_snapshot(&state);
        if (state.start_error == SVC_MESH_TX_OK) {
            return;
        }
        settle(5);
    }
}
static int discovery_target_index(const char *name, mesh_discovery_kind_t kind)
{
    svc_mesh_discovery_t state;
    svc_mesh_discovery_snapshot(&state);
    for (unsigned i = 0; i < state.count; i++) {
        mesh_discovery_target_t target;
        if (svc_mesh_discovery_item(i, &target, NULL) && !strcmp(target.name, name) && target.kind == kind) {
            return (int)i;
        }
    }
    return -1;
}
static void discovery_incoming(const mesh_config_t *cfg, uint32_t id)
{
    /* Ordinary primary-channel text with a response/ACK request. A passive
     * observer must decode/count it without invoking either response path. */
    mesh_header_t h = {
        .from = 0x8a62558c, .to = cfg->node_num, .id = id, .hop_start = 3, .hop_limit = 3, .want_ack = true};
    const mesh_data_t data = {.portnum = 1,
        .payload = (const uint8_t *)"Discovery fixture",
        .payload_len = 17,
        .want_response = true,
        .has_bitfield = true,
        .bitfield = 2};
    uint8_t frame[255];
    const size_t n = mesh_msg_build(&cfg->channels[0], &h, &data, frame, sizeof frame);
    step("discovery: incoming fixture builds", n > 16);
    mesh_phy_fake_receive(frame, n, -100, 4);
    settle(50);
}
static void discovery_screen_idle(bool awake)
{
    const int timeout = os_power_screen_timeout();
    os_power_set_screen_timeout(1);
    os_power_wake();
    /* Release only the harness's hold, so this checks the real idle watchdog
     * rather than a counter that mirrors the discovery implementation. */
    os_power_wake_unlock();
    const int64_t until = esp_timer_get_time() + 2500000LL;
    while (esp_timer_get_time() < until) {
        settle(5);
    }
    step(awake ? "discovery: active session prevents idle sleep outside the app"
               : "discovery: inactive session allows the ordinary idle timeout",
        os_power_screen_is_on() == awake);
    os_power_wake_lock();
    os_lock_unlock();
    os_power_set_screen_timeout(timeout);
}
static void mesh_test_discovery(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    mesh_config_t home;
    mesh_test_config_defaults(&home, 0x6b259ffd);
    mesh_config_apply_community(&home, "SFNarrow");
    home.override_freq_hz = 869617981u;
    home.channels[1] = home.channels[0];
    strcpy(home.channels[1].name, "Private");
    home.channels[1].psk_len = 32;
    memset(home.channels[1].psk, 0x42, 32);
    mesh_config_reprepare(&home);
    mesh_config_save(&home);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    settle(1500);
    step("discovery: compatible catalog prepares", svc_mesh_discovery_prepare() == SVC_MESH_TX_OK);
    const int lf = discovery_target_index("LongFast", MESH_DISCOVERY_PRESET);
    step("discovery: all seven EU868 presets and exact community home are available",
        lf >= 0 && discovery_target_index("LongSlow", MESH_DISCOVERY_PRESET) >= 0 &&
            discovery_target_index("LongMod", MESH_DISCOVERY_PRESET) >= 0 &&
            discovery_target_index("ShortTurbo", MESH_DISCOVERY_PRESET) < 0);
    mesh_discovery_target_t active;
    svc_mesh_discovery_item(0, &active, NULL);
    step("discovery: active SFNarrow replaces the community template with its exact frequency",
        discovery_target_index("SFNarrow", MESH_DISCOVERY_CURRENT) == 0 &&
            active.radio.freq_hz == 869617981u &&
            discovery_target_index("SFNarrow", MESH_DISCOVERY_COMMUNITY) < 0);
    const uint32_t selected = 1u | (1u << (lf >= 0 ? lf : 1));
    discovery_wait_ready();
    const mesh_conv_t conv = {.channel = 0};
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    step("discovery: ordinary traffic can queue before scan",
        svc_mesh_send_text(&conv, "Wait for delivery") == SVC_MESH_TX_OK);
    settle(200);
    step("discovery: pending transmission prevents scan",
        svc_mesh_discovery_start(selected, 60) == SVC_MESH_TX_BUSY);
    discovery_screen_idle(false);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    discovery_wait_ready();
    mesh_msgs_clear();
    mesh_nodedb_clear();
    char before[16384], after[16384];
    const int before_n = os_store_read(MESH_CONFIG_PATH, before, sizeof before);
    const mesh_radio_cfg_t rf_before = *mesh_phy_fake_cfg();
    step("discovery: scan starts without changing persisted config",
        svc_mesh_discovery_start(selected, 60) == SVC_MESH_TX_OK);
    step("discovery: first dwell opens", discovery_wait_state(SVC_MESH_DISCOVERY_LISTENING));
    discovery_screen_idle(true);
    const int sent = mesh_phy_fake_sent_count();
    discovery_incoming(&home, 0x7d000001);
    discovery_incoming(&home, 0x7d000001);
    mesh_discovery_result_t result;
    svc_mesh_discovery_item(0, NULL, &result);
    step("discovery: matched decode counts one origin and deduplicates relay copies",
        result.nodes == 1 && result.packets == 1 && result.duplicates == 1);
    step("discovery: observer does not alter normal node/chat stores",
        mesh_msgs_count() == 0 && mesh_nodedb_count() == 0);
    step("discovery: sends rejected while passive",
        svc_mesh_send_text(&conv, "Must not send") == SVC_MESH_TX_BUSY && mesh_msgs_count() == 0);
    uint8_t dummy[20] = {0};
    step("discovery: PHY gate rejects even a direct submission",
        !mesh_phy()->submit(0x7d00ffff, dummy, sizeof dummy, 0));
    svc_mesh_test_due_telemetry();
    svc_mesh_test_due_status();
    settle(800);
    step("discovery: ACKs, requests and periodic workers emit no frames", mesh_phy_fake_sent_count() == sent);
    svc_mesh_test_discovery_due();
    settle(250);
    step("discovery: next dwell opens", discovery_wait_state(SVC_MESH_DISCOVERY_LISTENING));
    mesh_config_t public_cfg;
    mesh_test_config_defaults(&public_cfg, home.node_num);
    discovery_incoming(&public_cfg, 0x7d000001);
    svc_mesh_discovery_item((unsigned)(lf >= 0 ? lf : 1), NULL, &result);
    step("discovery: identical packet IDs are independent across radio targets", result.packets == 1);
    svc_mesh_test_discovery_due();
    step("discovery: completion restores the original radio",
        discovery_wait_state(SVC_MESH_DISCOVERY_DONE) &&
            !memcmp(mesh_phy_fake_cfg(), &rf_before, sizeof rf_before));
    discovery_screen_idle(false);
    const int after_n = os_store_read(MESH_CONFIG_PATH, after, sizeof after);
    step("discovery: home identity, channels and permissions are byte-exact",
        before_n > 0 && after_n == before_n && !memcmp(before, after, (size_t)before_n));
    svc_mesh_discovery_t state;
    svc_mesh_discovery_snapshot(&state);
    mesh_config_t next;
    mesh_config_load(&home);
    step("discovery: observed public target can be applied while preserving identity",
        svc_mesh_discovery_config((unsigned)lf, state.generation, &home, &next) &&
            next.node_num == home.node_num && !memcmp(next.pkc_private, home.pkc_private, 32) &&
            !next.position_enabled && !next.telemetry_enabled && !next.beacon_enabled);
    step("discovery: stale generation cannot apply another result",
        !svc_mesh_discovery_config((unsigned)lf, state.generation + 1, &home, &next));
    mesh_config_t replaced = home;
    replaced.channels[1].psk[0] ^= 1;
    mesh_config_reprepare(&replaced);
    step("discovery: a replaced key invalidates results on the same RF profile",
        !svc_mesh_discovery_config((unsigned)lf, state.generation, &replaced, &next));
    discovery_wait_ready();
    step("discovery: another scan can start", svc_mesh_discovery_start(1, 60) == SVC_MESH_TX_OK);
    discovery_wait_state(SVC_MESH_DISCOVERY_LISTENING);
    svc_mesh_discovery_stop();
    step("discovery: stop restores home and retains partial results",
        discovery_wait_state(SVC_MESH_DISCOVERY_STOPPED));
    discovery_screen_idle(false);
    discovery_wait_ready();
    mesh_phy_fake_fail_configure(3);
    step(
        "discovery: tune failure enters restoration", svc_mesh_discovery_start(1, 60) == SVC_MESH_TX_OK &&
                                                          discovery_wait_state(SVC_MESH_DISCOVERY_RESTORING));
    settle(150);
    svc_mesh_discovery_snapshot(&state);
    step("discovery: failed restoration keeps TX gated",
        state.active && !state.restored &&
            svc_mesh_send_text(&conv, "Must still not send") == SVC_MESH_TX_BUSY &&
            !mesh_phy()->submit(0x7d00fffe, dummy, sizeof dummy, 0));
    discovery_screen_idle(true);
    step("discovery: restoration retries before releasing the radio",
        discovery_wait_state(SVC_MESH_DISCOVERY_FAILED) &&
            !memcmp(mesh_phy_fake_cfg(), &rf_before, sizeof rf_before));
    discovery_screen_idle(false);
    discovery_wait_ready();
    step("discovery: retune interruption test starts", svc_mesh_discovery_start(1, 60) == SVC_MESH_TX_OK);
    discovery_wait_state(SVC_MESH_DISCOVERY_LISTENING);
    mesh_config_t changed = home;
    changed.use_preset = true;
    changed.community_profile[0] = 0;
    strcpy(changed.preset, "MediumFast");
    changed.override_freq_hz = 0;
    changed.slot = 0;
    mesh_config_save(&changed);
    svc_mesh_reconfigure();
    settle(1500);
    mesh_config_t actual;
    mesh_config_load(&actual);
    svc_mesh_discovery_snapshot(&state);
    step("discovery: a newer configuration interrupts discovery without overwriting it",
        !state.active && !strcmp(actual.preset, "MediumFast") && mesh_phy_fake_cfg()->spread_factor == 9);
    discovery_screen_idle(false);
    step("discovery: new catalog prepares on current region", svc_mesh_discovery_prepare() == SVC_MESH_TX_OK);
    discovery_wait_ready();
    step("discovery: radio-off interruption test starts", svc_mesh_discovery_start(1, 60) == SVC_MESH_TX_OK);
    discovery_wait_state(SVC_MESH_DISCOVERY_LISTENING);
    os_radio_set(OS_RADIO_MESH, false);
    settle(1200);
    svc_mesh_discovery_snapshot(&state);
    step("discovery: radio-off cancels scan and remains off",
        !state.active && state.restored && !svc_mesh_running());
    discovery_screen_idle(false);
    /* The persistence API must preserve a private primary even when a public
     * result uses exactly the same RF profile (no profile-ID transition). */
    mesh_config_t private_cfg;
    mesh_test_config_defaults(&private_cfg, home.node_num);
    strcpy(private_cfg.channels[0].name, "Private2");
    private_cfg.channels[0].psk_len = 32;
    memset(private_cfg.channels[0].psk, 0x53, 32);
    mesh_config_reprepare(&private_cfg);
    mesh_config_save(&private_cfg);
    mesh_test_config_defaults(&next, home.node_num);
    step("discovery: chosen channels persist on the same radio profile",
        mesh_config_save_selected_channels(&next) && mesh_config_load(&actual) &&
            actual.channels[0].psk_len == 1 && actual.channels[0].psk[0] == 1 && actual.channels[1].enabled &&
            !strcmp(actual.channels[1].name, "Private2") && actual.channels[1].psk_len == 32 &&
            actual.channels[1].psk[0] == 0x53);
}
