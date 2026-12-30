# Stopwatch

**Included with Aether**

**Needs:** Nothing

Elapsed time, with laps.

![Stopwatch in portrait](../images/apps/stopwatch-portrait.png)
![Stopwatch in landscape](../images/apps/stopwatch-landscape.png)

## What it does

- Hundredths of a second, with the time of each lap and the total.
- Keeps the time and the laps when you close it.

## Good to know

- It pauses when you leave the app, and the screen says so.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps).

The time comes from a monotonic clock that neither the network nor GPS can move.
Rotating the screen keeps the run and its laps. `--test-clocks` in the simulator
covers it on both panels, in both orientations and six languages.
