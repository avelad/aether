#pragma once
#include "esp_err.h"
typedef struct esp_http_client *esp_http_client_handle_t_fwd;
esp_err_t esp_crt_bundle_attach(void *conf);
