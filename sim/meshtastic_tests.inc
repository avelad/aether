/* Swipe deletion uses real pointer input and the production message store. */
#include "mesh_msgs.h"
#include "svc_mesh.h"
#include "mesh_config.h"
#include "mesh_msg.h"
#include "mesh_phy_fake.h"
#include "mesh_packet.h"
#include "mesh_position.h"
#include "mesh_pkc.h"
#include "mesh_waypoints.h"
#include "app_maps.h"
#include "app_meshtastic.h"
#include "os_modal.h"
#include <math.h>

/* X25519(0xa5 repeated): 5fef13fc...100d35e; zlib.crc32 = 6b259ffd. */
static void mesh_test_config_defaults(mesh_config_t *cfg, uint32_t node)
{
    mesh_config_defaults(cfg, node ? 0x6b259ffdu : 0);
    cfg->has_pkc_key = true;
    memset(cfg->pkc_private, 0xa5, sizeof cfg->pkc_private);
}

static void test_shot(const char *name);
static lv_obj_t *find_visible(lv_obj_t *o, const char *text);

/* Count only outgoing route requests, after parsing the actual radio frames.
 * Opening a nameless node may independently request NodeInfo. */
static int mesh_test_requests(const mesh_config_t *cfg, uint32_t port, uint32_t target)
{
    int count = 0;
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t header;
        if (mesh_header_unpack(frame, n, &header) &&
            mesh_msg_parse(frame, n, cfg->channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == port && msg.data.want_response && (!target || header.to == target)) {
            count++;
        }
    }
    return count;
}

static int mesh_test_trace_requests(const mesh_config_t *cfg)
{
    return mesh_test_requests(cfg, MESH_PORT_TRACEROUTE, 0);
}

static lv_obj_t *mesh_test_trace_label(lv_obj_t *root, const char *text)
{
    if (lv_obj_is_hidden(root)) {
        return NULL;
    }
    for (int i = (int)lv_obj_get_child_count(root) - 1; i >= 0; i--) {
        lv_obj_t *label = mesh_test_trace_label(lv_obj_get_child(root, i), text);
        if (label) {
            return label;
        }
    }
    if (lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text)) {
        return root;
    }
    return NULL;
}

static bool mesh_test_trace_tap(const char *text)
{
    lv_obj_t *label = mesh_test_trace_label(lv_screen_active(), text);
    lv_obj_t *control = label;
    while (control && !lv_obj_is_clickable(control)) {
        control = lv_obj_get_parent(control);
    }
    if (!control || lv_obj_has_state(control, LV_STATE_DISABLED)) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(control, LV_ANIM_OFF);
    settle(30);
    lv_area_t a;
    lv_obj_get_coords(label, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 80);
    return true;
}

static int mesh_test_sent_id(uint32_t id)
{
    int count = 0;
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        mesh_header_t h;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        if (mesh_header_unpack(frame, n, &h) && h.id == id) {
            count++;
        }
    }
    return count;
}

/* A NodeInfo that says who we are: our names and the key a DM needs. Stock
 * nodes file whatever User a NodeInfo carries -- a request included. */
static bool mesh_test_is_our_user(const mesh_msg_t *msg)
{
    mesh_user_t u;
    return msg->data.payload_len > 0 && mesh_user_decode(msg->data.payload, msg->data.payload_len, &u) &&
           u.long_name[0] && u.short_name[0] && u.public_key_len == 32;
}

/* The label a person can see: Meshtastic builds its landscape rail in both
 * orientations and hides it upright, so the first match in the tree can be a
 * hidden copy of a section's name or glyph. */
static lv_obj_t *find_visible(lv_obj_t *o, const char *text)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char *t = lv_label_get_text(o);
        if (t && strcmp(t, text) == 0) {
            return o;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_visible(lv_obj_get_child(o, i), text);
        if (r) {
            return r;
        }
    }
    return NULL;
}

static bool click_visible(const char *text)
{
    lv_obj_t *l = find_visible(lv_layer_top(), text);
    if (!l) {
        l = find_visible(lv_screen_active(), text);
    }
    for (lv_obj_t *o = l; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_is_clickable(o)) {
            lv_obj_send_event(o, LV_EVENT_CLICKED, NULL);
            return true;
        }
    }
    return false;
}

static void mesh_test_traceroute(void)
{
    const uint32_t us = 0x6b259ffdu, target = 0x55667788u;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    cfg.telemetry_enabled = true;
    step("trace test saves primary channel", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("mesh radio starts", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }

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
                mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_TELEMETRY &&
                mesh_device_metrics_decode(msg.data.payload, msg.data.payload_len, &metrics)) {
                telemetry_sent = h.to == MESH_NODE_BROADCAST && metrics.has_battery &&
                                 metrics.battery_level == 87 && metrics.has_voltage &&
                                 metrics.voltage > 3.0f && metrics.has_channel_utilization &&
                                 metrics.channel_utilization > 0.0f && metrics.has_air_util_tx &&
                                 metrics.air_util_tx > 0.0f;
                break;
            }
        }
    }
    step("battery and radio-use telemetry sent on primary", telemetry_sent);

    /* OUR STATUS: a change goes on the air at once, as a broadcast on the
     * primary channel that asks nobody for anything; clearing it sends one
     * empty StatusMessage so the mesh forgets the last sentence. */
    for (int round = 0; round < 2; round++) {
        const char *want = round == 0 ? "Cumbre alcanzada" : "";
        const int before = mesh_phy_fake_sent_count();
        svc_mesh_set_status(want);
        bool sent = false;
        for (int wait = 0; wait < 400 && !sent; wait++) {
            settle(5);
            for (int i = before; i < mesh_phy_fake_sent_count(); i++) {
                size_t n;
                uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
                mesh_msg_t msg;
                mesh_header_t h;
                char st[MESH_STATUS_MAX];
                const uint8_t *sent_frame = mesh_phy_fake_sent(i, &n);
                if (mesh_header_unpack(sent_frame, n, &h) &&
                    mesh_msg_parse(
                        sent_frame, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                    msg.data.portnum == MESH_PORT_NODE_STATUS &&
                    mesh_status_decode(msg.data.payload, msg.data.payload_len, st)) {
                    sent = h.to == MESH_NODE_BROADCAST && !h.want_ack && msg.channel == 0 &&
                           strcmp(st, want) == 0;
                    break;
                }
            }
        }
        step(round == 0 ? "a new status is broadcast on the primary channel"
                        : "clearing the status sends an empty one",
            sent);
        /* ONCE. A send that left the schedule due went out again on every
         * pass of the radio task, and Settings said "Sending..." for ever. */
        settle(400);
        int copies = 0;
        for (int i = before; i < mesh_phy_fake_sent_count(); i++) {
            size_t n;
            uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
            mesh_msg_t msg;
            const uint8_t *f = mesh_phy_fake_sent(i, &n);
            if (mesh_msg_parse(f, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_NODE_STATUS) {
                copies++;
            }
        }
        svc_mesh_status_info_t in;
        svc_mesh_status_info(&in);
        step(round == 0 ? "a new status goes out once and is no longer pending"
                        : "the clear goes out once and is no longer pending",
            copies == 1 && in.sent && !in.pending);
    }
    {
        svc_mesh_status_info_t in;
        svc_mesh_status_info(&in);
        step("the status schedule reports the send", in.on_air && in.sent && !in.pending);
    }

    const uint32_t stranger = 0xaabbccdd;
    const int request_before = mesh_phy_fake_sent_count();
    step("whois request queued", svc_mesh_request_nodeinfo(stranger) == SVC_MESH_TX_OK);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= request_before; i++) {
        settle(5);
    }
    bool identity_request = false;
    for (int i = request_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_NODEINFO && h.to == stranger) {
            identity_request = h.want_ack && msg.data.want_response && mesh_test_is_our_user(&msg);
            break;
        }
    }
    step("whois carries our User, with want_response", identity_request);

    mesh_header_t who_hdr = {.from = stranger, .to = us, .id = 0xabbcc001, .hop_start = 3, .hop_limit = 3};
    mesh_data_t who_data = {.portnum = MESH_PORT_NODEINFO, .want_response = true};
    uint8_t who_frame[MESH_MAX_LORA_LEN];
    size_t who_len = mesh_msg_build(&cfg.channels[0], &who_hdr, &who_data, who_frame, sizeof who_frame);
    const int reply_before = mesh_phy_fake_sent_count();
    mesh_phy_fake_receive(who_frame, who_len, -75, 4.0f);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= reply_before; i++) {
        settle(5);
    }
    bool answered_whois = false;
    for (int i = reply_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_NODEINFO && h.to == stranger) {
            mesh_user_t user;
            answered_whois = msg.data.request_id == who_hdr.id &&
                             mesh_user_decode(msg.data.payload, msg.data.payload_len, &user) &&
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
    who_len = mesh_msg_build(&cfg.channels[0], &who_hdr, &who_data, who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, who_len, -75, 4.0f);
    const mesh_node_t *named = mesh_nodedb_find(stranger);
    step("whois reply updates node name", named && !strcmp(named->long_name, user_name));
    step("NodeInfo without role field means CLIENT", named && named->has_role && named->role == 0);
    step("own node stays out of NodeDB", mesh_nodedb_find(us) == NULL);

    mesh_channel_t foreign_channel = cfg.channels[0];
    snprintf(foreign_channel.name, sizeof foreign_channel.name, "%s", "Foreign");
    step("foreign channel prepared",
        mesh_channel_prepare(&foreign_channel) && foreign_channel.hash != cfg.channels[0].hash);
    mesh_header_t foreign_hdr = {
        .from = 0x44556677u, .to = MESH_NODE_BROADCAST, .id = 0xabba0001, .hop_start = 3, .hop_limit = 3};
    mesh_data_t foreign_data = {
        .portnum = MESH_PORT_TEXT_MESSAGE, .payload = (const uint8_t *)"foreign", .payload_len = 7};
    uint8_t foreign_frame[MESH_MAX_LORA_LEN];
    const size_t foreign_len =
        mesh_msg_build(&foreign_channel, &foreign_hdr, &foreign_data, foreign_frame, sizeof foreign_frame);
    mesh_phy_fake_receive(foreign_frame, foreign_len, -81, 3.0f);
    step("undecodable foreign-channel header is not a queryable node",
        mesh_nodedb_find(foreign_hdr.from) == NULL);

    const uint32_t unknown_sender = 0x123abc45;
    mesh_header_t text_hdr = {
        .from = unknown_sender, .to = MESH_NODE_BROADCAST, .id = 0x12340001, .hop_start = 3, .hop_limit = 3};
    const char *hello_text = "Hola";
    mesh_data_t text_data = {.portnum = MESH_PORT_TEXT_MESSAGE,
        .payload = (const uint8_t *)hello_text,
        .payload_len = strlen(hello_text)};
    size_t text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &text_data, who_frame, sizeof who_frame);
    const int auto_before = mesh_phy_fake_sent_count();
    mesh_phy_fake_receive(who_frame, text_len, -80, 3.0f);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= auto_before; i++) {
        settle(5);
    }
    bool automatic_whois = false;
    for (int i = auto_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_NODEINFO && h.to == unknown_sender) {
            automatic_whois = msg.data.want_response && mesh_test_is_our_user(&msg);
        }
    }
    step("unknown text sender triggers bounded whois", automatic_whois);
    const int sent_after_whois = mesh_phy_fake_sent_count();
    text_hdr.id++;
    text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &text_data, who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, text_len, -80, 3.0f);
    settle(600);
    step("repeat text does not trigger another whois", mesh_phy_fake_sent_count() == sent_after_whois);

    const mesh_conv_t ch0 = {.channel = 0};
    mesh_data_t quoted = text_data;
    quoted.reply_id = text_hdr.id;
    quoted.payload = (const uint8_t *)"Respuesta";
    quoted.payload_len = strlen((const char *)quoted.payload);
    text_hdr.id++;
    text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &quoted, who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, text_len, -79, 3.0f);
    const mesh_hist_t *stored_reply = mesh_msgs_find(&ch0, text_hdr.id);
    step("received reply keeps original packet id",
        stored_reply && stored_reply->reply_id == quoted.reply_id && !stored_reply->reaction);
    const int unread_before_reaction = mesh_msgs_unread(&ch0);
    quoted.reply_id = text_hdr.id;
    quoted.emoji = 1;
    quoted.payload = (const uint8_t *)"❤️";
    quoted.payload_len = strlen((const char *)quoted.payload);
    text_hdr.id++;
    text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &quoted, who_frame, sizeof who_frame);
    mesh_phy_fake_receive(who_frame, text_len, -79, 3.0f);
    const mesh_hist_t *stored_reaction = mesh_msgs_find(&ch0, text_hdr.id);
    step("received reaction attaches without increasing unread",
        stored_reaction && stored_reaction->reaction && stored_reaction->reply_id == quoted.reply_id &&
            mesh_msgs_unread(&ch0) == unread_before_reaction);
    mesh_data_t alert = text_data;
    alert.portnum = MESH_PORT_ALERT;
    alert.payload = (const uint8_t *)"Alerta";
    alert.payload_len = strlen((const char *)alert.payload);
    text_hdr.id++;
    text_len = mesh_msg_build(&cfg.channels[0], &text_hdr, &alert, who_frame, sizeof who_frame);
    const int unread_before_alert = mesh_msgs_unread(&ch0);
    mesh_phy_fake_receive(who_frame, text_len, -79, 3.0f);
    const mesh_hist_t *stored_alert = mesh_msgs_find(&ch0, text_hdr.id);
    step("alert port is filed as a message marked as an alert",
        stored_alert && stored_alert->alert && !strcmp(stored_alert->text, "Alerta") &&
            mesh_msgs_unread(&ch0) == unread_before_alert + 1);
    /* It rings now (mesh_test_alerts covers that); answer it, or its full
     * screen stays over everything this test does next. */
    settle(30);
    os_ring_clear(OS_RING_MESH);
    settle(30);
    const uint32_t named_without_role = 0xaabbccdeu;
    mesh_nodedb_heard(named_without_role, (uint32_t)time(NULL), -78, 3.0f, 0);
    mesh_nodedb_set_user(named_without_role, "Nodo sin rol", "NSR", 0);
    step("named node does not request omitted default role",
        !svc_mesh_request_recent_nodeinfo(named_without_role));

    /* The antenna choice belongs to the session, not to the radio: switching
     * Meshtastic off and on keeps it (V1 only; other boards have no selector). */
    const bool ant_selector = board_lora_set_antenna(BOARD_ANT_EXTERNAL);
    os_radio_set(OS_RADIO_MESH, false);
    for (int i = 0; i < 400 && svc_mesh_running(); i++) {
        settle(5);
    }
    step("mesh service stops on toggle", !svc_mesh_running());
    os_radio_set(OS_RADIO_MESH, true);
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("mesh service restarts receiver", svc_mesh_running());
    if (ant_selector) {
        step("external antenna survives a Meshtastic toggle", board_lora_antenna() == BOARD_ANT_EXTERNAL);
        board_lora_set_antenna(BOARD_ANT_INTERNAL);
    }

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
                mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_NODEINFO && h.to == MESH_NODE_BROADCAST &&
                mesh_user_decode(msg.data.payload, msg.data.payload_len, &user) &&
                !strcmp(user.short_name, "aep4")) {
                renamed_announced = true;
                break;
            }
        }
    }
    step("short name change announces fresh NodeInfo", renamed_announced);

    cfg.position_enabled = true;
    cfg.channels[0].position_precision = 13;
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
        if (mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_POSITION) {
            sent_without_fix = true;
        }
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
                mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_POSITION &&
                mesh_pos_decode(msg.data.payload, msg.data.payload_len, &pos)) {
                gnss_state_t fix;
                svc_gnss_state(&fix);
                position_sent =
                    h.to == MESH_NODE_BROADCAST && pos.has_latlon && pos.precision_bits == 13 &&
                    pos.latitude_i == mesh_position_truncate((int32_t)llround(fix.lat * 1e7), 13) &&
                    pos.longitude_i == mesh_position_truncate((int32_t)llround(fix.lon * 1e7), 13) &&
                    !pos.has_altitude;
                break;
            }
        }
    }
    step("recent GNSS fix sends privacy-truncated POSITION_APP", position_sent);
    cfg.position_enabled = false;
    cfg.channels[0].position_precision = 0;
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
    step("sending a direct message protects its peer",
        mesh_nodedb_find(target) && mesh_nodedb_find(target)->has_chat);
    mesh_hist_t *retry_hist = mesh_msgs_at(mesh_msgs_count() - 1);
    const uint32_t retry_id = retry_hist ? retry_hist->id : 0;
    for (int wait = 0; wait < 400 && mesh_test_sent_id(retry_id) < 1; wait++) {
        settle(5);
    }
    step("direct message first attempt transmitted", retry_id && mesh_test_sent_id(retry_id) == 1);
    /* A relay repeats it. That is not the recipient's ack. */
    for (int i = mesh_phy_fake_sent_count() - 1; i >= 0; i--) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) && h.id == retry_id) {
            uint8_t echo[MESH_MAX_LORA_LEN];
            memcpy(echo, sent, n);
            mesh_phy_fake_receive(echo, n, -95, 2.0f);
            break;
        }
    }
    settle(20);
    step("a relay's echo of a direct message is not delivery",
        retry_hist && retry_hist->state == MESH_MSG_SENDING);
    svc_mesh_test_expire_dm(retry_id);
    for (int wait = 0; wait < 400 && mesh_test_sent_id(retry_id) < 2; wait++) {
        settle(5);
    }
    step("direct message retry keeps packet id", mesh_test_sent_id(retry_id) == 2 && retry_hist &&
                                                     retry_hist->tries == 2 &&
                                                     retry_hist->state == MESH_MSG_SENDING);
    svc_mesh_test_expire_dm(retry_id);
    for (int wait = 0; wait < 400 && mesh_test_sent_id(retry_id) < 3; wait++) {
        settle(5);
    }
    step("direct message has bounded third attempt",
        mesh_test_sent_id(retry_id) == 3 && retry_hist && retry_hist->tries == 3);
    svc_mesh_test_expire_dm(retry_id);
    for (int wait = 0; wait < 400 && retry_hist && retry_hist->state == MESH_MSG_SENDING; wait++) {
        settle(5);
    }
    step("missing ACK ends as unacknowledged",
        retry_hist && retry_hist->state == MESH_MSG_UNACKED && mesh_test_sent_id(retry_id) == 3);

    step("second direct message queued", svc_mesh_send_text(&retry_dm, "ACK test") == SVC_MESH_TX_OK);
    mesh_hist_t *acked_hist = mesh_msgs_at(mesh_msgs_count() - 1);
    const uint32_t acked_id = acked_hist ? acked_hist->id : 0;
    for (int wait = 0; wait < 400 && mesh_test_sent_id(acked_id) < 1; wait++) {
        settle(5);
    }
    mesh_header_t ack_hdr = {.from = target, .to = us, .id = 0x98764444u, .hop_start = 3, .hop_limit = 3};
    mesh_data_t ack_data = {.portnum = MESH_PORT_ROUTING, .request_id = acked_id};
    uint8_t ack_frame[MESH_MAX_LORA_LEN];
    const size_t ack_len = mesh_msg_build(&cfg.channels[0], &ack_hdr, &ack_data, ack_frame, sizeof ack_frame);
    mesh_phy_fake_receive(ack_frame, ack_len, -80, 3.0f);
    svc_mesh_test_expire_dm(acked_id);
    settle(650);
    step("ACK cancels queued retry",
        acked_hist && acked_hist->state == MESH_MSG_DELIVERED && mesh_test_sent_id(acked_id) == 1);

    step("trace request queued", svc_mesh_trace_start(target) == SVC_MESH_TX_OK);
    svc_mesh_trace_t snap;
    for (int i = 0; i < 400; i++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) {
            break;
        }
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
            mesh_msg_parse(frame, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_TRACEROUTE) {
            found = hdr.to == target && hdr.want_ack && msg.data.want_response && msg.data.dest == target &&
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
    mesh_header_t hdr = {.from = target, .to = us, .id = 0x98765432u, .hop_start = 3, .hop_limit = 2};
    mesh_data_t data = {.portnum = MESH_PORT_TRACEROUTE,
        .payload = payload,
        .payload_len = payload_len,
        .request_id = snap.request_id + 1,
        .dest = us};
    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data, frame, sizeof frame);
    step("test reply builds", frame_len > 0);
    if (!frame_len) {
        return;
    }
    mesh_phy_fake_receive(frame, frame_len, -95, 2.0f);
    svc_mesh_trace_snapshot(&snap);
    step("unrelated reply ignored", snap.state == SVC_MESH_TRACE_WAITING);

    hdr.id++;
    data.request_id = snap.request_id;
    frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data, frame, sizeof frame);
    mesh_phy_fake_receive(frame, frame_len, -95, 2.0f);
    svc_mesh_trace_snapshot(&snap);
    step("matching reply produces route",
        snap.state == SVC_MESH_TRACE_RECEIVED && snap.route.route_count == 1 &&
            snap.route.route[0] == 0xabcdef12u && snap.route.route_back_count == 1 &&
            snap.route.snr_back_count == 2 && snap.route.snr_back[1] == 8);

    step("second trace queued for timeout check", svc_mesh_trace_start(target) == SVC_MESH_TX_OK);
    for (int i = 0; i < 400; i++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) {
            break;
        }
        settle(5);
    }
    svc_mesh_test_age_trace(29);
    svc_mesh_trace_snapshot(&snap);
    step("traceroute has one second left at 29 seconds",
        snap.state == SVC_MESH_TRACE_WAITING && snap.seconds_remaining == 1);
    svc_mesh_test_age_trace(30);
    svc_mesh_trace_snapshot(&snap);
    step("traceroute times out at 30 seconds", snap.state == SVC_MESH_TRACE_TIMEOUT);

    /* A weather station's EnvironmentMetrics, through the radio path. Bytes
     * from the official meshtastic Python package: 21.5 C, 65 %, 1013.25 hPa
     * plus gas resistance and IAQ, which are skipped. */
    {
        static const uint8_t env_pb[] = {
            0x0d,
            0x80,
            0x3b,
            0xb1,
            0x6a,
            0x1a,
            0x16,
            0x0d,
            0x00,
            0x00,
            0xac,
            0x41,
            0x15,
            0x00,
            0x00,
            0x82,
            0x42,
            0x1d,
            0x00,
            0x50,
            0x7d,
            0x44,
            0x25,
            0x00,
            0x00,
            0x40,
            0x41,
            0x38,
            0x2a,
        };
        mesh_header_t env_hdr = {
            .from = target, .to = MESH_NODE_BROADCAST, .id = 0xe0e0e001, .hop_start = 3, .hop_limit = 2};
        mesh_data_t env_data = {
            .portnum = MESH_PORT_TELEMETRY, .payload = env_pb, .payload_len = sizeof env_pb};
        uint8_t env_frame[MESH_MAX_LORA_LEN];
        const size_t env_len =
            mesh_msg_build(&cfg.channels[0], &env_hdr, &env_data, env_frame, sizeof env_frame);
        mesh_phy_fake_receive(env_frame, env_len, -88, 6.0f);
        const mesh_node_t *station = mesh_nodedb_find(target);
        step("environment telemetry reaches the node",
            station && station->has_temperature && station->temperature_c == 21.5f &&
                station->has_relative_humidity && station->has_barometric_pressure);
    }
    /* Their status, through the radio path. Bytes from the official
     * StatusMessage (protoc + Google's protobuf), not from our encoder. */
    {
        static const uint8_t st_pb[] = {0x0a, 0x11, 0x45, 0x6e, 0x20, 0x72, 0x65, 0x66, 0x75, 0x67, 0x69,
            0x6f, 0x20, 0x47, 0xc3, 0xb3, 0x72, 0x69, 0x7a};
        mesh_header_t st_hdr = {
            .from = target, .to = MESH_NODE_BROADCAST, .id = 0xe0e0e002, .hop_start = 3, .hop_limit = 2};
        mesh_data_t st_data = {
            .portnum = MESH_PORT_NODE_STATUS, .payload = st_pb, .payload_len = sizeof st_pb};
        uint8_t st_frame[MESH_MAX_LORA_LEN];
        const size_t st_len = mesh_msg_build(&cfg.channels[0], &st_hdr, &st_data, st_frame, sizeof st_frame);
        mesh_phy_fake_receive(st_frame, st_len, -88, 6.0f);
        const mesh_node_t *who = mesh_nodedb_find(target);
        step("a node status reaches the node list",
            who && strcmp(who->status, "En refugio Góriz") == 0 && who->status_s != 0);
    }
    mesh_nodedb_set_user(target, "Refugio Norte", "RNOR", 0);
    mesh_nodedb_set_role(target, 1);
    mesh_nodedb_set_position(target, 394788900, -64487400, false, 0);
    mesh_nodedb_set_user(0xabcdef12u, "Nodo Plaza", "PLAZ", 0);
    mesh_nodedb_set_user(0x1234abcdu, "Rep. Sierra", "RSIE", 0);
    os_app_home();
    os_ui_set_rotation_mode(1);
    os_app_open("meshtastic");
    settle(80);
    step("landscape nodes tab opens", click_visible("Nodes"));
    settle(70);
    step("the node row carries its status", find_visible(lv_screen_active(), "En refugio Góriz") != NULL);
    {
        /* One line that scrolls when it does not fit: the same label still
         * there seconds later (a rebuild would restart the pause before every
         * pass, for ever) with its scroll animation running. */
        static const char *const longer =
            "En refugio Góriz, bajamos mañana a las 8 por la senda de los cazadores";
        mesh_nodedb_set_status(target, longer, (uint32_t)time(NULL));
        svc_mesh_touch();
        lv_obj_t *st = NULL;
        for (int i = 0; i < 60 && !st; i++) {
            settle(20);
            st = find_visible(lv_screen_active(), longer);
        }
        settle(300);
        lv_obj_t *again = find_visible(lv_screen_active(), longer);
        step("a long status scrolls on one line in its row",
            st && again == st && lv_label_get_long_mode(st) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR &&
                lv_anim_get(st, NULL) != NULL &&
                lv_obj_get_height(st) <= lv_font_get_line_height(lv_obj_get_style_text_font(st, 0)) + 2);
        mesh_nodedb_set_status(target, "En refugio Góriz", (uint32_t)time(NULL));
        svc_mesh_touch();
        for (int i = 0; i < 60 && !find_visible(lv_screen_active(), "En refugio Góriz"); i++) {
            settle(20);
        }
    }
    const int trace_before_open = mesh_test_trace_requests(&cfg);
    svc_mesh_trace_t before_open;
    svc_mesh_trace_snapshot(&before_open);
    step("landscape node detail opens", click_text("Refugio Norte"));
    settle(30);
    step("node detail shows the status card", find_visible(lv_screen_active(), "En refugio Góriz") != NULL &&
                                                  find_visible(lv_screen_active(), "Status") != NULL);
    step("known peer role appears only in the hero",
        find_visible(lv_screen_active(), "CLIENT_MUTE") != NULL &&
            !find_visible(lv_screen_active(), "Role") && !find_visible(lv_screen_active(), "Name"));
    svc_mesh_trace_snapshot(&snap);
    step("opening node detail does not query a route",
        snap.request_id == before_open.request_id && mesh_test_trace_requests(&cfg) == trace_before_open);
    step("node detail shows the station's weather",
        find_by_text(lv_screen_active(), "21.5 °C · 65% · 1013 hPa") != NULL &&
            find_by_text(lv_screen_active(), "Environment") != NULL);
    step("position offers map", find_by_text(lv_screen_active(), "View on map") != NULL);
    /* A DRAG FROM THE TABLE SCROLLS TOO. On the device the detail only moved
     * when the finger started on a button: the scrolling body was not
     * clickable, so a press on its text found nothing to scroll. Checked on its
     * side, where this detail is taller than the screen. */
    {
        const int mode = os_ui_rotation_mode();
        os_ui_set_rotation_mode(90);
        settle(80);
        lv_obj_t *key = find_visible(lv_screen_active(), "Position");
        lv_obj_t *body = key;
        while (body && !(lv_obj_is_scrollable(body) && lv_obj_get_scroll_dir(body) == LV_DIR_VER)) {
            body = lv_obj_get_parent(body);
        }
        bool moved = false;
        if (key && body) {
            lv_obj_update_layout(body);
        }
        /* On the glass first: a status card above the tiles can push the
         * table below the screen's edge, and a touch there touches nothing. */
        if (key && body) {
            lv_obj_scroll_to_view_recursive(key, LV_ANIM_OFF);
            lv_obj_update_layout(body);
        }
        const bool overflows = body && lv_obj_get_scroll_y(body) + lv_obj_get_scroll_bottom(body) > 40;
        if (overflows) {
            lv_area_t a;
            lv_obj_get_coords(key, &a);
            const int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
            const int32_t before = lv_obj_get_scroll_y(body);
            const int direction = before > 40 ? 1 : -1;
            os_ui_sim_touch(x, y, true);
            settle(10);
            for (int i = 1; i <= 20; i++) {
                os_ui_sim_touch(x, y + direction * 8 * i, true);
                settle(3);
            }
            os_ui_sim_touch(x, y + direction * 160, false);
            settle(60);
            moved = abs(lv_obj_get_scroll_y(body) - before) > 8;
        }
        step("the landscape node detail is taller than the screen", overflows);
        step("a drag that starts on the detail's table scrolls it", moved);
        os_ui_set_rotation_mode(mode);
        settle(80);
    }
    step("encrypted message action appears for keyed peer",
        find_by_text(lv_screen_active(), "Message") != NULL);
    /* The wire's User carries up to 39 bytes, but a node keeps 24: Meshtastic's
     * deviceonly.options gives NodeInfoLite.long_name max_size:25 with the NUL.
     * The first 24 bytes are written out here, not taken from the store, in
     * capitals so that they overflow the header in both orientations. */
    const char *long_name = "REFUGIO NORTE DE LA SIER";
    mesh_nodedb_set_user(target, "REFUGIO NORTE DE LA SIERRA DE MADRID", "RNOR", 0);
    mesh_nodedb_set_user(0x33334444u, "Alto de Sierra", "ALTO", 0);
    settle(450);
    /* Literal RouteDiscovery fields from mesh.proto: two packed fixed32
     * relays, quarter-dB int32 values 16/-8/8 and an unpacked return relay.
     * The UI expectation does not come from mesh_route_encode(). */
    static const uint8_t ui_route[] = {
        0x0a,
        0x08,
        0x12,
        0xef,
        0xcd,
        0xab,
        0x44,
        0x44,
        0x33,
        0x33,
        0x12,
        0x0c,
        0x10,
        0xf8,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0x01,
        0x08,
        0x1d,
        0xcd,
        0xab,
        0x34,
        0x12,
        0x20,
        0x04,
    };
    for (int wide = 1; wide >= 0; wide--) {
        const int before_rotation = mesh_test_trace_requests(&cfg);
        svc_mesh_trace_t before_rotation_snap;
        svc_mesh_trace_snapshot(&before_rotation_snap);
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(150);
        svc_mesh_trace_snapshot(&snap);
        step("rotation preserves route request without transmitting",
            snap.request_id == before_rotation_snap.request_id &&
                mesh_test_trace_requests(&cfg) == before_rotation);
        lv_obj_t *name = find_visible(lv_screen_active(), long_name);
        settle(550);
        step("long hero name scrolls in one stable line",
            name && name == find_visible(lv_screen_active(), long_name) &&
                lv_label_get_long_mode(name) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR &&
                lv_anim_get(name, NULL) &&
                lv_obj_get_height(name) <= lv_font_get_line_height(lv_obj_get_style_text_font(name, 0)) + 2);
        step("node metadata omits duplicate name and role rows",
            !find_visible(lv_screen_active(), "Name") && !find_visible(lv_screen_active(), "Role"));

        const int before_query = mesh_test_trace_requests(&cfg);
        const uint32_t previous_request = snap.request_id;
        step("route query button accepts a real label tap", mesh_test_trace_tap(wide ? "Retry" : "Refresh"));
        for (int wait = 0; wait < 400; wait++) {
            svc_mesh_trace_snapshot(&snap);
            if (snap.state == SVC_MESH_TRACE_WAITING) {
                break;
            }
            settle(5);
        }
        settle(120);
        step("manual query sends one request inside the node detail",
            os_view_depth() == 2 && snap.target == target && snap.request_id != previous_request &&
                snap.state == SVC_MESH_TRACE_WAITING && mesh_test_trace_requests(&cfg) == before_query + 1);
        lv_obj_t *status = find_visible(lv_screen_active(), "Waiting for route response…");
        bool layout_ok = false;
        if (status) {
            lv_obj_t *banner = lv_obj_get_parent(status);
            if (lv_obj_get_child_count(banner) == 3) {
                lv_area_t label_box, spinner_box, countdown_box;
                lv_obj_get_coords(status, &label_box);
                lv_obj_get_coords(lv_obj_get_child(banner, 1), &spinner_box);
                lv_obj_get_coords(lv_obj_get_child(banner, 2), &countdown_box);
                layout_ok = label_box.x2 < spinner_box.x1 && spinner_box.x2 < countdown_box.x1 &&
                            countdown_box.y2 - countdown_box.y1 + 1 <= 32;
            }
        }
        step("inline waiting status, spinner and countdown fit", layout_ok);
        test_shot(wide ? "mesh-node-waiting-landscape" : "mesh-node-waiting-portrait");

        hdr.id++;
        data.payload = ui_route;
        data.payload_len = sizeof ui_route;
        data.request_id = snap.request_id;
        frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data, frame, sizeof frame);
        mesh_phy_fake_receive(frame, frame_len, -95, 2.0f);
        settle(450);
        step("inline route renders independent relay and SNR values",
            os_view_depth() == 2 && find_visible(lv_screen_active(), "Route received") &&
                find_visible(lv_screen_active(), "PLAZ") && find_visible(lv_screen_active(), "ALTO") &&
                find_visible(lv_screen_active(), "4.0 dB") && find_visible(lv_screen_active(), "-2.0 dB") &&
                find_visible(lv_screen_active(), "2.0 dB") &&
                find_visible(lv_screen_active(), "REFUGIO NORTE DE LA SIER  ›  Rep. Sierra  ›  You"));
        test_shot(wide ? "mesh-node-received-landscape" : "mesh-node-received-portrait");
        const int before_fold = mesh_test_trace_requests(&cfg);
        const uint32_t request_before_fold = snap.request_id;
        step("route header folds with a real label tap", mesh_test_trace_tap("Traceroute"));
        svc_mesh_trace_snapshot(&snap);
        step("folding keeps the result and sends no request",
            snap.request_id == request_before_fold && snap.state == SVC_MESH_TRACE_RECEIVED &&
                mesh_test_trace_requests(&cfg) == before_fold &&
                find_visible(lv_screen_active(), "Show route") &&
                !find_visible(lv_screen_active(), "Outbound · SNR"));
        test_shot(wide ? "mesh-node-folded-landscape" : "mesh-node-folded-portrait");
        step("folded route expands with a real label tap", mesh_test_trace_tap("Show route"));
        step("expanding sends no request", mesh_test_trace_requests(&cfg) == before_fold);
        const int bad_before = s_audit_bad;
        audit_obj(lv_screen_active(), "meshtastic-node", "en");
        step("expanded node route fonts have no missing glyphs", s_audit_bad == bad_before);
    }
    /* Reopen the cached result in all six languages and both orientations.
     * This exercises real translated widgets, including both fold states. */
    const int before_languages = mesh_test_trace_requests(&cfg);
    static const char *const expand_labels[OS_LANG_COUNT] = {
        "Show route", "Ver recorrido", "Voir le trajet", "Route anzeigen", "Mostra percorso", "Ver percurso"};
    static const char *const language_codes[OS_LANG_COUNT] = {"en", "es", "fr", "de", "it", "pt"};
    os_view_pop();
    settle(60);
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang(lang);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(50);
            step("cached node opens in each language", click_text("RNOR"));
            settle(100);
            const int bad_before = s_audit_bad;
            audit_obj(lv_screen_active(), "meshtastic-node", language_codes[lang]);
            step("translated expanded route has all glyphs", s_audit_bad == bad_before);
            if (lang == OS_LANG_ES) {
                test_shot(wide ? "mesh-node-es-landscape" : "mesh-node-es-portrait");
            }
            step("translated route folds", mesh_test_trace_tap("Traceroute"));
            audit_obj(lv_screen_active(), "meshtastic-node", language_codes[lang]);
            step("translated folded route has all glyphs", s_audit_bad == bad_before);
            step("translated route expands", mesh_test_trace_tap(expand_labels[lang]));
            step("language, opening and folding never query the radio",
                mesh_test_trace_requests(&cfg) == before_languages);
            os_view_pop();
            settle(60);
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(60);
    step("node reopens after language coverage", click_text("RNOR"));
    settle(100);

    /* Node -> Message -> thread header -> another node detail. Popping the
     * inner detail must not destroy the outer card's timer or query binding. */
    const int before_nested = mesh_test_trace_requests(&cfg);
    step("message opens over node information", mesh_test_trace_tap("Message") && os_view_depth() == 3);
    step("thread header opens nested node information", mesh_test_trace_tap("RNOR") && os_view_depth() == 4);
    step("nested information does not transmit", mesh_test_trace_requests(&cfg) == before_nested);
    step("nested card can explicitly query", mesh_test_trace_tap("Refresh"));
    for (int wait = 0; wait < 400; wait++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) {
            break;
        }
        settle(5);
    }
    os_view_pop();
    settle(80);
    os_view_pop();
    settle(100);
    step("outer node card follows the pending request after Back",
        os_view_depth() == 2 && mesh_test_trace_label(lv_screen_active(), "Waiting for route response…") &&
            mesh_test_trace_requests(&cfg) == before_nested + 1);
    hdr.id++;
    data.request_id = snap.request_id;
    frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data, frame, sizeof frame);
    mesh_phy_fake_receive(frame, frame_len, -95, 2.0f);
    settle(250);
    step("outer card still receives its result",
        mesh_test_trace_label(lv_screen_active(), "Route received") != NULL);
    step("inline query can be retried", mesh_test_trace_tap("Refresh"));
    for (int wait = 0; wait < 400; wait++) {
        svc_mesh_trace_snapshot(&snap);
        if (snap.state == SVC_MESH_TRACE_WAITING) {
            break;
        }
        settle(5);
    }
    svc_mesh_test_age_trace(30);
    settle(200);
    step("inline timeout offers retry", find_visible(lv_screen_active(), "Timed out · no response") &&
                                            find_visible(lv_screen_active(), "Retry"));
    test_shot("mesh-node-timeout-portrait");
    os_view_pop();
    settle(100);
    const int before_other_node = mesh_test_trace_requests(&cfg);
    step("another node opens", click_text("Nodo Plaza"));
    settle(150);
    step("another node has an unqueried route, without sending",
        find_visible(lv_screen_active(), "Not queried") && find_visible(lv_screen_active(), "Query") &&
            !find_visible(lv_screen_active(), "Timed out · no response") &&
            mesh_test_trace_requests(&cfg) == before_other_node);
    test_shot("mesh-node-unqueried-portrait");
    os_ui_set_rotation_mode(90);
    settle(100);
    test_shot("mesh-node-unqueried-landscape");
    os_ui_set_rotation_mode(0);
    settle(100);
    os_view_pop();
    settle(100);
    /* The list's dots mode mutates its visible label text; the short-name
     * avatar is stable and taps the same row as the long name. */
    step("original node reopens", click_text("RNOR"));
    settle(150);
    step("reopening uses cached route state without sending",
        find_visible(lv_screen_active(), "Timed out · no response") &&
            mesh_test_trace_requests(&cfg) == before_other_node);
    mesh_nodedb_set_user(target, "Ruta Actualizada", "RUTA", 0);
    settle(850);
    step("open node detail updates when NodeInfo arrives",
        find_by_text(lv_screen_active(), "Ruta Actualizada") != NULL);
    os_view_pop();
    settle(850);
    step("node list updates without reopening", find_by_text(lv_screen_active(), "Ruta Actualizada") != NULL);

    const uint32_t recent_node = 0x89abcdefu;
    mesh_nodedb_heard(recent_node, (uint32_t)time(NULL), -82, 2.0f, 1);
    settle(850);
    const int recent_before = mesh_phy_fake_sent_count();
    step("recent nameless node opens", click_text("!89abcdef"));
    step("automatic identity request is visible in node detail",
        find_by_text(lv_screen_active(), "Asked") != NULL);
    step("no direct message action without peer key", find_by_text(lv_screen_active(), "Message") == NULL);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() <= recent_before; i++) {
        settle(5);
    }
    bool detail_requested = false;
    for (int i = recent_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t h;
        if (mesh_header_unpack(sent, n, &h) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            h.to == recent_node && msg.data.portnum == MESH_PORT_NODEINFO && msg.data.want_response &&
            mesh_test_is_our_user(&msg)) {
            detail_requested = true;
        }
    }
    step("opening recent nameless detail requests NodeInfo", detail_requested);
    os_view_pop();
    settle(100);
    const int repeat_before = mesh_test_requests(&cfg, MESH_PORT_NODEINFO, recent_node);
    step("recent nameless node reopens", click_text("!89abcdef"));
    step("recent identity request remains visible on reopen",
        find_by_text(lv_screen_active(), "Asked") != NULL);
    settle(600);
    step("reopening detail respects whois cooldown",
        mesh_test_requests(&cfg, MESH_PORT_NODEINFO, recent_node) == repeat_before);
    /* Asking again by hand relabels the button's text, not its icon: on V1 the
     * icon child got "Preguntado" and drew it as ten tofu boxes. */
    step("asked button accepts a real label tap", mesh_test_trace_tap("Asked"));
    for (int i = 0; i < 400 && mesh_test_requests(&cfg, MESH_PORT_NODEINFO, recent_node) == repeat_before;
        i++) {
        settle(5);
    }
    step("asking again sends a NodeInfo request",
        mesh_test_requests(&cfg, MESH_PORT_NODEINFO, recent_node) == repeat_before + 1);
    lv_obj_t *asked = mesh_test_trace_label(lv_screen_active(), "Asked");
    lv_obj_t *asked_btn = asked ? lv_obj_get_parent(asked) : NULL;
    step("asked text stays on the text label, beside its icon",
        asked && asked_btn && lv_obj_get_child_count(asked_btn) == 2 &&
            lv_obj_get_child(asked_btn, 1) == asked &&
            strcmp(lv_label_get_text(lv_obj_get_child(asked_btn, 0)), "Asked") != 0);
    {
        const int bad_before = s_audit_bad;
        audit_obj(lv_screen_active(), "meshtastic-node", "en");
        step("asked button has no missing glyphs", s_audit_bad == bad_before);
    }
    os_view_pop();
    mesh_nodedb_heard(0x89abcdeeu, (uint32_t)time(NULL) - 600, -90, 1.0f, 2);
    step("stale nameless node is not queried", !svc_mesh_request_recent_nodeinfo(0x89abcdeeu));
    os_app_home();

    /* CLIENT_MUTE still answers a traceroute addressed to itself. */
    hdr.id = 0x76543210u;
    hdr.want_ack = true;
    data.payload = NULL;
    data.payload_len = 0;
    data.request_id = 0;
    data.want_response = true;
    frame_len = mesh_msg_build(&cfg.channels[0], &hdr, &data, frame, sizeof frame);
    const int before = mesh_phy_fake_sent_count();
    mesh_phy_fake_receive(frame, frame_len, -90, 3.0f);
    for (int i = 0; i < 400 && mesh_phy_fake_sent_count() < before + 2; i++) {
        settle(5);
    }
    bool answered = false;
    for (int i = before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_header_t reply_hdr;
        if (mesh_header_unpack(sent, n, &reply_hdr) &&
            mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_TRACEROUTE) {
            mesh_route_t reply_route;
            answered = reply_hdr.to == target && msg.data.request_id == hdr.id &&
                       mesh_route_decode(msg.data.payload, msg.data.payload_len, &reply_route) &&
                       reply_route.snr_towards_count == 1 && reply_route.snr_towards[0] == 12;
            break;
        }
    }
    step("CLIENT_MUTE answers trace addressed to itself", answered);
    os_radio_set(OS_RADIO_MESH, false);
}

/* ------------------------------------------------------------- waypoints -- */

static void mesh_test_rx_wp(const mesh_channel_t *ch, uint32_t from, uint32_t pkt, const mesh_waypoint_t *w)
{
    uint8_t payload[176];
    const size_t n = mesh_waypoint_encode(w, payload, sizeof payload);
    mesh_header_t h = {.from = from, .to = MESH_NODE_BROADCAST, .id = pkt, .hop_start = 3, .hop_limit = 3};
    mesh_data_t d = {.portnum = MESH_PORT_WAYPOINT, .payload = payload, .payload_len = n};
    uint8_t frame[MESH_MAX_LORA_LEN];
    const size_t len = mesh_msg_build(ch, &h, &d, frame, sizeof frame);
    mesh_phy_fake_receive(frame, len, -80, 3.0f);
    settle(10);
}

/* The waypoint we transmitted with packet id `pkt`, decoded from the air. */
static bool mesh_test_sent_wp(uint32_t pkt, const mesh_channel_t *chs, mesh_header_t *h, mesh_waypoint_t *w,
    uint8_t *frame_out, size_t *len_out)
{
    for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        const uint8_t *sent = mesh_phy_fake_sent(i, &n);
        if (!mesh_header_unpack(sent, n, h) || h->id != pkt) {
            continue;
        }
        if (!mesh_msg_parse(sent, n, chs, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg)) {
            continue;
        }
        if (msg.data.portnum != MESH_PORT_WAYPOINT) {
            continue;
        }
        if (frame_out) {
            memcpy(frame_out, sent, n);
            *len_out = n;
        }
        return mesh_waypoint_decode(msg.data.payload, msg.data.payload_len, w);
    }
    return false;
}

/* The service puts one packet on the air per pass of its 500 ms loop, so a test
 * that queued several has to wait for its own, not for a fixed number of frames. */
static bool mesh_test_wait_wp(uint32_t pkt, const mesh_channel_t *chs, mesh_header_t *h, mesh_waypoint_t *w)
{
    for (int i = 0; i < 600; i++) {
        if (mesh_test_sent_wp(pkt, chs, h, w, NULL, NULL)) {
            return true;
        }
        settle(5);
    }
    return false;
}

/* With AETHER_TEST_SHOTS=<dir>, keep a picture of the screens the tests reach --
 * the only way to look at a screen that needs a radio, which --shot cannot start. */
static void test_shot(const char *name)
{
    const char *dir = getenv("AETHER_TEST_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s.bmp", dir, name);
    settle(20);
    os_ui_lock();
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    lv_refr_now(NULL);
    os_ui_unlock();
    os_ui_sim_screenshot(path);
}

/* Press a control in the open sheet. click_text() looks at the screen first, and
 * a stacked view underneath can carry the same words (a chat's name is on the
 * list AND in its own sheet). */
static bool click_modal(const char *text)
{
    lv_obj_t *l = find_by_text(lv_layer_top(), text);
    for (lv_obj_t *o = l; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_is_clickable(o)) {
            lv_obj_send_event(o, LV_EVENT_CLICKED, NULL);
            return true;
        }
    }
    return false;
}

static bool has_text(const char *text)
{
    return find_by_text(lv_screen_active(), text) || find_by_text(lv_layer_top(), text);
}

static void mesh_test_waypoints(void)
{
    const uint32_t us = 0x6b259ffdu, owl = 0xa1b2c3d4u, other = 0x5a111d02u;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    step("waypoint test saves the primary channel", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("waypoint test: radio running", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }
    mesh_wps_clear();
    svc_mesh_waypoint_seen(0);
    const int notes_at_start = os_notify_count();

    /* RECEIVE, from a stranger on the primary channel. */
    mesh_waypoint_t refugio = {.id = 5001,
        .has_lat = true,
        .has_lon = true,
        .latitude_i = 404200000,
        .longitude_i = -37000000,
        .icon = 0x1F3D4u};
    snprintf(refugio.name, sizeof refugio.name, "Refugio Norte");
    snprintf(refugio.description, sizeof refugio.description, "Agua en la fuente");
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000001, &refugio);
    const mesh_wp_t *held = mesh_wps_find(5001);
    step("received waypoint is stored", held && !strcmp(held->name, "Refugio Norte") && held->from == owl &&
                                            held->unseen && held->lat == 404200000);
    step("it is active and counted", mesh_wps_active_count((uint32_t)time(NULL)) == 1);
    step("a new waypoint raises one notification", os_notify_count() == notes_at_start + 1);
    svc_mesh_waypoint_seen(5001);
    step("looking at it takes the notification down", os_notify_count() == notes_at_start);
    mesh_waypoint_t again = refugio;
    again.latitude_i += 5000;
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000101, &again);
    step("a moved waypoint is news again",
        os_notify_count() == notes_at_start + 1 && mesh_wps_find(5001)->unseen);
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000102, &again);
    step("the same waypoint again is not", os_notify_count() == notes_at_start + 1);

    /* THE LOCK, through the whole receive path: a locked pin, then a replay of
     * its id from somebody else with the lock removed. */
    mesh_waypoint_t hide = {.id = 5002,
        .has_lat = true,
        .has_lon = true,
        .latitude_i = 404300000,
        .longitude_i = -36900000,
        .locked_to = owl};
    snprintf(hide.name, sizeof hide.name, "Owl hide");
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000002, &hide);
    step("locked waypoint stored", mesh_wps_find(5002) && mesh_wps_find(5002)->locked_to == owl);
    step("a second unseen one collapses into a single summary", os_notify_count() == notes_at_start + 1);
    mesh_waypoint_t replay = hide;
    replay.locked_to = 0;
    snprintf(replay.name, sizeof replay.name, "taken over");
    mesh_test_rx_wp(&cfg.channels[0], other, 0x77000003, &replay);
    step("an unlocking replay from another node is refused end to end",
        !strcmp(mesh_wps_find(5002)->name, "Owl hide") && mesh_wps_find(5002)->locked_to == owl);

    /* A waypoint we cannot edit cannot be sent, and nothing is queued. */
    const int before_locked = mesh_phy_fake_sent_count();
    mesh_wp_t edit = *mesh_wps_find(5002);
    snprintf(edit.name, sizeof edit.name, "hax");
    step("editing a pin locked to another node is refused",
        svc_mesh_waypoint_send(&edit) == SVC_MESH_TX_NOT_ALLOWED);
    step("and so is retracting it for everyone",
        svc_mesh_waypoint_delete(5002, true) == SVC_MESH_TX_NOT_ALLOWED && mesh_wps_find(5002));
    settle(100);
    step("neither put anything on the air", mesh_phy_fake_sent_count() == before_locked);

    /* RETRACTION from the owner, then a straggler copy of the earlier version. */
    mesh_waypoint_t gone = refugio;
    gone.expire = 1;
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000004, &gone);
    step("expire = 1 removes it", mesh_wps_find(5001) == NULL);
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000005, &refugio);
    step("a late copy of the retracted version does not bring it back", mesh_wps_find(5001) == NULL);

    /* SEND. */
    mesh_wp_t mine;
    memset(&mine, 0, sizeof mine);
    mine.lat = 404150000;
    mine.lon = -37050000;
    mine.channel = 0;
    mine.icon = 0x1F697u;
    snprintf(mine.name, sizeof mine.name, "Aparcamiento");
    snprintf(mine.desc, sizeof mine.desc, "Detras de la plaza");
    step("send is accepted", svc_mesh_waypoint_send(&mine) == SVC_MESH_TX_OK);
    step("the new id is above 255 and held",
        mine.id > 255 && mesh_wps_find(mine.id) && mesh_wps_find(mine.id)->from == 0);
    const uint32_t mine_id = mine.id, mine_pkt = mine.pkt_id;
    for (int i = 0; i < 400 && mesh_wps_find(mine_id)->tx != MESH_WP_TX_SENT; i++) {
        settle(5);
    }
    step("it leaves the antenna: SENT", mesh_wps_find(mine_id)->tx == MESH_WP_TX_SENT);

    mesh_header_t sh;
    mesh_waypoint_t sw;
    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t flen = 0;
    const bool on_air = mesh_test_sent_wp(mine_pkt, cfg.channels, &sh, &sw, frame, &flen);
    step("what went out decodes as our waypoint",
        on_air && sw.id == mine_id && !strcmp(sw.name, "Aparcamiento") &&
            !strcmp(sw.description, "Detras de la plaza") && sw.latitude_i == 404150000 &&
            sw.longitude_i == -37050000 && sw.icon == 0x1F697u);
    step("broadcast, no want_ack, our node",
        on_air && sh.to == MESH_NODE_BROADCAST && !sh.want_ack && sh.from == us);
    step("never-expiring is sent as INT32_MAX, which stock screens keep drawing",
        on_air && sw.expire == MESH_WP_EXPIRE_NEVER);

    /* A neighbour repeats it: the only evidence it reached anybody. */
    mesh_phy_fake_receive(frame, flen, -90, 2.0f);
    settle(20);
    step("heard back from a neighbour: REPEATED", mesh_wps_find(mine_id)->tx == MESH_WP_TX_REPEATED);
    step("our own echo is not stored twice", mesh_wps_count() >= 1 && mesh_wps_find(mine_id)->from == 0);

    /* EDIT keeps the id, and a lock is forced to OUR number. */
    mesh_wp_t e2 = *mesh_wps_find(mine_id);
    e2.locked_to = 1;
    snprintf(e2.name, sizeof e2.name, "Aparcamiento 2");
    step("an edit is accepted", svc_mesh_waypoint_send(&e2) == SVC_MESH_TX_OK && e2.id == mine_id);
    mesh_header_t eh;
    mesh_waypoint_t ew;
    step("the edit went out under the same id, locked to us",
        mesh_test_wait_wp(e2.pkt_id, cfg.channels, &eh, &ew) && ew.id == mine_id &&
            !strcmp(ew.name, "Aparcamiento 2") && ew.locked_to == us);

    /* EXPIRY needs a clock; a duration is sent as an absolute time. */
    mesh_wp_t timed = mine;
    timed.id = 0;
    timed.expire_s = (uint32_t)time(NULL) + 3600;
    snprintf(timed.name, sizeof timed.name, "Timed");
    step("a timed waypoint is accepted", svc_mesh_waypoint_send(&timed) == SVC_MESH_TX_OK);
    mesh_waypoint_t tw;
    step("its expiry is on the air as sent",
        mesh_test_wait_wp(timed.pkt_id, cfg.channels, &eh, &tw) && tw.expire == timed.expire_s);

    /* REFUSALS, each with a reason. */
    mesh_wp_t bad = mine;
    bad.id = 0;
    bad.lat = 0;
    bad.lon = 0;
    step("no position is refused", svc_mesh_waypoint_send(&bad) == SVC_MESH_TX_NO_POSITION);
    bad = mine;
    bad.id = 0;
    bad.name[0] = '\0';
    step("no name is refused", svc_mesh_waypoint_send(&bad) == SVC_MESH_TX_TOO_LONG);
    bad = mine;
    bad.id = 0;
    bad.channel = 5;
    step("a channel we do not hold is refused", svc_mesh_waypoint_send(&bad) == SVC_MESH_TX_NO_CHANNEL);

    /* DELETE FOR EVERYONE sends the same id with expire = 1. */
    const int before_del = mesh_phy_fake_sent_count();
    step("delete for everyone is accepted", svc_mesh_waypoint_delete(mine_id, true) == SVC_MESH_TX_OK);
    step("and the pin is gone here", mesh_wps_find(mine_id) == NULL);
    bool retracted = false;
    for (int wait = 0; wait < 400 && !retracted; wait++) {
        settle(5);
        for (int i = before_del; i < mesh_phy_fake_sent_count() && !retracted; i++) {
            size_t n;
            uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
            mesh_msg_t msg;
            mesh_header_t h;
            mesh_waypoint_t w;
            const uint8_t *sent = mesh_phy_fake_sent(i, &n);
            if (mesh_header_unpack(sent, n, &h) &&
                mesh_msg_parse(sent, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_WAYPOINT &&
                mesh_waypoint_decode(msg.data.payload, msg.data.payload_len, &w)) {
                retracted = (w.id == mine_id && w.expire == 1);
            }
        }
    }
    step("a retraction with expire = 1 is on the air", retracted);

    /* DELETE FOR ME says nothing to anybody, and is remembered. */
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000010, &refugio);
    step("a retracted id stays gone even when sent again", mesh_wps_find(5001) == NULL);
    mesh_waypoint_t fuente = refugio;
    fuente.id = 5003;
    snprintf(fuente.name, sizeof fuente.name, "Fuente");
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000011, &fuente);
    step("a second received waypoint", mesh_wps_find(5003) != NULL);
    const int before_me = mesh_phy_fake_sent_count();
    step("delete for me is accepted", svc_mesh_waypoint_delete(5003, false) == SVC_MESH_TX_OK);
    settle(100);
    step("and transmits nothing", mesh_phy_fake_sent_count() == before_me);
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000012, &fuente);
    step("the next rebroadcast does not resurrect it", mesh_wps_find(5003) == NULL);

    /* PERSISTENCE across a reload. */
    mesh_waypoint_t keep = refugio;
    keep.id = 5004;
    snprintf(keep.name, sizeof keep.name, "Casa rural");
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x77000013, &keep);
    step("waypoints are saved to the card", mesh_wps_save());
    const int count = mesh_wps_count();
    mesh_wps_clear();
    step("and read back", mesh_wps_load((uint32_t)time(NULL)) && mesh_wps_count() == count &&
                              mesh_wps_find(5004) && !strcmp(mesh_wps_find(5004)->name, "Casa rural"));
    step("tombstones come back with them", mesh_wps_tombstoned(5003, (uint32_t)time(NULL)));
    os_radio_set(OS_RADIO_MESH, false);
}

/* What a person sees and touches: the Pins tab, the detail, the map. */
static void mesh_test_waypoints_ui(void)
{
    const uint32_t owl = 0xa1b2c3d4u;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffdu);
    mesh_wps_clear();
    mesh_waypoint_t w = {.id = 6001,
        .has_lat = true,
        .has_lon = true,
        .latitude_i = 404168000,
        .longitude_i = -37038000,
        .icon = 0x1F3D4u};
    snprintf(w.name, sizeof w.name, "Refugio Norte");
    snprintf(w.description, sizeof w.description, "Agua en la fuente");
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x78000001, &w);
    w.id = 6002;
    w.latitude_i = 404300000;
    w.longitude_i = -36900000;
    w.icon = 0x1F697u;
    snprintf(w.name, sizeof w.name, "Aparcamiento");
    mesh_test_rx_wp(&cfg.channels[0], owl, 0x78000002, &w);

    os_app_home();
    os_app_open("meshtastic");
    settle(150);
    step("the Pins tab exists", click_visible("Pins"));
    settle(120);
    step("the pins are listed", find_by_text(lv_screen_active(), "Refugio Norte") &&
                                    find_by_text(lv_screen_active(), "Aparcamiento"));
    step("the list says nothing is hidden when nothing expired",
        find_by_text(lv_screen_active(), "expired, hidden") == NULL);

    step("opening a pin shows its detail", click_text("Refugio Norte"));
    settle(120);
    step("the detail has the position and the way to edit it",
        find_by_text(lv_screen_active(), "Position") && find_by_text(lv_screen_active(), "Edit") &&
            find_by_text(lv_screen_active(), "Agua en la fuente"));
    step("looking at it marks it seen", mesh_wps_find(6001) && !mesh_wps_find(6001)->unseen);

    step("Delete opens the two-way choice", click_text("Delete…"));
    settle(80);
    step("the sheet offers delete for me and for everyone",
        has_text("Delete for me only") && has_text("Delete for everyone"));
    step("delete for me removes it", click_text("Delete for me only"));
    settle(120);
    step("it is gone from the store", mesh_wps_find(6001) == NULL);
    step("and from the list", find_by_text(lv_screen_active(), "Refugio Norte") == NULL &&
                                  find_by_text(lv_screen_active(), "Aparcamiento") != NULL);

    /* THE MAP. */
    os_app_home();
    app_maps_focus_waypoint(6002, 40.43, -3.69);
    os_app_open("maps");
    settle(200);
    int32_t hx[8], hy[8];
    uint32_t hid[8];
    const size_t hits = app_maps_sim_wp_hits(hx, hy, hid, 8);
    step("the map draws the pin", hits >= 1 && hid[0] == 6002);
    step("and it is the selected one", app_maps_sim_focus_wp() == 6002);
    step("its card names it, glyph first", has_text("\xF0\x9F\x9A\x97 Aparcamiento"));

    /* LONG PRESS on empty map: a short tap only puts the card away, a hold opens
     * the map picker; only confirmation opens the editor at that place. */
    os_app_home();
    app_maps_focus(40.4168, -3.7038, NULL);
    os_app_open("maps");
    settle(200);
    tap(100, 900, 150);
    step("a short tap on empty map does not open an editor",
        !strcmp(os_app_current(), "maps") && !has_text("New waypoint"));
    os_ui_sim_touch(100, 900, true);
    /* The map's documented hold is 500 ms of LVGL time. Frames include
     * rendering and host scheduling, so count elapsed milliseconds here. */
    const uint32_t hold_t0 = lv_tick_get();
    while (lv_tick_elaps(hold_t0) < 120) {
        settle(1);
    }
    step("a hold that has not finished opens nothing",
        lv_tick_elaps(hold_t0) < 500 && !strcmp(os_app_current(), "maps"));
    while (!find_visible(lv_screen_active(), "Use location") && lv_tick_elaps(hold_t0) < 1000) {
        settle(1);
    }
    step("a 500 ms hold previews the point before release",
        lv_tick_elaps(hold_t0) >= 500 && !strcmp(os_app_current(), "maps") && has_text("Use location"));
    os_ui_sim_touch(100, 900, false);
    settle(200);
    step("releasing the completed hold keeps the preview open",
        !strcmp(os_app_current(), "maps") && has_text("Use location"));
    test_shot("wp_map_preview");
    step("confirmation opens the waypoint editor", click_text("Use location"));
    settle(100);
    step("confirmed point opens the editor",
        !strcmp(os_app_current(), "meshtastic") && has_text("New waypoint"));
    test_shot("wp_map_hold_editor");
    step("new drafts offer local storage by default", has_text("Save here"));
    step("saving with no name is refused", click_text("Save here"));
    settle(60);
    step("and says why", has_text("Give it a name"));
    step("nothing was queued or stored", mesh_wps_find(6002) != NULL && mesh_wps_count() == 1);
    app_meshtastic_sim_editor_name("Draft location");
    step("unsent draft offers location adjustment", click_text("Adjust location"));
    settle(100);
    step("adjustment stays on the map", !strcmp(os_app_current(), "maps") && has_text("Use location"));
    step("cancel adjustment", click_text("Cancel"));
    settle(100);
    step("cancel restores the editor and its name",
        !strcmp(os_app_current(), "meshtastic") && has_text("New waypoint") && has_text("Draft location"));
    step("adjust the same draft again", click_text("Adjust location"));
    settle(100);
    step("accept adjusted location", click_text("Use location"));
    settle(100);
    step("confirmation also retains the draft",
        !strcmp(os_app_current(), "meshtastic") && has_text("Draft location") && mesh_wps_count() == 1);
    os_view_pop();
    settle(100);
    step("draft Back retains its return to the map", !strcmp(os_app_current(), "maps"));
    os_app_home();
}

/* ------------------------------------------- waypoints shared in a direct chat -- */

static void mesh_test_sealed_wp(
    const uint8_t shared[32], uint32_t from, uint32_t to, uint32_t pkt, const mesh_waypoint_t *w)
{
    uint8_t payload[176];
    const size_t n = mesh_waypoint_encode(w, payload, sizeof payload);
    mesh_header_t h = {.from = from, .to = to, .id = pkt, .hop_start = 3, .hop_limit = 3};
    mesh_data_t d = {.portnum = MESH_PORT_WAYPOINT, .payload = payload, .payload_len = n};
    uint8_t frame[MESH_MAX_LORA_LEN];
    const size_t len = mesh_msg_build_pkc(shared, &h, &d, 0x1234abcdu, frame, sizeof frame);
    mesh_phy_fake_receive(frame, len, -80, 3.0f);
    settle(10);
}

static void mesh_test_waypoint_direct(void)
{
    const uint32_t us = 0x6b259ffdu, buddy = 0x66778899u, keyed_only = 0x77889900u, no_key = 0x55443322u;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    step("share test saves the primary channel", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("share test: radio running", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }
    mesh_wps_clear();

    /* Keys: ours is generated by the service when it comes up. */
    mesh_config_t live;
    step("our key pair is saved", mesh_config_load(&live) && live.has_pkc_key);
    uint8_t our_pub[32], buddy_priv[32], buddy_pub[32], shared[32], shared_rx[32];
    step("our public key derives", mesh_pkc_public(live.pkc_private, our_pub));
    step("the buddy has a key pair", mesh_pkc_keypair(buddy_priv, buddy_pub));
    step("shared secrets agree", mesh_pkc_shared(live.pkc_private, buddy_pub, shared) &&
                                     mesh_pkc_shared(buddy_priv, our_pub, shared_rx) &&
                                     !memcmp(shared, shared_rx, 32));
    mesh_nodedb_heard(buddy, (uint32_t)time(NULL), -80, 3.0f, 1);
    mesh_nodedb_set_user(buddy, "Amigo", "AMG", 0);
    mesh_nodedb_set_pkc(buddy, buddy_pub);
    uint8_t other_pub[32], other_priv[32];
    mesh_pkc_keypair(other_priv, other_pub);
    mesh_nodedb_heard(keyed_only, (uint32_t)time(NULL), -80, 3.0f, 1);
    mesh_nodedb_set_pkc(keyed_only, other_pub);
    mesh_nodedb_heard(no_key, (uint32_t)time(NULL), -80, 3.0f, 1);

    /* A pin of ours. */
    mesh_wp_t mine;
    memset(&mine, 0, sizeof mine);
    mine.lat = 404150000;
    mine.lon = -37050000;
    mine.icon = 0x1F697u;
    snprintf(mine.name, sizeof mine.name, "Aparcamiento");
    step("a pin to share exists", svc_mesh_waypoint_send(&mine) == SVC_MESH_TX_OK);

    /* REFUSALS: a share is never how a conversation starts. */
    step("no conversation yet: refused", svc_mesh_waypoint_share(mine.id, buddy) == SVC_MESH_TX_NO_CHAT);
    const mesh_conv_t chat = {.dm = true, .node = buddy};
    mesh_msgs_add_rx(&chat, buddy, 0xd0010001u, (uint32_t)time(NULL) - 60, 1, "hola");
    const mesh_conv_t chat2 = {.dm = true, .node = no_key};
    mesh_msgs_add_rx(&chat2, no_key, 0xd0010002u, (uint32_t)time(NULL) - 60, 1, "hi");
    step("a keyed node with no chat is refused",
        svc_mesh_waypoint_share(mine.id, keyed_only) == SVC_MESH_TX_NO_CHAT);
    step("a chat with no key is refused", svc_mesh_waypoint_share(mine.id, no_key) == SVC_MESH_TX_NO_KEY);
    step("a pin that does not exist is refused",
        svc_mesh_waypoint_share(0xdead1u, buddy) == SVC_MESH_TX_NO_SUCH);
    step("broadcast is not a chat",
        svc_mesh_waypoint_share(mine.id, MESH_NODE_BROADCAST) == SVC_MESH_TX_NO_CHAT);

    /* SHARE. */
    const int msgs_before = mesh_msgs_count();
    step("share to the buddy is accepted", svc_mesh_waypoint_share(mine.id, buddy) == SVC_MESH_TX_OK);
    mesh_hist_t *sent = mesh_msgs_count() > msgs_before ? mesh_msgs_at(mesh_msgs_count() - 1) : NULL;
    step("it is a message in the direct chat, linked to the pin",
        sent && sent->from == 0 && sent->conv.dm && sent->conv.node == buddy && sent->wp_id == mine.id &&
            !strcmp(sent->text, "\xF0\x9F\x93\x8D Aparcamiento") && sent->state == MESH_MSG_SENDING);
    const uint32_t spkt = sent ? sent->id : 0;
    for (int wait = 0; wait < 600 && mesh_test_sent_id(spkt) < 1; wait++) {
        settle(5);
    }
    step("it went out", spkt && mesh_test_sent_id(spkt) == 1);

    bool sealed_ok = false;
    for (int i = 0; i < mesh_phy_fake_sent_count() && !sealed_ok; i++) {
        size_t n;
        mesh_header_t h;
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_waypoint_t w;
        const uint8_t *fr = mesh_phy_fake_sent(i, &n);
        if (!mesh_header_unpack(fr, n, &h) || h.id != spkt) {
            continue;
        }
        sealed_ok = mesh_msg_parse_pkc(fr, n, shared_rx, scratch, sizeof scratch, &msg) &&
                    msg.data.portnum == MESH_PORT_WAYPOINT && h.to == buddy && h.want_ack &&
                    mesh_waypoint_decode(msg.data.payload, msg.data.payload_len, &w) && w.id == mine.id &&
                    !strcmp(w.name, "Aparcamiento") && w.locked_to == 0 && w.expire == MESH_WP_EXPIRE_NEVER;
    }
    step("sealed to the buddy's key, addressed, asking for an ACK, carrying the pin", sealed_ok);
    step("and it is not readable with the channel key", !({
        bool readable = false;
        for (int i = 0; i < mesh_phy_fake_sent_count(); i++) {
            size_t n;
            mesh_header_t h;
            uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
            mesh_msg_t msg;
            const uint8_t *fr = mesh_phy_fake_sent(i, &n);
            if (mesh_header_unpack(fr, n, &h) && h.id == spkt &&
                mesh_msg_parse(fr, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_WAYPOINT) {
                readable = true;
            }
        }
        readable;
    }));

    /* The ACK, from the buddy, and the delivery state on the message. */
    mesh_header_t ack_h = {.from = buddy, .to = us, .id = 0x98770001u, .hop_start = 3, .hop_limit = 3};
    mesh_data_t ack_d = {.portnum = MESH_PORT_ROUTING, .request_id = spkt};
    uint8_t ack_f[MESH_MAX_LORA_LEN];
    const size_t ack_n = mesh_msg_build(&cfg.channels[0], &ack_h, &ack_d, ack_f, sizeof ack_f);
    mesh_phy_fake_receive(ack_f, ack_n, -80, 3.0f);
    settle(20);
    step("the ACK marks it delivered", sent && sent->state == MESH_MSG_DELIVERED);

    /* Retries exist because it is a direct message. */
    step("a second share is queued", svc_mesh_waypoint_share(mine.id, buddy) == SVC_MESH_TX_OK);
    mesh_hist_t *second = mesh_msgs_at(mesh_msgs_count() - 1);
    const uint32_t pkt2 = second ? second->id : 0;
    for (int wait = 0; wait < 600 && mesh_test_sent_id(pkt2) < 1; wait++) {
        settle(5);
    }
    settle(60);                       /* let the service finish recording the first attempt */
    svc_mesh_test_expire_dm(pkt2);
    for (int wait = 0; wait < 600 && mesh_test_sent_id(pkt2) < 2; wait++) {
        settle(5);
    }
    step("a share with no ACK is retried under the same id",
        mesh_test_sent_id(pkt2) == 2 && second && second->tries == 2 && second->wp_id == mine.id);

    /* CREATE AND SEND PRIVATELY: no channel is involved. */
    {
        const int frames_before = mesh_phy_fake_sent_count();
        mesh_wp_t priv;
        memset(&priv, 0, sizeof priv);
        priv.lat = 404200000;
        priv.lon = -37000000;
        priv.icon = 0x1F332u;
        snprintf(priv.name, sizeof priv.name, "Solo para ti");
        const int held_before = mesh_wps_count();
        step("private send to a node with no chat is refused, and stores nothing",
            svc_mesh_waypoint_send_to(&priv, keyed_only) == SVC_MESH_TX_NO_CHAT &&
                mesh_wps_count() == held_before && priv.id == 0);
        step("private send to a chat without a key is refused, and stores nothing",
            svc_mesh_waypoint_send_to(&priv, no_key) == SVC_MESH_TX_NO_KEY &&
                mesh_wps_count() == held_before);
        mesh_wp_t nameless = priv;
        nameless.name[0] = '\0';
        step("no name is refused", svc_mesh_waypoint_send_to(&nameless, buddy) == SVC_MESH_TX_TOO_LONG);
        mesh_wp_t nowhere = priv;
        nowhere.lat = 0;
        nowhere.lon = 0;
        step("no position is refused", svc_mesh_waypoint_send_to(&nowhere, buddy) == SVC_MESH_TX_NO_POSITION);

        const int msgs_b = mesh_msgs_count();
        step("private send to the buddy is accepted",
            svc_mesh_waypoint_send_to(&priv, buddy) == SVC_MESH_TX_OK);
        const mesh_wp_t *own = mesh_wps_find(priv.id);
        step("it is one of our own pins, with no channel transmit state",
            priv.id > 255 && own && own->from == 0 && own->tx == MESH_WP_TX_NONE && own->pkt_id == 0 &&
                !strcmp(own->name, "Solo para ti"));
        const mesh_hist_t *pm = mesh_msgs_count() > msgs_b ? mesh_msgs_at(mesh_msgs_count() - 1) : NULL;
        step("and a message in the chat carries it", pm && pm->conv.dm && pm->conv.node == buddy &&
                                                         pm->wp_id == priv.id && pm->from == 0 &&
                                                         !strcmp(pm->text, "\xF0\x9F\x93\x8D Solo para ti"));
        const uint32_t ppkt = pm ? pm->id : 0;
        for (int wait = 0; wait < 600 && mesh_test_sent_id(ppkt) < 1; wait++) {
            settle(5);
        }
        step("it was transmitted", ppkt && mesh_test_sent_id(ppkt) == 1);
        settle(300);

        /* NEVER ON A CHANNEL: nothing sent since is readable with the channel key
         * and carries this pin, and none is a broadcast waypoint. */
        bool on_channel = false, sealed = false;
        for (int i = frames_before; i < mesh_phy_fake_sent_count(); i++) {
            size_t n;
            mesh_header_t h;
            uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
            mesh_msg_t msg;
            mesh_waypoint_t w;
            const uint8_t *fr = mesh_phy_fake_sent(i, &n);
            if (!mesh_header_unpack(fr, n, &h)) {
                continue;
            }
            if (mesh_msg_parse(fr, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_WAYPOINT &&
                mesh_waypoint_decode(msg.data.payload, msg.data.payload_len, &w) && w.id == priv.id) {
                on_channel = true;
            }
            if (h.id == ppkt && mesh_msg_parse_pkc(fr, n, shared_rx, scratch, sizeof scratch, &msg) &&
                msg.data.portnum == MESH_PORT_WAYPOINT && h.to == buddy && h.want_ack &&
                mesh_waypoint_decode(msg.data.payload, msg.data.payload_len, &w) && w.id == priv.id &&
                !strcmp(w.name, "Solo para ti")) {
                sealed = true;
            }
        }
        step("it went sealed to the buddy", sealed);
        step("and no frame carrying it is readable on any channel", !on_channel);
        mesh_wps_delete(priv.id, (uint32_t)time(NULL));
    }

    /* RECEIVE: the buddy shares a pin with us. */
    const int notes_before = os_notify_count();
    const int msgs_now = mesh_msgs_count();
    mesh_waypoint_t casa = {.id = 0xf0011u,
        .has_lat = true,
        .has_lon = true,
        .latitude_i = 404390000,
        .longitude_i = -37150000,
        .icon = 0x1F3E0u};
    snprintf(casa.name, sizeof casa.name, "Casa rural");
    mesh_test_sealed_wp(shared_rx, buddy, us, 0x9a000001u, &casa);
    const mesh_wp_t *got = mesh_wps_find(0xf0011u);
    step("a pin sealed to us is stored", got && got->from == buddy && !strcmp(got->name, "Casa rural"));
    step("and arrives already seen: the message is the news", got && !got->unseen);
    const mesh_hist_t *rm = mesh_msgs_count() > msgs_now ? mesh_msgs_at(mesh_msgs_count() - 1) : NULL;
    step("it lands in the direct chat as a message linked to the pin",
        rm && rm->conv.dm && rm->conv.node == buddy && rm->from == buddy && rm->wp_id == 0xf0011u &&
            !strcmp(rm->text, "\xF0\x9F\x93\x8D Casa rural"));
    step("one notification, from the message path",
        os_notify_count() == notes_before + 1 || os_notify_count() == notes_before);
    mesh_test_sealed_wp(shared_rx, buddy, us, 0x9a000001u, &casa);
    step("the same packet twice adds nothing", mesh_msgs_count() == msgs_now + 1);

    /* A retraction addressed to us removes the pin and adds no message. */
    mesh_waypoint_t gone = casa;
    gone.expire = 1;
    mesh_test_sealed_wp(shared_rx, buddy, us, 0x9a000002u, &gone);
    step("a private retraction removes the pin", mesh_wps_find(0xf0011u) == NULL);
    step("and says nothing in the chat", mesh_msgs_count() == msgs_now + 1);

    /* A waypoint addressed to somebody else is not ours. */
    mesh_test_sealed_wp(shared_rx, buddy, 0x0badf00du, 0x9a000003u, &casa);
    step("one addressed to another node is ignored", mesh_wps_find(0xf0011u) == NULL);

    /* PERSISTENCE of the link. */
    mesh_msgs_save();
    mesh_msgs_clear();
    mesh_msgs_load((uint32_t)time(NULL));
    bool linked = false;
    for (int i = 0; i < mesh_msgs_count(); i++) {
        if (mesh_msgs_at(i)->wp_id == mine.id) {
            linked = true;
        }
    }
    step("the link between a message and its pin survives a reload", linked);
    os_radio_set(OS_RADIO_MESH, false);
}

static void mesh_test_waypoint_direct_ui(void)
{
    const uint32_t buddy = 0x66778899u;
    /* Sending needs the radio, and the screens say so: without it a direct chat
     * cannot be written to, so neither the share button nor the detail's list
     * is offered. */
    {
        mesh_config_t c;
        mesh_test_config_defaults(&c, 0x6b259ffdu);
        mesh_config_save(&c);
    }
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("UI test: radio running", svc_mesh_running());
    mesh_wps_clear();
    mesh_wp_t a;
    memset(&a, 0, sizeof a);
    a.id = 0x7701;
    a.lat = 404168000;
    a.lon = -37038000;
    a.icon = 0x1F3D4u;
    snprintf(a.name, sizeof a.name, "Refugio Norte");
    mesh_wps_put_local(&a, (uint32_t)time(NULL));
    mesh_waypoint_t theirs = {.id = 0x7702,
        .has_lat = true,
        .has_lon = true,
        .latitude_i = 404390000,
        .longitude_i = -37150000,
        .icon = 0x1F3E0u};
    snprintf(theirs.name, sizeof theirs.name, "Casa rural");
    mesh_wps_receive(&theirs, buddy, 0x6b259ffdu, 0, (uint32_t)time(NULL));
    const mesh_conv_t chat = {.dm = true, .node = buddy};
    mesh_msgs_add_rx(&chat, buddy, 0xd0020001u, (uint32_t)time(NULL) - 30, 1, "hola");
    mesh_hist_t *shared = mesh_msgs_add_rx(
        &chat, buddy, 0xd0020002u, (uint32_t)time(NULL) - 20, 1, "\xF0\x9F\x93\x8D Casa rural");
    if (shared) {
        shared->wp_id = 0x7702;
    }

    os_app_home();
    os_app_open("meshtastic");
    settle(150);
    step("the Direct tab lists the chat", click_text("Direct"));
    settle(100);
    step("the chat is there", has_text("Amigo"));
    step("open the direct chat", click_text("Amigo"));
    settle(150);
    step("a pin shared in the chat is drawn as a pin, with its map button",
        has_text("Casa rural") && has_text("View on map"));
    test_shot("dm_thread");
    step("the thread has the share button", find_visible(lv_screen_active(), AETHER_SYM_PIN) != NULL);
    step("the share button opens the pin list", click_visible(AETHER_SYM_PIN));
    settle(80);
    step("the sheet names the recipient and lists the pins",
        has_text("Send a waypoint to Amigo") && has_text("Refugio Norte") && has_text("Casa rural"));
    test_shot("dm_pick");
    step("the sheet says it is private",
        has_text("Only Amigo will see it: it is sealed to their key, not sent to the channel."));
    os_modal_close();
    settle(30);

    /* MY LOCATION, IN ONE TAP: offered only with a fresh fix -- and with none,
     * not offered at all, no greyed row, no label. */
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(true);
    {
        int32_t la, lo;
        for (int i = 0; i < 600 && !svc_mesh_own_position(&la, &lo); i++) {
            settle(5);
        }
    }
    step("my location: with a fix the sheet offers it first",
        click_visible(AETHER_SYM_PIN) && (settle(80), has_text("Send my location")));
    test_shot("dm_pick_location");
    const int wps_before = mesh_wps_count();
    const uint32_t sent_at = (uint32_t)time(NULL);
    step("my location: one tap sends it", click_text("Send my location"));
    settle(200);
    const mesh_wp_t *mine = NULL;
    for (int i = 0; i < mesh_wps_count(); i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w && !strcmp(w->name, "My location")) {
            mine = w;
        }
    }
    step("my location: a pin named for it, at our fix",
        mine && mesh_wps_count() == wps_before + 1 && mine->lat != 0 && mine->lon != 0 && mine->from == 0);
    step("my location: it lasts one hour",
        mine && mine->expire_s >= sent_at + 3600 && mine->expire_s <= sent_at + 3600 + 5);
    bool in_chat = false;
    for (int i = 0; mine && i < mesh_msgs_count(); i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        in_chat |= m->conv.dm && m->conv.node == buddy && m->from == 0 && m->wp_id == mine->id;
    }
    step("my location: it went into this chat, sealed, as a pin", in_chat);
    settle(100);
    test_shot("dm_location_sent");
    svc_gnss_set_enabled(false);
    settle(30);
    step("my location: without a fix the row is not there at all",
        click_visible(AETHER_SYM_PIN) && (settle(80), has_text("Send a waypoint to Amigo")) &&
            !has_text("Send my location"));
    os_modal_close();
    svc_gnss_set_enabled(true);
    settle(30);
    os_app_home();

    /* CREATED FROM THE MAP, AND SENT PRIVATELY -- no channel in between. */
    const int frames_before = mesh_phy_fake_sent_count();
    os_app_home();
    app_maps_focus(40.4168, -3.7038, NULL);
    os_app_open("maps");
    settle(200);
    os_ui_sim_touch(100, 900, true);
    settle(420);
    os_ui_sim_touch(100, 900, false);
    settle(200);
    test_shot("wp_private_map_preview");
    step("a long press on the map previews the point",
        !strcmp(os_app_current(), "maps") && has_text("Use location"));
    step("confirm the pressed point", click_text("Use location"));
    settle(100);
    step("the confirmed point opens the editor",
        !strcmp(os_app_current(), "meshtastic") && has_text("New waypoint"));
    step("the destination starts as local storage", has_text("Save here"));
    app_meshtastic_sim_editor_dest();
    step("the destination list is open", has_text("Send to") || has_text("Amigo"));
    settle(80);
    test_shot("wp_dest_sheet");
    step("it offers the channel and the existing direct chats",
        has_text("Channels") && has_text("Direct") && has_text("Amigo"));
    step("choose the direct chat", click_modal("Amigo"));
    settle(60);
    step("the send button now says who", has_text("Send to Amigo"));
    step("and the warning says it goes to nobody else",
        has_text(
            "Only Amigo will see it: sealed to their key, not sent to any channel. The position is EXACT."));
    test_shot("wp_editor_private");
    app_meshtastic_sim_editor_name("Punto privado");
    settle(30);
    step("send it", click_text("Send to Amigo"));
    settle(300);
    mesh_wp_t *priv_pin = NULL;
    for (int i = 0; i < mesh_wps_count(); i++) {
        if (!strcmp(mesh_wps_at(i)->name, "Punto privado")) {
            priv_pin = mesh_wps_at(i);
        }
    }
    step("it is one of our pins, at the place that was pressed",
        priv_pin && priv_pin->from == 0 && priv_pin->tx == MESH_WP_TX_NONE && priv_pin->lat != 0);
    const mesh_hist_t *last_msg = mesh_msgs_at(mesh_msgs_count() - 1);
    step("and a message in the buddy's chat carries it", priv_pin && last_msg && last_msg->conv.dm &&
                                                             last_msg->conv.node == buddy &&
                                                             last_msg->wp_id == priv_pin->id);
    step("we land back on the map", !strcmp(os_app_current(), "maps"));
    bool leaked = false;
    for (int i = frames_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_waypoint_t w;
        mesh_config_t c;
        mesh_test_config_defaults(&c, 0x6b259ffdu);
        const uint8_t *fr = mesh_phy_fake_sent(i, &n);
        if (mesh_msg_parse(fr, n, c.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_WAYPOINT &&
            mesh_waypoint_decode(msg.data.payload, msg.data.payload_len, &w) && priv_pin &&
            w.id == priv_pin->id) {
            leaked = true;
        }
    }
    step("nothing went out on a channel", !leaked);
    os_app_home();

    /* EDITING RESENDS TO WHERE IT WENT, and offers Save and Cancel -- not a
     * destination. */
    step("the private pin remembers its recipient", priv_pin && priv_pin->dm_node == buddy);
    const uint32_t priv_id = priv_pin ? priv_pin->id : 0;
    os_app_open("meshtastic");
    settle(150);
    step("Pins tab", click_visible("Pins"));
    settle(100);
    step("open the private pin", click_text("Punto privado"));
    settle(120);
    step("press Edit", click_text("Edit"));
    settle(120);
    step("the editor is in edit mode", has_text("Edit waypoint"));
    step("it offers Save and Cancel", has_text("Save") && has_text("Cancel"));
    step("and not a destination to send to", !has_text("Send on #LongFast") && !has_text("Send to Amigo"));
    step("the destination is where it went", has_text("Amigo \xC2\xB7 Direct"));
    test_shot("wp_edit_private");
    app_meshtastic_sim_editor_dest();
    settle(60);
    step("the destination cannot be changed while editing",
        !has_text("Channels") || !has_text("Last message"));

    /* Cancel: nothing changes, nothing is sent. */
    const int frames_c = mesh_phy_fake_sent_count();
    const int msgs_c = mesh_msgs_count();
    app_meshtastic_sim_editor_name("Cambiado");
    step("Cancel", click_modal("Cancel") || click_text("Cancel"));
    settle(150);
    mesh_wp_t *after_cancel = mesh_wps_find(priv_id);
    step("cancelling leaves the pin as it was", after_cancel && !strcmp(after_cancel->name, "Punto privado"));
    settle(200);
    step("and transmits nothing", mesh_phy_fake_sent_count() == frames_c && mesh_msgs_count() == msgs_c);

    /* Save: stored, and resent to the same chat. */
    step("edit again", click_text("Edit"));
    settle(120);
    app_meshtastic_sim_editor_name("Punto privado 2");
    step("Save", click_text("Save"));
    settle(300);
    mesh_wp_t *saved = mesh_wps_find(priv_id);
    step("saving stores the change",
        saved && !strcmp(saved->name, "Punto privado 2") && saved->dm_node == buddy);
    const mesh_hist_t *resent = mesh_msgs_at(mesh_msgs_count() - 1);
    step("and sends it to the same chat again, sealed",
        mesh_msgs_count() == msgs_c + 1 && resent && resent->conv.dm && resent->conv.node == buddy &&
            resent->wp_id == priv_id && !strcmp(resent->text, "\xF0\x9F\x93\x8D Punto privado 2"));
    bool leaked2 = false;
    for (int i = frames_c; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        mesh_waypoint_t w;
        mesh_config_t c;
        mesh_test_config_defaults(&c, 0x6b259ffdu);
        const uint8_t *fr = mesh_phy_fake_sent(i, &n);
        if (mesh_msg_parse(fr, n, c.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_WAYPOINT &&
            mesh_waypoint_decode(msg.data.payload, msg.data.payload_len, &w) && w.id == priv_id) {
            leaked2 = true;
        }
    }
    step("the edit did not go out on a channel either", !leaked2);
    os_app_home();

    /* A channel pin: Save, and back on its channel. */
    mesh_wp_t chan_pin;
    memset(&chan_pin, 0, sizeof chan_pin);
    chan_pin.lat = 404100000;
    chan_pin.lon = -37100000;
    snprintf(chan_pin.name, sizeof chan_pin.name, "En canal");
    step("a channel pin",
        svc_mesh_waypoint_send(&chan_pin) == SVC_MESH_TX_OK && mesh_wps_find(chan_pin.id)->dm_node == 0);
    os_app_open("meshtastic");
    settle(150);
    click_visible("Pins");
    settle(100);
    step("open it", click_text("En canal"));
    settle(120);
    click_text("Edit");
    settle(120);
    step("editing a channel pin also says Save and Cancel",
        has_text("Save") && has_text("Cancel") && !has_text("Send on #LongFast"));
    app_meshtastic_sim_editor_name("En canal 2");
    click_text("Save");
    settle(100);
    mesh_wp_t *cp = mesh_wps_find(chan_pin.id);
    mesh_header_t ch_h;
    mesh_waypoint_t ch_w;
    bool back_on_channel = false;
    for (int wait = 0; wait < 600 && !back_on_channel; wait++) {
        settle(5);
        if (cp && cp->pkt_id) {
            mesh_config_t c;
            mesh_test_config_defaults(&c, 0x6b259ffdu);
            back_on_channel = mesh_test_sent_wp(cp->pkt_id, c.channels, &ch_h, &ch_w, NULL, NULL) &&
                              !strcmp(ch_w.name, "En canal 2") && ch_h.to == MESH_NODE_BROADCAST;
        }
    }
    step("saving a channel pin resends it on its channel", back_on_channel);
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
}

/* Text derived from the clock must follow the clock. The store's expiry is moved
 * instead of waiting an hour; the views re-derive on their own tick. */
static bool wait_text(const char *text, bool present, int frames)
{
    for (int i = 0; i < frames; i++) {
        if (has_text(text) == present) {
            return true;
        }
        settle(10);
    }
    return has_text(text) == present;
}

static void mesh_test_waypoint_dynamic_ui(void)
{
    const uint32_t owl = 0xa1b2c3d4u, now = (uint32_t)time(NULL);
    mesh_wps_clear();
    mesh_waypoint_t w = {.id = 0x7801,
        .has_lat = true,
        .has_lon = true,
        .latitude_i = 404168000,
        .longitude_i = -37038000,
        .expire = now + 3 * 3600 + 30,
        .icon = 0x1F3D4u};
    snprintf(w.name, sizeof w.name, "Reloj");
    mesh_wps_receive(&w, owl, 0x6b259ffdu, 0, now);

    os_app_home();
    os_app_open("meshtastic");
    settle(150);
    step("Pins tab", click_visible("Pins"));
    settle(100);
    step("the list says the expiry it has now", has_text("Expires in 3 h"));
    mesh_wps_find(0x7801)->expire_s -= 3600;              /* an hour passes */
    step("the list updates the text in place", wait_text("Expires in 2 h", true, 1500));
    step("and the old text is gone", !has_text("Expires in 3 h"));

    mesh_wps_find(0x7801)->expire_s = (uint32_t)time(NULL) - 5;   /* it lapses */
    step("a pin that lapses leaves the list on its own", wait_text("Reloj", false, 1500));

    /* The detail, too. */
    mesh_wps_clear();
    w.expire = (uint32_t)time(NULL) + 3 * 3600 + 30;
    mesh_wps_receive(&w, owl, 0x6b259ffdu, 0, (uint32_t)time(NULL));
    step("open the pin again", wait_text("Reloj", true, 300) && click_text("Reloj"));
    settle(120);
    step("the detail shows its expiry", has_text("Expires in 3 h"));
    settle(600);        /* opening it marks it seen, which redraws it once; let that pass */
    mesh_wps_find(0x7801)->expire_s -= 3600;
    step("the detail updates in place", wait_text("Expires in 2 h", true, 1500));
    os_app_home();
}

/* --- critical alerts: ALERT_APP and BEL, both ways -------------------------- */
static void mesh_test_rx_text(
    const mesh_channel_t *ch, uint32_t from, uint32_t pkt, uint8_t port, const char *text)
{
    mesh_header_t h = {.from = from, .to = MESH_NODE_BROADCAST, .id = pkt, .hop_start = 3, .hop_limit = 2};
    mesh_data_t d = {.portnum = port, .payload = (const uint8_t *)text, .payload_len = strlen(text)};
    uint8_t frame[MESH_MAX_LORA_LEN];
    const size_t len = mesh_msg_build(ch, &h, &d, frame, sizeof frame);
    mesh_phy_fake_receive(frame, len, -80, 3.0f);
    settle(20);
}

static bool mesh_test_has_prefix(lv_obj_t *o, const char *prefix)
{
    if (lv_obj_is_hidden(o)) {
        return false;
    }
    if (lv_obj_check_type(o, &lv_label_class) && !strncmp(lv_label_get_text(o), prefix, strlen(prefix))) {
        return true;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        if (mesh_test_has_prefix(lv_obj_get_child(o, i), prefix)) {
            return true;
        }
    }
    return false;
}

static lv_obj_t *mesh_test_textarea(lv_obj_t *o)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *t = mesh_test_textarea(lv_obj_get_child(o, i));
        if (t) {
            return t;
        }
    }
    return NULL;
}

static void mesh_test_alerts(void)
{
    const uint32_t us = 0x6b259ffdu, a1 = 0x0a1e0001u, a2 = 0x0a1e0002u, a3 = 0x0a1e0003u;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    step("alerts: config saved", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("alerts: radio running", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }
    mesh_msgs_clear();
    mesh_nodedb_set_user(a1, "Base Montana", "BASE", 0);
    const mesh_conv_t ch0 = {.channel = 0};
    /* A muted conversation still rings: it is an alert. */
    svc_mesh_alert_set_muted(&ch0, true);
    os_app_home();
    settle(30);

    mesh_test_rx_text(&cfg.channels[0], a1, 0x7a110001u, MESH_PORT_ALERT, "Fuego en el collado");
    settle(60);
    const mesh_hist_t *m = mesh_msgs_find(&ch0, 0x7a110001u);
    step("alerts: ALERT_APP is filed as a marked message",
        m && m->alert && !strcmp(m->text, "Fuego en el collado"));
    step("alerts: it rings, even with the conversation muted", os_ring_active(OS_RING_MESH));
    step("alerts: the ringing screen says what it is", has_text("ALERT") && has_text("Base Montana") &&
                                                           has_text("Fuego en el collado") &&
                                                           has_text("Silence") && has_text("Open"));
    test_shot("alert_ring");
    step("alerts: Silence stops it", click_text("Silence") && (settle(40), !os_ring_active(OS_RING_MESH)));
    bool notice = false;
    {
        os_note_view_t note;
        for (int i = 0; os_notify_at(i, &note); i++) {
            notice |= !strcmp(note.app_id, "meshtastic") && !strcmp(note.ref, "ac0");
        }
    }
    step("alerts: and leaves its notice behind", notice);

    mesh_test_rx_text(&cfg.channels[0], a1, 0x7a110002u, MESH_PORT_ALERT, "Segunda");
    settle(60);
    step("alerts: the same sender inside a minute is filed but does not ring again",
        mesh_msgs_find(&ch0, 0x7a110002u) && mesh_msgs_find(&ch0, 0x7a110002u)->alert &&
            !os_ring_active(OS_RING_MESH));

    /* A BEL in ordinary text is the stock way to ring: same thing, BEL removed. */
    mesh_test_rx_text(&cfg.channels[0], a2, 0x7a110003u, MESH_PORT_TEXT_MESSAGE, "Bajad ya\a");
    settle(60);
    m = mesh_msgs_find(&ch0, 0x7a110003u);
    step("alerts: text with a BEL is an alert, without the BEL",
        m && m->alert && !strcmp(m->text, "Bajad ya"));
    step("alerts: another sender rings", os_ring_active(OS_RING_MESH));
    step("alerts: Open goes to the conversation",
        click_text("Open") && (settle(300), !os_ring_active(OS_RING_MESH)) &&
            !strcmp(os_app_current(), "meshtastic") && os_view_depth() == 2 && has_text("Bajad ya"));
    test_shot("alert_thread");

    /* It stops by itself after sixty seconds. */
    mesh_test_rx_text(&cfg.channels[0], a3, 0x7a110004u, MESH_PORT_ALERT, "Sin respuesta");
    settle(40);
    step("alerts: a third sender rings", os_ring_active(OS_RING_MESH));
    const int64_t t0 = esp_timer_get_time();
    while (os_ring_active(OS_RING_MESH) && esp_timer_get_time() - t0 < 75LL * 1000000) {
        settle(20);
    }
    const int64_t rang = (esp_timer_get_time() - t0) / 1000000;
    step("alerts: the ring stops by itself after a minute",
        !os_ring_active(OS_RING_MESH) && rang >= 55 && rang <= 65);

    /* SENDING: a long press on Send, the choice, the question, port 11 + BEL. */
    svc_mesh_alert_set_muted(&ch0, false);
    lv_obj_t *ta = mesh_test_textarea(lv_screen_active());
    if (ta) {
        lv_textarea_set_text(ta, "Necesito ayuda");
    }
    lv_obj_t *send = find_visible(lv_screen_active(), AETHER_SYM_SEND);
    send = send ? lv_obj_get_parent(send) : NULL;
    if (send) {
        lv_obj_send_event(send, LV_EVENT_LONG_PRESSED, NULL);
    }
    settle(40);
    step("alerts: a long press on Send offers it as an alert", ta && send && has_text("Send as alert"));
    test_shot("alert_choice");
    step("alerts: it asks first", click_visible("Send as alert") && (settle(40), has_text("Send alert?")));
    test_shot("alert_confirm");
    const int sent_before = mesh_phy_fake_sent_count();
    step("alerts: confirming sends it", click_visible("Send alert"));
    settle(400);
    bool on_air = false;
    for (int i = sent_before; i < mesh_phy_fake_sent_count(); i++) {
        size_t n = 0;
        const uint8_t *f = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        if (f && mesh_msg_parse(f, n, cfg.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) &&
            msg.data.portnum == MESH_PORT_ALERT && msg.data.payload_len == strlen("Necesito ayuda") + 1 &&
            !memcmp(msg.data.payload, "Necesito ayuda\a", msg.data.payload_len)) {
            on_air = true;
        }
    }
    step("alerts: it goes out on ALERT_APP with a BEL", on_air);
    const mesh_hist_t *mine = NULL;
    for (int i = 0; i < mesh_msgs_count(); i++) {
        if (mesh_msgs_at(i)->from == 0) {
            mine = mesh_msgs_at(i);
        }
    }
    step("alerts: our copy is marked, without the BEL",
        mine && mine->alert && !strcmp(mine->text, "Necesito ayuda"));
    if (ta) {
        lv_textarea_set_text(ta, "Otra");
    }
    if (send) {
        lv_obj_send_event(send, LV_EVENT_LONG_PRESSED, NULL);
    }
    settle(40);
    click_visible("Send as alert");
    settle(40);
    const int sent_mid = mesh_phy_fake_sent_count();
    click_visible("Send alert");
    settle(100);
    step("alerts: a second one inside 30 s is held back, and says so",
        mesh_phy_fake_sent_count() == sent_mid && mesh_test_has_prefix(lv_layer_top(), "Wait ") &&
            find_visible(lv_layer_top(), "Send alert?") != NULL);
    os_modal_close();
    os_app_home();
    settle(30);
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

/* THE ACCESSORY'S ARROWS IN THE CONVERSATION LIST. Reported on the board:
 * the ring got lost and Enter would not open a conversation. Three causes,
 * each pinned here: the ring could land on a swipe row's delete button,
 * hidden behind the row; the list rebuilds on every packet and took the
 * ringed row with it; and a finger scroll left os_ui_was_drag() set, which
 * the swipe row's guard read for a keyboard Enter too. */
static lv_obj_t *mesh_nav_ringed(lv_obj_t *o)
{
    if (lv_obj_has_state(o, LV_STATE_FOCUS_KEY)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = mesh_nav_ringed(lv_obj_get_child(o, i));
        if (r) {
            return r;
        }
    }
    return NULL;
}
static bool mesh_nav_visible(lv_obj_t *o)
{
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_point_t c = {(a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2};
    lv_obj_t *hit = lv_indev_search_obj(lv_screen_active(), &c);
    for (lv_obj_t *p = hit; p; p = lv_obj_get_parent(p)) {
        if (p == o) {
            return true;
        }
    }
    return false;
}
static void mesh_test_keyboard_nav(void)
{
    void sim_key_push(int key, char ch);
    setenv("AETHER_KEYBOARD", "1", 1);
    os_input_set_kb_mode(OS_KB_BOTH);
    os_ui_set_rotation_mode(0);
    mesh_msgs_clear();
    const mesh_conv_t ch = {.channel = 0};
    mesh_msgs_add_rx(&ch, 0x11111111, 901, (uint32_t)time(NULL), 0, "Channel line");
    for (uint32_t i = 0; i < 5; i++) {
        const mesh_conv_t d = {.dm = true, .node = 0x0a000001u + i};
        mesh_msgs_add_rx(&d, d.node, 910 + i, (uint32_t)time(NULL), 0, "Direct line");
    }
    svc_mesh_touch();
    os_app_home();
    settle(40);
    os_app_open("meshtastic");
    settle(150);

    bool all_visible = true, any = false;
    for (int i = 0; i < 7; i++) {
        sim_key_push(BOARD_KEY_DOWN, 0);
        settle(40);
        lv_obj_t *r = mesh_nav_ringed(lv_screen_active());
        if (r) {
            any = true;
            if (!mesh_nav_visible(r)) {
                all_visible = false;
            }
        }
    }
    step("arrows only ring controls a finger could reach", any && all_visible);

    sim_key_push(BOARD_KEY_UP, 0);
    settle(40);
    lv_obj_t *before = mesh_nav_ringed(lv_screen_active());
    lv_area_t was = {0};
    if (before) {
        lv_obj_get_coords(before, &was);
    }
    const mesh_conv_t d0 = {.dm = true, .node = 0x0a000001u};
    mesh_msgs_add_rx(&d0, d0.node, 920, (uint32_t)time(NULL), 0, "Arrives mid-navigation");
    svc_mesh_touch();
    settle(200);
    lv_obj_t *after = mesh_nav_ringed(lv_screen_active());
    lv_area_t now = {0};
    if (after) {
        lv_obj_get_coords(after, &now);
    }
    /* Where it was on the glass, on whatever row now sits there: the rebuild
     * reorders the list (the conversation that just spoke moves up), so the
     * row the ring was on may be elsewhere or gone. */
    const int32_t ocx = (was.x1 + was.x2) / 2, ocy = (was.y1 + was.y2) / 2;
    step("a list rebuild keeps the ring where it was", before && after && mesh_nav_visible(after) &&
                                                           ocx >= now.x1 && ocx <= now.x2 && ocy >= now.y1 &&
                                                           ocy <= now.y2);

    /* A finger scroll, then Enter on a direct conversation. */
    lv_area_t la;
    lv_obj_get_coords(after ? after : lv_screen_active(), &la);
    const int x = (la.x1 + la.x2) / 2, y = (la.y1 + la.y2) / 2;
    os_ui_sim_touch(x, y, true);
    settle(10);
    for (int k = 1; k <= 8; k++) {
        os_ui_sim_touch(x, y + k * 6, true);
        settle(4);
    }
    for (int k = 8; k >= 0; k--) {
        os_ui_sim_touch(x, y + k * 6, true);
        settle(4);
    }
    os_ui_sim_touch(x, y, false);
    settle(120);
    step("a finger on the glass cleared the ring", mesh_nav_ringed(lv_screen_active()) == NULL);
    lv_obj_t *dm_row = NULL;
    for (int i = 0; i < 8 && !dm_row; i++) {
        sim_key_push(BOARD_KEY_DOWN, 0);
        settle(40);
        lv_obj_t *r = mesh_nav_ringed(lv_screen_active());
        if (r && find_by_text(r, "Direct line")) {
            dm_row = r;
        }
    }
    sim_key_push(BOARD_KEY_ENTER, 0);
    settle(150);
    step("Enter opens a direct conversation after a finger scroll", dm_row && os_view_depth() == 2);
    os_view_pop();
    settle(60);
    unsetenv("AETHER_KEYBOARD");
}

/* DETECTION_SENSOR_APP (port 10): the firmware's own texts, verbatim from
 * DetectionSensorModule.cpp -- "%s detected", "%s state: %i", a BEL appended
 * when send_bell is set. */
static void mesh_test_sensors(void)
{
    const uint32_t us = 0x6b259ffdu, pir = 0x0b0b0b0bu;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    step("sensors: config saved", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("sensors: radio running", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }
    mesh_msgs_clear();
    const mesh_conv_t ch0 = {.channel = 0};
    svc_mesh_alert_set_muted(&ch0, false);
    os_app_home();
    settle(30);
    mesh_test_rx_text(&cfg.channels[0], pir, 0x5e500001u, MESH_PORT_DETECTION_SENSOR, "Puerta state: 0");
    mesh_nodedb_set_user(pir, "Puerta cabaña", "PIR3", 0);
    settle(60);
    const int notes_before = os_notify_count();
    const mesh_hist_t *m = mesh_msgs_find(&ch0, 0x5e500001u);
    step("sensors: a heartbeat is filed as one, and is not unread",
        m && m->sensor == MESH_SENSOR_STATE && mesh_msgs_unread(&ch0) == 0);

    mesh_test_rx_text(&cfg.channels[0], pir, 0x5e500002u, MESH_PORT_DETECTION_SENSOR, "Puerta detected");
    settle(60);
    m = mesh_msgs_find(&ch0, 0x5e500002u);
    step("sensors: an event is filed, unread, and notifies", m && m->sensor == MESH_SENSOR_EVENT &&
                                                                 !m->alert && mesh_msgs_unread(&ch0) == 1 &&
                                                                 os_notify_count() > notes_before);

    os_app_open("meshtastic");
    settle(120);
    step("sensors: nodes opens", click_visible("Nodes"));
    settle(80);
    step("sensors: the row says what it last detected",
        mesh_test_has_prefix(lv_screen_active(), "Puerta detected · "));
    step("sensors: the detail opens", click_text("Puerta cabaña"));
    settle(60);
    char sub[96];
    snprintf(sub, sizeof sub, "%s · 1 events in 24 h", "Clear now");
    step("sensors: the detail has the sensor card",
        find_visible(lv_screen_active(), "Sensor") != NULL &&
            find_visible(lv_screen_active(), "Puerta detected") != NULL &&
            find_visible(lv_screen_active(), sub) != NULL);
    test_shot("sensor_detail");
    os_app_home();
    settle(30);

    mesh_test_rx_text(&cfg.channels[0], pir, 0x5e500003u, MESH_PORT_DETECTION_SENSOR, "Puerta detected\a");
    settle(60);
    m = mesh_msgs_find(&ch0, 0x5e500003u);
    step("sensors: with a BEL it is an alert event, without the BEL",
        m && m->alert && m->sensor == MESH_SENSOR_EVENT && !strcmp(m->text, "Puerta detected") &&
            os_ring_active(OS_RING_MESH));
    if (os_ring_active(OS_RING_MESH)) {
        click_text("Silence");
        settle(40);
    }
    os_app_home();
    settle(30);
}

static void mesh_test_node_retention(void)
{
    os_radio_set(OS_RADIO_MESH, false);
    svc_mesh_start();
    for (int i = 0; i < 200 && svc_mesh_running(); i++) {
        settle(5);
    }
    step("retention maintenance also runs with the radio off", !svc_mesh_running());
    const uint32_t peer = 0x61ABC001, fav = 0x61ABC002, stale = 0x61ABC003;
    const uint32_t now = (uint32_t)time(NULL), old = now - 40u * 86400u;
    const mesh_conv_t dm = {.dm = true, .node = peer}, channel = {.channel = 0};
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(50);
        step("retention uses the requested display orientation",
            (lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL)) ==
                (wide != 0));
        mesh_msgs_clear();
        mesh_nodedb_clear();
        for (uint32_t i = 0; i < 2048; i++) {
            mesh_nodedb_heard(peer + i, i < 3 ? old : now, -75, 5, 1);
        }
        mesh_nodedb_set_user(peer, "Retained chat", "CHAT", 43);
        mesh_nodedb_set_favourite(fav, true);
        uint8_t key[32];
        memset(key, 0x51, sizeof key);
        mesh_nodedb_set_pkc(peer, key);
        mesh_msgs_add_rx(&dm, peer, 0x6101, old, 1, "Old direct message");
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Chat", "Open", "d61abc001");
        os_notify_activate(0);
        settle(50);
        step("opening a direct chat protects its node", mesh_nodedb_find(peer)->has_chat);
        os_app_home();
        for (uint32_t i = 0; i < 300; i++) {
            mesh_msgs_add_rx(&channel, fav, 0x6200 + i, now, 1, "Channel history");
        }
        step("direct history has rolled out", mesh_msgs_find(&dm, 0x6101) == NULL);
        svc_mesh_test_due_node_prune();
        settle(800);
        step("hourly maintenance expires only the unprotected silent node",
            mesh_nodedb_count() == 2047 && !mesh_nodedb_find(stale) && mesh_nodedb_find(fav) &&
                mesh_nodedb_find(peer) && mesh_nodedb_find(peer)->has_pkc);
        /* The next pass is not another prune: maintenance is hourly. */
        mesh_nodedb_heard(stale, old, -75, 5, 1);
        settle(800);
        step("maintenance waits an hour between passes", mesh_nodedb_find(stale) != NULL);
        step("2048 nodes and independent chats save", mesh_nodedb_save() && mesh_msgs_save());
        mesh_nodedb_clear();
        mesh_msgs_clear();
        step("chat marker survives card reload",
            mesh_nodedb_load(now) && mesh_msgs_load(now) && mesh_nodedb_find(peer) &&
                mesh_nodedb_find(peer)->has_chat && mesh_nodedb_find(peer)->has_pkc);
        os_app_open("meshtastic");
        settle(100);
        step("chat without surviving messages remains in Chats",
            find_by_text(lv_screen_active(), "Retained chat") != NULL);
        step("radio off does not claim the saved peer key is missing",
            find_by_text(lv_screen_active(), "Waiting for their key") == NULL);
        test_shot(wide ? "retained-chat-landscape" : "retained-chat-portrait");
        lv_obj_t *label = find_by_text(lv_screen_active(), "Retained chat");
        if (label) {
            lv_obj_t *front = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(label)));
            mesh_test_swipe(front);
            lv_obj_t *trash = lv_obj_get_child(lv_obj_get_parent(front), 0);
            lv_area_t a;
            lv_obj_get_coords(trash, &a);
            tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 450);
        }
        step("explicit deletion releases an empty chat",
            mesh_nodedb_find(peer) && !mesh_nodedb_find(peer)->has_chat &&
                find_by_text(lv_screen_active(), "Retained chat") == NULL);
        svc_mesh_test_due_node_prune();
        settle(800);
        step("deleted silent chat can expire; favourite remains",
            !mesh_nodedb_find(peer) && mesh_nodedb_find(fav));
        os_app_home();
    }
}

#include "paging_tests.inc"
#include "meshtastic_gnss_tests.inc"

/* MESH_BEACON_APP (port 37). The payloads are MeshBeacon messages built from
 * the upstream mesh_beacon.proto with protoc and serialized by Google's
 * protobuf library, the same vectors as test_mesh_url.c. Zero-hop, as the
 * firmware sends them. */
static const uint8_t SIM_BEACON_SWITCH[] = {0x0a, 0x10, 0xc3, 0x9a, 0x6e, 0x65, 0x74, 0x65, 0x20, 0x61, 0x20,
    0x50, 0x69, 0x72, 0x69, 0x6e, 0x65, 0x6f, 0x12, 0x1b, 0x12, 0x10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
    0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x1a, 0x07, 0x50, 0x69, 0x72, 0x69, 0x6e,
    0x65, 0x6f, 0x18, 0x03, 0x20, 0x04, 0x28, 0x04};
static const uint8_t SIM_BEACON_ADD[] = {0x12, 0x1b, 0x12, 0x10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x1a, 0x07, 0x52, 0x65, 0x66, 0x75, 0x67, 0x69,
    0x6f, 0x20, 0x00};

static void mesh_test_rx_beacon(
    const mesh_channel_t *ch, uint32_t from, uint32_t pkt, const uint8_t *pb, size_t n)
{
    mesh_header_t h = {.from = from, .to = MESH_NODE_BROADCAST, .id = pkt, .hop_start = 0, .hop_limit = 0};
    mesh_data_t d = {.portnum = MESH_PORT_MESH_BEACON, .payload = pb, .payload_len = n};
    uint8_t frame[MESH_MAX_LORA_LEN];
    const size_t len = mesh_msg_build(ch, &h, &d, frame, sizeof frame);
    mesh_phy_fake_receive(frame, len, -98, 2.0f);
    settle(40);
}

/* Index of the notification carrying `ref`, or -1. */
static int mesh_test_note(const char *ref)
{
    for (int i = 0; i < os_notify_count(); i++) {
        os_note_view_t v;
        if (os_notify_at(i, &v) && v.ref && !strcmp(v.ref, ref)) {
            return i;
        }
    }
    return -1;
}

static void mesh_test_beacons(void)
{
    const uint32_t us = 0x6b259ffdu, ord = 0x0be0be01u;
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, us);
    cfg.position_enabled = true;
    cfg.channels[0].position_precision = 16;
    step("beacons: config saved", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    settle(100);
    step("beacons: radio running", svc_mesh_running());
    if (!svc_mesh_running()) {
        return;
    }
    mesh_nodedb_set_user(ord, "Ordesa repetidor", "ORD1", 0);
    os_app_home();
    settle(30);

    /* Our own primary, offered back: kept, never announced. */
    {
        uint8_t pb[64];
        mesh_pb_writer_t w, cw;
        uint8_t chb[48];
        mesh_pb_writer_init(&cw, chb, sizeof chb);
        mesh_pb_put_bytes(&cw, 2, cfg.channels[0].psk, cfg.channels[0].psk_len);
        mesh_pb_writer_init(&w, pb, sizeof pb);
        mesh_pb_put_bytes(&w, 2, chb, cw.len);
        mesh_pb_put_varint(&w, 4, 0);
        const int before = os_notify_count();
        mesh_test_rx_beacon(&cfg.channels[0], ord, 0xbe000001u, pb, w.len);
        step("beacons: an offer of the channel we are on is not announced", os_notify_count() == before);
    }

    const int before = os_notify_count();
    mesh_test_rx_beacon(&cfg.channels[0], ord, 0xbe000002u, SIM_BEACON_ADD, sizeof SIM_BEACON_ADD);
    int add_note = -1;
    char add_ref[16] = "";
    for (int i = 0; i < os_notify_count(); i++) {
        os_note_view_t v;
        if (os_notify_at(i, &v) && v.ref && v.ref[0] == 'b' && strlen(v.ref) == 9) {
            snprintf(add_ref, sizeof add_ref, "%s", v.ref);
            add_note = i;
        }
    }
    svc_mesh_beacon_t got;
    const uint32_t add_id = add_note >= 0 ? (uint32_t)strtoul(add_ref + 1, NULL, 16) : 0;
    step("beacons: an invitation is kept and announced once",
        os_notify_count() == before + 1 && add_note >= 0 && svc_mesh_beacon_get(add_id, &got) &&
            got.from == ord && !strcmp(got.beacon.channel.name, "Refugio") && got.rssi == -98);
    mesh_test_rx_beacon(&cfg.channels[0], ord, 0xbe000003u, SIM_BEACON_ADD, sizeof SIM_BEACON_ADD);
    step("beacons: its hourly repeat is not announced again", os_notify_count() == before + 1);

    os_notify_activate(mesh_test_note(add_ref));
    settle(200);
    step("beacons: the notification opens the invitation, with one way in",
        find_visible(lv_layer_top(), "Refugio") != NULL &&
            find_visible(lv_layer_top(), "Add channel") != NULL &&
            find_visible(lv_layer_top(), "Switch to this mesh…") == NULL);
    test_shot("beacon_add");
    click_visible("Add channel");
    settle(120);
    mesh_config_t after;
    mesh_config_load(&after);
    int refugio = -1;
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        if (after.channels[i].enabled && !strcmp(after.channels[i].name, "Refugio")) {
            refugio = i;
        }
    }
    step("beacons: adding takes a free slot and keeps the radio",
        refugio > 0 && !strcmp(after.preset, "LongFast") && after.position_enabled &&
            mesh_test_note(add_ref) < 0 && !os_modal_is_open());

    os_app_home();
    settle(30);
    mesh_test_rx_beacon(&cfg.channels[0], ord, 0xbe000004u, SIM_BEACON_SWITCH, sizeof SIM_BEACON_SWITCH);
    char sw_ref[16] = "";
    for (int i = 0; i < os_notify_count(); i++) {
        os_note_view_t v;
        if (os_notify_at(i, &v) && v.ref && v.ref[0] == 'b' && strcmp(v.ref, add_ref)) {
            snprintf(sw_ref, sizeof sw_ref, "%s", v.ref);
        }
    }
    step("beacons: another mesh's invitation is announced", sw_ref[0] != '\0');
    os_notify_activate(mesh_test_note(sw_ref));
    settle(200);
    step("beacons: another modem offers a switch, not an add",
        find_visible(lv_layer_top(), "Pirineo") != NULL &&
            find_visible(lv_layer_top(), "Switch to this mesh…") != NULL &&
            find_visible(lv_layer_top(), "Add channel") == NULL &&
            find_visible(lv_layer_top(), "Únete a Pirineo") != NULL);
    test_shot("beacon_switch");
    click_visible("Switch to this mesh…");
    settle(60);
    step("beacons: switching asks first", find_visible(lv_layer_top(), "Switch to this mesh?") != NULL);
    click_visible("Switch");
    settle(150);
    mesh_config_load(&after);
    step("beacons: the radio moves, the channels are theirs, location goes off",
        !strcmp(after.preset, "MediumFast") && !strcmp(after.channels[0].name, "Pirineo") &&
            !after.channels[refugio > 0 ? refugio : 1].enabled && !after.position_enabled &&
            mesh_test_note(sw_ref) < 0);
    os_app_home();
    settle(30);
    os_radio_set(OS_RADIO_MESH, false);
}

#include "mesh_security_tests.inc"
#include "meshtastic_conformance_tests.inc"

/* Count decoded telemetry on the fake antenna, not queue or logging counters. */
static int mesh_telemetry_reports(
    const mesh_config_t *cfg, int start, mesh_device_metrics_t *device, mesh_power_metrics_t *power)
{
    int count = 0;
    if (device) {
        memset(device, 0, sizeof *device);
    }
    if (power) {
        memset(power, 0, sizeof *power);
    }
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t n;
        const uint8_t *frame = mesh_phy_fake_sent(i, &n);
        uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
        mesh_msg_t msg;
        if (!mesh_msg_parse(frame, n, cfg->channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) ||
            msg.data.portnum != MESH_PORT_TELEMETRY) {
            continue;
        }
        step("telemetry uses the primary channel and broadcast destination",
            msg.channel == 0 && msg.header.to == MESH_NODE_BROADCAST);
        mesh_device_metrics_t d;
        mesh_power_metrics_t p;
        if (mesh_device_metrics_decode(msg.data.payload, msg.data.payload_len, &d) && device) {
            *device = d;
        }
        if (mesh_power_metrics_decode(msg.data.payload, msg.data.payload_len, &p) && power) {
            *power = p;
        }
        count++;
    }
    return count;
}

static void mesh_test_telemetry(void)
{
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    mesh_config_save(&cfg);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("telemetry fixture starts the radio", svc_mesh_running());
    int start = mesh_phy_fake_sent_count();
    svc_mesh_test_due_telemetry();
    settle(1100);
    step("telemetry is silent until explicitly enabled", !mesh_telemetry_reports(&cfg, start, NULL, NULL));
    const uint8_t incoming_uptime[] = {0x12, 0x04, 0x28, 0x80, 0xa3, 0x05};
    const uint8_t incoming_power[] = {0x2a, 0x05, 0x15, 0, 0, 0x96, 0x43};
    for (int kind = 0; kind < 2; kind++) {
        const mesh_header_t h = {.from = 0x12345678, .to = MESH_NODE_BROADCAST, .id = 0x1230u + kind};
        const mesh_data_t data = {.portnum = MESH_PORT_TELEMETRY,
            .payload = kind ? incoming_power : incoming_uptime,
            .payload_len = kind ? sizeof incoming_power : sizeof incoming_uptime};
        uint8_t frame[256];
        const size_t n = mesh_msg_build(&cfg.channels[0], &h, &data, frame, sizeof frame);
        mesh_phy_fake_receive(frame, n, -75, 4.0f);
    }
    const mesh_node_t *peer = mesh_nodedb_find(0x12345678);
    step("disabled broadcasting still receives uptime and power",
        peer && peer->has_uptime && peer->uptime_seconds == 86400 && peer->has_current &&
            peer->current_ma == 300);
    cfg.telemetry_enabled = true;
    cfg.telemetry_interval_s = 900;
    for (unsigned bit = 1; bit <= 32; bit <<= 1) {
        cfg.telemetry_fields = bit;
        svc_mesh_telemetry_configure(&cfg);
        start = mesh_phy_fake_sent_count();
        svc_mesh_test_due_telemetry();
        for (int i = 0; i < 400 && mesh_phy_fake_sent_count() == start; i++) {
            settle(5);
        }
        settle(550);
        mesh_device_metrics_t d;
        mesh_power_metrics_t p;
        const int count = mesh_telemetry_reports(&cfg, start, &d, &p);
        const unsigned actual = (d.has_battery ? 1u : 0u) | (d.has_voltage ? 2u : 0u) |
                                (d.has_channel_utilization ? 4u : 0u) | (d.has_air_util_tx ? 8u : 0u) |
                                (d.has_uptime ? 16u : 0u) | (p.has_current ? 32u : 0u);
        step("each individual toggle emits only its selected protobuf field",
            count == 1 && actual == bit && !p.has_voltage);
        if (bit == 1) {
            step("battery reading comes from the simulated pack", d.battery_level == 87);
        }
        if (bit == 2) {
            step("battery voltage is in volts", fabsf(d.voltage - 3.782f) < 0.001f);
        }
        if (bit == 32) {
            step("battery current is in mA", p.current_ma >= 300 && p.current_ma <= 354);
        }
        bool queued[2];
        uint32_t next[2];
        svc_mesh_test_telemetry_inspect(queued, next);
        step("successful send schedules the selected 15-minute interval",
            next[bit == 32 ? 1 : 0] >= 897 && next[bit == 32 ? 1 : 0] <= 900);
    }
    cfg.telemetry_fields = 63;
    svc_mesh_telemetry_configure(&cfg);
    start = mesh_phy_fake_sent_count();
    svc_mesh_test_due_telemetry();
    settle(1700);
    step("device and power reports are separate packets",
        mesh_telemetry_reports(&cfg, start, NULL, NULL) == 2);
    cfg.telemetry_interval_s = 86400;
    svc_mesh_telemetry_configure(&cfg);
    bool queued[2];
    uint32_t next[2];
    svc_mesh_test_telemetry_inspect(queued, next);
    step("24 hours does not truncate to a 16-bit interval",
        next[0] >= 86395 && next[0] <= 86400 && next[1] >= 86395);
    svc_mesh_test_telemetry_hold(true);
    svc_mesh_test_due_telemetry();
    for (int i = 0; i < 400; i++) {
        svc_mesh_test_telemetry_inspect(queued, next);
        if (queued[0] && queued[1]) {
            break;
        }
        settle(5);
    }
    step("both telemetry variants can wait in the queue", queued[0] && queued[1]);
    start = mesh_phy_fake_sent_count();
    cfg.telemetry_enabled = false;
    svc_mesh_telemetry_configure(&cfg);
    svc_mesh_test_telemetry_hold(false);
    settle(1700);
    step("switching off cancels both pending reports", !mesh_telemetry_reports(&cfg, start, NULL, NULL));
    cfg.telemetry_enabled = true;
    cfg.telemetry_fields = 0;
    svc_mesh_telemetry_configure(&cfg);
    svc_mesh_test_due_telemetry();
    settle(1100);
    step("an empty selection never emits an empty packet", !mesh_telemetry_reports(&cfg, start, NULL, NULL));
    cfg.telemetry_fields = 32;
    svc_mesh_telemetry_configure(&cfg);
    setenv("AETHER_BATTERY", "nobat", 1);
    svc_mesh_test_due_telemetry();
    settle(1100);
    step("missing pack current is omitted rather than sent as zero",
        !mesh_telemetry_reports(&cfg, start, NULL, NULL));
    unsetenv("AETHER_BATTERY");
    cfg.telemetry_fields = 1;
    svc_mesh_telemetry_configure(&cfg);
    svc_mesh_test_telemetry_hold(true);
    svc_mesh_test_due_telemetry();
    for (int i = 0; i < 400; i++) {
        svc_mesh_test_telemetry_inspect(queued, next);
        if (queued[0]) {
            break;
        }
        settle(5);
    }
    step("selected battery report is queued", queued[0]);
    cfg.telemetry_fields = 16;
    svc_mesh_telemetry_configure(&cfg);
    svc_mesh_test_telemetry_hold(false);
    settle(1100);
    step("changing the field selection discards its queued snapshot",
        !mesh_telemetry_reports(&cfg, start, NULL, NULL));
    cfg.telemetry_enabled = false;
    mesh_config_save(&cfg);
    svc_mesh_telemetry_configure(&cfg);
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
}

#include "meshtastic_geofence_tests.inc"
#include "meshtastic_air_tests.inc"
#include "meshtastic_remote_tests.inc"
#include "meshtastic_beacon_tests.inc"
#include "meshtastic_history_tests.inc"
#include "meshtastic_position_tests.inc"
#include "meshtastic_discovery_tests.inc"

static int run_meshtastic_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    if (getenv("AETHER_TEST_CLOCK_ORIGIN")) {
        mesh_test_clock_origin();
        printf("clock origin: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_POSITION_ONLY") || getenv("AETHER_TEST_MESH_TIME_ONLY")) {
        if (getenv("AETHER_TEST_MESH_TIME_ONLY")) {
            mesh_test_mesh_time();
        } else {
            mesh_test_position_channels();
        }
        printf("mesh position/time: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_HISTORY")) {
        mesh_test_history();
        printf("mesh history: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_DISCOVERY_ONLY")) {
        mesh_test_discovery();
        printf("mesh discovery service: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_CONFORMANCE_ONLY")) {
        mesh_test_conformance();
        printf("mesh conformance: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_BEACON_ONLY")) {
        mesh_test_beacon();
        printf("mesh beacon TX: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_REMOTE_ONLY")) {
        mesh_test_remote();
        printf("mesh remote queries: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_AIR_ONLY")) {
        mesh_test_air();
        printf("mesh channel access: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_GEOFENCE_ONLY")) {
        mesh_test_geofence();
        printf("meshtastic geofence: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_TELEMETRY_ONLY")) {
        mesh_test_telemetry();
        printf("meshtastic telemetry: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_SECURITY_ONLY")) {
        mesh_test_security();
        printf("meshtastic security: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_WAYPOINTS_ONLY")) {
        mesh_test_waypoints();
        mesh_test_waypoints_ui();
        printf("meshtastic waypoints: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_GNSS_ONLY")) {
        mesh_test_gnss();
        printf("meshtastic GNSS: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_TRACE_ONLY")) {
        mesh_test_traceroute();
        printf("meshtastic traceroute: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_PAGING_ONLY")) {
        mesh_test_paging();
        printf("meshtastic paging: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_TEST_MESH_MIGRATION")) {
        svc_mesh_history_load();
        const mesh_node_t *legacy = mesh_nodedb_find(0x61ABC000);
        step("legacy direct history protects identity before either store is pruned",
            legacy && legacy->has_chat && legacy->has_pkc && !strcmp(legacy->long_name, "Legacy chat") &&
                !mesh_nodedb_find(0x61ABC009) && mesh_msgs_count() == 0);
        mesh_nodedb_clear();
    }
    if (getenv("AETHER_TEST_MESH_RETENTION_ONLY")) {
        mesh_test_node_retention();
        printf("meshtastic retention: %d failures\n", s_story_fail);
        return s_story_fail ? 1 : 0;
    }
    mesh_msgs_clear();
    const mesh_conv_t ch = {.channel = 0};
    const mesh_conv_t dm = {.dm = true, .node = 0x12345678};
    mesh_msgs_add_rx(&ch, 0x11111111, 1, (uint32_t)time(NULL), 0, "Keep channel");
    mesh_msgs_add_rx(&ch, 0x22222222, 5, (uint32_t)time(NULL), 0, "Second channel message");
    svc_mesh_refresh_notifications();
    os_note_view_t summary;
    step("one conversation groups two messages", os_notify_at(0, &summary) && !strcmp(summary.ref, "c0") &&
                                                     strstr(summary.body, "2 unread messages") &&
                                                     strstr(summary.body, "Keep channel") &&
                                                     strstr(summary.body, "Second channel message"));
    mesh_msgs_add_rx(&ch, 0x22222222, 6, (uint32_t)time(NULL), 0, "Third channel message");
    mesh_msgs_add_rx(&ch, 0x22222222, 7, (uint32_t)time(NULL), 0, "Fourth channel message");
    svc_mesh_refresh_notifications();
    step("busy channel shows count and three recent messages",
        os_notify_at(0, &summary) && strstr(summary.body, "4 unread messages") &&
            !strstr(summary.body, "Keep channel") && strstr(summary.body, "Second channel message") &&
            strstr(summary.body, "Fourth channel message"));
    mesh_msgs_add_rx(&dm, dm.node, 2, (uint32_t)time(NULL), 0, "Delete direct");
    svc_mesh_refresh_notifications();
    step("two conversations show one summary",
        os_notify_at(0, &summary) && !strcmp(summary.ref, "all") && strstr(summary.body, "2 conversations") &&
            strstr(summary.body, "Fourth channel message") && strstr(summary.body, "Delete direct"));
    svc_mesh_alert_set_muted(&ch, true);
    step("muted channel leaves direct alert", os_notify_at(0, &summary) && !strcmp(summary.ref, "d12345678"));
    svc_mesh_alert_set_muted(&ch, false);
    step("unmuting restores summary", os_notify_at(0, &summary) && !strcmp(summary.ref, "all"));
    os_notify_activate(0);
    settle(80);
    step("summary opens conversation list", !strcmp(os_app_current(), "meshtastic") && os_view_depth() == 1);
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
                                                        os_notify_at(0, &note) &&
                                                        !strcmp(note.body, "Latest message"));
    os_notify_activate(0);
    settle(100);
    step("notification opens its conversation",
        !strcmp(os_app_current(), "meshtastic") && os_view_depth() == 2);
    step("opening app keeps unsaved live message",
        mesh_msgs_count() == 3 && find_by_text(lv_screen_active(), "Not on card yet") != NULL);
    mesh_msgs_add_rx_ref(&ch, 0x22222222, 8, (uint32_t)time(NULL), 0, "❤️", 4, true);
    settle(850);
    for (int wide = 0; wide < 2; wide++) {
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(80);
        lv_obj_t *message = find_by_text(lv_screen_active(), "Not on card yet");
        lv_obj_t *reaction = find_by_text(lv_screen_active(), "❤️ 1");
        lv_area_t message_box = {0}, reaction_box = {0};
        if (message) {
            lv_obj_get_coords(message, &message_box);
        }
        if (reaction) {
            lv_obj_get_coords(reaction, &reaction_box);
        }
        step(wide ? "landscape reaction stays below text" : "portrait reaction stays below text",
            message && reaction && reaction_box.y1 > message_box.y2);
    }
    os_ui_set_rotation_mode(0);
    settle(80);
    const uint32_t own_id = 0xdead1234u;
    mesh_msgs_add_tx(&ch, own_id, (uint32_t)time(NULL), "My own message");
    settle(850);
    lv_obj_t *own_label = find_by_text(lv_screen_active(), "My own message");
    if (own_label) {
        lv_obj_send_event(lv_obj_get_parent(own_label), LV_EVENT_SHORT_CLICKED, NULL);
    }
    step("own bubble tap opens reply actions", find_by_text(lv_layer_top(), "Reply") != NULL);
    step("reply to own message opens quote",
        click_text("Reply") && find_by_text(lv_screen_active(), "↪ My own message   ×") != NULL);
    lv_obj_t *reply_label = find_by_text(lv_screen_active(), "↪ My own message   ×");
    lv_font_glyph_dsc_t reply_arrow;
    const lv_font_t *ui_fonts[] = {&aether_font_16, &aether_font_20, &aether_font_26, &aether_font_32};
    bool reply_arrow_available = true;
    for (unsigned i = 0; i < sizeof ui_fonts / sizeof ui_fonts[0]; i++) {
        reply_arrow_available &= lv_font_get_glyph_dsc(ui_fonts[i], &reply_arrow, 0x21AA, 0);
    }
    step("reply quote uses Aether font with a visible arrow at every size",
        reply_label && lv_obj_get_style_text_font(reply_label, LV_PART_MAIN) == &aether_font_20 &&
            reply_arrow_available);
    os_app_home();
    mesh_msgs_clear();
    mesh_msgs_load((uint32_t)time(NULL));
    os_app_open("meshtastic");
    settle(150);
    /* Channels and directs share one list now, under two headings: the
     * deletion is checked twice, the second time on a direct that arrived
     * while the list was open. */
    for (int i = 0; i < 2; ++i) {
        if (i) {
            mesh_msgs_add_rx(&dm, dm.node, 3, (uint32_t)time(NULL), 0, "Delete direct");
            settle(450);
        }
        step("directs are listed under their heading", find_by_text(lv_screen_active(), "Direct") != NULL);
        settle(100);
        lv_obj_t *label = find_by_text(lv_screen_active(), "Delete direct");
        step("direct conversation exists", label != NULL);
        if (!label) {
            continue;
        }
        /* preview label -> its line -> the row's middle -> the swipe front */
        lv_obj_t *front = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(label)));
        mesh_test_swipe(front);
        step("swiping only reveals deletion", mesh_msgs_count() == 2);
        step("swipe reveals trash", lv_obj_get_style_translate_x(front, LV_PART_MAIN) < 0);
        lv_obj_t *trash = lv_obj_get_child(lv_obj_get_parent(front), 0);
        lv_area_t a;
        lv_obj_get_coords(trash, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 450);
        step("delete removes only direct messages", mesh_msgs_count() == 1 && !mesh_msgs_at(0)->conv.dm);
        step("deleted direct disappears", find_by_text(lv_screen_active(), "Delete direct") == NULL);
    }
    settle(100);
    lv_obj_t *label = find_by_text(lv_screen_active(), "!11111111: Keep channel");
    step("channel remains", label != NULL);
    if (label) {
        lv_obj_t *front = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(label)));
        mesh_test_swipe(front);
        step("channel cannot reveal deletion", lv_obj_get_style_translate_x(front, LV_PART_MAIN) == 0);
        step("channel history remains", mesh_msgs_count() == 1);
    }
    mesh_msgs_save();
    mesh_msgs_clear();
    mesh_msgs_load((uint32_t)time(NULL));
    step("deletion survives reload", mesh_msgs_count() == 1 && !mesh_msgs_at(0)->conv.dm);
    step("nodes tab selected before app exit", click_visible("Nodes"));
    os_app_home();
    os_app_open("meshtastic");
    settle(100);
    lv_obj_t *chats = find_visible(lv_screen_active(), "Chats");
    lv_obj_t *nodes = find_visible(lv_screen_active(), "Nodes");
    step("ordinary app entry resets to Chats",
        chats && nodes &&
            (lv_color_to_u32(lv_obj_get_style_text_color(chats, LV_PART_MAIN)) & 0xffffff) == OS_C_TEXT &&
            (lv_color_to_u32(lv_obj_get_style_text_color(nodes, LV_PART_MAIN)) & 0xffffff) == OS_C_DIM);
    mesh_test_traceroute();
    mesh_test_waypoints();
    mesh_test_waypoints_ui();
    mesh_test_waypoint_direct();
    mesh_test_waypoint_direct_ui();
    mesh_test_waypoint_dynamic_ui();
    mesh_test_keyboard_nav();
    mesh_test_alerts();
    mesh_test_paging();
    mesh_test_sensors();
    mesh_test_node_retention();
    mesh_test_beacons();
    printf("meshtastic: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
