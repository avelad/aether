/*
 * os_fetch -- see os_fetch.h.
 *
 * TLS against the certificate bundle, like every other download here.
 * esp_http_client follows redirects only in perform(), so the streaming
 * open() below follows them itself.
 */
#include "os_fetch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_log.h"
#include "mbedtls/sha256.h"

#include "svc_net.h"

#ifdef ESP_PLATFORM
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
static void *ext_alloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
}
#else
static void *ext_alloc(size_t n)
{
    return malloc(n);
}
#endif

static const char *TAG = "os_fetch";

#define CHUNK     (16 * 1024)
#define TEXT_READ 2048 /* between two looks at `cancel` */
#define REDIRECTS 5

bool os_fetch_online(void)
{
    net_status_t st;
    svc_net_get(&st);
    return st.connected;
}

/* Opens the client's URL for reading, following redirects. The status, or -1. */
static int open_get(esp_http_client_handle_t c)
{
    for (int hop = 0; hop <= REDIRECTS; hop++) {
        if (esp_http_client_open(c, 0) != ESP_OK) {
            return -1;
        }
        esp_http_client_fetch_headers(c);
        const int status = esp_http_client_get_status_code(c);
#ifdef ESP_PLATFORM
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            esp_http_client_flush_response(c, NULL);
            if (esp_http_client_set_redirection(c) != ESP_OK) {
                return status;
            }
            esp_http_client_close(c);
            continue;
        }
#endif
        return status;
    }
    return -1;
}

/* Streams the open response into `f`, hashing it. */
static os_fetch_err_t copy(esp_http_client_handle_t c, FILE *f, const os_fetch_req_t *req, uint8_t *buf,
    const atomic_bool *cancel, os_fetch_progress_t progress, void *ctx)
{
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    uint32_t done = 0;
    os_fetch_err_t err = OS_FETCH_OK;
    for (;;) {
        if (cancel && atomic_load(cancel)) {
            err = OS_FETCH_E_CANCELLED;
            break;
        }
        const int got = esp_http_client_read(c, (char *)buf, CHUNK);
        if (got < 0) {
            err = OS_FETCH_E_HTTP;
            break;
        }
        if (got == 0) {
            break;
        }
        /* More than promised is not that file. */
        if ((uint64_t)done + (uint64_t)got > req->size) {
            err = OS_FETCH_E_CORRUPT;
            break;
        }
        if (fwrite(buf, 1, (size_t)got, f) != (size_t)got) {
            err = OS_FETCH_E_CARD;
            break;
        }
        mbedtls_sha256_update(&sha, buf, (size_t)got);
        done += (uint32_t)got;
        if (progress) {
            progress(done, ctx);
        }
    }
    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    if (err == OS_FETCH_OK && (done != req->size || memcmp(digest, req->sha256, sizeof digest) != 0)) {
        ESP_LOGW(TAG, "%s: %lu of %lu bytes, or the SHA-256 differs", req->path, (unsigned long)done,
            (unsigned long)req->size);
        err = OS_FETCH_E_CORRUPT;
    }
    return err;
}

static esp_http_client_handle_t client(const char *url, const char *user_agent)
{
    const esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 20000,
#ifdef ESP_PLATFORM
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .max_redirection_count = REDIRECTS,
#endif
        .user_agent = user_agent ? user_agent : "aether/1.0",
    };
    return esp_http_client_init(&cfg);
}

os_fetch_err_t os_fetch_text(
    const char *url, char *buf, size_t cap, size_t *len, int *status, const atomic_bool *cancel)
{
    *len = 0;
    if (status) {
        *status = 0;
    }
    if (cap) {
        buf[0] = '\0';
    }
    if (!os_fetch_online()) {
        return OS_FETCH_E_OFFLINE;
    }
    esp_http_client_handle_t c = client(url, NULL);
    if (!c) {
        return OS_FETCH_E_MEMORY;
    }
    os_fetch_err_t err = OS_FETCH_OK;
    const int answer = open_get(c);
    if (status && answer > 0) {
        *status = answer;
    }
    if (answer != 200) {
        ESP_LOGW(TAG, "%s: HTTP %d", url, answer);
        err = OS_FETCH_E_HTTP;
    }
    size_t n = 0;
    while (err == OS_FETCH_OK) {
        if (cancel && atomic_load(cancel)) {
            err = OS_FETCH_E_CANCELLED;
            break;
        }
        if (n + 1 >= cap) {
            err = OS_FETCH_E_TOO_BIG;
            break;
        }
        const size_t room = cap - 1 - n;
        const int got = esp_http_client_read(c, buf + n, (int)(room < TEXT_READ ? room : TEXT_READ));
        if (got < 0) {
            err = OS_FETCH_E_HTTP;
        } else if (got == 0) {
            if (!esp_http_client_is_complete_data_received(c)) {
                ESP_LOGW(TAG, "%s: cut short after %u bytes", url, (unsigned)n);
                err = OS_FETCH_E_HTTP;
            }
            break;
        } else {
            n += (size_t)got;
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (err != OS_FETCH_OK) {
        n = 0;
    }
    if (cap) {
        buf[n] = '\0';
    }
    *len = n;
    return err;
}

os_fetch_err_t os_fetch_file(
    const os_fetch_req_t *req, const atomic_bool *cancel, os_fetch_progress_t progress, void *ctx)
{
    if (!os_fetch_online()) {
        return OS_FETCH_E_OFFLINE;
    }
    char part[256];
    if (snprintf(part, sizeof part, "%s.part", req->path) >= (int)sizeof part) {
        return OS_FETCH_E_CARD;
    }
    uint8_t *buf = ext_alloc(CHUNK);
    esp_http_client_handle_t c = buf ? client(req->url, req->user_agent) : NULL;
    FILE *f = NULL;
    os_fetch_err_t err = OS_FETCH_OK;
    if (!buf || !c) {
        err = OS_FETCH_E_MEMORY;
        goto out;
    }
    f = fopen(part, "wb");
    if (!f) {
        err = OS_FETCH_E_CARD;
        goto out;
    }
    const int status = open_get(c);
    if (status != 200) {
        ESP_LOGW(TAG, "%s: HTTP %d", req->url, status);
        err = OS_FETCH_E_HTTP;
        goto out;
    }
    err = copy(c, f, req, buf, cancel, progress, ctx);
    if (fclose(f) != 0 && err == OS_FETCH_OK) {
        err = OS_FETCH_E_CARD;
    }
    f = NULL;
    if (err == OS_FETCH_OK) {
        remove(req->path);
        if (rename(part, req->path) != 0) {
            err = OS_FETCH_E_CARD;
        }
    }
out:
    if (f) {
        fclose(f);
    }
    if (err != OS_FETCH_OK) {
        remove(part);
    }
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
    free(buf);
    return err;
}
