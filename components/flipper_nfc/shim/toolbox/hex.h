/* <toolbox/hex.h>: only hex_char_to_uint8 is used by the NFC stack. */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline bool hex_char_to_uint8_nibble(char c, uint8_t* out) {
    if(c >= '0' && c <= '9') {
        *out = (uint8_t)(c - '0');
    } else if(c >= 'A' && c <= 'F') {
        *out = (uint8_t)(c - 'A' + 10);
    } else if(c >= 'a' && c <= 'f') {
        *out = (uint8_t)(c - 'a' + 10);
    } else {
        return false;
    }
    return true;
}

/* Combine two hex characters (high, low nibble) into a byte. */
static inline bool hex_char_to_uint8(char hi, char low, uint8_t* value) {
    uint8_t h, l;
    if(!hex_char_to_uint8_nibble(hi, &h)) return false;
    if(!hex_char_to_uint8_nibble(low, &l)) return false;
    *value = (uint8_t)((h << 4) | l);
    return true;
}

#ifdef __cplusplus
}
#endif
