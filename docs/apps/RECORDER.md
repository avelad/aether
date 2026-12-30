# Recorder

**Included with Aether**

**Needs:** microSD

Records the microphone.

![Recorder in portrait](../images/apps/recorder-portrait.png)
![Recorder in landscape](../images/apps/recorder-landscape.png)

## What it does

- Records to WAV, with a live level meter.
- Plays and deletes your recordings.
- Opens with the microphone key of the keyboard accessory.

## Good to know

- No compressed formats or editing.
- It cannot record while music plays.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps).

Recordings are 16-bit mono WAV at 16 kHz in `/sdcard/recordings`. Recording and
playing share one codec. A board without a microphone says so.
