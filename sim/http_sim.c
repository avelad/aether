/*
 * esp_http_client for the simulator, over libcurl.
 *
 * A path that has never executed is a path nobody has checked, so the online
 * tile fetcher runs here for real. This is the smallest thing that makes it execute for
 * real: same calls, same order, same meanings.
 *
 * The whole body is fetched on open() and read() serves it from memory. The
 * streaming shape of the ESP API is there for a device with 512 KB of RAM
 * pulling something that might be megabytes; a map tile is tens of kilobytes
 * and this is a Mac. Buffering keeps the translation to curl to a dozen lines
 * instead of a callback-driven state machine that could disagree with the
 * device's behaviour in ways nobody would notice.
 *
 * AETHER_SIM_HTTP_REWRITE="<prefix>=><replacement>" swaps a URL's prefix
 * before the request, so a test can serve pinned files from a local server
 * without the code under test knowing. Read on every open, so a test can
 * change it between downloads.
 *
 * WHAT THIS DOES NOT REPRODUCE: the device's TLS, its certificate bundle, its
 * timeouts under a flaky RMII link, or its memory pressure. Anything that
 * turns on those is a hardware claim. See sim/README.md.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curl/curl.h>

#include "esp_http_client.h"

/* Map tiles are tens of KB; the ADS-B aircraft database is about 8 MB of
 * gzip. Buffered whole here, which a Mac can afford; the device streams it. */
#define BODY_MAX (16u * 1024 * 1024)

struct esp_http_client {
    char *url;
    char *agent;
    long timeout_ms;
    uint8_t *body;
    size_t len;
    size_t read_pos;
    int status;
    /* Kept between requests, as the device keeps its socket: curl reuses
     * the connection of an easy handle for the next URL on the same host. */
    CURL *curl;
};

static size_t sink(char *p, size_t sz, size_t n, void *user)
{
    struct esp_http_client *c = user;
    size_t add = sz * n;
    if (c->len + add > BODY_MAX) {
        return 0;      /* curl aborts the transfer */
    }
    uint8_t *grown = realloc(c->body, c->len + add);
    if (!grown) {
        return 0;
    }
    c->body = grown;
    memcpy(c->body + c->len, p, add);
    c->len += add;
    return add;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    if (!cfg || !cfg->url) {
        return NULL;
    }
    struct esp_http_client *c = calloc(1, sizeof *c);
    if (!c) {
        return NULL;
    }
    c->url = strdup(cfg->url);
    c->agent = cfg->user_agent ? strdup(cfg->user_agent) : NULL;
    c->timeout_ms = cfg->timeout_ms > 0 ? cfg->timeout_ms : 15000;
    if (!c->url) {
        free(c);
        return NULL;
    }
    return c;
}

/* The URL to request: c->url, or its rewrite (see the note at the top). */
static void effective_url(const char *url, char *out, size_t capacity)
{
    const char *rule = getenv("AETHER_SIM_HTTP_REWRITE");
    const char *arrow = rule ? strstr(rule, "=>") : NULL;
    size_t prefix = arrow ? (size_t)(arrow - rule) : 0;
    if (arrow && prefix && !strncmp(url, rule, prefix)) {
        snprintf(out, capacity, "%s%s", arrow + 2, url + prefix);
    } else {
        snprintf(out, capacity, "%s", url);
    }
}

esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len)
{
    (void)write_len;
    if (!c) {
        return ESP_FAIL;
    }

    /* A new response: nothing of the last one is left to read. */
    free(c->body);
    c->body = NULL;
    c->len = c->read_pos = 0;
    if (!c->curl) {
        c->curl = curl_easy_init();
    }
    CURL *h = c->curl;
    if (!h) {
        return ESP_FAIL;
    }

    char url[1024];
    effective_url(c->url, url, sizeof url);
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, c->timeout_ms);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, sink);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, c);
    if (c->agent) {
        curl_easy_setopt(h, CURLOPT_USERAGENT, c->agent);
    }
    /* The device attaches a certificate bundle; here the system's trust store
     * is the equivalent and curl uses it by default. Verification stays ON --
     * a simulator that skips it would be testing something the board does not
     * do. */

    CURLcode rc = curl_easy_perform(h);
    if (rc == CURLE_OK) {
        long code = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        c->status = (int)code;
    } else {
        c->status = 0;
        free(c->body);
        c->body = NULL;
        c->len = 0;
    }
    return (rc == CURLE_OK) ? ESP_OK : ESP_FAIL;
}

int esp_http_client_fetch_headers(esp_http_client_handle_t c)
{
    return c ? (int)c->len : 0;
}

int esp_http_client_get_status_code(esp_http_client_handle_t c)
{
    return c ? c->status : 0;
}

int esp_http_client_read(esp_http_client_handle_t c, char *buf, int len)
{
    if (!c || !buf || len <= 0) {
        return -1;
    }
    size_t left = c->len - c->read_pos;
    if (left == 0) {
        return 0;                     /* the caller's loop ends on 0 */
    }
    size_t take = ((size_t)len < left) ? (size_t)len : left;
    memcpy(buf, c->body + c->read_pos, take);
    c->read_pos += take;
    return (int)take;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t c)
{
    if (c && c->curl) {
        curl_easy_cleanup(c->curl);
        c->curl = NULL;
    }
    return ESP_OK;
}

esp_err_t esp_http_client_set_url(esp_http_client_handle_t c, const char *url)
{
    if (!c || !url) {
        return ESP_FAIL;
    }
    char *copy = strdup(url);
    if (!copy) {
        return ESP_FAIL;
    }
    free(c->url);
    c->url = copy;
    return ESP_OK;
}

bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c)
{
    return c && c->read_pos == c->len;
}

esp_err_t esp_http_client_flush_response(esp_http_client_handle_t c, int *len)
{
    if (!c) {
        return ESP_FAIL;
    }
    if (len) {
        *len = (int)(c->len - c->read_pos);
    }
    c->read_pos = c->len;
    return ESP_OK;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c)
{
    if (!c) {
        return ESP_OK;
    }
    esp_http_client_close(c);
    free(c->body);
    free(c->url);
    free(c->agent);
    free(c);
    return ESP_OK;
}
