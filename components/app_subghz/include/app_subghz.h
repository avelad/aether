#pragma once
/* The sub-GHz radio (CC1101). Registered like every app; hidden from Home
 * unless the keyboard accessory that carries the radio is attached. See
 * app_subghz.c, board_subghz.cpp and docs/apps/SUBGHZ.md. */
void app_subghz_register(void);
