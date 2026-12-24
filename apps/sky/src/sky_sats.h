/* The satellites' screens: what sky.c calls. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#pragma GCC visibility push(hidden)

/* What is kept of them in the settings: one byte, 0 to begin with. */
void sats_options_set(uint8_t b);
uint8_t sats_options(void);

void sats_open(void);  /* the app opens */
void sats_close(void); /* and closes */
void sats_forget_widgets(void); /* the screen is about to be cleaned */
void sats_tick(void);  /* every second */

void sats_tab(lv_obj_t *page); /* under the tabs */
void sats_pass(lv_obj_t *page);
void sats_one(lv_obj_t *page);
void sats_show(lv_obj_t *page);
void sats_settings(lv_obj_t *parent); /* their card */

void sats_act(int v); /* A_SAT */
bool sats_back(void); /* true when it took it */

#pragma GCC visibility pop
