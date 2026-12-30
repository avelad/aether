# Camera

**Included with Aether**

**Needs:** microSD

Takes photos and reads QR codes.

![Camera in landscape](../images/apps/camera-landscape.png)

## What it does

- Live view, and photos saved to the microSD.
- Opens the last photo in the [Gallery](GALLERY.md).
- Reads QR codes: join a Wi-Fi network or a Meshtastic channel, open a place,
  save a contact, an event or a text.
- Never acts on a code until you tap.

## Good to know

- No video, zoom, flash or settings.
- Reading codes is off until you switch it on.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps); codes:
[C](../ROADMAP.md#c--codes-contacts-and-calendar).

The preview comes from the MIPI-CSI sensor (OV2710) and is rotated by the PPA to
the display's applied angle. The shutter writes a hardware JPEG to
`/sdcard/DCIM`. The code reader takes four frames a second on its own task, and
its switch is remembered until the next restart. The controls keep clear of the
shell's rail and of the camera hole of V1's TFT.
