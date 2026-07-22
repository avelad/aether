/* The tile fetcher compiles but never runs: svc_net_available() is false in the
 * simulator, so svc_tiles_online() short-circuits before any of this is used.
 * Present so Maps builds and its offline path can be exercised. */
#pragma once
#include <stddef.h>
#include "esp_err.h"

typedef struct esp_http_client *esp_http_client_handle_t;
typedef struct {
    const char *url;
    int timeout_ms;
    esp_err_t (*crt_bundle_attach)(void *);
    const char *user_agent;
} esp_http_client_config_t;

static inline esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c)
{ (void)c; return NULL; }
static inline esp_err_t esp_http_client_open(esp_http_client_handle_t c, int len)
{ (void)c; (void)len; return ESP_FAIL; }
static inline int esp_http_client_fetch_headers(esp_http_client_handle_t c) { (void)c; return 0; }
static inline int esp_http_client_get_status_code(esp_http_client_handle_t c) { (void)c; return 0; }
static inline int esp_http_client_read(esp_http_client_handle_t c, char *b, int l)
{ (void)c; (void)b; (void)l; return -1; }
static inline esp_err_t esp_http_client_close(esp_http_client_handle_t c) { (void)c; return ESP_OK; }
static inline esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c) { (void)c; return ESP_OK; }
