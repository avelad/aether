#pragma once
#include "board.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set before starting a Flipper poller and clear after it has stopped.
 * A NULL target leaves upstream anticollision in charge. */
void flipper_nfc_select_target(const board_nfc_tag_t *target);

#ifdef __cplusplus
}
#endif
