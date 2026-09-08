/* See coproc_sync.c: pushes the co-processor image this application carries
 * whenever the far chip is running a different one. Starts a worker and
 * returns; on the ordinary boot, where the two agree, it costs one request. */
#pragma once

void coproc_sync_start(void);
