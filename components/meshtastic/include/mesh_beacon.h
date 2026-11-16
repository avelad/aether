/* Outgoing MeshBeacon: current radio only, explicit channel disclosure. */
#pragma once
#include "mesh_url.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Only standard presets on exact regional slots can be advertised. An absent
 * preset means the region's default, so neither custom modems nor off-grid
 * frequency overrides can be represented faithfully. */
bool mesh_beacon_offer(const mesh_config_t *cfg, uint8_t channel, mesh_beacon_t *out);
size_t mesh_beacon_encode(const mesh_beacon_t *beacon, uint8_t *out, size_t cap);

/* SHA-256 of the exact offer (without prose), primary transport channel and
 * modem/frequency. Neither identity private keys nor prose enter the binding. */
bool mesh_beacon_binding(const mesh_config_t *cfg, uint8_t channel, uint8_t out[32]);
bool mesh_beacon_authorize(mesh_config_t *cfg);
bool mesh_beacon_authorized(const mesh_config_t *cfg);

#ifdef __cplusplus
}
#endif
