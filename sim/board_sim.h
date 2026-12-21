/* Simulator-only board controls.
 *
 * These are NOT part of board.h: no such knob exists on the real device, where
 * the accelerometer reports whatever gravity is doing. They exist so the host
 * build can drive the fake sensor from the keyboard — a level that always reads
 * zero looks correct without proving anything.
 *
 * Declared in a header rather than extern'd at each call site so the signature
 * has exactly one definition to drift from.
 */
#pragma once

#include "board.h"

bool board_sim_front_led_on(void);

/* Which of the two shipping panels this run pretends to be.
 *
 * They are not the same size — RM69A10 AMOLED 568x1232, HI8561 TFT 540x1168
 * (ARCHITECTURE §2.2) — and a simulator pinned to one of them cannot see a
 * layout that only adds up on the other. Chosen by AETHER_PANEL or --panel,
 * read once; resolved here rather than at each call site so board_sim.c and
 * os_ui_sim.c cannot disagree about how big the screen is.
 *
 * Valid before board_init(): it reads the environment, not the board. */
board_panel_t sim_panel(void);

/* Its resolution, in portrait. */
void sim_panel_size(int *w, int *h);

/* Tip the imaginary device. pitch: 0 = face up, 90 = upright. roll: rotation
 * about the screen normal. Both in degrees, accumulated and clamped. */
void board_sim_tilt_nudge(float d_pitch, float d_roll);

/* Put it back flat on the table. */
void board_sim_tilt_reset(void);

/* Replay valid/invalid NMEA to exercise GNSS acquisition UI on the host. */
void board_sim_gnss_fix(bool valid);
void board_sim_rtc_valid(bool valid);
unsigned board_sim_rtc_writes(void);
void board_sim_gnss_position(int32_t lat, int32_t lon); /* 1e-7 degrees */

/* True when f is one of the wM-Bus frames radio_sim.c puts on the air, from
 * its C field, whole and unchanged. */
bool board_sim_wmbus_ours(const uint8_t *f, size_t n);
