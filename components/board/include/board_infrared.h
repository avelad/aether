#pragma once
#include "infrared_engine.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Single owner: the infrared service worker, never the LVGL task. */
bool board_ir_init(void);
void board_ir_deinit(void);
bool board_ir_receive_start(void);
void board_ir_receive_stop(void);
/* 1: frame, 0: waiting, -1: hardware/overflow failure. */
int board_ir_receive_poll(ir_signal_t *signal);
bool board_ir_transmit(const ir_signal_t *signal, bool (*cancelled)(void *), void *context);
#ifdef __cplusplus
}
#endif
