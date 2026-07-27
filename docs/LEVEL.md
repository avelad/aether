# Level

A spirit level on the board's ICM-20948 accelerometer. Status: **built, not yet
checked on hardware.**

## Why it is possible at all

The level needs one thing the OS already has: `board_read_accel()` in
[`board.h`](../components/board/include/board.h), which returns the gravity
vector in units of g and is already used for auto-rotation. The sensor is real —
an ICM-20948 nine-axis IMU, the same part the Compass reads for its
magnetometer. No new driver, no new bus, no new pin.

That is the whole hardware story. Everything below is arithmetic.

## The two views

iOS switches between two completely different screens depending on which way the
case is facing, and it is right to: a bubble is the natural read when the device
is lying on a surface, and useless when it is held against a door frame.

| View | When | Shows | Reads |
|---|---|---|---|
| **flat** | screen up or down, `\|z\| > 0.82` | a bubble in a fixed ring | tilt from horizontal, both axes at once |
| **surface** | held upright, `\|z\| < 0.74` | a horizon line that rotates with the case | rotation about the screen normal |

The two thresholds differ on purpose. With a single boundary, a device held near
it swaps between two entirely different screens several times a second as your
hand moves; the gap makes the switch sticky.

In the surface view the line carries two readings at once, which is what the iOS
screenshots are doing:

- its **angle** is the rotation of the case — the number on screen;
- its **height** is how far the case leans toward or away from you, so the line
  slides up and down and only meets the two fixed marks when both are right.

The rotation is folded to the nearest quarter turn, so portrait and landscape
both read zero. You should be able to lay any edge of the device against a shelf.

## Green

The background turns green once the reading has **held** at zero for a full
second, and the actuator ticks at the moment it commits.

The dwell is not decoration. Gravity is noisy enough that an instantaneous test
flashes green as you sweep past level — precisely the moment the answer is
worthless. A second of stillness is the difference between "it is level" and "it
passed through level."

`0°` on screen means under half a degree, since the readout is whole degrees;
the green test uses the same threshold, so the colour never disagrees with the
number.

**Green follows the number, not the line.** In the surface view the reading can
be zero while the device leans toward you, which puts the horizon line away from
the two fixed marks — green with the line visibly off-target. That was a
deliberate choice, not an oversight: the number is what you are reading, and a
colour that contradicts it would be worse than one that ignores the lean. The
lean stays visible as the line's height, so nothing is hidden. Requiring both
before going green was considered and rejected — it would make the colour
disagree with the digits.

## Tap to zero

Tap anywhere to adopt the current attitude as zero; tap again to drop it. Stored
in NVS under the `level` namespace, one offset per view.

This is not a nicety. The IMU is soldered to a board inside a case, and a couple
of degrees of mounting offset is entirely normal. Without zeroing, the app would
read 2° on a surface a real level calls flat and would never once go green — it
would look broken, and the bug would be in the case, not the code.

## What still needs a board

**The axis signs.** There is no hardware in CI, so nothing here has felt real
gravity. Two conventions are assumed, each marked in
[`app_level.c`](../components/app_level/app_level.c) with a `SIGN CHECK`
comment:

1. the bubble rises to the **high** side, opposite to where gravity leans;
2. rolling the case clockwise moves the horizon line clockwise.

If either runs backwards on the device, flip the sign at its labelled site — not
somewhere downstream, where the next person will find two compensating errors
instead of one convention.

Also unverified: whether the ICM-20948 is mounted in the orientation its
datasheet assumes. The Compass carries the same open question about its
magnetometer axes; one session with a board settles both.

## Driving it in the simulator

The fake accelerometer used to report a constant "flat on a table", which makes
the level read a permanent 0° — correct-looking, and proof of nothing. The
arrow keys now tip an imaginary device instead:

| Key | Effect |
|---|---|
| `↑` / `↓` | stand it up / lay it down, 5° a step (0° = face up, 90° = upright) |
| `←` / `→` | roll it about the screen normal, 1° a step |
| `0` | back to flat |

Stand it upright (`↑` ×18) to reach the surface view; roll one step off zero to
watch the green drop out.

The angles are accumulated in `board_sim.c` and turned into a gravity vector
there, so the app under test sees nothing but `board_read_accel()` — the same
call it makes on the device.
