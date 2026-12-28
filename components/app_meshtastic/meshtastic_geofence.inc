static lv_obj_t *gf_wrap(lv_obj_t *parent, const char *label, uint32_t colour)
{
    lv_obj_t *l = text(parent, label, &aether_font_26, colour);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return l;
}

#define GF_PAGE_SIZE 32
EXT_RAM_BSS_ATTR static mesh_gf_watch_t s_gf_positions[GF_PAGE_SIZE];
static lv_obj_t *s_gf_positions_list, *s_gf_positions_count, *s_gf_previous, *s_gf_next;
static lv_timer_t *s_gf_positions_timer;
static int s_gf_position_page, s_gf_position_total;

static void gf_position_map(lv_event_t *event)
{
    const unsigned index = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (index >= GF_PAGE_SIZE) {
        return;
    }
    const mesh_gf_watch_t position = s_gf_positions[index];
    if (position.self) {
        app_maps_focus(position.lat / 1e7, position.lon / 1e7, NULL);
    } else {
        app_maps_focus_mesh_node(position.node, position.lat / 1e7, position.lon / 1e7);
    }
    os_app_open("maps");
}

static void gf_position_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= GF_PAGE_SIZE) {
        return;
    }
    const mesh_gf_watch_t *p = &s_gf_positions[index];
    lv_obj_t *row = lv_button_create(parent);
    lv_obj_set_size(row, LV_PCT(100), 160);
    lv_obj_set_style_bg_color(row, lv_color_hex(OS_C_CARD), 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(row, gf_position_map, LV_EVENT_CLICKED, (void *)(uintptr_t)index);
    char who[64];
    char info[200];
    char age[48];
    const bool stale = p->age_ms > (p->self ? MESH_GF_SELF_AGE_MS : MESH_GF_REMOTE_AGE_MS);
    int key = G_UNCERTAIN;
    if (stale) {
        key = G_STALE;
    } else if (p->state == MESH_GF_INSIDE) {
        key = G_INSIDE;
    } else if (p->state == MESH_GF_OUTSIDE) {
        key = G_OUTSIDE;
    }
    node_label(p->node, who, sizeof who);
    snprintf(info, sizeof info, "%s · %s", p->self ? G(G_SELF) : who, G(key));
    gf_wrap(row, info, OS_C_TEXT);
    os_fmt_ago(age, sizeof age, p->age_ms / 1000);
    const char *source = "GPS";
    if (!p->self) {
        source = G(p->precision_bits ? G_REPORTED_POSITION : G_UNKNOWN_PRECISION);
    }
    char at[48];
    os_fmt_coords(at, sizeof at, p->lat / 1e7, p->lon / 1e7, 5);
    snprintf(info, sizeof info, "%s · %s\n%s", at, age, source);
    lv_obj_t *sub = gf_wrap(row, info, OS_C_DIM);
    lv_obj_set_style_text_font(sub, &aether_font_20, 0);
}

static void gf_positions_refresh(lv_timer_t *timer)
{
    (void)timer;
    if (!s_gf_positions_list) {
        return;
    }
    s_gf_position_total =
        svc_mesh_geofence_positions(s_wp, s_gf_position_page * GF_PAGE_SIZE, s_gf_positions, GF_PAGE_SIZE);
    if (s_gf_position_page && s_gf_position_page * GF_PAGE_SIZE >= s_gf_position_total) {
        s_gf_position_page = 0;
        s_gf_position_total = svc_mesh_geofence_positions(s_wp, 0, s_gf_positions, GF_PAGE_SIZE);
    }
    const int left = s_gf_position_total - s_gf_position_page * GF_PAGE_SIZE;
    os_list_update(s_gf_positions_list, left > GF_PAGE_SIZE ? GF_PAGE_SIZE : left, gf_position_row, NULL);
    lv_label_set_text_fmt(s_gf_positions_count, "%d / %d · %d", s_gf_position_page + 1,
        (s_gf_position_total + GF_PAGE_SIZE - 1) / GF_PAGE_SIZE
            ? (s_gf_position_total + GF_PAGE_SIZE - 1) / GF_PAGE_SIZE
            : 1,
        s_gf_position_total);
    if (s_gf_position_page) {
        lv_obj_remove_state(s_gf_previous, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_gf_previous, LV_STATE_DISABLED);
    }
    if (left > GF_PAGE_SIZE) {
        lv_obj_remove_state(s_gf_next, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_gf_next, LV_STATE_DISABLED);
    }
}

static void gf_position_page(lv_event_t *event)
{
    s_gf_position_page += (int)(intptr_t)lv_event_get_user_data(event);
    if (s_gf_position_page < 0) {
        s_gf_position_page = 0;
    }
    gf_positions_refresh(NULL);
}

static void gf_positions_gone(lv_event_t *event)
{
    (void)event;
    if (s_gf_positions_timer) {
        lv_timer_delete(s_gf_positions_timer);
    }
    s_gf_positions_timer = NULL;
    s_gf_positions_list = NULL;
}

static void gf_positions_create(lv_obj_t *view)
{
    lv_obj_add_event_cb(view, gf_positions_gone, LV_EVENT_DELETE, NULL);
    lv_obj_t *root = frame(view, SEC_PINS, false);
    view_title(root, G(G_POSITIONS));
    s_gf_positions_count = gf_wrap(root, "", OS_C_DIM);
    s_gf_positions_list = os_list_create(root);
    os_list_set_virtual(s_gf_positions_list, 160);
    lv_obj_set_flex_grow(s_gf_positions_list, 1);
    lv_obj_t *buttons = box(root);
    lv_obj_set_size(buttons, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(buttons, OS_TOUCH_GAP, 0);
    s_gf_previous = wide_button(buttons, NULL, G(G_PREVIOUS), false, gf_position_page, (void *)(intptr_t)-1);
    s_gf_next = wide_button(buttons, NULL, G(G_NEXT), false, gf_position_page, (void *)(intptr_t)1);
    lv_obj_set_width(s_gf_previous, 0);
    lv_obj_set_flex_grow(s_gf_previous, 1);
    lv_obj_set_width(s_gf_next, 0);
    lv_obj_set_flex_grow(s_gf_next, 1);
    gf_positions_refresh(NULL);
    s_gf_positions_timer = lv_timer_create(gf_positions_refresh, 1000, NULL);
}

static void gf_positions_open(lv_event_t *event)
{
    (void)event;
    s_gf_position_page = 0;
    const os_view_t view = {.on_create = gf_positions_create};
    os_view_push(&view);
}

EXT_RAM_BSS_ATTR static mesh_gf_event_t s_gf_events[MESH_GF_HISTORY];
static mesh_gf_event_t s_gf_selected_event;
static lv_obj_t *s_gf_history_root;
static uint32_t s_gf_history_rev;

static void gf_event_map(lv_event_t *event)
{
    (void)event;
    app_maps_focus(s_gf_selected_event.lat / 1e7, s_gf_selected_event.lon / 1e7, NULL);
    os_app_open("maps");
}

static void gf_event_create(lv_obj_t *view)
{
    lv_obj_t *root = frame(view, SEC_PINS, false);
    body_scrolls(root);
    const mesh_wp_t *w = mesh_wps_find(s_gf_selected_event.zone);
    view_title(root, w ? w->name : G(G_HISTORY));
    char who[64];
    char message[200];
    char date[64];
    node_label(s_gf_selected_event.node, who, sizeof who);
    snprintf(message, sizeof message, "%s · %s", G(s_gf_selected_event.entered ? G_ENTRY : G_LEAVE),
        s_gf_selected_event.self ? G(G_SELF) : who);
    gf_wrap(root, message, OS_C_TEXT);
    if (mesh_wp_clock_ok(s_gf_selected_event.time_s)) {
        const time_t stamp = s_gf_selected_event.time_s;
        struct tm local;
        localtime_r(&stamp, &local);
        strftime(date, sizeof date, "%d/%m/%Y %H:%M:%S", &local);
    } else {
        snprintf(date, sizeof date, "—");
    }
    char at[48];
    os_fmt_coords(at, sizeof at, s_gf_selected_event.lat / 1e7, s_gf_selected_event.lon / 1e7, 5);
    snprintf(message, sizeof message, "%s · %s\n%s", date,
        s_gf_selected_event.self ? "GPS" : G(G_REPORTED_POSITION), at);
    gf_wrap(group_card(root), message, OS_C_DIM);
    if (!s_gf_selected_event.self && s_gf_selected_event.profile != svc_mesh_profile()) {
        gf_wrap(root, G(G_PROFILE), OS_C_DIM);
    }
    wide_button(root, AETHER_SYM_MAPS, M(M_SHOW_MAP), true, gf_event_map, NULL);
    gf_wrap(root, G(G_STALE_NOTE), OS_C_DIM);
    char ref[16];
    snprintf(ref, sizeof ref, "g%08x", (unsigned)s_gf_selected_event.zone);
    os_notify_drop_ref("meshtastic", ref);
}

static void gf_event_open(lv_event_t *event)
{
    const unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (i >= MESH_GF_HISTORY) {
        return;
    }
    s_gf_selected_event = s_gf_events[i];
    const os_view_t view = {.on_create = gf_event_create};
    os_view_push(&view);
}

static void gf_event_latest(void)
{
    if (!svc_mesh_geofence_history(s_wp, &s_gf_selected_event, 1)) {
        return;
    }
    const os_view_t view = {.on_create = gf_event_create};
    os_view_push(&view);
}

static void gf_history_refresh(void)
{
    if (!s_gf_history_root) {
        return;
    }
    const uint32_t rev = mesh_gf_history_revision();
    if (rev == s_gf_history_rev) {
        return;
    }
    s_gf_history_rev = rev;
    lv_obj_clean(s_gf_history_root);
    const int n = svc_mesh_geofence_history(s_wp, s_gf_events, MESH_GF_HISTORY);
    if (!n) {
        gf_wrap(s_gf_history_root, G(G_EMPTY_HISTORY), OS_C_FAINT);
    }
    for (int i = 0; i < n; i++) {
        char who[64];
        char date[64];
        char entry[240];
        const mesh_gf_event_t *e = &s_gf_events[i];
        node_label(e->node, who, sizeof who);
        if (mesh_wp_clock_ok(e->time_s)) {
            const time_t stamp = e->time_s;
            struct tm local;
            localtime_r(&stamp, &local);
            strftime(date, sizeof date, "%d/%m %H:%M", &local);
        } else {
            snprintf(date, sizeof date, "—");
        }
        snprintf(entry, sizeof entry, "%s · %s\n%s · %s", G(e->entered ? G_ENTRY : G_LEAVE),
            e->self ? G(G_SELF) : who, date, e->self ? "GPS" : G(G_REPORTED_POSITION));
        lv_obj_t *button =
            big_button(s_gf_history_root, entry, OS_C_CARD, OS_C_DIM, gf_event_open, (void *)(uintptr_t)i);
        lv_obj_set_height(button, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(button, OS_ROW_MIN, 0);
        lv_obj_t *label = lv_obj_get_child(button, 0);
        lv_obj_set_width(label, LV_PCT(100));
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    }
}

/* Zone preferences belong to this receiver, independently of the shared lock. */
static lv_obj_t *s_gf_root, *s_gf_error, *s_gf_status, *s_gf_gps_button;
static lv_obj_t *s_gf_switches[4], *s_gf_target;
static lv_obj_t *s_gf_save_button;
static lv_timer_t *s_gf_timer;
static uint32_t s_gf_save_token;
static uint8_t s_gf_flags;
static const uint8_t GF_FLAGS[] = {MESH_GF_ENABLED, MESH_GF_ENTER, MESH_GF_EXIT, MESH_GF_FAVOURITES};

/* The answer to a save, once there is one: the controls come back. */
static void gf_save_result_update(void)
{
    svc_mesh_tx_t result;
    if (s_gf_save_token && svc_mesh_geofence_save_result(s_gf_save_token, &result, NULL)) {
        s_gf_save_token = 0;
        lv_label_set_text(s_gf_error, G(result == SVC_MESH_TX_OK ? G_SAVED : G_SAVE_ERROR));
        lv_obj_set_style_text_color(
            s_gf_error, lv_color_hex(result == SVC_MESH_TX_OK ? C_ACC_TXT : OS_C_BAD), 0);
        for (int i = 0; i < 4; i++) {
            lv_obj_remove_state(s_gf_switches[i], LV_STATE_DISABLED);
        }
        lv_obj_remove_state(s_gf_target, LV_STATE_DISABLED);
        lv_obj_remove_state(s_gf_save_button, LV_STATE_DISABLED);
    }
}

/* What an enabled fence is watching, and where everyone is. message comes empty. */
static void gf_status_text(const mesh_wp_t *w, mesh_gf_target_t target, char *message, size_t size)
{
    if (target != MESH_GF_OTHERS) {
        int key = G_GPS_WAIT;
        if (!svc_gnss_enabled()) {
            key = G_GPS_OFF;
        } else if (svc_gnss_recent_fix(MESH_GF_SELF_AGE_MS)) {
            key = G_GPS_OK;
        }
        snprintf(message, size, "%s", G(key));
    }
    if (target != MESH_GF_SELF) {
        int key = G_REMOTE_OK;
        if (!svc_mesh_running()) {
            key = G_REMOTE_OFF;
        } else if (!w->profile) {
            key = G_UNKNOWN_PROFILE;
        } else if (w->profile != svc_mesh_profile()) {
            key = G_PROFILE;
        }
        if (message[0]) {
            strncat(message, "\n", size - strlen(message) - 1);
        }
        strncat(message, G(key), size - strlen(message) - 1);
    }
    char counts[150];
    mesh_gf_summary_t summary;
    svc_mesh_geofence_summary(w->id, &summary);
    snprintf(counts, sizeof counts, G(G_COUNTS), summary.inside, summary.outside, summary.uncertain,
        summary.stale);
    strncat(message, "\n", size - strlen(message) - 1);
    strncat(message, counts, size - strlen(message) - 1);
    if (summary.capacity) {
        strncat(message, "\n", size - strlen(message) - 1);
        strncat(message, G(G_PARTIAL), size - strlen(message) - 1);
    }
}

static void gf_status_update(lv_timer_t *timer)
{
    (void)timer;
    if (!s_gf_status) {
        return;
    }
    gf_history_refresh();
    gf_save_result_update();
    const mesh_wp_t *w = mesh_wps_find(s_wp);
    if (!w || !mesh_wp_active(w, now_s()) || !mesh_wp_geometry_valid(w)) {
        lv_label_set_text(
            s_gf_status, w && !mesh_wp_geometry_valid(w) ? G(G_INVALID_GEOMETRY) : M(M_WP_ERR_GONE));
        lv_obj_set_hidden(s_gf_gps_button, true);
        return;
    }
    const mesh_gf_target_t target = (mesh_gf_target_t)lv_dropdown_get_selected(s_gf_target);
    char message[600] = "";
    if (!(s_gf_flags & MESH_GF_ENABLED)) {
        snprintf(message, sizeof message, "%s", G(G_DISABLED));
    } else {
        gf_status_text(w, target, message, sizeof message);
    }
    lv_label_set_text(s_gf_status, message);
    lv_obj_set_hidden(
        s_gf_gps_button, !(s_gf_flags & MESH_GF_ENABLED) || target == MESH_GF_OTHERS || svc_gnss_enabled());
}

static void gf_gps_cb(lv_event_t *event)
{
    (void)event;
    svc_gnss_set_enabled(true); /* explicit action; never changes position sharing */
    gf_status_update(NULL);
}

static void gf_changed(lv_event_t *event)
{
    (void)event;
    s_gf_flags = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (lv_obj_has_state(s_gf_switches[i], LV_STATE_CHECKED)) {
            s_gf_flags |= GF_FLAGS[i];
        }
    }
    gf_status_update(NULL);
}

static void gf_save_cb(lv_event_t *event)
{
    (void)event;
    const mesh_wp_t *w = mesh_wps_find(s_wp);
    if (!w || !mesh_wp_active(w, now_s()) || !mesh_wp_geometry_valid(w)) {
        lv_label_set_text(
            s_gf_error, w && !mesh_wp_geometry_valid(w) ? G(G_INVALID_GEOMETRY) : M(M_WP_ERR_GONE));
        lv_obj_set_hidden(s_gf_error, false);
        return;
    }
    if ((s_gf_flags & MESH_GF_ENABLED) && !(s_gf_flags & (MESH_GF_ENTER | MESH_GF_EXIT))) {
        lv_label_set_text(s_gf_error, G(G_NO_EVENTS));
        lv_obj_set_hidden(s_gf_error, false);
        return;
    }
    s_gf_save_token = svc_mesh_geofence_save_request(
        NULL, s_wp, s_gf_flags, (mesh_gf_target_t)lv_dropdown_get_selected(s_gf_target));
    lv_label_set_text(s_gf_error, G(s_gf_save_token ? G_SAVING : G_SAVE_ERROR));
    lv_obj_set_hidden(s_gf_error, false);
    if (s_gf_save_token) {
        for (int i = 0; i < 4; i++) {
            lv_obj_add_state(s_gf_switches[i], LV_STATE_DISABLED);
        }
        lv_obj_add_state(s_gf_target, LV_STATE_DISABLED);
        lv_obj_add_state(s_gf_save_button, LV_STATE_DISABLED);
    }
    gf_status_update(NULL);
}

static void gf_gone(lv_event_t *event)
{
    (void)event;
    if (s_gf_timer) {
        lv_timer_delete(s_gf_timer);
    }
    s_gf_timer = NULL;
    s_gf_save_token = 0;
    s_gf_save_button = NULL;
    s_gf_history_root = NULL;
    s_gf_root = s_gf_error = s_gf_status = s_gf_gps_button = s_gf_target = NULL;
    memset(s_gf_switches, 0, sizeof s_gf_switches);
}

static lv_obj_t *gf_toggle(lv_obj_t *parent, const char *label, bool checked)
{
    lv_obj_t *cb = lv_checkbox_create(parent);
    lv_checkbox_set_text(cb, label);
    lv_obj_set_width(cb, LV_PCT(100));
    lv_obj_set_style_min_height(cb, OS_ROW_MIN, 0);
    lv_obj_set_style_pad_all(cb, 16, 0);
    lv_obj_set_style_pad_column(cb, 20, 0);
    lv_obj_set_style_text_font(cb, &aether_font_26, 0);
    lv_obj_set_style_bg_color(cb, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (checked) {
        lv_obj_add_state(cb, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(cb, gf_changed, LV_EVENT_VALUE_CHANGED, NULL);
    return cb;
}

static void gf_create(lv_obj_t *view)
{
    s_gf_root = view;
    lv_obj_add_event_cb(view, gf_gone, LV_EVENT_DELETE, NULL);
    lv_obj_t *root = frame(view, SEC_PINS, false);
    view_title(root, G(G_ALERTS));
    const mesh_wp_t *w = mesh_wps_find(s_wp);
    if (!w) {
        empty(root, M(M_NOPINS), M(M_NOPINS_HINT));
        return;
    }
    s_gf_flags = w->alerts;
    lv_obj_t *form = box(root);
    lv_obj_set_width(form, LV_PCT(100));
    lv_obj_set_flex_grow(form, 1);
    lv_obj_set_flex_flow(form, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(form, OS_TOUCH_GAP, 0);
    body_scrolls(form);
    lv_obj_t *a;
    lv_obj_t *b;
    split_create(form, &a, &b);
    text(a, w->name, &aether_font_32, OS_C_TEXT);
    gf_wrap(a, G(G_ALERT_NOTE), OS_C_DIM);
    lv_obj_t *card = group_card(a);
    const int labels[] = {G_ON, G_ENTER, G_EXIT, G_FAVOURITES};
    for (unsigned i = 0; i < 4; i++) {
        s_gf_switches[i] = gf_toggle(card, G(labels[i]), w->alerts & GF_FLAGS[i]);
    }
    modal_caption(a, G(G_TARGET));
    s_gf_target = zone_dropdown(a);
    char options[240];
    snprintf(options, sizeof options, "%s\n%s\n%s", G(G_BOTH), G(G_SELF), G(G_OTHERS));
    lv_dropdown_set_options(s_gf_target, options);
    lv_dropdown_set_selected(s_gf_target, w->target);
    lv_obj_set_size(s_gf_target, LV_PCT(100), OS_ROW_MIN);
    lv_obj_add_event_cb(s_gf_target, gf_changed, LV_EVENT_VALUE_CHANGED, NULL);
    gf_wrap(a, G(G_GPS_NOTE), OS_C_DIM);
    s_gf_status = gf_wrap(b, "", OS_C_TEXT);
    s_gf_gps_button = wide_button(b, NULL, G(G_ENABLE_GPS), false, gf_gps_cb, NULL);
    wide_button(b, NULL, G(G_POSITIONS), false, gf_positions_open, NULL);
    gf_wrap(b, G(G_STALE_NOTE), OS_C_DIM);
    modal_caption(b, G(G_HISTORY));
    s_gf_history_root = e_column(b);
    lv_obj_set_width(s_gf_history_root, LV_PCT(100));
    lv_obj_set_flex_grow(s_gf_history_root, 0);
    s_gf_history_rev = mesh_gf_history_revision() - 1;
    gf_history_refresh();
    s_gf_error = gf_wrap(root, "", OS_C_BAD);
    lv_obj_set_hidden(s_gf_error, true);
    s_gf_save_button = wide_button(root, NULL, G(G_SAVE), true, gf_save_cb, NULL);
    gf_status_update(NULL);
    s_gf_timer = lv_timer_create(gf_status_update, 1000, NULL);
}

static void gf_open_cb(lv_event_t *event)
{
    (void)event;
    const os_view_t view = {.on_create = gf_create};
    os_view_push(&view);
}

static void gf_share_result(svc_mesh_tx_t result)
{
    if (s_wp_err) {
        lv_label_set_text(s_wp_err, result == SVC_MESH_TX_OK ? G(G_SHARED) : wp_direct_error(result));
        lv_obj_set_style_text_color(
            s_wp_err, lv_color_hex(result == SVC_MESH_TX_OK ? C_ACC_TXT : OS_C_BAD), 0);
        lv_obj_set_hidden(s_wp_err, false);
    }
}

static void gf_share_channel(lv_event_t *event)
{
    const uint8_t channel = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
    os_modal_close();
    gf_share_result(svc_mesh_waypoint_publish(s_wp, channel));
}

static void gf_share_node(lv_event_t *event)
{
    const uint32_t node = (uint32_t)(uintptr_t)lv_event_get_user_data(event);
    os_modal_close();
    gf_share_result(svc_mesh_waypoint_share(s_wp, node));
}

static void gf_share_cb(lv_event_t *event)
{
    (void)event;
    mesh_config_load(&s_cfg);
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    modal_caption(card, G(G_SHARE));
    modal_caption(card, G(G_ALERT_NOTE));
    lv_obj_t *list = box(card);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_style_max_height(list, lv_display_get_vertical_resolution(NULL) * 55 / 100, 0);
    lv_obj_set_height(list, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, OS_TOUCH_GAP, 0);
    body_scrolls(list);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (s_cfg.channels[i].enabled) {
            char name[48];
            chan_name((uint8_t)i, name, sizeof name);
            big_button(list, name, C_ACC_DIM, OS_C_TEXT, gf_share_channel, (void *)(uintptr_t)i);
        }
    }
    uint32_t nodes[SHARE_CHATS_MAX];
    uint32_t last[SHARE_CHATS_MAX];
    const int n = direct_chats(nodes, last, SHARE_CHATS_MAX);
    for (int i = 0; i < n; i++) {
        char who[64];
        node_label(nodes[i], who, sizeof who);
        big_button(list, who, C_ACC_DIM, OS_C_TEXT, gf_share_node, (void *)(uintptr_t)nodes[i]);
    }
}
