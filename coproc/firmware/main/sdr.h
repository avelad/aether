/* Baseband capture: RID_LINK_MODE_SDR (ESPECTRO §10, COPROCESSOR §14). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rid_link.h"

/* True on a chip whose capture this firmware knows how to drive. */
bool sdr_supported(void);

/* Stand the scanner and the station down and bring up the receive chain the
 * capture needs. Idempotent; false when the Wi-Fi driver would not start.
 * `long_mode` (RID_LINK_SDR_MODE_LONG) takes bursts up to
 * RID_LINK_SDR_SAMPLES_LONG while the long reservation has not been given
 * back. */
bool sdr_start(bool long_mode);
void sdr_stop(void);
/* Give the long reservation's 48 KiB to the heap, once and for good: every
 * MODE_SET but the long mode's calls it before it starts anything. */
void sdr_give_back(void);
bool sdr_running(void);

/* Tune (unless the last burst had the same centre, rate, filter and gain),
 * capture -- at req->at with RID_LINK_SDR_AT -- and describe the burst.
 * Answers a rid_link status code. */
uint8_t sdr_capture(const rid_link_sdr_req_t *req, rid_link_sdr_cap_t *out);

/* Pack samples [offset, offset + count) of the last capture into `out`;
 * returns the bytes written, 0 when the range is not in it. */
size_t sdr_read(uint16_t offset, uint16_t count, uint8_t *out, size_t cap);
