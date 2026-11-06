#pragma once
#include <stdbool.h>
#include <stdint.h>

bool flipper_nfc_infinity_key(const uint8_t uid[7],uint8_t key[6]);
void flipper_nfc_microel_key(const uint8_t uid[4],bool key_b,uint8_t key[6]);
/* Bounded, sector-specific candidates from public card layouts. */
bool flipper_nfc_profile_candidate(const uint8_t *uid,unsigned uid_size,unsigned blocks,
                                  unsigned sector,unsigned index,uint8_t key[6]);
