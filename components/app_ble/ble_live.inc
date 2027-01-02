/* One characteristic as the device sends it: the value, how old it is and its last
 * minute. The link is held while the screen is open, and nothing else is heard. */

#define LIVE_SPAN_MS  60000
#define LIVE_STEP_MS  500 /* apart, two points of the chart */
#define LIVE_MAX      (LIVE_SPAN_MS / LIVE_STEP_MS + 2)
#define LIVE_CHART_H  220

typedef struct {
    uint32_t at;
    float v;
} live_point_t;

EXT_RAM_BSS_ATTR static live_point_t s_live_pt[LIVE_MAX];
EXT_RAM_BSS_ATTR static lv_point_precise_t s_live_xy[LIVE_MAX];
static int s_live_n;
static ble_value_state_t s_live_state;
static ble_value_kind_t s_live_kind;
static double s_live_now;
static bool s_live_has;      /* a value was decoded, or bytes arrived */
static uint32_t s_live_seen; /* updates already taken in */
static uint32_t s_live_at;   /* when the last one came */
static char s_live_uuid[GATT_UUID_LEN];

static lv_obj_t *s_live_root, *s_live_value, *s_live_unit, *s_live_when, *s_live_ring;
static lv_obj_t *s_live_frame, *s_live_line, *s_live_range, *s_live_retry, *s_live_note;
static lv_timer_t *s_live_tick;
static bool s_live_wide;

static const char *live_kind_name(ble_value_kind_t kind)
{
    switch (kind) {
    case BLE_VALUE_HEART:
        return T(T_SVC_HEART);
    case BLE_VALUE_TEMPERATURE:
        return T(T_TEMP);
    case BLE_VALUE_HUMIDITY:
        return T(T_V_HUMIDITY);
    case BLE_VALUE_PRESSURE:
        return T(T_V_PRESSURE);
    case BLE_VALUE_BATTERY:
        return T(T_BATTERY);
    case BLE_VALUE_POWER:
        return T(T_V_POWER);
    case BLE_VALUE_SPEED:
        return T(T_V_SPEED);
    case BLE_VALUE_CADENCE:
        return T(T_V_CADENCE);
    case BLE_VALUE_WHEEL:
        return T(T_V_WHEEL);
    default:
        return NULL;
    }
}

static const char *live_unit(ble_value_kind_t kind)
{
    switch (kind) {
    case BLE_VALUE_HEART:
        return T(T_V_BPM);
    case BLE_VALUE_TEMPERATURE:
        return "°C";
    case BLE_VALUE_HUMIDITY:
    case BLE_VALUE_BATTERY:
        return "%";
    case BLE_VALUE_PRESSURE:
        return "hPa";
    case BLE_VALUE_POWER:
        return "W";
    case BLE_VALUE_SPEED:
        return "km/h";
    case BLE_VALUE_CADENCE:
    case BLE_VALUE_WHEEL:
        return "rpm";
    default:
        return "";
    }
}

static int live_decimals(ble_value_kind_t kind)
{
    return kind == BLE_VALUE_TEMPERATURE || kind == BLE_VALUE_HUMIDITY || kind == BLE_VALUE_PRESSURE ||
           kind == BLE_VALUE_SPEED;
}

static void live_add_point(uint32_t now, double v)
{
    while (s_live_n && (uint32_t)(now - s_live_pt[0].at) > LIVE_SPAN_MS) {
        memmove(s_live_pt, s_live_pt + 1, (size_t)--s_live_n * sizeof s_live_pt[0]);
    }
    /* A sensor that sends many a second moves the last point instead. */
    const bool crowded =
        s_live_n > 1 && (uint32_t)(now - s_live_pt[s_live_n - 2].at) < LIVE_STEP_MS;
    if (!crowded && s_live_n < LIVE_MAX) {
        s_live_n++;
    }
    s_live_pt[s_live_n - 1] = (live_point_t){.at = now, .v = (float)v};
}

/* Takes in what has come since the last time. */
static void live_take(const gatt_result_t *g)
{
    if (g->live_updates == s_live_seen) {
        return;
    }
    s_live_seen = g->live_updates;
    if (!g->live_updates) {
        return;
    }
    const uint32_t now = lv_tick_get();
    s_live_at = now;
    s_live_kind = ble_value_kind(g->live_uuid, g->live_data, g->live_len);
    if (s_live_kind == BLE_VALUE_NONE) {
        s_live_has = true;
    } else if (ble_value_decode(g->live_uuid, g->live_data, g->live_len, &s_live_state, now, &s_live_now)) {
        s_live_has = true;
        live_add_point(now, s_live_now);
    }
}

static void live_chart_paint(void)
{
    const int32_t w = lv_obj_get_content_width(s_live_frame);
    const int32_t h = lv_obj_get_content_height(s_live_frame);
    const bool drawn = s_live_n > 1 && w > 8 && h > 8;
    lv_obj_set_hidden(s_live_line, !drawn);
    if (!s_live_n) {
        detail_text(s_live_range, "");
        return;
    }
    float lo = s_live_pt[0].v;
    float hi = lo;
    for (int i = 1; i < s_live_n; i++) {
        lo = s_live_pt[i].v < lo ? s_live_pt[i].v : lo;
        hi = s_live_pt[i].v > hi ? s_live_pt[i].v : hi;
    }
    char a[24];
    char b[24];
    char t[64];
    const int dec = live_decimals(s_live_kind);
    os_fmt_num(a, sizeof a, lo, dec, dec);
    os_fmt_num(b, sizeof b, hi, dec, dec);
    if (strcmp(a, b) != 0) {
        snprintf(t, sizeof t, "%s – %s %s", a, b, live_unit(s_live_kind));
    } else {
        snprintf(t, sizeof t, "%s %s", a, live_unit(s_live_kind));
    }
    detail_text(s_live_range, t);
    if (!drawn) {
        return;
    }
    /* A value that hardly moves is a level line, not noise blown up to the frame. */
    const float least = dec ? 1.0f : 4.0f;
    if (hi - lo < least) {
        const float mid = (hi + lo) / 2;
        lo = mid - least / 2;
        hi = mid + least / 2;
    }
    const uint32_t end = s_live_pt[s_live_n - 1].at;
    for (int i = 0; i < s_live_n; i++) {
        const float age = (float)(uint32_t)(end - s_live_pt[i].at) / LIVE_SPAN_MS;
        s_live_xy[i].x = (lv_value_precise_t)(4 + (float)(w - 8) * (1 - age));
        s_live_xy[i].y = (lv_value_precise_t)(4 + (float)(h - 8) * (hi - s_live_pt[i].v) / (hi - lo));
    }
    lv_line_set_points(s_live_line, s_live_xy, (uint32_t)s_live_n);
}

static void live_value_paint(const gatt_result_t *g)
{
    char t[GATT_LIVE_LEN * 3 + 1] = "—";
    if (s_live_has && s_live_kind == BLE_VALUE_NONE) {
        size_t n = 0;
        for (uint8_t i = 0; i < g->live_len; i++) {
            n += (size_t)snprintf(t + n, sizeof t - n, i ? " %02X" : "%02X", g->live_data[i]);
        }
    } else if (s_live_has) {
        const int dec = live_decimals(s_live_kind);
        os_fmt_num(t, sizeof t, s_live_now, dec, dec);
    }
    detail_text(s_live_value, t);
    detail_text(s_live_unit, s_live_has ? live_unit(s_live_kind) : "");
}

static void live_paint(void)
{
    const gatt_result_t *g = svc_gatt_result();
    const bool lost = g->state == GATT_FAILED || g->state == GATT_CANCELLED;
    const bool live = g->state == GATT_LIVE;
    live_take(g);
    live_value_paint(g);
    if (s_live_frame) {
        live_chart_paint();
    }
    const uint32_t age_s = (uint32_t)(lv_tick_get() - s_live_at) / 1000;
    char ago[48];
    char t[192];
    os_fmt_ago(ago, sizeof ago, age_s);
    if (lost && s_live_has) {
        const bool fresh = !strcmp(ago, os_word(OS_W_NOW));
        snprintf(t, sizeof t, "%s%s%s", T(T_LIVE_LOST), fresh ? "" : " · ", fresh ? "" : ago);
    } else if (lost) {
        snprintf(t, sizeof t, "%s",
            g->err == GATT_ERR_AUTH ? T(T_FAIL_AUTH) : detail_error_text(g->err ? g->err : GATT_ERR_OTHER));
    } else if (!live) {
        snprintf(t, sizeof t, "%s", os_word(OS_W_CONNECTING));
    } else if (!s_live_has) {
        snprintf(t, sizeof t, "%s", T(T_LIVE_WAITING));
    } else {
        ago[0] = (char)toupper((unsigned char)ago[0]); /* ASCII in the six languages */
        snprintf(t, sizeof t, "%s", ago);
    }
    detail_text(s_live_when, t);
    lv_obj_set_style_text_color(s_live_when, lv_color_hex(lost ? OS_C_BAD : OS_C_DIM), 0);
    lv_obj_set_style_text_color(s_live_value, lv_color_hex(live && s_live_has ? OS_C_WHITE : OS_C_FAINT), 0);
    lv_obj_set_hidden(s_live_ring, lost || (live && s_live_has));
    lv_obj_set_hidden(s_live_retry, !lost);
    lv_obj_set_hidden(s_live_note, lost); /* the scanner is back already */
    if (s_live_frame) {
        lv_obj_set_hidden(lv_obj_get_parent(s_live_frame), lost && !s_live_n);
    }
}

static void live_retry_cb(lv_event_t *ev)
{
    LV_UNUSED(ev);
    s_live_seen = 0;
    s_live_state = (ble_value_state_t){0};
    svc_gatt_live(s_live_uuid);
    live_paint();
}

static void live_build(lv_obj_t *root)
{
    lv_obj_t *page = os_scroller(root, 16);
    lv_obj_set_style_pad_hor(page, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(page, 16, LV_PART_MAIN);
    const char *name = live_kind_name(s_live_kind);
    lv_obj_t *title = detail_label(page, name ? name : s_live_uuid, OS_C_WHITE);
    lv_obj_set_style_text_font(title, &aether_font_32, 0);
    detail_label(
        page, s_detail_snapshot.has_name ? s_detail_snapshot.name : T(T_UNNAMED), OS_C_DIM);

    lv_obj_t *body = os_flex(page, s_live_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, 16);
    lv_obj_t *left = os_column(body, 16);
    os_fill_width(left);
    lv_obj_t *card = os_card(left);
    lv_obj_t *line = os_row(card, 12);
    s_live_value = lv_label_create(line);
    if (name) {
        lv_obj_set_style_text_font(s_live_value, &aether_display_64, 0);
        lv_obj_set_flex_align(line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    } else {
        lv_obj_set_width(s_live_value, LV_PCT(100));
        lv_label_set_long_mode(s_live_value, LV_LABEL_LONG_MODE_WRAP);
    }
    s_live_unit = os_label(line, "", &aether_font_26, OS_C_DIM);
    if (name) {
        lv_obj_set_style_pad_bottom(s_live_unit, 10, LV_PART_MAIN);
    }
    lv_obj_t *state = os_row(card, 12);
    s_live_ring = os_loading(state, OS_LOADING_SMALL, OS_C_BLUE);
    s_live_when = detail_label(state, "", OS_C_DIM);
    lv_obj_set_width(s_live_when, 0);
    lv_obj_set_flex_grow(s_live_when, 1);
    s_live_retry = os_button_main(card, os_word(OS_W_TRY_AGAIN), OS_C_BLUE, live_retry_cb, NULL);

    s_live_frame = s_live_line = s_live_range = NULL;
    if (name) {
        lv_obj_t *right = s_live_wide ? os_column(body, 16) : left;
        os_fill_width(right);
        lv_obj_t *chart = os_card(right);
        s_live_frame = os_box(chart);
        lv_obj_set_size(s_live_frame, LV_PCT(100), LIVE_CHART_H);
        s_live_line = lv_line_create(s_live_frame);
        lv_obj_set_style_line_width(s_live_line, 4, LV_PART_MAIN);
        lv_obj_set_style_line_rounded(s_live_line, true, LV_PART_MAIN);
        lv_obj_set_style_line_color(s_live_line, lv_color_hex(OS_C_BLUE), LV_PART_MAIN);
        s_live_range = lv_obj_get_child(lv_obj_get_parent(os_pair(chart, T(T_LIVE_MINUTE), "", OS_C_TEXT)), 1);
    }
    s_live_note = lv_obj_get_parent(os_notice(left, OS_NOTICE_INFO, T(T_LIVE_PAUSED)));
    lv_obj_update_layout(page);
    live_paint();
}

static void live_resize(lv_event_t *ev)
{
    LV_UNUSED(ev);
    if (s_live_root && os_wide() != s_live_wide) {
        s_live_wide = os_wide();
        lv_obj_clean(s_live_root);
        live_build(s_live_root);
    }
}

static void live_tick_cb(lv_timer_t *timer)
{
    LV_UNUSED(timer);
    svc_gatt_poll(lv_tick_get());
    live_paint();
}

static void live_create(lv_obj_t *root)
{
    s_live_root = root;
    s_live_wide = os_wide();
    s_live_n = 0;
    s_live_seen = 0;
    s_live_has = false;
    s_live_state = (ble_value_state_t){0};
    s_live_kind = ble_value_kind(s_live_uuid, NULL, 0);
    svc_gatt_live(s_live_uuid);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    live_build(root);
    lv_obj_add_event_cb(root, live_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_live_tick = lv_timer_create(live_tick_cb, 200, NULL);
}

static void live_destroy(void)
{
    if (s_live_tick) {
        lv_timer_delete(s_live_tick);
        s_live_tick = NULL;
    }
    s_live_root = NULL;
    svc_gatt_live_stop();
}

static void live_open(lv_event_t *ev)
{
    const size_t index = (size_t)(uintptr_t)lv_event_get_user_data(ev);
    const gatt_result_t *g = svc_gatt_result();
    if (index >= g->chr_count || g->state != GATT_DONE) {
        return;
    }
    snprintf(s_live_uuid, sizeof s_live_uuid, "%s", g->chr[index].uuid);
    const os_view_t view = {.on_create = live_create, .on_destroy = live_destroy};
    os_view_push(&view);
}
