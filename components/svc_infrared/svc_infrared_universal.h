/* svc_infrared's universal-library downloader, private to the component. */
#pragma once
#include "svc_infrared.h"

#define IR_UNIVERSAL_DIR "/sdcard/infrared/universals"

/* Creates the downloader's lock; svc_ir_start() calls it before any task runs. */
bool ir_universals_init(void);
/* Looks on the card for every library; call from any task. */
void ir_universals_scan(void);
/* Copies the downloader's state into `out`. */
void ir_universals_get(ir_universals_t *out);
