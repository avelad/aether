/*
 * EN 13757-3's data records into f->rec[], and the meters that send them:
 * wmbusmeters' drivers say which flags and which manufacturer's codes each
 * uses (wm_drivers.inc). Private to wm_frame.c.
 */
#pragma once

#include "wm_frame.h"

#define WM_DRIVER_UNKNOWN (-1)
#define WM_DRIVER_NONE    (-2) /* a meter this app names, with no rules of its own */

/* The driver that detects the meter, or WM_DRIVER_UNKNOWN. name: its model, NULL
 * when the driver covers several; medium: WM_MEDIUM_OTHER when the type says
 * it. Either may be NULL. */
int wm_oms_driver(uint16_t m, uint8_t version, uint8_t type, const char **name, wm_medium_t *medium);

/* The records of f->data[data_at..data_at+data_len), and the status they and
 * the TPL carry. f->layout says which layout's quirks they have; driver: as
 * above. */
void wm_records_parse(wm_frame_t *f, int driver);
