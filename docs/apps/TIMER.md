# Timer

**Included with Aether**

**Needs:** Nothing

A countdown that keeps going, and rings, with the app closed.

![Timer in portrait](../images/apps/timer-portrait.png)
![Timer in landscape](../images/apps/timer-landscape.png)

## What it does

- Five ready-made times, or your own in hours, minutes and seconds.
- Pauses and resumes, and shows when it will end.
- At the end it takes the whole screen, rings also in Silent mode and counts
  how long it has been ringing.
- **Repeat** starts the same time again.

## Good to know

- One timer at a time.
- If an alarm goes off at the same moment, the alarm comes first.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps).

`svc_timer` owns the countdown, so rotating or closing the app does not move its
end, and `os_ring` owns the ringing screen, the sound, the vibration and the
order between timer and alarms. A timer that ends adds no notification.
`--test-clocks` and `--test-ring` cover both in the simulator.
