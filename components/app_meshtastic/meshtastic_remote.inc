/* Queries and received telemetry belong to the selected node. View creation
 * and refresh are read-only; only the two explicit actions transmit. */
#include "app_meshtastic_i18n_R.inc"
#include "meshtastic_remote_labels.inc"

static const char *R(int id)
{
    const char *s = R_STR[os_i18n_lang()][id];
    return s ? s : R_STR[OS_LANG_EN][id];
}
static const int REMOTE_KINDS[] = {R_KIND_POSITION, R_KIND_DEVICE, R_KIND_ENVIRONMENT, R_KIND_AIR,
    R_KIND_POWER, R_KIND_HEALTH, R_KIND_SOIL, R_KIND_HOST, R_KIND_LOCAL, R_KIND_TRAFFIC};
static const uint8_t REMOTE_VARIANTS[] = {0, 2, 3, 4, 5, 7, 11, 8, 6, 9};

typedef struct {
    lv_obj_t *root, *readings, *position_status, *telemetry_status, *position_button, *telemetry_button;
    lv_obj_t *body, *left, *right;
    lv_timer_t *timer;
    uint32_t target, revision;
    svc_mesh_query_kind_t kind;
    svc_mesh_tx_t errors[2];
    bool wake_held;
    bool layout_ready, wide;
} remote_node_t;
static uint32_t s_remote_target;
static svc_mesh_query_kind_t s_remote_kind = SVC_MESH_QUERY_DEVICE;
static const char *trace_tx_error(svc_mesh_tx_t error);

static const char *remote_field_label(const char *name)
{
    for (unsigned i = 0; i < sizeof REMOTE_LABELS / sizeof REMOTE_LABELS[0]; i++) {
        if (!strcmp(REMOTE_LABELS[i].name, name)) {
            return R(REMOTE_LABELS[i].label);
        }
    }
    return "—";
}

static void remote_readings(remote_node_t *ctx)
{
    lv_obj_clean(ctx->readings);
    lv_obj_t *title = text(ctx->readings, R(R_RECEIVED), &aether_font_26, OS_C_TEXT);
    lv_obj_set_width(title, LV_PCT(100));
    text(ctx->readings, R(REMOTE_KINDS[ctx->kind]), &aether_font_20, C_ACC_TXT);
    mesh_telemetry_report_t report;
    if (!svc_mesh_telemetry_snapshot(ctx->target, REMOTE_VARIANTS[ctx->kind], &report)) {
        lv_obj_t *missing = text(ctx->readings, R(R_EMPTY), &aether_font_20, OS_C_DIM);
        lv_obj_set_width(missing, LV_PCT(100));
        lv_label_set_long_mode(missing, LV_LABEL_LONG_MODE_WRAP);
        return;
    }
    char age[32];
    char when[96];
    ago(age, sizeof age, report.heard_s, now_s());
    snprintf(when, sizeof when, M(M_HEARD_AGO), age);
    text(ctx->readings, when, &aether_font_20, OS_C_FAINT);
    for (unsigned i = 0; i < report.count; i++) {
        const mesh_telemetry_value_t *value = &report.values[i];
        const mesh_telemetry_field_t *field = mesh_telemetry_field(report.variant, value->field);
        if (!field) {
            continue;
        }
        char formatted[96];
        if (!strcmp(field->name, "uptime_seconds") && value->integer <= UINT32_MAX) {
            os_fmt_span(formatted, sizeof formatted, (uint32_t)value->integer);
        } else if (report.variant == 2 && value->field == 1 && value->integer > 100) {
            snprintf(formatted, sizeof formatted, "%s", M(M_EXTERNAL_POWER));
        } else if (report.variant == 8 && value->field >= 6 && value->field <= 8) {
            os_fmt_num(formatted, sizeof formatted, value->integer / 100.0, 2, 2);
        } else if (field->wire == MESH_PB_I32) {
            char number[24];
            os_fmt_num(number, sizeof number, value->real, 0, 2);
            snprintf(formatted, sizeof formatted, "%s%s%s", number, field->unit[0] ? " " : "", field->unit);
        } else if (field->signed_value) {
            snprintf(formatted, sizeof formatted, "%ld%s%s", (long)(int32_t)(uint32_t)value->integer,
                field->unit[0] ? " " : "", field->unit);
        } else {
            snprintf(formatted, sizeof formatted, "%llu%s%s", (unsigned long long)value->integer,
                field->unit[0] ? " " : "", field->unit);
        }
        lv_obj_t *row = box(ctx->readings);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_ver(row, 12, 0);
        lv_obj_set_style_pad_row(row, 6, 0);
        lv_obj_t *label = text(row, remote_field_label(field->name), &aether_font_20, OS_C_DIM);
        lv_obj_set_width(label, LV_PCT(100));
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_t *reading = text(row, formatted, &aether_font_32, OS_C_TEXT);
        lv_obj_set_width(reading, LV_PCT(100));
        lv_label_set_long_mode(reading, LV_LABEL_LONG_MODE_WRAP);
    }
    if (report.text[0]) {
        lv_obj_t *value = text(ctx->readings, report.text, &aether_font_26, OS_C_TEXT);
        lv_obj_set_width(value, LV_PCT(100));
        lv_label_set_long_mode(value, LV_LABEL_LONG_MODE_WRAP);
    }
    lv_obj_t *note = text(ctx->readings, R(R_RX_ONLY), &aether_font_20, OS_C_FAINT);
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
}

static void remote_status(remote_node_t *ctx)
{
    bool waiting = false;
    for (unsigned i = 0; i < 2; i++) {
        const svc_mesh_query_kind_t kind = i ? ctx->kind : SVC_MESH_QUERY_POSITION;
        svc_mesh_query_t q;
        svc_mesh_query_snapshot(ctx->target, kind, &q);
        const bool active = q.state == SVC_MESH_QUERY_QUEUED || q.state == SVC_MESH_QUERY_WAITING;
        waiting |= active;
        lv_obj_t *button = i ? ctx->telemetry_button : ctx->position_button;
        lv_obj_t *label = i ? ctx->telemetry_status : ctx->position_status;
        if (q.cooldown_s || active) {
            lv_obj_add_state(button, LV_STATE_DISABLED);
        } else {
            lv_obj_remove_state(button, LV_STATE_DISABLED);
        }
        char value[256];
        if (ctx->errors[i] != SVC_MESH_TX_OK) {
            snprintf(value, sizeof value, "%s", trace_tx_error(ctx->errors[i]));
        } else {
            const int labels[] = {R_IDLE, R_QUEUED, R_WAITING, R_DONE, R_TIMEOUT, R_FAILED};
            snprintf(value, sizeof value, "%s", R(labels[q.state]));
        }
        if (q.cooldown_s && !active) {
            char cooldown[80];
            snprintf(cooldown, sizeof cooldown, R(R_COOLDOWN), (unsigned)q.cooldown_s);
            const size_t n = strlen(value);
            snprintf(value + n, sizeof value - n, " · %s", cooldown);
        }
        if (strcmp(lv_label_get_text(label), value) != 0) {
            lv_label_set_text(label, value);
        }
        lv_obj_set_style_text_color(
            label, lv_color_hex(q.state == SVC_MESH_QUERY_RECEIVED ? OS_C_GOOD : OS_C_DIM), 0);
    }
    if (waiting && !ctx->wake_held) {
        os_power_wake_lock();
        ctx->wake_held = true;
    } else if (!waiting && ctx->wake_held) {
        os_power_wake_unlock();
        ctx->wake_held = false;
    }
}

static void remote_tick(lv_timer_t *timer)
{
    remote_node_t *ctx = lv_timer_get_user_data(timer);
    remote_status(ctx);
    const uint32_t rev = svc_mesh_query_revision();
    if (rev != ctx->revision) {
        ctx->revision = rev;
        remote_readings(ctx);
    }
}
static void remote_query(lv_event_t *e)
{
    remote_node_t *ctx = lv_event_get_user_data(e);
    const bool position = lv_event_get_target(e) == ctx->position_button;
    ctx->errors[position ? 0 : 1] =
        svc_mesh_query_start(ctx->target, position ? SVC_MESH_QUERY_POSITION : ctx->kind);
    remote_status(ctx);
}
static void remote_select(lv_event_t *e)
{
    remote_node_t *ctx = lv_event_get_user_data(e);
    const unsigned selected = lv_dropdown_get_selected(lv_event_get_target(e)) + 1;
    if (selected >= SVC_MESH_QUERY_COUNT) {
        return;
    }
    ctx->kind = (svc_mesh_query_kind_t)selected;
    s_remote_target = ctx->target;
    s_remote_kind = ctx->kind;
    ctx->errors[1] = SVC_MESH_TX_OK;
    remote_status(ctx);
    remote_readings(ctx);
}

/* Reparent the existing cards once per orientation change. The detail keeps
 * its metadata first in portrait; no widgets are built from a size event. */
static void remote_layout(lv_event_t *event)
{
    remote_node_t *ctx = lv_event_get_user_data(event);
    const bool wide = screen_wide();
    if (ctx->layout_ready && ctx->wide == wide) {
        return;
    }
    ctx->layout_ready = true;
    ctx->wide = wide;
    lv_obj_set_parent(ctx->root, wide ? ctx->left : ctx->right);
    if (wide) {
        lv_obj_move_to_index(ctx->readings, 0);
    } else {
        lv_obj_move_to_index(ctx->readings, -1);
        lv_obj_move_to_index(ctx->root, -1);
    }
}

static void remote_deleted(lv_event_t *e)
{
    remote_node_t *ctx = lv_event_get_user_data(e);
    lv_obj_remove_event_cb_with_user_data(ctx->body, remote_layout, ctx);
    if (ctx->timer) {
        lv_timer_delete(ctx->timer);
    }
    if (ctx->wake_held) {
        os_power_wake_unlock();
    }
    lv_free(ctx);
}

static void remote_node_create(lv_obj_t *body, lv_obj_t *left, lv_obj_t *right, uint32_t target)
{
    remote_node_t *ctx = lv_malloc_zeroed(sizeof *ctx);
    if (!ctx) {
        return;
    }
    ctx->target = target;
    ctx->body = body;
    ctx->left = left;
    ctx->right = right;
    ctx->kind = s_remote_target == target ? s_remote_kind : SVC_MESH_QUERY_DEVICE;
    ctx->root = group_card(left);
    ctx->readings = group_card(right);
    lv_obj_set_style_pad_all(ctx->root, 20, 0);
    lv_obj_set_style_pad_row(ctx->root, 12, 0);
    lv_obj_set_style_pad_all(ctx->readings, 20, 0);
    lv_obj_set_style_pad_row(ctx->readings, 12, 0);
    lv_obj_add_event_cb(ctx->root, remote_deleted, LV_EVENT_DELETE, ctx);
    text(ctx->root, R(R_TITLE), &aether_font_26, OS_C_TEXT);
    ctx->position_button = wide_button(ctx->root, AETHER_SYM_PIN, R(R_POSITION), false, remote_query, ctx);
    ctx->position_status = text(ctx->root, "", &aether_font_20, OS_C_DIM);
    lv_obj_set_width(ctx->position_status, LV_PCT(100));
    lv_label_set_long_mode(ctx->position_status, LV_LABEL_LONG_MODE_WRAP);
    text(ctx->root, R(R_TYPE), &aether_font_20, OS_C_DIM);
    lv_obj_t *dd = lv_dropdown_create(ctx->root);
    lv_obj_set_width(dd, LV_PCT(100));
    lv_obj_set_height(dd, OS_ROW_MIN);
    lv_obj_set_style_text_font(dd, &aether_font_20, 0);
    char options[512] = "";
    size_t used = 0;
    for (unsigned k = 1; k < SVC_MESH_QUERY_COUNT; k++) {
        used +=
            snprintf(options + used, sizeof options - used, "%s%s", k > 1 ? "\n" : "", R(REMOTE_KINDS[k]));
    }
    lv_dropdown_set_options(dd, options);
    lv_dropdown_set_selected(dd, ctx->kind - 1);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_set_style_text_font(list, &aether_font_20, 0);
    lv_obj_set_style_text_line_space(
        list, OS_ROW_MIN - lv_font_get_line_height(&aether_font_20), LV_PART_MAIN);
    lv_obj_add_event_cb(dd, remote_select, LV_EVENT_VALUE_CHANGED, ctx);
    ctx->telemetry_button =
        wide_button(ctx->root, AETHER_SYM_REFRESH, R(R_TELEMETRY), true, remote_query, ctx);
    ctx->telemetry_status = text(ctx->root, "", &aether_font_20, OS_C_DIM);
    lv_obj_set_width(ctx->telemetry_status, LV_PCT(100));
    lv_label_set_long_mode(ctx->telemetry_status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *note = text(ctx->root, R(R_NOTE), &aether_font_20, OS_C_FAINT);
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
    ctx->revision = svc_mesh_query_revision();
    remote_readings(ctx);
    remote_status(ctx);
    lv_obj_add_event_cb(body, remote_layout, LV_EVENT_SIZE_CHANGED, ctx);
    lv_obj_send_event(body, LV_EVENT_SIZE_CHANGED, NULL);
    ctx->timer = lv_timer_create(remote_tick, 250, ctx);
}
