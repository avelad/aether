# Walkie Talkie — PMR446 on the LR2021

**Status: built, simulator-checked, not yet validated on air.** The measured facts are
the transmit probe (§2). The signal engine has host tests (`test/host/test_walkie_engine.c`);
the UI passes the font audit and the smoke sweep on both panels and orientations. What
shipped differs from the first design in one way: **CTCSS only, no DCS** — there are no
independently verified DCS known-answer vectors yet, and the rules say not to ship a
code we can only round-trip against ourselves. The status marker lives in
[ROADMAP](../ROADMAP.md) (section K).

A push-to-talk voice app for the licence-free PMR446 band, compatible with ordinary
analogue walkie-talkies: 16 channels, CTCSS and DCS codes. It runs on the **LR2021** of
the T-Display-P4 **V1** (the only board with an Aether audio path) and borrows that
chip the way Espectro does ([ESPECTRO §8.3](ESPECTRO.md#83-meshtastics-radio-is-lent)).
The CC1101 cannot do it: it has no analogue audio path and its FIFO/format limits make
a 2.5 kHz-deviation voice link impractical.

## 1. The band

- 16 analogue channels: `f(n) = 446.00625 + (n − 1) × 12.5 kHz`, n = 1…16
  (446.00625 – 446.09375 MHz). Channel 7 = 446.08125 MHz.
- Narrow FM, 12.5 kHz spacing, maximum deviation ±2.5 kHz.
- Licence-free, 500 mW ERP at most. The LR2021 shares Meshtastic's antenna path, so the
  internal or an external antenna can be used.
- **CTCSS**: 38 sub-audible tones, 01 = 67.0 Hz … 38 = 250.3 Hz. Tone `n` and its
  frequency are listed in the code picker; the table lives in one array shared by the
  decoder, the encoder and the UI.
- **DCS**: a 23-bit Golay word at 134.4 bit/s, normal or inverted polarity, the
  standard set of 83 codes. The vectors for the host test must come from an
  independent reference (not from our own encoder) — not yet gathered.
- Channels 17–32 (dPMR, digital) are out of scope.

A walkie "hears" us when carrier, deviation and sub-audible code match. Code 0 /
"Off" opens on carrier alone; that is also the receive monitor.

## 2. What was measured (TX probe, V1 + LR2021, 2026-10-21)

A temporary component (removed the same session) drove the LR2021's sub-GHz LF PA in
GFSK at 446.08125 MHz: 100 kbit/s, ±2.5 kHz, Gaussian BT 1.0, implicit-length packet
of 50 000 bytes (4 s). The payload was a second-order sigma-delta 1-bit stream of a
67.0 Hz CTCSS tone plus 1 kHz beeps, pushed through the 256-byte TX FIFO and refilled
every tick (~1 ms).

- Six bursts at −5 / 3 / 9 dBm: all `sent = 50000/50000`, 4001 ms on air, **no FIFO
  underflow**, minimum FIFO level 242 of 256 — plenty of margin, higher bit rates look
  possible.
- A real walkie on channel 7 / CTCSS 01 **played the beeps**.

**Not measured** (all owed before the app claims anything):

- Which power step was audible, and whether the squelch needed the CTCSS or only the
  carrier.
- Actual deviation accuracy.
- Voice intelligibility and noise — simulation gave ~18 dB tone/noise for the
  sigma-delta stream.
- Harmonics and efficiency at 446 MHz: the V1 antenna is matched for 868/915 and the
  second harmonic (892 MHz) has not been looked at. **The real ERP is unknown**, so no
  power level is named in mW until it is measured.
- The gap between chained packets (§4).
- The ES8311 capture ↔ playback switch time at the PTT edge.

## 3. Receive chain

1. LR2021 raw I/Q stream at 125 kS/s, passband ≈ ±40 kHz
   ([SUBGHZ §8](SUBGHZ.md), [ESPECTRO §8](ESPECTRO.md#8-the-lr2021)). The stream task
   runs on core 1 at priority 1 on that core's idle time; its idle task must leave the
   watchdog.
2. Fixed front-end gain, then a software **FM discriminator** (phase difference of
   successive samples) with AGC.
3. Decimate to a 16 kHz audio rate; de-emphasis only if listening shows it is needed.
4. **Squelch** from received power, with a hang time.
5. **Sub-audio** branch: low-pass < 300 Hz, Goertzel on the 38 CTCSS tones (or a DCS
   correlator); the voice branch is high-passed at 300 Hz so the tone is not heard.
6. Speaker through the ES8311 (`board_audio_play_*`).

The UI reads state through an `lv_timer`; no task above LVGL's priority takes
`os_ui_lock()` ([AGENTS.md](../../AGENTS.md) landmines).

## 4. Transmit chain

Mic (ES8311, 16 kHz) → high-pass 300 Hz → pre-emphasis → limiter → add CTCSS/DCS
(~0.12 of full scale) → second-order sigma-delta (input kept ≲ 0.9 so it stays stable) →
GFSK FIFO. This is the path the probe proved.

**One packet is at most 65 535 bytes = 5.2 s at 100 kbit/s**, so a long transmission is
a chain of packets. The gap between them (PA ramp 48 µs + 16-bit preamble + 8-bit sync
+ SPI latency, ~0.3 ms plus software) has **not been measured**; the receiver's squelch
hang time should hide it. Ideas to test, none verified: keep the synthesizer locked by
falling back to an `rx_tx` mode between packets, and shorten or drop the preamble.

Capture and playback share one I2S channel and cannot run together, which is
half-duplex and fits push-to-talk. A time-out (default 1 min) ends a stuck
transmission.

## 5. The radio is lent

While the app is open it owns the LR2021 and **Meshtastic is paused**; it resumes when
the app is left. This is the same lending Espectro uses, and the screen says it
(status bar "Mesh paused") — frames addressed to the node are not heard meanwhile.

## 6. The screens

Mockups are kept out of the repo; this is what they show. V1 TFT, 1 dp = 2 px, touch
targets ≥ 96 px.

- **Main**, portrait: a channel stepper (◀ number ▶, frequency under it); a **Code**
  chip (`CTCSS 01 · 67.0 Hz`) and a **Squelch** chip; a status card (Listening /
  Receiving / Transmitting) with an S-meter and the squelch marker, dBm, last-heard or
  elapsed time; a volume slider; and one large **Hold to talk** button. While
  transmitting the button turns red and the card shows a deviation meter and the
  time-out.
- **Channel sheet**: 4 × 4 grid, frequency under each number.
- **Code sheet**: Off / CTCSS / DCS; a *Heard now* row with **Use it**, which adopts
  the code detected on the channel (how to match an unknown group); the tone list.
- **Options sheet**: transmit power, squelch level, talk button (hold or tap to latch),
  roger beep, time-out.
- **First open**: the notice of §7.
- **Landscape**: the talk button sits in the right half, under the thumb.

## 7. Regulatory notice

PMR446 is licence-free, so the app does not ask before every transmission (Sub-GHz
does). It shows a **one-time notice**, remembered in NVS: licence-free band, analogue
FM, ≤ 500 mW ERP, Meshtastic pauses, use it only where PMR446 is
legal. Power steps (Low / Medium / High, default Low) are named in mW only after §2's
missing measurements.

## 8. The gate

Hidden unless the LR2021 and the audio path are present (`.present`, like Espectro).
That means V1 only today; V2 and AIR have an ES8389 without an Aether audio path. New
component `components/app_walkie`, id `walkie`, registered in `main/app_main.c`,
`main/CMakeLists.txt` and `sim/main_sim.c`. The icon is a new glyph (candidate Material
Symbols `walkie_talkie`; check the font, [APP-PATTERN §3](../APP-PATTERN.md)). The
simulator needs a fake radio/audio (`AETHER_SIM_LORA=lr2021`) to validate the UI.

## 9. Out of scope for v1

Scanning, VOX, dPMR channels, V2/AIR, the CC1101 and a physical PTT key (the keyboard
accessory has none planned). Open to decide: hold vs latch as the default.

## 10. As built

- `components/walkie_engine`: FM discriminator, CTCSS detect/generate, squelch, TX
  modulation; pure C with host tests.
- `components/board/board_walkie.cpp` (`board_walkie.h`): lends the LR2021 and runs the
  I/Q receive stream and the GFSK transmit chain; stubs elsewhere.
- `components/app_walkie`: `walkie_radio.c` (DSP, TX and mic tasks, PTT handshake with the
  mesh pause) and `app_walkie.c` (face, channel, code and options sheets, first-open
  notice). Settings persist in NVS namespace `walkie`.
- Simulator: `sim/walkie_sim.c` synthesises a keyed FM carrier with CTCSS 67.0 Hz;
  `AETHER_SIM_WALKIE=<s>` shifts its cycle so a shot can catch the receiving state.
- Transmit power steps are the chip's -5 / 3 / 9 dBm; the power on air is not measured.
- The CTCSS detector needs about 0.5 s to lock, so with a code set the first part of a
  word can be clipped. Unmeasured on a live signal.

## 11. Build order

1. Measurements of §2's "not measured" list, starting with ERP and the packet gap.
2. `board_walkie`: lend, GFSK TX chain, I/Q RX, behind a small C API.
3. DSP with host tests (known-answer CTCSS/DCS vectors from an independent source).
4. UI against the simulator's fake radio; six-language strings; fonts audit "0 bad".
5. Registration, then hardware validation against a real walkie both ways.
