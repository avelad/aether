# The co-processor

The ESP32-C6 on the V1.0 board (an ESP32-C5 on V2.0 and the AIR, which have not
been officially released yet). Aether replaces the firmware it ships with.

## `firmware/` — Aether's co-processor firmware

One tree, the chip a build target: `esp32c6` on V1.0, `esp32c5` on V2.0 and the
AIR. Not a fork ([ARCHITECTURE §11](../docs/ARCHITECTURE.md)).

**Two images, three boards.** Nothing in this firmware is board-specific — only
chip-specific — so the C5 build serves V2 and the AIR unchanged, and
`tools/buildsys/builds.mjs` marks it `alsoBoards: ["air"]` so it is built once
and offered on both. V2's SDIO2 pins are identical to V1's (18/19/14–17); what
differs is which GPIO enables the far chip, and `board_coproc_power()` hides
that.

`npm run build:c6` and `npm run build:c5` build it. By hand, the C6 is the
default; the C5 gets its own build directory and its own `sdkconfig`, because
`idf.py set-target` rewrites the one it is given and two targets sharing a file
means whichever built last decides what the other one is:

    cd coproc/firmware
    idf.py -B build_c5 -D SDKCONFIG=sdkconfig.c5 set-target esp32c5
    idf.py -B build_c5 -D SDKCONFIG=sdkconfig.c5 build

`set-target` is a one-off; after it, only the second line. Everything in
`sdkconfig.defaults` applies to both — the NimBLE roles, the coexistence
arbiter, the two 1.875 MB slots — and the differences the chips have are
`#if CONFIG_IDF_TARGET_ESP32C5` in the source: the channel table (the C5 sweeps
5 GHz as well) and the band it reports.

The pieces:

- `link.c` — the transport, and only that: SDIO
  ([COPROCESSOR §2](../docs/COPROCESSOR.md)). Framing, message types, sequence
  numbers and the CRC are `components/rid_link`, shared with the P4 by symlink so
  both ends check a frame identically.
- `ota.c` — takes a new image into the inactive slot, verifies the SHA-256 the
  P4 sent, and hands over. The bootloader enforces rollback
  (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`), and the running image is confirmed
  only once the link is up and the main loop is turning — confirming it at the
  top of `app_main` would cancel a rollback for an image that has proved
  nothing.
- `scan.c`, `wifi.c`, `gatt.c`, `sta.c` — the BLE observer, the Wi-Fi sniffer
  and survey, the one-device GATT read and the station
  ([SCANNERS.md](../docs/SCANNERS.md), [WIFI.md](../docs/WIFI.md)).
- `main.c` — the loop: mode negotiation, PING, the OTA.

`VERSION` answers `<version>@<partition>`. The version is
`firmware/version.txt` (`MAJOR.MINOR.PATCH`), set by release-please when a
release changes the co-processor, with `+g<commit>` on a development build
([RELEASES.md](../docs/RELEASES.md)); the slot says whether an update took — and, after one,
whether the co-processor kept the new image or its bootloader rolled it back.

## Updates

**The P4 updates the co-processor at every boot** when the version it carries
differs from the running one ([COPROCESSOR §4.2](../docs/COPROCESSOR.md)).
Nobody normally does anything: a system image carries its matching
co-processor.

To install a co-processor image by hand, use the **Updates** app: copy the image
into `/update` on the card, under any name — it is recognised by its own header,
not its name — and install it. Every GitHub release carries it as `aether-coproc-<chip>-X.Y.Z.bin`;
`npm run build` leaves it in `dist/sd/` as `aether-coproc-<chip>-<git>.bin`, and
the web flasher offers the same file. A
co-processor installed by hand is **pinned**: the boot sync would otherwise undo
it on the next boot. The pin holds until a system image is installed without
"keep the current co-processor".

## The first flash: once per board, by hand

V1 boards ship with LILYGO's ESP-AT SDIO slave on the C6, and the P4 **cannot**
put the co-processor into download mode: only EN and WakeUp reach it, and
neither is the GPIO9 boot strap. So the first load needs a USB-TTL adapter and
the board's buttons. After that the P4 updates it over the link, which is why
the firmware carries an OTA receiver in every mode: it is the only route in. The
partition table is the one thing an over-the-link update cannot rewrite, so it
is set here, once.

**Does this board need it?** Install Aether on the P4 and open **Updates**: if
the co-processor card says *factory firmware*, yes. Aether also posts an alert
at every boot, and dims Wi-Fi, Bluetooth and Remote ID. Everything that does not
use the C6 works meanwhile, the Internet over the V1's Ethernet port included.

**What does not replace it:**

| Tried instead | Why it does not work |
|---|---|
| Installing or updating Aether over USB, from the card or from the page | It writes the P4. The C6 image it carries is pushed by asking the C6's own firmware to take it, and the factory one does not speak that protocol. |
| Driving the C6 with ESP-Hosted from the P4 | The factory firmware is ESP-AT, another protocol, so the handshake fails ([below](#the-factory-firmware-is-esp-at-not-esp-hosted)). |
| Updating the C6 through ESP-Hosted's OTA | It needs ESP-Hosted already running on the C6. |

What you need: a USB-TTL adapter with 3.3 V logic, three wires, this repository
cloned with its submodules, and ESP-IDF 5.5.5 for the preparation firmware of
step 1. The C6 image itself need not be built (step 6).

### 1. Prepare the main device

This is a **P4** application and it replaces Aether on the P4 while it runs.
Flash Aether back when the co-processor is done; nothing here is meant to stay.

    cd coproc/prepare_download
    idf.py -p /dev/cu.usbmodem<...> flash monitor

Wait for `Coprocessor preparation completed`.

**This step is required.** The C6 boots *held in reset* — `InitXl9535()` drives
its EN low — so until something releases it the chip is not running at all, and
a perfectly wired adapter sees nothing. The helper releases EN and then lets go
of the line, so the board's own BOOT and RESET buttons own it.

### 2. Wire the adapter

To the co-processor UART header, 3.3 V logic, signals crossed:

| Board | Adapter |
|---|---|
| `RX` | `TX` |
| `TX` | `RX` |
| `GND` | `GND` |

Never 5 V. Power the board normally; connect `3.3V` only if the adapter needs a
logic reference.

### 3. Enter download mode

Hold **BOOT**, tap **RESET**, release **BOOT**.

**The P4 must be plugged in and running the preparation firmware.** It is what
releases the co-processor's EN; without it the C6 stays held in reset, no button
does anything, and esptool's "No serial data received" reads exactly like a
mistimed press. `ls /dev/cu.*` before blaming the sequence.

A cold boot holding BOOT does not substitute for it: the C6 leaves reset when
the P4's preparation says so, seconds after power-up, by which time the button
is usually released. Resetting the P4 over its serial port pulses EN too, and
does not substitute either — the RESET button is what the sequence needs.

If the chip is out of download mode but otherwise alive, the adapter can read
its console at 115200. Seeing the boot log there proves the wiring and narrows
the problem to the button sequence.

### 4. Check before writing

    esptool --chip esp32c6 --port /dev/cu.usbserial-<...> \
            --baud 115200 --before no_reset --after no_reset chip_id

`Staying in bootloader` means it is ready. If this cannot read the chip, do not
erase or write anything — check download mode and the wiring first.

### 5. Keep what is there

    esptool ... --before no_reset --after no_reset read_flash 0 0x400000 c6_backup.bin

Four megabytes, about six minutes. The co-processor has no route in but this
adapter and these buttons, so this is the only way back from an unbootable
image.

### 6. Write Aether's

**Four pieces, at the offsets `idf.py flash` uses** (they come from
`build/flash_args`):

    cd coproc/firmware && idf.py build
    esptool --chip esp32c6 --port /dev/cu.usbserial-<...> \
            --baud 115200 --before no_reset --after no_reset \
            write_flash \
              0x0      build/bootloader/bootloader.bin \
              0x8000   build/partition_table/partition-table.bin \
              0xf000   build/ota_data_initial.bin \
              0x20000  build/aether_coproc.bin

Without building: `aether-flash-X.Y.Z.zip` of the
[newest Aether release](https://github.com/avelad/aether/releases) holds the
same four files in `dist/coproc_c6/`, for the same offsets.

`build/aether_coproc_merged.bin` is not this: it is regenerated only by
`idf.py merge-bin`, so a stale one can sit in the build directory carrying an
older firmware.

### 7. Write both slots while the adapter is attached

    esptool ... write_flash 0x200000 build/aether_coproc.bin

Optional, and worth the extra minute. There is no `factory` partition to fall
back on, so the first rollback goes to `ota_1` — on a freshly flashed chip that
slot is blank. The same image in both means a rollback lands somewhere that
works.

### The partition table

`firmware/partitions.csv` spends the chip's 4 MB as two OTA slots of 1.875 MB,
ending at 0x3E0000. **Two is the minimum**: an update is written into the slot
that is not running, so a single OTA partition makes the first update also the
last. ESP-IDF's two-OTA default of 1 MB slots does not fit an image with Wi-Fi
capture linked.

**No `factory`.** It is a rescue image that costs a whole slot, and earns it only
where both OTA images are structurally invalid — which rollback prevents,
returning an image that never confirms to the one before it. The slot is worth
more as headroom: ~985 KB used of 1,920 KB on the C6 and ~1.03 MB on the C5. The
bootloader handles its absence explicitly:

    if (bs->factory.offset != 0) { boot_index = FACTORY_INDEX; }
    else { ESP_LOGI(TAG, "No factory image, trying OTA 0"); boot_index = 0; }

### Rules for esptool on this board

- **115200 over flying leads.** 460800 and 921600 corrupt the transfer and leave
  the bootloader wedged, needing the button sequence again.
- **`--after no_reset` on every command.** The default hard-resets the chip out
  of download mode when the command finishes, and the next command then fails
  for a reason that looks nothing like the cause.
- **`--before no_reset` cannot enter download mode.** A healthy chip running its
  own firmware looks exactly like a dead one. Silence is not evidence.
- **Reading the P4's serial log resets the P4**, which re-runs the preparation,
  which pulses EN, which drops the co-processor out of download mode. Do not
  open the P4's console between the button sequence and esptool.

### The factory firmware is ESP-AT, not esp-hosted

Read out of a factory C6: `release-v4.0.0.0`, `v4.1.0.0-dev`, and not one
esp-hosted string in four megabytes — matching the binaries LILYGO keep in
`firmware/deprecated/[T-Display-P4][esp32c6_at_slave]`. An AT slave enumerates as
a valid SDIO device and speaks a different protocol, so an esp-hosted host
reaches `TRANSPORT_RX_ACTIVE` and then returns `ESP_FAIL`, and esp-hosted's own
OTA cannot reach it. Aether detects it and says so
([UPDATES §1.1](../docs/apps/UPDATES.md)).

## Link traps

Both fail silently, and both report something that is not what is wrong.

- **`SDMMC_HOST_FLAG_ALLOC_ALIGNED_BUF` is required.** `sdmmc` hands the buffer
  *and its length* to the host's alignment callback, and when the length does not
  satisfy it the driver needs a bounce buffer it only allocates if this flag
  asked for one. Without it:

      if (datalen > SDMMC_IO_BLOCK_SIZE || host.dma_aligned_buffer == NULL)
          return ESP_ERR_INVALID_ARG;

  A nine-byte request frame can never satisfy a cache-line check however the
  address is aligned, so **every short packet fails** as
  `essl_send_packet() → ESP_ERR_INVALID_ARG`, which reads as a rejected packet.
  OR the flag into the host defaults; assigning `host.flags =
  SDMMC_HOST_FLAG_4BIT` clears it.

- **`RID_LINK_PAYLOAD_MAX` is not a body limit.** It is the whole encoded unit,
  header and CRC included, so the body ceiling is `RID_LINK_BODY_MAX`
  (`PAYLOAD_MAX - HDR_LEN - 2`). A chunk sized against `PAYLOAD_MAX` overruns,
  `rid_link_frame()` refuses by returning zero, and the caller sees a transport
  failure for an arithmetic one; `request()` logs the refusal. The co-processor
  answers `OTA_DATA` **only on failure**, so the P4 does not wait for an
  acknowledgement of every chunk.
