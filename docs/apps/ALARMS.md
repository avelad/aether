# Alarms

**Included with Aether**

**Needs:** Nothing

Alarms that ring with the app closed, the screen off or the device locked.

![Alarms in portrait](../images/apps/alarms-portrait.png)
![Alarms in landscape](../images/apps/alarms-landscape.png)

## What it does

- Up to 24, each with a name, its days and vibration.
- Snoozes for nine minutes, or stops.
- Shows when the next one will ring.

## Good to know

- The device must be **powered on**. The screen says so.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps).

Alarms are kept in `/store`, so they survive a missing card. The clock chip's
own alarm is armed as well, against changes of time. `os_ring` draws the
ringing screen it shares with the [Timer](TIMER.md); an alarm goes before a
ringing timer, and neither adds a notification. `--test-clocks` and
`--test-ring` cover them in the simulator.
