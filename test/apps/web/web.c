/*
 * A test app, never published: HTTP requests and a WebSocket as an app has
 * them (os_request.h, os_ws.h), all from the LVGL task and without a task of
 * its own. "Leave open" starts everything and forgets it: the loader ends it.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "os_appdata.h"
#include "os_request.h"
#include "os_ws.h"

#ifndef WEB_URL
#define WEB_URL "https://example.org" /* the simulator's runs bring a server of their own */
#define ASK     "/"
#define WS_URL  "wss://ws.postman-echo.com/raw"
#endif
#ifndef ASK
#define ASK "/echo?from=web"
#endif

static lv_obj_t *s_ask_label, *s_save_label, *s_ws_label;
static os_request_t *s_ask, *s_save;
static os_ws_t *s_ws;
static int s_heard;

static void show_request(lv_obj_t *label, const char *name, os_request_t **r)
{
    if (!*r) {
        return;
    }
    os_request_info_t i = {.size = sizeof i};
    if (os_request_info(*r, &i) < OS_REQUEST_DONE) {
        lv_label_set_text_fmt(label, "%s: %d bytes...", name, (int)i.received);
        return;
    }
    size_t len = 0;
    const char *body = os_request_body(*r, &len);
    lv_label_set_text_fmt(label, "%s: state %d, HTTP %d, %d bytes, %s", name, (int)i.state, i.status, (int)i.received,
        body && strstr(body, "POST") ? "POST" : "-");
    os_request_close(*r);
    *r = NULL;
}

static void tick(lv_timer_t *t)
{
    (void)t;
    show_request(s_ask_label, "Ask", &s_ask);
    show_request(s_save_label, "Save", &s_save);
    if (!s_ws) {
        return;
    }
    os_ws_msg_t m = {.size = sizeof m};
    while (os_ws_next(s_ws, &m)) {
        lv_label_set_text_fmt(s_ws_label, "Socket: %s, %d", m.text ? m.data : "bytes", ++s_heard);
    }
    os_ws_info_t i = {.size = sizeof i};
    if (os_ws_info(s_ws, &i) >= OS_WS_CLOSED) {
        lv_label_set_text_fmt(s_ws_label, "Socket: over, state %d, code %d", (int)i.state, i.code);
        os_ws_close(s_ws);
        s_ws = NULL;
    }
}

static void ask_cb(lv_event_t *e)
{
    (void)e;
    static const char *const HEADERS[] = {"Content-Type: application/json", NULL};
    static const char BODY[] = "{\"hello\": 1}";
    os_request_cfg_t c = {.size = sizeof c, .url = WEB_URL ASK, .headers = HEADERS, .body = BODY,
        .body_len = sizeof BODY - 1, .max = 64 * 1024};
    os_request_close(s_ask);
    s_ask = os_request_open(&c);
    lv_label_set_text(s_ask_label, s_ask ? "Ask: asked" : "Ask: refused");
}

static void save_cb(lv_event_t *e)
{
    (void)e;
    static char path[128];
    os_request_cfg_t c = {.size = sizeof c, .url = WEB_URL "/big", .save_path = path};
    os_request_close(s_save);
    s_save = os_appdata_path("big", path, sizeof path) > 0 ? os_request_open(&c) : NULL;
    lv_label_set_text(s_save_label, s_save ? "Save: asked" : "Save: refused");
}

static void ws_cb(lv_event_t *e)
{
    (void)e;
    if (!s_ws) {
        os_ws_cfg_t c = {.size = sizeof c, .url = WS_URL};
        s_ws = os_ws_open(&c);
    }
    if (!os_ws_send_text(s_ws, "hello")) {
        lv_label_set_text(s_ws_label, "Socket: refused");
    }
}

static void leave_cb(lv_event_t *e)
{
    ask_cb(e);
    save_cb(e);
    ws_cb(e);
}

static lv_obj_t *line(lv_obj_t *root, const char *text)
{
    lv_obj_t *l = lv_label_create(root);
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
    s_ask = NULL;
    s_save = NULL;
    s_ws = NULL;
    s_heard = 0;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 12, 0);
    s_ask_label = line(root, "Ask: -");
    s_save_label = line(root, "Save: -");
    s_ws_label = line(root, "Socket: -");
    button(root, "Ask", ask_cb);
    button(root, "Save", save_cb);
    button(root, "Socket", ws_cb);
    button(root, "Leave open", leave_cb);
    lv_timer_create(tick, 50, NULL);
}

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
};
AETHER_APP(APP)
