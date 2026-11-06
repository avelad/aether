#pragma once
#include "flipper_nfc_type4.h"

extern const uint8_t flipper_bac_aid[7];
/* Read the LDS directory EF.COM over ICAO BAC secure messaging. */
bool flipper_bac_directory(const flipper_type4_io_t *io,uint8_t *data,size_t capacity,size_t *size);
