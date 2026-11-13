#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

/* Declared so svc_tiles.c compiles; the queue tests never reach a transfer. */
typedef struct esp_http_client *esp_http_client_handle_t;
typedef struct {
    const char *url;
    int         timeout_ms;
    esp_err_t (*crt_bundle_attach)(void *conf);
    const char *user_agent;
    bool        keep_alive_enable;
} esp_http_client_config_t;

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg);
esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len);
int       esp_http_client_fetch_headers(esp_http_client_handle_t c);
int       esp_http_client_get_status_code(esp_http_client_handle_t c);
int       esp_http_client_read(esp_http_client_handle_t c, char *buf, int len);
esp_err_t esp_http_client_set_url(esp_http_client_handle_t c, const char *url);
bool      esp_http_client_is_complete_data_received(esp_http_client_handle_t c);
esp_err_t esp_http_client_flush_response(esp_http_client_handle_t c, int *len);
esp_err_t esp_http_client_close(esp_http_client_handle_t c);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c);
