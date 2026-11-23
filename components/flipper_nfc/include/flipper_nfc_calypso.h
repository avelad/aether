/* Shared capture format and public Environment fingerprints for Calypso. */
#pragma once

#include <stdint.h>

enum {
    FLIPPER_CALYPSO_ENV = 0x2001,
    FLIPPER_CALYPSO_EVENTS = 0x2010,
    FLIPPER_CALYPSO_CONTRACTS = 0x2020,
    FLIPPER_CALYPSO_BALANCE = 0x202a,
    FLIPPER_CALYPSO_COUNTERS = 0x2069,
    FLIPPER_CALYPSO_RECORD_BYTES = 29,
    FLIPPER_CALYPSO_RECORD_STRIDE = 3 + FLIPPER_CALYPSO_RECORD_BYTES,
    FLIPPER_CALYPSO_MAX_RECORDS = 8,
};

typedef enum {
    FLIPPER_CALYPSO_UNKNOWN,
    FLIPPER_CALYPSO_NAVIGO,
    FLIPPER_CALYPSO_OPUS,
    FLIPPER_CALYPSO_RAV_KAV,
} flipper_calypso_profile_t;

static inline flipper_calypso_profile_t flipper_calypso_profile(const uint8_t *env)
{
    uint32_t network =
        ((uint32_t)(env[1] & 7) << 21) | ((uint32_t)env[2] << 13) | ((uint32_t)env[3] << 5) | (env[4] >> 3);
    if (env[1] & 8) {
        if (network == 0x250901) {
            return FLIPPER_CALYPSO_NAVIGO;
        }
        if (network == 0x124001) {
            return FLIPPER_CALYPSO_OPUS;
        }
    }
    unsigned country = ((unsigned)(env[0] & 31) << 7) | (env[1] >> 1);
    unsigned issued = ((unsigned)(env[6] & 0x7f) << 7) | (env[7] >> 1);
    unsigned expiry = ((unsigned)(env[7] & 1) << 13) | ((unsigned)env[8] << 5) | (env[9] >> 3);
    if (country == 0x376 && issued && expiry >= issued && expiry != 0x3fff) {
        return FLIPPER_CALYPSO_RAV_KAV;
    }
    return FLIPPER_CALYPSO_UNKNOWN;
}
