/* Exercise the production GNSS supervisor, not an app-owned flag. The power
 * expectations come from the requested policy: Pins/direct threads only. */
static lv_obj_t *mesh_gnss_label(lv_obj_t *root, const char *text)
{
    if (lv_obj_is_hidden(root)) {
        return NULL;
    }
    /* The compose bar follows the rail: its pin glyph must win over the
     * landscape Pins section, whose button also carries that glyph. */
    for (int i = (int)lv_obj_get_child_count(root) - 1; i >= 0; i--) {
        lv_obj_t *label = mesh_gnss_label(lv_obj_get_child(root, i), text);
        if (label) {
            return label;
        }
    }
    return lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text) ? root : NULL;
}

static bool mesh_gnss_tap(const char *text)
{
    lv_obj_t *label = mesh_gnss_label(lv_layer_top(), text);
    if (!label) {
        label = mesh_gnss_label(lv_screen_active(), text);
    }
    for (lv_obj_t *o = label; o; o = lv_obj_get_parent(o)) {
        if (!lv_obj_is_clickable(o)) {
            continue;
        }
        if (lv_obj_has_state(o, LV_STATE_DISABLED)) {
            return false;
        }
        lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
        settle(30);
        lv_area_t a;
        lv_obj_get_coords(label, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 80);
        return true;
    }
    return false;
}

static void mesh_gnss_wait_ms(int ms)
{
    const int64_t until = esp_timer_get_time() + (int64_t)ms * 1000;
    do {
        settle(1);
    } while (esp_timer_get_time() < until);
}

static void mesh_gnss_expect(const char *where, bool powered)
{
    /* Switching off clears the service's two-minute warm-start linger. Wait
     * for app preference handling, then clear any linger its release added.
     * Switching back on exposes leaked/absent holds through real power state. */
    svc_gnss_set_enabled(false);
    mesh_gnss_wait_ms(900);
    svc_gnss_set_enabled(true);
    svc_gnss_set_enabled(false);
    mesh_gnss_wait_ms(600);
    step("GPS preference powers the receiver off", !svc_gnss_running());
    svc_gnss_set_enabled(true);
    mesh_gnss_wait_ms(1400);
    step(where, svc_gnss_running() == powered);
}

static void mesh_test_gnss(void)
{
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    snprintf(cfg.channels[0].name, sizeof cfg.channels[0].name, "GPS Channel");
    mesh_config_reprepare(&cfg);
    step("GNSS fixture leaves background position broadcast disabled", mesh_config_save(&cfg));
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    step("GNSS fixture configures direct-message keys", svc_mesh_running());
    svc_mesh_history_load();
    mesh_msgs_clear();
    mesh_nodedb_clear();
    const uint32_t peer = 0x55667788;
    const mesh_conv_t dm = {.dm = true, .node = peer};
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -70, 5, 1);
    mesh_nodedb_set_user(peer, "GPS Peer", "GPS", 0);
    uint8_t key[32];
    memset(key, 0x51, sizeof key);
    mesh_nodedb_set_pkc(peer, key);
    mesh_msgs_add_rx(&dm, peer, 0x12345678, (uint32_t)time(NULL), 0, "Location test");
    board_sim_gnss_fix(true);

    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(60);
        os_app_open("meshtastic");
        settle(80);
        mesh_gnss_expect("opening Meshtastic leaves GPS idle", false);
        test_shot(wide ? "gnss-chats-landscape" : "gnss-chats-portrait");

        step("open My node", mesh_gnss_tap("My node"));
        settle(80);
        mesh_gnss_expect("our node information leaves GPS idle", false);
        step("return from My node to Chats", mesh_gnss_tap("Chats"));
        settle(80);

        step("open channel by tapping its label", mesh_gnss_tap("GPS Channel"));
        step("channel thread opened", os_view_depth() == 2);
        mesh_gnss_expect("channel thread leaves GPS idle", false);
        test_shot(wide ? "gnss-channel-landscape" : "gnss-channel-portrait");
        os_view_pop();
        settle(60);
        step("open Nodes", mesh_gnss_tap("Nodes"));
        settle(80);
        mesh_gnss_expect("node list leaves GPS idle", false);
        step("open node by tapping its name", mesh_gnss_tap("GPS Peer"));
        step("node detail opened", os_view_depth() == 2);
        mesh_gnss_expect("node detail leaves GPS idle", false);
        test_shot(wide ? "gnss-node-landscape" : "gnss-node-portrait");

        step("open direct chat from node", mesh_gnss_tap("Message"));
        step("direct thread opened over node detail", os_view_depth() == 3);
        mesh_gnss_expect("direct thread requests GPS", true);
        step("open direct location picker", mesh_gnss_tap(AETHER_SYM_PIN));
        step("fresh fix offers Send my location", find_visible(lv_layer_top(), "Send my location") != NULL);
        test_shot(wide ? "gnss-location-landscape" : "gnss-location-portrait");
        os_modal_close();
        os_view_pop();
        settle(80);
        mesh_gnss_expect("returning from direct chat to node releases GPS", false);
        os_view_pop();
        settle(80);

        step("open Pins", mesh_gnss_tap("Pins"));
        settle(80);
        mesh_gnss_expect("Pins requests GPS", true);
        step("fresh fix enables pin at my position",
            find_visible(lv_screen_active(), "Set at my position") != NULL);
        test_shot(wide ? "gnss-pins-landscape" : "gnss-pins-portrait");
        /* A rotation and multiple revision ticks must not duplicate a hold. */
        os_ui_set_rotation_mode(wide ? 0 : 90);
        mesh_gnss_wait_ms(900);
        os_ui_set_rotation_mode(wide ? 90 : 0);
        mesh_gnss_wait_ms(900);
        step("leave Pins for Chats", mesh_gnss_tap("Chats"));
        settle(80);
        mesh_gnss_expect("leaving Pins releases GPS after repeated updates", false);

        step("open direct chat from chat list", mesh_gnss_tap("GPS Peer"));
        mesh_gnss_expect("direct chat from list requests GPS", true);
        step("open node information over direct chat", mesh_gnss_tap("GPS Peer"));
        mesh_gnss_expect("node information covering a direct chat releases GPS", false);
        os_view_pop();
        settle(80);
        mesh_gnss_expect("returning to the direct chat requests GPS again", true);
        os_view_pop();
        settle(80);
        mesh_gnss_expect("Back from direct chat releases GPS", false);

        os_app_home();
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Channel", "Open channel", "c0");
        for (int i = 0; i < os_notify_count(); i++) {
            os_note_view_t note;
            if (os_notify_at(i, &note) && !strcmp(note.ref, "c0")) {
                os_notify_activate(i);
                break;
            }
        }
        settle(80);
        step("channel notification opens its thread", os_view_depth() == 2);
        mesh_gnss_expect("channel notification leaves GPS idle", false);
        os_app_home();
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "GPS Peer", "Open direct", "d55667788");
        for (int i = 0; i < os_notify_count(); i++) {
            os_note_view_t note;
            if (os_notify_at(i, &note) && !strcmp(note.ref, "d55667788")) {
                os_notify_activate(i);
                break;
            }
        }
        settle(80);
        step("direct notification opens its thread", os_view_depth() == 2);
        mesh_gnss_expect("direct notification requests GPS", true);
        os_app_home();
        settle(80);
        mesh_gnss_expect("leaving the app releases its GPS hold", false);

        svc_gnss_set_enabled(false);
        mesh_gnss_wait_ms(600);
        os_app_open("meshtastic");
        settle(80);
        step("Pins remains usable with GPS disabled", mesh_gnss_tap("Pins"));
        mesh_gnss_wait_ms(1000);
        step("Pins respects the disabled GPS preference", !svc_gnss_enabled() && !svc_gnss_running());
        step("return to Chats with GPS disabled", mesh_gnss_tap("Chats"));
        settle(80);
        step("open direct chat with GPS disabled", mesh_gnss_tap("GPS Peer"));
        mesh_gnss_wait_ms(1000);
        step("direct chat respects the disabled GPS preference", !svc_gnss_enabled() && !svc_gnss_running());
        svc_gnss_set_enabled(true);
        mesh_gnss_wait_ms(1400);
        step("enabling GPS inside a direct chat requests a fix", svc_gnss_running());
        os_app_home();
        settle(80);
        mesh_gnss_expect("disabled/enabled cycle leaves no leaked hold", false);
    }
}
