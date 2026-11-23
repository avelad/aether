#pragma once
#include <nfc/protocols/mf_classic/mf_classic_poller_defs.h>
#include <stdint.h>
extern const NfcPollerBase flipper_mfc_recovery_poller;
bool flipper_mfc_recovery_begin(char *path, size_t capacity, const volatile bool *stop);
bool flipper_mfc_recovery_end(void);
unsigned flipper_mfc_recovery_nonces(void);
uint32_t flipper_mfc_prng_successor(uint32_t value, uint32_t steps);
