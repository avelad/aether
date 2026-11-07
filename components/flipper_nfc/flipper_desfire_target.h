#pragma once
#include "flipper_desfire.h"
#include <stdint.h>
#include <stddef.h>

typedef struct FlipperDesfireTarget FlipperDesfireTarget;
FlipperDesfireTarget *flipper_desfire_target_alloc(const uint8_t *document,size_t length,
                                                  const uint8_t *uid,size_t uid_len);
bool flipper_desfire_target_set_keys(FlipperDesfireTarget *target,const nfc_desfire_key_t *keys,
                                     size_t count,flipper_desfire_random_t random,void *context);
void flipper_desfire_target_free(FlipperDesfireTarget *target);
void flipper_desfire_target_reset(FlipperDesfireTarget *target);
/* CRC-free ISO14443-A frames, including RATS and ISO-DEP blocks. */
size_t flipper_desfire_target_frame(FlipperDesfireTarget *target,const uint8_t *rx,size_t length,
                                  uint8_t response[64]);
