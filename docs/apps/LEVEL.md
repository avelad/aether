# Level

**Included with Aether**

**Needs:** Nothing

A spirit level. Lay the device flat and it shows a bubble; hold it upright
against a surface and it shows a horizon.

![Level in portrait](../images/apps/level-portrait.png)
![Level in landscape](../images/apps/level-landscape.png)

## What it does

- Changes between bubble and horizon by itself.
- Takes any surface as level: tap to set zero, tap again to go back.

## Good to know

- It does not measure the angle between two surfaces or keep a record.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps).

The fused gravity of `svc_motion` is projected onto the screen with the applied
display rotation. The colour follows the number on screen, not the line's
position: leaning the case moves the line away from its marks while the
rotation is still zero, and the line's height already shows the lean.
