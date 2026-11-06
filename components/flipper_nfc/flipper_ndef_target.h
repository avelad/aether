#pragma once
#include "flipper_nfc_isodep.h"

typedef struct {
    flipper_isodep_target_t link;
    const uint8_t *message;
    size_t size;
    uint16_t selected_file;
    bool selected_app;
} FlipperNdefTarget;

void flipper_ndef_target_reset(FlipperNdefTarget *target);
size_t flipper_ndef_target_frame(FlipperNdefTarget *target,const uint8_t *rx,size_t length,
                                uint8_t response[64]);
