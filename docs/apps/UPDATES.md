# Updates — firmware for both chips, from the card

The Updates app installs the system (the P4's image) and the co-processor's
(C6/C5) from files on the microSD. Status lives in [ROADMAP.md](../ROADMAP.md);
this is why it is built the way it is.

The code: `components/fw_image` (what a file is, pure C, host-tested),
`components/os_update` (the service: scan, verify, write, the boot sync, the
curtain) and `components/app_updates` (the screen). It replaced
Settings › Network › Co-processor and `main/coproc_sync.c`.

## 1. Two kinds of file, three ways to install

A system image **carries the co-processor image it was built with**
(`EMBED_FILES` in `main/CMakeLists.txt`) — that has been true since the P4 began
pushing the co-processor on boot. So a system image already *is* the combined
update, and no container format was needed:

| Install | File | What happens |
|---|---|---|
| **System + co-processor** (default) | a P4 image | Step 1 writes the system and restarts. Step 2 is the boot sync pushing the carried co-processor, under the same curtain |
| **System only** | the same file, *Keep the current co-processor* on | The co-processor is **pinned**: the boot sync leaves it alone |
| **Co-processor only** | a C6/C5 image | Pushed over the link, then pinned, or the next boot's sync would undo it |

The boot sync compares the co-processor's **version** (`coproc/firmware/version.txt`,
`MAJOR.MINOR.PATCH`) with the carried one, not its image hash: a system rebuilt
from an unchanged co-processor tree carries the same number and pushes nothing
([COPROCESSOR.md §4.2](../COPROCESSOR.md)). The same numbers let the list call a
co-processor file on the card newer, older or the same as the one running.

The pin (`update/cp_pin` in NVS) holds until a system is installed without the
switch. A separate "system without its co-processor" build was rejected: it
would break the USB route, where a freshly flashed P4 is what brings the
co-processor up to date without a USB-TTL adapter.

### 1.1 A V1 whose C6 still runs the factory firmware

V1 boards ship with LILYGO's ESP-AT SDIO slave on the C6
([coproc/README.md](../../coproc/README.md)). It enumerates on the bus like
ours and never answers `rid_link`, and the P4 has no BOOT line to replace it:
only the one-time USB-TTL flash can. Until then Wi-Fi, Bluetooth and Remote ID
cannot work, and that used to surface only as "not answering".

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
and `os_app_open()` ask for `needs_radio` — no longer counts them, so Remote ID,
Bluetooth and Wi-Fi are dimmed and say why when tapped. The receiver stops
retrying as well: measured on a factory V1 (2026-10-19), `svc_scan` power-cycled
the C6 every 6 s for as long as it was left; now its first failure asks
`coproc_identify()`, `coproc_foreign()` keeps it from starting again, and the
sync cuts the rail when it hands the link back.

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
the person's problem. A P4 image without the descriptor (built before it
existed) is not installable: nothing can say which board it is for.

Older versions are allowed, always, with a warning in the confirmation. "Newer"
and "older" come from the build date: git hashes have no order.

## 3. Writing the system

1. **Verify first.** The file is hashed and compared with its last 32 bytes
   before anything is erased; a copy cut short or damaged fails here and costs
   nothing. `esp_ota_end()` validates the image again after the write.
2. **Write the other slot** (`ota_0`/`ota_1`, 6 MiB each) with
   `OTA_WITH_SEQUENTIAL_WRITES`, so the bar moves from the start instead of
   waiting on a six-megabyte erase.
3. **Record the co-processor choice**, then restart through `board_restart()`,
   which already does a plain reset when a boot partition was switched.
4. **Rollback is on** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`). The new image
   boots on probation; `os_update_boot()` confirms it once the shell is up. One
   that never gets that far is abandoned by the bootloader for the slot that
   wrote it — and that older system then pushes *its own* co-processor, so the
   pair ends up matched either way.

The confirmation happens **before** the co-processor push, deliberately: a
power cut during step 2 must not also cost the system just installed.

**Rollback needs the new bootloader, and the bootloader is not updated over the
air.** A board gets it with one full flash over the cable (web flasher).

## 4. Power

On battery alone, at least **50 %**. On a cable — with or without a pack — no
minimum. With no gauge to ask, the install is allowed: a rule that can never be
satisfied would lock a board out of updates for good.

## 5. The curtain

Every write raises `os_busy`, the full-screen curtain the co-processor install
already had: it swallows touches, blocks the power menu and holds the screen
on. It now takes an icon (the phone for the system, the chip for the
co-processor). It belongs to os_update's LVGL timer, not to the app, so an
install outlives the screen that started it. At boot it goes up only if the
sync actually writes; it says "2 of 2" when a combined install led there.

## 6. Getting the files

`npm run build` leaves the card copies in `dist/sd/`:
`aether-<board>-<git>.bin` (system + co-processor) and
`aether-coproc-<chip>-<git>.bin` (co-processor only), and the manifest's `ota`
field names them. The web flasher offers both as downloads on each board's card.
Copy them to `/update` on the card; the root is searched too.

## 7. Later: the Internet

The source row already shows *Internet — coming soon*. Nothing below the scan
cares where a file came from: a download into the card (or a stream into the
slot) followed by the same verification and write is the whole of it. The link
measures ~700 KB/s down, so a system image is seconds of transfer.

## 8. Measured on V1 (2026-10-01)

Driven through `os_update`'s own calls (the ones the screen makes) by a
temporary console probe, with the files copied to `/update` over the serial
port and checked by SHA-256 on the card. Two P4 builds told apart by version
(A, B), and a co-processor build other than the one they carry.

| Path | Result |
|---|---|
| Corrupt copy (one byte flipped mid-image) | `OS_UPD_E_CORRUPT` after hashing 5.1 MB in 5.4 s; the other slot untouched |
| Another board's image (a V2 header) | listed as not compatible |
| System + co-processor | verify 5.6 s, write 5.1 MB in **58–84 s**, restart into the other slot, confirmed ("rollback cancelled"); the sync found the chips matched |
| Older system image | allowed; same flow |
| Co-processor only | 985 KB pushed in ~4.4 s; the chip reboots into it, **pinned**; the pin survives a reboot ("pinned by hand; carried … left unused") |
| System without the switch, after a pin | unpinned; on the next boot the sync pushed the carried co-processor back (`f0ec1ef` → `8341cf5`) |
| Forced rollback | an image that never confirmed (`PENDING_VERIFY`), restarted: the bootloader loaded the previous slot and marked the new one `ABORTED`. Installing over the aborted slot later worked and confirmed |

`efuse_hal_chip_revision()` against the header range: V1 silicon v1.0 passed
for the V1 images. **Not measured:** V2 and AIR silicon, and the curtain on
the screen during these installs (the probe could not capture it mid-write).

The link is the Updates app's while it is open: after a co-processor install
the receiver hears nothing until the app closes (`os_update_release()`), and
then resumes within seconds — measured, and as designed.
