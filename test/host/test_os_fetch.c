/* os_fetch_text() against a server written out by hand: what it says of each
 * status, a body that fits exactly, one byte more, one cut short, redirects
 * and a cancel. Built as for the device, whose redirect code it runs. */
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "os_fetch.h"
#include "svc_net.h"

static int fails;

#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                                \
        }                                                           \
    } while (0)

/* --- the server ------------------------------------------------------------ */

typedef struct {
    int status;
    const char *body;
    int announced; /* its Content-Length */
} answer_t;

static struct esp_http_client {
    bool online, refuses, downgrades;
    const answer_t *answers; /* one a request */
    int at, sent, opened, live, largest_read;
    atomic_bool *cancel_after_read;
} S;

void svc_net_get(net_status_t *out)
{
    out->connected = S.online;
}

esp_err_t esp_crt_bundle_attach(void *conf)
{
    (void)conf;
    return ESP_OK;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    CHECK(cfg->crt_bundle_attach == esp_crt_bundle_attach);
    CHECK(cfg->timeout_ms > 0);
    S.live++;
    return &S;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len)
{
    (void)write_len;
    c->opened++;
    c->sent = 0;
    return c->refuses ? ESP_FAIL : ESP_OK;
}

int esp_http_client_fetch_headers(esp_http_client_handle_t c)
{
    return c->answers[c->at].announced;
}

int esp_http_client_get_status_code(esp_http_client_handle_t c)
{
    return c->answers[c->at].status;
}

esp_err_t esp_http_client_set_redirection(esp_http_client_handle_t c)
{
    if (c->downgrades) {
        return ESP_FAIL; /* as esp_http_client answers https -> http */
    }
    c->at++;
    return ESP_OK;
}

int esp_http_client_read(esp_http_client_handle_t c, char *buf, int len)
{
    const char *body = c->answers[c->at].body;
    const int left = (int)strlen(body) - c->sent;
    const int n = left < len ? left : len;
    c->largest_read = len > c->largest_read ? len : c->largest_read;
    memcpy(buf, body + c->sent, (size_t)n);
    c->sent += n;
    if (c->cancel_after_read) {
        atomic_store(c->cancel_after_read, true);
    }
    return n;
}

bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c)
{
    return c->sent == c->answers[c->at].announced;
}

esp_err_t esp_http_client_flush_response(esp_http_client_handle_t c, int *len)
{
    (void)c;
    (void)len;
    return ESP_OK;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t c)
{
    (void)c;
    return ESP_OK;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c)
{
    c->live--;
    return ESP_OK;
}

/* --- the checks -------------------------------------------------------------- */

static char buf[8192];
static size_t len;
static int status;

static os_fetch_err_t get(const answer_t *answers, size_t cap, atomic_bool *cancel)
{
    S = (struct esp_http_client){.online = true, .answers = answers, .cancel_after_read = cancel};
    memset(buf, 'x', sizeof buf);
    len = 99;
    status = 99;
    const os_fetch_err_t e = os_fetch_text("https://example.org/a", buf, cap, &len, &status, cancel);
    CHECK(S.live == 0);
    return e;
}

static void test_whole(void)
{
    CHECK(get((answer_t[]){{200, "12345678", 8}}, 10, NULL) == OS_FETCH_OK);
    CHECK(len == 8 && status == 200 && strcmp(buf, "12345678") == 0);
    /* Two bytes over the text are what tells a full buffer from a longer body. */
    CHECK(get((answer_t[]){{200, "12345678", 8}}, 9, NULL) == OS_FETCH_E_TOO_BIG);
    CHECK(len == 0 && buf[0] == '\0' && status == 200);
    CHECK(get((answer_t[]){{200, "", 0}}, 9, NULL) == OS_FETCH_OK && len == 0);
}

static void test_statuses(void)
{
    static const int NOT_OK[] = {204, 206, 403, 404, 429, 500, 503};
    for (size_t i = 0; i < sizeof NOT_OK / sizeof *NOT_OK; i++) {
        CHECK(get((answer_t[]){{NOT_OK[i], "sorry", 5}}, 64, NULL) == OS_FETCH_E_HTTP);
        CHECK(status == NOT_OK[i] && len == 0 && buf[0] == '\0' && S.opened == 1);
    }
    CHECK(
        get((answer_t[]){{-1, "", 0}}, 64, NULL) == OS_FETCH_E_HTTP && status == 0); /* headers never came */
}

static void test_cut_short(void)
{
    CHECK(get((answer_t[]){{200, "1234", 8}}, 64, NULL) == OS_FETCH_E_HTTP);
    CHECK(status == 200 && len == 0 && buf[0] == '\0');
}

static void test_no_server(void)
{
    S = (struct esp_http_client){.online = false};
    CHECK(os_fetch_text("https://example.org/a", buf, 64, &len, &status, NULL) == OS_FETCH_E_OFFLINE);
    CHECK(S.opened == 0 && status == 0);
    S = (struct esp_http_client){.online = true, .refuses = true};
    CHECK(os_fetch_text("https://example.org/a", buf, 64, &len, NULL, NULL) == OS_FETCH_E_HTTP);
    CHECK(S.live == 0);
}

static void test_redirects(void)
{
    CHECK(get((answer_t[]){{302, "", 0}, {301, "", 0}, {200, "there", 5}}, 64, NULL) == OS_FETCH_OK);
    CHECK(strcmp(buf, "there") == 0 && status == 200 && S.opened == 3);
    const answer_t round[] = {
        {302, "", 0}, {302, "", 0}, {302, "", 0}, {302, "", 0}, {302, "", 0}, {302, "", 0}, {302, "", 0}};
    CHECK(get(round, 64, NULL) == OS_FETCH_E_HTTP && status == 0 && S.opened == 6);
    S = (struct esp_http_client){.online = true, .downgrades = true, .answers = (answer_t[]){{302, "", 0}}};
    CHECK(os_fetch_text("https://example.org/a", buf, 64, &len, &status, NULL) == OS_FETCH_E_HTTP);
    CHECK(status == 302 && S.opened == 1);
}

static void test_cancel(void)
{
    static char big[6001];
    memset(big, 'a', sizeof big - 1);
    atomic_bool cancel = false;
    CHECK(get((answer_t[]){{200, big, 6000}}, sizeof buf, &cancel) == OS_FETCH_E_CANCELLED);
    CHECK(len == 0 && S.sent == 2048); /* seen at the next read, not at the end */
    CHECK(get((answer_t[]){{200, big, 6000}}, sizeof buf, NULL) == OS_FETCH_OK && len == 6000);
    CHECK(S.largest_read == 2048);
}

int main(void)
{
    test_whole();
    test_statuses();
    test_cut_short();
    test_no_server();
    test_redirects();
    test_cancel();
    printf("os_fetch: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
