# The co-processor

The ESP32-C6 on the base board (ESP32-C5 on the AIR). Aether replaces the
firmware it ships with.

## Flashing it: once, by hand, and never again

The P4 **cannot** put the co-processor into download mode. Only EN and WakeUp
reach it and neither is the GPIO9 boot strap, so the first load needs a USB-TTL
adapter and the board's buttons. After that the P4 updates it over the link,
which is why `coproc/firmware` carries an OTA receiver in every mode: it is the
only route in.

### 1. Prepare the main device

This is a **P4** application and it replaces Aether on the P4 while it runs.
Flash Aether back when the co-processor is done; nothing here is meant to stay.

    cd coproc/prepare_download
    idf.py -p /dev/cu.usbmodem<...> flash monitor

Wait for `Coprocessor preparation completed`.

**This step is not optional and not cosmetic.** The C6 boots *held in reset* --
`InitXl9535()` drives its EN low -- so until something releases it the chip is
not running at all, and a perfectly wired adapter sees nothing. The helper
releases EN and then lets go of the line, so the board's own BOOT and RESET
buttons own it.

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

If that does not take, cut the power, hold **BOOT**, and power up still holding
it. Entering from a cold boot was the reliable one here; the RESET tap has to
land inside a window the button does not always give you.

### 4. Check before writing

    esptool --chip esp32c6 --port /dev/cu.usbserial-<...> \
            --baud 115200 --before no_reset --after no_reset chip_id

`Staying in bootloader` means it is ready. If this cannot read the chip, do not
erase or write anything -- check download mode and the wiring first.

### 5. Keep what is there

    esptool ... --before no_reset --after no_reset read_flash 0 0x400000 c6_backup.bin

Four megabytes, about six minutes. The co-processor has no route in but this
adapter and these buttons, so this is the only way back from an unbootable
image.

### 6. Write ours

    cd coproc/firmware && idf.py build
    esptool --chip esp32c6 --port /dev/cu.usbserial-<...> \
            --baud 115200 --before no_reset --after no_reset \
            write_flash 0x0 build/aether_coproc.bin

## Things that cost a day, so they cost it once

- **115200 or nothing** over flying leads. 460800 and 921600 both corrupted the
  transfer and left the bootloader wedged, needing the button sequence again.
- **`--after no_reset` on every command.** The default hard-resets the chip out
  of download mode when the command finishes, and the next command then fails
  for a reason that looks nothing like the cause.
- **`--before no_reset` cannot enter download mode.** A healthy chip running its
  own firmware looks exactly like a dead one. Silence is not evidence.
- **Reading the P4's serial log resets the P4**, which re-runs the preparation,
  which pulses EN, which drops the co-processor out of download mode. Do not
  check the P4 between the button sequence and esptool.
- **The board ships with ESP-AT, not esp-hosted.** Read out of a factory C6:
  `release-v4.0.0.0`, `v4.1.0.0-dev`, and not one esp-hosted string in four
  megabytes -- matching the binaries LILYGO keep in
  `firmware/deprecated/[T-Display-P4][esp32c6_at_slave]`. An AT slave enumerates
  as a perfectly good SDIO device and speaks a different language, which is why
  an esp-hosted host reaches `TRANSPORT_RX_ACTIVE` and then returns `ESP_FAIL`
  for ever.

  That is also why the "update the slave over esp-hosted's own OTA" route was
  abandoned: it needs the slave to already be running esp-hosted, and no
  shipped board is.

## Two ways the link failed silently

Both cost most of a session, and both reported something that was not what was
wrong. Worth reading before debugging this link again.

- **`SDMMC_HOST_FLAG_ALLOC_ALIGNED_BUF` is not optional.** `sdmmc` hands the
  buffer *and its length* to the host's alignment callback, and when the length
  does not satisfy it the driver needs a bounce buffer it only allocates if
  this flag asked for one. Without it:

      if (datalen > SDMMC_IO_BLOCK_SIZE || host.dma_aligned_buffer == NULL)
          return ESP_ERR_INVALID_ARG;

  A nine-byte request frame can never satisfy a cache-line check no matter how
  the address is aligned, so **every short packet failed** — and it surfaced as
  `essl_send_packet() → ESP_ERR_INVALID_ARG`, which reads as a rejected packet.
  The cause was writing `host.flags = SDMMC_HOST_FLAG_4BIT` instead of OR-ing
  into the defaults. Chasing the symptom went through DMA-capable buffers,
  128-byte alignment and the card's IO functions first, none of which were it.

- **`RID_LINK_PAYLOAD_MAX` is not a body limit.** It is the whole encoded unit,
  header and CRC included, so the real ceiling is `RID_LINK_BODY_MAX`
  (`PAYLOAD_MAX - HDR_LEN - 2` = 244). Chunking the OTA against `PAYLOAD_MAX`
  overran by six bytes, `rid_link_frame()` refused by returning zero, and the
  caller reported *"the link stopped at 0 of 210016 bytes"* — a transport
  failure for what was an arithmetic one. `request()` now logs the refusal
  instead of returning a bare false.

  While chasing it: the two halves also disagreed about the protocol. The
  co-processor answers `OTA_DATA` **only on failure**, deliberately, and the P4
  was waiting for an acknowledgement of every chunk.

## `firmware/` — ours

One tree, the chip a build target: `esp32c6` on the base board, `esp32c5` on
the AIR. Not a fork (ARCHITECTURE §11).

**The update path was built before the radio, on purpose.** After the single
manual flash, an over-the-link update is the only way this firmware ever
changes again. Building the sniffer first would have meant every iteration of
it cost an adapter and two button presses on a device that may not be on a
desk.

What is there now:

- `link.c` — the transport, and only that. Framing, message types, sequence
  numbers and the CRC are `components/rid_link`, shared with the P4 by symlink
  so both ends check a frame identically.

  **SDIO**, as ARCHITECTURE §8.1 and PHASE5-ANALYSIS §2 decided, and the
  practical reason is that the pins are known rather than guessed: LILYGO's
  driver routes the co-processor on SDIO2 and esp-hosted was seen enumerating
  over them on this board. The UART alternative meant re-muxing two of those
  same lines and confirming the result with a scope — ARCHITECTURE §13's first
  open question, now not needed.
- `ota.c` — takes a new image into the inactive slot, verifies a SHA-256 the
  P4 sent, and hands over. The bootloader enforces rollback
  (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`), and the running image is confirmed
  only once the link is up and the main loop is turning — confirming it at the
  top of `app_main` would cancel a rollback for an image that had proved
  nothing.
- `main.c` — the loop that answers PING and drives the OTA. The sniffer is not
  here yet.

  `VERSION` answers `<version>@<partition>`. The slot matters as much as the
  string: two builds of one commit report the same version, so the partition is
  what says whether an update took — and, after one, whether the co-processor
  kept the new image or its bootloader rolled it back.

**The path is proven, not just written.** A 210,016-byte image was pushed from
the P4 over SDIO, hashed, accepted and booted: the co-processor answered
`5990546-dirty` before and `5990546-dirty@ota_0` after, from the other slot.
The manual flash above is now genuinely a one-time cost.

The layout leaves `factory` alongside `ota_0` and `ota_1`, which is worth
keeping deliberately: it is a rescue image that survives both slots going bad,
on a chip that is otherwise only recoverable with a screwdriver.

Image today: 205 KB against 1 MB slots. Measure again when the radio lands.

Updating it is **Settings › Co-processor**: copy `aether_coproc.bin` to the card
as `aether-coproc.bin` and press Install. The screen reports the version and the
slot, and the slot is what tells you the image booted rather than merely
arriving.

    cd coproc/firmware && idf.py build
    cp build/aether_coproc.bin /Volumes/<card>/aether-coproc.bin

What the co-processor still does not do is sniff. That is the next piece.
