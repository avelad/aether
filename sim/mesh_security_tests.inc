/* End-to-end security gates on the production service and fake radio. The
 * cryptographic bytes are separately pinned to OpenSSL fixtures by host tests. */
#include "mesh_security.h"
static const uint8_t SECURITY_PEER_PRIV[32] = {0x77, 0x07, 0x6d, 0x0a, 0x73, 0x18, 0xa5, 0x7d, 0x3c, 0x16,
    0xc1, 0x72, 0x51, 0xb2, 0x66, 0x45, 0xdf, 0x4c, 0x2f, 0x87, 0xeb, 0xc0, 0x99, 0x2a, 0xb1, 0x77, 0xfb,
    0xa5, 0x1d, 0xb9, 0x2c, 0x2a};

static void security_receive(
    const mesh_channel_t *ch, mesh_header_t *h, mesh_data_t *d, bool sign, bool corrupt)
{
    uint8_t signature[64], random[32] = {0x42}, frame[255];
    if (sign) {
        step("security: peer signature built", mesh_sign(SECURITY_PEER_PRIV, h, d, random, signature));
        if (corrupt) {
            signature[0] ^= 1;
        }
        d->signature = signature;
        d->signature_len = 64;
    }
    const size_t len = mesh_msg_build(ch, h, d, frame, sizeof frame);
    step("security: incoming frame built", len > 16);
    mesh_phy_fake_receive(frame, len, -80, 4);
    settle(80);
    d->signature = NULL;
    d->signature_len = 0;
}

static void mesh_test_security(void)
{
    const uint32_t us = 0x6b259ffdu, peer = 0x8a62558cu;
    os_app_home();
    os_modal_close();
    os_radio_set(OS_RADIO_MESH, false);
    settle(500);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    cfg.node_num = 0x10203040; /* configured ID before adopting the existing key */
    mesh_wps_clear();
    mesh_wp_t owned = {.id = 0x7100aaaa, .lat = 404200000, .lon = -37000000, .locked_to = 0x10203040};
    snprintf(owned.name, sizeof owned.name, "Our locked pin");
    step("security: local pin fixture saved",
        mesh_wps_put_local(&owned, (uint32_t)time(NULL)) && mesh_wps_save());
    cfg.signature_policy = MESH_SIGNATURE_STRICT;
    cfg.position_enabled = true;
    cfg.channels[0].position_precision = 32;
    step("security: strict configuration saved", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    settle(1200);
    step("security: public-key identity on radio", svc_mesh_running() && svc_mesh_node_num() == us);
    mesh_config_t migrated;
    mesh_config_load(&migrated);
    step("security: stored identity migration retains the private key",
        migrated.node_num == us && migrated.previous_node_num == 0x10203040 &&
            !memcmp(migrated.pkc_private, cfg.pkc_private, 32));
    step("security: local waypoint ownership follows the migrated ID",
        mesh_wps_find(owned.id) && mesh_wps_find(owned.id)->locked_to == us);
    cfg = migrated;
    mesh_nodedb_clear();
    mesh_msgs_clear();
    uint8_t pub[32], ours[32], shared[32];
    mesh_pkc_public(SECURITY_PEER_PRIV, pub);
    mesh_pkc_public(cfg.pkc_private, ours);
    mesh_pkc_shared(cfg.pkc_private, pub, shared);
    /* First contact carries its own key. A forged signature cannot seed the DB
     * or poison packet dedup before the valid copy with the SAME ID arrives. */
    uint8_t user[128];
    mesh_pb_writer_t writer;
    mesh_pb_writer_init(&writer, user, sizeof user);
    mesh_pb_put_bytes(&writer, 2, (const uint8_t *)"Verified peer", 13);
    mesh_pb_put_bytes(&writer, 3, (const uint8_t *)"VP", 2);
    mesh_pb_put_bytes(&writer, 8, pub, 32);
    mesh_header_t h = {
        .from = peer, .to = MESH_NODE_BROADCAST, .id = 0x71000001, .hop_start = 3, .hop_limit = 3};
    mesh_data_t d = {.portnum = MESH_PORT_NODEINFO, .payload = user, .payload_len = writer.len};
    security_receive(&cfg.channels[0], &h, &d, true, true);
    step("security: invalid first-contact identity ignored", !mesh_nodedb_find(peer));
    security_receive(&cfg.channels[0], &h, &d, true, false);
    const mesh_node_t *node = mesh_nodedb_find(peer);
    step("security: signed first contact learns a protected identity",
        node && node->xeddsa_signer && node->has_pkc && !strcmp(node->long_name, "Verified peer"));
    d = (mesh_data_t){.portnum = 1, .payload = (const uint8_t *)"Unsigned text", .payload_len = 13};
    h.id++;
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("security: strict ignores unsigned channel text", mesh_msgs_count() == 0);
    d.payload = (const uint8_t *)"Authenticated text";
    d.payload_len = 18;
    security_receive(&cfg.channels[0], &h, &d, true, false);
    step("security: strict accepts and records signed text",
        mesh_msgs_count() == 1 && mesh_msgs_at(0)->signature_verified);
    h.id++;
    h.from++;
    d = (mesh_data_t){.portnum = 4, .payload = user, .payload_len = writer.len};
    security_receive(&cfg.channels[0], &h, &d, true, false);
    step("security: signed NodeInfo ID must correspond to its key", !mesh_nodedb_find(peer + 1));
    h.from = peer;
    /* Signed broadcasts emitted by Aether verify against the persistent key. */
    svc_mesh_announce();
    settle(700);
    bool signed_announcement = false;
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[239];
        mesh_msg_t msg;
        if (mesh_msg_parse(frame, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == 4 && mesh_verify(ours, &msg.header, &msg.data)) {
            signed_announcement = true;
        }
    }
    step("security: our signed announcement verifies", signed_announcement);
    /* PKI DMs and routing remain usable under Strict without XEdDSA. */
    mesh_conv_t conv = {.dm = true, .node = peer};
    step("security: DM queued", svc_mesh_send_text(&conv, "Check delivery") == SVC_MESH_TX_OK);
    settle(900);
    const mesh_hist_t *sent = NULL;
    for (int i = 0; i < mesh_msgs_count(); i++) {
        if (!mesh_msgs_at(i)->from) {
            sent = mesh_msgs_at(i);
        }
    }
    const uint32_t rid = sent ? sent->id : 0;
    step("security: outgoing direct tracked", rid != 0);
    uint8_t routing[32];
    size_t routing_len = 0;
    step("security: independent peer ACK proof assembled",
        mesh_ack_attach(shared, peer, us, rid, routing, &routing_len, sizeof routing));
    h = (mesh_header_t){.from = peer, .to = us, .id = 0x71000010, .hop_start = 3, .hop_limit = 3};
    d = (mesh_data_t){.portnum = 5, .request_id = rid, .payload = routing, .payload_len = routing_len};
    security_receive(&cfg.channels[0], &h, &d, false, false);
    sent = mesh_msgs_find(&conv, rid);
    step("security: proved ACK records verified delivery",
        sent && sent->state == MESH_MSG_DELIVERED && sent->ack_proof == MESH_ACK_VALID);
    /* Channel AEAD overrides Strict's signature requirement; CTR never falls
     * through on the authenticated hash. */
    cfg.channels[0].use_aead = true;
    mesh_config_reprepare(&cfg);
    mesh_config_save(&cfg);
    svc_mesh_reconfigure();
    settle(1000);
    const int before = mesh_msgs_count();
    h.to = MESH_NODE_BROADCAST;
    h.id++;
    d = (mesh_data_t){.portnum = 1, .payload = (const uint8_t *)"AEAD text", .payload_len = 9};
    security_receive(&cfg.channels[0], &h, &d, false, false);
    step("security: strict accepts authenticated channel without signature", mesh_msgs_count() == before + 1);
    mesh_channel_t ctr = cfg.channels[0];
    ctr.use_aead = false;
    mesh_channel_prepare(&ctr);
    h.id++;
    security_receive(&ctr, &h, &d, false, false);
    step("security: authenticated channel rejects CTR", mesh_msgs_count() == before + 1);
    os_radio_set(OS_RADIO_MESH, false);
    settle(500);
}
