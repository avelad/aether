/* My node invitation settings. UI drafts never become an on-air claim:
 * completion feedback comes from the service's asynchronous RF result. */
EXT_RAM_BSS_ATTR static mesh_config_t s_beacon_tx_edit, s_beacon_tx_next;
static lv_obj_t *s_beacon_tx_switch, *s_beacon_tx_every, *s_beacon_tx_channel, *s_beacon_tx_message;
static lv_obj_t *s_beacon_tx_bytes, *s_beacon_tx_disclosure, *s_beacon_tx_preview_message;
static lv_obj_t *s_beacon_tx_preview_channel, *s_beacon_tx_feedback, *s_beacon_tx_runtime, *s_beacon_tx_send;
static lv_timer_t *s_beacon_tx_timer;
static uint8_t s_beacon_tx_slot_map[MESH_CHANNEL_SLOTS + 1], s_beacon_tx_confirm_binding[32];
static unsigned s_beacon_tx_slot_count;
static bool s_beacon_tx_periodic_action, s_beacon_tx_refreshing;
static svc_mesh_beacon_state_t s_beacon_tx_feedback_state;

static void beacon_tx_summary(const mesh_config_t *cfg, char *out, size_t cap)
{
    if (!cfg->beacon_enabled) {
        snprintf(out, cap, "%s", B(B_OFF));
    } else if (!mesh_beacon_authorized(cfg)) {
        snprintf(out, cap, "%s", B(B_NEED_CONFIRM));
    } else {
        char span[40];
        os_fmt_span(span, sizeof span, cfg->beacon_interval_s);
        snprintf(out, cap, "%s · %s", B(B_PERIODIC), span);
    }
}

static void beacon_tx_feedback(const char *value, bool error)
{
    lv_label_set_text(s_beacon_tx_feedback, value);
    lv_obj_set_style_text_color(s_beacon_tx_feedback, lv_color_hex(error ? OS_C_BAD : C_ACC_TXT), 0);
    lv_obj_set_hidden(s_beacon_tx_feedback, !value[0]);
}

static bool beacon_tx_private(const mesh_config_t *cfg)
{
    if (cfg->beacon_channel >= MESH_CHANNEL_SLOTS) {
        return false;
    }
    const mesh_channel_t *ch = &cfg->channels[cfg->beacon_channel];
    return mesh_psk_kind(ch->psk, ch->psk_len) >= MESH_PSK_WEAK;
}

static void beacon_tx_update(lv_timer_t *timer)
{
    (void)timer;
    if (!s_beacon_tx_switch) {
        return;
    }
    svc_mesh_beacon_tx_t runtime;
    svc_mesh_beacon_snapshot(&runtime);
    s_beacon_tx_refreshing = true;
    mesh_beacon_t probe;
    const bool representable = mesh_beacon_offer(&s_beacon_tx_edit, 0, &probe);
    const bool enabled = s_beacon_tx_edit.beacon_enabled;
    if (enabled) {
        lv_obj_add_state(s_beacon_tx_switch, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(s_beacon_tx_switch, LV_STATE_CHECKED);
    }
    if (enabled) {
        lv_obj_remove_state(s_beacon_tx_every, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_beacon_tx_every, LV_STATE_DISABLED);
    }
    const bool selected = s_beacon_tx_edit.beacon_channel < MESH_CHANNEL_SLOTS &&
                          s_beacon_tx_edit.channels[s_beacon_tx_edit.beacon_channel].enabled;
    if (!selected || !representable || runtime.queued || runtime.cooldown_s) {
        lv_obj_add_state(s_beacon_tx_send, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(s_beacon_tx_send, LV_STATE_DISABLED);
    }
    if (!representable) {
        lv_obj_add_state(s_beacon_tx_switch, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(s_beacon_tx_switch, LV_STATE_DISABLED);
    }
    lv_label_set_text(
        s_beacon_tx_disclosure, B(beacon_tx_private(&s_beacon_tx_edit) ? B_PRIVATE_NOTE : B_SHARE_NOTE));
    lv_obj_set_style_text_color(
        s_beacon_tx_disclosure, lv_color_hex(beacon_tx_private(&s_beacon_tx_edit) ? OS_C_WARN : OS_C_DIM), 0);
    char value[160];
    char span[48];
    snprintf(value, sizeof value, B(B_BYTE_COUNT), (unsigned)strlen(s_beacon_tx_edit.beacon_message));
    lv_label_set_text(s_beacon_tx_bytes, value);
    lv_label_set_text(s_beacon_tx_preview_message, s_beacon_tx_edit.beacon_message);
    if (selected) {
        const mesh_channel_t *ch = &s_beacon_tx_edit.channels[s_beacon_tx_edit.beacon_channel];
        snprintf(value, sizeof value, "%s · %s", mesh_channel_effective_name(ch),
            B(beacon_tx_private(&s_beacon_tx_edit) ? B_PRIVATE : B_PUBLIC));
    } else {
        snprintf(value, sizeof value, "%s", B(B_NEED_CHANNEL));
    }
    lv_label_set_text(s_beacon_tx_preview_channel, value);
    if (runtime.queued) {
        snprintf(value, sizeof value, "%s", B(B_QUEUED));
    } else if (runtime.cooldown_s) {
        os_fmt_span(span, sizeof span, runtime.cooldown_s);
        snprintf(value, sizeof value, B(B_COOLDOWN), span);
    } else if (enabled && !svc_mesh_running()) {
        snprintf(value, sizeof value, "%s", B(B_NO_RADIO));
    } else if (enabled && !runtime.authorized) {
        snprintf(value, sizeof value, "%s", B(B_NEED_CONFIRM));
    } else if (enabled) {
        os_fmt_span(span, sizeof span, runtime.next_s);
        snprintf(value, sizeof value, B(B_NEXT), span);
    } else {
        snprintf(value, sizeof value, "%s", B(B_NO_SCHEDULE));
    }
    lv_label_set_text(s_beacon_tx_runtime, value);
    if (runtime.state != s_beacon_tx_feedback_state) {
        if (runtime.state == SVC_MESH_BEACON_SENT) {
            beacon_tx_feedback(B(B_SENT), false);
        } else if (runtime.state == SVC_MESH_BEACON_FAILED) {
            beacon_tx_feedback(B(B_FAILED), true);
        }
        s_beacon_tx_feedback_state = runtime.state;
    }
    if (!representable) {
        beacon_tx_feedback(B(B_RADIO_CHANGED), true);
    }
    s_beacon_tx_refreshing = false;
}

/* Merge only this screen's fields into the latest file. Editing an invitation
 * cannot overwrite identity, location or channel changes made elsewhere. */
static bool beacon_tx_latest(void)
{
    if (!mesh_config_load(&s_beacon_tx_next)) {
        beacon_tx_feedback(B(B_SAVE_ERROR), true);
        return false;
    }
    s_beacon_tx_next.beacon_channel = s_beacon_tx_edit.beacon_channel;
    s_beacon_tx_next.beacon_interval_s = s_beacon_tx_edit.beacon_interval_s;
    s_beacon_tx_next.beacon_enabled = s_beacon_tx_edit.beacon_enabled;
    mesh_utf8_copy(s_beacon_tx_next.beacon_message, sizeof s_beacon_tx_next.beacon_message,
        lv_textarea_get_text(s_beacon_tx_message));
    return true;
}

static bool beacon_tx_save(void)
{
    if (!mesh_config_save(&s_beacon_tx_next)) {
        beacon_tx_feedback(B(B_SAVE_ERROR), true);
        return false;
    }
    s_beacon_tx_edit = s_cfg = s_beacon_tx_next;
    if (s_own_beacon_state) {
        char summary[96];
        beacon_tx_summary(&s_beacon_tx_edit, summary, sizeof summary);
        lv_label_set_text(s_own_beacon_state, summary);
    }
    svc_mesh_beacon_configure(&s_beacon_tx_next);
    beacon_tx_feedback("", false);
    beacon_tx_update(NULL);
    return true;
}

static void beacon_tx_commit_action(bool confirmed)
{
    if (!beacon_tx_latest()) {
        return;
    }
    uint8_t binding[32];
    if (!mesh_beacon_binding(&s_beacon_tx_next, s_beacon_tx_next.beacon_channel, binding)) {
        beacon_tx_feedback(
            B(s_beacon_tx_next.beacon_channel >= MESH_CHANNEL_SLOTS ? B_NEED_CHANNEL : B_RADIO_CHANGED),
            true);
        beacon_tx_update(NULL);
        return;
    }
    if (confirmed && memcmp(binding, s_beacon_tx_confirm_binding, sizeof binding) != 0) {
        beacon_tx_feedback(B(B_RADIO_CHANGED), true);
        beacon_tx_update(NULL);
        return;
    }
    if (!mesh_beacon_authorize(&s_beacon_tx_next)) {
        beacon_tx_feedback(B(B_RADIO_CHANGED), true);
        return;
    }
    if (s_beacon_tx_periodic_action) {
        s_beacon_tx_next.beacon_enabled = true;
    }
    if (!beacon_tx_save() || s_beacon_tx_periodic_action) {
        return;
    }
    const svc_mesh_tx_t result = svc_mesh_beacon_send();
    int label = B_BUSY;
    if (result == SVC_MESH_TX_OK) {
        label = B_QUEUED;
    } else if (result == SVC_MESH_TX_NO_RADIO) {
        label = B_NO_RADIO;
    } else if (result == SVC_MESH_TX_DUTY_SPENT) {
        label = B_DUTY;
    } else if (result == SVC_MESH_TX_NOT_ALLOWED) {
        label = B_RADIO_CHANGED;
    } else if (result == SVC_MESH_TX_COOLDOWN) {
        beacon_tx_update(NULL);
        return;
    }
    beacon_tx_feedback(B(label), result != SVC_MESH_TX_OK);
    beacon_tx_update(NULL);
}

static void beacon_tx_confirm(lv_event_t *event)
{
    (void)event;
    os_modal_close();
    beacon_tx_commit_action(true);
}

static void beacon_tx_cancel_confirm(lv_event_t *event)
{
    (void)event;
    os_modal_close();
    beacon_tx_update(NULL);
}

static void beacon_tx_request(bool periodic)
{
    os_input_hide();
    s_beacon_tx_periodic_action = periodic;
    if (!beacon_tx_latest()) {
        return;
    }
    if (!mesh_beacon_binding(
            &s_beacon_tx_next, s_beacon_tx_next.beacon_channel, s_beacon_tx_confirm_binding)) {
        beacon_tx_feedback(
            B(s_beacon_tx_next.beacon_channel >= MESH_CHANNEL_SLOTS ? B_NEED_CHANNEL : B_RADIO_CHANGED),
            true);
        beacon_tx_update(NULL);
        return;
    }
    if (!beacon_tx_private(&s_beacon_tx_next) || mesh_beacon_authorized(&s_beacon_tx_next)) {
        beacon_tx_commit_action(false);
        return;
    }
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    modal_caption(card, B(B_CONFIRM_TITLE));
    char value[320];
    snprintf(value, sizeof value, B(B_CONFIRM_BODY),
        mesh_channel_effective_name(&s_beacon_tx_next.channels[s_beacon_tx_next.beacon_channel]));
    modal_caption(card, value);
    config_button(card, AETHER_SYM_SEND, B(periodic ? B_CONFIRM_PERIODIC : B_CONFIRM_ONCE), true,
        beacon_tx_confirm, NULL);
    config_button(card, NULL, os_word(OS_W_CANCEL), false, beacon_tx_cancel_confirm, NULL);
    beacon_tx_update(NULL);
}

static void beacon_tx_send_clicked(lv_event_t *event)
{
    (void)event;
    beacon_tx_request(false);
}
static void beacon_tx_toggle(lv_event_t *event)
{
    if (s_beacon_tx_refreshing) {
        return;
    }
    if (lv_obj_has_state(lv_event_get_target(event), LV_STATE_CHECKED)) {
        beacon_tx_request(true);
    } else if (beacon_tx_latest()) {
        s_beacon_tx_next.beacon_enabled = false;
        beacon_tx_save();
    }
}

static void beacon_tx_selection(lv_event_t *event)
{
    if (s_beacon_tx_refreshing) {
        return;
    }
    lv_obj_t *target = lv_event_get_target(event);
    const uint32_t choice = lv_dropdown_get_selected(target);
    if (target == s_beacon_tx_channel && choice < s_beacon_tx_slot_count) {
        s_beacon_tx_edit.beacon_channel = s_beacon_tx_slot_map[choice];
        s_beacon_tx_edit.beacon_enabled = false;
        if (beacon_tx_latest()) {
            memset(s_beacon_tx_next.beacon_binding, 0, sizeof s_beacon_tx_next.beacon_binding);
            beacon_tx_save();
        }
    } else if (target == s_beacon_tx_every && choice < MESH_BEACON_INTERVAL_COUNT) {
        s_beacon_tx_edit.beacon_interval_s = mesh_beacon_intervals_s[choice];
        if (beacon_tx_latest()) {
            beacon_tx_save();
        }
    }
    beacon_tx_update(NULL);
}

static void beacon_tx_message_changed(lv_event_t *event)
{
    (void)event;
    if (s_beacon_tx_refreshing) {
        return;
    }
    const char *value = lv_textarea_get_text(s_beacon_tx_message);
    mesh_utf8_copy(s_beacon_tx_edit.beacon_message, sizeof s_beacon_tx_edit.beacon_message, value);
    if (strcmp(value, s_beacon_tx_edit.beacon_message) != 0) {
        s_beacon_tx_refreshing = true;
        lv_textarea_set_text(s_beacon_tx_message, s_beacon_tx_edit.beacon_message);
        lv_textarea_set_cursor_pos(s_beacon_tx_message, LV_TEXTAREA_CURSOR_LAST);
        s_beacon_tx_refreshing = false;
    }
    beacon_tx_update(NULL);
}
static void beacon_tx_message_done(lv_event_t *event)
{
    (void)event;
    if (s_beacon_tx_refreshing || !s_beacon_tx_message) {
        return;
    }
    /* No flash write for an unchanged draft. */
    char saved[MESH_BEACON_TX_MESSAGE_MAX];
    if (!mesh_config_load(&s_beacon_tx_next)) {
        return;
    }
    memcpy(saved, s_beacon_tx_next.beacon_message, sizeof saved);
    if (beacon_tx_latest() && strcmp(saved, s_beacon_tx_next.beacon_message) != 0) {
        beacon_tx_save();
    }
}

static lv_obj_t *beacon_tx_dropdown(lv_obj_t *card, const char *label, const char *options)
{
    config_caption(card, label);
    lv_obj_t *dd = lv_dropdown_create(card);
    lv_obj_set_width(dd, LV_PCT(100));
    lv_obj_set_height(dd, OS_ROW_MIN);
    lv_obj_set_style_text_font(dd, &aether_font_26, LV_PART_MAIN);
    lv_obj_add_event_cb(dd, position_dropdown_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(dd, beacon_tx_selection, LV_EVENT_VALUE_CHANGED, NULL);
    lv_dropdown_set_options(dd, options);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_line_space(
        list, OS_ROW_MIN - lv_font_get_line_height(&aether_font_26), LV_PART_MAIN);
    return dd;
}

static void beacon_tx_destroy(void)
{
    if (s_beacon_tx_timer) {
        lv_timer_delete(s_beacon_tx_timer);
    }
    s_beacon_tx_timer = NULL;
    s_beacon_tx_switch = s_beacon_tx_message = NULL;
    os_modal_close();
}

static void beacon_tx_create(lv_obj_t *root)
{
    mesh_config_load(&s_beacon_tx_edit);
    s_beacon_tx_feedback_state = SVC_MESH_BEACON_IDLE;
    lv_obj_t *body = config_body_section(root, B(B_TITLE), SEC_OWN);
    lv_obj_t *left;
    lv_obj_t *right;
    s_beacon_tx_feedback = config_caption(body, "");
    lv_obj_set_hidden(s_beacon_tx_feedback, true);
    split_create(body, &left, &right);
    lv_obj_t *card = group_card(left);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_pad_row(card, 16, 0);
    s_beacon_tx_switch = telemetry_switch(card, AETHER_SYM_NODES, B(B_PERIODIC), NULL, 0);
    lv_obj_remove_event_cb(s_beacon_tx_switch, telemetry_changed);
    lv_obj_add_event_cb(s_beacon_tx_switch, beacon_tx_toggle, LV_EVENT_VALUE_CHANGED, NULL);
    s_beacon_tx_every = beacon_tx_dropdown(card, B(B_EVERY), "1 h\n3 h\n6 h\n12 h\n24 h\n48 h\n72 h");
    for (unsigned i = 0; i < MESH_BEACON_INTERVAL_COUNT; i++) {
        if (mesh_beacon_intervals_s[i] == s_beacon_tx_edit.beacon_interval_s) {
            lv_dropdown_set_selected(s_beacon_tx_every, i);
        }
    }
    card = group_card(left);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    char options[1024];
    snprintf(options, sizeof options, "%s", B(B_SELECT));
    s_beacon_tx_slot_count = 1;
    s_beacon_tx_slot_map[0] = MESH_BEACON_CHANNEL_NONE;
    uint32_t selected = 0;
    for (unsigned slot = 0; slot < MESH_CHANNEL_SLOTS; slot++) {
        if (s_beacon_tx_edit.channels[slot].enabled) {
            char name[64];
            const mesh_channel_t *ch = &s_beacon_tx_edit.channels[slot];
            snprintf(name, sizeof name, "\n%s · %s", mesh_channel_effective_name(ch),
                B(mesh_psk_kind(ch->psk, ch->psk_len) >= MESH_PSK_WEAK ? B_PRIVATE : B_PUBLIC));
            if (strlen(options) + strlen(name) >= sizeof options) {
                break;
            }
            strcat(options, name);
            if (slot == s_beacon_tx_edit.beacon_channel) {
                selected = s_beacon_tx_slot_count;
            }
            s_beacon_tx_slot_map[s_beacon_tx_slot_count++] = (uint8_t)slot;
        }
    }
    s_beacon_tx_channel = beacon_tx_dropdown(card, B(B_CHANNEL), options);
    lv_dropdown_set_selected(s_beacon_tx_channel, selected);
    s_beacon_tx_disclosure = config_caption(card, "");
    s_beacon_tx_message = config_field(card, B(B_MESSAGE), s_beacon_tx_edit.beacon_message, 60, true);
    lv_textarea_set_placeholder_text(s_beacon_tx_message, B(B_PLACEHOLDER));
    lv_obj_add_event_cb(s_beacon_tx_message, beacon_tx_message_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_beacon_tx_message, beacon_tx_message_done, LV_EVENT_DEFOCUSED, NULL);
    lv_obj_add_event_cb(s_beacon_tx_message, beacon_tx_message_done, LV_EVENT_READY, NULL);
    s_beacon_tx_bytes = config_caption(card, "");
    card = group_card(right);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    config_caption(card, B(B_PREVIEW));
    config_caption(card, s_beacon_tx_edit.long_name);
    s_beacon_tx_preview_message = config_caption(card, "");
    s_beacon_tx_preview_channel = config_caption(card, "");
    char radio[80];
    mesh_config_profile_label(&s_beacon_tx_edit, radio, sizeof radio);
    config_caption(card, radio);
    char transport[96];
    snprintf(transport, sizeof transport, B(B_TRANSPORT),
        mesh_channel_effective_name(&s_beacon_tx_edit.channels[0]));
    config_caption(right, transport);
    s_beacon_tx_send = config_button(right, AETHER_SYM_SEND, B(B_EMIT), true, beacon_tx_send_clicked, NULL);
    s_beacon_tx_runtime = config_caption(right, "");
    config_caption(right, B(B_LOCAL_NOTE));
    beacon_tx_update(NULL);
    s_beacon_tx_timer = lv_timer_create(beacon_tx_update, 500, NULL);
}

static void beacon_tx_open(lv_event_t *event)
{
    (void)event;
    /* The profile can change while My node is underneath another view. */
    mesh_beacon_t offer;
    if (!mesh_config_load(&s_beacon_tx_edit) || !mesh_beacon_offer(&s_beacon_tx_edit, 0, &offer)) {
        return;
    }
    const os_view_t view = {.on_create = beacon_tx_create, .on_destroy = beacon_tx_destroy};
    os_view_push(&view);
}
