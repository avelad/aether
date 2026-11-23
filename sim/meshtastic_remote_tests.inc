/* Production-service tests. Request selectors and report bytes are literal
 * protobuf fixtures from the pinned telemetry/position schema. */
static uint32_t remote_rx_id = 0x73000000;
static void remote_inject(const mesh_config_t *cfg, uint32_t peer, uint32_t port, const uint8_t *payload,
    size_t size, uint32_t request, bool want_response, uint8_t relay, uint8_t hop_limit)
{
    uint8_t frame[255];
    mesh_header_t h = {.from = peer,
        .to = cfg->node_num,
        .id = ++remote_rx_id,
        .hop_start = 3,
        .hop_limit = hop_limit,
        .relay_node = relay};
    mesh_data_t d = {.portnum = port,
        .payload = payload,
        .payload_len = size,
        .request_id = request,
        .want_response = want_response};
    const size_t len = mesh_msg_build(&cfg->channels[0], &h, &d, frame, sizeof frame);
    step("remote: fixture fits", len > 16);
    mesh_phy_fake_receive(frame, len, -65, 7);
    settle(20);
}
static int remote_out(const mesh_config_t *cfg, int start, uint32_t port, uint32_t request_id,
    bool want_response, mesh_data_t *data, uint8_t *payload)
{
    int result = 0;
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t size;
        const uint8_t *frame = mesh_phy_fake_sent(i, &size);
        uint8_t scratch[239];
        mesh_msg_t msg;
        if (!mesh_msg_parse(frame, size, cfg->channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) ||
            msg.data.portnum != port || msg.data.request_id != request_id ||
            msg.data.want_response != want_response) {
            continue;
        }
        if (data) {
            *data = msg.data;
            memcpy(payload, msg.data.payload, msg.data.payload_len);
            data->payload = payload;
        }
        result++;
    }
    return result;
}
static void remote_wait(svc_mesh_query_kind_t kind, uint32_t peer)
{
    svc_mesh_query_t q = {0};
    for (int i = 0; i < 500; i++) {
        svc_mesh_query_snapshot(peer, kind, &q);
        if (q.state == SVC_MESH_QUERY_WAITING || q.state == SVC_MESH_QUERY_FAILED) {
            break;
        }
        settle(5);
    }
    step("remote: query waits only after transmission", q.state == SVC_MESH_QUERY_WAITING);
}
static void remote_routing(const mesh_config_t *cfg, uint32_t peer)
{
    const uint32_t relay = 0x5511cc33;
    const uint8_t user[] = {0x12, 5, 'R', 'i', 's', 'c', 'o'};
    remote_inject(cfg, relay, MESH_PORT_NODEINFO, user, sizeof user, 0, false, 0x33, 3);
    uint8_t public_key[32];
    mesh_pkc_public(SECURITY_PEER_PRIV, public_key);
    mesh_nodedb_set_pkc(peer, public_key);
    const mesh_conv_t dm = {.dm = true, .node = peer};
    mesh_msgs_clear();
    int before = mesh_phy_fake_sent_count();
    step("routes: initial direct message queues", svc_mesh_send_text(&dm, "Confirm relay") == SVC_MESH_TX_OK);
    uint32_t id = 0;
    for (int i = 0; i < mesh_msgs_count(); i++) {
        if (!mesh_msgs_at(i)->from) {
            id = mesh_msgs_at(i)->id;
        }
    }
    unsigned attempts = 0;
    bool timer = false;
    for (int i = 0; i < 500; i++) {
        svc_mesh_test_ack_state(id, &attempts, &timer, false);
        if (attempts == 1 && timer) {
            break;
        }
        settle(5);
    }
    step("routes: first RF attempt completed", attempts == 1 && timer);
    uint8_t echo[255];
    size_t echo_len = 0;
    for (int i = before; i < mesh_phy_fake_sent_count(); i++) {
        size_t len;
        const uint8_t *f = mesh_phy_fake_sent(i, &len);
        mesh_header_t h;
        if (mesh_header_unpack(f, len, &h) && h.id == id) {
            memcpy(echo, f, len);
            echo_len = len;
        }
    }
    step("routes: actual encrypted frame captured", echo_len > 16);
    if (!echo_len) {
        return;
    }
    echo[12] = (uint8_t)((echo[12] & ~7u) | 2u);
    echo[15] = 0x33;
    mesh_phy_fake_receive(echo, echo_len, -60, 5);
    settle(30);
    remote_inject(cfg, peer, MESH_PORT_ROUTING, NULL, 0, id, false, 0x33, 2);
    const mesh_hist_t *last = NULL;
    for (int i = 0; i < mesh_msgs_count(); i++) {
        if (mesh_msgs_at(i)->id == id && !mesh_msgs_at(i)->from) {
            last = mesh_msgs_at(i);
        }
    }
    step("routes: destination ACK completes the DM", last && last->state == MESH_MSG_DELIVERED);
    before = mesh_phy_fake_sent_count();
    step("routes: subsequent DM queues", svc_mesh_send_text(&dm, "Use confirmed relay") == SVC_MESH_TX_OK);
    for (int i = 0; i < mesh_msgs_count(); i++) {
        if (!mesh_msgs_at(i)->from && mesh_msgs_at(i)->id != id) {
            id = mesh_msgs_at(i)->id;
        }
    }
    uint8_t original[255];
    size_t original_len = 0;
    for (int i = 0; i < 500; i++) {
        svc_mesh_test_ack_state(id, &attempts, &timer, false);
        if (attempts == 1 && timer) {
            break;
        }
        settle(5);
    }
    for (int i = before; i < mesh_phy_fake_sent_count(); i++) {
        size_t len;
        const uint8_t *f = mesh_phy_fake_sent(i, &len);
        mesh_header_t h;
        if (mesh_header_unpack(f, len, &h) && h.id == id) {
            memcpy(original, f, len);
            original_len = len;
            step("routes: learned relay is in next-hop byte", h.next_hop == 0x33);
        }
    }
    step("routes: routed frame transmitted", original_len > 16);
    for (unsigned expected = 2; expected <= 3; expected++) {
        svc_mesh_test_expire_dm(id);
        for (int i = 0; i < 600; i++) {
            svc_mesh_test_ack_state(id, &attempts, &timer, false);
            if (attempts == expected && timer) {
                break;
            }
            settle(5);
        }
        const uint8_t *latest = NULL;
        size_t latest_len = 0;
        for (int i = before; i < mesh_phy_fake_sent_count(); i++) {
            size_t len;
            const uint8_t *f = mesh_phy_fake_sent(i, &len);
            mesh_header_t h;
            if (mesh_header_unpack(f, len, &h) && h.id == id) {
                latest = f;
                latest_len = len;
            }
        }
        step("routes: retry preserves nonce and ciphertext",
            attempts == expected && latest && latest_len == original_len &&
                !memcmp(latest + 16, original + 16, original_len - 16) && !memcmp(latest, original, 14));
        step("routes: final attempt falls back to flooding",
            latest && latest[14] == (expected == 3 ? 0 : 0x33));
    }
    svc_mesh_test_expire_dm(id);
    settle(600);
    mesh_msgs_clear();
}

static void mesh_test_remote(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    step("remote: fixture saved with sharing off",
        mesh_config_save(&cfg) && !cfg.telemetry_enabled && !cfg.position_enabled);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    settle(800);
    mesh_nodedb_clear();
    mesh_msgs_clear();
    const uint32_t peer = 0x8a62558c;
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -65, 7, 0);
    mesh_nodedb_set_user(peer, "Station Sierra", "SIER", 43);
    step("remote: broadcast queries refused",
        svc_mesh_query_start(MESH_NODE_BROADCAST, SVC_MESH_QUERY_DEVICE) == SVC_MESH_TX_NOT_ALLOWED);
    int start = mesh_phy_fake_sent_count();
    step("remote: device query queues", svc_mesh_query_start(peer, SVC_MESH_QUERY_DEVICE) == SVC_MESH_TX_OK);
    remote_wait(SVC_MESH_QUERY_DEVICE, peer);
    svc_mesh_query_t q;
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    uint8_t payload[239];
    mesh_data_t data;
    step("remote: stock device selector is exact",
        remote_out(&cfg, start, MESH_PORT_TELEMETRY, 0, true, &data, payload) == 1 && data.payload_len == 2 &&
            payload[0] == 0x12 && payload[1] == 0);
    remote_inject(&cfg, peer, MESH_PORT_ROUTING, NULL, 0, q.request_id, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    step("remote: ACK is not a data response", q.state == SVC_MESH_QUERY_WAITING);
    const uint8_t readings[] = {0x12, 2, 8, 82};
    remote_inject(&cfg, peer + 1, 67, readings, sizeof readings, q.request_id, false, (uint8_t)(peer + 1), 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    step("remote: another sender cannot complete query", q.state == SVC_MESH_QUERY_WAITING);
    const uint8_t health[] = {0x3a, 9, 8, 72, 16, 98, 29, 0, 0, 0x13, 0x42};
    remote_inject(&cfg, peer, 67, health, sizeof health, q.request_id, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    step("remote: wrong variant cannot complete query", q.state == SVC_MESH_QUERY_WAITING);
    remote_inject(&cfg, peer, 67, readings, sizeof readings, q.request_id + 1, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    step("remote: wrong request ID cannot complete query", q.state == SVC_MESH_QUERY_WAITING);
    remote_inject(&cfg, peer, 67, readings, sizeof readings, q.request_id, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    step("remote: exact response completes query", q.state == SVC_MESH_QUERY_RECEIVED);
    step("remote: repeated taps rate limited",
        svc_mesh_query_start(peer, SVC_MESH_QUERY_DEVICE) == SVC_MESH_TX_BUSY);
    mesh_telemetry_report_t report;
    step("remote: unsolicited sensor report is available with local sharing off",
        svc_mesh_telemetry_snapshot(peer, 7, &report) && report.count == 3 && report.values[0].integer == 72);
    svc_mesh_test_expire_queries();
    svc_mesh_test_hold_query_completion(true);
    start = mesh_phy_fake_sent_count();
    step("remote: early-response fixture queues",
        svc_mesh_query_start(peer, SVC_MESH_QUERY_ENVIRONMENT) == SVC_MESH_TX_OK);
    for (int i = 0; i < 500 && !remote_out(&cfg, start, 67, 0, true, NULL, NULL); i++) {
        settle(5);
    }
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_ENVIRONMENT, &q);
    step("remote: RF completed before supervisor consumes outcome",
        q.state == SVC_MESH_QUERY_QUEUED && remote_out(&cfg, start, 67, 0, true, NULL, NULL) == 1);
    const uint8_t environment[] = {0x1a, 5, 13, 0, 0, 0xa0, 0x41};
    remote_inject(&cfg, peer, 67, environment, sizeof environment, q.request_id, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_ENVIRONMENT, &q);
    step("remote: early data response is retained", q.state == SVC_MESH_QUERY_RECEIVED);
    svc_mesh_test_hold_query_completion(false);
    settle(600);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_ENVIRONMENT, &q);
    step(
        "remote: consuming TX outcome does not overwrite early response", q.state == SVC_MESH_QUERY_RECEIVED);
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    svc_mesh_test_hold_query_completion(true);
    step("remote: unsent-response fixture queues",
        svc_mesh_query_start(peer, SVC_MESH_QUERY_HEALTH) == SVC_MESH_TX_OK);
    settle(600);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_HEALTH, &q);
    remote_inject(&cfg, peer, 67, health, sizeof health, q.request_id, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_HEALTH, &q);
    step("remote: response cannot complete a request that has not transmitted",
        q.state == SVC_MESH_QUERY_QUEUED);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    svc_mesh_test_hold_query_completion(false);
    remote_wait(SVC_MESH_QUERY_HEALTH, peer);
    remote_inject(&cfg, peer, 67, health, sizeof health, q.request_id, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_HEALTH, &q);
    step("remote: transmitted request accepts its matching response", q.state == SVC_MESH_QUERY_RECEIVED);
    svc_mesh_test_expire_queries();
    step("remote: location query queues while our sharing is off",
        svc_mesh_query_start(peer, SVC_MESH_QUERY_POSITION) == SVC_MESH_TX_OK);
    remote_wait(SVC_MESH_QUERY_POSITION, peer);
    svc_mesh_test_expire_queries();
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_POSITION, &q);
    step("remote: timeout is distinct from delivery", q.state == SVC_MESH_QUERY_TIMEOUT);
    svc_mesh_test_expire_queries();
    step("remote: late-reply test queues",
        svc_mesh_query_start(peer, SVC_MESH_QUERY_DEVICE) == SVC_MESH_TX_OK);
    remote_wait(SVC_MESH_QUERY_DEVICE, peer);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    svc_mesh_test_expire_queries();
    remote_inject(&cfg, peer, 67, readings, sizeof readings, q.request_id, false, (uint8_t)peer, 3);
    svc_mesh_query_snapshot(peer, SVC_MESH_QUERY_DEVICE, &q);
    step("remote: late reply does not revive timed-out query", q.state == SVC_MESH_QUERY_TIMEOUT);
    start = mesh_phy_fake_sent_count();
    const uint8_t query[] = {0x12, 0};
    remote_inject(&cfg, peer, 67, query, sizeof query, 0, true, (uint8_t)peer, 3);
    const uint32_t incoming_id = remote_rx_id;
    remote_inject(&cfg, peer, 3, NULL, 0, 0, true, (uint8_t)peer, 3);
    settle(1100);
    step("remote: telemetry off refuses requests",
        !remote_out(&cfg, start, 67, incoming_id, false, NULL, NULL));
    step("remote: position off refuses requests",
        !remote_out(&cfg, start, 3, remote_rx_id, false, NULL, NULL));
    cfg.telemetry_enabled = true;
    cfg.telemetry_fields = MESH_TELEM_UPTIME;
    svc_mesh_telemetry_configure(&cfg);
    svc_mesh_test_expire_queries();
    start = mesh_phy_fake_sent_count();
    remote_inject(&cfg, peer, 67, query, sizeof query, 0, true, (uint8_t)peer, 3);
    const uint32_t enabled_id = remote_rx_id;
    settle(1100);
    step("remote: permitted telemetry answers request",
        remote_out(&cfg, start, 67, enabled_id, false, &data, payload) == 1);
    mesh_device_metrics_t own;
    step("remote: answer includes only selected fields",
        mesh_device_metrics_decode(payload, data.payload_len, &own) && own.has_uptime && !own.has_battery &&
            !own.has_voltage && !own.has_air_util_tx && !own.has_channel_utilization);
    svc_mesh_test_expire_queries();
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    start = mesh_phy_fake_sent_count();
    remote_inject(&cfg, peer, 67, query, sizeof query, 0, true, (uint8_t)peer, 3);
    const uint32_t cancelled_id = remote_rx_id;
    settle(600);
    cfg.telemetry_enabled = false;
    svc_mesh_telemetry_configure(&cfg);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    settle(1200);
    step("remote: disabling sharing withdraws prepared response",
        !remote_out(&cfg, start, 67, cancelled_id, false, NULL, NULL));
    step("remote: queries add no chat messages", mesh_msgs_count() == 0);
    /* Selector bytes come from Telemetry.oneof field numbers in the pinned
     * upstream schema, not from the service's mapping table. */
    static const uint8_t selectors[] = {0x12, 0x1a, 0x22, 0x2a, 0x3a, 0x5a, 0x42, 0x32, 0x4a};
    for (unsigned k = 1; k < SVC_MESH_QUERY_COUNT; k++) {
        svc_mesh_test_expire_queries();
        start = mesh_phy_fake_sent_count();
        step("remote: each telemetry kind can be requested",
            svc_mesh_query_start(peer, (svc_mesh_query_kind_t)k) == SVC_MESH_TX_OK);
        remote_wait((svc_mesh_query_kind_t)k, peer);
        step("remote: each selector matches the upstream oneof",
            remote_out(&cfg, start, 67, 0, true, &data, payload) == 1 && data.payload_len == 2 &&
                payload[0] == selectors[k - 1] && payload[1] == 0);
    }
    remote_routing(&cfg, peer);
    cfg.position_enabled = true;
    cfg.channels[0].position_precision = 32;
    mesh_config_save(&cfg);
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(true);
    svc_mesh_reconfigure();
    settle(1600);
    for (int i = 0; i < 400 && !svc_gnss_recent_fix(5000); i++) {
        settle(5);
    }
    step("remote: position fixture has a fresh GNSS fix", svc_gnss_recent_fix(5000));
    svc_mesh_test_expire_queries();
    start = mesh_phy_fake_sent_count();
    remote_inject(&cfg, 0x5522bb44, 3, NULL, 0, 0, true, 0x44, 3);
    const uint32_t position_id = remote_rx_id;
    settle(1100);
    step("remote: permitted position request receives data",
        remote_out(&cfg, start, 3, position_id, false, &data, payload) == 1);
    mesh_pos_t position;
    step("remote: position reply respects public precision and omits altitude",
        mesh_pos_decode(payload, data.payload_len, &position) && position.has_latlon &&
            position.precision_bits == 15 && !position.has_altitude && !position.time_s &&
            ((uint32_t)position.latitude_i & 0x1ffffu) == 0x10000u &&
            ((uint32_t)position.longitude_i & 0x1ffffu) == 0x10000u);
    svc_mesh_test_expire_queries();
    board_sim_gnss_fix(false);
    settle(1200);
    start = mesh_phy_fake_sent_count();
    remote_inject(&cfg, 0x5522bb44, 3, NULL, 0, 0, true, 0x44, 3);
    const uint32_t no_fix_id = remote_rx_id;
    settle(1100);
    step("remote: no fix cannot disclose a stale location",
        !remote_out(&cfg, start, 3, no_fix_id, false, NULL, NULL));
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    step("remote: radio-off query refused",
        svc_mesh_query_start(peer, SVC_MESH_QUERY_DEVICE) == SVC_MESH_TX_NO_RADIO);
}
