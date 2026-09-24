/* Swipe deletion uses real pointer input and the production message store. */
#include "mesh_msgs.h"
#include "svc_mesh.h"
#include "mesh_config.h"
#include "mesh_msg.h"
#include "mesh_phy_fake.h"
#include "mesh_packet.h"

static void mesh_test_traceroute(void)
{
    const uint32_t us = 0x10203040u, target = 0x55667788u;
    mesh_config_t cfg;
    mesh_config_defaults(&cfg, us);
    step("trace test saves primary channel", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) settle(5);
    step("mesh radio starts", svc_mesh_running());
    if (!svc_mesh_running()) return;

    step("trace request queued", svc_mesh_trace_start(target) == SVC_MESH_TX_OK);
    svc_mesh_trace_t snap;
    for (int i = 0; i < 400; i++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) break;
        settle(5);
    }
    step("trace request transmitted", snap.state == SVC_MESH_TRACE_WAITING);
    bool found = false;
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t hdr;
        if (mesh_header_unpack(frame, n, &hdr) &&
            mesh_msg_parse(frame, n, cfg.channels, MESH_CHANNEL_SLOTS,
                           scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_TRACEROUTE) {
            found = hdr.to == target && hdr.want_ack &&
                    msg.data.want_response && msg.data.dest == target &&
                    msg.data.payload_len == 0;
            break;
        }
    }
    step("trace uses port 70, channel 0 and reliable response", found);

    mesh_route_t route = {0};
    route.route[0] = 0xabcdef12u;
    route.route_count = 1;
    route.snr_towards[0] = 16;
    route.snr_towards[1] = -8;
    route.snr_towards_count = 2;
    route.route_back[0] = 0x1234abcd;
    route.route_back_count = 1;
    route.snr_back[0] = 4;
    route.snr_back_count = 1;
    uint8_t payload[MESH_MAX_PAYLOAD_LEN];
    size_t payload_len = mesh_route_encode(&route, payload, sizeof payload);
    mesh_header_t hdr = {.from = target, .to = us, .id = 0x98765432u,
                         .hop_start = 3, .hop_limit = 2};
    mesh_data_t data = {.portnum = MESH_PORT_TRACEROUTE,
                        .payload = payload, .payload_len = payload_len,
                        .request_id = snap.request_id + 1, .dest = us};
    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data,
                                      frame, sizeof frame);
    step("test reply builds", frame_len > 0);
    if (!frame_len) return;
    mesh_phy_fake_receive(frame, frame_len, -95, 2.0f);
    svc_mesh_trace_snapshot(&snap);
    step("unrelated reply ignored", snap.state == SVC_MESH_TRACE_WAITING);

    hdr.id++;
    data.request_id = snap.request_id;
    frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data,
                               frame, sizeof frame);
    mesh_phy_fake_receive(frame, frame_len, -95, 2.0f);
    svc_mesh_trace_snapshot(&snap);
    step("matching reply produces route", snap.state == SVC_MESH_TRACE_RECEIVED &&
         snap.route.route_count == 1 && snap.route.route[0] == 0xabcdef12u &&
         snap.route.route_back_count == 1 && snap.route.snr_back_count == 2 &&
         snap.route.snr_back[1] == 8);

    mesh_nodedb_set_user(target, "Refugio Norte", "RNOR", 0);
    mesh_nodedb_set_user(0xabcdef12u, "Nodo Plaza", "PLAZ", 0);
    mesh_nodedb_set_user(0x1234abcdu, "Rep. Sierra", "RSIE", 0);
    os_app_home();
    os_ui_set_rotation_mode(1);
    os_app_open("meshtastic");
    settle(80);
    step("landscape nodes tab opens", click_text("Nodes"));
    settle(70);
    step("landscape node detail opens", click_text("Refugio Norte"));
    settle(30);
    step("trace action appears beside node actions", click_text("Trace route"));
    settle(30);
    step("trace view opens in landscape", find_by_text(lv_screen_active(),
         "Trace route · Refugio Norte") != NULL);
    for (int i = 0; i < 400; i++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) break;
        settle(5);
    }
    hdr.id++;
    data.request_id = snap.request_id;
    frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data,
                               frame, sizeof frame);
    mesh_phy_fake_receive(frame, frame_len, -95, 2.0f);
    settle(450);
    step("landscape route renders named hops", find_by_text(lv_screen_active(),
         "Route received") != NULL && find_by_text(lv_screen_active(),
         "Nodo Plaza") != NULL && find_by_text(lv_screen_active(),
         "Rep. Sierra") != NULL);
    os_app_home();

    /* CLIENT_MUTE still answers a traceroute addressed to itself. */
    hdr.id = 0x76543210u;
    hdr.want_ack = true;
    data.payload = NULL;
    data.payload_len = 0;
    data.request_id = 0;
    data.want_response = true;
    frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data,
                               frame, sizeof frame);
    const int before = mesh_phy_fake_sent_count();
    mesh_phy_fake_receive(frame, frame_len, -90, 3.0f);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() < before + 2; i++)
        settle(5);
    bool answered = false;
    for (int i = before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t reply_hdr;
        if (mesh_header_unpack(sent, n, &reply_hdr) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                           scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_TRACEROUTE) {
            mesh_route_t reply_route;
            answered = reply_hdr.to == target &&
                       msg.data.request_id == hdr.id &&
                       mesh_route_decode(msg.data.payload, msg.data.payload_len,
                                         &reply_route) &&
                       reply_route.snr_towards_count == 1 &&
                       reply_route.snr_towards[0] == 12;
            break;
        }
    }
    step("CLIENT_MUTE answers trace addressed to itself", answered);
    os_radio_set(OS_RADIO_MESH, false);
}

static void mesh_test_swipe(lv_obj_t *front)
{
    lv_area_t a;
    lv_obj_get_coords(front, &a);
    int y = (a.y1 + a.y2) / 2;
    int x = a.x2 - 30;
    os_ui_sim_touch(x, y, true);
    settle(12);
    for (int i = 1; i <= 24; ++i) {
        os_ui_sim_touch(x - i * 8, y, true);
        settle(3);
    }
    os_ui_sim_touch(x - 192, y, false);
    settle(120);
}

static int run_meshtastic_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) settle(1);
    if (!os_app_count()) return 1;
    harness_unlock();
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    mesh_msgs_clear();
    const mesh_conv_t ch = {.channel = 0};
    const mesh_conv_t dm = {.dm = true, .node = 0x12345678};
    mesh_msgs_add_rx(&ch, 0x11111111, 1, (uint32_t)time(NULL), 0, "Keep channel");
    mesh_msgs_add_rx(&ch, 0x22222222, 5, (uint32_t)time(NULL), 0, "Second channel message");
    svc_mesh_refresh_notifications();
    os_note_view_t summary;
    step("one conversation groups two messages", os_notify_at(0, &summary) &&
         !strcmp(summary.ref, "c0") && strstr(summary.body, "2 unread messages") &&
         strstr(summary.body, "Keep channel") &&
         strstr(summary.body, "Second channel message"));
    mesh_msgs_add_rx(&ch, 0x22222222, 6, (uint32_t)time(NULL), 0, "Third channel message");
    mesh_msgs_add_rx(&ch, 0x22222222, 7, (uint32_t)time(NULL), 0, "Fourth channel message");
    svc_mesh_refresh_notifications();
    step("busy channel shows count and three recent messages", os_notify_at(0, &summary) &&
         strstr(summary.body, "4 unread messages") &&
         !strstr(summary.body, "Keep channel") &&
         strstr(summary.body, "Second channel message") &&
         strstr(summary.body, "Fourth channel message"));
    mesh_msgs_add_rx(&dm, dm.node, 2, (uint32_t)time(NULL), 0, "Delete direct");
    svc_mesh_refresh_notifications();
    step("two conversations show one summary", os_notify_at(0, &summary) &&
         !strcmp(summary.ref, "all") && strstr(summary.body, "2 conversations") &&
         strstr(summary.body, "Fourth channel message") && strstr(summary.body, "Delete direct"));
    svc_mesh_alert_set_muted(&ch, true);
    step("muted channel leaves direct alert", os_notify_at(0, &summary) &&
         !strcmp(summary.ref, "d12345678"));
    svc_mesh_alert_set_muted(&ch, false);
    step("unmuting restores summary", os_notify_at(0, &summary) &&
         !strcmp(summary.ref, "all"));
    os_notify_activate(0);
    settle(80);
    step("summary opens conversation list", !strcmp(os_app_current(), "meshtastic") &&
         os_view_depth() == 1);
    os_app_home();
    mesh_msgs_clear();
    svc_mesh_refresh_notifications();
    mesh_msgs_add_rx(&ch, 0x11111111, 1, (uint32_t)time(NULL), 0, "Keep channel");
    mesh_msgs_add_rx(&dm, dm.node, 2, (uint32_t)time(NULL), 0, "Delete direct");
    step("seed conversations on card", mesh_msgs_save());
    mesh_msgs_add_rx(&ch, 0x11111111, 4, (uint32_t)time(NULL), 0, "Not on card yet");
    os_notify_post_ref("meshtastic", OS_NOTE_INFO, "SFNarrow", "New message", "c0");
    const int notes_before_repeat = os_notify_count();
    os_notify_post_ref("meshtastic", OS_NOTE_INFO, "SFNarrow", "Latest message", "c0");
    os_note_view_t note;
    step("repeat message updates one notification", os_notify_count() == notes_before_repeat &&
         os_notify_at(0, &note) && !strcmp(note.body, "Latest message"));
    os_notify_activate(0);
    settle(100);
    step("notification opens its conversation", !strcmp(os_app_current(), "meshtastic") &&
         os_view_depth() == 2);
    step("opening app keeps unsaved live message", mesh_msgs_count() == 3 &&
         find_by_text(lv_screen_active(), "Not on card yet") != NULL);
    os_app_home();
    mesh_msgs_clear();
    mesh_msgs_load((uint32_t)time(NULL));
    os_app_open("meshtastic");
    settle(150);
    const char *tabs[] = {"All", "Direct"};
    for (int i = 0; i < 2; ++i) {
        if (i) {
            mesh_msgs_add_rx(&dm, dm.node, 3, (uint32_t)time(NULL), 0, "Delete direct");
            settle(450);
        }
        step("select conversation tab", click_text(tabs[i]));
        settle(100);
        lv_obj_t *label = find_by_text(lv_screen_active(), "Delete direct");
        step("direct conversation exists", label != NULL);
        if (!label) continue;
        lv_obj_t *front = lv_obj_get_parent(label);
        mesh_test_swipe(front);
        step("swiping only reveals deletion", mesh_msgs_count() == 2);
        step("swipe reveals trash", lv_obj_get_style_translate_x(front, LV_PART_MAIN) < 0);
        lv_obj_t *trash = lv_obj_get_child(lv_obj_get_parent(front), 0);
        lv_area_t a;
        lv_obj_get_coords(trash, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 450);
        step("delete removes only direct messages", mesh_msgs_count() == 1 &&
             !mesh_msgs_at(0)->conv.dm);
        step("deleted direct disappears", find_by_text(lv_screen_active(), "Delete direct") == NULL);
    }
    click_text("All");
    settle(100);
    lv_obj_t *label = find_by_text(lv_screen_active(), "!11111111: Keep channel");
    step("channel remains", label != NULL);
    if (label) {
        lv_obj_t *front = lv_obj_get_parent(label);
        mesh_test_swipe(front);
        step("channel cannot reveal deletion", lv_obj_get_style_translate_x(front, LV_PART_MAIN) == 0);
        step("channel history remains", mesh_msgs_count() == 1);
    }
    mesh_msgs_save();
    mesh_msgs_clear();
    mesh_msgs_load((uint32_t)time(NULL));
    step("deletion survives reload", mesh_msgs_count() == 1 && !mesh_msgs_at(0)->conv.dm);
    mesh_test_traceroute();
    printf("meshtastic: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
