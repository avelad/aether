#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef bool (*flipper_nested_checkpoint_t)(void *context, unsigned percent);
typedef enum {
    FLIPPER_NESTED_FOUND,
    FLIPPER_NESTED_NOT_FOUND,
    FLIPPER_NESTED_CANCELLED,
    FLIPPER_NESTED_NO_MEMORY,
    FLIPPER_NESTED_LIMIT
} flipper_nested_result_t;
/* Two independently captured plaintext/encrypted nonce pairs. Single-owner,
 * bounded-memory search; callers must authenticate a candidate on the card. */
flipper_nested_result_t flipper_nested_solve(uint32_t cuid, uint32_t nt0, uint32_t ks0, uint32_t nt1,
    uint32_t ks1, uint8_t key[6], const volatile bool *stop, flipper_nested_checkpoint_t checkpoint,
    void *context);
