#include "mesh_paging.h"

static bool paging_tap(const char *label)
{
    lv_obj_t *o = find_visible(lv_layer_top(), label);
    if (!o) {
        o = find_visible(lv_screen_active(), label);
    }
    if (!o) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 80);
    return true;
}

/* A separate peer writes the specified fixed envelope, without using Aether's
 * paging encoder. Header offsets are the published private v1 wire contract. */
static void paging_receive(const uint8_t shared[32], uint32_t from, uint32_t to, uint32_t packet,
    uint32_t page, bool confirm, uint32_t port, const char *text)
{
    uint8_t body[200] = {'A', 'E', 'P', 'G', 1, confirm ? 2 : 1, 0, 0};
    for (unsigned i = 0; i < 4; i++) {
        body[8 + i] = (uint8_t)(page >> (8 * i));
    }
    size_t len = 12;
    if (!confirm && text) {
        const size_t n = strlen(text);
        memcpy(body + len, text, n);
        len += n;
    }
    mesh_header_t h = {
        .from = from, .to = to, .id = packet, .hop_start = 3, .hop_limit = 2, .want_ack = true};
    mesh_data_t d = {.portnum = port, .payload = body, .payload_len = len};
    uint8_t frame[MESH_MAX_LORA_LEN];
    const size_t n = mesh_msg_build_pkc(shared, &h, &d, packet, frame, sizeof frame);
    step("paging: independent peer packet seals", n > 0);
    mesh_phy_fake_receive(frame, n, -80, 3.0f);
    settle(280);
}

static int paging_receipts(const uint8_t shared[32], uint32_t page)
{
    int count = 0;
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t m;
        if (!mesh_msg_parse_pkc(frame, n, shared, scratch, sizeof scratch, &m) || m.data.portnum != 256 ||
            m.data.payload_len != 12) {
            continue;
        }
        const uint8_t *b = m.data.payload;
        const uint32_t id =
            (uint32_t)b[8] | ((uint32_t)b[9] << 8) | ((uint32_t)b[10] << 16) | ((uint32_t)b[11] << 24);
        if (!memcmp(b, "AEPG\1\2\0\0", 8) && id == page) {
            count++;
        }
    }
    return count;
}

static void paging_routing(
    const uint8_t shared[32], uint32_t peer, uint32_t us, uint32_t packet, uint32_t receipt)
{
    mesh_header_t h = {.from = peer, .to = us, .id = packet, .hop_start = 3, .hop_limit = 3};
    mesh_data_t d = {.portnum = MESH_PORT_ROUTING, .request_id = receipt};
    uint8_t frame[MESH_MAX_LORA_LEN];
    const size_t n = mesh_msg_build_pkc(shared, &h, &d, packet, frame, sizeof frame);
    mesh_phy_fake_receive(frame, n, -80, 3.0f);
    settle(280);
}

static void mesh_test_paging(void)
{
    const uint32_t us = 0x6b259ffd, peer = 0x40506070, page_id = 0x71a90001;
    os_app_home();
    os_modal_close();
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    step("paging: save config", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    settle(1200);
    step("paging: radio running", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }
    mesh_config_t live;
    step("paging: local key persisted", mesh_config_load(&live) && live.has_pkc_key);
    uint8_t priv[32], pub[32], our_pub[32], shared[32];
    memset(priv, 0x37, sizeof priv);
    step("paging: deterministic peer key", mesh_pkc_public(priv, pub) &&
                                               mesh_pkc_public(live.pkc_private, our_pub) &&
                                               mesh_pkc_shared(priv, our_pub, shared));
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -80, 3.0f, 1);
    mesh_nodedb_set_user(peer, "Carla", "CA", 0);
    mesh_nodedb_set_pkc(peer, pub);
    mesh_nodedb_set_favourite(peer, true);
    mesh_msgs_clear();
    harness_unlock();
    paging_receive(shared, peer, us, page_id, page_id, false, 256, "Nos reagrupamos en el refugio.");
    step("paging: favourite rings with app closed", os_ring_active(OS_RING_PAGING) &&
                                                        has_text("Confirm receipt") &&
                                                        has_text("Nos reagrupamos en el refugio."));
    mesh_hist_t m;
    step("paging: pending is a message, not confirmed",
        svc_mesh_page_snapshot(peer, page_id, false, &m) && !m.page_confirmed);
    step("paging: there is no automatic human receipt", paging_receipts(shared, page_id) == 0);
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_i18n_set_lang(lang);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(280);
            char shot[64];
            snprintf(shot, sizeof shot, "paging-receiver-%d-%s", lang, wide ? "landscape" : "portrait");
            test_shot(shot);
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(280);
    os_lock_lock();
    settle(280);
    step("paging: locked overlay hides sender and body",
        has_text("Unlock to read this page") && !find_visible(lv_layer_top(), "Carla") &&
            !find_visible(lv_layer_top(), "Nos reagrupamos en el refugio."));
    test_shot("paging-locked");
    harness_unlock();
    settle(280);
    step("paging: unlocking does not confirm",
        svc_mesh_page_snapshot(peer, page_id, false, &m) && !m.page_confirmed);
    step("paging: tap Silence", paging_tap("Silence"));
    settle(280);
    step("paging: silencing is not confirming",
        !os_ring_active(OS_RING_PAGING) && svc_mesh_page_snapshot(peer, page_id, false, &m) &&
            m.page_silenced && !m.page_confirmed && paging_receipts(shared, page_id) == 0);
    const int count = mesh_msgs_count();
    paging_receive(shared, peer, us, page_id, page_id, false, 256, "Nos reagrupamos en el refugio.");
    step("paging: duplicate stays silent and creates no extra message",
        mesh_msgs_count() == count && !os_ring_active(OS_RING_PAGING));
    int note_index = -1;
    for (int i = 0; i < os_notify_count(); i++) {
        os_note_view_t note;
        if (os_notify_at(i, &note) && !strcmp(note.ref, "p40506070:71a90001:i")) {
            note_index = i;
        }
    }
    step("paging: its own notification survives silence", note_index >= 0);
    if (note_index >= 0) {
        os_notify_activate(note_index);
    }
    settle(850);
    step("paging: reading its chat still does not confirm",
        has_text("Pending your confirmation") && svc_mesh_page_snapshot(peer, page_id, false, &m) &&
            !m.page_confirmed && paging_receipts(shared, page_id) == 0);
    test_shot("paging-pending-chat");
    step("paging: inject a card-write failure", mkdir(MESH_MSGS_PATH ".tmp", 0700) == 0);
    step("paging: real tap on Confirm receipt", paging_tap("Confirm receipt"));
    settle(850);
    step("paging: no receipt leaves before intent is durable",
        paging_receipts(shared, page_id) == 0 && svc_mesh_page_snapshot(peer, page_id, false, &m) &&
            m.page_confirmed && m.page_ack_state == MESH_PAGE_ACK_QUEUED);
    step("paging: restore card writes", rmdir(MESH_MSGS_PATH ".tmp") == 0);
    for (int i = 0; i < 1500 && !paging_receipts(shared, page_id); i++) {
        settle(5);
    }
    step("paging: human receipt was sent only after the tap",
        paging_receipts(shared, page_id) == 1 && svc_mesh_page_snapshot(peer, page_id, false, &m) &&
            m.page_confirmed && m.page_ack_state == MESH_PAGE_ACK_QUEUED);
    const uint32_t receipt = m.page_ack_id;
    for (int attempt = 2; attempt <= 3; attempt++) {
        settle(80);
        svc_mesh_test_expire_dm(receipt);
        for (int i = 0; i < 600 && paging_receipts(shared, page_id) < attempt; i++) {
            settle(5);
        }
    }
    settle(80);
    svc_mesh_test_expire_dm(receipt);
    settle(800);
    step("paging: lost human receipt stops after three attempts",
        paging_receipts(shared, page_id) == 3 && svc_mesh_page_snapshot(peer, page_id, false, &m) &&
            m.page_confirmed && m.page_ack_state == MESH_PAGE_ACK_FAILED);
    settle(850);
    test_shot("paging-receipt-lost");
    step("paging: retry action remains available", paging_tap("Retry confirmation"));
    svc_mesh_page_snapshot(peer, page_id, false, &m);
    const uint32_t retry = m.page_ack_id;
    for (int i = 0; i < 600 && mesh_test_sent_id(retry) < 1; i++) {
        settle(5);
    }
    step("paging: retry has a fresh receipt packet",
        retry && retry != receipt && mesh_test_sent_id(retry) == 1);
    paging_routing(shared, peer, us, 0x71a91001, retry);
    step("paging: peer ACK settles receipt delivery", svc_mesh_page_snapshot(peer, page_id, false, &m) &&
                                                          m.page_confirmed &&
                                                          m.page_ack_state == MESH_PAGE_ACK_DELIVERED);
    settle(850);
    test_shot("paging-receipt-delivered");

    /* The send action must be in the existing long-press sheet, alongside
     * Send as alert. A pointer hold/release must not also send plain text. */
    const int before_hold = mesh_msgs_count();
    lv_obj_t *ta = mesh_test_textarea(lv_screen_active());
    if (ta) {
        lv_textarea_set_text(ta, "Volvemos al refugio. Confirma recepción.");
    }
    lv_obj_t *send = find_visible(lv_screen_active(), AETHER_SYM_SEND);
    send = send ? lv_obj_get_parent(send) : NULL;
    if (send) {
        lv_area_t a;
        lv_obj_get_coords(send, &a);
        os_ui_sim_touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, true);
        settle(650);
        os_ui_sim_touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, false);
        settle(120);
    }
    step("paging: long hold offers both actions",
        ta && send && has_text("Send as alert") && has_text("Page with confirmation"));
    step("paging: hold release never sends plain text", mesh_msgs_count() == before_hold);
    test_shot("paging-send-options");
    os_ui_set_rotation_mode(90);
    settle(280);
    test_shot("paging-send-options-landscape");
    os_ui_set_rotation_mode(0);
    settle(280);
    step("paging: choose the new option", paging_tap("Page with confirmation"));
    settle(80);
    step("paging: confirmation identifies compatibility",
        has_text("Send a page?") &&
            has_text("Requires Aether on the receiver. Only a button press confirms receipt."));
    test_shot("paging-send-confirm");
    os_ui_set_rotation_mode(90);
    settle(280);
    test_shot("paging-send-confirm-landscape");
    os_ui_set_rotation_mode(0);
    settle(280);
    step("paging: send the page", paging_tap("Send page"));
    mesh_hist_t *outgoing = NULL;
    for (int i = mesh_msgs_count() - 1; i >= 0; i--) {
        if (mesh_msgs_at(i)->paging && !mesh_msgs_at(i)->from) {
            outgoing = mesh_msgs_at(i);
            break;
        }
    }
    const uint32_t sent = outgoing ? outgoing->id : 0;
    for (int i = 0; i < 600 && mesh_test_sent_id(sent) < 1; i++) {
        settle(5);
    }
    bool wire_ok = false;
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        mesh_header_t h;
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        if (!mesh_header_unpack(frame, n, &h) || h.id != sent) {
            continue;
        }
        wire_ok = mesh_msg_parse_pkc(frame, n, shared, scratch, sizeof scratch, &msg) && h.to == peer &&
                  h.want_ack && msg.data.portnum == 256 && msg.data.payload_len > 12 &&
                  !memcmp(msg.data.payload, "AEPG\1\1\0\0", 8);
    }
    step("paging: direct PKC envelope uses private port, not reserved 38", sent && wire_ok);
    step("paging: repeat is rate limited",
        svc_mesh_send_page(&((mesh_conv_t){.dm = true, .node = peer}), "Again") == SVC_MESH_TX_BUSY);
    paging_routing(shared, peer, us, 0x71a91002, sent);
    step("paging: radio ACK is separate from the human one",
        outgoing && outgoing->state == MESH_MSG_DELIVERED && !outgoing->page_confirmed);
    for (int wide = 0; wide < 2; wide++) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(850);
        lv_obj_t *status = find_visible(lv_screen_active(), "Waiting for human confirmation");
        if (status) {
            lv_obj_scroll_to_view_recursive(status, LV_ANIM_OFF);
            settle(80);
        }
        test_shot(wide ? "paging-sender-landscape" : "paging-sender-portrait");
    }
    if (outgoing) {
        outgoing->time_s = (uint32_t)time(NULL) - 301;
        mesh_msgs_changed();
    }
    settle(850);
    step("paging: five minutes is uncertain, not a claim of rejection",
        has_text("No human confirmation yet · 5 min") && outgoing && !outgoing->page_confirmed);
    paging_receive(shared, peer, us, 0x71a91003, sent + 1, true, 256, NULL);
    step("paging: unrelated receipt cannot confirm", outgoing && !outgoing->page_confirmed);
    uint8_t rogue_priv[32], rogue_pub[32], rogue_shared[32];
    memset(rogue_priv, 0x59, sizeof rogue_priv);
    const uint32_t rogue = 0x40506071;
    mesh_pkc_public(rogue_priv, rogue_pub);
    mesh_pkc_shared(rogue_priv, our_pub, rogue_shared);
    mesh_nodedb_heard(rogue, (uint32_t)time(NULL), -80, 3.0f, 1);
    mesh_nodedb_set_pkc(rogue, rogue_pub);
    paging_receive(rogue_shared, rogue, us, 0x71a92001, sent, true, 256, NULL);
    step("paging: another authenticated peer cannot confirm", outgoing && !outgoing->page_confirmed);
    paging_receive(shared, peer, us, 0x71a91004, sent, true, 38, NULL);
    step("paging: never interpret private bytes on official port 38", outgoing && !outgoing->page_confirmed);
    paging_receive(shared, peer, us, 0x71a91005, sent, true, 256, NULL);
    settle(850);
    step("paging: late matching human receipt confirms the page",
        outgoing && outgoing->page_confirmed && has_text("Confirmed by recipient"));
    test_shot("paging-sender-confirmed");
    mesh_nodedb_set_favourite(peer, false);
    os_app_home();
    paging_receive(shared, peer, us, 0x71a93001, 0x71a93001, false, 256, "Quiet sender");
    step("paging: non-favourite stays pending without takeover",
        !os_ring_active(OS_RING_PAGING) && svc_mesh_page_snapshot(peer, 0x71a93001, false, &m) &&
            !m.page_confirmed && m.page_silenced);
    step("paging: save final history", mesh_msgs_save());
    os_app_home();
    mesh_msgs_clear();
    mesh_msgs_load((uint32_t)time(NULL));
    step("paging: confirmed state survives card reload",
        svc_mesh_page_snapshot(peer, sent, true, &m) && m.page_confirmed &&
            svc_mesh_page_snapshot(peer, page_id, false, &m) && m.page_confirmed &&
            m.page_ack_state == MESH_PAGE_ACK_DELIVERED);
    os_ui_set_rotation_mode(0);
    os_i18n_set_lang(OS_LANG_EN);
    harness_unlock();
}
