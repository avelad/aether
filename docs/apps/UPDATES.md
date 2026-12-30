# Updates

**Included with Aether**

**Needs:** microSD

**Optional:** Internet

Updates Aether and its radio co-processor.

![Updates in portrait](../images/apps/updates-portrait.png)
![Updates in landscape](../images/apps/updates-landscape.png)

## What it does

- Shows the versions installed.
- Downloads the newest version from the internet, checks it and installs it.
- Installs from files on the microSD, recognising each one by what it contains.
- Goes back by itself to the previous version if the new one does not start.

## Good to know

- On battery it needs at least 50 % of charge. On a cable there is no minimum.

## What it needs

Without the internet, it installs a file you copy to the microSD.

## How it works

The Updates app installs the system (the P4's image) and the co-processor's
(C6/C5) from files on the microSD, or downloads the newest release's system
image from GitHub and installs it the same way. Status lives in [ROADMAP.md](../ROADMAP.md);
this is how it is built, and why.

The code: `components/fw_image` (what a file is, and what a release offers —
pure C, host-tested), `components/os_update` (the service: scan, verify, write,
the boot sync, the curtain; `os_update_net.c` the Internet half) and
`components/app_updates` (the screen).

## 1. Two kinds of file, three ways to install

A system image **carries the co-processor image it was built with**
(`EMBED_FILES` in `main/CMakeLists.txt`), which the P4 pushes to the
co-processor at boot. So a system image *is* the combined update, and there is
no container format:

| Install | File | What happens |
|---|---|---|
| **System + co-processor** (default) | a P4 image | Step 1 writes the system and restarts. Step 2 is the boot sync pushing the carried co-processor, under the same curtain |
| **System only** | the same file, *Keep the current co-processor* on | The co-processor is **pinned**: the boot sync leaves it alone |
| **Co-processor only** | a C6/C5 image | Pushed over the link, then pinned, or the next boot's sync would undo it |

The boot sync compares the co-processor's **version** with the carried one, not
its image hash. A release carries the bare number of `coproc/firmware/version.txt`
(`MAJOR.MINOR.PATCH`, moved by release-please only when the co-processor
changed), so a release around an unchanged co-processor pushes nothing. A
development build carries `X.Y.Z+g<commit>` — the last commit that touched the
co-processor's inputs ([RELEASES §1.1](../RELEASES.md)) — and two of those are
compared as whole strings: the same source pushes nothing, a changed one is
pushed. A release against a development build is compared by image hash, which
differs ([COPROCESSOR.md §4.2](../COPROCESSOR.md)). The same numbers let the
list call a co-processor file on the card newer, older or the same as the one
running.

The pin (`update/cp_pin` in NVS) holds until a system is installed without the
switch. There is no separate "system without its co-processor" build: it would
break the USB route, where a freshly flashed P4 is what brings the
co-processor up to date without a USB-TTL adapter.

### 1.1 A V1 whose C6 still runs the factory firmware

V1 boards ship with LILYGO's ESP-AT SDIO slave on the C6
([coproc/README.md](../../coproc/README.md)). It enumerates on the bus like
ours and never answers `rid_link`, and the P4 has no BOOT line to replace it:
only the one-time USB-TTL flash can
([how, and what does not replace it](../../coproc/README.md#the-first-flash-once-per-board-by-hand)).
Until then Wi-Fi, Bluetooth and Remote ID
cannot work, and the device says why rather than "not answering".

When the link comes up and the version request goes unanswered,
`coproc_identify()` reads the stage register our firmware writes before its
slave can be enumerated (a power cycle clears it): zero means somebody else's
firmware. The verdict is not a timeout, which a busy or crashed firmware of
ours would also give. The sync (or the Updates app's probe) then records
`update/cp_foreign` and posts an alert notification from Updates; the
co-processor card shows *factory firmware* in red. The flag re-posts the alert
at **every boot** before the chip is even powered, so airplane mode does not
hide it, and it is cleared the first time our firmware answers.

The apps that need those radios close their doors too: `os_radio_set_unusable(OS_RADIO_C6)`
leaves the switches as chosen, but `os_radio_usable()` — which the launcher
and `os_app_open()` ask for `needs_radio` — does not count them, so Remote ID,
Bluetooth and Wi-Fi are dimmed and say why when tapped. The receiver does not
keep retrying either: its first failure asks `coproc_identify()`,
`coproc_foreign()` keeps it from starting again, and the sync cuts the rail when
it hands the link back. Without that, `svc_scan` power-cycles the C6 every 6 s
for as long as it is left (measured on a factory V1).

Measured on that board: the stage register read 0 and the chip pushed nothing
unasked; the alert is posted ~9.5 s into every boot and the C6 is powered off
~11 s in, after one power cycle.

**V1 only.** V2 and the AIR (C5) do not ship that way; a silent C5 stays
"not answering".

## 2. A file is what its header says

Names are typed by people, and all three P4 builds are called `aether.bin`, so
the app never reads a name. It reads 416 bytes:

| Offset | Structure | Used for |
|---|---|---|
| 0 | `esp_image_header_t` | `0xE9`; `chip_id` (P4 18, C6 13, C5 23) says system or co-processor; `min/max_chip_rev_full`; `hash_appended` |
| 32 | `esp_app_desc_t` | project name (`aether` / `aether_coproc`), version, build date, ELF hash |
| 288 | `aether_fw_desc_t` (ours) | the **board** (V1/V2/AIR) and the carried co-processor's chip, version, hash and size |

The last one is ESP-IDF's custom app descriptor (`.rodata_custom_desc`,
`main/aether_fw_desc.c`). Its co-processor half is read out of
`main/coproc_image.bin` at configure time, so it cannot describe another blob.
Without it the three P4 builds cannot be told apart, and they are not
interchangeable — V1 is built for P4 silicon v1.x, V2 for v3.x, and the pins
differ.

A file is installable when: it is ours (project name), for this board (the
descriptor) and this silicon (the revision range, checked here rather than left
to the bootloader to refuse after the write), or a co-processor image for this
board's chip — and it carries the appended SHA-256. **When it is not, the screen
says only "not compatible with this device"**; which board it was for is not
the person's problem. A P4 image without the descriptor is not installable:
nothing can say which board it is for.

Older versions are allowed, always, with a warning in the confirmation. Between
two releases "newer" and "older" come from their numbers; anything else — a
development build, or one system release rebuilt around a newer co-processor —
is ordered by build date.

## 3. Writing the system

1. **Verify first.** The file is hashed and compared with its last 32 bytes
   before anything is erased; a copy cut short or damaged fails here and costs
   nothing. `esp_ota_end()` validates the image again after the write.
2. **Write the other slot** (`ota_0`/`ota_1`, 7.75 MiB each), erasing it in
   64 KB blocks just ahead of the data (`slot_write()`), so the bar moves from
   the start instead of waiting on a full-slot erase. The slot size is the partition table's,
   and only a cable flash writes the partition table: an image larger than the
   running layout's slot fails to write, and the running system stays.
3. **Record the co-processor choice**, then restart through `board_restart()`,
   which does a plain reset when a boot partition was switched.
4. **Rollback is on** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`). The new image
   boots on probation; `os_update_boot()` confirms it once the shell is up. One
   that never gets that far is abandoned by the bootloader for the slot that
   wrote it — and that system then pushes *its own* co-processor, so the pair
   ends up matched either way.

The confirmation happens **before** the co-processor push, deliberately: a
power cut during step 2 must not also cost the system just installed.

**Rollback needs a bootloader built with it, and the bootloader is not updated
from the card.** A board gets it with one full flash over the cable (web
flasher).

**An image can also come from a computer or a phone**, over USB or Bluetooth,
from the web page or `filesvc.py` ([FILE-SERVICE §4.1](../FILE-SERVICE.md)). It is
written to the slot as it arrives, with no copy on the card: the headers are
checked first, and step 1's hash is `esp_ota_end()`'s after the write.

## 4. Power

On battery alone, at least **50 %**. On a cable — with or without a pack — no
minimum. With no gauge to ask, the install is allowed: a rule that can never be
satisfied would lock a board out of updates for good.

## 5. The curtain

Every write raises `os_busy`, a full-screen curtain: it swallows touches, blocks
the power menu and holds the screen on. It shows an icon (the phone for the
system, the chip for the co-processor). It belongs to os_update's LVGL timer, not to the app, so an
install outlives the screen that started it. At boot it goes up only if the
sync actually writes; it says "2 of 2" when a combined install led there.

## 6. Getting the files

Every GitHub release carries the images under their version
([RELEASES §2](../RELEASES.md)): `aether-<board>-X.Y.Z.bin` (system +
co-processor) and `aether-coproc-<chip>-X.Y.Z.bin` (co-processor only).
`npm run build` leaves local builds in `dist/sd/` as `aether-<board>-<git>.bin`
and `aether-coproc-<chip>-<git>.bin`, and the manifest's `ota` field names them;
the web flasher offers both as downloads on each board's card. Copy them to
`/update` on the card; the root is searched too.

## 7. From the Internet

The source switch at the top chooses **microSD** or **Internet**. The first
time Internet is chosen the app asks GitHub for the newest release's manifest,
`update.txt` (`fw_release.h`, [RELEASES §3](../RELEASES.md)), and shows that
release's system image for this board: its version, its size and the
co-processor it carries, with *newer* when it is. *Check again* asks once more.

- **Only the system image is offered.** It carries its co-processor, and a
  release that changed only the co-processor still rebuilt every system image
  around it, so the system is the combined update in every case. "Newer" means
  a higher number, or the same number around a newer co-processor; a running
  development build has no number to compare and is offered the release
  without the label.
- **Up to date** when the release is the same or older than what runs.
- **Download and install** writes the file to `/update/<file>` through a
  `.part` name, hashing it as it arrives; it is renamed into place only when its
  size and SHA-256 equal the manifest's. Then it is a file on the card like any
  other: the same header checks, the confirmation opens by itself, and the
  install is §3's. The copy stays, so a failed install can be retried offline.
- The download needs the card. Without one, or without room, it says so.
- No network: *Connect to the Internet to check for updates.* A server that
  cannot be reached, a manifest that cannot be read (a newer `format`), or a
  release with nothing for this board each say so in one sentence.

Both run on their own task, not os_update's worker: neither touches the flash
or the co-processor link, so neither holds an install back. TLS uses the
certificate bundle, as every other download here; GitHub answers both URLs
with redirects, which the streaming client follows by hand.

**Measured in the simulator** against a local server holding the files
`release-assets.mjs` wrote: the manifest found, a 5.7 MB V1 image downloaded,
its SHA-256 matched, the confirmation opened with the file's own checks. A
missing manifest (HTTP 404) reads as the server not reached.

**Measured on V1 over Wi-Fi** against GitHub: the check finds the newest
release. Its second redirect is a signed asset URL whose request line is
~870 bytes, so the client's send buffer is 2048 (ESP-IDF's default 512 fails
it with "Out of buffer"). **Not measured:** the download on the device (card
write speed).

## 8. Measured on V1

Driven through `os_update`'s own calls (the ones the screen makes) from the
serial console, with the files copied to `/update` over the serial port and
checked by SHA-256 on the card. Two P4 builds told apart by version
(A, B), and a co-processor build other than the one they carry.

| Path | Result |
|---|---|
| Corrupt copy (one byte flipped mid-image) | `OS_UPD_E_CORRUPT` after hashing 5.1 MB in 5.4 s; the other slot untouched |
| Another board's image (a V2 header) | listed as not compatible |
| System + co-processor | verify 5.6 s, write 5.1 MB in **58–84 s**, restart into the other slot, confirmed ("rollback cancelled"); the sync found the chips matched |
| Older system image | allowed; same flow |
| Co-processor only | 985 KB pushed in ~4.4 s; the chip reboots into it, **pinned**; the pin survives a reboot ("pinned by hand; carried … left unused") |
| System without the switch, after a pin | unpinned; on the next boot the sync pushed the carried co-processor |
| Forced rollback | an image that never confirmed (`PENDING_VERIFY`), restarted: the bootloader loaded the other slot and marked the new one `ABORTED`. Installing over the aborted slot works and confirms |

`efuse_hal_chip_revision()` against the header range: V1 silicon v1.0 passed
for the V1 images. **Not measured:** V2 and AIR silicon, and the curtain on
the screen during these installs.

Asking the co-processor what it runs hands the link back as soon as the
answer is in. While the link is borrowed `net_hosted` yields it, so a Wi-Fi
station stays associated and passes no frames: held for as long as the app
was open, the Internet check timed out on DNS (measured on V1). After a
co-processor install the link stays the app's: the receiver hears nothing
until the app closes (`os_update_release()`), and then resumes within
seconds — measured, and as designed.
