/* <furi_hal_cortex.h>: the one piece of Cortex-M in Flipper's CC1101 driver is
 * a deadline timer, used while polling MISO for CHIP_RDYn. On the P4 that is
 * esp_timer's microsecond clock. See docs/apps/SUBGHZ.md. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t deadline_us;
} FuriHalCortexTimer;

FuriHalCortexTimer furi_hal_cortex_timer_get(uint32_t timeout_us);
bool furi_hal_cortex_timer_is_expired(FuriHalCortexTimer timer);
void furi_hal_cortex_delay_us(uint32_t microseconds);

#ifdef __cplusplus
}
#endif
