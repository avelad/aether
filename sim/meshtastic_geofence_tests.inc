static void gf_test_position(const mesh_channel_t *ch, uint32_t node, uint32_t id, int32_t lat, int32_t lon,
    uint8_t precision, uint32_t time_s)
{
    uint8_t position[32], frame[MESH_MAX_LORA_LEN];
    mesh_pb_writer_t pb;
    mesh_pb_writer_init(&pb, position, sizeof position);
    mesh_pb_put_fixed32(&pb, 1, (uint32_t)lat);
    mesh_pb_put_fixed32(&pb, 2, (uint32_t)lon);
    mesh_pb_put_fixed32(&pb, 4, time_s);
    mesh_pb_put_varint(&pb, 23, precision);
    mesh_header_t h = {.from = node, .to = MESH_NODE_BROADCAST, .id = id};
    const mesh_data_t d = {.portnum = MESH_PORT_POSITION, .payload = position, .payload_len = pb.len};
    const size_t n = mesh_msg_build(ch, &h, &d, frame, sizeof frame);
    mesh_phy_fake_receive(frame, n, -80, 3);
    settle(100);
}

static void mesh_test_geofence(void)
{
    const uint32_t peer = 0xaabbccdd, us = 0x6b259ffd;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    cfg.position_enabled = false;
    cfg.telemetry_enabled = false;
    mesh_config_save(&cfg);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    settle(100);
    step("geofence fixture radio starts", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }
    svc_mesh_test_geofence_reset();
    mesh_wp_t w = {
        .lat = 404170000, .lon = -36820000, .radius_m = 250, .alerts = MESH_GF_DEFAULT, .local_only = true};
    strcpy(w.name, "Campamento");
    step("local zone is stored", svc_mesh_waypoint_save_local(&w) == SVC_MESH_TX_OK);
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -80, 3, 0);
    mesh_nodedb_set_user(peer, "Marta", "MAR", 43);
    mesh_nodedb_set_favourite(peer, true);
    step("remote-only preference saves", svc_mesh_geofence_alerts(w.id, 15, MESH_GF_OTHERS));
    const uint32_t now = (uint32_t)time(NULL);
    gf_test_position(&cfg.channels[0], peer, 0x701, w.lat + 100000, w.lon, 32, now);
    mesh_gf_event_t events[10];
    step("first received position is only a baseline", svc_mesh_geofence_history(w.id, events, 10) == 0);
    const int sent = mesh_phy_fake_sent_count();
    gf_test_position(&cfg.channels[0], peer, 0x702, w.lat, w.lon, 32, now + 1);
    step("received position generates one entry",
        svc_mesh_geofence_history(w.id, events, 10) == 1 && events[0].entered && !events[0].self);
    char ref[16];
    snprintf(ref, sizeof ref, "g%08x", (unsigned)w.id);
    for (int wait = 0; wait < 400 && mesh_test_note(ref) < 0; wait++) {
        settle(5);
    }
    const int note = mesh_test_note(ref);
    os_note_view_t view;
    step("crossing posts an ordinary local notification", note >= 0 && os_notify_at(note, &view) &&
                                                              strstr(view.body, "Marta") &&
                                                              strstr(view.body, "Campamento"));
    step("crossing does not transmit", mesh_phy_fake_sent_count() == sent);
    gf_test_position(&cfg.channels[0], peer, 0x703, w.lat + 100000, w.lon, 13, now + 2);
    step("coarse position cannot confirm an exit", svc_mesh_geofence_history(w.id, events, 10) == 1);
    gf_test_position(&cfg.channels[0], peer, 0x704, w.lat + 100000, w.lon, 32, now - 700);
    step("old source time cannot confirm an exit", svc_mesh_geofence_history(w.id, events, 10) == 1);
    gf_test_position(&cfg.channels[0], peer, 0x705, w.lat + 100000, w.lon, 32, now + 3);
    step("fresh remote position confirms exit",
        svc_mesh_geofence_history(w.id, events, 10) == 2 && !events[0].entered);
    const int share_start = mesh_phy_fake_sent_count();
    step("zone sharing queues explicitly", svc_mesh_waypoint_publish(w.id, 0) == SVC_MESH_TX_OK);
    settle(600);
    bool shared = false;
    for (int i = share_start; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t message;
        mesh_waypoint_t wire;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        if (mesh_msg_parse(frame, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &message) &&
            message.data.portnum == MESH_PORT_WAYPOINT &&
            mesh_waypoint_decode(message.data.payload, message.data.payload_len, &wire)) {
            shared = wire.geofence_radius == 250 && !wire.notify_on_enter && !wire.notify_on_exit &&
                     !wire.notify_favorites_only;
        }
    }
    step("sharing preserves geometry and clears receiver-local flags",
        shared && mesh_wps_find(w.id)->local_only && mesh_wps_find(w.id)->alerts == 15);
    /* Required signatures must fit as well as geometry. */
    cfg.signature_policy = MESH_SIGNATURE_BALANCED;
    mesh_config_save(&cfg);
    svc_mesh_reconfigure();
    settle(150);
    mesh_wp_t large = w;
    large.id = 0;
    large.local_only = false;
    large.has_box = true;
    large.box = (mesh_box_t){w.lon - 30000, w.lat - 30000, w.lon + 30000, w.lat + 30000};
    memset(large.name, 'a', 30);
    large.name[30] = 0;
    memset(large.desc, 'b', 100);
    large.desc[100] = 0;
    step("oversized signed geometry is rejected before queueing",
        svc_mesh_waypoint_send(&large) == SVC_MESH_TX_TOO_LONG);
    os_radio_set(OS_RADIO_MESH, false);
    settle(100);
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(true);
    board_sim_gnss_position(w.lat + 100000, w.lon);
    step("own-only background monitoring saves", svc_mesh_geofence_alerts(w.id, 15, MESH_GF_SELF));
    for (int wait = 0; wait < 500; wait++) {
        mesh_gf_summary_t summary;
        svc_mesh_geofence_summary(w.id, &summary);
        if (svc_gnss_running() && summary.outside) {
            break;
        }
        settle(5);
    }
    step("background GPS acquires with the radio off", svc_gnss_running() && !svc_mesh_running());
    board_sim_gnss_position(w.lat, w.lon);
    for (int wait = 0; wait < 500 && svc_mesh_geofence_history(w.id, events, 10) < 3; wait++) {
        settle(5);
    }
    int n = svc_mesh_geofence_history(w.id, events, 10);
    step(
        "own GPS crossing is delivered with both apps closed", n == 3 && events[0].self && events[0].entered);
    svc_gnss_set_enabled(false);
    settle(600);
    board_sim_gnss_position(w.lat + 100000, w.lon);
    svc_gnss_set_enabled(true);
    settle(1000);
    step("GPS recovery establishes a baseline without false exit",
        svc_mesh_geofence_history(w.id, events, 10) == n);
    mesh_config_load(&cfg);
    step("monitoring never enables outgoing position or telemetry",
        !cfg.position_enabled && !cfg.telemetry_enabled);
    svc_mesh_geofence_alerts(w.id, MESH_GF_DEFAULT, MESH_GF_BOTH);
    svc_gnss_set_enabled(false);
}
