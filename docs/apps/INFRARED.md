# Infrared

**Included with Aether**

**Needs:** T-Display-P4 AIR · microSD

Turns the device into a remote control, and learns the ones you have.

![Infrared in portrait](../images/apps/infrared-portrait.png)
![Infrared in landscape](../images/apps/infrared-landscape.png)

## What it does

- Keeps remotes with named buttons and favourites.
- Learns a button by pointing the original remote at it.
- Tries the known codes of TVs, audio, projectors and air conditioners until
  yours responds, and saves that one.
- Opens Flipper `.ir` files.

## Good to know

- A signal it does not recognise is saved and sent at 38 kHz, the usual
  frequency.
- It has not been tried on an AIR yet.

## How it works

The app has the Sub-GHz workbench's shape: **Remotes / Capture / Files**, with
**Universals inside Remotes**. It registers only in the AIR image and requires
a mounted microSD (`needs_sd = true`). V1 and V2 neither register the app nor
compile its service, HAL, codecs or universal resources.

## Hardware and ownership

`components/board/board_infrared.cpp` follows LILYGO's complete
[`infrared.cpp`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4_air/infrared.cpp):
TX GPIO 28, RX GPIO 29, active-high TX and active-low
demodulated RX. The default carrier is 38 kHz at 33% duty. Decoded protocols
use Flipper's own carrier and duty-cycle metadata; imported RAW files retain
theirs.

The emitter is a VSMY14940 and the receiver a TSOP75338.
[LILYGO states](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/34#issuecomment-8172941827)
that these parts and both GPIOs are final for the production AIR, and that a
signal was received at roughly 10 m in line of sight with the board in its
enclosure: an estimate with its own firmware, not a measured range. It gives no
maximum duty cycle or transmit time for the emitter; those follow from its
forward current and temperature. Aether has not run on an AIR.

LILYGO's V2 design has infrared too, with tentative pins (HARDWARE §5d). Aether
does not build the app for V2.

One `svc_infrared` worker owns the channels, decoder/encoder instances and all
SD I/O. The UI submits bounded requests and reads snapshots with a non-blocking
mutex acquisition. No SD access, TX wait or decoding runs on the LVGL task.
Closing the app cancels activity and releases its screen wake lock.
Cancellation also discards queued send taps; an older request cannot restart
transmission after Close, Stop or Pause.
The worker releases RMT channels and capture buffers on close, then sleeps
until a new request rather than polling while the app is absent.

RX uses the P4's RMT DMA engine with a 64-byte-aligned internal buffer. Its
4,096 timing limit is explicit: a full receive buffer is rejected rather than
saved as a complete signal. RX uses an 8 µs tick and Flipper's 150 ms idle frame
boundary: the lower RX clock preserves long AC spaces within the 15-bit field,
at 8 µs quantization. RX is allocated first on the 40 MHz crystal: IDF's group
prescaler gives an exact 20 MHz group and exact RX/TX rates. The default 80 MHz
PLL would choose a 26.67 MHz group for this RX rate and round both channel rates;
a static assertion guards the crystal-frequency configuration. TX retains LILYGO's
1 µs clock and splits durations
longer than the RMT's 15-bit duration field into same-level chunks, preserving
long spaces, and leaves the emitter low at the end or on cancellation. TX is
bounded at 10 seconds per record (the pinned AC library includes a 5.59-second
record); cancellation is checked every 20 ms during the hardware wait.

**RAW records the latest complete frame while recording is active**, including
unknown protocols. Stop retains that frame; it does not concatenate separate
frames or reconstruct silences beyond the 150 ms idle limit. The demodulator does not
measure carrier frequency or duty cycle: captured RAW uses 38 kHz / 33%.
Offline decoding and a time-based waveform with zoom are available from Files.

## Protocols and files

`libraries/flipper-infrared/encoder_decoder` is verbatim GPL-3.0 Flipper code:
NEC, NECext, NEC42, NEC42ext, Samsung32, RC5, RC5X, RC6, SIRC, SIRC15,
SIRC20, Kaseikyo, RCA and Pioneer. Encoding retains the protocol's minimum
frame count, including SIRC's repeats. This describes codec coverage, not
verified reception range or carrier compatibility on AIR hardware.

Files live under `/sdcard/infrared/`:

- Capture saves standard Flipper `IR signals file`, version 1 `.ir` records.
- Files accepts multiple named parsed/RAW buttons in one `.ir`. Tap sends a
  button directly; **To a remote** saves the selected signal as its own file.
- Names, favorites and button associations are stored by the shared
  `subghz_library` metadata engine, in `infrared/library.tsv`. Its file header
  is `Aether SubGHz Library`; the index is separate from Sub-GHz's.
- Rename/remove operate on associations. Removing a button or remote preserves
  the `.ir` files. The metadata engine replaces the index atomically and
  recovers it from its FAT backup.

The parser validates each named block independently. A missing address/command
cannot be borrowed from the next button. Unknown protocols, non-finite duty
cycles, zero/oversized timings, duplicate fields and incomplete records fail
without yielding a partial signal. Saved filenames contain hex digits, never
FAT-invalid colons or user-controlled paths.

## Universal remotes

The four upstream libraries live on the card under
`/sdcard/infrared/universals/{tv,audio,projector,ac}.ir`. The firmware does not
carry them (they are about 588 KB of a slot with little to spare): when any is
missing, Universals shows a card that offers to download them, and each missing
device is marked **Not downloaded**. Portrait places the card above the device
list; landscape shows it in the right pane while a download runs or fails, or
when the selected device is missing.

Each file is fetched from `raw.githubusercontent.com` at the commit
`libraries/flipper-infrared/UPSTREAM.md` pins, never from a branch.
`tools/gen-infrared-assets.py` records each file's size and SHA-256 from the
vendored copy at build time, and the download is renamed into place only when
both match. `components/os_fetch` does the transfer (redirects, `.part` file,
size and hash check, cancel). The download runs in its own task, not the IR
worker, so capture and sending stay responsive, and each library is usable as
soon as it lands. Cancel returns to **Not downloaded** and keeps what already
arrived. A failure names its cause: no network, the server, a mismatching file,
or the card. The card also says the files can be copied by hand.

Files already on the card are never replaced, so custom Flipper-compatible
libraries stay in use.

TV provides power, volume, mute and channels; audio also provides playback
controls. Projector provides power, volume and mute. Air conditioning provides
off, strong/soft cool, strong/soft heat and dry. A generic input-selector or
temperature-specific 24 °C command is not invented where upstream has none.
Coverage depends on the library and fitted hardware.

Choose an order to try its matching records sequentially. The display identifies
the **currently attempted code**; the service separately counts completed
transmissions. Pause/Stop cancel ongoing work; **It responded** selects the
currently attempted record, including a long RAW order that was cancelled after
the appliance responded. Cancellation before a new attempt retains the previous
code. Test it again or save it as a normal
remote button. Response is confirmed by the user; AIR does not infer it from
the appliance.

## Updating Flipper

Run `tools/vendor-flipper-infrared.sh` to update from upstream `dev`, or pass
a branch, tag or commit. It replaces only the vendored encoder/decoder and four
assets, copies the GPL license and records the commit in `UPSTREAM.md`.
ESP-IDF adaptation stays in `components/infrared`, `svc_infrared` and `board`.

The build regenerates the pinned manifest (URL commit, sizes, SHA-256) from
the vendored assets and `UPSTREAM.md`, so a sync moves both together. Libraries
already on a card are deliberately preserved: delete the four default `.ir`
files from `infrared/universals` and download again to get the new ones. Run
the independent tests after a sync and review changed upstream counts.

## Validation

`python3 test/host/run_infrared.py` checks an independent NEC wire vector from
LILYGO's timing constants (including RX quantization), literal long-space RMT
packing words, exact Flipper record fields, malformed-block rejection
and all records in the pinned universal libraries.

`python3 test/host/run_infrared_ui.py --shots /tmp/ir-shots` exercises production
callbacks and the service with isolated cards: capture, RAW, grouped buttons,
rotation while naming, persistence, multi-button files, offline decoding and
universal pause/selection/save. It starts each pass with no universal libraries
and downloads them from a local server through the simulator's real HTTP
client: offline, a same-size file with one bit flipped (rejected, nothing left
behind), a throttled download that is cancelled, then a complete one compared
byte for byte with the vendored files. It runs portrait/landscape on TFT and AMOLED,
checks closing with a queued burst of transmissions,
audits touch/scroll/text geometry and checks every translation in all three UI
font sizes. Only physical RMT is simulated, and no frame appears without a
test injection.

AIR range, polarity on the fitted receiver, long AC frames, DMA reception,
carrier accuracy and actual appliance response still require an AIR board.
Status is maintained in [ROADMAP](../ROADMAP.md).
