#include "os_time.h"

static void position_test_start(mesh_config_t *cfg)
{
    step("position: fixture saved", mesh_config_save(cfg));
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    for (int i = 0; i < 600 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("position: radio starts", svc_mesh_running());
    settle(500);
}
static uint32_t position_test_inject(const mesh_config_t *cfg, int channel, uint32_t peer,
    const uint8_t *payload, size_t size, bool query, bool mqtt)
{
    mesh_header_t h = {.from = peer,
        .to = cfg->node_num,
        .id = ++remote_rx_id,
        .hop_start = 3,
        .hop_limit = 3,
        .relay_node = (uint8_t)peer,
        .via_mqtt = mqtt};
    mesh_data_t data = {
        .portnum = MESH_PORT_POSITION, .payload = payload, .payload_len = size, .want_response = query};
    uint8_t frame[255];
    size_t len = mesh_msg_build(&cfg->channels[channel], &h, &data, frame, sizeof frame);
    step("position: independent payload fits", len > 16);
    mesh_phy_fake_receive(frame, len, -65, 7);
    settle(100);
    return h.id;
}
static bool position_test_response(
    const mesh_config_t *cfg, int start, uint32_t request, mesh_pos_t *pos, int *channel)
{
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *f = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[239];
        mesh_msg_t msg;
        bool decoded = mesh_msg_parse(f, n, cfg->channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg);
        if (!decoded) {
            uint8_t pub[32], shared[32];
            mesh_pkc_public(SECURITY_PEER_PRIV, pub);
            if (mesh_pkc_shared(cfg->pkc_private, pub, shared)) {
                decoded = mesh_msg_parse_pkc(f, n, shared, scratch, sizeof scratch, &msg);
            }
        }
        if (!decoded || msg.data.portnum != 3 || msg.data.request_id != request || msg.data.want_response) {
            continue;
        }
        if (channel) {
            *channel = msg.channel;
        }
        return mesh_pos_decode(msg.data.payload, msg.data.payload_len, pos);
    }
    return false;
}
static void mesh_test_position_channels(void)
{
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    cfg.position_enabled = true;
    for (int i = 1; i <= 2; i++) {
        cfg.channels[i].enabled = true;
        cfg.channels[i].psk_len = 16;
        for (unsigned k = 0; k < 16; k++) {
            cfg.channels[i].psk[k] = (uint8_t)(k + 10 * i);
        }
        snprintf(cfg.channels[i].name, sizeof cfg.channels[i].name, "Private%d", i);
        cfg.channels[i].position_precision = i == 1 ? 32 : 13;
    }
    mesh_config_reprepare(&cfg);
    board_sim_gnss_position(404160000, -36920000);
    board_sim_gnss_fix(true);
    svc_gnss_set_enabled(true);
    position_test_start(&cfg);
    mesh_pos_t pos = {0};
    int channel = -1;
    bool periodic = false;
    for (int i = 0; i < 800; i++) {
        if (position_test_response(&cfg, 0, 0, &pos, &channel)) {
            periodic = true;
            break;
        }
        settle(5);
    }
    step("position: first permitted private channel broadcasts exact position",
        periodic && channel == 1 && pos.precision_bits == 32 && pos.latitude_i == 404160000 &&
            pos.longitude_i == -36920000 && !pos.has_altitude);
    svc_mesh_test_expire_queries();
    int before = mesh_phy_fake_sent_count();
    uint32_t id = position_test_inject(&cfg, 0, 0x5511cc33, NULL, 0, true, false);
    settle(900);
    step("position: public channel cannot borrow private permission",
        !position_test_response(&cfg, before, id, &pos, NULL));
    svc_mesh_test_expire_queries();
    before = mesh_phy_fake_sent_count();
    id = position_test_inject(&cfg, 2, 0x5511cc33, NULL, 0, true, false);
    settle(1100);
    step("position: secondary query replies on its own channel at its own precision",
        position_test_response(&cfg, before, id, &pos, &channel) && channel == 2 &&
            pos.precision_bits == 13 && ((uint32_t)pos.latitude_i & 0x7ffffu) == 0x40000u &&
            ((uint32_t)pos.longitude_i & 0x7ffffu) == 0x40000u);
    uint8_t pub[32], shared[32], frame[255];
    mesh_pkc_public(SECURITY_PEER_PRIV, pub);
    const uint32_t pkpeer = 0x8a62558c;
    mesh_nodedb_heard(pkpeer, (uint32_t)time(NULL), -65, 7, 0);
    mesh_nodedb_set_pkc(pkpeer, pub);
    mesh_pkc_shared(cfg.pkc_private, pub, shared);
    mesh_header_t ph = {
        .from = pkpeer, .to = cfg.node_num, .id = ++remote_rx_id, .hop_start = 3, .hop_limit = 3};
    mesh_data_t pd = {.portnum = MESH_PORT_POSITION, .want_response = true};
    size_t pn = mesh_msg_build_pkc(shared, &ph, &pd, 0x12345678, frame, sizeof frame);
    svc_mesh_test_expire_queries();
    before = mesh_phy_fake_sent_count();
    mesh_phy_fake_receive(frame, pn, -65, 7);
    settle(1000);
    step("position: a PKI request without channel context cannot borrow a private permission",
        !position_test_response(&cfg, before, ph.id, &pos, NULL));
    svc_mesh_test_expire_queries();
    before = mesh_phy_fake_sent_count();
    id = position_test_inject(&cfg, 2, pkpeer, NULL, 0, true, false);
    settle(1100);
    step("position: PKI response preserves the private query channel's precision",
        position_test_response(&cfg, before, id, &pos, &channel) && channel < 0 && pos.precision_bits == 13);
    cfg.channels[0].position_precision = 32;
    mesh_config_save(&cfg);
    svc_mesh_reconfigure();
    settle(1100);
    svc_mesh_test_expire_queries();
    before = mesh_phy_fake_sent_count();
    id = position_test_inject(&cfg, 0, 0x5511cc33, NULL, 0, true, false);
    settle(1000);
    step("position: public precision is capped independently of saved request",
        position_test_response(&cfg, before, id, &pos, &channel) && channel == 0 && pos.precision_bits == 15);
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    svc_mesh_test_expire_queries();
    before = mesh_phy_fake_sent_count();
    id = position_test_inject(&cfg, 2, 0x5511cc33, NULL, 0, true, false);
    settle(700);
    cfg.channels[2].position_precision = 0;
    cfg.channels[0].position_precision = 0;
    cfg.channels[1].position_precision = 0;
    mesh_config_save(&cfg);
    svc_mesh_reconfigure();
    settle(600);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    settle(900);
    step("position: revoking consent cancels a prepared response",
        !position_test_response(&cfg, before, id, &pos, NULL));
    os_radio_set(OS_RADIO_MESH, false);
    settle(400);
    svc_gnss_set_enabled(false);
}

static void mesh_test_clock_origin(void)
{
    svc_gnss_set_enabled(false);
    settle(300);
    os_radio_set(OS_RADIO_MESH, false);
    svc_mesh_start();
    settle(600);
    const char *mode = getenv("AETHER_TEST_CLOCK_ORIGIN");
    if (!strcmp(mode, "seed")) {
        os_time_test_reset(OS_TIME_NONE, 0);
        step("clock origin: fallback commits its weak origin",
            os_time_set_mesh_utc(1704067300) && os_time_source() == OS_TIME_MESH);
    } else if (!strcmp(mode, "weak-restart")) {
        step("clock origin: persisted mesh origin cannot be promoted to RTC after restart",
            os_time_source() == OS_TIME_MESH && !os_time_is_trusted());
        uint32_t reads = 99;
        svc_mesh_test_history_state(NULL, NULL, NULL, &reads, NULL);
        step("clock origin: weak time cannot read a valid persisted routing checkpoint", reads == 0);
    } else if (!strcmp(mode, "strong-seed")) {
        os_time_set_utc(1800000000);
        step("clock origin: authoritative sync clears the weak marker",
            os_time_source() == OS_TIME_EXTERNAL && os_time_is_trusted());
        settle(700);
        uint32_t reads = 0;
        svc_mesh_test_history_state(NULL, NULL, NULL, &reads, NULL);
        step("clock origin: a reliable clock permits the actual checkpoint read", reads == 1);
    } else {
        step("clock origin: a locally seeded internal RTC stays above mesh",
            os_time_source() == OS_TIME_RTC && os_time_is_trusted() && !os_time_set_mesh_utc(1704067300));
    }
}

static void mesh_test_mesh_time(void)
{
    svc_gnss_set_enabled(false);
    settle(500);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    cfg.channels[1] = cfg.channels[0];
    strcpy(cfg.channels[1].name, "Other");
    mesh_config_reprepare(&cfg);
    position_test_start(&cfg);
    const time_t host_before = time(NULL);
    os_time_test_reset(OS_TIME_NONE, 0);
    /* Position.time=fixed32 field 4, location_source=INTERNAL varint field 5.
     * 1704067300 is 2024-01-01T00:01:40Z, independent of the host clock. */
    const uint8_t valid[] = {0x25, 0xe4, 0, 0x92, 0x65, 0x28, 2};
    const uint8_t manual[] = {0x25, 0xe4, 0, 0x92, 0x65, 0x28, 1};
    const uint8_t absent[] = {0x25, 0xe4, 0, 0x92, 0x65};
    const uint8_t future_source[] = {0x25, 0xe4, 0, 0x92, 0x65, 0x28, 4};
    const uint8_t invalid[] = {0x25, 1, 0, 0, 0, 0x28, 2};
    position_test_inject(&cfg, 1, 0x5511cc33, valid, sizeof valid, false, false);
    settle(300);
    step("mesh time: a secondary channel cannot set the clock", os_time_source() == OS_TIME_NONE);
    position_test_inject(&cfg, 0, 0x5511cc33, valid, sizeof valid, false, true);
    settle(300);
    step("mesh time: MQTT cannot set the clock", os_time_source() == OS_TIME_NONE);
    position_test_inject(&cfg, 0, 0x5511cc33, manual, sizeof manual, false, false);
    position_test_inject(&cfg, 0, 0x5511cc33, absent, sizeof absent, false, false);
    position_test_inject(&cfg, 0, 0x5511cc33, future_source, sizeof future_source, false, false);
    position_test_inject(&cfg, 0, 0x5511cc33, invalid, sizeof invalid, false, false);
    settle(400);
    step("mesh time: unknown/manual sources and implausible UTC are rejected",
        os_time_source() == OS_TIME_NONE);
    const unsigned writes = board_sim_rtc_writes();
    position_test_inject(&cfg, 0, 0x5511cc33, valid, sizeof valid, false, false);
    settle(500);
    step("mesh time: a valid primary packet supplies the missing hour without coordinates",
        os_time_source() == OS_TIME_MESH && os_time_is_set() && !os_time_is_trusted() &&
            os_time_now() >= 1704067300 && os_time_now() <= 1704067305);
    step("mesh time: a fallback is never written into the independent RTC", board_sim_rtc_writes() == writes);
    step("mesh time: simulator did not set the host clock",
        time(NULL) >= host_before && time(NULL) - host_before < 30);
    step("mesh time: further mesh samples cannot continuously steer the clock",
        !os_time_set_mesh_utc(1800000000));
    board_sim_rtc_valid(false);
    os_time_test_reset(OS_TIME_NONE, 1704067400);
    os_time_restore_from_rtc();
    step("mesh time: warm retained fallback is still weak",
        os_time_source() == OS_TIME_MESH && !os_time_is_trusted());
    os_time_set_utc(1800000000);
    step("mesh time: GNSS/Internet replaces the fallback",
        os_time_source() == OS_TIME_EXTERNAL && os_time_is_trusted() && os_time_now() >= 1800000000);
    position_test_inject(&cfg, 0, 0x5511cc33, valid, sizeof valid, false, false);
    settle(400);
    step("mesh time: mesh cannot overwrite authoritative time",
        os_time_source() == OS_TIME_EXTERNAL && os_time_now() >= 1800000000);
    os_time_test_reset(OS_TIME_NONE, 1760000000);
    os_time_restore_from_rtc();
    step("mesh time: valid retained internal RTC precedes mesh",
        os_time_source() == OS_TIME_RTC && os_time_is_trusted() && !os_time_set_mesh_utc(1704067300));
    board_sim_rtc_valid(true);
    os_time_test_reset(OS_TIME_NONE, 0);
    os_time_restore_from_rtc();
    step("mesh time: board RTC also precedes mesh",
        os_time_source() == OS_TIME_RTC && !os_time_set_mesh_utc(1704067300));
    os_time_set_utc(1800000000);
    step("mesh time: authoritative sync can correct RTC time",
        os_time_source() == OS_TIME_EXTERNAL && os_time_now() >= 1800000000);
    step("mesh time: sharing remains off", !cfg.position_enabled && !cfg.telemetry_enabled);
    os_radio_set(OS_RADIO_MESH, false);
    settle(400);
}
