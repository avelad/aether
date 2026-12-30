# Compass

**Included with Aether**

**Needs:** Nothing

A compass that stays right when you tilt the device.

![Compass in portrait](../images/apps/compass-portrait.png)
![Compass in landscape](../images/apps/compass-landscape.png)

## What it does

- Shows the direction you are facing, however the screen is turned.
- Is calibrated once, by turning the device over in your hand: **Settings ›
  Sensors**, or the first-time setup.

## Good to know

- It points to magnetic north, not true north.
- It says "not calibrated" until you calibrate it.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps).

The heading comes from `svc_motion`, which fuses the accelerometer, gyroscope
and magnetometer at 50 Hz with LILYGO's fusion, and is then corrected for the
display's rotation. The calibration is stored in NVS. The axes on V2 and the AIR
are LILYGO's table, not measured here. A board with no magnetometer says so.
