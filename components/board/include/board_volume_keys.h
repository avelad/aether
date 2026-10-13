#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* V2/AIR only. Pulled-up, active-low GPIOs; no peripheral bus or codec access. */
bool board_volume_keys_start(void);
bool board_volume_keys_read(bool *up, bool *down);
#ifdef __cplusplus
}
#endif
