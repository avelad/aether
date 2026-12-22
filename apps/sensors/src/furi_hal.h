/* The two clock and locale calls the vendored decoders make (sn_furi.c). */
#pragma once

#include <stdint.h>

typedef enum {
    FuriHalRtcLocaleUnitsMetric,
    FuriHalRtcLocaleUnitsImperial,
} FuriHalRtcLocaleUnits;

uint32_t furi_hal_rtc_get_timestamp(void);
FuriHalRtcLocaleUnits furi_hal_rtc_get_locale_units(void);
