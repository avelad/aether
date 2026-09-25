/* Swipe deletion uses real pointer input and the production message store. */
#include "mesh_msgs.h"
#include "svc_mesh.h"
#include "mesh_config.h"
#include "mesh_msg.h"
#include "mesh_phy_fake.h"
#include "mesh_packet.h"
#include "mesh_position.h"
#include "mesh_pkc.h"
#include <math.h>

static int mesh_test_sent_id(uint32_t id)
{
    int count = 0;
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        mesh_header_t h;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        if (mesh_header_unpack(frame, n, &h) && h.id == id) count++;
    }
    return count;
}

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

    const int telemetry_before = mesh_phy_fake_sent_count();
    svc_mesh_test_due_telemetry();
    bool telemetry_sent = false;
    for (int wait = 0; wait < 400 && !telemetry_sent; wait++) {
        settle(5);
        for (int i = telemetry_before; i < mesh_phy_fake_sent_count(); i++) {
            size_t n;
            uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
            mesh_msg_t msg;
            mesh_header_t h;
            const uint8_t *sent = mesh_phy_fake_sent(i, &n);
            mesh_device_metrics_t metrics;
            if (mesh_header_unpack(sent, n, &h) &&
                mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                               scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_TELEMETRY &&
                mesh_device_metrics_decode(msg.data.payload,
                                           msg.data.payload_len, &metrics)) {
                telemetry_sent = h.to == MESH_NODE_BROADCAST &&
                    metrics.has_battery && metrics.battery_level == 87 &&
                    metrics.has_voltage && metrics.voltage > 3.0f &&
                    metrics.has_channel_utilization &&
                    metrics.channel_utilization > 0.0f &&
                    metrics.has_air_util_tx && metrics.air_util_tx > 0.0f;
                break;
            }
        }
    }
    step("battery and radio-use telemetry sent on primary", telemetry_sent);

    const uint32_t stranger = 0xaabbccdd;
    const int request_before = mesh_phy_fake_sent_count();
    step("whois request queued", svc_mesh_request_nodeinfo(stranger) == SVC_MESH_TX_OK);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= request_before; i++) settle(5);
    bool identity_request = false;
    for (int i = request_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                           scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_NODEINFO && h.to == stranger) {
            identity_request = h.want_ack && msg.data.want_response &&
                               msg.data.payload_len == 0;
            break;
        }
    }
    step("whois sends empty NodeInfo with want_response", identity_request);

    mesh_header_t who_hdr = {.from = stranger, .to = us, .id = 0xabbcc001,
                             .hop_start = 3, .hop_limit = 3};
    mesh_data_t who_data = {.portnum = MESH_PORT_NODEINFO,
                            .want_response = true};
    uint8_t who_frame[MESH_MAX_LORA_LEN];
    size_t who_len = mesh_msg_build(&cfg.channels[0], &who_hdr, &who_data,
                                    who_frame, sizeof who_frame);
    const int reply_before = mesh_phy_fake_sent_count();
    mesh_phy_fake_receive(who_frame, who_len, -75, 4.0f);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= reply_before; i++) settle(5);
    bool answered_whois = false;
    for (int i = reply_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                           scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_NODEINFO && h.to == stranger) {
            mesh_user_t user;
            answered_whois = msg.data.request_id == who_hdr.id &&
                             mesh_user_decode(msg.data.payload,
                                              msg.data.payload_len, &user) &&
                             user.role == 1;
            break;
        }
    }
    step("CLIENT_MUTE answers empty whois", answered_whois);

    uint8_t user_payload[100];
    mesh_pb_writer_t writer;
    mesh_pb_writer_init(&writer, user_payload, sizeof user_payload);
    const char *user_id = "!aabbccdd";
    const char *user_name = "Nodo Nuevo";
    mesh_pb_put_bytes(&writer, 1, (const uint8_t *)user_id, strlen(user_id));
    mesh_pb_put_bytes(&writer, 2, (const uint8_t *)user_name, strlen(user_name));
    who_data.want_response = false;
    who_data.payload = user_payload;
    who_data.payload_len = writer.len;
    who_hdr.id++;
    who_len = mesh_msg_build(&cfg.channels[0], &who_hdr, &who_data,
                             who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, who_len, -75, 4.0f);
    const mesh_node_t *named = mesh_nodedb_find(stranger);
    step("whois reply updates node name", named && !strcmp(named->long_name, user_name));
    step("NodeInfo without role field means CLIENT",
         named && named->has_role && named->role == 0);
    step("own node stays out of NodeDB", mesh_nodedb_find(us) == NULL);

    mesh_channel_t foreign_channel = cfg.channels[0];
    snprintf(foreign_channel.name, sizeof foreign_channel.name, "%s", "Foreign");
    step("foreign channel prepared", mesh_channel_prepare(&foreign_channel) &&
         foreign_channel.hash != cfg.channels[0].hash);
    mesh_header_t foreign_hdr = {.from = 0x44556677u, .to = MESH_NODE_BROADCAST,
                                 .id = 0xabba0001, .hop_start = 3, .hop_limit = 3};
    mesh_data_t foreign_data = {.portnum = MESH_PORT_TEXT_MESSAGE,
                                .payload = (const uint8_t *)"foreign", .payload_len = 7};
    uint8_t foreign_frame[MESH_MAX_LORA_LEN];
    const size_t foreign_len = mesh_msg_build(&foreign_channel, &foreign_hdr,
                                               &foreign_data, foreign_frame,
                                               sizeof foreign_frame);
    mesh_phy_fake_receive(foreign_frame, foreign_len, -81, 3.0f);
    step("undecodable foreign-channel header is not a queryable node",
         mesh_nodedb_find(foreign_hdr.from) == NULL);

    const uint32_t unknown_sender = 0x123abc45;
    mesh_header_t text_hdr = {.from = unknown_sender, .to = MESH_NODE_BROADCAST,
                              .id = 0x12340001, .hop_start = 3, .hop_limit = 3};
    const char *hello_text = "Hola";
    mesh_data_t text_data = {.portnum = MESH_PORT_TEXT_MESSAGE,
                             .payload = (const uint8_t *)hello_text,
                             .payload_len = strlen(hello_text)};
    size_t text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &text_data,
                                     who_frame, sizeof who_frame);
    const int auto_before = mesh_phy_fake_sent_count();
    mesh_phy_fake_receive(who_frame, text_len, -80, 3.0f);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= auto_before; i++) settle(5);
    bool automatic_whois = false;
    for (int i = auto_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                           scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_NODEINFO && h.to == unknown_sender)
            automatic_whois = msg.data.want_response &&
                              msg.data.payload_len == 0;
    }
    step("unknown text sender triggers bounded whois", automatic_whois);
    const int sent_after_whois = mesh_phy_fake_sent_count();
    text_hdr.id++;
    text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &text_data,
                              who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, text_len, -80, 3.0f);
    settle(600);
    step("repeat text does not trigger another whois",
         mesh_phy_fake_sent_count() == sent_after_whois);

    const mesh_conv_t ch0 = {.channel = 0};
    mesh_data_t quoted = text_data;
    quoted.reply_id = text_hdr.id;
    quoted.payload = (const uint8_t *)"Respuesta";
    quoted.payload_len = strlen((const char *)quoted.payload);
    text_hdr.id++;
    text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &quoted,
                              who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, text_len, -79, 3.0f);
    const mesh_hist_t *stored_reply = mesh_msgs_find(&ch0, text_hdr.id);
    step("received reply keeps original packet id",
         stored_reply && stored_reply->reply_id == quoted.reply_id &&
         !stored_reply->reaction);
    const int unread_before_reaction = mesh_msgs_unread(&ch0);
    quoted.reply_id = text_hdr.id;
    quoted.emoji = 1;
    quoted.payload = (const uint8_t *)"❤️";
    quoted.payload_len = strlen((const char *)quoted.payload);
    text_hdr.id++;
    text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &quoted,
                              who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, text_len, -79, 3.0f);
    const mesh_hist_t *stored_reaction = mesh_msgs_find(&ch0, text_hdr.id);
    step("received reaction attaches without increasing unread",
         stored_reaction && stored_reaction->reaction &&
         stored_reaction->reply_id == quoted.reply_id &&
         mesh_msgs_unread(&ch0) == unread_before_reaction);
    const uint32_t named_without_role = 0xaabbccdeu;
    mesh_nodedb_heard(named_without_role, (uint32_t)time(NULL), -78, 3.0f, 0);
    mesh_nodedb_set_user(named_without_role, "Nodo sin rol", "NSR", 0);
    step("named node does not request omitted default role",
         !svc_mesh_request_recent_nodeinfo(named_without_role));

    os_radio_set(OS_RADIO_MESH, false);
    for (int i = 0; i < 400 && svc_mesh_running(); i++) settle(5);
    step("mesh service stops on toggle", !svc_mesh_running());
    os_radio_set(OS_RADIO_MESH, true);
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) settle(5);
    step("mesh service restarts receiver", svc_mesh_running());

    const int rename_before = mesh_phy_fake_sent_count();
    snprintf(cfg.short_name, sizeof cfg.short_name, "%s", "aep4");
    step("renamed mesh identity saved", mesh_config_save(&cfg));
    svc_mesh_reconfigure();
    bool renamed_announced = false;
    for (int wait = 0; wait < 400 && !renamed_announced; wait++) {
        settle(5);
        for (int i = rename_before; i < mesh_phy_fake_sent_count(); i++) {
            size_t n;
            const uint8_t *sent = mesh_phy_fake_sent(i, &n);
            uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
            mesh_msg_t msg;
            mesh_header_t h;
            mesh_user_t user;
            if (mesh_header_unpack(sent, n, &h) &&
                mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                               scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_NODEINFO &&
                h.to == MESH_NODE_BROADCAST &&
                mesh_user_decode(msg.data.payload, msg.data.payload_len, &user) &&
                !strcmp(user.short_name, "aep4")) {
                renamed_announced = true;
                break;
            }
        }
    }
    step("short name change announces fresh NodeInfo", renamed_announced);

    cfg.position_enabled = true;
    cfg.position_precision = 13;
    cfg.position_interval_s = 900;
    board_sim_gnss_fix(false);
    settle(550);
    const int position_before = mesh_phy_fake_sent_count();
    step("position setting saved", mesh_config_save(&cfg));
    svc_mesh_reconfigure();
    settle(700);
    bool sent_without_fix = false;
    for (int i = position_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        if (mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                           scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_POSITION) sent_without_fix = true;
    }
    step("no position is sent without GNSS fix", !sent_without_fix);
    board_sim_gnss_fix(true);
    bool position_sent = false;
    for (int wait = 0; wait < 400 && !position_sent; wait++) {
        settle(5);
        for (int i = position_before; i < mesh_phy_fake_sent_count(); i++) {
            size_t n;
            const uint8_t *sent = mesh_phy_fake_sent(i, &n);
            uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
            mesh_msg_t msg;
            mesh_header_t h;
            mesh_pos_t pos;
            if (mesh_header_unpack(sent, n, &h) &&
                mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                               scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_POSITION &&
                mesh_pos_decode(msg.data.payload, msg.data.payload_len, &pos)) {
                gnss_state_t fix;
                svc_gnss_state(&fix);
                position_sent = h.to == MESH_NODE_BROADCAST && pos.has_latlon &&
                    pos.precision_bits == 13 &&
                    pos.latitude_i == mesh_position_truncate(
                        (int32_t)llround(fix.lat * 1e7), 13) &&
                    pos.longitude_i == mesh_position_truncate(
                        (int32_t)llround(fix.lon * 1e7), 13) &&
                    !pos.has_altitude;
                break;
            }
        }
    }
    step("recent GNSS fix sends privacy-truncated POSITION_APP", position_sent);
    cfg.position_enabled = false;
    cfg.position_precision = 0;
    step("position can be disabled", mesh_config_save(&cfg));
    svc_mesh_reconfigure();
    settle(600);

    mesh_conv_t retry_dm = {.dm = true, .node = target};
    step("direct message without peer key refused",
         svc_mesh_send_text(&retry_dm, "Not sealed") == SVC_MESH_TX_NO_KEY);
    mesh_nodedb_heard(target, (uint32_t)time(NULL), -80, 3.0f, 1);
    uint8_t peer_private[32], peer_public[32];
    step("peer public key created", mesh_pkc_keypair(peer_private, peer_public));
    step("peer public key stored", mesh_nodedb_set_pkc(target, peer_public));
    step("direct message queued for retry", svc_mesh_send_text(&retry_dm, "Retry test") == SVC_MESH_TX_OK);
    mesh_hist_t *retry_hist = mesh_msgs_at(mesh_msgs_count() - 1);
    const uint32_t retry_id = retry_hist ? retry_hist->id : 0;
    for (int wait = 0; wait < 400 && mesh_test_sent_id(retry_id) < 1; wait++) settle(5);
    step("direct message first attempt transmitted", retry_id && mesh_test_sent_id(retry_id) == 1);
    svc_mesh_test_expire_dm(retry_id);
    for (int wait = 0; wait < 400 && mesh_test_sent_id(retry_id) < 2; wait++) settle(5);
    step("direct message retry keeps packet id", mesh_test_sent_id(retry_id) == 2 &&
         retry_hist && retry_hist->tries == 2 && retry_hist->state == MESH_MSG_SENDING);
    svc_mesh_test_expire_dm(retry_id);
    for (int wait = 0; wait < 400 && mesh_test_sent_id(retry_id) < 3; wait++) settle(5);
    step("direct message has bounded third attempt", mesh_test_sent_id(retry_id) == 3 &&
         retry_hist && retry_hist->tries == 3);
    svc_mesh_test_expire_dm(retry_id);
    for (int wait = 0; wait < 400 && retry_hist &&
         retry_hist->state == MESH_MSG_SENDING; wait++) settle(5);
    step("missing ACK ends as unacknowledged", retry_hist &&
         retry_hist->state == MESH_MSG_UNACKED && mesh_test_sent_id(retry_id) == 3);

    step("second direct message queued", svc_mesh_send_text(&retry_dm, "ACK test") == SVC_MESH_TX_OK);
    mesh_hist_t *acked_hist = mesh_msgs_at(mesh_msgs_count() - 1);
    const uint32_t acked_id = acked_hist ? acked_hist->id : 0;
    for (int wait = 0; wait < 400 && mesh_test_sent_id(acked_id) < 1; wait++) settle(5);
    mesh_header_t ack_hdr = {.from = target, .to = us, .id = 0x98764444u,
                             .hop_start = 3, .hop_limit = 3};
    mesh_data_t ack_data = {.portnum = MESH_PORT_ROUTING, .request_id = acked_id};
    uint8_t ack_frame[MESH_MAX_LORA_LEN];
    const size_t ack_len = mesh_msg_build(&cfg.channels[0], &ack_hdr, &ack_data,
                                          ack_frame, sizeof ack_frame);
    mesh_phy_fake_receive(ack_frame, ack_len, -80, 3.0f);
    svc_mesh_test_expire_dm(acked_id);
    settle(650);
    step("ACK cancels queued retry", acked_hist &&
         acked_hist->state == MESH_MSG_DELIVERED && mesh_test_sent_id(acked_id) == 1);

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

    step("second trace queued for timeout check",
         svc_mesh_trace_start(target) == SVC_MESH_TX_OK);
    for (int i = 0; i < 400; i++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) break;
        settle(5);
    }
    svc_mesh_test_age_trace(29);
    svc_mesh_trace_snapshot(&snap);
    step("traceroute has one second left at 29 seconds",
         snap.state == SVC_MESH_TRACE_WAITING && snap.seconds_remaining == 1);
    svc_mesh_test_age_trace(30);
    svc_mesh_trace_snapshot(&snap);
    step("traceroute times out at 30 seconds", snap.state == SVC_MESH_TRACE_TIMEOUT);

    mesh_nodedb_set_user(target, "Refugio Norte", "RNOR", 0);
    mesh_nodedb_set_role(target, 1);
    mesh_nodedb_set_position(target, 394788900, -64487400, false, 0);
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
    step("known peer role appears", find_by_text(lv_screen_active(), "CLIENT_MUTE") != NULL);
    step("position offers map", find_by_text(lv_screen_active(), "View on map") != NULL);
    step("encrypted message action appears for keyed peer",
         find_by_text(lv_screen_active(), "Message") != NULL);
    step("trace action appears beside node actions", click_text("Trace route"));
    settle(30);
    step("trace view opens in landscape", find_by_text(lv_screen_active(),
         "Trace route · Refugio Norte") != NULL);
    for (int i = 0; i < 400; i++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) break;
        settle(5);
    }
    lv_obj_t *trace_status = NULL;
    for (int wait = 0; wait < 20 && !trace_status; wait++) {
        settle(50);
        trace_status = find_by_text(lv_screen_active(),
                                    "Waiting for route response…");
    }
    bool trace_layout_ok = false;
    if (trace_status) {
        lv_obj_t *banner = lv_obj_get_parent(trace_status);
        if (lv_obj_get_child_count(banner) >= 3) {
            lv_area_t label_box, spinner_box, countdown_box;
            lv_obj_get_coords(trace_status, &label_box);
            lv_obj_get_coords(lv_obj_get_child(banner, 1), &spinner_box);
            lv_obj_get_coords(lv_obj_get_child(banner, 2), &countdown_box);
            trace_layout_ok = label_box.x2 < spinner_box.x1 &&
                              spinner_box.x2 < countdown_box.x1;
            if (!trace_layout_ok)
                fprintf(stderr, "trace geometry: status %d..%d spinner %d..%d countdown %d..%d\n",
                        label_box.x1, label_box.x2, spinner_box.x1, spinner_box.x2,
                        countdown_box.x1, countdown_box.x2);
        }
    }
    step("traceroute spinner and countdown do not cover status", trace_layout_ok);
    if (trace_layout_ok) {
        lv_obj_t *countdown = lv_obj_get_child(lv_obj_get_parent(trace_status), 2);
        lv_area_t box;
        lv_obj_get_coords(countdown, &box);
        step("traceroute countdown stays on one line",
             box.y2 - box.y1 + 1 <= 32);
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
    os_view_pop();
    mesh_nodedb_set_user(target, "Ruta Actualizada", "RUTA", 0);
    settle(850);
    step("open node detail updates when NodeInfo arrives",
         find_by_text(lv_screen_active(), "Ruta Actualizada") != NULL);
    os_view_pop();
    settle(850);
    step("node list updates without reopening", find_by_text(lv_screen_active(),
         "Ruta Actualizada") != NULL);

    const uint32_t recent_node = 0x89abcdefu;
    mesh_nodedb_heard(recent_node, (uint32_t)time(NULL), -82, 2.0f, 1);
    settle(850);
    const int recent_before = mesh_phy_fake_sent_count();
    step("recent nameless node opens", click_text("!89abcdef"));
    step("automatic identity request is visible in node detail",
         find_by_text(lv_screen_active(), "Asked") != NULL);
    step("no direct message action without peer key",
         find_by_text(lv_screen_active(), "Message") == NULL);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= recent_before; i++)
        settle(5);
    bool detail_requested = false;
    for (int i = recent_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS,
                           scratch, sizeof scratch, &msg) &&
            h.to == recent_node && msg.data.portnum == MESH_PORT_NODEINFO &&
            msg.data.want_response && msg.data.payload_len == 0) {
            detail_requested = true;
        }
    }
    step("opening recent nameless detail requests NodeInfo", detail_requested);
    os_view_pop();
    settle(100);
    const int repeat_before = mesh_phy_fake_sent_count();
    step("recent nameless node reopens", click_text("!89abcdef"));
    step("recent identity request remains visible on reopen",
         find_by_text(lv_screen_active(), "Asked") != NULL);
    settle(600);
    step("reopening detail respects whois cooldown",
         mesh_phy_fake_sent_count() == repeat_before);
    os_view_pop();
    mesh_nodedb_heard(0x89abcdeeu, (uint32_t)time(NULL) - 600,
                      -90, 1.0f, 2);
    step("stale nameless node is not queried",
         !svc_mesh_request_recent_nodeinfo(0x89abcdeeu));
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
    mesh_msgs_add_rx_ref(&ch, 0x22222222, 8, (uint32_t)time(NULL), 0,
                         "❤️", 4, true);
    settle(850);
    for (int wide = 0; wide < 2; wide++) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(80);
        lv_obj_t *message = find_by_text(lv_screen_active(), "Not on card yet");
        lv_obj_t *reaction = find_by_text(lv_screen_active(), "❤️ 1");
        lv_area_t message_box = {0}, reaction_box = {0};
        if (message) lv_obj_get_coords(message, &message_box);
        if (reaction) lv_obj_get_coords(reaction, &reaction_box);
        step(wide ? "landscape reaction stays below text" :
                    "portrait reaction stays below text",
             message && reaction && reaction_box.y1 > message_box.y2);
    }
    os_ui_set_rotation_mode(0);
    settle(80);
    const uint32_t own_id = 0xdead1234u;
    mesh_msgs_add_tx(&ch, own_id, (uint32_t)time(NULL), "My own message");
    settle(850);
    lv_obj_t *own_label = find_by_text(lv_screen_active(), "My own message");
    if (own_label)
        lv_obj_send_event(lv_obj_get_parent(own_label), LV_EVENT_SHORT_CLICKED, NULL);
    step("own bubble tap opens reply actions",
         find_by_text(lv_layer_top(), "Reply") != NULL);
    step("reply to own message opens quote",
         click_text("Reply") &&
         find_by_text(lv_screen_active(), "↪ My own message   ×") != NULL);
    lv_obj_t *reply_label = find_by_text(lv_screen_active(), "↪ My own message   ×");
    lv_font_glyph_dsc_t reply_arrow;
    const lv_font_t *ui_fonts[] = {
        &aether_font_16, &aether_font_20, &aether_font_26, &aether_font_32
    };
    bool reply_arrow_available = true;
    for (unsigned i = 0; i < sizeof ui_fonts / sizeof ui_fonts[0]; i++)
        reply_arrow_available &= lv_font_get_glyph_dsc(ui_fonts[i],
                                                        &reply_arrow, 0x21AA, 0);
    step("reply quote uses Aether font with a visible arrow at every size",
         reply_label &&
         lv_obj_get_style_text_font(reply_label, LV_PART_MAIN) == &aether_font_26 &&
         reply_arrow_available);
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
    step("nodes tab selected before app exit", click_text("Nodes"));
    os_app_home();
    os_app_open("meshtastic");
    settle(100);
    lv_obj_t *all_chip = find_by_text(lv_screen_active(), "All");
    step("ordinary app entry resets to All",
         all_chip &&
         (lv_color_to_u32(lv_obj_get_style_bg_color(lv_obj_get_parent(all_chip),
                                                    LV_PART_MAIN)) & 0xffffff) == 0x1f6feb);
    mesh_test_traceroute();
    printf("meshtastic: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
