/* The ESP HTTP client's surface, implemented in sim/http_sim.c over libcurl.
 *
 * Declarations only: the implementation is real, so the online path is
 * reachable and can be looked at. */
#pragma once
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct esp_http_client *esp_http_client_handle_t;
typedef struct {
    const char *url;
    int timeout_ms;
    esp_err_t (*crt_bundle_attach)(void *);
    const char *user_agent;
    bool keep_alive_enable;
} esp_http_client_config_t;

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg);
esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len);
int       esp_http_client_fetch_headers(esp_http_client_handle_t c);
int       esp_http_client_get_status_code(esp_http_client_handle_t c);
int       esp_http_client_read(esp_http_client_handle_t c, char *buf, int len);
esp_err_t esp_http_client_close(esp_http_client_handle_t c);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c);
esp_err_t esp_http_client_set_url(esp_http_client_handle_t c, const char *url);
bool      esp_http_client_is_complete_data_received(esp_http_client_handle_t c);
esp_err_t esp_http_client_flush_response(esp_http_client_handle_t c, int *len);
