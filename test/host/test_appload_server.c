/*
 * os_server.h, and os_ws.h at a server's end, as an app would use them: a loop
 * that answers what server_client.py asks. That program is the test; this one
 * only says so when something is wrong on its side.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "os_server.h"
#include "svc_net.h"

static const char *_Atomic s_manifest = "server lan";

bool appload_running_uses(const char *cap)
{
    return strstr(atomic_load(&s_manifest), cap) != NULL;
}

const char *appload_running_id(void)
{
    return "test";
}

void svc_net_get(net_status_t *out)
{
    *out = (net_status_t){.connected = true};
}

void *appapi_calloc(size_t n, size_t size)
{
    return calloc(n, size);
}

void appapi_free(void *p)
{
    free(p);
}

bool os_storage_ensure_parent(const char *path)
{
    return path != NULL;
}

static int s_failed;

#define CHECK(what, ok)                                   \
    do {                                                  \
        const bool good_ = (ok);                          \
        printf("%s %s\n", good_ ? "ok  " : "FAIL", what); \
        s_failed += !good_;                               \
    } while (0)

static char s_dir[256];
static os_server_t *s_server, *s_locked;
static os_ws_t *s_ws[4];
static os_server_call_t *s_stream, *s_flood;
static bool s_flood_gone;
static int s_ticks;
static bool s_quit;

/* What came, told back: the client compares it with what it sent. */
static void echo(os_server_call_t *q)
{
    static const char *const HEADERS[] = {"Content-Type: text/plain", "X-Two: 1", "X-Two: 2", NULL};
    char out[2048];
    char v[64];
    size_t len = 0;
    const char *body = os_server_body(q, &len);
    const char *agent = os_server_header(q, "x-test", 0);
    const char *second = os_server_header(q, "X-Test", 1);
    const int n = os_server_value(q, "a b", v, sizeof v);
    snprintf(out, sizeof out, "%s|%s|%s|%s|%s|%d:%s|%zu:%.200s", os_server_method(q), os_server_path(q),
        os_server_from(q), agent ? agent : "-", second ? second : "-", n, v, len, body ? body : "(file)");
    os_server_reply(q, 200, HEADERS, out, strlen(out));
}

static void upload(os_server_call_t *q)
{
    const char *path = os_server_body_path(q);
    size_t len = 0;
    const char *body = os_server_body(q, &len);
    unsigned long sum = 0;
    long n = 0;
    if (path) {
        FILE *f = fopen(path, "rb");
        for (int c; f && (c = fgetc(f)) != EOF; n++) {
            sum = sum * 31 + (unsigned)c;
        }
        if (f) {
            fclose(f);
        }
    } else {
        for (n = 0; body && n < (long)len; n++) {
            sum = sum * 31 + (unsigned char)body[n];
        }
    }
    char out[80];
    snprintf(out, sizeof out, "%s %ld %lu", path ? "file" : "memory", n, sum & 0xffffffffu);
    os_server_reply(q, 201, NULL, out, strlen(out));
}

static void answer(os_server_call_t *q)
{
    static char big[300000];
    const char *path = os_server_path(q);
    if (!strcmp(path, "/echo") || !strncmp(path, "/echo/", 6)) {
        echo(q);
    } else if (!strcmp(path, "/up")) {
        upload(q);
    } else if (!strcmp(path, "/big")) {
        for (size_t i = 0; i < sizeof big; i++) {
            big[i] = (char)(i * 7 % 251);
        }
        os_server_reply(q, 200, NULL, big, sizeof big);
    } else if (!strcmp(path, "/none")) {
        os_server_reply(q, 204, NULL, "dropped", 7);
    } else if (!strcmp(path, "/bad-headers")) {
        static const char *const BAD[] = {"X: 1\r\nY: 2", NULL};
        os_server_reply(q, 200, BAD, "no", 2);
    } else if (!strcmp(path, "/pieces")) {
        os_server_begin(q, 200, NULL);
        os_server_write(q, "one,", 4);
        os_server_write(q, "", 0);
        os_server_write(q, "two", 3);
        os_server_end(q);
    } else if (!strcmp(path, "/events")) {
        static const char *const EVENTS[] = {"Content-Type: text/event-stream", NULL};
        os_server_begin(q, 200, EVENTS);
        s_stream = q;
        s_ticks = 0;
    } else if (!strcmp(path, "/flood")) {
        os_server_begin(q, 200, NULL);
        s_flood = q;
        s_flood_gone = false;
    } else if (!strcmp(path, "/flood-gone")) {
        os_server_reply(q, 200, NULL, s_flood_gone ? "gone" : "there", s_flood_gone ? 4 : 5);
    } else if (!strcmp(path, "/ends-only")) {
        os_server_end(q);
    } else if (!strcmp(path, "/silence")) {
        usleep(1300 * 1000); /* answer_ms is a second */
        const char *still = os_server_path(q);
        CHECK("a call that took too long can still be read", still && !strcmp(still, "/silence"));
        CHECK("and not answered", !os_server_reply(q, 200, NULL, "late", 4));
        CHECK("and is over", !os_server_path(q));
    } else if (!strcmp(path, "/ws") || !strcmp(path, "/ws-mqtt")) {
        int i = 0;
        while (i < 3 && s_ws[i]) {
            i++;
        }
        s_ws[i] = os_server_ws(q, path[3] ? "mqtt" : NULL, 100000);
        if (!s_ws[i]) {
            os_server_reply(q, 426, NULL, NULL, 0);
        }
    } else if (!strcmp(path, "/quit")) {
        os_server_reply(q, 200, NULL, "bye", 3);
        s_quit = true;
    } else {
        os_server_reply_from(q, s_dir);
    }
}

static void talk(os_ws_t **w)
{
    os_ws_msg_t m = {.size = sizeof m};
    while (os_ws_next(*w, &m)) {
        if (m.text && !strcmp(m.data, "close me")) {
            os_ws_close(*w);
            *w = NULL;
            return;
        }
        if (m.text) {
            os_ws_send_text(*w, m.data);
        } else {
            os_ws_send(*w, m.data, m.len);
        }
    }
    if (os_ws_info(*w, NULL) >= OS_WS_CLOSED) {
        os_ws_info_t i = {.size = sizeof i};
        os_ws_info(*w, &i);
        printf("ws over: state %d code %d\n", (int)i.state, i.code);
        os_ws_close(*w);
        *w = NULL;
    }
}

static void stream(void)
{
    static char block[8192];
    if (s_stream) {
        char text[40];
        snprintf(text, sizeof text, "data: %d\n\n", s_ticks);
        if (!os_server_write(s_stream, text, strlen(text)) || ++s_ticks == 5) {
            os_server_end(s_stream);
            s_stream = NULL;
        }
    }
    while (s_flood) {
        if (os_server_write(s_flood, block, sizeof block)) {
            continue;
        }
        if (errno != EWOULDBLOCK) {
            s_flood_gone = true;
            os_server_end(s_flood);
            s_flood = NULL;
        }
        break;
    }
}

static os_server_state_t started(os_server_t *s, os_server_info_t *i)
{
    i->size = sizeof *i;
    while (os_server_info(s, i) == OS_SERVER_STARTING) {
        usleep(1000);
    }
    return i->state;
}

static void refusals(uint16_t taken)
{
    os_server_info_t i;
    os_server_cfg_t c = {.size = sizeof c, .port = taken};
    os_server_t *s = os_server_open(&c);
    CHECK("a port in use is said", started(s, &i) == OS_SERVER_E_PORT);
    os_server_close(s);
    atomic_store(&s_manifest, "internet lan");
    c.port = 18080;
    s = os_server_open(&c);
    CHECK("a manifest without \"server\" is refused", started(s, &i) == OS_SERVER_E_DENIED);
    os_server_close(s);
    atomic_store(&s_manifest, "server lan");
    c.max = OS_SERVER_BODY_MAX + 1;
    CHECK("`max` has a limit", !os_server_open(&c));
    c.max = 0;
    c.user = "a:b";
    c.password = "x";
    CHECK("a user with a colon is refused", !os_server_open(&c));
    CHECK("nothing has no path", !os_server_path(NULL) && !os_server_next(NULL) && !os_server_reply(NULL, 200, NULL, NULL, 0));
}

static void *app(void *arg)
{
    (void)arg;
    char spool[300];
    char path[300];
    snprintf(spool, sizeof spool, "%s/.spool", s_dir);
    mkdir(spool, 0777);
    os_server_info_t i;
    os_server_cfg_t c = {.size = sizeof c, .port = (uint16_t)atoi(getenv("SERVER_PORT")), .max = 1000,
        .spool_dir = spool, .spool_max = 200000, .answer_ms = 1000};
    s_server = os_server_open(&c);
    CHECK("the server listens", started(s_server, &i) == OS_SERVER_LISTENING && i.port == c.port);
    os_server_cfg_t l = {.size = sizeof l, .port = (uint16_t)(c.port + 1), .user = "me", .password = "pásame: esto"};
    s_locked = os_server_open(&l);
    CHECK("and another one", started(s_locked, &i) == OS_SERVER_LISTENING);
    refusals(c.port);
    snprintf(path, sizeof path, "%s/.ready", s_dir);
    FILE *f = fopen(path, "w");
    if (f) {
        fclose(f);
    }
    while (!s_quit) {
        os_server_wait(s_server, 10);
        os_server_call_t *q;
        while ((q = os_server_next(s_server)) || (q = os_server_next(s_locked))) {
            answer(q);
        }
        for (int k = 0; k < 4; k++) {
            if (s_ws[k]) {
                talk(&s_ws[k]);
            }
        }
        stream();
    }
    /* The answer to /quit still goes, and the port is free again soon. */
    os_server_close(s_server);
    s_server = os_server_open(&c);
    CHECK("a server opens again on its port", started(s_server, &i) == OS_SERVER_LISTENING);
    snprintf(path, sizeof path, "%s/.again", s_dir);
    f = fopen(path, "w");
    if (f) {
        fclose(f);
    }
    /* The client leaves calls, a WebSocket and a half request for the end. */
    while (os_server_info(s_server, &i) == OS_SERVER_LISTENING && i.guests < 3) {
        usleep(10 * 1000);
    }
    usleep(100 * 1000);
    CHECK("a call is taken and left", os_server_next(s_server) != NULL);
    return NULL;
}

static void *nothing(void *arg)
{
    return arg;
}

int main(void)
{
    snprintf(s_dir, sizeof s_dir, "%s", getenv("SERVER_DIR"));
    pthread_t t;
    appload_net_begin();
    appload_web_begin();
    pthread_create(&t, NULL, app, NULL);
    pthread_join(t, NULL);
    /* The person says stop: the notification's button. */
    unsigned guests = 0;
    CHECK("the status bar knows", appload_net_serving(&guests) && guests == 3);
    appload_net_stop_serving();
    for (int k = 0; k < 200 && os_server_info(s_server, NULL) != OS_SERVER_STOPPED; k++) {
        usleep(10 * 1000);
    }
    CHECK("stopped by the person", os_server_info(s_server, NULL) == OS_SERVER_STOPPED);
    CHECK("nobody is told it serves", !appload_net_serving(&guests));
    const bool out = appload_net_quiesce();
    CHECK("the task is out", out);
    CHECK("two servers were left", appload_web_end(out) == 2);
    CHECK("no socket was left", appload_net_end() == 0);
    pthread_create(&t, NULL, nothing, NULL);
    pthread_join(t, NULL);
    printf(s_failed ? "appload_server: %d failed\n" : "appload_server: ok\n", s_failed);
    return s_failed != 0;
}
