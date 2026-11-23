/* Separate simulator processes exercise actual checkpoint reads/writes. */
static void history_test_gps(bool moved)
{
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(true);
    board_sim_gnss_position(moved ? 414160000 : 404160000, -36920000);
    svc_gnss_acquire();
    for (int i = 0; i < 600; i++) {
        gnss_state_t fix;
        svc_gnss_state(&fix);
        if (svc_gnss_recent_fix(5000) && fix.sats_used >= 4 &&
            fabs(fix.lat - (moved ? 41.416 : 40.416)) < 0.0001) {
            break;
        }
        settle(5);
    }
    gnss_state_t fix;
    svc_gnss_state(&fix);
    step("history: test-owned GPS has a reliable fresh fix", svc_gnss_recent_fix(5000) && fix.sats_used >= 4);
}

static void history_test_flush(void)
{
    uint32_t before = 0, writes = 0;
    svc_mesh_test_history_state(NULL, NULL, NULL, NULL, &before);
    svc_mesh_test_history_flush();
    for (int i = 0; i < 400; i++) {
        svc_mesh_test_history_state(NULL, NULL, NULL, NULL, &writes);
        if (writes > before) {
            break;
        }
        settle(5);
    }
    step("history: checkpoint completes an actual atomic write", writes == before + 1);
}

static uint8_t history_test_query(const mesh_config_t *cfg, uint32_t peer, svc_mesh_query_kind_t kind)
{
    const int start = mesh_phy_fake_sent_count();
    step("history: query queues", svc_mesh_query_start(peer, kind) == SVC_MESH_TX_OK);
    remote_wait(kind, peer);
    svc_mesh_query_t q;
    svc_mesh_query_snapshot(peer, kind, &q);
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *f = mesh_phy_fake_sent(i, &n);
        mesh_header_t h;
        if (mesh_header_unpack(f, n, &h) && h.id == q.request_id && h.to == peer) {
            return h.next_hop;
        }
    }
    (void)cfg;
    step("history: outgoing query was captured", false);
    return 255;
}

static void mesh_test_history(void)
{
    const char *mode = getenv("AETHER_TEST_MESH_HISTORY");
    const bool seed = !strcmp(mode, "seed"), moved = !strcmp(mode, "moved");
    const bool no_gps = !strcmp(mode, "nogps"), delayed = !strcmp(mode, "delayed"),
               live = !strcmp(mode, "delayed-live");
    const bool unknown = !strcmp(mode, "unknown"), expired = !strcmp(mode, "expired"),
               stale = !strcmp(mode, "stale");
    const bool mismatch = !strcmp(mode, "context"), corrupt = !strcmp(mode, "corrupt"),
               failure = !strcmp(mode, "write-failure");
    const uint32_t peer = 0x5511cc33;
    mesh_config_t cfg;
    if (seed) {
        mesh_test_config_defaults(&cfg, 0x6b259ffd);
        step("history: fixture config saved", mesh_config_save(&cfg));
    } else {
        step("history: persisted config loads", mesh_config_load(&cfg));
    }
    if (mismatch) {
        cfg.channels[0].psk[0] ^= 2;
        step("history: changed channel saved", mesh_config_save(&cfg));
    }
    const bool gps = !(no_gps || unknown || delayed || live);
    if (gps) {
        history_test_gps(moved);
    } else {
        svc_gnss_set_enabled(false);
        settle(100);
    }
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    for (int i = 0; i < 600 && !svc_mesh_running(); i++) {
        settle(5);
    }
    settle(600);
    step("history: configured radio starts", svc_mesh_running());
    unsigned candidates = 99, samples = 99;
    bool restored = true;
    uint32_t reads = 0, writes = 0;
    svc_mesh_test_history_state(&candidates, &samples, &restored, &reads, &writes);
    if (seed) {
        step("history: first boot has no recovered evidence", !candidates && !samples && !restored && !reads);
        step("history: first query has no directed hint",
            history_test_query(&cfg, peer, SVC_MESH_QUERY_DEVICE) == 0);
        svc_mesh_query_t q;
        svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
        const uint8_t report[] = {0x12, 2, 8, 82};
        remote_inject(&cfg, peer, 67, report, sizeof report, q.request_id, false, 0x33, 3);
        for (unsigned i = 1; i <= 45; i++) {
            remote_inject(&cfg, 0x11000000 + i, 67, report, sizeof report, 0, false, (uint8_t)i, 3);
        }
        history_test_flush();
        svc_mesh_test_history_state(&candidates, &samples, &restored, &reads, &writes);
        step("history: live evidence and confirmed route are checkpointed",
            !candidates && samples >= 40 && !restored && writes == 1);
    } else if (unknown || delayed || live) {
        step("history: unknown clock reads no checkpoint", !reads && !candidates && !samples && !restored);
        if (live) {
            const uint8_t report[] = {0x12, 2, 8, 82};
            remote_inject(&cfg, 0x11221122, 67, report, sizeof report, 0, false, 0x22, 3);
        }
        if (delayed || live) {
            svc_mesh_test_history_clock(true, 1704067400);
            settle(800);
            svc_mesh_test_history_state(&candidates, &samples, &restored, &reads, &writes);
            step("history: trustworthy delayed clock reads the actual checkpoint", reads == 1);
            step(live ? "history: delayed recovery preserves fresh live observations"
                      : "history: delayed recovery restores candidates conservatively",
                live ? !candidates && samples == 1 && !restored
                     : candidates == 1 && samples >= 40 && restored);
        }
    } else if (moved || mismatch || corrupt || stale) {
        step("history: changed location/context or invalid checkpoint stays conservative",
            !candidates && !samples && !restored);
    } else {
        step("history: separate process validated a physical checkpoint read", reads == 1);
        step("history: old adaptive evidence needs fresh validation", samples >= 40 && restored);
        step("history: expired routes are discarded independently of histogram",
            candidates == (expired ? 0 : 1));
        svc_mesh_stats_t stats;
        svc_mesh_stats(&stats);
        step("history: recovered density cannot lower startup hops",
            !stats.hops_warm && stats.automatic_hops == cfg.hop_limit);
        if (failure) {
            step("history: failed-write directory created", mkdir("/store/mesh-history.bin.tmp", 0700) == 0);
            svc_mesh_test_history_flush();
            settle(800);
            svc_mesh_test_history_state(NULL, NULL, NULL, NULL, &writes);
            step("history: failed publish does not count as a checkpoint", writes == 0);
            step("history: write obstruction removed", rmdir("/store/mesh-history.bin.tmp") == 0);
            history_test_flush();
        } else {
            step("history: no post-boot neighbor means flooding",
                history_test_query(&cfg, peer, SVC_MESH_QUERY_DEVICE) == 0);
            const uint8_t user[] = {0x12, 5, 'R', 'i', 's', 'c', 'o'};
            remote_inject(&cfg, peer, MESH_PORT_NODEINFO, user, sizeof user, 0, false, 0x33, 3);
            step("history: restored candidate requires fresh relay and local location",
                history_test_query(&cfg, peer, SVC_MESH_QUERY_ENVIRONMENT) ==
                    ((no_gps || expired) ? 0 : 0x33));
            step("history: provisional route cannot get a second try",
                history_test_query(&cfg, peer, SVC_MESH_QUERY_POWER) == 0);
            if (no_gps) {
                step("history: validation never enables GPS", !svc_gnss_enabled() && !svc_gnss_running());
            }
            if (!no_gps && !expired) {
                history_test_flush();
                svc_mesh_reconfigure();
                settle(1000);
                remote_inject(&cfg, peer, MESH_PORT_NODEINFO, user, sizeof user, 0, false, 0x33, 3);
                step("history: reconfigure cannot reset the one-probe guard",
                    history_test_query(&cfg, peer, SVC_MESH_QUERY_HEALTH) == 0);
                svc_mesh_test_history_clock(true, 1704067200);
                settle(800);
                svc_mesh_test_history_state(&candidates, &samples, &restored, NULL, NULL);
                step("history: clock rollback clears recovered evidence",
                    !candidates && !samples && !restored);
            }
        }
    }
    mesh_config_load(&cfg);
    step("history: persistence never enables outgoing position or telemetry",
        !cfg.position_enabled && !cfg.telemetry_enabled);
    os_radio_set(OS_RADIO_MESH, false);
    settle(400);
    if (gps) {
        svc_gnss_release();
    }
    svc_gnss_set_enabled(false);
}
