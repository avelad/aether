/* Identity, channel and position controls belong to the app that uses them.
 * Settings keeps the Meshtastic radio configuration. */
static lv_timer_t *s_own_timer, *s_interval_timer;
static lv_obj_t *s_own_when;
static lv_obj_t *s_own_policy, *s_config_aead;
static lv_obj_t *s_own_long, *s_own_short, *s_own_status, *s_own_bytes, *s_own_error;
static lv_obj_t *s_own_position_state;
static lv_obj_t *s_own_telemetry_state;
static lv_obj_t *s_telemetry_share, *s_telemetry_every, *s_telemetry_note, *s_telemetry_error;
static lv_obj_t *s_telemetry_fields[6];
static lv_obj_t *s_telemetry_effective, *s_position_effective;
EXT_RAM_BSS_ATTR static mesh_config_t s_telemetry_cfg;
static lv_obj_t *s_config_name, *s_config_error, *s_config_key, *s_config_key_area;
static lv_obj_t *s_config_key_choice, *s_config_key_note, *s_config_key_new;
static lv_obj_t *s_config_link, *s_config_link_error;
static lv_obj_t *s_position_share, *s_position_status, *s_position_precision;
static lv_obj_t *s_position_every, *s_position_smart, *s_position_distance, *s_position_error;
EXT_RAM_BSS_ATTR static mesh_config_t s_position_cfg;
static int s_config_key_kind;
enum { CONFIG_KEY_DEFAULT, CONFIG_KEY_RANDOM, CONFIG_KEY_ENTER, CONFIG_KEY_NONE };
static const int CONFIG_KEY_LABEL[] = {N_CHAN_DEFAULT, N_CHAN_GENERATE, N_CHAN_ENTER, N_CHAN_CLEAR};

static const uint16_t POSITION_EVERY_S[] = {900, 1800, 3600, 7200, 14400};
static const uint16_t POSITION_DISTANCE_M[] = {50, 100, 250, 500, 1000};
static const uint8_t POSITION_PRECISION_BITS[] = {11, 12, 13, 14, 15, 16, 19, 32};
#define POSITION_EVERY_COUNT ((int)(sizeof POSITION_EVERY_S / sizeof *POSITION_EVERY_S))
#define POSITION_DISTANCE_COUNT ((int)(sizeof POSITION_DISTANCE_M / sizeof *POSITION_DISTANCE_M))
#define POSITION_PRECISION_COUNT ((int)(sizeof POSITION_PRECISION_BITS / sizeof *POSITION_PRECISION_BITS))

static lv_obj_t *s_own_beacon_state;
static void beacon_tx_open(lv_event_t *e);
static void beacon_tx_summary(const mesh_config_t *cfg, char *out, size_t cap);
static void own_build(lv_obj_t *body);
static void config_add_create(lv_obj_t *root);
static void location_create(lv_obj_t *root);
static void location_open(lv_event_t *e);
static lv_obj_t *config_caption(lv_obj_t *parent, const char *value);
static lv_obj_t *config_body_section(lv_obj_t *root, const char *title, mesh_sec_t section);
static lv_obj_t *position_dropdown_row(lv_obj_t *card, const char *sym,
                                      const char *label, lv_event_cb_t callback);
static void position_dropdown_options(lv_obj_t *dd, const char *options);

static const uint8_t TELEMETRY_BITS[] = {
    MESH_TELEM_BATTERY, MESH_TELEM_VOLTAGE, MESH_TELEM_CHANNEL,
    MESH_TELEM_AIRTIME, MESH_TELEM_UPTIME, MESH_TELEM_CURRENT,
};
static const int TELEMETRY_LABELS[] = {
    N_TELEM_BATTERY, N_TELEM_VOLTAGE, N_TELEM_CHANNEL,
    N_TELEM_AIRTIME, N_TELEM_UPTIME, N_TELEM_CURRENT,
};

static void telemetry_summary(const mesh_config_t *cfg, char *out, size_t cap)
{
    if (!cfg->telemetry_enabled) snprintf(out, cap, "%s", N(N_TELEM_OFF));
    else if (!cfg->telemetry_fields) snprintf(out, cap, "%s", N(N_TELEM_EMPTY));
    else {
        char interval[32];
        svc_mesh_fmt_span(interval, sizeof interval, cfg->telemetry_interval_s);
        snprintf(out, cap, N(N_TELEM_EVERY), interval);
    }
}

static void effective_interval_label(lv_obj_t *label, bool enabled, uint32_t base)
{
    if (!label) return;
    char span[40], line[128];
    if (enabled) svc_mesh_fmt_span(span, sizeof span, svc_mesh_effective_interval(base));
    else snprintf(span, sizeof span, "—");
    snprintf(line, sizeof line, "%s: %s", N(N_EFFECTIVE_INTERVAL), span);
    lv_label_set_text(label, line);
}
static void interval_tick(lv_timer_t *timer)
{
    (void)timer;
    effective_interval_label(s_telemetry_effective, s_telemetry_cfg.telemetry_enabled, s_telemetry_cfg.telemetry_interval_s);
    effective_interval_label(s_position_effective, s_position_cfg.position_enabled, s_position_cfg.position_interval_s);
}
static void interval_timer_start(void)
{
    if (s_interval_timer) lv_timer_delete(s_interval_timer);
    s_interval_timer = lv_timer_create(interval_tick, 1000, NULL);
}
static void interval_timer_stop(void)
{
    if (s_interval_timer) lv_timer_delete(s_interval_timer);
    s_interval_timer = NULL;
}
static void telemetry_refresh(void)
{
    const bool enabled = s_telemetry_cfg.telemetry_enabled;
    effective_interval_label(s_telemetry_effective, enabled, s_telemetry_cfg.telemetry_interval_s);
    if (enabled) lv_obj_add_state(s_telemetry_share, LV_STATE_CHECKED);
    else lv_obj_remove_state(s_telemetry_share, LV_STATE_CHECKED);
    unsigned selected = 1;
    for (unsigned i = 0; i < MESH_TELEMETRY_INTERVAL_COUNT; i++)
        if (mesh_telemetry_intervals_s[i] == s_telemetry_cfg.telemetry_interval_s) selected = i;
    lv_dropdown_set_selected(s_telemetry_every, selected);
    if (enabled) lv_obj_remove_state(s_telemetry_every, LV_STATE_DISABLED);
    else lv_obj_add_state(s_telemetry_every, LV_STATE_DISABLED);
    for (unsigned i = 0; i < 6; i++) {
        lv_obj_t *sw = s_telemetry_fields[i], *row = lv_obj_get_parent(sw);
        if (s_telemetry_cfg.telemetry_fields & TELEMETRY_BITS[i]) lv_obj_add_state(sw, LV_STATE_CHECKED);
        else lv_obj_remove_state(sw, LV_STATE_CHECKED);
        if (enabled) { lv_obj_remove_state(sw, LV_STATE_DISABLED); lv_obj_remove_state(row, LV_STATE_DISABLED); }
        else { lv_obj_add_state(sw, LV_STATE_DISABLED); lv_obj_add_state(row, LV_STATE_DISABLED); }
    }
    lv_label_set_text(s_telemetry_note, N(enabled && !s_telemetry_cfg.telemetry_fields
        ? N_TELEM_EMPTY_NOTE : N_TELEM_RECEIVE_NOTE));
    if (s_own_telemetry_state) {
        char summary[96];
        telemetry_summary(&s_telemetry_cfg, summary, sizeof summary);
        lv_label_set_text(s_own_telemetry_state, summary);
    }
}

static void telemetry_changed(lv_event_t *e)
{
    mesh_config_t next;
    mesh_config_load(&next);
    lv_obj_t *control = lv_event_get_target(e);
    const uintptr_t bit = (uintptr_t)lv_event_get_user_data(e);
    if (control == s_telemetry_share)
        next.telemetry_enabled = lv_obj_has_state(control, LV_STATE_CHECKED);
    else if (control == s_telemetry_every) {
        const uint32_t index = lv_dropdown_get_selected(control);
        if (index >= MESH_TELEMETRY_INTERVAL_COUNT) return;
        next.telemetry_interval_s = mesh_telemetry_intervals_s[index];
    } else if (lv_obj_has_state(control, LV_STATE_CHECKED)) next.telemetry_fields |= (uint8_t)bit;
    else next.telemetry_fields &= (uint8_t)~bit;
    if (!mesh_config_save(&next)) {
        lv_label_set_text(s_telemetry_error, N(N_TELEM_SAVE_ERROR));
        lv_obj_set_hidden(s_telemetry_error, false);
    } else {
        s_telemetry_cfg = s_cfg = next;
        svc_mesh_telemetry_configure(&next);
        lv_obj_set_hidden(s_telemetry_error, true);
    }
    telemetry_refresh();
}

static void telemetry_row_clicked(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_user_data(e);
    if (lv_obj_has_state(sw, LV_STATE_DISABLED)) return;
    if (lv_obj_has_state(sw, LV_STATE_CHECKED)) lv_obj_remove_state(sw, LV_STATE_CHECKED);
    else lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}

static lv_obj_t *telemetry_switch(lv_obj_t *card, const char *sym, const char *label,
                                  const char *note, uint8_t bit)
{
    lv_obj_t *row = info_row(card, sym, label, note, C_T1, NULL);
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(row, 16, 0);
    lv_obj_t *middle = lv_obj_get_child(row, 1);
    for (uint32_t i = 0; i < lv_obj_get_child_count(middle); i++)
        lv_label_set_long_mode(lv_obj_get_child(middle, i), LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 88, 48);
    lv_obj_set_ext_click_area(sw, 20);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, telemetry_changed, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)bit);
    lv_obj_set_clickable(row, true);
    lv_obj_add_event_cb(row, telemetry_row_clicked, LV_EVENT_CLICKED, sw);
    return sw;
}

static void telemetry_detail_destroy(void)
{
    interval_timer_stop();
    s_telemetry_share = s_telemetry_every = s_telemetry_note = s_telemetry_error = NULL;
    s_telemetry_effective = NULL;
    memset(s_telemetry_fields, 0, sizeof s_telemetry_fields);
}

static void telemetry_create(lv_obj_t *root)
{
    mesh_config_load(&s_telemetry_cfg);
    lv_obj_t *body = config_body_section(root, N(N_TELEMETRY), SEC_OWN), *left, *right;
    split_create(body, &left, &right);
    lv_obj_t *card = group_card(left);
    s_telemetry_share = telemetry_switch(card, AETHER_SYM_NODES, N(N_TELEM_SHARE), NULL, 0);
    card = group_card(left);
    s_telemetry_every = position_dropdown_row(card, AETHER_SYM_CLOCK, N(N_POS_EVERY), telemetry_changed);
    position_dropdown_options(s_telemetry_every, "15 min\n30 min\n1 h\n2 h\n4 h\n6 h\n12 h\n24 h");
    s_telemetry_effective = config_caption(left, "");
    config_caption(left, N(N_EFFECTIVE_NOTE));
    s_telemetry_note = config_caption(left, "");
    config_caption(left, N(N_TELEM_UNAVAILABLE));
    config_caption(right, N(N_TELEM_FIELDS));
    card = group_card(right);
    const char *symbols[] = {AETHER_SYM_BATTERY, AETHER_SYM_PLUG, AETHER_SYM_NODES,
                            AETHER_SYM_NODES, AETHER_SYM_CLOCK, AETHER_SYM_BATT_CHG};
    for (unsigned i = 0; i < 6; i++)
        s_telemetry_fields[i] = telemetry_switch(card, symbols[i], N(TELEMETRY_LABELS[i]),
            i == 5 ? N(N_TELEM_CURRENT_NOTE) : NULL, TELEMETRY_BITS[i]);
    s_telemetry_error = config_caption(left, "");
    lv_obj_set_style_text_color(s_telemetry_error, lv_color_hex(C_BAD), 0);
    lv_obj_set_hidden(s_telemetry_error, true);
    telemetry_refresh();
    interval_timer_start();
}

static void telemetry_open(lv_event_t *e)
{
    (void)e;
    const os_view_t view = {.on_create = telemetry_create, .on_destroy = telemetry_detail_destroy};
    os_view_push(&view);
}

static uint32_t position_every_index(uint16_t seconds)
{
    for (int i = 0; i < POSITION_EVERY_COUNT; i++)
        if (POSITION_EVERY_S[i] == seconds) return (uint32_t)i;
    return 3;
}

static uint32_t position_distance_index(uint16_t metres)
{
    for (int i = 0; i < POSITION_DISTANCE_COUNT; i++)
        if (POSITION_DISTANCE_M[i] == metres) return (uint32_t)i;
    return 1;
}

static uint32_t position_precision_index(uint8_t bits)
{
    for (int i = 0; i < POSITION_PRECISION_COUNT; i++)
        if (POSITION_PRECISION_BITS[i] == bits) return (uint32_t)i;
    return 0;
}

static void position_precision_label(char *out, size_t cap, uint8_t bits)
{
    if (bits >= MESH_POS_PRECISION_EXACT) {
        snprintf(out, cap, "%s", N(N_POS_EXACT));
        return;
    }
    const uint64_t cm = mesh_position_bucket_cm(bits);
    const uint32_t metres = (uint32_t)(cm / 100u);
    if (metres >= 1000) snprintf(out, cap, "~%u km", (unsigned)((metres + 500) / 1000));
    else               snprintf(out, cap, "~%u m", (unsigned)metres);
}

/* Dropdowns live in a detail view that can be narrower than the view they
 * cover. Fit the opened list after LVGL has positioned it, and measure the
 * closed control from its localized options so its arrow cannot cover text. */
static void position_dropdown_fit(void *p)
{
    lv_obj_t *list = (lv_obj_t *)p;
    if (list == NULL || !lv_obj_is_in_widget_tree(list)) return;
    lv_obj_update_layout(list);
    const int32_t width = lv_display_get_horizontal_resolution(NULL);
    const int32_t margin = 8;
    int32_t list_width = lv_obj_get_width(list);
    if (list_width > width - 2 * margin) {
        list_width = width - 2 * margin;
        lv_obj_set_width(list, list_width);
        lv_obj_update_layout(list);
    }
    int32_t x = lv_obj_get_x(list);
    if (x + list_width > width - margin) x = width - margin - list_width;
    if (x < margin) x = margin;
    lv_obj_set_x(list, x);
}

static void position_dropdown_ready(lv_event_t *e)
{
    lv_async_call(position_dropdown_fit, lv_dropdown_get_list(lv_event_get_target(e)));
}

static void position_dropdown_options(lv_obj_t *dd, const char *options)
{
    lv_dropdown_set_options(dd, options);
    if (options == NULL) return;

    lv_obj_t *probe = lv_label_create(lv_obj_get_parent(dd));
    lv_obj_set_hidden(probe, true);
    lv_obj_set_style_text_font(probe, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_width(probe, LV_SIZE_CONTENT);

    int32_t widest = 0;
    const char *p = options;
    while (*p) {
        const char *newline = strchr(p, '\n');
        const size_t length = newline ? (size_t)(newline - p) : strlen(p);
        char option[48];
        const size_t count = length < sizeof option - 1 ? length : sizeof option - 1;
        memcpy(option, p, count);
        option[count] = '\0';
        lv_label_set_text(probe, option);
        lv_obj_update_layout(probe);
        const int32_t measured = lv_obj_get_width(probe);
        if (measured > widest) widest = measured;
        if (newline == NULL) break;
        p = newline + 1;
    }
    lv_label_set_text(probe, LV_SYMBOL_DOWN);
    lv_obj_update_layout(probe);
    const int32_t arrow = lv_obj_get_width(probe);
    lv_obj_delete(probe);

    const int32_t padding = lv_obj_get_style_pad_left(dd, LV_PART_MAIN) +
                            lv_obj_get_style_pad_right(dd, LV_PART_MAIN);
    int32_t desired = widest + arrow + 12 + padding;
    const int32_t limit = lv_display_get_horizontal_resolution(NULL) / 2;
    if (desired > limit) desired = limit;
    if (desired > lv_obj_get_width(dd)) lv_obj_set_width(dd, desired);
}

static void position_refresh(void)
{
    const bool enabled = s_position_cfg.position_enabled;
    effective_interval_label(s_position_effective, enabled, s_position_cfg.position_interval_s);
    if (s_position_status)
        lv_label_set_text(s_position_status, N(enabled ? N_POSITION_ON : N_POSITION_OFF));
    if (s_own_position_state)
        lv_label_set_text(s_own_position_state, N(enabled ? N_POSITION_ON : N_POSITION_OFF));
    if (s_position_share) {
        if (enabled) lv_obj_add_state(s_position_share, LV_STATE_CHECKED);
        else         lv_obj_remove_state(s_position_share, LV_STATE_CHECKED);
    }
    if (s_position_precision) {
        lv_dropdown_set_selected(s_position_precision,
                                 position_precision_index(mesh_channel_position_precision(&s_position_cfg.channels[0], s_position_cfg.position_precision)));
        if (enabled) lv_obj_remove_state(s_position_precision, LV_STATE_DISABLED);
        else         lv_obj_add_state(s_position_precision, LV_STATE_DISABLED);
    }
    if (s_position_every) {
        lv_dropdown_set_selected(s_position_every,
                                 position_every_index(s_position_cfg.position_interval_s));
        if (enabled) lv_obj_remove_state(s_position_every, LV_STATE_DISABLED);
        else         lv_obj_add_state(s_position_every, LV_STATE_DISABLED);
    }
    if (s_position_smart) {
        if (s_position_cfg.position_smart) lv_obj_add_state(s_position_smart, LV_STATE_CHECKED);
        else                               lv_obj_remove_state(s_position_smart, LV_STATE_CHECKED);
        if (enabled) lv_obj_remove_state(s_position_smart, LV_STATE_DISABLED);
        else         lv_obj_add_state(s_position_smart, LV_STATE_DISABLED);
    }
    if (s_position_distance) {
        lv_dropdown_set_selected(s_position_distance,
                                 position_distance_index(s_position_cfg.position_min_distance_m));
        if (enabled && s_position_cfg.position_smart)
            lv_obj_remove_state(s_position_distance, LV_STATE_DISABLED);
        else
            lv_obj_add_state(s_position_distance, LV_STATE_DISABLED);
    }
}

static void position_save(mesh_config_t *next)
{
    if (!mesh_config_save(next)) {
        if (s_position_error) {
            lv_label_set_text(s_position_error, N(N_POS_SAVE_ERROR));
            lv_obj_set_hidden(s_position_error, false);
        }
        position_refresh();
        return;
    }
    s_position_cfg = *next;
    s_cfg = *next;
    svc_mesh_reconfigure();
    if (s_position_error) lv_obj_set_hidden(s_position_error, true);
    position_refresh();
}

static void position_share_cb(lv_event_t *e)
{
    mesh_config_t next;
    mesh_config_load(&next);
    next.position_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (next.position_enabled && next.position_precision == MESH_POS_PRECISION_OFF)
        next.position_precision = POSITION_PRECISION_BITS[0];
    position_save(&next);
}

static void position_precision_cb(lv_event_t *e)
{
    const uint32_t index = lv_dropdown_get_selected(lv_event_get_target(e));
    if (index >= (uint32_t)POSITION_PRECISION_COUNT) return;
    mesh_config_t next;
    mesh_config_load(&next);
    next.position_precision = POSITION_PRECISION_BITS[index];
    position_save(&next);
}

static void position_every_cb(lv_event_t *e)
{
    const uint32_t index = lv_dropdown_get_selected(lv_event_get_target(e));
    if (index >= (uint32_t)POSITION_EVERY_COUNT) return;
    mesh_config_t next;
    mesh_config_load(&next);
    next.position_interval_s = POSITION_EVERY_S[index];
    position_save(&next);
}

static void position_smart_cb(lv_event_t *e)
{
    mesh_config_t next;
    mesh_config_load(&next);
    next.position_smart = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    position_save(&next);
}

static void position_distance_cb(lv_event_t *e)
{
    const uint32_t index = lv_dropdown_get_selected(lv_event_get_target(e));
    if (index >= (uint32_t)POSITION_DISTANCE_COUNT) return;
    mesh_config_t next;
    mesh_config_load(&next);
    next.position_min_distance_m = POSITION_DISTANCE_M[index];
    position_save(&next);
}

static lv_obj_t *position_dropdown_row(lv_obj_t *card, const char *sym,
                                      const char *label, lv_event_cb_t callback)
{
    lv_obj_t *row = info_row(card, sym, label, NULL, C_T1, NULL);
    lv_obj_t *dd = lv_dropdown_create(row);
    lv_obj_set_width(dd, 110);
    lv_obj_set_style_text_font(dd, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_ext_click_area(dd, 24);
    lv_obj_add_event_cb(dd, position_dropdown_ready, LV_EVENT_READY, NULL);
    if (callback) lv_obj_add_event_cb(dd, callback, LV_EVENT_VALUE_CHANGED, NULL);
    return dd;
}

static void position_detail_destroy(void)
{
    interval_timer_stop();
    s_position_effective = NULL;
    s_position_share = s_position_status = s_position_precision = NULL;
    s_position_every = s_position_smart = s_position_distance = s_position_error = NULL;
}

static void location_create(lv_obj_t *root)
{
    mesh_config_load(&s_position_cfg);
    interval_timer_start();
    lv_obj_t *body = config_body_section(root, N(N_LOCATION), SEC_OWN);
    lv_obj_t *left, *right;
    split_create(body, &left, &right);

    lv_obj_t *card = group_card(left);
    lv_obj_t *share = info_row(card, AETHER_SYM_PIN, N(N_POS),
                               N(s_position_cfg.position_enabled ? N_POSITION_ON : N_POSITION_OFF),
                               C_T1, NULL);
    lv_obj_t *middle = lv_obj_get_child(share, 1);
    s_position_status = middle ? lv_obj_get_child(middle, 1) : NULL;
    s_position_share = lv_switch_create(share);
    lv_obj_set_size(s_position_share, 88, 48);
    lv_obj_set_ext_click_area(s_position_share, 20);
    lv_obj_set_style_bg_color(s_position_share, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_position_share, position_share_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *note = config_caption(card, N(N_POS_NOTE));
    lv_obj_set_style_pad_hor(note, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(note, 16, LV_PART_MAIN);

    config_caption(left, N(N_POS_PUBLIC_NOTE));
    config_caption(right, N(N_POS_SEND));
    card = group_card(right);
    char options[192] = {0};
    size_t used = 0;
    for (int i = 0; i < POSITION_PRECISION_COUNT; i++) {
        char label[32];
        if (POSITION_PRECISION_BITS[i] > mesh_channel_position_precision(&s_position_cfg.channels[0], 32)) break;
        position_precision_label(label, sizeof label, POSITION_PRECISION_BITS[i]);
        const int written = snprintf(options + used, sizeof options - used, "%s%s",
                                     i ? "\n" : "", label);
        if (written < 0 || (size_t)written >= sizeof options - used) break;
        used += (size_t)written;
    }
    s_position_precision = position_dropdown_row(card, AETHER_SYM_GPSINFO,
                                                  N(N_POS_PREC), position_precision_cb);
    position_dropdown_options(s_position_precision, options);

    s_position_every = position_dropdown_row(card, AETHER_SYM_CLOCK,
                                              N(N_POS_EVERY), position_every_cb);
    position_dropdown_options(s_position_every, "15 min\n30 min\n1 h\n2 h\n4 h");
    s_position_effective = config_caption(card, "");
    config_caption(card, N(N_EFFECTIVE_NOTE));

    lv_obj_t *move = info_row(card, AETHER_SYM_ROUTE, N(N_POS_MOVE), N(N_POS_MOVE_NOTE), C_T1, NULL);
    s_position_smart = lv_switch_create(move);
    lv_obj_set_size(s_position_smart, 88, 48);
    lv_obj_set_ext_click_area(s_position_smart, 20);
    lv_obj_set_style_bg_color(s_position_smart, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_position_smart, position_smart_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_position_distance = position_dropdown_row(card, AETHER_SYM_COMPASS,
                                                 N(N_POS_DIST), position_distance_cb);
    position_dropdown_options(s_position_distance, "50 m\n100 m\n250 m\n500 m\n1 km");

    s_position_error = config_caption(right, "");
    lv_obj_set_style_text_color(s_position_error, lv_color_hex(C_BAD), LV_PART_MAIN);
    lv_obj_set_hidden(s_position_error, true);
    position_refresh();
}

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
    s_own_position_state = NULL;
    s_own_telemetry_state = NULL;
    s_own_beacon_state = NULL;
}

static void own_editor_deleted(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    s_own_long = s_own_short = s_own_status = s_own_bytes = s_own_error = s_own_policy = NULL;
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
    const uint8_t policy = (uint8_t)lv_dropdown_get_selected(s_own_policy);
    const bool names_changed = strcmp(next.long_name, ln) || strcmp(next.short_name, sn) || next.signature_policy != policy;
    next.signature_policy = policy;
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

static void own_name_changed(lv_event_t *e)
{
    lv_obj_t *field = lv_event_get_target(e);
    const char *value = lv_textarea_get_text(field);
    const size_t cap = field == s_own_long ? MESH_LONG_NAME_MAX : MESH_SHORT_NAME_MAX;
    if (strlen(value) >= cap) {
        char prefix[MESH_LONG_NAME_MAX];
        mesh_utf8_copy(prefix, cap, value);
        lv_textarea_set_text(field, prefix);
    }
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
    lv_obj_add_event_cb(s_own_long, own_name_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_own_short, own_name_changed, LV_EVENT_VALUE_CHANGED, NULL);
    s_own_status = config_field(right, N(N_STATUS), cfg.status, MESH_STATUS_MAX - 1, true);
    s_own_bytes = config_caption(right, "");
    lv_obj_add_event_cb(s_own_status, own_status_changed, LV_EVENT_VALUE_CHANGED, NULL);
    own_status_changed(NULL);
    s_own_error = config_caption(right, "");
    lv_obj_set_hidden(s_own_error, true);
    lv_obj_set_style_text_color(s_own_error, lv_color_hex(C_BAD), 0);
    config_caption(body, N(N_NAME_NOTE));
    lv_obj_t *security = group_card(left);
    s_own_policy = position_dropdown_row(security, AETHER_SYM_SETTINGS, N(N_SIGNATURES), NULL);
    position_dropdown_options(s_own_policy, N(N_SIGNATURE_OPTIONS));
    lv_dropdown_set_selected(s_own_policy, cfg.signature_policy);
    config_caption(left, N(N_SIGNATURE_NOTE));
    config_actions(right, N(N_SAVE), own_save);
}

static void own_edit_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = own_editor_create};
    os_view_push(&v);
}

static void location_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = location_create, .on_destroy = position_detail_destroy};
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
    lv_obj_t *split = lv_obj_get_child(body, 1);
    lv_obj_t *left = split ? lv_obj_get_child(split, 0) : NULL;
    lv_obj_t *identity = left ? lv_obj_get_child(left, 0) : NULL;
    if (left) lv_obj_set_style_pad_row(left, wide ? 16 : 24, 0);
    if (identity) {
        lv_obj_set_style_pad_all(identity, wide ? 12 : 24, 0);
        lv_obj_set_style_pad_row(identity, wide ? 4 : 16, 0);
    }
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
    config_button(left, AETHER_SYM_SETTINGS, M(M_CH_SETTINGS), false, chan_settings_cb, NULL);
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
    lv_obj_t *location = info_row(card, AETHER_SYM_PIN, N(N_LOCATION),
                                  N(cfg.position_enabled ? N_POSITION_ON : N_POSITION_OFF),
                                  C_T1, location_open);
    lv_obj_t *location_middle = lv_obj_get_child(location, 1);
    s_own_position_state = location_middle ? lv_obj_get_child(location_middle, 1) : NULL;
    char telemetry_state[96];
    telemetry_summary(&cfg, telemetry_state, sizeof telemetry_state);
    lv_obj_t *telemetry = info_row(card, AETHER_SYM_BATTERY, N(N_TELEMETRY), telemetry_state, C_T1, telemetry_open);
    lv_obj_t *telemetry_middle = lv_obj_get_child(telemetry, 1);
    s_own_telemetry_state = telemetry_middle ? lv_obj_get_child(telemetry_middle, 1) : NULL;
    char beacon_state[96];
    beacon_tx_summary(&cfg, beacon_state, sizeof beacon_state);
    lv_obj_t *beacon = info_row(card, AETHER_SYM_NODES, B(B_TITLE), beacon_state, C_T1, beacon_tx_open);
    lv_obj_t *beacon_middle = lv_obj_get_child(beacon, 1);
    s_own_beacon_state = beacon_middle ? lv_obj_get_child(beacon_middle, 1) : NULL;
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
    s_config_key_choice = s_config_key_note = s_config_key_new = s_config_aead = NULL;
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
    channel->use_aead = lv_obj_has_state(s_config_aead, LV_STATE_CHECKED);
    channel->enabled = true;
    if (!mesh_channel_prepare(channel)) {
        config_error(s_config_error, N(N_CHAN_KEY_ERROR));
        return;
    }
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
    lv_obj_t *authenticated = info_row(right, AETHER_SYM_SETTINGS, N(N_AEAD), NULL, C_T1, NULL);
    s_config_aead = lv_switch_create(authenticated);
    lv_obj_set_size(s_config_aead, 88, 48);
    lv_obj_set_ext_click_area(s_config_aead, 20);
    lv_obj_set_style_bg_color(s_config_aead, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    config_caption(right, N(N_AEAD_NOTE));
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

#include "meshtastic_beacon.inc"
