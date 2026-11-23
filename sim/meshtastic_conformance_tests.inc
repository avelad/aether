/* Expectations follow mesh.proto/options and the pinned stock 2.8.2 Router,
 * MeshModule and NodeInfoModule admission rules, not local send counters. */
static int conformance_frames(const mesh_config_t *cfg, int start, uint32_t port, uint32_t request)
{
    int found = 0;
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        uint8_t plain[239];
        mesh_msg_t msg;
        if (mesh_msg_parse(frame, n, cfg->channels, MESH_CHANNEL_SLOTS, plain, sizeof plain, &msg) &&
            msg.data.portnum == port && (!request || msg.data.request_id == request)) {
            found++;
        }
    }
    return found;
}

static void mesh_test_conformance(void)
{
    const uint32_t us = 0x6b259ffd, peer = 0x8a62558c;
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    cfg.signature_policy = MESH_SIGNATURE_COMPATIBLE;
    mesh_config_save(&cfg);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    settle(1600);
    mesh_nodedb_clear();
    mesh_msgs_clear();
    uint8_t pub[32], shared[32];
    mesh_pkc_public(SECURITY_PEER_PRIV, pub);
    mesh_pkc_shared(cfg.pkc_private, pub, shared);
    mesh_header_t h = {
        .from = peer, .to = MESH_NODE_BROADCAST, .id = 0x79000001, .hop_start = 3, .hop_limit = 3};
    uint8_t user[35] = {0x42, 0x21};
    memcpy(user + 2, pub, 32);
    mesh_data_t d = {.portnum = MESH_PORT_NODEINFO, .payload = user, .payload_len = sizeof user};
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("conformance: oversized identity cannot seed a node",
        !mesh_nodedb_find(peer) || !mesh_nodedb_has_pkc(peer));
    user[1] = 32;
    d.payload_len = 34;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("conformance: valid identity with same packet ID remains admissible", mesh_nodedb_has_pkc(peer));

    h.id++;
    h.to = us;
    h.want_ack = true;
    d = (mesh_data_t){.portnum = 1, .payload = (const uint8_t *)"Directed text", .payload_len = 13};
    int start = mesh_phy_fake_sent_count();
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(600);
    step("conformance: legacy channel DM creates neither history nor delivery ACK",
        mesh_msgs_count() == 0 && !conformance_frames(&cfg, start, 5, h.id));
    h.to = MESH_NODE_BROADCAST;
    h.want_ack = false;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("conformance: rejected DM does not poison dedup for a valid broadcast", mesh_msgs_count() == 1);
    mesh_msgs_clear();
    h.id++;
    h.to = peer + 1;
    h.want_ack = true;
    start = mesh_phy_fake_sent_count();
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(500);
    step("conformance: third-party text is neither stored nor acknowledged",
        !mesh_msgs_count() && !conformance_frames(&cfg, start, 5, h.id));
    d.portnum = MESH_PORT_ALERT;
    h.id++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("conformance: third-party alerts do not enter history", !mesh_msgs_count());
    h.id++;
    h.to = us;
    h.want_ack = false;
    d.portnum = 1;
    uint8_t frame[255];
    size_t n = mesh_msg_build_pkc(shared, &h, &d, 0x12345678, frame, sizeof frame);
    mesh_phy_fake_receive(frame, n, -80, 4);
    settle(150);
    step("conformance: PKI direct text remains readable",
        mesh_msgs_count() == 1 && !strcmp(mesh_msgs_at(0)->text, "Directed text"));

    mesh_msgs_clear();
    h.id++;
    h.to = MESH_NODE_BROADCAST;
    uint8_t long_text[232];
    memset(long_text, 'x', sizeof long_text);
    memcpy(long_text + 198, "\xf0\x9f\x8f\x94", 4);
    d = (mesh_data_t){
        .portnum = 1, .payload = long_text, .payload_len = sizeof long_text, .has_bitfield = true};
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("conformance: 232-byte modern text retains the whole UTF-8 payload",
        mesh_msgs_count() == 1 && strlen(mesh_msgs_at(0)->text) == 232 &&
            !memcmp(mesh_msgs_at(0)->text, long_text, 232));

    mesh_msgs_clear();
    h.id++;
    h.to = us;
    d = (mesh_data_t){.portnum = 4, .want_response = true, .has_bitfield = true, .bitfield = 2};
    start = mesh_phy_fake_sent_count();
    const uint32_t first = h.id;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    h.id++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(1500);
    step("conformance: consecutive identity requests produce one matched RF reply",
        conformance_frames(&cfg, start, 4, first) == 1 && !conformance_frames(&cfg, start, 4, h.id));
    h.id++;
    h.from++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(600);
    step("conformance: another requester cannot bypass the global reply floor",
        !conformance_frames(&cfg, start, 4, h.id));
    svc_mesh_test_age_identity(61, 0);
    h.from = peer;
    h.id++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(500);
    step("conformance: same requester retains its twelve-hour floor",
        !conformance_frames(&cfg, start, 4, h.id));
    svc_mesh_test_age_identity(0, 43201);
    h.id++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(1200);
    step("conformance: expired requester window permits a new reply",
        conformance_frames(&cfg, start, 4, h.id) == 1);

    svc_mesh_test_age_identity(61, 43201);
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    h.id++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(1000);
    mesh_phy()->cancel();
    settle(1000);
    start = mesh_phy_fake_sent_count();
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    h.id++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    settle(1300);
    step("conformance: a canceled unsent reply does not consume cooldown",
        conformance_frames(&cfg, start, 4, h.id) == 1);

    cfg.signature_policy = MESH_SIGNATURE_BALANCED;
    mesh_config_save(&cfg);
    svc_mesh_reconfigure();
    settle(1200);
    mesh_msgs_clear();
    const mesh_conv_t channel = {.channel = 0}, direct = {.dm = true, .node = peer};
    char text[234];
    memset(text, 'a', sizeof text);
    text[233] = 0;
    /* Data: port=2 bytes, payload tag+length=3, bitfield=2, signature=66;
     * 239 - 73 = 166. Reply and reaction each add a fixed32 field (5 bytes). */
    step("conformance: Balanced budget includes signature and modern bitfield",
        svc_mesh_text_limit(&channel, 0, false, false) == 166 &&
            svc_mesh_text_limit(&channel, 1, false, false) == 161 &&
            svc_mesh_text_limit(&channel, 1, true, false) == 156);
    text[169] = 0;
    start = mesh_phy_fake_sent_count();
    step("conformance: oversized signed text is rejected before queue and history",
        svc_mesh_send_text(&channel, text) == SVC_MESH_TX_TOO_LONG && !mesh_msgs_count());
    text[166] = 0;
    step("conformance: exact signed budget queues", svc_mesh_send_text(&channel, text) == SVC_MESH_TX_OK);
    settle(1400);
    step("conformance: exact signed budget emits one actual text frame",
        conformance_frames(&cfg, start, 1, 0) == 1);
    mesh_nodedb_set_pkc(peer, pub);
    static const uint8_t refuse[] = {0x48, 1};
    h.id++;
    h.to = MESH_NODE_BROADCAST;
    d = (mesh_data_t){.portnum = 4, .payload = refuse, .payload_len = sizeof refuse};
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("conformance: peer refusal blocks text, alert, page and DM availability",
        !svc_mesh_can_dm(peer) && svc_mesh_send_text(&direct, "Hi") == SVC_MESH_TX_UNMESSAGEABLE &&
            svc_mesh_send_alert(&direct, "Hi") == SVC_MESH_TX_UNMESSAGEABLE &&
            svc_mesh_send_page(&direct, "Hi") == SVC_MESH_TX_UNMESSAGEABLE);
    step("conformance: refusal does not disable data queries",
        svc_mesh_query_start(peer, SVC_MESH_QUERY_DEVICE) == SVC_MESH_TX_OK);
    mesh_nodedb_set_messageable(peer, true, false);
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    step("conformance: accepted peer can queue user text",
        svc_mesh_send_text(&direct, "Pending capability") == SVC_MESH_TX_OK);
    settle(500);
    mesh_nodedb_set_messageable(peer, true, true);
    settle(500);
    start = mesh_phy_fake_sent_count();
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    settle(1400);
    bool leaked = false;
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t len;
        const uint8_t *f = mesh_phy_fake_sent(i, &len);
        uint8_t plain[239];
        mesh_msg_t msg;
        if (mesh_msg_parse_pkc(f, len, shared, plain, sizeof plain, &msg) && msg.data.portnum == 1) {
            leaked = true;
        }
    }
    step("conformance: capability changes withdraw already prepared user messages", !leaked);
    os_radio_set(OS_RADIO_MESH, false);
    settle(500);
}
