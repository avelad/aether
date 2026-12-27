/* Passive discovery lives in My node. Views observe a service-owned session;
 * closing a view removes its timer without stopping the exploration. */
static lv_obj_t *s_discovery_body, *s_discovery_content, *s_discovery_error;
static lv_obj_t *s_discovery_total, *s_discovery_start, *s_discovery_phase, *s_discovery_apply;
static lv_obj_t *s_discovery_runtime, *s_discovery_counts, *s_discovery_bar;
static lv_timer_t *s_discovery_timer;
static uint32_t s_discovery_selection, s_discovery_view_generation;
static uint32_t s_discovery_dwell = 300;
static unsigned s_discovery_page, s_discovery_detail;
EXT_RAM_BSS_ATTR static mesh_config_t s_discovery_latest, s_discovery_next;
static void discovery_view_render(void);

static void discovery_button_layout(lv_event_t *event)
{
    lv_obj_t *button = lv_event_get_target(event);
    lv_obj_t *label = lv_obj_get_child(button, 0);
    if (!label) {
        return;
    }
    const int32_t width = lv_obj_get_content_width(button);
    if (width <= 0) {
        return;
    }
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(label), &aether_font_26, 0, 0, width, LV_TEXT_FLAG_NONE);
    const int32_t height = size.y + 40 > OS_ROW_MIN ? size.y + 40 : OS_ROW_MIN;
    if (lv_obj_get_height(button) != height) {
        lv_obj_set_height(button, height);
    }
}
static lv_obj_t *discovery_button(
    lv_obj_t *parent, const char *label, bool primary, lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = config_button(parent, NULL, label, primary, cb, data);
    /* A content-sized flex track can stay above a minimum-height button's
     * centre. Use one centred label and a measured, explicit touch height. */
    lv_obj_set_layout(b, LV_LAYOUT_NONE);
    lv_obj_set_height(b, OS_ROW_MIN);
    lv_obj_set_style_pad_all(b, 20, 0);
    lv_obj_t *caption = lv_obj_get_child(b, 0);
    lv_obj_set_flex_grow(caption, 0);
    lv_obj_set_width(caption, LV_PCT(100));
    lv_obj_align(caption, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_event_cb(b, discovery_button_layout, LV_EVENT_SIZE_CHANGED, NULL);
    return b;
}
static lv_obj_t *discovery_card(lv_obj_t *parent)
{
    lv_obj_t *card = group_card(parent);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_pad_row(card, 16, 0);
    return card;
}
static void discovery_label(lv_obj_t *label, const char *value)
{
    if (strcmp(lv_label_get_text(label), value) != 0) {
        lv_label_set_text(label, value);
    }
}
static const char *discovery_error_text(svc_mesh_tx_t error)
{
    if (error == SVC_MESH_TX_NO_RADIO) {
        return J(J_NO_RADIO);
    }
    return J(error == SVC_MESH_TX_BUSY ? J_BUSY : J_NO_TARGET);
}
static void discovery_ui_error(const char *value)
{
    if (s_discovery_error) {
        discovery_label(s_discovery_error, value);
        lv_obj_set_hidden(s_discovery_error, !value[0]);
    }
}
static unsigned discovery_selected_count(uint32_t mask)
{
    unsigned n = 0;
    for (; mask; mask >>= 1) {
        n += mask & 1;
    }
    return n;
}
static void discovery_target_text(const mesh_discovery_target_t *target, char *out, size_t cap)
{
    const int kinds[] = {J_CURRENT, J_PRESET, J_COMMUNITY, J_SAVED};
    const char *kind = J(kinds[target->kind]);
    char mhz[24];
    os_fmt_mhz(mhz, sizeof mhz, target->radio.freq_hz, 3, 6);
    snprintf(out, cap, "%s · %s", kind, mhz);
}
static const char *discovery_name(const mesh_discovery_target_t *target)
{
    return !strcmp(target->name, "Custom") ? J(J_CUSTOM) : target->name;
}
static void discovery_setup_update(void)
{
    if (!s_discovery_total || !s_discovery_start) {
        return;
    }
    svc_mesh_discovery_t session;
    svc_mesh_discovery_snapshot(&session);
    char text[96];
    snprintf(text, sizeof text, J(J_TOTAL),
        discovery_selected_count(s_discovery_selection) * (unsigned)(s_discovery_dwell / 60));
    discovery_label(s_discovery_total, text);
    const bool valid = s_discovery_selection && session.start_error == SVC_MESH_TX_OK;
    if (valid) {
        lv_obj_remove_state(s_discovery_start, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_discovery_start, LV_STATE_DISABLED);
    }
    if (!s_discovery_selection) {
        discovery_ui_error(J(J_NO_TARGET));
    } else if (session.start_error != SVC_MESH_TX_OK) {
        discovery_ui_error(discovery_error_text(session.start_error));
    } else {
        discovery_ui_error("");
    }
}
static void discovery_checkbox(lv_event_t *event)
{
    const unsigned index = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    if (lv_obj_has_state(lv_event_get_target(event), LV_STATE_CHECKED)) {
        s_discovery_selection |= 1u << index;
    } else {
        s_discovery_selection &= ~(1u << index);
    }
    discovery_setup_update();
}
static void discovery_dwell_changed(lv_event_t *event)
{
    static const uint32_t times[] = {60, 300, 600, 900};
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(event));
    if (i < 4) {
        s_discovery_dwell = times[i];
    }
    discovery_setup_update();
}
static void discovery_start_clicked(lv_event_t *event)
{
    (void)event;
    const svc_mesh_tx_t result = svc_mesh_discovery_start(s_discovery_selection, s_discovery_dwell);
    if (result != SVC_MESH_TX_OK) {
        discovery_ui_error(discovery_error_text(result));
        return;
    }
    s_discovery_page = 1;
    discovery_view_render();
}
static void discovery_stop_confirmed(lv_event_t *event)
{
    (void)event;
    os_modal_close();
    svc_mesh_discovery_stop();
}
static void discovery_cancel_modal(lv_event_t *event)
{
    (void)event;
    os_modal_close();
}
static void discovery_stop_clicked(lv_event_t *event)
{
    (void)event;
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    config_caption(card, J(J_STOP_TITLE));
    config_caption(card, J(J_STOP_NOTE));
    discovery_button(card, J(J_STOP), true, discovery_stop_confirmed, NULL);
    discovery_button(card, J(J_CANCEL), false, discovery_cancel_modal, NULL);
}
static void discovery_repeat(lv_event_t *event)
{
    (void)event;
    const svc_mesh_tx_t result = svc_mesh_discovery_prepare();
    if (result != SVC_MESH_TX_OK) {
        discovery_ui_error(discovery_error_text(result));
        return;
    }
    svc_mesh_discovery_t session;
    svc_mesh_discovery_snapshot(&session);
    s_discovery_selection = session.selected;
    s_discovery_view_generation = session.generation;
    s_discovery_page = 0;
    discovery_view_render();
}
static void discovery_detail_clicked(lv_event_t *event)
{
    s_discovery_detail = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    s_discovery_page = 3;
    discovery_view_render();
}
static void discovery_results_clicked(lv_event_t *event)
{
    (void)event;
    s_discovery_page = 2;
    discovery_view_render();
}
static void discovery_apply_confirmed(lv_event_t *event)
{
    (void)event;
    os_modal_close();
    if (!mesh_config_load(&s_discovery_latest) ||
        !svc_mesh_discovery_config(
            s_discovery_detail, s_discovery_view_generation, &s_discovery_latest, &s_discovery_next)) {
        discovery_ui_error(J(J_STALE));
        return;
    }
    if (!mesh_config_save_selected_channels(&s_discovery_next)) {
        discovery_ui_error(J(J_SAVE_ERROR));
        return;
    }
    s_cfg = s_discovery_next;
    svc_mesh_reconfigure();
    if (s_discovery_apply) {
        lv_obj_add_state(s_discovery_apply, LV_STATE_DISABLED);
    }
    discovery_ui_error(J(J_APPLIED));
}
static void discovery_apply_clicked(lv_event_t *event)
{
    (void)event;
    mesh_discovery_target_t target;
    if (!svc_mesh_discovery_item(s_discovery_detail, &target, NULL)) {
        return;
    }
    char title[96];
    snprintf(title, sizeof title, J(J_APPLY_TITLE), discovery_name(&target));
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    config_caption(card, title);
    config_caption(card, J(J_APPLY_NOTE));
    discovery_button(card, J(J_CHANGE), true, discovery_apply_confirmed, NULL);
    discovery_button(card, J(J_CANCEL), false, discovery_cancel_modal, NULL);
}
static void discovery_metric_row(lv_obj_t *card, const char *label, const char *value)
{
    lv_obj_t *row = box(card);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(row, 8, 0);
    lv_obj_set_style_pad_column(row, 20, 0);
    lv_obj_t *name = text(row, label, &aether_font_26, OS_C_DIM);
    lv_obj_set_width(name, 0);
    lv_obj_set_flex_grow(name, 1);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *number = text(row, value, &aether_font_26, OS_C_TEXT);
    lv_obj_set_style_max_width(number, LV_PCT(45), 0);
    lv_label_set_long_mode(number, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(number, LV_TEXT_ALIGN_RIGHT, 0);
}
static void discovery_number_row(lv_obj_t *card, const char *label, unsigned value)
{
    char text[32];
    snprintf(text, sizeof text, "%u", value);
    discovery_metric_row(card, label, text);
}
static void discovery_progress_update(void)
{
    if (!s_discovery_runtime) {
        return;
    }
    svc_mesh_discovery_t session;
    svc_mesh_discovery_snapshot(&session);
    char text[160];
    char span[32];
    if (session.state == SVC_MESH_DISCOVERY_RESTORING) {
        discovery_label(s_discovery_runtime, J(J_RESTORING));
        return;
    }
    mesh_discovery_target_t target;
    mesh_discovery_result_t result;
    if (!svc_mesh_discovery_item(session.current, &target, &result)) {
        return;
    }
    const unsigned ordinal = discovery_selected_count(
        session.selected & (session.current == 31 ? UINT32_MAX : (1u << (session.current + 1)) - 1));
    snprintf(text, sizeof text, J(J_PROGRESS), ordinal, discovery_selected_count(session.selected));
    discovery_label(s_discovery_phase, text);
    os_fmt_span(span, sizeof span, session.remaining_s);
    snprintf(text, sizeof text, "%s · %s", discovery_name(&target), span);
    discovery_label(s_discovery_runtime, text);
    snprintf(text, sizeof text, J(J_COUNTS), (unsigned)result.nodes, (unsigned)result.packets);
    discovery_label(s_discovery_counts, text);
    const unsigned count = discovery_selected_count(session.selected);
    const uint32_t elapsed =
        session.dwell_s > session.remaining_s ? session.dwell_s - session.remaining_s : 0;
    if (count && session.dwell_s) {
        lv_bar_set_value(s_discovery_bar,
            (int32_t)(((ordinal ? ordinal - 1 : 0) * session.dwell_s + elapsed) * 100 /
                      (count * session.dwell_s)),
            LV_ANIM_OFF);
    }
}
static void discovery_target_row(lv_obj_t *card, unsigned i, const mesh_discovery_target_t *target)
{
    lv_obj_t *row = box(card);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, OS_ROW_MIN, 0);
    lv_obj_set_style_pad_ver(row, 16, 0);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *cb = lv_checkbox_create(row);
    lv_checkbox_set_text(cb, "");
    lv_obj_set_style_pad_all(cb, 0, 0);
    lv_obj_set_style_text_font(cb, &aether_font_26, 0);
    lv_obj_set_ext_click_area(cb, 20);
    if (s_discovery_selection & (1u << i)) {
        lv_obj_add_state(cb, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(cb, discovery_checkbox, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)i);
    lv_obj_t *middle = box(row);
    lv_obj_set_size(middle, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(middle, 1);
    lv_obj_set_flex_flow(middle, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(middle, 4, 0);
    lv_obj_t *name = text(middle, discovery_name(target), &aether_font_26, OS_C_TEXT);
    lv_obj_set_width(name, LV_PCT(100));
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_WRAP);
    char note[112];
    discovery_target_text(target, note, sizeof note);
    config_caption(middle, note);
    lv_obj_set_clickable(row, true);
    lv_obj_add_event_cb(row, telemetry_row_clicked, LV_EVENT_CLICKED, cb);
}
static void discovery_setup_render(lv_obj_t *left, lv_obj_t *right, const svc_mesh_discovery_t *session)
{
    lv_obj_t *card = discovery_card(left);
    config_caption(card, J(J_CHOOSE));
    for (unsigned i = 0; i < session->count; i++) {
        mesh_discovery_target_t target;
        if (!svc_mesh_discovery_item(i, &target, NULL)) {
            continue;
        }
        discovery_target_row(card, i, &target);
    }
    config_caption(left, J(J_TARGET_NOTE));
    card = discovery_card(right);
    config_caption(card, J(J_EVERY));
    lv_obj_t *dd = lv_dropdown_create(card);
    position_dropdown_options(dd, "1 min\n5 min\n10 min\n15 min");
    lv_obj_set_width(dd, LV_PCT(100));
    lv_obj_set_height(dd, OS_ROW_MIN);
    unsigned dwell = 3;
    if (s_discovery_dwell == 60) {
        dwell = 0;
    } else if (s_discovery_dwell == 300) {
        dwell = 1;
    } else if (s_discovery_dwell == 600) {
        dwell = 2;
    }
    lv_dropdown_set_selected(dd, dwell);
    lv_obj_add_event_cb(dd, discovery_dwell_changed, LV_EVENT_VALUE_CHANGED, NULL);
    s_discovery_total = config_caption(card, "");
    config_caption(right, J(J_PAUSE_NOTE));
    config_caption(right, J(J_LISTEN_ONLY));
    s_discovery_error = config_caption(right, "");
    lv_obj_set_style_text_color(s_discovery_error, lv_color_hex(OS_C_WARN), 0);
    s_discovery_start = discovery_button(right, J(J_START), true, discovery_start_clicked, NULL);
    config_caption(right, J(J_BRIEF));
    discovery_setup_update();
}
static void discovery_progress_render(lv_obj_t *left, lv_obj_t *right, const svc_mesh_discovery_t *session)
{
    lv_obj_t *card = discovery_card(left);
    config_caption(card, J(J_SCANNING));
    s_discovery_phase = config_caption(card, "");
    s_discovery_runtime = config_caption(card, "");
    s_discovery_bar = lv_bar_create(card);
    lv_obj_set_size(s_discovery_bar, LV_PCT(100), 12);
    s_discovery_counts = config_caption(card, "");
    card = discovery_card(right);
    config_caption(card, J(J_LISTEN_ONLY));
    char text[96];
    snprintf(text, sizeof text, J(J_RETURN), session->home);
    config_caption(card, text);
    discovery_button(right, J(J_STOP), false, discovery_stop_clicked, NULL);
    config_caption(right, J(J_BACKGROUND));
    discovery_progress_update();
}
static void discovery_results_render(lv_obj_t *left, lv_obj_t *right, const svc_mesh_discovery_t *session)
{
    int outcome = J_DONE;
    if (session->state == SVC_MESH_DISCOVERY_FAILED) {
        outcome = J_FAILED;
    } else if (session->state == SVC_MESH_DISCOVERY_STOPPED) {
        outcome = J_PARTIAL;
    }
    config_caption(left, J(outcome));
    char note[112];
    snprintf(note, sizeof note, J(J_RESTORED), session->home);
    config_caption(left, note);
    config_caption(left, J(J_RANK_NOTE));
    uint8_t order[MESH_DISCOVERY_MAX];
    const unsigned count = svc_mesh_discovery_rank(order);
    unsigned packets = 0;
    for (unsigned n = 0; n < count; n++) {
        const unsigned i = order[n];
        if (!(session->selected & (1u << i))) {
            continue;
        }
        mesh_discovery_target_t target;
        mesh_discovery_result_t result;
        svc_mesh_discovery_item(i, &target, &result);
        packets += result.packets;
        char counts[80];
        char label[192];
        snprintf(counts, sizeof counts, J(J_COUNTS), (unsigned)result.nodes, (unsigned)result.packets);
        const char *summary = counts;
        if (result.failed) {
            summary = J(J_TUNE_FAILED);
        } else if (!result.started) {
            summary = J(J_NOT_SCANNED);
        }
        const bool current = target.kind == MESH_DISCOVERY_CURRENT;
        snprintf(label, sizeof label, "%s\n%s%s%s", discovery_name(&target), summary, current ? "\n" : "",
            current ? J(J_CURRENT) : "");
        lv_obj_t *result_button =
            discovery_button(left, label, false, discovery_detail_clicked, (void *)(uintptr_t)i);
        lv_obj_set_style_text_align(lv_obj_get_child(result_button, 0), LV_TEXT_ALIGN_LEFT, 0);
    }
    if (!packets) {
        config_caption(right, J(J_QUIET));
    }
    config_caption(right, J(J_LAST));
    discovery_button(right, J(J_REPEAT), true, discovery_repeat, NULL);
    s_discovery_error = config_caption(right, "");
    lv_obj_set_hidden(s_discovery_error, true);
}
/* False when the result it shows is gone. */
static bool discovery_detail_render(lv_obj_t *left, lv_obj_t *right)
{
    mesh_discovery_target_t target;
    mesh_discovery_result_t result;
    if (!svc_mesh_discovery_item(s_discovery_detail, &target, &result)) {
        return false;
    }
    lv_obj_t *card = discovery_card(left);
    text(card, discovery_name(&target), &aether_font_32, OS_C_TEXT);
    char note[128];
    discovery_target_text(&target, note, sizeof note);
    config_caption(card, note);
    discovery_number_row(card, J(J_NODES), result.nodes);
    discovery_number_row(card, J(J_PACKETS), result.packets);
    discovery_number_row(card, J(J_DUPLICATES), result.duplicates);
    os_fmt_span(note, sizeof note, result.elapsed_s);
    discovery_metric_row(card, J(J_ELAPSED), note);
    if (result.samples) {
        os_fmt_unit(note, sizeof note, result.median_snr_x4 / 4.0, 1, "dB");
        discovery_metric_row(card, J(J_SNR), note);
        os_fmt_dbm(note, sizeof note, result.median_rssi);
        discovery_metric_row(card, J(J_RSSI), note);
    }
    if (result.limited) {
        config_caption(right, J(J_LIMITED));
    }
    if (target.kind == MESH_DISCOVERY_CURRENT) {
        config_caption(right, J(J_CURRENT_NOTE));
    } else if (result.packets) {
        s_discovery_apply = discovery_button(right, J(J_CHANGE), true, discovery_apply_clicked, NULL);
    } else if (result.failed) {
        config_caption(right, J(J_TUNE_FAILED));
    } else {
        config_caption(right, J(result.started ? J_QUIET : J_NOT_SCANNED));
    }
    discovery_button(right, J(J_RESULTS), false, discovery_results_clicked, NULL);
    s_discovery_error = config_caption(right, "");
    lv_obj_set_style_text_color(s_discovery_error, lv_color_hex(OS_C_WARN), 0);
    lv_obj_set_hidden(s_discovery_error, true);
    return true;
}
static void discovery_view_render(void)
{
    if (!s_discovery_content) {
        return;
    }
    lv_obj_remove_event_cb(s_discovery_content, split_size_cb);
    lv_obj_clean(s_discovery_content);
    s_discovery_error = s_discovery_total = s_discovery_start = s_discovery_phase = NULL;
    s_discovery_runtime = s_discovery_counts = s_discovery_bar = s_discovery_apply = NULL;
    svc_mesh_discovery_t session;
    svc_mesh_discovery_snapshot(&session);
    lv_obj_t *left;
    lv_obj_t *right;
    split_create(s_discovery_content, &left, &right);
    if (s_discovery_page == 0) {
        discovery_setup_render(left, right, &session);
    } else if (s_discovery_page == 1) {
        discovery_progress_render(left, right, &session);
    } else if (s_discovery_page == 2) {
        discovery_results_render(left, right, &session);
    } else if (!discovery_detail_render(left, right)) {
        return;
    }
    lv_obj_update_layout(s_discovery_body);
    lv_obj_scroll_to_y(s_discovery_body, 0, LV_ANIM_OFF);
}
static void discovery_view_tick(lv_timer_t *timer)
{
    (void)timer;
    if (!s_discovery_content) {
        return;
    }
    svc_mesh_discovery_t session;
    svc_mesh_discovery_snapshot(&session);
    if (session.active && s_discovery_page != 1) {
        s_discovery_page = 1;
        discovery_view_render();
    } else if (!session.active && s_discovery_page == 1) {
        s_discovery_page = 2;
        discovery_view_render();
    } else if (s_discovery_page == 0) {
        discovery_setup_update();
    } else if (s_discovery_page == 1) {
        discovery_progress_update();
    }
}
static void discovery_view_destroy(void)
{
    if (s_discovery_timer) {
        lv_timer_delete(s_discovery_timer);
    }
    s_discovery_timer = NULL;
    s_discovery_body = s_discovery_content = s_discovery_error = NULL;
}
static void discovery_view_create(lv_obj_t *root)
{
    s_discovery_body = config_body_section(root, J(J_TITLE), SEC_OWN);
    s_discovery_content = box(s_discovery_body);
    lv_obj_set_size(s_discovery_content, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_discovery_content, LV_FLEX_FLOW_COLUMN);
    discovery_view_render();
    s_discovery_timer = lv_timer_create(discovery_view_tick, 500, NULL);
}
static void discovery_open(lv_event_t *event)
{
    (void)event;
    svc_mesh_discovery_t session;
    svc_mesh_discovery_snapshot(&session);
    if (session.active) {
        s_discovery_page = 1;
    } else if (session.state >= SVC_MESH_DISCOVERY_DONE) {
        s_discovery_page = 2;
    } else {
        svc_mesh_discovery_prepare();
        svc_mesh_discovery_snapshot(&session);
        s_discovery_selection = session.selected;
        s_discovery_page = 0;
    }
    s_discovery_view_generation = session.generation;
    const os_view_t view = {.on_create = discovery_view_create, .on_destroy = discovery_view_destroy};
    os_view_push(&view);
}
