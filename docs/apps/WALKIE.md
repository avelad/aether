# Walkie Talkie

**From the Store** · [Install Walkie Talkie](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

**Pauses:** [Meshtastic](MESHTASTIC.md)

Talks to ordinary analogue walkie-talkies on Europe's licence-free PMR446 band.

![Walkie Talkie in portrait](../images/apps/walkie-portrait.png)
![Walkie Talkie in landscape](../images/apps/walkie-landscape.png)

## What it does

- 16 channels and 121 codes, numbered as walkie-talkies do: 1–38 are CTCSS and
  39–121 are DCS.
- Hold to talk or tap to talk, with a time limit.
- Shows the code someone else is using on the channel, and adopts it with one
  tap.
- Squelch, a monitor button and a level meter.

## What each radio can do

V1 carries an SX1262 or an LR2021, depending on the model. V2 and the AIR carry
an LR2021.

| | LR2021 | SX1262 |
|---|---|---|
| **Talk and listen** | ✅ | ✅ |
| **CTCSS codes** | ✅ | ✅ |
| **DCS codes** | ✅ | ✅ |
| **Received sound** | Clean | Clean; noisier while a stronger radio talks on a channel close to yours |
| **With nobody talking** | Noise with the squelch open | Silence |

## Good to know

- No scanning, voice activation or digital channels.
- Try it with a few metres between the radios. Side by side, one overloads the
  other's receiver, and a code is then missed some of the times.
- DCS codes are sent and read in normal polarity. Some radios number their codes
  another way: compare the three digits, such as 023, and not the number.

## How it works

PMR446 on the LoRa radio.

A push-to-talk voice app for the licence-free PMR446 band, compatible with ordinary
analogue walkie-talkies: 16 channels, CTCSS and DCS codes. It runs on the
T-Display-P4's LoRa radio, the **LR2021** or V1's **SX1262**, and borrows that chip
the way Espectro does ([ESPECTRO §8.3](ESPECTRO.md#83-meshtastics-radio-is-lent)).
The CC1101 is not supported: it has no analogue audio path, though the chip can
carry PMR voice from board to board when its carrier is moved and its
discriminator read by hand.

**An external app.** Walkie is not in the firmware: it is built from `apps/walkie/`,
released on its own (tag `app-walkie-v<version>`) and installed by copying
`walkie.aeapp` from its release to `/apps/` on the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)). The radio and audio halves it calls,
`board_walkie.h`, stay in the firmware and are part of the app API.

**Status: validated on V1 hardware, with the LR2021 and the SX1262, and tried
against analogue PMR446 walkie-talkies on both.** The signal engine has host tests
(`test/host/test_walkie_engine.c`, `test_walkie_dcs.c`); the UI passes the font audit and the smoke sweep on both panels and orientations.

**DCS works both ways with a real walkie-talkie, on both radios.** Its words match
sdrtrunk's table and its receiver is tested on signals made from that table, on
the host and on V1's P4. V1 with the LR2021 hears code 39 (023) from an analogue
PMR446 radio, and that radio opens for V1's 39 every time. V1 with the
SX1262 talks with it on 39 both ways too. 45 (047, which is 023 upside down), 66
(172) and 121 (754) work as well.

## 1. The band

- 16 analogue channels: `f(n) = 446.00625 + (n − 1) × 12.5 kHz`, n = 1…16
  (446.00625 – 446.09375 MHz). Channel 7 = 446.08125 MHz.
- Narrow FM, 12.5 kHz spacing, maximum deviation ±2.5 kHz.
- Licence-free, 500 mW ERP at most. The LR2021 shares Meshtastic's antenna path, so the
  internal or an external antenna can be used.
- **CTCSS**: 38 sub-audible tones, 01 = 67.0 Hz … 38 = 250.3 Hz. Tone `n` and its
  frequency are listed in the code picker; the table lives in one array shared by the
  decoder, the encoder and the UI.
- **DCS**: a 23-bit Golay word repeated at 134.4 bit/s: nine code bits (three octal
  digits) and a fixed `100`, least significant bit first, then eleven check bits.
  A 1 is the upper deviation. The 83 codes are numbered 39 = 023 … 121 = 754.
- **Upside down, a DCS word is another code's**: 023 inverted is 047, and 82 of
  the 83 have such a partner in the list. A polarity mistake therefore shows the
  wrong code, not silence. The app offers no inverted codes for the same reason.
- Channels 17–32 (dPMR, digital) are out of scope.

A walkie hears us when carrier, deviation and sub-audible code match. Code 0 /
"Off" opens on carrier alone; that is also the receive monitor.

## 2. What was measured

**Transmit path, V1 + LR2021.** The LR2021's sub-GHz LF PA in GFSK at
446.08125 MHz: 100 kbit/s, ±2.5 kHz, Gaussian BT 1.0, implicit-length packet of
50 000 bytes (4 s). The payload was a second-order sigma-delta 1-bit stream of a
67.0 Hz CTCSS tone plus 1 kHz beeps, pushed through the 256-byte TX FIFO and refilled
every tick (~1 ms).

- Six bursts at −5 / 3 / 9 dBm: all `sent = 50000/50000`, 4001 ms on air, **no FIFO
  underflow**, minimum FIFO level 242 of 256 — enough margin for higher bit rates.
- A real walkie on channel 7 / CTCSS 01 **played the beeps**.

**The app, V1 + LR2021.** Validated on hardware and in the field against analogue
PMR446 walkie-talkies, in both directions.

**Not measured** (they need RF instruments this project does not have):

- Actual deviation accuracy.
- Harmonics and efficiency at 446 MHz: the V1 antenna is matched for 868/915 and the
  second harmonic (892 MHz) has not been looked at. **The real ERP is unknown**, so
  no power level is named in mW.

## 3. Receive chain

1. LR2021 raw I/Q stream at 125 kS/s, passband ≈ ±40 kHz, fixed gain G10
   ([SUBGHZ §8](SUBGHZ.md), [ESPECTRO §8](ESPECTRO.md#8-the-lr2021)).
2. **On the LR2021's own CPU** (entry 5 of `components/board/pram/radio.c`, the
   chain in `pram/fm_rx.h`): a third-order CIC 4:1 to 31.25 kS/s, a 15-tap
   channel filter (with the CIC −2 dB at 5 kHz, −23 dB at 9, −37 dB at 10), the
   in-channel power, a CORDIC discriminator and a [1 2 1] 2:1 to 15.625 kS/s of
   int16 audio in a 512-sample ring. A task on core 1 (`board_lora_fm.cpp`,
   priority 4) reads the ring and the power every 10 ms.
3. On the P4 (`walkie_rx_process_fm`): DC block, de-emphasis and resampling to
   the 16 kHz audio rate.
4. **Squelch** from the chip's in-channel power, with a hang time.
5. **Sub-audio** branch: low-pass < 300 Hz, Goertzel on the 38 CTCSS tones and the
   DCS correlator below; the voice branch is high-passed at 300 Hz so the code is
   not heard. A DCS code wins over a tone.
6. Speaker through the ES8311 (`board_audio_play_*`).

If the chip's program fails to start three times in a row, the board streams the
I/Q itself (`board_lora_iq`, a task on core 1 at priority 1 on that core's idle
time) and the P4 runs the whole chain: channel filter, discriminator with AGC and
decimation (`walkie_rx_process`). The host tests run both paths on the same
signals (`test/host/test_walkie_engine.c`): the chip's is equal or 0.4-1.9 dB
better in SNR, and both hold the voice level with the input clipped at full
scale.

Measured on V1 with the chip's path: 15,600 samples a second, none lost, the
chip's handler done 168 bytes into a 240-byte buffer, a poll holding the radio
2.1 ms in every 10, core 1 82 % free, and 43 ms a second of DSP on the P4,
the DCS receiver included. The I/Q path takes core 1 whole (it busy-polls the
FIFO) and 121 ms a second of P4 DSP without it. A real PMR446 walkie on channel 7
came through at −60 and −37 dBm, its whistle and CTCSS 01 heard, with the app open.

**The task that polls the chip keeps its stack out of LP RAM.** The chip's ring
holds 32.8 ms; with the stack in LP RAM a poll comes every ~39 ms, 15 % of the
samples are lost and no code is recognised, since every tone and bit arrives
faster than it is.

**DCS is correlated, not sliced.** The DC blocks on the way (20 Hz here, 6 Hz more
in the SX1262's reception on the filter's edge) take away the slow part of a word, whose harmonics start at
5.84 Hz, so its level wanders: on a simulated SX1262 a bit slicer reads 5 of the 83
codes even without noise. `walkie_dcs.c` takes the last two words, four samples a
bit, and scores them against every code, at every start, as those filters leave
it. It wants 0.72 of a perfect match twice, half a word apart; two different codes
reach 0.4 at most. On the host all 83 are read through both radios' receivers, with
voice and noise, in 0.43 s (0.51 at worst), and two minutes of voice and noise on
each give no DCS code.

The code detectors need about 0.5 s to lock, so with a code set the first part of
a word can be clipped.

The UI reads state through an `lv_timer`; no task above LVGL's priority takes
`os_ui_lock()` ([AGENTS.md](../../AGENTS.md) landmines).

## 4. Transmit chain

Mic (ES8311, 16 kHz) → high-pass 300 Hz → pre-emphasis → limiter → add the CTCSS
tone (0.12 of full scale, 300 Hz) or the DCS word (0.20, 500 Hz) → second-order
sigma-delta (input kept ≲ 0.9 so it stays stable) → GFSK FIFO.

At that DCS level an analogue PMR446 radio opens for code 39 every time, sent from
V1's LR2021.

The mic gain before the limiter is ×4 against an 18 dB ADC scale-up. V1's ES8311
captures at 30 dB, so V1 uses ×1: the same total gain, so the deviation tested
against analogue radios is unchanged.

**One packet is at most 65 535 bytes = 5.2 s at 100 kbit/s**, so a long transmission
is a chain of packets. The gap between them (PA ramp 48 µs + 16-bit preamble + 8-bit
sync + SPI latency, ~0.3 ms plus software) is hidden by the receiver's squelch hang
time.

A DCS transmission ends with 180 ms of its turn-off tone, 134.4 Hz, which closes
the other radio before the carrier goes.

Capture and playback share one I2S channel and cannot run together: half-duplex,
which fits push-to-talk. A time-out (default 1 min) ends a stuck transmission.
Transmit power steps are the chip's −5 / 3 / 9 dBm.

### On V1's SX1262

The chip has no FM demodulator, so `board_sx1262_fm.cpp` works another way and
hands the app the same FM16 samples.

- **Waiting for a carrier**, it looks at the level 2 ms in every 10 through the
  9.7 kHz filter. A level above the floor is read again at +3 to +9 kHz, which
  tells a carrier on this channel from noise or a neighbour. Between carriers it
  delivers silence: squelch 0 plays no noise.
- **Receive** is from the signs of I and Q (`sx1262_sign.c`, host test
  `test/host/test_sx1262_sign.c`). Register `0x0587` at `0xE4` puts a 16 MHz
  clock on BUSY and, on MISO, the sign of I while it is high and of Q while it
  is low: 125,000 of each a second behind the 58.6 kHz filter. The P4's parallel
  port samples both pins 2.5 million times a second into a ring in PSRAM
  (`sx1262_sign_cap.c`, 65 ms), a vote decides each sign, a mixer takes out the
  7.8 kHz the chip is tuned below the channel, and the rest is the LR2021's own
  receiver (`pram/fm_rx.h`).
- **The samples right after an edge of BUSY do not vote**: MISO follows it some
  nanoseconds late. Counting them costs 4 dB of SINAD.
- **The signs have no level**, and SPI cannot read while MISO carries them. Twice
  a second the pins go back to SPI for 0.2 ms: the level is read and the bus
  offered to whoever waits. The sound across it is a line between its ends. The
  carrier's end shows in the share of the power that is in the channel.
- **One bit follows the strongest signal in the filter**, from about 37 kHz below
  the channel to 21 above. When the level in the 58.6 kHz filter is more than
  3 dB over the channel's own, a neighbour is stronger, and reception is by slope
  detection instead (`sx1262_fm_dsp.c`, host test `test/host/test_sx1262_fm.c`):
  with the 9.7 kHz filter tuned 3-7 kHz above the carrier, deviation becomes
  level, and the P4 reads the RSSI 12,500 times a second.
- **Transmit** is a plain carrier moved by `SetRfFrequency` every 60 us, from
  the same 100 kbit/s stream, low-passed.
- **A timer's interrupt sends the commands of both** (`sx1262_paced.c`), writing the
  SPI peripheral's registers from internal RAM; tasks only fill or empty its
  ring, 60 ms ahead when sending. The SPI driver, called from a task, runs from
  PSRAM, which the display saturates: with the whole system up a command took
  up to 0.6 ms and the voice broke up. A radio change is only proven with the
  shell and the card app running.

The filter's loss against how far above the carrier it is tuned: 1.75 dB at
3 kHz, 6 at 5, 15.75 at 7, 40 at 9.

Measured on V1 receiving a V1 with an LR2021, the whole system running: a 1 kHz
tone at 1.5 kHz of deviation with CTCSS 01 under it.

| Reception | Level | SINAD | The tone reads |
|---|---|---|---|
| Signs of I and Q | -91 dBm | 22-23 dB (from 14 to 25 in its parts) | 1484 Hz |
| Signs of I and Q | -103 dBm | 18-20 dB (from 11 to 21 in its parts) | 1481 Hz |
| Filter's edge | -103 dBm | 8 dB | 920 Hz |

With Maps on screen it is the same: no block lost, and the screen's longest stall
is the one it has without the radio. The decoder takes 10 % of a core while
somebody talks. A carrier on the next channel stays silent, and Meshtastic
receives after the radio is given back. The choice of the filter's edge beside a
stronger neighbour is tried only by forcing it: **owed**, with two transmitters.

Sending, the card app open and its own talk button pressed, speech is understood
(STOI 0.84-0.92) and in-band SINAD is 14-21 dB.

With an analogue walkie-talkie set to CTCSS 01, the board is heard only when the
app sends that code. **Owed:** range, and that walkie-talkie heard through the
signs of I and Q.

## 5. The radio is lent

While the app is open it owns the LoRa radio and **Meshtastic is paused**; it resumes when
the app is left. This is the same lending Espectro uses. The app claims the chip
(`os_chip_claim`), so a running ADS-B receiver waits too, and the status bar shows
the Walkie in teal while it listens and red on air, with Meshtastic dimmed beside it;
a notification says what is paused. Frames addressed to the node are not heard
meanwhile.

## 6. The screens

V1 TFT, 1 dp = 2 px, touch targets ≥ 96 px.

- **Main**, portrait: a channel stepper (◀ number ▶, frequency under it); a **Code**
  chip (`CTCSS 01 · 67.0 Hz`) and a **Squelch** chip; a status card (Listening /
  Receiving / Transmitting) with an S-meter and the squelch marker, dBm, last-heard or
  elapsed time; and one large **Hold to talk** button. While
  transmitting the button turns red and the card shows a deviation meter and the
  time-out.
- **Channel sheet**: 4 × 4 grid, frequency under each number.
- **Code sheet**: a *Heard now* row with **Use it**, which adopts the code
  detected on the channel (how to match an unknown group); a CTCSS and a DCS tab,
  each a list headed by Off. It opens on the tab of the code in use.
- **Options sheet**: transmit power, squelch level, talk button (hold or tap to latch),
  roger beep, time-out.
- **First open**: the notice of §7.
- **Landscape**: the talk button sits in the right half, under the thumb.

## 7. Regulatory notice

PMR446 is licence-free, so the app does not ask before every transmission.
It shows a **one-time notice**, remembered on the card: licence-free band, analogue
FM, ≤ 500 mW ERP, Meshtastic pauses, use it only where PMR446 is legal. Power steps
are named Low / Medium / High (default Low), not in mW, because the ERP is not
measured.

## 8. The gate

Hidden unless the LoRa radio and the audio path are present (`"requires": ["walkie"]`
in its manifest, the capability `board_walkie_available()` answers):
V1 with either chip, V2 (ES8389) and the AIR (ES8390); V2/AIR are unverified on
hardware.

## 9. Code

- `apps/walkie/src/walkie_engine.c`: FM discriminator, CTCSS detect/generate,
  squelch, TX modulation; `walkie_dcs.c`: the DCS words and their receiver. Pure C
  with host tests.
- `components/board/board_walkie.cpp` (`board_walkie.h`): lends the LR2021, starts
  the chip's FM receiver (`board_lora_fm.cpp`, falling back to the I/Q stream) and
  runs the GFSK transmit chain; stubs elsewhere. The receiver hands the app
  `BOARD_WALKIE_RX_FM16` audio or `BOARD_WALKIE_RX_IQ16` pairs.
- `components/board/board_sx1262_fm.cpp`: the SX1262 behind the same interface;
  `sx1262_sign.c` is the receiver from the signs of I and Q and
  `sx1262_sign_cap.c` their capture, `sx1262_fm_dsp.c` the arithmetic of the
  filter's edge and of sending, `sx1262_paced.c` the interrupt that talks to the
  chip, `board_sx1262_spi.cpp` its two commands through the SPI driver.
- `components/board/pram/fm_rx.h`: the chip's half of the receive chain, built
  into `radio.bin` (`pram/build.sh`) and by the host tests.
- `apps/walkie/src`: `walkie_radio.c` (DSP, TX and mic tasks, PTT handshake with
  the mesh pause) and `walkie.c` (face, channel, code and options sheets,
  first-open notice); its strings are `apps/walkie/i18n`, its tile
  `manifest.json` and `icon.png`. Settings and the notice persist on the card in
  `/sdcard/appdata/walkie/settings` (`os_appdata.h`, 11 bytes: a version, then
  one byte a field); settings an earlier Walkie left in NVS namespace `walkie`
  are moved there on first open and erased once the file reads back.
- As an ELF it is 47.5 KB with 133 imports, in API 2.0; on V1 it loads from
  the card in 78–82 ms, and opening and closing it three times left the internal
  heap where it was, with nothing for the loader to release.
- Simulator: the app is built as a host `app.so` onto a card
  (`tools/docs/shoot-apps.sh` does it for the screenshots); `sim/walkie_sim.c` synthesises a keyed FM carrier with CTCSS 67.0 Hz
  and runs `fm_rx.h` on it, as the chip does; `AETHER_SIM_WALKIE=<s>` shifts its
  cycle so a shot can catch the receiving state, `AETHER_SIM_WALKIE_DCS=1` sends
  DCS 023 instead, and `AETHER_SIM_WALKIE_IQ=1`
  delivers I/Q pairs instead, as the fallback does.

## 10. Out of scope

Scanning, VOX, dPMR channels, the CC1101 and a physical PTT key (the keyboard
accessory has none).
