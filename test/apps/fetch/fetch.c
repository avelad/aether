/*
 * API 1.7's test app, never published: a text from the internet (os_http.h).
 * Each button asks for another path of example.org, which the test's own
 * server answers; what came back is text for the test to read. It never stops
 * its request when it closes: the loader does.
 */
#include <stdint.h>
#include <string.h>

#include "aether/app.h"
#include "os_http.h"

#define MAX_BYTES (16 * 1024)

static lv_obj_t *s_got;
static lv_obj_t *s_asked;

/* The text's length and sum, so the test knows it whole. */
static void tick(lv_timer_t *t)
{
    (void)t;
    static const char *const STATE[] = {
        "idle", "busy", "ok", "offline", "no answer", "status", "too big", "memory"};
    os_http_t r = {.size = sizeof r};
    if (os_http_result(&r)) {
        uint32_t sum = 0;
        for (size_t i = 0; i < r.len; i++) {
            sum += (uint8_t)r.text[i];
        }
        lv_label_set_text_fmt(s_got, "Got: %u bytes, sum %u%s", (unsigned)r.len, (unsigned)sum,
            strlen(r.text) == r.len ? "" : ", no end");
    } else {
        lv_label_set_text_fmt(s_got, "Got: %s %d%s", STATE[r.state], r.status, r.text ? " with text" : "");
    }
}

static void ask(lv_event_t *e)
{
    const char *url = lv_event_get_user_data(e);
    lv_label_set_text(s_asked, os_http_get(url, MAX_BYTES) ? "Asked: yes" : "Asked: refused");
}

static void stop(lv_event_t *e)
{
    (void)e;
    os_http_stop();
    lv_label_set_text(s_asked, "Asked: stopped");
}

static lv_obj_t *line(lv_obj_t *root, const char *text)
{
    lv_obj_t *l = lv_label_create(root);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), 0);
    return l;
}

static void button(lv_obj_t *root, const char *text, lv_event_cb_t cb, const char *url)
{
    lv_obj_t *b = lv_button_create(root);
    lv_obj_set_size(b, lv_pct(100), 80);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(uintptr_t)url);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 12, 0);
    s_asked = line(root, "Asked: no");
    s_got = line(root, "Got: -");
    button(root, "Orbits", ask, "https://example.org/orbits.csv");
    button(root, "Exactly full", ask, "https://example.org/full");
    button(root, "Too big", ask, "https://example.org/big");
    button(root, "Forbidden", ask, "https://example.org/403");
    button(root, "Unavailable", ask, "https://example.org/503");
    button(root, "Slow", ask, "https://example.org/slow");
    button(root, "Not secure", ask, "http://example.org/orbits.csv");
    button(root, "Stop", stop, NULL);
    lv_timer_create(tick, 50, NULL);
}

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
};
AETHER_APP(APP)
