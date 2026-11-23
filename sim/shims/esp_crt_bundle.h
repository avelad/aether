#pragma once
#include "esp_err.h"
/* No TLS bundle on the host; the tile downloader never runs here because
 * svc_net reports no network. */
static inline esp_err_t esp_crt_bundle_attach(void *conf)
{
    (void)conf;
    return ESP_OK;
}
