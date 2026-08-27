# Co-processor work

Two throwaway-shaped ESP-IDF projects that are not throwaway: they establish
how Aether will reach the ESP32-C6, and what it costs.

## What was settled here, on hardware

**The board shipped with ESP-AT, not esp-hosted.** Read out of the C6's flash
before anything was written to it — `release-v4.0.0.0`, `v4.1.0.0-dev`, and
not one esp-hosted string in four megabytes. Those version numbers match the
binaries LILYGO now keep in `firmware/deprecated/[T-Display-P4][esp32c6_at_slave]`.

That explains a failure that looked like something else entirely: the SDIO
card enumerated, the transport reported `TRANSPORT_RX_ACTIVE`, and every RPC
returned `ESP_FAIL` for ever. An AT slave is a perfectly good SDIO device
speaking a different language.

**So the first flash could not be done from the P4.** esp-hosted can update
its own slave over the link — Espressif's `host_performs_slave_ota` example
does exactly that, with "no additional hardware" — but only if the slave is
already running esp-hosted. It was not. One manual flash was unavoidable.

**The C6 now runs esp-hosted v2.12.3**, written over the co-processor UART
header and hash-verified. LILYGO's own P4 firmware then drove it end to end:
`Transport active`, `Coprocessor Boot-up`, `wifi station started`, and the app
listing Wi-Fi networks. The co-processor side is proven good.

**Aether's own host bring-up is not finished.** With our probe the transport
comes up and the handshake does not. Two differences from the reference are
already known and are the place to start:

- LILYGO bring the link up at **17.7 s**, after the board is initialised, not
  at 4 s.
- esp_hosted resets its slave over a host GPIO. On this board it cannot: the
  C6's EN is XL9535 IO14, behind an I2C expander. The probe hands the component
  a decoy pin (37) so its unconditional `assert(reset_pin.pin != -1)` passes,
  which means the component believes it is resetting a slave it never touches.
  Aether must reset the C6 itself, through the driver, and at the right moment.

## The projects

`prepare_download/` — releases the C6's EN and lets go of the line, so the
board's BOOT and RESET buttons own it. LILYGO's `coprocessor_download_mode`
for the base board, without pulling in the driver: the XL9535 is
PCA9535-compatible at 0x20 on I2C port 1, output port 1 is register 0x03, its
direction 0x07, and IO14 is port 1 bit 4.

Required before touching the co-processor with an adapter: **the C6 boots held
in reset** (`InitXl9535()` drives that pin low), so without this a perfectly
wired USB-TTL sees nothing at all — the chip is not running.

`hosted_probe/` — brings up the esp_hosted host over SDIO2 and asks the
co-processor what firmware it runs.

## Things that cost time here, written down so they cost it once

- **`esp_hosted_init()` is not a session.** It brings up the transport; every
  RPC answers only after `esp_hosted_connect_to_slave()`. Without it the card
  enumerates and every request fails.
- **The SDIO pin symbols were renamed between 2.x and 3.x** —
  `CONFIG_ESP_HOSTED_SDIO_PIN_CLK` against
  `CONFIG_ESP_HOSTED_HOST_SDIO_PIN_CLK` — and each series ignores the other's
  silently. On this board the 2.x defaults happen to be right, so a wrong name
  looks like it worked. Check the generated sdkconfig, not the build.
- **The host must match the slave's generation.** The registry's newest is
  3.0.6 and 3.0 was a rewrite; against a 2.12 slave it never handshakes.
- **115200 or nothing** over four flying leads. 460800 and 921600 both
  corrupted the read and left the bootloader wedged, needing the button
  sequence again. 4 MB takes six minutes and is worth it.
- **Reading the P4's log resets the P4.** Which re-runs the preparation, which
  pulses EN, which drops the C6 out of download mode. Do not check the P4
  between the button sequence and esptool.
- **`--before no_reset` cannot enter download mode.** A healthy C6 running its
  own firmware looks exactly like a dead one. Silence is not evidence.

## Recovery

`c6_backup.bin` is the original 4 MB, read out before anything was written.
The C6 has no route in but this adapter and these buttons, so it is the only
way back if its firmware is ever left unbootable.
