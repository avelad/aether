/*
 * Compact frames (EN 13757-7: CI 73, 79 and 7B): a meter that sends the same
 * records every time sends most frames without their headers (DIF, VIF),
 * only a signature of them -- the CRC of the headers put together -- and the
 * CRC of the full frame. The headers come from wmbusmeters' drivers
 * (wm_formats.inc) or from the meter's own full frames, remembered here.
 * Private to wm_frame.c and wm_records.c.
 */
#pragma once

#include "wm_frame.h"

/* EN 13757's CRC. */
uint16_t wm_crc16(const uint8_t *b, size_t n);

/* The longest set of headers remembered. */
#define WM_FORMAT_MAX 160

/* Remembers a full frame's headers, one after another. */
void wm_compact_learn(const uint8_t *headers, size_t n);

/* Forgets every one learned. */
void wm_compact_forget(void);

/* Puts the headers back in f->data[data_at..data_at+data_len), as the full
 * frame would have been. False, and nothing changed, when no known headers
 * have the frame's signature or the CRC says the result is not the frame. */
bool wm_compact_expand(wm_frame_t *f);
