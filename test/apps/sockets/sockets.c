/*
 * A test app, never published: the network as an app has it (os_net.h,
 * os_tls.h). It answers whoever connects to PORT, asks a public server over
 * TLS, pings, and "Hang" leaves a task waiting in each kind of call. It never
 * stops anything when it closes: the loader does.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "aether/app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "os_net.h"
#include "os_tls.h"

#ifndef PORT
#define PORT 8080 /* the simulator's two panels run at once: one each */
#endif
#define GUESTS 4

typedef struct {
    lv_obj_t *label;
    char text[128]; /* written by one task, shown by the timer */
    atomic_int changed;
} line_t;

static line_t s_state, s_serve, s_tls, s_ping;

static void say(line_t *l, const char *text)
{
    snprintf(l->text, sizeof l->text, "%s", text);
    atomic_fetch_add(&l->changed, 1);
}

/* --- a server: what comes in goes back ------------------------------------------ */

static void serve_task(void *arg)
{
    (void)arg;
    const int at = socket(AF_INET, SOCK_STREAM, 0);
    const int on = 1;
    setsockopt(at, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    const struct sockaddr_in here = {
        .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    int in[GUESTS] = {-1, -1, -1, -1};
    unsigned echoed = 0;
    if (at < 0 || bind(at, (const struct sockaddr *)&here, sizeof here) < 0 || listen(at, GUESTS) < 0) {
        say(&s_serve, errno == EACCES ? "Serve: refused" : "Serve: failed");
        if (at >= 0) {
            close(at);
        }
        vTaskDelete(NULL);
        return;
    }
    say(&s_serve, "Serve: listening");
    for (;;) {
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(at, &rd);
        int top = at;
        for (int i = 0; i < GUESTS; i++) {
            if (in[i] >= 0) {
                FD_SET(in[i], &rd);
                top = in[i] > top ? in[i] : top;
            }
        }
        if (select(top + 1, &rd, NULL, NULL, NULL) < 0) {
            break;
        }
        if (FD_ISSET(at, &rd)) {
            const int guest = accept(at, NULL, NULL);
            int i = 0;
            while (i < GUESTS && in[i] >= 0) {
                i++;
            }
            if (guest >= 0 && i < GUESTS) {
                in[i] = guest;
            } else if (guest >= 0) {
                close(guest);
            }
        }
        for (int i = 0; i < GUESTS; i++) {
            char buf[128];
            if (in[i] < 0 || !FD_ISSET(in[i], &rd)) {
                continue;
            }
            const ssize_t n = recv(in[i], buf, sizeof buf, 0);
            if (n <= 0) {
                close(in[i]);
                in[i] = -1;
                continue;
            }
            send(in[i], buf, (size_t)n, 0);
            snprintf(buf, sizeof buf, "Serve: echoed %u", ++echoed);
            say(&s_serve, buf);
        }
    }
    for (int i = 0; i < GUESTS; i++) {
        if (in[i] >= 0) {
            close(in[i]);
        }
    }
    say(&s_serve, "Serve: stopped");
    vTaskDelete(NULL);
}

/* --- a public server over TLS ------------------------------------------------------ */

static void tls_task(void *arg)
{
    (void)arg;
    static const char ASK[] = "GET / HTTP/1.1\r\nHost: example.org\r\nConnection: close\r\n\r\n";
    char text[96];
    os_tls_t *c = NULL;
    const os_tls_err_t e = os_tls_open("example.org", 443, NULL, &c);
    if (e != OS_TLS_OK) {
        snprintf(text, sizeof text, "TLS: error %d", (int)e);
    } else {
        char got[16] = "";
        os_tls_write(c, ASK, sizeof ASK - 1);
        const int n = os_tls_read(c, got, 12);
        snprintf(text, sizeof text, "TLS: %.12s", n > 0 ? got : "nothing");
        os_tls_close(c);
    }
    say(&s_tls, text);
    vTaskDelete(NULL);
}

/* --- waiting in everything at once --------------------------------------------------- */

static void hang_recv(void *arg)
{
    (void)arg;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    char b;
    recv(fd, &b, 1, 0);
    vTaskDelete(NULL);
}

static void hang_connect(void *arg)
{
    (void)arg;
    /* RFC 5737: nobody answers there. */
    const struct sockaddr_in nobody = {
        .sin_family = AF_INET, .sin_port = htons(9), .sin_addr.s_addr = inet_addr("192.0.2.1")};
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    connect(fd, (const struct sockaddr *)&nobody, sizeof nobody);
    vTaskDelete(NULL);
}

static void hang_name(void *arg)
{
    (void)arg;
    struct addrinfo *a = NULL;
    do {
        errno = 0;
        getaddrinfo("nobody.invalid", "80", NULL, &a);
    } while (errno != ECONNABORTED);
    vTaskDelete(NULL);
}

static void hang_tls(void *arg)
{
    (void)arg;
    do {
        os_tls_t *c;
        errno = 0;
        if (os_tls_open("example.org", 443, NULL, &c) == OS_TLS_OK) {
            os_tls_close(c);
        }
    } while (errno != ECONNABORTED);
    vTaskDelete(NULL);
}

/* --- the screen ------------------------------------------------------------------------ */

static void tick(lv_timer_t *t)
{
    (void)t;
    os_net_status_t st = {.size = sizeof st};
    os_net_status(&st);
    lv_label_set_text_fmt(s_state.label, "Network: %s %s", st.kind == OS_NET_NONE ? "none" : "yes", st.ip);
    os_net_ping_t p = {.size = sizeof p};
    if (os_net_ping_get(&p)) {
        lv_label_set_text_fmt(s_ping.label, "Ping: state %d, %u of %u, %s, %d us", (int)p.state, p.received, p.sent,
            p.ip, (int)p.avg_us);
    }
    line_t *const lines[] = {&s_serve, &s_tls};
    for (size_t i = 0; i < 2; i++) {
        if (atomic_exchange(&lines[i]->changed, 0)) {
            lv_label_set_text(lines[i]->label, lines[i]->text);
        }
    }
}

static void serve_cb(lv_event_t *e)
{
    (void)e;
    xTaskCreatePinnedToCore(serve_task, "serve", 4096, NULL, 3, NULL, 1);
}

static void tls_cb(lv_event_t *e)
{
    (void)e;
    xTaskCreatePinnedToCore(tls_task, "tls", OS_TLS_STACK, NULL, 3, NULL, 1);
}

static void ping_cb(lv_event_t *e)
{
    (void)e;
    os_net_ping_start("127.0.0.1", 3, 200);
}

static void hang_cb(lv_event_t *e)
{
    (void)e;
    xTaskCreatePinnedToCore(hang_recv, "recv", 3072, NULL, 3, NULL, 1);
    xTaskCreatePinnedToCore(hang_connect, "connect", 3072, NULL, 3, NULL, 1);
    xTaskCreatePinnedToCore(hang_name, "name", 3072, NULL, 3, NULL, 1);
    xTaskCreatePinnedToCore(hang_tls, "tls", OS_TLS_STACK, NULL, 3, NULL, 1);
}

static void line(lv_obj_t *root, line_t *l, const char *text)
{
    l->label = lv_label_create(root);
    lv_label_set_text(l->label, text);
    lv_obj_set_style_text_color(l->label, lv_color_hex(0xe6edf3), 0);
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
    line(root, &s_state, "Network: -");
    line(root, &s_serve, "Serve: -");
    line(root, &s_tls, "TLS: -");
    line(root, &s_ping, "Ping: -");
    button(root, "Serve", serve_cb);
    button(root, "Ask over TLS", tls_cb);
    button(root, "Ping", ping_cb);
    button(root, "Hang", hang_cb);
    lv_timer_create(tick, 50, NULL);
}

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
};
AETHER_APP(APP)
