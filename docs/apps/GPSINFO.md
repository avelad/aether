# GPS Info

**Included with Aether**

**Needs:** GPS

What the satellite receiver sees and where it says you are.

![GPS Info in portrait](../images/apps/gpsinfo-portrait.png)
![GPS Info in landscape](../images/apps/gpsinfo-landscape.png)

## What it does

- Draws the sky with every satellite, by constellation, and which ones are in
  use.
- Shows the signal of each satellite.
- Gives the position in full: coordinates, altitude, speed, course, precision
  and UTC time.
- Shares your position as a QR code any phone can open.

## Good to know

- The constellations and the update rate cannot be chosen.
- The AIR's receiver tracks GPS and QZSS only, so it lists fewer satellites.

## How it works

Status: [Phase 3](../ROADMAP.md#phase-3--gnss-and-offline-maps).

The receiver runs its own configuration: on V1 and V2 the constellation set is a
strap on the board, and the AIR's nRF9151 has its own. The QR code is a `geo:`
address.
