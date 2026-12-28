/*
 * os_request.h and os_ws.h (appload_web.c and what stands on it) against
 * web_server.py: Python's own HTTP server, and a WebSocket written from the
 * RFC. The frames are checked against RFC 6455's examples too, and the URLs
 * against RFC 3986's.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "appload_wsframe.h"
#include "mbedtls/sha256.h"
#include "os_request.h"
#include "os_ws.h"
#include "svc_net.h"

static int s_failed;

#define CHECK(what, ok)                                   \
    do {                                                  \
        const bool good_ = (ok);                          \
        printf("%s %s\n", good_ ? "ok  " : "FAIL", what); \
        s_failed += !good_;                               \
    } while (0)

/* --- the rest of the firmware ------------------------------------------------------ */

static const char *_Atomic s_manifest = "internet lan";
static atomic_bool s_online = true;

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
    *out = (net_status_t){.connected = atomic_load(&s_online)};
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

/* Every name is this machine, but "nobody.test"; "slow.test" takes its time. */
int getaddrinfo(const char *name, const char *port, const struct addrinfo *hints, struct addrinfo **out)
{
    (void)hints;
    if (!strcmp(name, "nobody.test")) {
        return EAI_NONAME;
    }
    if (!strcmp(name, "slow.test")) {
        usleep(1200 * 1000);
    }
    struct in_addr ip = {htonl(INADDR_LOOPBACK)};
    inet_pton(AF_INET, name, &ip);
    struct addrinfo *a = calloc(1, sizeof *a + sizeof(struct sockaddr_in));
    struct sockaddr_in *in = (struct sockaddr_in *)(void *)(a + 1);
    in->sin_family = AF_INET;
    in->sin_port = htons((uint16_t)atoi(port));
    in->sin_addr = ip;
    *a = (struct addrinfo){.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_addrlen = sizeof *in,
        .ai_addr = (struct sockaddr *)in};
    *out = a;
    return 0;
}

void freeaddrinfo(struct addrinfo *a)
{
    free(a);
}

/* --- helpers -------------------------------------------------------------------------- */

static int s_http, s_https, s_said, s_nobody;
static char *s_ca;
static uint8_t s_pin[32];
static char s_dir[256];

static const char *url(const char *scheme, const char *path)
{
    static _Thread_local char out[4][512];
    static _Thread_local int i;
    char *u = out[i++ & 3];
    const bool secure = scheme[strlen(scheme) - 1] == 's' && strcmp(scheme, "ws") != 0;
    snprintf(u, sizeof out[0], "%s://aether.test:%d%s", scheme, secure ? s_https : s_http, path);
    return u;
}

/* The app runs in a thread that is not the LVGL task, or waiting only looks. */
static os_request_state_t finish(os_request_t *r)
{
    while (os_request_info(r, NULL) < OS_REQUEST_DONE && os_request_wait(r, 10000)) {
    }
    return os_request_info(r, NULL);
}

static os_request_t *ask(os_request_cfg_t c)
{
    c.size = sizeof c;
    os_request_t *r = os_request_open(&c);
    finish(r);
    return r;
}

static int status(os_request_t *r)
{
    os_request_info_t i = {.size = sizeof i};
    os_request_info(r, &i);
    return i.status;
}

static bool says(os_request_t *r, const char *text)
{
    const char *body = os_request_body(r, NULL);
    const bool ok = body && strstr(body, text);
    if (!ok) {
        printf("     state %d, status %d: %.300s\n", (int)os_request_info(r, NULL), status(r), body ? body : "(none)");
    }
    return ok;
}

static bool is_big(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] != i * 7 % 251) {
            return false;
        }
    }
    return n == 300000;
}

/* Which request of its connection the server says this was; 0 when it does not. */
static int nth(os_request_t *r)
{
    const char *body = os_request_body(r, NULL);
    const char *at = body ? strstr(body, "\"nth\": ") : NULL;
    return at ? atoi(at + 7) : 0;
}

/* --- the parts alone --------------------------------------------------------------------- */

static bool joins(const char *location, const char *expected)
{
    char out[256];
    const bool ok = web_url_join("http://a/b/c/d;p?q", location, out, sizeof out) && !strcmp(out, expected);
    if (!ok) {
        printf("     %s: %s, not %s\n", location, out, expected);
    }
    return ok;
}

static void urls(void)
{
    /* RFC 3986 §5.4, but the ones whose answer keeps a fragment. */
    static const char *const RFC[][2] = {{"g", "http://a/b/c/g"}, {"./g", "http://a/b/c/g"}, {"g/", "http://a/b/c/g/"},
        {"/g", "http://a/g"}, {"//g", "http://g"}, {"?y", "http://a/b/c/d;p?y"}, {"g?y", "http://a/b/c/g?y"},
        {";x", "http://a/b/c/;x"}, {"", "http://a/b/c/d;p?q"}, {".", "http://a/b/c/"}, {"./", "http://a/b/c/"},
        {"..", "http://a/b/"}, {"../", "http://a/b/"}, {"../g", "http://a/b/g"}, {"../..", "http://a/"},
        {"../../", "http://a/"}, {"../../g", "http://a/g"}, {"../../../g", "http://a/g"}, {"/./g", "http://a/g"},
        {"/../g", "http://a/g"}, {"g.", "http://a/b/c/g."}, {".g", "http://a/b/c/.g"}, {"g..", "http://a/b/c/g.."},
        {"./../g", "http://a/b/g"}, {"./g/.", "http://a/b/c/g/"}, {"g/./h", "http://a/b/c/g/h"},
        {"g/../h", "http://a/b/c/h"}, {"g?y/./x", "http://a/b/c/g?y/./x"}, {"g?y/../x", "http://a/b/c/g?y/../x"}};
    bool ok = true;
    for (size_t i = 0; i < sizeof RFC / sizeof RFC[0]; i++) {
        ok &= joins(RFC[i][0], RFC[i][1]);
    }
    CHECK("url: RFC 3986's references", ok);
    char out[256];
    CHECK("url: one beside a bare host", web_url_join("http://a", "g", out, sizeof out) && !strcmp(out, "http://a/g"));
    char u[] = "https://[::1]:8443/a?b#c";
    web_url_t at;
    char line[300];
    CHECK("url: an IPv6 address, a port, a fragment", web_url_parse(u, "http", "https", &at) && at.secure &&
        at.port == 8443 && !strcmp(at.host, "::1") && !strcmp(at.path, "/a?b") &&
        web_host_line(&at, line, sizeof line) > 0 && !strcmp(line, "Host: [::1]:8443\r\n"));
    char q[] = "http://a?x=1";
    CHECK("url: a query with no path", web_url_parse(q, "http", "https", &at) && !strcmp(at.path, "?x=1") &&
        at.port == 80);
    CHECK("escape", os_request_escape("a b/ñ~", out, sizeof out) == 15 && !strcmp(out, "a%20b%2F%C3%B1~"));
    CHECK("escape: never half a character", os_request_escape("a b", out, 4) == 5 && !strcmp(out, "a"));
}

static void frames(void)
{
    char accept[29];
    CHECK("ws: RFC 6455 §1.3's key", ws_accept("dGhlIHNhbXBsZSBub25jZQ==", accept) &&
        !strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
    static const uint8_t KEY[4] = {0x37, 0xfa, 0x21, 0x3d};
    static const uint8_t MASKED[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
    uint8_t out[WS_HEAD_MAX + 256];
    CHECK("ws: RFC 6455 §5.7's masked text", ws_frame(out, WS_OP_TEXT, "Hello", 5, KEY) == sizeof MASKED &&
        !memcmp(out, MASKED, sizeof MASKED));
    /* §5.7's "Hel" + "lo", with its ping in between, a byte at a time. */
    static const uint8_t SPLIT[] = {
        0x01, 0x03, 0x48, 0x65, 0x6c, 0x89, 0x05, 0x48, 0x65, 0x6c, 0x6c, 0x6f, 0x80, 0x02, 0x6c, 0x6f};
    ws_rx_t rx = {.max = 5};
    int pings = 0;
    ws_feed_t got = WS_FEED_MORE;
    for (size_t i = 0; i < sizeof SPLIT; i++) {
        size_t used;
        got = ws_feed(&rx, &SPLIT[i], 1, &used);
        pings += got == WS_FEED_CONTROL && rx.op == WS_OP_PING && rx.control_len == 5 && !memcmp(rx.control, "Hello", 5);
    }
    CHECK("ws: §5.7's message in two frames", got == WS_FEED_MESSAGE && pings == 1 && rx.text && !strcmp(rx.msg, "Hello"));
    ws_rx_free(&rx);
    /* Unicode's table 3-7 of well-formed sequences, at its edges. */
    static const char *const GOOD[] = {"\xc2\x80", "\xe0\xa0\x80", "\xed\x9f\xbf", "\xee\x80\x80", "\xf0\x90\x80\x80",
        "\xf4\x8f\xbf\xbf"};
    static const char *const BAD[] = {"\xc1\xbf", "\xe0\x9f\xbf", "\xed\xa0\x80", "\xf0\x8f\xbf\xbf",
        "\xf4\x90\x80\x80", "\x80", "\xc2", "\xe2\x82", "\xff"};
    bool ok = true;
    for (size_t i = 0; i < sizeof GOOD / sizeof GOOD[0]; i++) {
        ok &= ws_utf8((const uint8_t *)GOOD[i], strlen(GOOD[i]));
    }
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        ok &= !ws_utf8((const uint8_t *)BAD[i], strlen(BAD[i]));
    }
    CHECK("ws: what is UTF-8 and what is not", ok);
}

/* --- requests --------------------------------------------------------------------------------- */

static void refusals(void)
{
    const char *const split[] = {"X-A: b\r\nX-B: c", NULL};
    const char *const ours[] = {"content-length: 3", NULL};
    const char *const nameless[] = {"no colon", NULL};
    const os_request_cfg_t bad[] = {{.url = NULL}, {.url = "ftp://a/"}, {.url = "http://"}, {.url = "http://a/b c"},
        {.url = "http://a/\xc3\xb1"}, {.url = "http://u:p@a/"}, {.url = "http://a:0/"}, {.url = "http://a:70000/"},
        {.url = "http://a/", .method = "GET /x"}, {.url = "http://a/", .method = "CONNECT"},
        {.url = "http://a/", .headers = split}, {.url = "http://a/", .headers = ours},
        {.url = "http://a/", .headers = nameless}, {.url = "http://a/", .max = 1, .save_path = "x"},
        {.url = "http://a/", .body = "x", .body_len = 1, .body_path = "x"}, {.url = "http://a/", .user = "a:b"},
        {.url = "http://a/", .max = OS_REQUEST_MAX + 1}};
    int taken = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        os_request_cfg_t c = bad[i];
        c.size = sizeof c;
        os_request_t *r = os_request_open(&c);
        taken += r != NULL;
        os_request_close(r);
    }
    CHECK("request: what is not valid is refused", taken == 0);
    CHECK("request: nothing is not one", os_request_info(NULL, NULL) == OS_REQUEST_E_MEMORY &&
        !os_request_body(NULL, NULL) && !os_request_wait(NULL, 0));
}

static void methods(void)
{
    os_request_t *r = ask((os_request_cfg_t){.url = url("http", "/echo/a?b=c#d"), .max = 4096});
    CHECK("GET", status(r) == 200 && says(r, "\"method\": \"GET\"") && says(r, "\"target\": \"/echo/a?b=c\""));
    char host[64];
    snprintf(host, sizeof host, "[\"Host\", \"aether.test:%d\"]", s_http);
    CHECK("the headers of every request", says(r, host) && says(r, "[\"User-Agent\", \"aether/1.0\"]") &&
        says(r, "[\"Accept\", \"*/*\"]") && !strstr(os_request_body(r, NULL), "Content-Length"));
    CHECK("a header of the answer, in any case", !strcmp(os_request_header(r, "content-TYPE", 0), "application/json") &&
        !os_request_header(r, "Content-Type", 1) && !os_request_header(r, "X-No", 0));
    os_request_close(r);

    const char *const heads[] = {"X-One: 1", "Accept: text/plain", "user-agent: mine", "X-Empty:", NULL};
    r = ask((os_request_cfg_t){.url = url("http", "/echo"), .method = "PROPFIND", .headers = heads, .max = 4096,
        .user = "Aladdin", .password = "open sesame"});
    CHECK("another method, and headers of the app's", says(r, "\"PROPFIND\"") && says(r, "[\"X-One\", \"1\"]") &&
        says(r, "[\"Accept\", \"text/plain\"]") && says(r, "[\"user-agent\", \"mine\"]") &&
        says(r, "[\"X-Empty\", \"\"]") && !strstr(os_request_body(r, NULL), "aether/1.0"));
    CHECK("Basic: RFC 7617's example", says(r, "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ=="));
    os_request_close(r);

    r = ask((os_request_cfg_t){.url = url("http", "/echo"), .body = "abc", .body_len = 3, .max = 4096});
    /* FIPS 180-2's example. */
    CHECK("POST from memory", says(r, "\"POST\"") && says(r, "[\"Content-Length\", \"3\"]") &&
        says(r, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/echo"), .method = "PUT", .body = "", .max = 4096});
    CHECK("PUT of nothing says so", says(r, "\"PUT\"") && says(r, "[\"Content-Length\", \"0\"]"));
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/big"), .method = "HEAD", .max = 16});
    os_request_info_t i = {.size = sizeof i};
    size_t n = 1;
    CHECK("HEAD: a length and no body", os_request_info(r, &i) == OS_REQUEST_DONE && i.status == 200 &&
        i.length == 300000 && i.received == 0 && os_request_body(r, &n) && n == 0);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/status?is=204"), .max = 16});
    CHECK("204 has no body", status(r) == 204 && os_request_info(r, NULL) == OS_REQUEST_DONE && says(r, ""));
    os_request_close(r);
}

static void answers(void)
{
    os_request_t *r = ask((os_request_cfg_t){.url = url("http", "/heads"), .max = 16});
    CHECK("headers that repeat, that are empty, that have spaces", !strcmp(os_request_header(r, "Set-Cookie", 0), "a=1") &&
        !strncmp(os_request_header(r, "Set-Cookie", 1), "b=2", 3) && !os_request_header(r, "Set-Cookie", 2) &&
        !strcmp(os_request_header(r, "X-Empty", 0), "") && !strcmp(os_request_header(r, "X-Last", 0), "z"));
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/slowly"), .max = 16});
    CHECK("an answer a byte at a time", says(r, "hello") && !strcmp(os_request_header(r, "X-Slow", 0), "yes"));
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/wait"), .max = 16});
    CHECK("1xx is not the answer", status(r) == 200 && says(r, "after") && os_request_header(r, "X-Late", 0) &&
        !os_request_header(r, "X-Early", 0));
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/status?is=503"), .max = 64});
    CHECK("503 is an answer, with its page", os_request_info(r, NULL) == OS_REQUEST_DONE && status(r) == 503 &&
        says(r, "page of 503") && !strcmp(os_request_header(r, "Retry-After", 0), "900"));
    os_request_close(r);
    static const char *const BIGS[] = {"/big", "/chunked", "/until-close"};
    for (size_t i = 0; i < 3; i++) {
        size_t n = 0;
        r = ask((os_request_cfg_t){.url = url("http", BIGS[i]), .max = 300000});
        const char *b = os_request_body(r, &n);
        char line[64];
        snprintf(line, sizeof line, "a large body in memory: %s", BIGS[i]);
        CHECK(line, b && is_big((const uint8_t *)b, n) && b[n] == '\0');
        os_request_close(r);
        r = ask((os_request_cfg_t){.url = url("http", BIGS[i]), .max = 299999});
        CHECK("and not one byte more than `max`", os_request_info(r, NULL) == OS_REQUEST_E_TOO_BIG &&
            !os_request_body(r, NULL));
        os_request_close(r);
    }
}

static void failures(void)
{
    static const struct {
        const char *what, *path;
        os_request_state_t state;
    } BAD[] = {{"an answer cut short", "/short", OS_REQUEST_E_CUT}, {"not HTTP", "/nonsense", OS_REQUEST_E_CUT},
        {"too many headers", "/many-heads", OS_REQUEST_E_CUT}};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        os_request_t *r = ask((os_request_cfg_t){.url = url("http", BAD[i].path), .max = 4096});
        CHECK(BAD[i].what, os_request_info(r, NULL) == BAD[i].state && !os_request_body(r, NULL));
        os_request_close(r);
    }
    uint32_t from = appload_net_now();
    os_request_t *r = ask((os_request_cfg_t){.url = url("http", "/silent"), .timeout_ms = 600});
    uint32_t took = appload_net_now() - from;
    CHECK("silence has an end", os_request_info(r, NULL) == OS_REQUEST_E_TIMEOUT && took >= 600 && took < 1200);
    char b;
    CHECK("and reading says so", os_request_read(r, &b, 1) == -1 && errno == EIO);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = "http://nobody.test/"});
    CHECK("a name nobody has", os_request_info(r, NULL) == OS_REQUEST_E_CONNECT);
    os_request_close(r);
    atomic_store(&s_online, false);
    r = ask((os_request_cfg_t){.url = "http://nobody.test/"});
    CHECK("without a network it says that", os_request_info(r, NULL) == OS_REQUEST_E_OFFLINE);
    os_request_close(r);
    atomic_store(&s_online, true);
    r = ask((os_request_cfg_t){.url = "http://127.0.0.1:1/"});
    CHECK("a door that is closed", os_request_info(r, NULL) == OS_REQUEST_E_CONNECT);
    os_request_close(r);
    atomic_store(&s_manifest, "internet");
    r = ask((os_request_cfg_t){.url = "http://192.168.1.1/"});
    CHECK("the manifest does not name \"lan\"", os_request_info(r, NULL) == OS_REQUEST_E_DENIED);
    os_request_close(r);
    atomic_store(&s_manifest, "internet lan");
}

static void pieces(void)
{
    os_request_cfg_t c = {.size = sizeof c, .url = url("http", "/big")};
    os_request_t *r = os_request_open(&c);
    char one;
    CHECK("nothing to read yet", os_request_read(r, &one, 1) == -1 && errno == EWOULDBLOCK);
    usleep(300 * 1000);
    os_request_info_t i = {.size = sizeof i};
    os_request_info(r, &i);
    CHECK("the server is held back while nobody reads", i.state == OS_REQUEST_ANSWERING && i.received < 40000 &&
        i.length == 300000);
    static uint8_t all[300001];
    size_t n = 0;
    int got = 1;
    while (got > 0) {
        os_request_wait(r, 5000);
        got = os_request_read(r, all + n, n + 777 < sizeof all ? 777 : sizeof all - n);
        n += got > 0 ? (size_t)got : 0;
    }
    CHECK("a body in pieces", got == 0 && is_big(all, n));
    os_request_close(r);
}

static size_t file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (size_t)st.st_size : (size_t)-1;
}

static bool file_is_big(const char *path)
{
    static uint8_t all[300001];
    FILE *f = fopen(path, "rb");
    const size_t n = f ? fread(all, 1, sizeof all, f) : 0;
    if (f) {
        fclose(f);
    }
    return is_big(all, n);
}

static void files(void)
{
    char path[300];
    char part[310];
    snprintf(path, sizeof path, "%s/saved", s_dir);
    snprintf(part, sizeof part, "%s.part", path);
    os_request_t *r = ask((os_request_cfg_t){.url = url("http", "/chunked"), .save_path = path});
    CHECK("a download to a file", os_request_info(r, NULL) == OS_REQUEST_DONE && file_is_big(path) &&
        file_size(part) == (size_t)-1);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/status?is=404"), .save_path = path});
    CHECK("a 404 is not the file", os_request_info(r, NULL) == OS_REQUEST_DONE && status(r) == 404 && file_is_big(path));
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/short"), .save_path = path});
    CHECK("nor is half an answer", os_request_info(r, NULL) == OS_REQUEST_E_CUT && file_is_big(path) &&
        file_size(part) == (size_t)-1);
    os_request_close(r);
    uint8_t sum[32];
    char hex[65];
    static uint8_t big[300000];
    for (size_t i = 0; i < sizeof big; i++) {
        big[i] = (uint8_t)(i * 7 % 251);
    }
    mbedtls_sha256(big, sizeof big, sum, 0);
    for (int i = 0; i < 32; i++) {
        snprintf(hex + 2 * i, 3, "%02x", sum[i]);
    }
    r = ask((os_request_cfg_t){.url = url("https", "/echo"), .body_path = path, .max = 4096,
        .tls = &(os_tls_cfg_t){.size = sizeof(os_tls_cfg_t), .ca_pem = s_ca}});
    os_request_info_t i = {.size = sizeof i};
    os_request_info(r, &i);
    CHECK("an upload from a file, over TLS", says(r, hex) && says(r, "\"POST\"") && i.sent == 300000);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/hang-up-after"), .save_path = path});
    CHECK("a download replaces the file", file_size(path) == 3);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/big"), .save_path = "/nowhere/at/all"});
    CHECK("a file that cannot be", os_request_info(r, NULL) == OS_REQUEST_E_FILE);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/echo"), .body_path = "/nowhere/at/all"});
    CHECK("nor be sent", os_request_info(r, NULL) == OS_REQUEST_E_FILE);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/refuse"), .body = big, .body_len = sizeof big, .max = 16});
    CHECK("an answer that comes before all is sent", status(r) == 413 && says(r, "no!"));
    os_request_close(r);
}

static os_request_t *moved(const char *to, const char *method, const char *body, int redirects)
{
    char path[256];
    snprintf(path, sizeof path, "/to?%s", to);
    static const char *const HEADS[] = {"Cookie: secret", "X-Key: secret", "Content-Type: text/x", NULL};
    return ask((os_request_cfg_t){.url = url("http", path), .method = method, .body = body,
        .body_len = body ? strlen(body) : 0, .headers = HEADS, .user = "u", .password = "secret", .max = 4096,
        .redirects = redirects});
}

static void redirects(void)
{
    os_request_t *r = moved("is=302&at=echo/x%3Fy", NULL, NULL, 0);
    char end[64];
    snprintf(end, sizeof end, "aether.test:%d/echo/x?y", s_http);
    CHECK("a redirect beside it keeps the headers", says(r, "\"/echo/x?y\"") && says(r, "Basic") && says(r, "X-Key") &&
        strstr(os_request_url(r), end));
    CHECK("on the same connection", says(r, "\"nth\": 2"));
    os_request_close(r);
    r = moved("is=307&at=http://other.test:PLAIN/echo", "PUT", "abc", 0);
    CHECK("307 to another server: the method and the body", says(r, "\"PUT\"") && says(r, "ba7816bf") &&
        says(r, "text/x"));
    CHECK("but none of its secrets", !strstr(os_request_body(r, NULL), "ecret") &&
        !strstr(os_request_body(r, NULL), "Authorization"));
    os_request_close(r);
    r = moved("is=303&at=/echo", "PUT", "abc", 0);
    CHECK("303 asks with GET and sends nothing", says(r, "\"GET\"") && says(r, "\"length\": 0"));
    os_request_close(r);
    r = moved("is=301&at=/echo", NULL, "abc", 0);
    CHECK("301 of a POST too", says(r, "\"GET\"") && says(r, "\"length\": 0"));
    os_request_close(r);
    r = moved("is=302&at=/echo", NULL, NULL, -1);
    CHECK("none is followed when none is wanted", status(r) == 302 && says(r, "moved") &&
        !strcmp(os_request_header(r, "Location", 0), "/echo"));
    os_request_close(r);
    r = moved("is=302&at=/to?is=302%26at=/echo", NULL, NULL, 1);
    CHECK("too many", os_request_info(r, NULL) == OS_REQUEST_E_REDIRECT);
    os_request_close(r);
    const os_tls_cfg_t tls = {.size = sizeof tls, .ca_pem = s_ca};
    r = ask((os_request_cfg_t){.url = url("https", "/to?is=302&at=http://aether.test:PLAIN/echo"), .max = 4096, .tls = &tls});
    CHECK("never from https:// to http://", os_request_info(r, NULL) == OS_REQUEST_E_REDIRECT);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("https", "/to?is=302&at=https://other.test:SECURE/echo"), .max = 4096, .tls = &tls});
    CHECK("another server is not trusted for the first one's authority", os_request_info(r, NULL) == OS_REQUEST_E_CERT);
    os_request_close(r);
}

static void tls(void)
{
    const os_tls_cfg_t ca = {.size = sizeof ca, .ca_pem = s_ca};
    os_request_t *r = ask((os_request_cfg_t){.url = url("https", "/echo"), .max = 4096, .tls = &ca});
    const int first = nth(r);
    CHECK("https", says(r, "\"GET\"") && first > 0);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("https", "/chunked"), .max = 300000, .tls = &ca});
    size_t n = 0;
    const char *b = os_request_body(r, &n);
    CHECK("a large body over TLS", b && is_big((const uint8_t *)b, n));
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("https", "/echo"), .max = 4096, .tls = &ca});
    CHECK("the third request needs no new handshake", nth(r) == first + 2);
    os_request_close(r);
    const os_tls_cfg_t pin = {.size = sizeof pin, .pin = s_pin};
    r = ask((os_request_cfg_t){.url = url("https", "/echo"), .max = 4096, .tls = &pin});
    CHECK("another way to trust is another connection", says(r, "\"nth\": 1"));
    os_request_close(r);
    uint8_t wrong[32] = {1};
    const os_tls_cfg_t other = {.size = sizeof other, .pin = wrong};
    r = ask((os_request_cfg_t){.url = url("https", "/echo"), .max = 4096, .tls = &other});
    CHECK("not the pinned certificate", os_request_info(r, NULL) == OS_REQUEST_E_CERT);
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("https", "/echo"), .max = 4096});
    CHECK("nor one of a public authority", os_request_info(r, NULL) == OS_REQUEST_E_CERT);
    os_request_close(r);
}

static void kept(void)
{
    os_request_t *r = ask((os_request_cfg_t){.url = url("http", "/echo"), .max = 4096});
    os_request_close(r);
    r = ask((os_request_cfg_t){.url = url("http", "/hang-up-after"), .max = 16});
    CHECK("a kept connection serves again", says(r, "bye"));
    os_request_close(r);
    usleep(100 * 1000);
    r = ask((os_request_cfg_t){.url = url("http", "/echo"), .body = "x", .body_len = 1, .max = 4096});
    CHECK("one the server closed is not used", says(r, "\"nth\": 1"));
    os_request_close(r);
    /* It hangs up on the next request without a word: a GET may be repeated,
     * and nobody knows what a POST has already done. */
    os_request_close(ask((os_request_cfg_t){.url = url("http", "/dies-after"), .max = 16}));
    r = ask((os_request_cfg_t){.url = url("http", "/echo"), .max = 4096});
    CHECK("one that dies under a GET is replaced", says(r, "\"nth\": 1"));
    os_request_close(r);
    os_request_close(ask((os_request_cfg_t){.url = url("http", "/dies-after"), .max = 16}));
    r = ask((os_request_cfg_t){.url = url("http", "/echo"), .body = "x", .body_len = 1, .max = 4096});
    CHECK("but a POST is not sent twice", os_request_info(r, NULL) == OS_REQUEST_E_CUT);
    os_request_close(r);
}

static void several(void)
{
    os_request_t *r[OS_REQUEST_OPEN];
    int open = 0;
    for (int i = 0; i < OS_REQUEST_OPEN; i++) {
        os_request_cfg_t c = {.size = sizeof c, .url = url("http", i % 2 ? "/chunked" : "/slowly"), .max = 300000};
        r[i] = os_request_open(&c);
        open += r[i] != NULL;
    }
    os_request_cfg_t c = {.size = sizeof c, .url = url("http", "/echo")};
    CHECK("sixteen open and no more", open == OS_REQUEST_OPEN && !os_request_open(&c));
    int good = 0;
    for (int i = 0; i < OS_REQUEST_OPEN; i++) {
        size_t n = 0;
        finish(r[i]);
        const char *b = os_request_body(r[i], &n);
        good += b && (i % 2 ? is_big((const uint8_t *)b, n) : !strcmp(b, "hello"));
        os_request_close(r[i]);
    }
    CHECK("and all of them arrive", good == OS_REQUEST_OPEN);
    /* One that never answers does not stop another. */
    c.url = "http://slow.test:1/";
    os_request_t *slow = os_request_open(&c);
    const uint32_t from = appload_net_now();
    os_request_t *quick = ask((os_request_cfg_t){.url = url("http", "/echo"), .max = 4096});
    CHECK("a slow one holds nobody up", status(quick) == 200 && appload_net_now() - from < 600);
    os_request_close(slow);
    os_request_close(quick);
}

/* --- WebSockets -------------------------------------------------------------------------------------- */

static os_ws_t *ws(const char *scheme, const char *what, os_ws_cfg_t c)
{
    char path[64];
    snprintf(path, sizeof path, "/ws/%s", what);
    c.size = sizeof c;
    c.url = url(scheme, path);
    return os_ws_open(&c);
}

static os_ws_state_t ws_end(os_ws_t *w)
{
    os_ws_msg_t m = {.size = sizeof m};
    const uint32_t from = appload_net_now();
    while (os_ws_info(w, NULL) < OS_WS_CLOSED && appload_net_now() - from < 10000) {
        os_ws_wait(w, 1000);
        os_ws_next(w, &m);
    }
    return os_ws_info(w, NULL);
}

/* What the server heard at the end; asked past the code under test. */
static int said(const char *what)
{
    for (int i = 0; i < 60; i++) {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        const struct sockaddr_in to = {
            .sin_family = AF_INET, .sin_port = htons((uint16_t)s_said), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        char buf[512];
        int n = snprintf(buf, sizeof buf, "GET /%s HTTP/1.0\r\n\r\n", what);
        size_t got = 0;
        if (connect(fd, (const struct sockaddr *)&to, sizeof to) == 0 && send(fd, buf, (size_t)n, 0) == n) {
            ssize_t r;
            while ((r = recv(fd, buf + got, sizeof buf - 1 - got, 0)) > 0) {
                got += (size_t)r;
            }
        }
        close(fd);
        buf[got] = '\0';
        const char *body = strstr(buf, "\r\n\r\n");
        const int code = body ? atoi(body + 4) : -3;
        if (code != -2) {
            return code;
        }
        usleep(50 * 1000);
    }
    return -2;
}

static bool ws_hears(os_ws_t *w, const void *data, size_t len, bool text)
{
    os_ws_msg_t m = {.size = sizeof m};
    const bool ok = os_ws_wait(w, 5000) && os_ws_next(w, &m) && m.len == len && !memcmp(m.data, data, len) &&
                    m.data[len] == '\0' && m.text == text;
    if (!ok) {
        printf("     state %d, %zu bytes: %.60s\n", (int)os_ws_info(w, NULL), m.len, m.data ? m.data : "(none)");
    }
    return ok;
}

static void sockets_echo(const char *scheme)
{
    const os_tls_cfg_t ca = {.size = sizeof ca, .ca_pem = s_ca};
    char what[16];
    snprintf(what, sizeof what, "echo-%s", scheme);
    os_ws_t *w = ws(scheme, what, (os_ws_cfg_t){.tls = &ca, .max = OS_WS_MAX});
    printf("     %s\n", scheme);
    CHECK("ws: what is sent before it opens goes first", os_ws_send_text(w, "hello") && ws_hears(w, "hello", 5, true) &&
        os_ws_info(w, NULL) == OS_WS_OPEN);
    static uint8_t big[OS_WS_MAX];
    for (size_t i = 0; i < sizeof big; i++) {
        big[i] = (uint8_t)(i * 7 % 251);
    }
    static const size_t SIZES[] = {0, 1, 125, 126, 65535, 65536, OS_WS_MAX};
    bool ok = true;
    for (size_t i = 0; i < sizeof SIZES / sizeof SIZES[0]; i++) {
        ok &= os_ws_send(w, big, SIZES[i]) && ws_hears(w, big, SIZES[i], false);
    }
    CHECK("ws: every length of a header, and the largest", ok);
    CHECK("ws: bytes that are not text are not sent as it", !os_ws_send_text(w, "\xff"));
    os_ws_send_text(w, "last");
    os_ws_close(w);
    CHECK("ws: closing says goodbye", said(what) == 1000);
    CHECK("ws: closed is closed", os_ws_info(w, NULL) == OS_WS_E_MEMORY && !os_ws_send_text(w, "x"));
}

static void sockets(void)
{
    sockets_echo("ws");
    sockets_echo("wss");
    os_ws_info_t i = {.size = sizeof i};
    os_ws_t *w = ws("ws", "greets", (os_ws_cfg_t){0});
    CHECK("ws: a message that comes with the handshake", ws_hears(w, "welcome", 7, true));
    CHECK("ws: a ping is answered with what it said", ws_hears(w, "pong: are you there", 19, true));
    os_ws_close(w);
    w = ws("ws", "pieces", (os_ws_cfg_t){0});
    const char *text = "año €uro 😀";
    CHECK("ws: a message in pieces, a character split between two", ws_hears(w, text, strlen(text), true));
    os_ws_close(w);
    w = ws("ws", "goodbye", (os_ws_cfg_t){0});
    ws_end(w);
    os_ws_info(w, &i);
    CHECK("ws: why the server leaves", i.state == OS_WS_CLOSED && i.code == 4001 && !strcmp(i.reason, "adiós"));
    CHECK("ws: which is answered", said("goodbye") == 4001);
    os_ws_close(w);
    w = ws("ws", "cut", (os_ws_cfg_t){0});
    CHECK("ws: a connection that breaks", ws_end(w) == OS_WS_E_CUT);
    os_ws_close(w);

    w = ws("ws", "refused", (os_ws_cfg_t){0});
    ws_end(w);
    os_ws_info(w, &i);
    CHECK("ws: 401", i.state == OS_WS_E_REFUSED && i.status == 401);
    os_ws_close(w);
    static const char *const NOT[] = {"bad-accept", "extension", "other-protocol"};
    bool ok = true;
    for (size_t k = 0; k < 3; k++) {
        w = ws("ws", NOT[k], (os_ws_cfg_t){.protocols = "chat.v1, chat.v2"});
        ok &= ws_end(w) == OS_WS_E_REFUSED;
        os_ws_close(w);
    }
    CHECK("ws: an answer that agrees to something else", ok);
    w = ws("ws", "protocol", (os_ws_cfg_t){.protocols = "chat.v1, chat.v2"});
    os_ws_send_text(w, "x");
    os_ws_wait(w, 5000);
    os_ws_info(w, &i);
    CHECK("ws: the subprotocol it chose", i.state == OS_WS_OPEN && !strcmp(i.protocol, "chat.v2") && i.status == 101);
    os_ws_close(w);

    static const struct {
        const char *what;
        int code;
        os_ws_state_t state;
    } BAD[] = {{"masked", 1002, OS_WS_E_PROTOCOL}, {"reserved", 1002, OS_WS_E_PROTOCOL},
        {"opcode", 1002, OS_WS_E_PROTOCOL}, {"long-ping", 1002, OS_WS_E_PROTOCOL},
        {"split-ping", 1002, OS_WS_E_PROTOCOL}, {"orphan", 1002, OS_WS_E_PROTOCOL},
        {"nested", 1002, OS_WS_E_PROTOCOL}, {"not-utf8", 1007, OS_WS_E_PROTOCOL},
        {"wasteful", 1002, OS_WS_E_PROTOCOL}, {"code", 1002, OS_WS_E_PROTOCOL},
        {"half-code", 1002, OS_WS_E_PROTOCOL}, {"too-big", 1009, OS_WS_E_TOO_BIG}};
    for (size_t k = 0; k < sizeof BAD / sizeof BAD[0]; k++) {
        w = ws("ws", BAD[k].what, (os_ws_cfg_t){0});
        const os_ws_state_t s = ws_end(w);
        const int code = said(BAD[k].what);
        char line[64];
        snprintf(line, sizeof line, "ws: %s ends it, with %d", BAD[k].what, BAD[k].code);
        CHECK(line, s == BAD[k].state && code == BAD[k].code);
        os_ws_close(w);
    }

    /* One that never opens, so that nothing leaves. */
    char nobody[64];
    snprintf(nobody, sizeof nobody, "wss://aether.test:%d/", s_nobody);
    static char big[OS_WS_MAX + 1];
    w = os_ws_open(&(os_ws_cfg_t){.size = sizeof(os_ws_cfg_t), .url = nobody});
    CHECK("ws: no more waits than may", !os_ws_send(w, big, OS_WS_MAX + 1) && os_ws_send(w, big, OS_WS_MAX) &&
        !os_ws_send(w, big, OS_WS_MAX) && os_ws_info(w, &i) == OS_WS_CONNECTING && i.unsent > OS_WS_MAX);
    os_ws_close(w);

    w = ws("ws", "flood", (os_ws_cfg_t){.max = 20000});
    usleep(500 * 1000);
    int next = 0;
    os_ws_msg_t m = {.size = sizeof m};
    while (next < 400 && os_ws_wait(w, 5000) && os_ws_next(w, &m) && m.len == 1004 &&
           ((uint8_t)m.data[2] << 8 | (uint8_t)m.data[3]) == next) {
        next++;
    }
    CHECK("ws: a flood arrives whole and in order", next == 400);
    os_ws_close(w);
    const uint32_t from = appload_net_now();
    w = ws("ws", "deaf", (os_ws_cfg_t){.ping_s = 1});
    const os_ws_state_t s = ws_end(w);
    const uint32_t took = appload_net_now() - from;
    CHECK("ws: a server that answers no ping is given up", s == OS_WS_E_CUT && took >= 1900 && took < 3500);
    os_ws_close(w);
    CHECK("ws: what is not valid is refused", !ws("http", "echo", (os_ws_cfg_t){0}) &&
        !ws("ws", "echo", (os_ws_cfg_t){.protocols = "a\r\nb"}) && !ws("ws", "echo", (os_ws_cfg_t){.max = OS_WS_MAX + 1}));
}

/* --- closing the app ------------------------------------------------------------------------------------ */

static void open_app(void)
{
    appload_net_begin();
    appload_tls_begin();
    appload_web_begin();
}

typedef struct {
    os_request_t *r;
    bool ready;
} waiter_t;

static void *wait_for_ever(void *p)
{
    waiter_t *w = p;
    w->ready = os_request_wait(w->r, -1);
    return NULL;
}

/* In the thread that is the LVGL task, as the loader does. */
static void closing(void)
{
    static const char *const WHAT[] = {"in a name", "in a connect", "in a handshake", "in an answer", "in a download",
        "with WebSockets", "with nothing left"};
    for (int k = 0; k < 7; k++) {
        open_app();
        char nobody[64];
        char path[300];
        snprintf(nobody, sizeof nobody, "https://aether.test:%d/", s_nobody);
        snprintf(path, sizeof path, "%s/closing", s_dir);
        const char *const urls[] = {"http://slow.test:1/", "http://192.0.2.1/", nobody, url("http", "/silent"),
            url("http", "/big")};
        const os_tls_cfg_t ca = {.size = sizeof ca, .ca_pem = s_ca};
        waiter_t w = {0};
        pthread_t t;
        if (k < 5) {
            os_request_cfg_t c = {.size = sizeof c, .url = urls[k], .save_path = k == 3 ? path : NULL};
            w.r = os_request_open(&c);
            pthread_create(&t, NULL, wait_for_ever, &w);
        } else if (k == 5) {
            os_ws_send_text(ws("ws", "away", (os_ws_cfg_t){0}), "hello");
            os_ws_send_text(ws("wss", "away-s", (os_ws_cfg_t){.tls = &ca}), "hello");
        } else {
            os_request_cfg_t c = {.size = sizeof c, .url = url("http", "/echo")};
            os_request_close(os_request_open(&c));
        }
        usleep(400 * 1000);
        const uint32_t from = appload_net_now();
        const bool out = appload_net_quiesce();
        if (k < 5) {
            pthread_join(t, NULL);
        }
        const unsigned left = appload_web_end(out);
        const unsigned conns = appload_tls_end(out);
        const unsigned socks = appload_net_end();
        const uint32_t took = appload_net_now() - from;
        char line[96];
        snprintf(line, sizeof line, "closing %s: %u ms, %u left", WHAT[k], (unsigned)took, left);
        const unsigned expected = k < 5 ? 1 : k == 5 ? 2 : 0;
        CHECK(line, out && took < 500 && left == expected && conns == 0 && socks == 0);
        if (k == 5) {
            CHECK("closing says goodbye on its way out", said("away") == 1001 && said("away-s") == 1001);
        }
        CHECK("closed: everything is refused", !os_request_open(&(os_request_cfg_t){.size = sizeof(os_request_cfg_t), .url = "http://a/"}) &&
            !os_request_wait(w.r, 100));
    }
    usleep(1300 * 1000); /* the resolver ends on its own */
}

static void *in_a_task(void *arg)
{
    (void)arg;
    refusals();
    methods();
    answers();
    failures();
    pieces();
    files();
    redirects();
    kept();
    tls();
    several();
    sockets();
    return NULL;
}

int main(void)
{
    const char *dir = getenv("WEB_DIR");
    snprintf(s_dir, sizeof s_dir, "%s", dir);
    char path[300];
    snprintf(path, sizeof path, "%s/ports", dir);
    FILE *f = fopen(path, "r");
    if (!f || fscanf(f, "%d %d %d %d", &s_http, &s_https, &s_said, &s_nobody) != 4) {
        printf("FAIL no server\n");
        return 1;
    }
    fclose(f);
    snprintf(path, sizeof path, "%s/ca.pem", dir);
    f = fopen(path, "r");
    s_ca = calloc(1, 8192);
    bool read = f && fread(s_ca, 1, 8191, f) > 0;
    fclose(f);
    snprintf(path, sizeof path, "%s/fingerprint", dir);
    f = fopen(path, "r");
    for (int i = 0; i < 32; i++) {
        unsigned b = 0;
        read &= fscanf(f, i ? ":%x" : "%x", &b) == 1;
        s_pin[i] = (uint8_t)b;
    }
    fclose(f);
    if (!read) {
        printf("FAIL no certificate\n");
        return 1;
    }

    urls();
    frames();
    open_app();
    pthread_t t;
    pthread_create(&t, NULL, in_a_task, NULL);
    pthread_join(t, NULL);
    os_request_cfg_t c = {.size = sizeof c, .url = url("http", "/silent")};
    os_request_t *r = os_request_open(&c);
    const uint32_t from = appload_net_now();
    CHECK("ui: waiting only looks", !os_request_wait(r, 5000) && appload_net_now() - from < 200);
    os_request_close(r);
    const bool out = appload_net_quiesce();
    CHECK("nothing is left of any of it", appload_web_end(out) == 0 && appload_tls_end(out) == 0 && appload_net_end() == 0);
    closing();
    free(s_ca);
    printf("%s\n", s_failed ? "FAILED" : "all ok");
    return s_failed != 0;
}
