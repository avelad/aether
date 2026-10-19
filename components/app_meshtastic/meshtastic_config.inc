/* Identity and channel actions belong to the app that uses them. Settings
 * retains the radio and position controls, with its own layout vocabulary. */
static lv_timer_t *s_own_timer;
static lv_obj_t *s_own_when;
static lv_obj_t *s_own_long, *s_own_short, *s_own_status, *s_own_bytes, *s_own_error;
static lv_obj_t *s_config_name, *s_config_error, *s_config_key, *s_config_key_area;
static lv_obj_t *s_config_key_choice, *s_config_key_note, *s_config_key_new;
static lv_obj_t *s_config_link, *s_config_link_error;
static int s_config_key_kind;
enum { CONFIG_KEY_DEFAULT, CONFIG_KEY_RANDOM, CONFIG_KEY_ENTER, CONFIG_KEY_NONE };
static const int CONFIG_KEY_LABEL[] = {N_CHAN_DEFAULT, N_CHAN_GENERATE, N_CHAN_ENTER, N_CHAN_CLEAR};

static void own_build(lv_obj_t *body);
static void config_add_create(lv_obj_t *root);

static lv_obj_t *config_caption(lv_obj_t *parent, const char *value)
{
    lv_obj_t *l = text(parent, value, &aether_font_20, C_T2);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return l;
}

/* Labels may need two lines in the 400 px landscape column. */
static lv_obj_t *config_button(lv_obj_t *parent, const char *sym, const char *label,
                               bool primary, lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = wide_button(parent, sym, label, primary, cb, data);
    lv_obj_t *l = lv_obj_get_child(b, -1);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return b;
}

static lv_obj_t *config_body_section(lv_obj_t *root, const char *title, mesh_sec_t section)
{
    lv_obj_t *body = frame(root, section, false);
    body_scrolls(body);
    lv_obj_set_style_pad_ver(body, 16, 0);
    lv_obj_set_style_pad_row(body, 16, 0);
    lv_obj_set_style_pad_top(view_title(body, title), 0, 0);
    return body;
}

static lv_obj_t *config_body(lv_obj_t *root, const char *title)
{
    return config_body_section(root, title, SEC_CHATS);
}

static lv_obj_t *config_field(lv_obj_t *parent, const char *label, const char *value,
                              size_t maximum, bool prose)
{
    lv_obj_t *c = box(parent);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 12, 0);
    config_caption(c, label);
    lv_obj_t *field = lv_textarea_create(c);
    lv_obj_set_size(field, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(field, &aether_font_26, 0);
    lv_textarea_set_one_line(field, true);
    lv_textarea_set_max_length(field, maximum);
    lv_textarea_set_text(field, value);
    os_input_bind(field);
    os_input_set_autocap(field, prose);
    return field;
}

static void config_cancel(lv_event_t *e) { (void)e; os_input_hide(); os_view_pop(); }

static void config_error(lv_obj_t *label, const char *message)
{
    lv_label_set_text(label, message);
    lv_obj_set_hidden(label, !message[0]);
}

static void config_actions(lv_obj_t *parent, const char *save, lv_event_cb_t cb)
{
    lv_obj_t *row = box(parent);
    lv_obj_set_size(row, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_t *cancel = config_button(row, NULL, N(N_CANCEL), false, config_cancel, NULL);
    lv_obj_t *apply = config_button(row, NULL, save, true, cb, NULL);
    lv_obj_set_width(cancel, 0); lv_obj_set_flex_grow(cancel, 1);
    lv_obj_set_width(apply, 0); lv_obj_set_flex_grow(apply, 1);
}

static void config_root_return(void)
{
    os_input_hide();
    while (os_view_depth() > 1) os_view_pop();
}

static void own_status_when(lv_timer_t *timer)
{
    (void)timer;
    if (!s_own_when) return;
    svc_mesh_status_info_t in;
    svc_mesh_status_info(&in);
    char a[16], b[16], value[128] = "";
    if (!in.on_air) snprintf(value, sizeof value, "%s", N(N_STATUS_OFF));
    else if (in.pending) snprintf(value, sizeof value, "%s", N(N_STATUS_SENDING));
    else if (in.sent && in.next_s) {
        svc_mesh_fmt_span(a, sizeof a, in.ago_s);
        svc_mesh_fmt_span(b, sizeof b, in.next_s);
        snprintf(value, sizeof value, N(N_STATUS_SENT), a, b);
    } else if (in.sent) {
        svc_mesh_fmt_span(a, sizeof a, in.ago_s);
        snprintf(value, sizeof value, N(N_STATUS_SENT_ONLY), a);
    } else if (in.next_s) {
        svc_mesh_fmt_span(b, sizeof b, in.next_s);
        snprintf(value, sizeof value, N(N_STATUS_FIRST), b);
    }
    lv_label_set_text(s_own_when, value);
    lv_obj_set_hidden(s_own_when, !value[0]);
}

static void own_deleted(lv_event_t *e)
{
    (void)e;
    if (s_own_timer) lv_timer_delete(s_own_timer);
    s_own_timer = NULL;
    s_own_when = NULL;
}

static void own_editor_deleted(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    s_own_long = s_own_short = s_own_status = s_own_bytes = s_own_error = NULL;
}

static void own_status_changed(lv_event_t *e)
{
    (void)e;
    if (!s_own_status || !s_own_bytes) return;
    const char *value = lv_textarea_get_text(s_own_status);
    size_t size = strlen(value);
    if (size >= MESH_STATUS_MAX) {
        char cut[MESH_STATUS_MAX];
        size = sizeof cut - 1;
        while (size && ((unsigned char)value[size] & 0xc0u) == 0x80u) size--;
        memcpy(cut, value, size); cut[size] = '\0';
        lv_textarea_set_text(s_own_status, cut);
        return;
    }
    char count[40];
    snprintf(count, sizeof count, N(N_STATUS_BYTES), (unsigned)size);
    lv_label_set_text(s_own_bytes, count);
}

/* Explicit Save keeps a draft off the air. Reload first so editing identity
 * cannot overwrite a channel imported or a radio preference changed meanwhile. */
static void own_save(lv_event_t *e)
{
    (void)e;
    if (!s_own_long || !s_own_short || !s_own_status) return;
    const char *ln = lv_textarea_get_text(s_own_long);
    const char *sn = lv_textarea_get_text(s_own_short);
    if (!ln[0] || strlen(ln) >= MESH_LONG_NAME_MAX ||
        strlen(sn) < 2 || strlen(sn) >= MESH_SHORT_NAME_MAX) {
        config_error(s_own_error, N(N_NAME_BAD));
        return;
    }
    mesh_config_t next;
    mesh_config_load(&next);
    const bool names_changed = strcmp(next.long_name, ln) || strcmp(next.short_name, sn);
    char previous[MESH_STATUS_MAX];
    snprintf(previous, sizeof previous, "%s", next.status);
    snprintf(next.long_name, sizeof next.long_name, "%s", ln);
    snprintf(next.short_name, sizeof next.short_name, "%s", sn);
    mesh_config_set_status(&next, lv_textarea_get_text(s_own_status));
    if (!mesh_config_save(&next)) {
        config_error(s_own_error, N(N_CHAN_SAVE_ERROR));
        return;
    }
    if (names_changed) svc_mesh_reconfigure();
    if (strcmp(previous, next.status)) svc_mesh_set_status(next.status);
    os_input_hide();
    os_view_pop();

}

static void own_editor_create(lv_obj_t *root)
{
    lv_obj_add_event_cb(root, own_editor_deleted, LV_EVENT_DELETE, NULL);
    mesh_config_t cfg;
    mesh_config_load(&cfg);
    lv_obj_t *body = config_body_section(root, N(N_EDIT_TITLE), SEC_OWN), *left, *right;
    split_create(body, &left, &right);
    s_own_long = config_field(left, N(N_LONG), cfg.long_name, MESH_LONG_NAME_MAX - 1, true);
    s_own_short = config_field(left, N(N_SHORT), cfg.short_name, MESH_SHORT_NAME_MAX - 1, true);
    s_own_status = config_field(right, N(N_STATUS), cfg.status, MESH_STATUS_MAX - 1, true);
    s_own_bytes = config_caption(right, "");
    lv_obj_add_event_cb(s_own_status, own_status_changed, LV_EVENT_VALUE_CHANGED, NULL);
    own_status_changed(NULL);
    s_own_error = config_caption(right, "");
    lv_obj_set_hidden(s_own_error, true);
    lv_obj_set_style_text_color(s_own_error, lv_color_hex(C_BAD), 0);
    config_caption(body, N(N_NAME_NOTE));
    config_actions(right, N(N_SAVE), own_save);
}

static void own_edit_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = own_editor_create};
    os_view_push(&v);
}

static void config_add_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = config_add_create};
    os_view_push(&v);
}

static void own_layout(lv_event_t *e)
{
    lv_obj_t *body = lv_event_get_target(e);
    const bool wide = screen_wide();
    lv_obj_set_style_pad_row(body, wide ? 16 : 24, 0);
    lv_obj_set_style_pad_bottom(body, wide ? 8 : 24, 0);
    lv_obj_t *title = lv_obj_get_child(body, 0);
    if (title) lv_obj_set_style_pad_top(title, wide ? 0 : 24, 0);
}

static void own_build(lv_obj_t *parent)
{
    lv_obj_t *body = box(parent);
    lv_obj_set_size(body, LV_PCT(100), 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, 24, 0);
    lv_obj_set_style_pad_bottom(body, 24, 0);
    body_scrolls(body);
    lv_obj_add_event_cb(body, own_deleted, LV_EVENT_DELETE, NULL);
    mesh_config_t cfg;
    mesh_config_load(&cfg);
    lv_obj_t *left, *right;
    view_title(body, N(N_MY_NODE));
    split_create(body, &left, &right);
    lv_obj_t *card = group_card(left);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_pad_row(card, 16, 0);
    lv_obj_t *name = text(card, cfg.long_name, &aether_font_32, C_T1);
    lv_obj_set_width(name, LV_PCT(100));
    os_ui_label_scroll_circular(name);
    char identity[80];
    snprintf(identity, sizeof identity, "%s · !%08x", cfg.short_name, (unsigned)cfg.node_num);
    config_caption(card, identity);
    if (cfg.status[0]) {
        lv_obj_t *status = text(card, cfg.status, &aether_font_26, C_T1);
        lv_obj_set_width(status, LV_PCT(100));
        lv_label_set_long_mode(status, LV_LABEL_LONG_MODE_WRAP);
        s_own_when = config_caption(card, "");
        own_status_when(NULL);
        s_own_timer = lv_timer_create(own_status_when, 2000, NULL);
    }
    config_button(left, NULL, N(N_EDIT_NODE), false, own_edit_open, NULL);
    card = group_card(right);
    char radio[64], count[48];
    const mesh_region_t *region = mesh_region_by_code(cfg.region);
    snprintf(radio, sizeof radio, "%s · %s", mesh_config_display_name(&cfg),
             region ? region->name : "");
    info_row(card, AETHER_SYM_NODES, N(N_RADIO), radio, C_T1, NULL);
    unsigned enabled = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) enabled += cfg.channels[i].enabled;
    snprintf(count, sizeof count, N(N_CHAN_COUNT), enabled, (unsigned)MESH_CHANNEL_SLOTS);
    info_row(card, AETHER_SYM_TAG, N(N_CHANS), count, C_T1, config_add_open);
    info_row(card, AETHER_SYM_PIN, N(N_LOCATION),
             N(cfg.position_enabled ? N_POSITION_ON : N_POSITION_OFF), C_T1, NULL);
    config_button(right, AETHER_SYM_SETTINGS, M(M_CH_SETTINGS), false, chan_settings_cb, NULL);
    lv_obj_add_event_cb(body, own_layout, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_send_event(body, LV_EVENT_SIZE_CHANGED, NULL);
}

static void config_channel_heading(lv_obj_t *body)
{
    lv_obj_t *row = box(body);
    lv_obj_set_size(row, LV_PCT(100), 88);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(row, M(M_CHANNELS), &aether_font_20, C_T3);
    lv_obj_t *button = tool_button(row, AETHER_SYM_ADD, N(N_ADD), false, C_ACC_TXT, config_add_open);
    lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(button, 16, 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(button); i++)
        lv_obj_set_style_text_color(lv_obj_get_child(button, i), lv_color_hex(C_ACC_TXT), 0);
}

static void config_key_generate(lv_event_t *e)
{
    (void)e;
    uint8_t key[32];
    char encoded[45];
    esp_fill_random(key, sizeof key);
    mesh_config_psk_format(key, sizeof key, encoded, sizeof encoded);
    lv_textarea_set_text(s_config_key, encoded);
    config_error(s_config_error, "");
}

static void config_key_refresh(void)
{
    lv_label_set_text(s_config_key_choice, N(CONFIG_KEY_LABEL[s_config_key_kind]));
    static const int note[] = {N_CHAN_DEFAULT_NOTE, N_CHAN_GENERATE_NOTE,
                               N_CHAN_ENTER_NOTE, N_CHAN_CLEAR_NOTE};
    lv_label_set_text(s_config_key_note, N(note[s_config_key_kind]));
    const bool editable = s_config_key_kind == CONFIG_KEY_RANDOM || s_config_key_kind == CONFIG_KEY_ENTER;
    lv_obj_set_hidden(s_config_key_area, !editable);
    lv_obj_set_hidden(s_config_key_new, s_config_key_kind != CONFIG_KEY_RANDOM);
}

static void config_key_pick(lv_event_t *e)
{
    s_config_key_kind = (int)(intptr_t)lv_event_get_user_data(e);
    os_modal_close();
    os_input_hide();
    if (s_config_key_kind == CONFIG_KEY_RANDOM) config_key_generate(NULL);
    config_key_refresh();
    config_error(s_config_error, "");
}

static void config_key_options(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    lv_obj_t *sheet = os_modal_open(OS_MODAL_SHEET);
    config_caption(sheet, N(N_CHAN_KEY));
    for (int i = 0; i < 4; i++)
        config_button(sheet, i == s_config_key_kind ? AETHER_SYM_CHECK : NULL,
                      N(CONFIG_KEY_LABEL[i]), i == s_config_key_kind, config_key_pick, (void *)(intptr_t)i);
}

static void config_key_paste(lv_event_t *e)
{
    (void)e;
    if (s_config_key) lv_textarea_set_text(s_config_key, os_clipboard_get());
    config_error(s_config_error, "");
}

static void config_editor_deleted(lv_event_t *e)
{
    (void)e; os_input_hide();
    os_modal_close();
    s_config_name = s_config_error = s_config_key = s_config_key_area = NULL;
    s_config_key_choice = s_config_key_note = s_config_key_new = NULL;
}

static void config_channel_save(lv_event_t *e)
{
    (void)e;
    if (!s_config_name) return;
    mesh_config_t next;
    mesh_config_load(&next);
    const char *name = lv_textarea_get_text(s_config_name);
    bool valid = name[0] && strlen(name) < MESH_CHANNEL_NAME_MAX;
    int slot = -1;
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        if (next.channels[i].enabled && !strcmp(next.channels[i].name, name)) valid = false;
        if (!next.channels[i].enabled && slot < 0) slot = i;
    }
    if (next.channels[0].enabled && !strcmp(mesh_channel_effective_name(&next.channels[0]), name)) valid = false;
    if (!valid || slot < 0) {
        config_error(s_config_error, N(slot < 0 ? N_CHAN_FULL : N_CHAN_NAME_ERROR));
        return;
    }
    mesh_channel_t *channel = &next.channels[slot];
    memset(channel, 0, sizeof *channel);
    snprintf(channel->name, sizeof channel->name, "%s", name);
    if (s_config_key_kind == CONFIG_KEY_DEFAULT) { channel->psk[0] = 1; channel->psk_len = 1; }
    else if (s_config_key_kind != CONFIG_KEY_NONE) {
        const int count = mesh_config_psk_parse(lv_textarea_get_text(s_config_key), channel->psk);
        if (count < 0) {
            config_error(s_config_error, N(N_CHAN_KEY_ERROR));
            return;
        }
        channel->psk_len = (size_t)count;
    }
    channel->enabled = true;
    mesh_config_reprepare(&next);
    if (!mesh_config_save(&next)) {
        config_error(s_config_error, N(N_CHAN_SAVE_ERROR));
        return;
    }
    svc_mesh_reconfigure();
    config_root_return();
}

static void config_channel_create(lv_obj_t *root)
{
    lv_obj_add_event_cb(root, config_editor_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_t *body = frame(root, SEC_CHATS, false), *left, *right;
    lv_obj_set_style_pad_ver(body, 16, 0);
    lv_obj_set_style_pad_row(body, 16, 0);
    lv_obj_set_style_pad_top(view_title(body, N(N_CHAN_CREATE)), 0, 0);
    /* Keep Save/Cancel below the form in both orientations. Only the fields
     * scroll, so finishing or discarding never depends on finding the footer. */
    lv_obj_t *form = box(body);
    lv_obj_set_size(form, LV_PCT(100), 0);
    lv_obj_set_flex_grow(form, 1);
    body_scrolls(form);
    split_create(form, &left, &right);
    s_config_name = config_field(left, N(N_CHAN_NAME), "", MESH_CHANNEL_NAME_MAX - 1, true);
    config_caption(left, N(N_CHAN_NEW_NOTE));
    config_caption(right, N(N_CHAN_KEY));
    lv_obj_t *choice = config_button(right, NULL, "", false, config_key_options, NULL);
    s_config_key_choice = lv_obj_get_child(choice, -1);
    lv_obj_set_style_text_align(s_config_key_choice, LV_TEXT_ALIGN_LEFT, 0);
    glyph(choice, AETHER_SYM_CHEVRON, &aether_icons_28, C_T2);
    s_config_key_note = config_caption(left, "");
    s_config_key_area = box(right);
    lv_obj_set_size(s_config_key_area, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_config_key_area, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_config_key_area, 16, 0);
    s_config_key = config_field(s_config_key_area, N(N_CHAN_KEY_VALUE), "", 96, false);
    lv_textarea_set_placeholder_text(s_config_key, N(N_CHAN_KEY_HINT));
    lv_obj_t *tools = box(s_config_key_area);
    lv_obj_set_size(tools, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(tools, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(tools, 16, 0);
    lv_obj_t *paste = config_button(tools, NULL, N(N_CHAN_PASTE_KEY), false, config_key_paste, NULL);
    lv_obj_set_width(paste, 0); lv_obj_set_flex_grow(paste, 1);
    s_config_key_new = config_button(tools, NULL, N(N_CHAN_REGENERATE), false, config_key_generate, NULL);
    lv_obj_set_width(s_config_key_new, 0); lv_obj_set_flex_grow(s_config_key_new, 1);
    s_config_error = config_caption(body, "");
    lv_obj_set_hidden(s_config_error, true);
    lv_obj_set_style_text_color(s_config_error, lv_color_hex(C_BAD), 0);
    config_actions(body, N(N_CHAN_SAVE), config_channel_save);
    s_config_key_kind = CONFIG_KEY_DEFAULT;
    config_key_refresh();
}

static void config_create_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = config_channel_create};
    os_view_push(&v);
}

static void config_link_deleted(lv_event_t *e)
{
    (void)e; os_input_hide(); s_config_link = s_config_link_error = NULL;
}

static void config_join_done(void) { config_root_return(); }

static void config_link_preview(lv_event_t *e)
{
    (void)e;
    if (!s_config_link) return;
    const char *value = lv_textarea_get_text(s_config_link);
    mesh_url_t parsed;
    if (!mesh_url_decode(value, &parsed) || !parsed.channel_count) {
        config_error(s_config_link_error, N(N_CHAN_INVALID));
        return;
    }
    os_input_hide();
    os_codeinfo_show_mesh(value, config_join_done);
}

static void config_link_paste(lv_event_t *e)
{
    (void)e;
    if (s_config_link) {
        lv_textarea_set_text(s_config_link, os_clipboard_get());
        config_error(s_config_link_error, "");
    }
}

static void config_link_focus(lv_event_t *e)
{
    (void)e;
    if (s_config_link) os_input_focus(s_config_link);
}

static void config_link_create(lv_obj_t *root)
{
    lv_obj_add_event_cb(root, config_link_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_t *body = config_body(root, N(N_CHAN_LINK)), *left, *right;
    split_create(body, &left, &right);
    config_caption(left, N(N_CHAN_LINK_NOTE));
    config_button(left, NULL, N(N_CHAN_LINK), false, config_link_focus, NULL);
    s_config_link_error = config_caption(left, "");
    lv_obj_set_hidden(s_config_link_error, true);
    lv_obj_set_style_text_color(s_config_link_error, lv_color_hex(C_BAD), 0);
    s_config_link = config_field(right, N(N_CHAN_LINK), "", MESH_URL_MAX - 1, false);
    lv_textarea_set_placeholder_text(s_config_link, "https://meshtastic.org/e/#...");
    config_button(right, NULL, N(N_CHAN_PASTE), false, config_link_paste, NULL);
    config_button(right, NULL, N(N_CHAN_PREVIEW), true, config_link_preview, NULL);
    config_button(left, NULL, N(N_CANCEL), false, config_cancel, NULL);
}

static void config_link_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = config_link_create};
    os_view_push(&v);
}

static void config_scan(lv_event_t *e) { (void)e; os_input_hide(); os_app_open("camera"); }

static void config_share_do(lv_event_t *e)
{
    const bool add = (intptr_t)lv_event_get_user_data(e) != 0;
    mesh_config_t cfg;
    mesh_config_load(&cfg);
    char url[MESH_URL_MAX];
    if (!mesh_url_encode(&cfg, add, url, sizeof url)) return;
    os_modal_close();
    os_codeview_show(url, N(N_SHARE), mesh_channel_effective_name(&cfg.channels[0]));
}

static void config_share(lv_event_t *e)
{
    (void)e;
    lv_obj_t *sheet = os_modal_open(OS_MODAL_SHEET);
    config_button(sheet, NULL, N(N_SHARE_ADD), false, config_share_do, (void *)(intptr_t)1);
    config_button(sheet, NULL, N(N_SHARE_RADIO), false, config_share_do, NULL);
}

static void config_add_create(lv_obj_t *root)
{
    mesh_config_t cfg;
    mesh_config_load(&cfg);
    lv_obj_t *body = config_body(root, N(N_ADD_CHANNEL)), *left, *right;
    split_create(body, &left, &right);
    config_button(left, AETHER_SYM_QR, N(N_CHAN_SCAN), false, config_scan, NULL);
    config_button(left, NULL, N(N_CHAN_LINK), false, config_link_open, NULL);
    lv_obj_t *create = config_button(right, NULL, N(N_CHAN_CREATE), true, config_create_open, NULL);
    unsigned count = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) count += cfg.channels[i].enabled;
    char summary[80];
    snprintf(summary, sizeof summary, N(N_CHAN_COUNT), count, (unsigned)MESH_CHANNEL_SLOTS);
    config_caption(right, summary);
    if (count == MESH_CHANNEL_SLOTS) {
        lv_obj_add_state(create, LV_STATE_DISABLED);
        config_caption(right, N(N_CHAN_FULL));
    }
    config_button(right, NULL, N(N_SHARE_CONFIG), false, config_share, NULL);
}
