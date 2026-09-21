/* furi_crash_impl: the one thing every furi_check/furi_assert in both vendored
 * trees lands on. It was born inside flipper_nfc's SPI bridge; it belongs here,
 * where anything shimmed can reach it without pulling a chip driver in. */
#include "furi.h"

#include <stdlib.h>

#include "esp_log.h"

void furi_crash_impl(const char* message) {
    ESP_LOGE("flipper", "CRASH: %s", message ? message : "(null)");
    abort();
}
