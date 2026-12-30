/*
 * os_update's Internet half -- see "from the Internet" in os_update.h.
 *
 * Its own task, not os_update's worker: a check or a download never touches
 * the co-processor link or the flash, so it must not hold the worker an
 * install is waiting for. It publishes into the small state below and the
 * Updates app renders it on its timer, the same shape as the rest of
 * os_update.
 *
 * TLS against the certificate bundle, like every other download here
 * (svc_tiles, svc_adsb). GitHub answers both URLs with a redirect to its
 * asset host; esp_http_client follows those only in perform(), so the
 * streaming open() below follows them itself.
 */
#include "os_update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "mbedtls/sha256.h"

#include "board.h"
#include "os_save.h"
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

static const char *TAG = "os_update_net";

#define MANIFEST_MAX (16 * 1024)
#define CHUNK        (16 * 1024)
#define REDIRECTS    5

static volatile bool s_busy;
static volatile bool s_cancel;
/* Written by the task, copied out whole by os_update_net(). The task writes
 * `state` last, so a reader never sees a state whose fields are not there. */
static os_update_net_t s_net;

bool os_update_net_online(void)
{
    net_status_t st;
    svc_net_get(&st);
    return st.connected;
}

void os_update_net(os_update_net_t *out)
{
    *out = s_net;
}

static void fail(os_update_net_err_t err)
{
    s_net.err = err;
    s_net.state = OS_UPD_NET_FAILED;
}

/* Opens `url` for reading, following redirects. The status code, or -1. */
static int open_get(esp_http_client_handle_t c, int64_t *len)
{
    for (int hop = 0; hop <= REDIRECTS; hop++) {
        if (esp_http_client_open(c, 0) != ESP_OK) {
            return -1;
        }
        const int64_t n = esp_http_client_fetch_headers(c);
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
        if (len) {
            *len = n;
        }
        return status;
    }
    return -1;
}

static esp_http_client_handle_t client(const char *url)
{
    const esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 20000,
#ifdef ESP_PLATFORM
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .max_redirection_count = REDIRECTS,
#endif
        .user_agent = "aether-updates/1.0",
    };
    return esp_http_client_init(&cfg);
}

/* Against the running system: a newer number, or the same number around a
 * newer co-processor (a release that changed only the co-processor). A
 * development build has no number to compare and is left UNKNOWN. */
static os_update_age_t age_of(const fw_release_t *rel)
{
    os_update_running_t run;
    os_update_running(&run);
    fw_semver_t r;
    fw_semver_t m;
    if (!fw_semver_parse(rel->version, &r) || !fw_semver_parse(run.info.version, &m)) {
        return OS_UPD_AGE_UNKNOWN;
    }
    const int c = fw_semver_cmp(&r, &m);
    if (c) {
        return c > 0 ? OS_UPD_AGE_NEWER : OS_UPD_AGE_OLDER;
    }
    char carried[sizeof run.info.desc.coproc_version + 1] = {0};
    if (run.info.has_desc) {
        memcpy(carried, run.info.desc.coproc_version, sizeof run.info.desc.coproc_version);
    }
    fw_semver_t rc;
    fw_semver_t mc;
    if (fw_semver_parse(rel->coproc, &rc) && fw_semver_parse(carried, &mc)) {
        const int cc = fw_semver_cmp(&rc, &mc);
        if (cc) {
            return cc > 0 ? OS_UPD_AGE_NEWER : OS_UPD_AGE_OLDER;
        }
    }
    return OS_UPD_AGE_SAME;
}

/* --- the check ----------------------------------------------------------- */

static void check_task(void *arg)
{
    (void)arg;
    char *text = ext_alloc(MANIFEST_MAX);
    esp_http_client_handle_t c = client(OS_UPDATE_RELEASES "/latest/download/update.txt");
    size_t n = 0;
    if (!text || !c) {
        fail(OS_UPD_NET_E_HTTP);
        goto out;
    }

    const int status = open_get(c, NULL);
    if (status != 200) {
        ESP_LOGW(TAG, "manifest: HTTP %d", status);
        fail(OS_UPD_NET_E_HTTP);
        goto out;
    }
    for (;;) {
        if (n == MANIFEST_MAX) {
            fail(OS_UPD_NET_E_FORMAT);
            goto out;
        }
        const int got = esp_http_client_read(c, text + n, (int)(MANIFEST_MAX - n));
        if (got < 0) {
            fail(OS_UPD_NET_E_HTTP);
            goto out;
        }
        if (got == 0) {
            break;
        }
        n += (size_t)got;
    }

    os_update_running_t run;
    os_update_running(&run);
    const char *key = fw_release_board_key(run.info.has_desc ? run.info.desc.board : run.host.board);
    fw_release_t rel;
    const fw_release_err_t e = key ? fw_release_parse(text, n, key, &rel) : FW_RELEASE_E_MISSING;
    if (e != FW_RELEASE_OK) {
        ESP_LOGW(TAG, "manifest: %s",
            e == FW_RELEASE_E_MISSING ? "nothing for this board"
            : e == FW_RELEASE_E_NEWER ? "a newer format"
                                      : "unreadable");
        fail(e == FW_RELEASE_E_MISSING ? OS_UPD_NET_E_NONE : OS_UPD_NET_E_FORMAT);
        goto out;
    }
    s_net.rel = rel;
    s_net.age = age_of(&rel);
    ESP_LOGI(TAG, "latest: %s (%s), %s, %lu bytes", rel.version, rel.tag[0] ? rel.tag : "latest", rel.file,
        (unsigned long)rel.size);
    s_net.state = OS_UPD_NET_FOUND;

out:
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
    free(text);
    s_busy = false;
    vTaskDelete(NULL);
}

bool os_update_net_check(void)
{
    if (s_busy) {
        return false;
    }
    if (!os_update_net_online()) {
        memset(&s_net, 0, sizeof s_net);
        fail(OS_UPD_NET_E_OFFLINE);
        return true;
    }
    s_busy = true;
    s_cancel = false;
    memset(&s_net, 0, sizeof s_net);
    s_net.state = OS_UPD_NET_CHECKING;
    /* TLS needs the room: the handshake alone is several KB of stack. */
    if (xTaskCreate(check_task, "upd_check", 8192, NULL, 3, NULL) != pdPASS) {
        s_busy = false;
        fail(OS_UPD_NET_E_HTTP);
    }
    return true;
}

/* --- the download -------------------------------------------------------- */

static void download_task(void *arg)
{
    (void)arg;
    const fw_release_t rel = s_net.rel;
    char url[256];
    char path[160];
    char part[168];
    if (rel.tag[0]) {
        snprintf(url, sizeof url, OS_UPDATE_RELEASES "/download/%s/%s", rel.tag, rel.file);
    } else {
        snprintf(url, sizeof url, OS_UPDATE_RELEASES "/latest/download/%s", rel.file);
    }
    snprintf(path, sizeof path, OS_UPDATE_DIR "/%s", rel.file);
    snprintf(part, sizeof part, "%s.part", path);

    uint8_t *buf = ext_alloc(CHUNK);
    esp_http_client_handle_t c = client(url);
    FILE *f = NULL;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    if (!buf || !c) {
        fail(OS_UPD_NET_E_HTTP);
        goto out;
    }

    mkdir(OS_UPDATE_DIR, 0777);
    f = fopen(part, "wb");
    if (!f) {
        fail(OS_UPD_NET_E_CARD);
        goto out;
    }

    const int status = open_get(c, NULL);
    if (status != 200) {
        ESP_LOGW(TAG, "%s: HTTP %d", rel.file, status);
        fail(OS_UPD_NET_E_HTTP);
        goto out;
    }
    mbedtls_sha256_starts(&sha, 0);
    long done = 0;
    for (;;) {
        if (s_cancel) {
            fail(OS_UPD_NET_E_CANCELLED);
            goto out;
        }
        const int got = esp_http_client_read(c, (char *)buf, CHUNK);
        if (got < 0) {
            fail(OS_UPD_NET_E_HTTP);
            goto out;
        }
        if (got == 0) {
            break;
        }
        /* More than the manifest promised is not that file. */
        if (done + got > (long)rel.size) {
            fail(OS_UPD_NET_E_CORRUPT);
            goto out;
        }
        if (fwrite(buf, 1, (size_t)got, f) != (size_t)got) {
            fail(OS_UPD_NET_E_CARD);
            goto out;
        }
        mbedtls_sha256_update(&sha, buf, (size_t)got);
        done += got;
        s_net.bytes = done;
    }
    if (fclose(f) != 0) {
        f = NULL;
        fail(OS_UPD_NET_E_CARD);
        goto out;
    }
    f = NULL;

    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    if (done != (long)rel.size || memcmp(digest, rel.sha256, sizeof digest) != 0) {
        ESP_LOGW(
            TAG, "%s: %ld of %lu bytes, or the SHA-256 differs", rel.file, done, (unsigned long)rel.size);
        fail(OS_UPD_NET_E_CORRUPT);
        goto out;
    }
    if (!os_save_replace(part, path)) {
        fail(OS_UPD_NET_E_CARD);
        goto out;
    }
    /* From here it is a file on the card like any other. */
    os_update_file_t file;
    if (!os_update_file_at(path, &file)) {
        fail(OS_UPD_NET_E_CORRUPT);
        goto out;
    }
    ESP_LOGI(TAG, "%s: %ld bytes, checked", path, done);
    s_net.file = file;
    s_net.state = OS_UPD_NET_READY;

out:
    if (f) {
        fclose(f);
    }
    if (s_net.state != OS_UPD_NET_READY) {
        remove(part);
    }
    mbedtls_sha256_free(&sha);
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
    free(buf);
    s_busy = false;
    vTaskDelete(NULL);
}

bool os_update_net_download(void)
{
    /* After a failed download the release is still known: try it again. */
    if (s_busy || !s_net.rel.file[0] ||
        (s_net.state != OS_UPD_NET_FOUND && s_net.state != OS_UPD_NET_FAILED)) {
        return false;
    }
    if (!board_sd_mounted()) {
        fail(OS_UPD_NET_E_CARD);
        return true;
    }
    s_busy = true;
    s_cancel = false;
    s_net.bytes = 0;
    s_net.err = OS_UPD_NET_OK;
    s_net.state = OS_UPD_NET_DOWNLOADING;
    if (xTaskCreate(download_task, "upd_get", 8192, NULL, 3, NULL) != pdPASS) {
        s_busy = false;
        fail(OS_UPD_NET_E_HTTP);
    }
    return true;
}

void os_update_net_cancel(void)
{
    if (s_busy) {
        s_cancel = true;
    }
}
