# Notes

**Included with Aether**

**Needs:** microSD

Plain text notes, kept as `.txt` files on the microSD so any computer can read
them.

![Notes in portrait](../images/apps/notes-portrait.png)
![Notes in landscape](../images/apps/notes-landscape.png)

## What it does

- Lists the notes with their first line and when you wrote them, and searches
  them.
- Copies, cuts, pastes and undoes.
- Shares a note as a QR code, and saves the text of a code you scan.
- Never loses text: a power cut leaves the previous version or the new one.

## Good to know

- No formatting, lists, folders or sync.
- A note over 16,384 characters, or a file that is not all text, opens
  read-only.
- A note too long for a readable QR code says so.

## How it works

Status: [Phase 2](../ROADMAP.md#phase-2--core-apps).

Each note is one file in `/sdcard/notes`. It is written only when it changed,
whole, through `os_save.h`. When the card refuses, the app says so and asks
before leaving. A note that is too long, not all text, or that the card cannot
read is never written over. A long press starts the selection, and
`os_notes_import` receives the text of a scanned code. The longest QR code is
version 20.
