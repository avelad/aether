# Security policy

## Reporting a vulnerability

Report it privately through GitHub: **[Report a vulnerability](https://github.com/avelad/aether/security/advisories/new)**
(the repository's *Security* tab). Please do not open a public issue for it.

Say which board (V1, V2 or AIR) and which release or commit, what an attacker
needs (physical access, radio range, a crafted file on the card, the same
network), and how to reproduce it. A proof of concept helps more than a
severity score.

You will get an acknowledgement within a week. The fix ships in a normal
release, and the advisory is published with it, crediting you unless you ask
otherwise.

## Supported versions

Only the newest release, the one the Updates app and the web flasher install.
Older releases do not receive fixes: update instead.

## In scope

- Anything reachable over the air: the Meshtastic stack (packet parsing,
  encryption, signatures, key handling), the Bluetooth and Wi-Fi scanners,
  Remote ID, ADS-B, FLARM/ADS-L/FANET and the co-processor link.
- Files the device opens: `.nfc`, `.sub`, `.ir`, images, audio, maps, contacts.
- Updates: a way to install an image the device should refuse, or to defeat
  rollback.
- The lock screen and the PIN.
- The web flasher and the documentation site.

## Not vulnerabilities

Aether reads, emulates and transmits NFC and sub-GHz signals on purpose. That
it can, and what those features can do to other people's equipment, is the
user's responsibility under their local law, not a flaw in the firmware.
Physical access to an unlocked device, or to the flash with a USB cable, is
outside the threat model.
