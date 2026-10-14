#pragma once

#include "board.h"

/* V2/AIR: first boot read starts the worker; subsequent reads copy its cache. */
bool board_axp517_battery_read(board_battery_t *out);

/* Join the worker before shutting down the PMU; prevents later read/re-init. */
bool board_axp517_battery_stop(void);
