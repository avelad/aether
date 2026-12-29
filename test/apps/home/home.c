/*
 * A test app, never published: a page of its own that a browser opens
 * (os_server.h), found by name (os_lan.h), that shows and sends MQTT messages
 * (sdk/lib/mqtt). All from the LVGL task. "Leave open" starts everything and
 * forgets it: the loader ends it.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "mqtt.h"
#include "os_lan.h"
#include "os_net.h"
#include "os_server.h"

#ifndef PORT
#define PORT 8080
#endif
#ifndef BROKER
#define BROKER "192.168.1.10"
#endif
#ifndef BROKER_PORT
#define BROKER_PORT 1883
#endif
#ifndef HOST
#define HOST "192.168.1.1"
#endif
#define PAGES 4

static lv_obj_t *s_page_label, *s_said_label, *s_broker_label, *s_route_label, *s_ports_label;
static os_server_t *s_server;
static os_ws_t *s_pages[PAGES]; /* the pages that are open */
static mqtt_t *s_mqtt;
static bool s_tracing, s_trying;

static const char PAGE[] =
    "<!doctype html><meta name=viewport content='width=device-width'><title>Aether</title>"
    "<h1>Aether</h1><form><input name=t><button>Say</button></form><ul id=l></ul><script>"
    "let w=new WebSocket('ws://'+location.host+'/live');"
    "w.onmessage=e=>{let i=document.createElement('li');i.textContent=e.data;l.prepend(i)};"
    "document.forms[0].onsubmit=e=>{e.preventDefault();fetch('/say',{method:'POST',body:new URLSearchParams(new FormData(e.target))})}"
    "</script>";

static void tell_pages(const char *text)
{
    for (int i = 0; i < PAGES; i++) {
        if (s_pages[i]) {
            os_ws_send_text(s_pages[i], text);
        }
    }
}

static void answer(os_server_call_t *q)
{
    static const char *const HTML[] = {"Content-Type: text/html; charset=utf-8", NULL};
    const char *path = os_server_path(q);
    if (!strcmp(path, "/")) {
        os_server_reply(q, 200, HTML, PAGE, sizeof PAGE - 1);
    } else if (!strcmp(path, "/say") && !strcmp(os_server_method(q), "POST")) {
        char text[64];
        const bool ok = os_server_value(q, "t", text, sizeof text) >= 0;
        if (ok) {
            lv_label_set_text_fmt(s_said_label, "Said: %s", text);
            tell_pages(text);
            mqtt_publish(s_mqtt, "aether/said", text, strlen(text), 1, false);
        }
        os_server_reply(q, ok ? 204 : 400, NULL, NULL, 0);
    } else if (!strcmp(path, "/live")) {
        int i = 0;
        while (i < PAGES && s_pages[i]) {
            i++;
        }
        os_ws_t *w = i < PAGES ? os_server_ws(q, NULL, 1000) : NULL;
        if (w) {
            s_pages[i] = w;
        } else {
            os_server_reply(q, 503, NULL, NULL, 0);
        }
    } else {
        os_server_reply(q, 404, NULL, NULL, 0);
    }
}

static void serve(void)
{
    static const char *const STATE[] = {"starting", "listening", "stopped", "denied", "port in use", "no memory"};
    os_server_info_t i = {.size = sizeof i};
    if (!s_server) {
        return;
    }
    os_server_info(s_server, &i);
    os_net_status_t net = {.size = sizeof net};
    os_net_status(&net);
    lv_label_set_text_fmt(s_page_label, "Page: %s, http://%s:%u %s, %u calls", STATE[i.state], net.ip, i.port,
        os_lan_announced(), (unsigned)i.calls);
    os_server_call_t *q;
    while ((q = os_server_next(s_server))) {
        answer(q);
    }
    for (int k = 0; k < PAGES; k++) {
        if (s_pages[k] && os_ws_info(s_pages[k], NULL) >= OS_WS_CLOSED) {
            os_ws_close(s_pages[k]);
            s_pages[k] = NULL;
        }
    }
}

static void look(void)
{
    os_lan_info_t i = {.size = sizeof i};
    if (s_tracing && os_lan_info(OS_LAN_ROUTE, &i) != OS_LAN_BUSY) {
        os_lan_hop_t h = {.size = sizeof h};
        os_lan_hop(i.count - 1, &h);
        lv_label_set_text_fmt(s_route_label, "Route: state %d, %d hops, last %s %d ms", (int)i.state, i.count, h.ip, h.rtt_ms);
        s_tracing = false;
    }
    if (s_trying && os_lan_ports_info(&i) != OS_LAN_BUSY) {
        lv_label_set_text_fmt(s_ports_label, "Ports: state %d, %d of %d open", (int)i.state, i.count, i.of);
        s_trying = false;
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    serve();
    look();
    mqtt_poll(s_mqtt);
    if (s_mqtt && mqtt_info(s_mqtt, NULL) != MQTT_ONLINE) {
        lv_label_set_text_fmt(s_broker_label, "Broker: state %d", (int)mqtt_info(s_mqtt, NULL));
    } else if (mqtt_subscribed(s_mqtt, "aether/#") == 1 && !strstr(lv_label_get_text(s_broker_label), "=")) {
        lv_label_set_text(s_broker_label, "Broker: ready");
    }
}

static void heard(const mqtt_msg_t *m, void *ctx)
{
    (void)ctx;
    lv_label_set_text_fmt(s_broker_label, "Broker: %s=%s", m->topic, m->data);
}

static void serve_cb(lv_event_t *e)
{
    (void)e;
    os_server_close(s_server);
    s_server = os_server_open(&(os_server_cfg_t){.size = sizeof(os_server_cfg_t), .port = PORT});
    os_lan_announce("Aether", "_http._tcp", PORT);
}

static void broker_cb(lv_event_t *e)
{
    (void)e;
    mqtt_close(s_mqtt);
    s_mqtt = mqtt_open(&(mqtt_cfg_t){.host = BROKER, .port = BROKER_PORT, .on_message = heard});
    mqtt_subscribe(s_mqtt, "aether/#", 1);
}

static void look_cb(lv_event_t *e)
{
    (void)e;
    static const uint16_t PORTS[] = {PORT, 1};
    s_tracing = os_lan_start(OS_LAN_ROUTE, "192.168.1.1");
    s_trying = os_lan_ports_start(HOST, PORTS, 2);
}

static void leave_cb(lv_event_t *e)
{
    serve_cb(e);
    broker_cb(e);
    look_cb(e);
}

static lv_obj_t *line(lv_obj_t *root, const char *text)
{
    lv_obj_t *l = lv_label_create(root);
    lv_label_set_text(l, text);
    lv_obj_set_width(l, lv_pct(100));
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
    s_server = NULL;
    s_mqtt = NULL;
    s_tracing = s_trying = false;
    memset(s_pages, 0, sizeof s_pages);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 12, 0);
    s_page_label = line(root, "Page: -");
    s_said_label = line(root, "Said: -");
    s_broker_label = line(root, "Broker: -");
    s_route_label = line(root, "Route: -");
    s_ports_label = line(root, "Ports: -");
    button(root, "Serve", serve_cb);
    button(root, "Broker", broker_cb);
    button(root, "Look", look_cb);
    button(root, "Leave open", leave_cb);
    lv_timer_create(tick, 50, NULL);
}

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
};
AETHER_APP(APP)
