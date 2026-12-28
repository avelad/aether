/* os_tls.h, over mbedTLS and the app's sockets (appload_net.h).
 *
 * mbedTLS reads and writes the socket without waiting, and what waits is
 * appload_net_wait(), so a closing app gets its task out of a handshake as it
 * does out of recv(). A connection has a lock because an mbedTLS session is
 * not two tasks' at once; it is let go while waiting, so one task can write
 * while another waits to read. */
#include "os_tls.h"

#include <errno.h>
#include <sys/poll.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#ifdef ESP_PLATFORM
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#endif

#include "appload_net.h"
#include "appload_private.h"

static const char *TAG = "os_tls";

#define CONNS      8
#define TIMEOUT_MS 15000

struct os_tls {
    int fd;
    SemaphoreHandle_t lock;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca;
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    const char *alpn[8]; /* mbedTLS keeps the list, and the names in it */
    char *alpn_text;
};

static os_tls_t *s_conns[CONNS]; /* under s_list */
static SemaphoreHandle_t s_list;

/* --- one connection ------------------------------------------------------------ */

static int rng(void *ctx, unsigned char *out, size_t n)
{
    (void)ctx;
    esp_fill_random(out, n);
    return 0;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t n)
{
    const os_tls_t *c = ctx;
    if (appload_net_closing()) {
        errno = ECONNABORTED;
        return MBEDTLS_ERR_SSL_CONN_EOF;
    }
    const ssize_t r = NET(send)(c->fd, buf, n, NET_QUIET);
    if (r < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_CONN_EOF;
    }
    return (int)r;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t n)
{
    const os_tls_t *c = ctx;
    if (appload_net_closing()) {
        errno = ECONNABORTED;
        return MBEDTLS_ERR_SSL_CONN_EOF;
    }
    const ssize_t r = NET(recv)(c->fd, buf, n, 0);
    if (r < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_CONN_EOF;
    }
    return (int)r;
}

static void conn_free(os_tls_t *c)
{
    mbedtls_ssl_free(&c->ssl);
    mbedtls_ssl_config_free(&c->conf);
    mbedtls_x509_crt_free(&c->ca);
    mbedtls_x509_crt_free(&c->cert);
    mbedtls_pk_free(&c->key);
    if (c->lock) {
        vSemaphoreDelete(c->lock);
    }
    free(c->alpn_text);
    free(c);
}

static os_tls_t *conn_new(int fd)
{
#ifdef ESP_PLATFORM
    os_tls_t *c = heap_caps_calloc(1, sizeof *c, MALLOC_CAP_SPIRAM);
#else
    os_tls_t *c = calloc(1, sizeof *c);
#endif
    if (!c) {
        return NULL;
    }
    c->fd = fd;
    mbedtls_ssl_init(&c->ssl);
    mbedtls_ssl_config_init(&c->conf);
    mbedtls_x509_crt_init(&c->ca);
    mbedtls_x509_crt_init(&c->cert);
    mbedtls_pk_init(&c->key);
    c->lock = xSemaphoreCreateMutex();
    if (!c->lock) {
        conn_free(c);
        return NULL;
    }
    return c;
}

/* The authorities a public server's certificate comes from. */
static bool public_authorities(os_tls_t *c)
{
#ifdef ESP_PLATFORM
    return esp_crt_bundle_attach(&c->conf) == ESP_OK;
#else
    static const char *const PATHS[] = {"/etc/ssl/cert.pem", "/etc/ssl/certs/ca-certificates.crt"};
    for (size_t i = 0; i < sizeof PATHS / sizeof PATHS[0]; i++) {
        if (mbedtls_x509_crt_parse_file(&c->ca, PATHS[i]) >= 0) {
            mbedtls_ssl_conf_ca_chain(&c->conf, &c->ca, NULL);
            return true;
        }
    }
    return false;
#endif
}

static bool own_certificate(os_tls_t *c, const os_tls_cfg_t *cfg)
{
    if (!cfg->cert_pem && !cfg->key_pem) {
        return true;
    }
    return cfg->cert_pem && cfg->key_pem &&
           mbedtls_x509_crt_parse(&c->cert, (const uint8_t *)cfg->cert_pem, strlen(cfg->cert_pem) + 1) == 0 &&
           mbedtls_pk_parse_key(&c->key, (const uint8_t *)cfg->key_pem, strlen(cfg->key_pem) + 1, NULL, 0, rng,
               NULL) == 0 &&
           mbedtls_ssl_conf_own_cert(&c->conf, &c->cert, &c->key) == 0;
}

static bool offer_alpn(os_tls_t *c, const char *const *alpn)
{
    size_t total = 0;
    size_t n = 0;
    while (alpn && alpn[n]) {
        total += strlen(alpn[n++]) + 1;
    }
    if (!n) {
        return true;
    }
    if (n >= sizeof c->alpn / sizeof c->alpn[0]) {
        return false;
    }
    char *p = c->alpn_text = malloc(total);
    if (!p) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const size_t len = strlen(alpn[i]) + 1;
        memcpy(p, alpn[i], len);
        c->alpn[i] = p;
        p += len;
    }
    return mbedtls_ssl_conf_alpn_protocols(&c->conf, c->alpn) == 0;
}

static bool peer_sha256(const os_tls_t *c, uint8_t out[32])
{
    const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&c->ssl);
    return peer && mbedtls_sha256(peer->raw.p, peer->raw.len, out, 0) == 0;
}

/* `unchecked` leaves the certificate for the caller to judge. */
static os_tls_err_t set_up(os_tls_t *c, const char *host, const os_tls_cfg_t *cfg, bool unchecked)
{
    if (mbedtls_ssl_config_defaults(
            &c->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        return OS_TLS_E_MEMORY;
    }
    /* What the board's mbedTLS is built with; the host's would offer 1.3. */
    mbedtls_ssl_conf_max_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_min_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_rng(&c->conf, rng, NULL);
    if (unchecked) {
        mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_NONE);
    } else {
        mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        if (!cfg->ca_pem) {
            if (!public_authorities(c)) {
                return OS_TLS_E_MEMORY;
            }
        } else if (mbedtls_x509_crt_parse(&c->ca, (const uint8_t *)cfg->ca_pem, strlen(cfg->ca_pem) + 1) != 0) {
            return OS_TLS_E_ARG;
        } else {
            mbedtls_ssl_conf_ca_chain(&c->conf, &c->ca, NULL);
        }
    }
    if (!own_certificate(c, cfg) || !offer_alpn(c, cfg->alpn)) {
        return OS_TLS_E_ARG;
    }
    if (mbedtls_ssl_setup(&c->ssl, &c->conf) != 0) {
        return OS_TLS_E_MEMORY;
    }
    if (mbedtls_ssl_set_hostname(&c->ssl, cfg->server_name ? cfg->server_name : host) != 0) {
        return OS_TLS_E_ARG;
    }
    mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);
    return OS_TLS_OK;
}

static os_tls_err_t shake_hands(os_tls_t *c, uint32_t until)
{
    for (;;) {
        const int r = mbedtls_ssl_handshake(&c->ssl);
        if (r == 0) {
            return OS_TLS_OK;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (appload_net_wait(c->fd, r == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT, until) == 0) {
                continue;
            }
            return OS_TLS_E_HANDSHAKE;
        }
        ESP_LOGW(TAG, "handshake: -0x%04x, certificate flags 0x%lx", (unsigned)-r,
            (unsigned long)mbedtls_ssl_get_verify_result(&c->ssl));
        if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            return OS_TLS_E_CERT;
        }
        return r == MBEDTLS_ERR_SSL_ALLOC_FAILED || r == MBEDTLS_ERR_X509_ALLOC_FAILED ? OS_TLS_E_MEMORY
                                                                                       : OS_TLS_E_HANDSHAKE;
    }
}

/* --- the list, so that closing the app frees them all ----------------------------- */

static bool list_put(os_tls_t *c)
{
    bool ok = false;
    xSemaphoreTake(s_list, portMAX_DELAY);
    for (int i = 0; !ok && i < CONNS; i++) {
        if (!s_conns[i]) {
            s_conns[i] = c;
            ok = true;
        }
    }
    xSemaphoreGive(s_list);
    return ok;
}

static bool list_take(const os_tls_t *c)
{
    bool ok = false;
    xSemaphoreTake(s_list, portMAX_DELAY);
    for (int i = 0; c && !ok && i < CONNS; i++) {
        if (s_conns[i] == c) {
            s_conns[i] = NULL;
            ok = true;
        }
    }
    xSemaphoreGive(s_list);
    return ok;
}

void appload_tls_begin(void)
{
    if (!s_list) {
        s_list = xSemaphoreCreateMutex();
    }
}

unsigned appload_tls_end(bool all_out)
{
    unsigned left = 0;
    for (int i = 0; i < CONNS; i++) {
        os_tls_t *c = s_conns[i];
        s_conns[i] = NULL;
        if (c) {
            left++;
            if (all_out) { /* otherwise a suspended task may be inside this one */
                conn_free(c);
            }
        }
    }
    if (!all_out) {
        s_list = NULL;
    }
    return left;
}

/* --- the API ------------------------------------------------------------------- */

/* Inside enter(). Takes `fd`, whatever happens. */
static os_tls_err_t start(int fd, const char *host, const os_tls_cfg_t *given, uint32_t until, uint8_t *fingerprint,
    os_tls_t **out)
{
    os_tls_cfg_t cfg = {0};
    if (given) {
        memcpy(&cfg, given, given->size < sizeof cfg ? given->size : sizeof cfg);
    }
    if (!appload_net_hold(fd)) {
        return OS_TLS_E_ARG;
    }
    os_tls_t *c = conn_new(fd);
    os_tls_err_t err = c && s_list ? OS_TLS_OK : OS_TLS_E_MEMORY;
    /* In the list from here: a task that is stopped leaves it to be freed. */
    if (err == OS_TLS_OK && !list_put(c)) {
        ESP_LOGW(TAG, "more than %d connections: refused", CONNS);
        err = OS_TLS_E_MEMORY;
        conn_free(c);
        c = NULL;
    }
    if (err == OS_TLS_OK) {
        err = set_up(c, host, &cfg, cfg.pin || fingerprint);
    }
    if (err == OS_TLS_OK) {
        err = shake_hands(c, until);
    }
    uint8_t seen[32];
    if (err == OS_TLS_OK && (cfg.pin || fingerprint)) {
        if (!peer_sha256(c, seen)) {
            err = OS_TLS_E_CERT;
        } else if (fingerprint) {
            memcpy(fingerprint, seen, sizeof seen);
        } else if (memcmp(seen, cfg.pin, sizeof seen) != 0) {
            ESP_LOGW(TAG, "%s: not the pinned certificate", host);
            err = OS_TLS_E_CERT;
        }
    }
    appload_net_drop(fd);
    if (err != OS_TLS_OK || fingerprint) {
        if (c && list_take(c)) {
            conn_free(c);
        }
        appload_net_close(fd);
        return err;
    }
    *out = c;
    return OS_TLS_OK;
}

static uint32_t until(int timeout_ms)
{
    const uint32_t t = appload_net_now() + (uint32_t)(timeout_ms > 0 ? timeout_ms : TIMEOUT_MS);
    return t ? t : 1;
}

static int timeout_in(const os_tls_cfg_t *cfg)
{
    return cfg && cfg->timeout_ms > 0 ? cfg->timeout_ms : TIMEOUT_MS;
}

static os_tls_err_t open_to(
    const char *host, uint16_t port, const os_tls_cfg_t *cfg, int timeout_ms, uint8_t *fingerprint, os_tls_t **out)
{
    if (appload_net_on_ui()) {
        ESP_LOGW(TAG, "refused on the LVGL task: a handshake would stop the screen");
        return OS_TLS_E_TASK;
    }
    if (!appload_net_enter()) {
        return OS_TLS_E_CONNECT;
    }
    const uint32_t end = until(timeout_ms);
    const int fd = appload_net_connect_to(host, port, timeout_ms);
    const os_tls_err_t err = fd < 0 ? OS_TLS_E_CONNECT : start(fd, host, cfg, end, fingerprint, out);
    appload_net_leave();
    return err;
}

os_tls_err_t os_tls_open(const char *host, uint16_t port, const os_tls_cfg_t *cfg, os_tls_t **out)
{
    if (!host || !*host || !port || !out || (cfg && cfg->size < sizeof cfg->size)) {
        return OS_TLS_E_ARG;
    }
    *out = NULL;
    return open_to(host, port, cfg, timeout_in(cfg), NULL, out);
}

os_tls_err_t os_tls_fingerprint(const char *host, uint16_t port, int timeout_ms, uint8_t out[32])
{
    if (!host || !*host || !port || !out) {
        return OS_TLS_E_ARG;
    }
    return open_to(host, port, NULL, timeout_ms > 0 ? timeout_ms : TIMEOUT_MS, out, NULL);
}

os_tls_err_t os_tls_start(int fd, const char *host, const os_tls_cfg_t *cfg, os_tls_t **out)
{
    if (!host || !*host || !out || (cfg && cfg->size < sizeof cfg->size)) {
        return OS_TLS_E_ARG;
    }
    *out = NULL;
    if (appload_net_on_ui()) {
        return OS_TLS_E_TASK;
    }
    if (!appload_net_enter()) {
        return OS_TLS_E_CONNECT;
    }
    const os_tls_err_t err = start(fd, host, cfg, until(timeout_in(cfg)), NULL, out);
    appload_net_leave();
    return err;
}

/* What ended a read or a write that mbedTLS says is over. */
static int ended(int r)
{
    if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == 0) {
        return 0;
    }
    if (appload_net_closing()) {
        errno = ECONNABORTED;
    } else if (r != MBEDTLS_ERR_SSL_CONN_EOF) {
        errno = EPROTO;
    } else if (!errno || errno == EAGAIN || errno == EWOULDBLOCK) {
        errno = ECONNRESET;
    }
    return -1;
}

/* One read or one write, waiting as the socket is told to. */
static int transfer(os_tls_t *c, uint8_t *in, const uint8_t *out, size_t n)
{
    if (!c || (!in && !out)) {
        errno = EINVAL;
        return -1;
    }
    if (!n) {
        return 0;
    }
    if (!appload_net_enter()) {
        return -1;
    }
    if (!appload_net_hold(c->fd)) {
        appload_net_leave();
        return -1;
    }
    const uint32_t limit = appload_net_limit(c->fd, in != NULL);
    int got = -1;
    for (;;) {
        xSemaphoreTake(c->lock, portMAX_DELAY);
        errno = 0;
        const int r = in ? mbedtls_ssl_read(&c->ssl, in, n) : mbedtls_ssl_write(&c->ssl, out, n);
        const int e = errno;
        xSemaphoreGive(c->lock);
        errno = e;
        if (r > 0) {
            got = r;
            break;
        }
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
            got = ended(r);
            break;
        }
        if (!appload_net_waits(c->fd)) {
            errno = EWOULDBLOCK;
            break;
        }
        if (appload_net_wait(c->fd, r == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT, limit) != 0) {
            break;
        }
    }
    appload_net_drop(c->fd);
    appload_net_leave();
    return got;
}

int os_tls_read(os_tls_t *c, void *buf, size_t n)
{
    return transfer(c, buf, NULL, n);
}

int os_tls_write(os_tls_t *c, const void *buf, size_t n)
{
    size_t done = 0;
    while (done < n) {
        const int r = transfer(c, NULL, (const uint8_t *)buf + done, n - done);
        if (r <= 0) {
            return done ? (int)done : r;
        }
        done += (size_t)r;
    }
    return (int)done;
}

int os_tls_fd(const os_tls_t *c)
{
    return c ? c->fd : -1;
}

size_t os_tls_pending(os_tls_t *c)
{
    if (!c || !appload_net_enter()) {
        return 0;
    }
    xSemaphoreTake(c->lock, portMAX_DELAY);
    const size_t n = mbedtls_ssl_get_bytes_avail(&c->ssl);
    xSemaphoreGive(c->lock);
    appload_net_leave();
    return n;
}

const char *os_tls_alpn(os_tls_t *c)
{
    return c ? mbedtls_ssl_get_alpn_protocol(&c->ssl) : NULL;
}

void os_tls_close(os_tls_t *c)
{
    if (!c || !appload_net_enter()) {
        return; /* closing: the loader frees it */
    }
    if (list_take(c)) {
        const int fd = c->fd;
        mbedtls_ssl_close_notify(&c->ssl); /* one try: the goodbye is a courtesy */
        conn_free(c);
        appload_net_close(fd);
    }
    appload_net_leave();
}
