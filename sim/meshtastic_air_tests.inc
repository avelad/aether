/* Exercise scheduler completion through the production service. */
static void mesh_test_air(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    cfg.signature_policy = MESH_SIGNATURE_STRICT;
    step("air: fixture saved", mesh_config_save(&cfg));
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("air: radio starts on an occupied channel", svc_mesh_running());
    mesh_msgs_clear();
    mesh_nodedb_clear();
    const uint32_t peer = 0x8a62558cu;
    uint8_t pub[32];
    mesh_pkc_public(SECURITY_PEER_PRIV, pub);
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -60, 7, 0);
    mesh_nodedb_set_pkc(peer, pub);
    mesh_conv_t dm = {.dm = true, .node = peer};
    const int start = mesh_phy_fake_sent_count();
    step("air: a manual DM queues while busy", svc_mesh_send_text(&dm, "Wait for channel") == SVC_MESH_TX_OK);
    settle(800);
    const mesh_hist_t *message = NULL;
    for (int i = 0; i < mesh_msgs_count(); i++) {
        if (!mesh_msgs_at(i)->from) {
            message = mesh_msgs_at(i);
        }
    }
    const uint32_t id = message ? message->id : 0;
    unsigned attempts = 99;
    bool timer = true;
    svc_mesh_test_ack_state(id, &attempts, &timer, false);
    svc_mesh_stats_t stats;
    svc_mesh_stats(&stats);
    step("air: CAD waits consume neither attempt nor ACK timer",
        id && !attempts && !timer && stats.waiting_channel && mesh_phy_fake_sent_count() == start);
    /* A received PKI message owes an urgent routing ACK. */
    uint8_t shared[32], frame[255];
    mesh_pkc_shared(cfg.pkc_private, pub, shared);
    mesh_header_t h = {
        .from = peer, .to = cfg.node_num, .id = 0x7a000001, .want_ack = true, .hop_start = 3, .hop_limit = 3};
    const mesh_data_t d = {
        .portnum = MESH_PORT_TEXT_MESSAGE, .payload = (const uint8_t *)"Inbound", .payload_len = 7};
    const size_t n = mesh_msg_build_pkc(shared, &h, &d, 0x1234abcd, frame, sizeof frame);
    step("air: incoming PKI fixture builds", n > 16);
    mesh_phy_fake_receive(frame, n, -65, 5);
    settle(600);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    for (int i = 0; i < 500 && mesh_phy_fake_sent_count() == start; i++) {
        settle(5);
    }
    size_t first_n = 0;
    const uint8_t *first = mesh_phy_fake_sent(start, &first_n);
    uint8_t scratch[239];
    mesh_msg_t decoded;
    bool ack = first && mesh_msg_parse_pkc(first, first_n, shared, scratch, sizeof scratch, &decoded) &&
               decoded.data.portnum == MESH_PORT_ROUTING && decoded.data.request_id == h.id;
    step("air: the owed ACK overtakes the waiting DM and NodeInfo", ack);
    for (int i = 0; i < 500; i++) {
        svc_mesh_test_ack_state(id, &attempts, &timer, false);
        if (attempts) {
            break;
        }
        settle(5);
    }
    step("air: ACK window starts after real TX completion", attempts == 1 && timer);
    uint8_t original[255];
    size_t original_n = 0;
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t len;
        const uint8_t *f = mesh_phy_fake_sent(i, &len);
        mesh_header_t sent;
        if (mesh_header_unpack(f, len, &sent) && sent.id == id) {
            memcpy(original, f, len);
            original_n = len;
        }
    }
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    svc_mesh_test_ack_state(id, &attempts, &timer, true);
    settle(700);
    svc_mesh_test_ack_state(id, &attempts, &timer, false);
    step("air: retry waits for CAD without counting another attempt", attempts == 1 && !timer);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    for (int i = 0; i < 500; i++) {
        svc_mesh_test_ack_state(id, &attempts, &timer, false);
        if (attempts == 2) {
            break;
        }
        settle(5);
    }
    bool identical = false;
    unsigned matched = 0;
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t len;
        const uint8_t *f = mesh_phy_fake_sent(i, &len);
        mesh_header_t sent;
        if (mesh_header_unpack(f, len, &sent) && sent.id == id) {
            matched++;
            identical = len == original_n && !memcmp(original, f, len);
        }
    }
    step("air: retry preserves packet ID, header and exact ciphertext",
        attempts == 2 && matched == 2 && identical);
    svc_mesh_test_ack_state(id, &attempts, &timer, true);
    for (int i = 0; i < 500; i++) {
        svc_mesh_test_ack_state(id, &attempts, &timer, false);
        if (attempts == 3) {
            break;
        }
        settle(5);
    }
    step("air: third actual transmission is allowed", attempts == 3 && timer);
    svc_mesh_test_ack_state(id, &attempts, &timer, true);
    settle(700);
    message = mesh_msgs_find(&dm, id);
    step("air: final response window ends without a fourth transmission",
        message && message->state == MESH_MSG_UNACKED);
    const int exhausted = mesh_phy_fake_sent_count();
    settle(600);
    step("air: retry exhaustion is bounded", exhausted == mesh_phy_fake_sent_count());
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    step("air: another queued transaction can be canceled",
        svc_mesh_send_text(&dm, "Cancel at stop") == SVC_MESH_TX_OK);
    settle(700);
    os_radio_set(OS_RADIO_MESH, false);
    for (int i = 0; i < 400 && svc_mesh_running(); i++) {
        settle(5);
    }
    const int stopped = mesh_phy_fake_sent_count();
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    settle(800);
    step("air: stopping cancels queued transmissions",
        !svc_mesh_running() && mesh_phy_fake_sent_count() == stopped);
    /* Turn off a report after it entered the prepared CAD queue. */
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    cfg.telemetry_enabled = true;
    cfg.telemetry_fields = MESH_TELEM_BATTERY;
    mesh_config_save(&cfg);
    os_radio_set(OS_RADIO_MESH, true);
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    const int telemetry_start = mesh_phy_fake_sent_count();
    svc_mesh_test_due_telemetry();
    settle(700);
    cfg.telemetry_enabled = false;
    mesh_config_save(&cfg);
    svc_mesh_telemetry_configure(&cfg);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    settle(900);
    step("air: disabling sharing withdraws prepared telemetry before TX",
        !mesh_telemetry_reports(&cfg, telemetry_start, NULL, NULL));
    os_radio_set(OS_RADIO_MESH, false);
    settle(700);
    cfg.telemetry_enabled = false;
    mesh_config_save(&cfg);
}
