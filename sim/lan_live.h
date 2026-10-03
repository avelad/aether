#pragma once
#include "svc_netscan.h"
bool sim_lan_start(netscan_job_t job);
void sim_lan_cancel(netscan_job_t job);
void sim_lan_snapshot(netscan_job_t job, netscan_snapshot_t *out);
uint32_t sim_lan_busy_mask(void);
