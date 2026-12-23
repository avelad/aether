/*
 * API 1.5's test app, never published: the board's position (os_location.h),
 * points on Maps (os_map.h) and LoRa receive (os_rf.h), with the shape of
 * data an APRS receiver has -- stations, a repeater object, weather, a moving
 * car -- and a full layer of OS_MAP_POINTS_MAX. What it draws is text for a
 * test to read. It stops neither the position nor the radio when it closes:
 * the loader does.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "os_location.h"
#include "os_map.h"
#include "os_rf.h"
#include "os_time.h"

static lv_obj_t *s_where;
static lv_obj_t *s_put;
static lv_obj_t *s_lora;
static os_rf_session_t *s_rf;
static unsigned s_heard;
static double s_lat = 40.4168; /* the middle of Madrid, until there is a fix */
static double s_lon = -3.7038;

static void tick(lv_timer_t *t)
{
    (void)t;
    os_location_t l = {.size = sizeof l};
    static const char *const STATE[] = {"stopped", "off", "searching", "fix"};
    if (os_location_get(&l)) {
        lv_label_set_text_fmt(s_where, "Position: %.4f %.4f, %.0f m", l.lat, l.lon, (double)l.accuracy_m);
        s_lat = l.lat;
        s_lon = l.lon;
    } else {
        lv_label_set_text_fmt(s_where, "Position: %s", STATE[l.state]);
    }
    uint8_t buf[256];
    os_rf_rec_t r = {.size = sizeof r};
    while (s_rf && os_rf_read(s_rf, &r, buf, sizeof buf, 0)) {
        if (r.type == OS_RF_REC_LORA) {
            s_heard++;
            lv_label_set_text_fmt(s_lora, "LoRa: %u, last SF%u, %.1f dBm, %lu bytes", s_heard, r.lora_sf,
                r.rssi_x2 / 2.0, (unsigned long)r.bytes);
        }
        r = (os_rf_rec_t){.size = sizeof r};
    }
}

static void put_few(lv_event_t *e)
{
    (void)e;
    static const struct {
        const char *id, *kind, *via, *detail;
        double north, east;
        int age_s;
        os_map_symbol_t symbol;
    } P[] = {
        {"N0CALL-10", "Digipeater", "", "-101 dBm", 0.0085, -0.0130, 60, OS_MAP_ANTENNA},
        {"N0CALL-7", "Car", "via N0CALL-10", "-121 dBm \xC2\xB7 48 km/h", 0.0065, 0.0125, 240, OS_MAP_CAR},
        {"REP-DEMO", "Repeater", "via N0CALL-10", "438.200 MHz, -7.6 MHz, 88.5 Hz", 0.0125, -0.0005, 4000,
            OS_MAP_FLAG},
        {"N0CALL-13", "Weather station", "", "14 \xC2\xB0\x43, 62 %", -0.0035, 0.0125, 90000, OS_MAP_WEATHER},
        /* As it can come over the air: a byte that is not UTF-8 in the text. */
        {"N0CALL-9", "Person", "", "Hola \xE1!", -0.0080, -0.0090, 0, OS_MAP_PERSON},
    };
    const int64_t now = os_time_is_set() ? os_time_now() : 0;
    os_map_point_t points[sizeof P / sizeof *P + 1] = {0};
    for (size_t i = 0; i < sizeof P / sizeof *P; i++) {
        os_map_point_t *p = &points[i];
        snprintf(p->id, sizeof p->id, "%s", P[i].id);
        snprintf(p->name, sizeof p->name, "%s", P[i].id);
        snprintf(p->kind, sizeof p->kind, "%s", P[i].kind);
        snprintf(p->via, sizeof p->via, "%s", P[i].via);
        snprintf(p->detail, sizeof p->detail, "%s", P[i].detail);
        p->lat = s_lat + P[i].north;
        p->lon = s_lon + P[i].east;
        p->heard = now && P[i].age_s ? now - P[i].age_s : 0;
        p->symbol = P[i].symbol;
    }
    points[5].lat = NAN; /* left out: no position */
    snprintf(points[5].id, sizeof points[5].id, "NOWHERE");
    lv_label_set_text_fmt(s_put, "Put: %d", os_map_put(points, sizeof points / sizeof *points, sizeof *points));
}

static void put_many(lv_event_t *e)
{
    (void)e;
    static os_map_point_t points[OS_MAP_POINTS_MAX];
    memset(points, 0, sizeof points);
    for (int i = 0; i < OS_MAP_POINTS_MAX; i++) {
        os_map_point_t *p = &points[i];
        snprintf(p->id, sizeof p->id, "MANY-%d", i);
        snprintf(p->name, sizeof p->name, "MANY-%d", i);
        snprintf(p->detail, sizeof p->detail, "Point %d of a full layer", i);
        const double turn = i * 2.39996; /* a sunflower: evenly spread, no two together */
        p->lat = s_lat + 0.02 * sqrt(i) * cos(turn) * 0.76;
        p->lon = s_lon + 0.02 * sqrt(i) * sin(turn);
        p->heard = os_time_now() - i * 60;
        p->symbol = (os_map_symbol_t)(i % (OS_MAP_WARNING + 1));
        p->color = i % 3 ? 0 : 0x2dd4bf;
    }
    const uint32_t t0 = lv_tick_get();
    const int n = os_map_put(points, OS_MAP_POINTS_MAX, sizeof *points);
    lv_label_set_text_fmt(s_put, "Put: %d in %lu ms", n, (unsigned long)lv_tick_elaps(t0));
}

static void put_none(lv_event_t *e)
{
    (void)e;
    lv_label_set_text_fmt(s_put, "Put: %d", os_map_put(NULL, 0, sizeof(os_map_point_t)));
}

static void open_all(lv_event_t *e)
{
    (void)e;
    os_map_open(NULL);
}

static void open_one(lv_event_t *e)
{
    (void)e;
    os_map_open("N0CALL-7");
}

static void listen(lv_event_t *e)
{
    (void)e;
    if (s_rf) {
        return;
    }
    const os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_LORA, .freq_hz = 433775000, .sync = {0x12},
        .sync_bits = 8, .lora_sfs = 1u << 12};
    const os_rf_err_t err = os_rf_open(0, &cfg, &s_rf);
    lv_label_set_text_fmt(s_lora, err == OS_RF_OK ? "LoRa: listening" : "LoRa: error %d", (int)err);
}

static lv_obj_t *line(lv_obj_t *root, const char *text)
{
    lv_obj_t *l = lv_label_create(root);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), 0);
    return l;
}

static void button(lv_obj_t *root, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(root);
    lv_obj_set_size(b, lv_pct(100), 80);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 12, 0);
    char id[24] = "";
    const bool opened = os_map_opened(id, sizeof id);
    const bool again = os_map_opened(id, sizeof id); /* once only */
    lv_obj_t *o = line(root, "");
    lv_label_set_text_fmt(o, "Opened: %s%s", opened ? id : "no", again ? " twice" : "");
    s_where = line(root, "Position: -");
    s_put = line(root, "Put: -");
    s_lora = line(root, "LoRa: -");
    button(root, "Put a few", put_few);
    button(root, "Put many", put_many);
    button(root, "Put none", put_none);
    button(root, "Map: all", open_all);
    button(root, "Map: one", open_one);
    button(root, "Listen", listen);
    if (!os_location_start()) {
        lv_label_set_text(o, "Location refused");
    }
    lv_timer_create(tick, 250, NULL);
}

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
};
AETHER_APP(APP)
