/* Host stand-in for ESP-IDF's logging, so flipper_core's shim compiles under
 * `cc` for the format round-trip test. Silent on purpose: a passing test should
 * say nothing. */
#pragma once
#include <stdio.h>
#define ESP_LOGE(tag, ...) ((void)0)
#define ESP_LOGW(tag, ...) ((void)0)
#define ESP_LOGI(tag, ...) ((void)0)
#define ESP_LOGD(tag, ...) ((void)0)

#define ESP_LOGV(tag, ...) ((void)0)
