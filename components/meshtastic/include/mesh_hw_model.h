#pragma once

#include <stdint.h>

/* Official Meshtastic HardwareModel enum name, or NULL for an unknown ID. */
const char *mesh_hw_model_name(uint32_t id);
