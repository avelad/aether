/*
 * mesh_phy_fake — the radio, for everywhere that has none.
 *
 * The seam exists so the stack can be exercised without hardware, and this is
 * the half that makes that true. It was described in the Phase 6 analysis from
 * the beginning and never written, so "M1 is host-tested" was true of the
 * pieces and not of the path through them.
 *
 * Host tests and the simulator link this instead of mesh_phy_board.
 */
#pragma once

#include "mesh_phy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Deliver a packet as though the radio had received it. */
void mesh_phy_fake_receive(const uint8_t *buf, size_t len, int rssi, float snr);

/* What has been transmitted, oldest first. Returns NULL past the end. */
const uint8_t *mesh_phy_fake_sent(int index, size_t *len_out);
int            mesh_phy_fake_sent_count(void);
void           mesh_phy_fake_reset(void);

/* The configuration the stack last asked for, so a test can assert that a
 * preset change actually reached the radio rather than stopping at Settings. */
const mesh_radio_cfg_t *mesh_phy_fake_cfg(void);

/* Controlled channel conditions for scheduler/service tests. */
void mesh_phy_fake_cad(mesh_cad_result_t result);
void mesh_phy_fake_advance(uint32_t ms);
/* Fail the next configure calls, including a home-radio restore. */
void mesh_phy_fake_fail_configure(unsigned count);

#ifdef __cplusplus
}
#endif
