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

/* Tip the imaginary device. pitch: 0 = face up, 90 = upright. roll: rotation
 * about the screen normal. Both in degrees, accumulated and clamped. */
void board_sim_tilt_nudge(float d_pitch, float d_roll);

/* Put it back flat on the table. */
void board_sim_tilt_reset(void);
