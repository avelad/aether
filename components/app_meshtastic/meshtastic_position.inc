static uint32_t position_every_index(uint16_t seconds)
{
    for (int i = 0; i < POSITION_EVERY_COUNT; i++) {
        if (POSITION_EVERY_S[i] == seconds) {
            return (uint32_t)i;
        }
    }
    return 3;
}

static uint32_t position_distance_index(uint16_t metres)
{
    for (int i = 0; i < POSITION_DISTANCE_COUNT; i++) {
        if (POSITION_DISTANCE_M[i] == metres) {
            return (uint32_t)i;
        }
    }
    return 1;
}

static uint32_t position_precision_index(uint8_t bits)
{
    for (int i = 0; i < POSITION_PRECISION_COUNT; i++) {
        if (POSITION_PRECISION_BITS[i] == bits) {
            return (uint32_t)i;
        }
    }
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
    if (metres >= 1000 && metres < 2000) {
        const unsigned tenths = (unsigned)((cm + 5000) / 10000);
        snprintf(out, cap, "~%u%c%u km", tenths / 10, os_i18n_lang() == OS_LANG_EN ? '.' : ',', tenths % 10);
    } else if (metres >= 1000) {
        snprintf(out, cap, "~%u km", (unsigned)((metres + 500) / 1000));
    } else {
        snprintf(out, cap, "~%u m", (unsigned)metres);
    }
}

/* Dropdowns live in a detail view that can be narrower than the view they
 * cover. Fit the opened list after LVGL has positioned it, and measure the
 * closed control from its localized options so its arrow cannot cover text. */
static void position_dropdown_fit(void *p)
{
    lv_obj_t *list = (lv_obj_t *)p;
    if (list == NULL || !lv_obj_is_in_widget_tree(list)) {
        return;
    }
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
    if (x + list_width > width - margin) {
        x = width - margin - list_width;
    }
    if (x < margin) {
        x = margin;
    }
    lv_obj_set_x(list, x);
}

static void position_dropdown_ready(lv_event_t *e)
{
    lv_async_call(position_dropdown_fit, lv_dropdown_get_list(lv_event_get_target(e)));
}

static void position_dropdown_options(lv_obj_t *dd, const char *options)
{
    lv_dropdown_set_options(dd, options);
    if (options == NULL) {
        return;
    }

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
        if (measured > widest) {
            widest = measured;
        }
        if (newline == NULL) {
            break;
        }
        p = newline + 1;
    }
    lv_label_set_text(probe, LV_SYMBOL_DOWN);
    lv_obj_update_layout(probe);
    const int32_t arrow = lv_obj_get_width(probe);
    lv_obj_delete(probe);

    const int32_t padding =
        lv_obj_get_style_pad_left(dd, LV_PART_MAIN) + lv_obj_get_style_pad_right(dd, LV_PART_MAIN);
    int32_t desired = widest + arrow + 12 + padding;
    const int32_t limit = lv_display_get_horizontal_resolution(NULL) / 2;
    if (desired > limit) {
        desired = limit;
    }
    if (desired > lv_obj_get_width(dd)) {
        lv_obj_set_width(dd, desired);
    }
}

static lv_obj_t *position_dropdown_row(
    lv_obj_t *card, const char *sym, const char *label, lv_event_cb_t callback)
{
    lv_obj_t *row = info_row(card, sym, label, NULL, C_T1, NULL);
    lv_obj_t *dd = lv_dropdown_create(row);
    lv_obj_set_width(dd, 110);
    lv_obj_set_style_text_font(dd, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_ext_click_area(dd, 24);
    lv_obj_add_event_cb(dd, position_dropdown_ready, LV_EVENT_READY, NULL);
    if (callback) {
        lv_obj_add_event_cb(dd, callback, LV_EVENT_VALUE_CHANGED, NULL);
    }
    return dd;
}

typedef enum {
    POSITION_OVERVIEW,
    POSITION_CHANNEL,
    POSITION_SCHEDULE
} position_page_t;
typedef struct {
    position_page_t page;
    int channel;
    lv_obj_t *share, *precision, *every, *smart, *distance, *error, *state, *periodic, *effective;
    lv_obj_t *channels[MESH_CHANNEL_SLOTS];
    lv_timer_t *timer;
} position_ui_t;
static int s_position_open_channel;
EXT_RAM_BSS_ATTR static mesh_config_t s_position_edit;

static void position_ui_refresh(position_ui_t *ui)
{
    const mesh_config_t *cfg = &s_position_cfg;
    int first = -1;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (mesh_channel_position_precision(&cfg->channels[i], cfg->channels[i].position_precision)) {
            first = i;
            break;
        }
    }
    const bool permitted = ui->page == POSITION_CHANNEL && ui->channel >= 0 &&
                           cfg->channels[ui->channel].position_precision != 0;
    if (ui->share) {
        const bool on = ui->page == POSITION_CHANNEL ? permitted : cfg->position_enabled;
        if (on) {
            lv_obj_add_state(ui->share, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(ui->share, LV_STATE_CHECKED);
        }
    }
    if (ui->precision) {
        const mesh_channel_t *ch = &cfg->channels[ui->channel];
        lv_dropdown_set_selected(ui->precision,
            position_precision_index(mesh_channel_position_precision(ch, ch->position_precision)));
        if (permitted) {
            lv_obj_remove_state(ui->precision, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(ui->precision, LV_STATE_DISABLED);
        }
    }
    if (ui->state) {
        const int key =
            ui->page != POSITION_CHANNEL
                ? (cfg->position_enabled ? (first >= 0 ? N_POSITION_ON : N_POS_NO_CHANNEL) : N_POSITION_OFF)
                : (!permitted                  ? N_POSITION_OFF
                      : !cfg->position_enabled ? N_POS_GENERAL_OFF
                                               : N_POSITION_ON);
        lv_label_set_text(ui->state, N(key));
    }
    if (ui->periodic) {
        char line[128];
        char precision[32];
        if (first < 0) {
            snprintf(line, sizeof line, "%s", N(N_POS_NO_CHANNEL));
        } else {
            position_precision_label(precision, sizeof precision,
                mesh_channel_position_precision(
                    &cfg->channels[first], cfg->channels[first].position_precision));
            snprintf(
                line, sizeof line, "%s · %s", mesh_channel_effective_name(&cfg->channels[first]), precision);
        }
        lv_label_set_text(ui->periodic, line);
    }
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (ui->channels[i]) {
            char line[80];
            if (cfg->channels[i].position_precision) {
                position_precision_label(line, sizeof line,
                    mesh_channel_position_precision(&cfg->channels[i], cfg->channels[i].position_precision));
            } else {
                snprintf(line, sizeof line, "%s", N(N_POSITION_OFF));
            }
            lv_label_set_text(ui->channels[i], line);
        }
    }
    if (ui->every) {
        lv_dropdown_set_selected(ui->every, position_every_index(cfg->position_interval_s));
    }
    if (ui->smart) {
        if (cfg->position_smart) {
            lv_obj_add_state(ui->smart, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(ui->smart, LV_STATE_CHECKED);
        }
    }
    if (ui->distance) {
        lv_dropdown_set_selected(ui->distance, position_distance_index(cfg->position_min_distance_m));
        if (cfg->position_smart) {
            lv_obj_remove_state(ui->distance, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(ui->distance, LV_STATE_DISABLED);
        }
    }
    effective_interval_label(ui->effective, cfg->position_enabled && first >= 0, cfg->position_interval_s);
}

static void position_ui_tick(lv_timer_t *timer)
{
    position_ui_refresh(lv_timer_get_user_data(timer));
}
static void position_ui_delete(lv_event_t *e)
{
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) {
        return;
    }
    position_ui_t *ui = lv_event_get_user_data(e);
    if (ui->timer) {
        lv_timer_delete(ui->timer);
    }
    lv_free(ui);
}
static position_ui_t *position_ui_create(lv_obj_t *root, position_page_t page, int channel)
{
    position_ui_t *ui = lv_malloc_zeroed(sizeof *ui);
    if (!ui) {
        return NULL;
    }
    ui->page = page;
    ui->channel = channel;
    lv_obj_add_event_cb(root, position_ui_delete, LV_EVENT_DELETE, ui);
    ui->timer = lv_timer_create(position_ui_tick, 500, ui);
    return ui;
}
static void position_ui_changed(lv_event_t *e)
{
    position_ui_t *ui = lv_event_get_user_data(e);
    lv_obj_t *control = lv_event_get_target(e);
    mesh_config_t *next = &s_position_edit;
    mesh_config_load(next);
    if (control == ui->share) {
        const bool on = lv_obj_has_state(control, LV_STATE_CHECKED);
        if (ui->page == POSITION_CHANNEL) {
            mesh_channel_t *ch = &next->channels[ui->channel];
            ch->position_precision = on ? (ch->position_precision ? ch->position_precision : 11) : 0;
        } else {
            next->position_enabled = on;
        }
    } else if (control == ui->precision) {
        const uint32_t index = lv_dropdown_get_selected(control);
        if (index >= POSITION_PRECISION_COUNT) {
            return;
        }
        mesh_channel_t *ch = &next->channels[ui->channel];
        ch->position_precision = mesh_channel_position_precision(ch, POSITION_PRECISION_BITS[index]);
    } else if (control == ui->every) {
        const uint32_t index = lv_dropdown_get_selected(control);
        if (index >= POSITION_EVERY_COUNT) {
            return;
        }
        next->position_interval_s = POSITION_EVERY_S[index];
    } else if (control == ui->smart) {
        next->position_smart = lv_obj_has_state(control, LV_STATE_CHECKED);
    } else if (control == ui->distance) {
        const uint32_t index = lv_dropdown_get_selected(control);
        if (index >= POSITION_DISTANCE_COUNT) {
            return;
        }
        next->position_min_distance_m = POSITION_DISTANCE_M[index];
    }
    if (!mesh_config_save(next)) {
        lv_label_set_text(ui->error, N(N_POS_SAVE_ERROR));
        lv_obj_set_hidden(ui->error, false);
    } else {
        s_position_cfg = s_cfg = *next;
        svc_mesh_reconfigure();
        lv_obj_set_hidden(ui->error, true);
    }
    position_ui_refresh(ui);
}
static void position_switch_row_clicked(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_user_data(e);
    if (lv_obj_has_state(sw, LV_STATE_DISABLED)) {
        return;
    }
    if (lv_obj_has_state(sw, LV_STATE_CHECKED)) {
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
    } else {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}
static void position_row_wrap(lv_obj_t *row)
{
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(row, 16, 0);
    lv_obj_set_scroll_dir(row, LV_DIR_NONE);
    lv_obj_t *middle = lv_obj_get_child(row, 1);
    lv_obj_set_scroll_dir(middle, LV_DIR_NONE);
    for (unsigned i = 0; i < lv_obj_get_child_count(middle); i++) {
        lv_label_set_long_mode(lv_obj_get_child(middle, i), LV_LABEL_LONG_MODE_WRAP);
    }
}
static lv_obj_t *position_ui_switch(position_ui_t *ui, lv_obj_t *row)
{
    position_row_wrap(row);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 88, 48);
    lv_obj_set_ext_click_area(sw, 20);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, position_ui_changed, LV_EVENT_VALUE_CHANGED, ui);
    lv_obj_set_clickable(row, true);
    lv_obj_add_event_cb(row, position_switch_row_clicked, LV_EVENT_CLICKED, sw);
    return sw;
}
static lv_obj_t *position_ui_dropdown(
    position_ui_t *ui, lv_obj_t *card, const char *symbol, const char *label, const char *options)
{
    lv_obj_t *dd = position_dropdown_row(card, symbol, label, NULL);
    position_row_wrap(lv_obj_get_parent(dd));
    position_dropdown_options(dd, options);
    lv_obj_add_event_cb(dd, position_ui_changed, LV_EVENT_VALUE_CHANGED, ui);
    return dd;
}
static void position_ui_error(position_ui_t *ui, lv_obj_t *parent)
{
    ui->error = config_caption(parent, "");
    lv_obj_set_style_text_color(ui->error, lv_color_hex(C_BAD), 0);
    lv_obj_set_hidden(ui->error, true);
}

static void position_schedule_create(lv_obj_t *root)
{
    mesh_config_load(&s_position_cfg);
    position_ui_t *ui = position_ui_create(root, POSITION_SCHEDULE, -1);
    if (!ui) {
        return;
    }
    lv_obj_t *body = config_body_section(root, N(N_POS_SCHEDULE), SEC_OWN);
    lv_obj_t *left;
    lv_obj_t *right;
    split_create(body, &left, &right);
    config_caption(left, N(N_POS_COMMON));
    lv_obj_t *card = group_card(left);
    ui->every =
        position_ui_dropdown(ui, card, AETHER_SYM_CLOCK, N(N_POS_EVERY), "15 min\n30 min\n1 h\n2 h\n4 h");
    ui->effective = config_caption(left, "");
    config_caption(left, N(N_EFFECTIVE_NOTE));
    card = group_card(right);
    ui->smart = position_ui_switch(
        ui, info_row(card, AETHER_SYM_ROUTE, N(N_POS_MOVE), N(N_POS_MOVE_NOTE), C_T1, NULL));
    ui->distance =
        position_ui_dropdown(ui, card, AETHER_SYM_COMPASS, N(N_POS_DIST), "50 m\n100 m\n250 m\n500 m\n1 km");
    position_ui_error(ui, right);
    position_ui_refresh(ui);
}
static void position_schedule_open(lv_event_t *e)
{
    (void)e;
    const os_view_t view = {.on_create = position_schedule_create};
    os_view_push(&view);
}
static void position_channel_create(lv_obj_t *root)
{
    mesh_config_load(&s_position_cfg);
    const int index = s_position_open_channel;
    if (index < 0 || index >= MESH_CHANNEL_SLOTS || !s_position_cfg.channels[index].enabled) {
        return;
    }
    position_ui_t *ui = position_ui_create(root, POSITION_CHANNEL, index);
    if (!ui) {
        return;
    }
    const mesh_channel_t *ch = &s_position_cfg.channels[index];
    lv_obj_t *body = config_body_section(root, mesh_channel_effective_name(ch), SEC_OWN);
    lv_obj_t *left;
    lv_obj_t *right;
    split_create(body, &left, &right);
    lv_obj_t *card = group_card(left);
    ui->share = position_ui_switch(
        ui, info_row(card, AETHER_SYM_PIN, N(N_POS_ALLOW), N(N_POS_ONLY_CHANNEL), C_T1, NULL));
    char options[192] = {0};
    size_t used = 0;
    for (int i = 0; i < POSITION_PRECISION_COUNT; i++) {
        if (POSITION_PRECISION_BITS[i] > mesh_channel_position_precision(ch, 32)) {
            break;
        }
        char option[32];
        position_precision_label(option, sizeof option, POSITION_PRECISION_BITS[i]);
        int n = snprintf(options + used, sizeof options - used, "%s%s", i ? "\n" : "", option);
        if (n < 0 || (size_t)n >= sizeof options - used) {
            break;
        }
        used += (size_t)n;
    }
    ui->precision = position_ui_dropdown(ui, card, AETHER_SYM_GPSINFO, N(N_POS_PREC), options);
    config_caption(
        left, N(mesh_channel_position_precision(ch, 32) <= 15 ? N_POS_PUBLIC_NOTE : N_POS_PRIVATE_NOTE));
    card = group_card(right);
    position_row_wrap(
        info_row(card, AETHER_SYM_CLOCK, N(N_POS_SCHEDULE), N(N_POS_COMMON), C_T1, position_schedule_open));
    ui->state = config_caption(right, "");
    config_caption(right, N(N_POS_QUERY_NOTE));
    position_ui_error(ui, right);
    position_ui_refresh(ui);
}
static void position_channel_open(lv_event_t *e)
{
    s_position_open_channel = (int)(intptr_t)lv_event_get_user_data(e);
    const os_view_t view = {.on_create = position_channel_create};
    os_view_push(&view);
}
static void location_create(lv_obj_t *root)
{
    mesh_config_load(&s_position_cfg);
    position_ui_t *ui = position_ui_create(root, POSITION_OVERVIEW, -1);
    if (!ui) {
        return;
    }
    lv_obj_t *body = config_body_section(root, N(N_LOCATION), SEC_OWN);
    lv_obj_t *left;
    lv_obj_t *right;
    split_create(body, &left, &right);
    lv_obj_t *card = group_card(left);
    ui->share = position_ui_switch(ui, info_row(card, AETHER_SYM_PIN, N(N_POS), N(N_POS_NOTE), C_T1, NULL));
    card = group_card(left);
    position_row_wrap(
        info_row(card, AETHER_SYM_CLOCK, N(N_POS_SCHEDULE), N(N_POS_COMMON), C_T1, position_schedule_open));
    config_caption(right, N(N_POS_CHANNELS));
    card = group_card(right);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (s_position_cfg.channels[i].enabled) {
            lv_obj_t *row = info_row(card, AETHER_SYM_PIN,
                mesh_channel_effective_name(&s_position_cfg.channels[i]), "", C_T1, position_channel_open);
        /* info_row's callback has no user data; replace it with the indexed one. */
            lv_obj_remove_event_cb(row, position_channel_open);
            lv_obj_add_event_cb(row, position_channel_open, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            lv_obj_t *middle = lv_obj_get_child(row, 1);
            ui->channels[i] = middle ? lv_obj_get_child(middle, 1) : NULL;
        }
    }
    card = group_card(right);
    lv_obj_set_style_pad_hor(card, 20, 0);
    lv_obj_set_style_pad_ver(card, 16, 0);
    lv_obj_set_style_pad_row(card, 12, 0);
    config_caption(card, N(N_POS_PERIODIC));
    ui->periodic = config_caption(card, "");
    lv_obj_set_style_text_font(ui->periodic, &aether_font_26, 0);
    config_caption(card, N(N_POS_FIRST_NOTE));
    ui->state = config_caption(right, "");
    config_caption(right, N(N_POS_IMPORT_NOTE));
    position_ui_error(ui, right);
    position_ui_refresh(ui);
}
