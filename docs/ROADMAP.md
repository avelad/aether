# Aether — Roadmap

> **The board is here, and the firmware runs on it** (2026-08-17).
> `docs/BOARD-BRINGUP.md` §0 records what it answered on first boot.
> Its remaining items are still the day-one list: what to measure, in what
> order, and what would count as a failure. One of them can still invalidate a
> design decision already in this file — the SKY13453 antenna question. The
> other, whether screen-off cuts the backlight, turned out not to apply: this
> board is the AMOLED, and the panel is the light.

Phased delivery plan, and **the single source of what is finished and what is
not**. If this file and any other disagree, this one is right and the other is
stale.

Design lives in [ARCHITECTURE.md](ARCHITECTURE.md); what each app is and cannot
do is [APPS.md](APPS.md); how to build one is [APP-PATTERN.md](APP-PATTERN.md).
The long analyses linked from the phases below carry the *reasoning* — why one
C6 binary, why credentials never live on the co-processor — and deliberately no
longer carry status, because two places that state it end up contradicting each
other.

Legend: 🟢 low risk · 🟡 medium · 🟠 high (large scope) · ⚙️ needs **external** test gear beyond
the board itself (a drone/Remote ID transmitter, a Meshtastic node, a GPS signal).

---

## The fact that reframes everything below

**This repository now boots on the board — and that is all it has been seen to
do.** On 2026-08-17 the firmware was flashed to a T-Display-P4 and came up:
driver init, all peripherals reporting ready, LVGL running at 568×1232, the
fuel gauge reading, the screen-off timeout firing on schedule, and 100 s of
idle without a watchdog. `docs/BOARD-BRINGUP.md` §0 has the full first-boot
record.

**Every ✅ below is still a caveat, just a smaller one.** A tick means *built,
and verified as far as the tooling allows*: host tests where the logic is pure,
screenshots where the question is visual, the Mac's own radios where the
question is a real advertisement — and now, for the boot path only, a board.
Nobody has yet driven an app through a real touchscreen, sent a LoRa packet,
recorded audio, or taken a photograph on this hardware.

Getting there took two fixes that no amount of host testing could have found:
the board carries **pre-production rev v1.0 silicon**, whose internal SRAM is
split in two and could not hold our static tables, and it is the **AMOLED**
variant, which was being reported as having a broken backlight it does not
have.

Five hardware assumptions are load-bearing and unverified. They are listed in
Phase 7.

---

## Status at a glance

| Phase | State | What is missing |
|---|---|---|
| 0 · Bring-up | 🟡 partial | Everything hardware-gated; the build skeleton is done |
| 1 · OS shell | ✅ done | — |
| 2 · Apps (Compass, Camera, Recorder, Music, Files) | ✅ done | Camera and Recorder unproven without hardware |
| 3a · GPS + GPS Info | ✅ done | — |
| 3b · Offline map | ✅ done | — |
| 4 · Online maps | ✅ done | — |
| B1–B4 · Pre-Phase-5 blockers | ✅ done | — |
| 5 · Remote ID + C6 | 🟠 **half** | The whole co-processor half — see below |
| 6 · Meshtastic | 🟡 **M3 and M4 await field checks** | Colour emoji OS-wide; protocol stack, configuration, app and Maps layer built. **M2 verified against a T-Deck Plus**: channel traffic and PKC direct messages both ways. **LoRa runs on V1 (SX1262) only** — V2's LR2021 and the AIR's LR1121 have no driver backend. TX is always at the PA ceiling (22 dBm; the unapplied power slider was removed). The airtime budget is enforced and shown in Settings › Meshtastic › Radio, with channel use. Position broadcasting and bounded direct-message retries pass simulator tests; verify them against stock radio peers — [PHASE6-MESHTASTIC.md](PHASE6-MESHTASTIC.md) |
| 6v2 · Meshtastic v2 | 🟠 **PKC, sparse channels, device metrics, QR frequencies, traceroute and waypoints built** | PKC direct messages work. Sparse channel slots retain their on-air identities. Device metrics include battery, voltage, Channel Util and Air Util TX; our measured values broadcast every 30 minutes. Full QR links preserve explicit frequency. Favourites, traceroute, quoted replies and reactions are built. Waypoints (shared map pins: Maps layer, long-press to set one, Pins tab, editor, notifications, and sending one sealed to a direct chat) and distance/bearing to nodes are built and pass the simulator suite, but have never been on the air. Position broadcast, telemetry, replies/reactions, waypoints and direct-message retries await field checks. |
| 7 · Hardware integration | ⛔ cannot start | The board |
| 8 · AIR target | 🟠 **it compiles again, and that is all it is** | `board.cpp` had drifted: it was calling the base board's parts on a board that has none of them — an ES8311 where there is an ES8389, a PT4103 backlight where there is an SY7200A, an ICM-20948 where there is a BHI260AP and a QMC6310N. Fixed, plus a real bug the break was hiding: the AIR was declared an AMOLED when its HI8561 is a TFT with a backlight, which would have sent every brightness change down the DCS path. **The C5 co-processor image builds** — same tree, `esp32c5` as the target, 5 GHz in the channel sweep and the band reported rather than assumed. Since 2026-09-30 the BHI260AP (accelerometer + gyroscope) and the QMC6310N are wired too, on LILYGO's axis table. **None of it is verified: there is no AIR board here** |
| 9 · V2 target | 🟠 **it builds, and it now carries what V2 actually has** | New, 2026-09-14. `lilygo_device_driver` 2.3.0 added a second revision of the base board under the same device choice. **2026-09-23: V2 has more than 2.3.0 let on** — the keyboard accessory (so NFC, Sub-GHz and the 2.4 GHz scan), both panels, a BHI260AP + QMC6309 and a power key on GPIO 11. All of it is wired now. `build_t_display_p4_v2/aether.bin`, 4.73 MB, 21 % of the 6 MB app partition free (the NFC and sub-GHz stacks came with the accessory). **No V2 board exists here and nothing is verified.** See Phase 9 below |
| C1 · Generate QR | ✅ done | — |
| C2 · Read QR | ✅ **done** | 164 of 165 corpus images through the RGB565 path. Gallery and camera preview both read |
| C3 · Contacts | ✅ **done** | vCard 2.1/3.0/4.0 in, 3.0 out, unmodelled properties survive. MECARD to share |
| C4 · Calendar events | ✅ **done** | iCalendar in and out, an RRULE subset that refuses to guess, reminders, birthdays from Contacts |
| U1 · Updates from the card | 🟡 **built; the simulator and all three P4 builds pass, no board has run it** | The Updates app ([UPDATES.md](UPDATES.md)) installs the system, the co-processor, or both from `/update` on the microSD, identifying each file by its header (`fw_image`, host-tested against the real `dist/` images) and never by its name. The system goes into the other OTA slot with **rollback on**; the next boot confirms it and pushes the carried co-processor under the `os_busy` curtain. Settings › Network › Co-processor is gone. `npm run build` and the web flasher produce the card files. **Unproven on hardware:** the write time for 4.8 MB, a real rollback, and the chip-revision read. **Rollback reaches a board only with its next full USB flash** (the bootloader is not updated over the air). Internet is drawn as a source and not built |

### Phase 5 in detail — the only phase that is genuinely half-built

The P4 side is done. The co-processor now runs our firmware and can be updated
over the link; what it does not do yet is sniff.

| Piece | State |
|---|---|
| `odid` (vendored libopendroneid + container) | ✅ host-tested, ASan-clean |
| `rid_table` — dedup, ageing, track, UAS-ID keying | ✅ host-tested |
| `scan_table`, `scan_metrics`, `ble_adv` | ✅ host-tested |
| `app_remoteid` — list, live detail, map overlay | ✅ built |
| New-aircraft notification | ✅ built, fires with the app closed |
| Radio policy — five toggles, C6 exclusion, airplane mode, app gating | ✅ built. The exclusion is about the **station** (esp-hosted), not about listening: with Remote ID on, the survey and the device list are both alive — [analysis](PHASE5-ANALYSIS.md) §14 |
| `svc_trackers` — unwanted-tracker watch | ✅ host-tested |
| Settings' Wi-Fi network list and info screen | ✅ built |
| **`rid_link`** — COBS + CRC16 over SDIO | 🟢 **speaking over real SDIO, both ways.** Framing host-tested and ASan-clean; the binding is `components/coproc` (P4) against `coproc/firmware/link.c` (C6), one codec shared by symlink. **Left: the observation body layouts** — the request/response class is in use, the sniffer's is not |
| **`coproc/firmware`** — ONE tree built for C6 or C5 | 🟢 **listening on both ears, by turns, and it updates itself.** Link, OTA receiver, boot mode negotiation, a BLE observer forwarding deduplicated raw advertisements, and Wi-Fi capture for the survey and for Remote ID on **both** its Wi-Fi carriers, Beacon and NAN. **The P4 carries this image and pushes it** (`os_update_boot()`, `components/os_update`): it compares the `app_elf_sha256` in the image it holds against `RID_LINK_REQ_APP_SHA` from the far chip and, when they differ, borrows the link and installs — measured at 965 KB in 1.9 s, then a power cycle into the other slot. The card-and-Install route in `coproc/README.md` still works and is no longer the only one. Its log reaches the P4 over the link, which is the only console it has. 887 KB against 1.875 MB slots — the default 1 MB layout did not fit once Wi-Fi linked, and re-partitioning cost the one manual flash a partition table always costs. The chip is a build target, not a fork — see [ARCHITECTURE §11](ARCHITECTURE.md) |
| **Remote ID over Wi-Fi NAN** | 🟢 **built.** Left out of the first Wi-Fi build because a NAN service discovery frame buries the container three envelopes deep and guessing at the offsets would have filed arbitrary bytes as an aircraft. The offsets do not have to be guessed: `odid_from_wifi_nan()` reads them the way the reference implementation's transmitter writes them, sits in `odid_container` beside the BLE and Beacon unwrappers, and is host-tested against the same hostile input. The subtype filter was the other half — a NAN frame is an Action frame, and the capture only ever looked at Beacons |
| **One radio, two ears** ([analysis](PHASE5-ANALYSIS.md) §8.1c) | 🟢 **measured and scheduled.** They cannot listen together: with a BLE scan running the coexistence arbiter gave the Wi-Fi capture **0 frames in 25 s**, and ~20 a second the instant the scan was cancelled. So the co-processor takes turns — 6 s BLE, 4 s Wi-Fi — and `MODE_SET` carries which ears the P4 actually wants, so an app nobody is reading does not cost the other one its share. On the board: 19–20 networks and 43 BLE devices alive at the same time, with an aircraft in the table throughout |
| **Wi-Fi survey over the link** | 🟢 **proven on hardware.** Beacons and Probe Responses parsed on the co-processor — SSID, channel, width, PHY, and the strongest AKM rather than the first — because the P4 has no Beacon parser and a Beacon is hundreds of bytes where an advertisement is thirty. Measured: 966 frames handed over, 544 forwarded, 188 refused by the dedupe in 110 s. **It is not gated on the Wi-Fi toggle**: that toggle means the station, and gating the survey on it left the app permanently empty whenever Remote ID was on |
| **Boot-time mode negotiation** ([analysis](PHASE5-ANALYSIS.md) §1.1) | 🟢 **built.** The co-processor boots with no radio running and is told; no strapping pin, no state on the C6, no reboot to switch |
| **BLE observation over the link** | 🟢 **proven on hardware, and in `svc_scan`.** Extended discovery, legacy and Coded PHY, passive. Measured: 59 sightings forwarded against 702 discarded by the dedupe in ten seconds, and the P4's frame count matched the co-processor's own. Sightings land in the same `scan_*_observe()` calls the host feed uses, so the tables cannot tell where they came from |
| **Wi-Fi passwords moved to NVS** | 🟡 **moved, still not encrypted, and the eFuse decision is deferred.** §1.1 decided they would live in NVS; `net_creds` put them in a LittleFS file, so "turn on NVS encryption" would not have protected them. They are in NVS now — one blob of the same text, the format and its host tests untouched — which is the half of the debt that can be paid without burning anything. A device that has the old file gets it read once, written to NVS and deleted. **The eFuse is the open question**: the HMAC scheme costs one key block of six and leaves cable flashing exactly as it is; the flash-encryption scheme in Release mode ends cable flashing permanently. [PHASE5-WIFI-JOIN §1.3](PHASE5-WIFI-JOIN.md) has the four options and the two that only look like options |
| **The battery screen is alive, and says what it costs** | 🟢 **on the board.** It was drawn once on entry and then sat there, showing a figure from thirty seconds ago about a thing that moves. Every value is now a label rewritten on a one-second timer, and the gauge answers far more than a percentage: draw (mA), power, voltage, temperature, and capacity now against capacity when new. The draw is the one that earns its place — switching a radio on moves it by a couple of hundred milliamps, and no other screen on this device can say what a feature costs. MEASURED against the pack: 4.10 V, 39.7 °C, 970 of 1 000 mAh. The current reads 0 on a cable at 97 %, which is what a terminated charge looks like; **left: watch it on battery**. The direction comes from the status flags rather than the sign of the register — TI's datasheet and cpp_bus_driver's header disagree about which way is discharge, so the reading is a magnitude and the flags say the rest |
| **The status bar tells charging from plugged-in** | 🟡 **battery, charging and full-on-cable seen on two V1s; the switch-off fix is measured and flashed but not yet looked at, and the charge-terminated-at-95 % rule is inferred.** It was one battery outline, always drawn full, with the state in its colour, and charging and "full on a cable" were the same blue. Now the glyph says where the power comes from: bars for the level on battery (green / amber < 35 % / red < 15 %), a bolt while charging, a green plug when full on a cable, and a blue plug with no percentage when the battery is not connected. TWO GAUGE FACTS UNDER IT, both measured or read, not assumed: BatteryStatus() [DSG] is clear in CHARGE *and* in RELAX (TI SLUUBD4A §1.1.11), so `charging` now needs ≥ 40 mA — a magnitude, so the disputed sign stays out of it; and **the battery switch is invisible to BATTPRES** — switched off with USB in, BATTPRES stays set, SOC freezes and 0–9 mA flows (560 mA the moment it is switched back on). A cable in, nothing going in and below 95 % is therefore reported as "battery disconnected" after 5 s; at or above 95 % it is a finished charge, because the LGS4056H terminates before the gauge sets FC (seen idle at 97 %). CHGINH is not used: the gauge runs on its INTERNAL temperature, which is its own die heating under charge (38→46 °C in 30 s), and the charger ignored the flag at 45 °C. The Settings "Temperatura" row is that die, not the cell. Settings → Power & battery gains a Power source row and a "External only · Battery disconnected" screen. **Left: the keyboard's 2×21700 pack is on hold** — the keyboard carries no gauge, charger or ADC tap, and whether it feeds VBUS or VBAT decides if a configurable capacity means anything; asked upstream in [Xinyuan-LilyGO/T-Display-P4#32](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/32). V2/AIR (AXP517) still report no battery through `board_battery_read`. |
| **A permission an app can ASK for** | 🟢 **built, and Maps is the case.** `os_app_t` had one kind of gate: dimmed tile, refuses to open, sent Home if it goes off underneath. Maps carried `.needs_gps` and so refused to open a map that works — it draws tiles from the card, pans under a finger and plots the aircraft Remote ID hears, none of which is a position of its own. `.wants_gps` opens either way and hands the explaining to the app: an amber chip in the corner while the receiver is off, the locate button visible-but-dimmed, and a sheet on either that switches it on. The test for which kind to use, and what an app owes in exchange for opening, is in [APP-PATTERN §gates](APP-PATTERN.md) |
| **The keyboard types, and turns the screen** | 🟡 **on the board, unverified under fingers.** The matrix is drained on a 20 ms LVGL timer and typed into the SAME field the drawn keyboard is bound to — one answer to "what has focus", not two. Shift, Caps and Fn are resolved in `board_read_key()` so no caller keeps its own copy of that state; the second legend on a key is a different character, not a capital, so Fn skips the case pass. The **logo key goes Home and the microphone key opens the Recorder**, handed to os_core through a callback because os_core already requires os_input. Which keyboards are allowed is a setting — on-screen / physical only / both — enforced at `show_kb()`, the one place the drawn one goes up. And **the accessory turns the screen 90°**, through `os_ui_rotation_override()` rather than the stored angle, so unplugging gives back whatever the person had chosen; on by default, switchable, because a keyboard left on a desk is a reason to want it upright. Five defects came back from the first hand on it and are fixed: the keyboard's own backlight follows the screen off and on; a key counts as activity and wakes a dark screen while typing nothing (the idle clock only ever watched the touchscreen, so the display timed out mid-sentence); the cursor is drawn — the default theme was drawing none, so a focused empty field showed nothing at all; Backspace and the arrows auto-repeat when held; and Tab moves to the next field, which needed a group. **The group is now the truth about focus**, because a form arrives with its first field focused by LVGL while `lv_keyboard` is bound to nothing, and reading only the keyboard typed into a field that was visibly waiting. `--keys` in the simulator types on the physical keyboard (`\t` Tab, `\b` Backspace, `\B` held), which is what proved all of it. A second round from the board: **Tab did nothing** because `apply_key()` returned early when no field was focused — the one key whose job is to GIVE a field focus was behind that guard; **the lock screen takes the PIN from the number row**, through a key sink that claims every key while it is up (a lock that let the logo key reach Home would not be a lock); and **the camera's quarter-turn is not a constant** — 90 and 270 both make a portrait frame landscape and which lands upright flips with the canvas, which is why the preview came out upside down under the keyboard. **Left: a real hand on the keys; arrows moving focus between widgets rather than only within a field; and the camera at 180/270, which nobody has held** |
| **2.4 GHz spectrum (nRF24L01)** | 🟢 **shipped — and the antenna question is closed.** The app is `espectro`; the sweep is `board_nrf_scan.cpp` and the arithmetic `rfscan_acc` (host-tested). MEASURED on hardware 2026-09-22: the RF path works, proven by three fingerprints the environment supplied rather than a test rig — a Wi-Fi channel 1 hump over ch 8–20, the three BLE advertising spikes at ch 2/26/80, and **0.00 % above ch 86**, a hard edge at the top of the ISM band. Sweep rates **29.5 / 22.1 / 8.9 Hz** for the three cadences, all fitting ~229 µs of fixed cost per channel plus the dwell. **The RPD is one bit** (above −64 dBm, or not), so the app draws occupancy and never power, and a busy Wi-Fi channel measures **6.5 %** — the colour thresholds are calibrated on that and not on a guess |
| **The keyboard accessory is seen at all** | 🟢 **it comes up.** `has_keyboard` was read from `IsTca8418Ready()` without anything ever having initialised the expansion board, so it was a status flag nobody had set — MEASURED as `kbd=0` on a device with the keyboard plugged in. `InitKeyboardExpansion()` now runs at boot, and everything on the accessory answers: XL9555, TCA8418, the SY7200A behind the backlight, and the CC1101/nRF24/ST25R3916 that share it. **Detection is a GPIO, not a guess**: the accessory pulls the TCA8418 interrupt up and the mainboard pulls it down, so the line reads high only when something is attached — hot-plug is what the hardware was built for, and Settings › Keyboard polls it once a second. The backlight is a real PWM (LEDC timer 1, separate from the screen's timer 0), remembered in `os_power` because the level cannot live on a board that can be unplugged. **Left: detach detection — INT is also the TCA8418's active-low interrupt, so a low reading is "absent OR a key is waiting" once the matrix is running** |
| **Home fits the screen it is on** | 🟢 **measured both ways.** Home was 4 columns by 6 rows because that is what fits in portrait, and sideways it kept them: three rows of icons, two rows of names, and **the third row of names off the bottom of the screen**. The page has a vertical scroll for exactly that and it did not save it — a scroll you have to discover is not an answer to content that looks broken at rest. A page now holds what the page can SHOW: cell size is §2's touch floor, margins are §6's, and the rest is division against the measured pager. Portrait comes out 4×6 and nothing moved; landscape is 9×2 and the overflow becomes a second page, which the pager already carried. **And the rounded corners are the shell's problem, not each app's**: `make_view_root()` keeps content `OS_SAFE_CORNER` off both ends of the long axis when the display is turned, because Home hides the navigation bar and the bottom corners then have app content in them. The 20 px is a judgement made by looking, not a measurement — it is one constant, in os_metrics, for whoever measures the glass properly |
| **The keyboard's three LEDs are the OS's** | 🟢 **seen on the board (V1), all three modes.** They were three manual switches in Settings › Keyboard. Now `os_kbdled` drives them from its own task (25 ms, never the LVGL task — the XL9555 sits on the bit-banged bus shared with the key matrix and the CC1101's antenna switch), writing only on a change and backing off 1 s after a failed write. Settings offers a mode, with a colour legend under it: **Radio activity** (default) — green = NFC, red = Sub-GHz, orange = 2.4 GHz; solid while the chip listens, a 100 ms wink per event (card read, write finished, signal decoded; at most one per 500 ms, so a held remote flickers instead of going dark), 5 Hz blink while transmitting (Sub-GHz replay, NFC emulation), held ≥ 600 ms so a short replay is still visible. **Keyboard state** — green = Caps Lock, red = Fn held, orange = Alt held. **Off.** All three go dark with the screen, like the backlight. The radios expose `board_*_activity()` (state + a free-running event count) and `board_keyboard_modifiers()`; the policy is pure and host-tested (`test/host/test_kbdled_policy.c`). Checked on a V1 by hand: each radio's LED, the winks, the TX blink, the modifiers, and dark with the screen. |
| **NFC — read and store (Phase 1)** | 🟢 **reading real cards on the board.** MIFARE Classic and two public-transport cards read (the transport ones are NFC-B/V — a phone reads them too). Two bugs stood between "compiles" and "reads": `board_nfc.cpp` was compiling its AIR stub on the base board because `BOARD_IS_BASE` is file-local to `board.cpp`, so every call returned false; and once that was fixed only NFC-A came back, because the RFAL worker was ticked from the LVGL timer in 30 ms bursts and the anticollision of B/F/V died in the 20 ms gaps. It now runs on a **dedicated task calling the worker every 1 ms**, which is how LILYGO's own firmware drives it. The chip sleeps except inside the app. Antenna coupling is positional — the card must sit over the reader, as on a Flipper. **Was: unverified against a card.** Earlier Phase-1 shape:  The ST25R3916 is the same reader the Flipper Zero uses and it rides the keyboard expansion, so `app_nfc` is `needs_keyboard` — HIDDEN from Home, not dimmed, when the accessory is absent (a new `os_app_t` field, because the hardware is a board that is not plugged in, not a toggle somebody forgot). `board_nfc.c` wraps the vendored RFAL stack: discover across NFC-A/B/F/V and ST25TB, identify the type from SAK/ATQA, and dump T2T / NFC-V / ST25TB memory. The app is two segments — Read and Saved — matching the validated mockup for the Phase-1 scope (Emulate and Write are Phases 2–3, so their segments are absent rather than dead). The store is one `.anfc` file per card on the microSD, named by UID; the Saved list deletes with `os_swipe` (the swipe only offers, a second tap deletes). Crypto1-with-dictionary for MIFARE Classic is scoped for Phase 3. **Done: cards read on the board, stored, and reloaded.** |
| **NFC — write and emulate (Phase 2)** | 🟡 **built and flashed, sim-verified, awaiting a reader.** The two tabs stay Read and Saved; the actions live where the card is. On the Read result, beside Guardar, a card offers **Escribir** where its user memory is writable (T2T / NFC-V / ST25TB) and **Emular** when it is NFC-A. In Saved, each row carries the same one or two buttons per what its type supports, and tapping one loads that stored card and hands off to the very screens the read result uses. Write drives the RFAL poller block-writes (`rfalT2TPollerWrite` from page 4, NFC-V / ST25TB 4-byte blocks); Emulate now runs on Flipper's ported **listener** (`flipper_nfc_emu.c`), replacing the RFAL `rfalListen` path — NFC-A UID for any card (the ST25R3916 answers anticollision in hardware) and full **MIFARE Ultralight / NTAG** (the saved pages answer READ / FAST_READ / GET_VERSION). A MIFARE Classic emulates UID-only: its Crypto1 responses need custom-parity TX (`digital_signal`, not ported). Standard-parity FIFO TX means no `digital_signal` for the rest. The `.anfc` header is now `__attribute__((packed))` — an on-disk format cannot ride the compiler's alignment padding (it slipped two bytes before `dump_len` and put the field where no other tool would look). Read-result actions are pinned below a scroller so landscape never hides them. **MIFARE Classic write is done and verified on hardware (2026-09-16): restoring a saved Classic wrote 47/47 data blocks** on Flipper's transport (`flipper_mfc_write` → `mf_classic_poller_sync_write_block`), authenticating with the keys the read left in the dump's trailers; trailers and block 0 are never touched, so it cannot brick a sector (the "safe restore" scope). **Left: the RFAL T2T/NFC-V/ST25TB writes still await a real tag; the listener emulation is built + flashed and awaits a reader/phone.** See [FLIPPER-NFC-PORT.md](FLIPPER-NFC-PORT.md) (layer 4, listener). |
| **NFC — read a MIFARE Classic (Phase 3a)** | 🟢 **reading a real Classic on the board, on Flipper Zero's ported stack.** Our own RFAL software-Crypto1 transport reached `{nR}{aR}` but the tag NAK'd on a bit-framing detail we never pinned after ~15 bench cycles, so we pivoted: vendor Flipper's ST25R3916 + NFC stack verbatim (`libraries/flipper-nfc/`, same chip, both GPL-3) behind a thin ESP-IDF shim (`components/flipper_nfc/`), and drive the Classic read through Flipper's `mf_classic_poller_sync`. **Verified 2026-09-16: a MIFARE Classic 1K read back 16/16 sectors in ~5.5 s** (an NDEF/MAD card — key B `FFFFFFFFFFFF`, key A `A0A1A2A3A4A5`/`D3F7D3F7D3F7`). It runs Flipper's async Standard dictionary attack — one RF field session for the whole read, with Flipper's key-reuse (a found key is tried across the other sectors first); our `flipper_nfc_mfc.c` only answers the poller's key requests from the dictionary. The keys are Flipper's own curated ~2000-key dictionary (`mf_classic_dict.nfc`, vendored + embedded in flash, streamed to the poller); we no longer maintain a key list, and a user `keys.txt` on the microSD is still tried first. **Leer datos**, the per-sector sweep and the `.anfc` store are unchanged; only the transport moved from `components/crypto1`+RFAL to Flipper. The board hands the chip from RFAL to Flipper for the read and back (`mfc_task`: keep RFAL's SPI device, let Flipper take GPIO26's ISR, then `Deinit`+`Init` to restore RFAL). Three bugs the port surfaced and fixed: `mf_classic_poller_alloc` never initialised `state` (relied on zeroed malloc — carried as a vendor patch, `tools/flipper-nfc-patches/`); the `FuriThread` shim gave the worker a quarter of its stack (ESP-IDF `xTaskCreate` counts bytes, not words) → panic; and `furi_hal_nfc_get_irq` spun unbounded on a stuck IRQ line → system freeze. See [FLIPPER-NFC-PORT.md](FLIPPER-NFC-PORT.md) (layers 1–4). **Left:** the other protocols (Ultralight / DESFire / NFC-V read+write) ride the same port; **emulation now does too** — `flipper_nfc_emu.c` runs Flipper's listener for NFC-A UID + MIFARE Ultralight/NTAG (Phase 2). Key-recovery attacks (nested / darkside / hardnested) for unknown keys are Phase 3b. |
| **Sub-GHz (CC1101) — listen, record, replay, analyse** | 🟡 **the radio works and the files interchange; nothing has been decoded from the air yet.** The 300–928 MHz radio on the keyboard accessory, on Flipper Zero's ported sub-GHz stack (`libraries/flipper-subghz/`, verbatim + `tools/vendor-flipper-subghz.sh`). Their one STM32 file — TIM2 edge capture and TIM+DMA playback — is rewritten as **RMT**: `rmt_symbol_word_t` *is* a (level, duration) pair. **GDO0 is a real SoC pin (GPIO 25)**, the fact the whole thing rests on. **Phases 0, 1, 4 and 5 are done**; **2 and 3 are still open** — no replay has opened a gate and no decoder has named a protocol from the air, because the only target tested so far is rolling-code, which no replay can open. Phase 0/1 are closed on hardware: `CC1101 version 0x14`, `listening on 433919830 Hz`, and captured runs of a few hundred µs reaching the decoders. **Phase 4**: `.sub` is Flipper's own format, read and written for real — `lib/flipper_format` + `lib/toolbox/stream` vendored and built in `flipper_core` over a Storage shim on stdio, round-tripped by `test/host/test_subghz_sub.c` against the bytes Flipper's spec defines. A decode is serialised *when it decodes*, not when it is saved. **Phase 5**: a decoded key is re-encoded through `SubGhzTransmitter` instead of replayed as captured edges, so a `.sub` from a Flipper transmits here; and a **frequency analyser** sweeps a 28-channel band plan and ranks peaks, which answers the question that comes before every other one. **24 protocols**: 23 static-code families plus **Nice FloR-S**, which decodes from timings alone, so a rolling code is *named* and the app explains why it cannot be replayed. **Left: the Keeloq manufacturer keystore** (an AES file this build does not carry and could not ship) and `bin_raw`. `board_subghz.cpp` owns the rail, the three-way antenna path and the LILYGO SPI-device handoff — idle+sleep, **never** deinit. `app_subghz` is `needs_keyboard`, landscape-first, four segments. See [SUBGHZ-PORT.md](SUBGHZ-PORT.md) for the how and [SUBGHZ-ANALYSIS.md](SUBGHZ-ANALYSIS.md) for the why. |
| **Bluetooth beside a Wi-Fi station** | 🟡 **built, not yet proven on the air.** `RID_LINK_MODE_WIFI_STA` used to stop BOTH sniffers. Only the Wi-Fi one has to go — a survey hops channels, an association holds one — while BLE is a separate stack that `CONFIG_ESP_COEX_SW_COEXIST_ENABLE` schedules against Wi-Fi in slots. So the mode now honours the BLE ear in `want`, and `net_hosted` passes through whatever the Bluetooth toggle asks for, keeping it in step while the station is up. Per IDF's `coexist.rst` the arbitration only exists when both stacks are active: Wi-Fi IDLE hands the RF module to Bluetooth, and Wi-Fi CONNECTED + BLE CONNECTED is 50/50. **Left: a device joined to a network with the Bluetooth app still filling** |
| **The link carries an Ethernet frame** | 🟢 **measured, then raised, then measured again.** The question was whether this device can have Wi-Fi at all, since the P4 has no radio and every byte would cross the SDIO link. At the old 250-byte payload: **286 KB/s down, 849 KB/s up**, and the downward direction was limited by the PACKET rate (1,173 frames/s at 244 bytes, 1,443 at 64) rather than the byte rate — so every byte added to a frame was carried for nothing. The payload is 1536 now, an 802.3 frame plus this protocol's header, and the same measurement says **700 KB/s down (5.6 Mbit/s), 898 KB/s up**. A co-processor OTA is 186 KB/s, which is the C6's flash write and not the bus. Three things had to give: the length field was **eight bits**, so 1530 was silently written as 250 — caught by the host test on the first run; the framer's scratch buffer was a local, and at 1.5 KB it panicked the device on every boot until the caller started owning it; and the per-record maxima were derived from the frame size, which would have inflated every entry in the observation ring by a kilobyte to hold air |
| **A notification could skip a song** | 🟢 **fixed, and it was the notification sound's own fault.** There is one ES8311 and one I²S channel. `board_audio_play_start()` disables the channel to retune the clock and `board_audio_play_stop()` puts the codec to sleep — do either under a track and the music task goes on handing samples to a channel that is not running, which does not fail: it races through the file in silence and the player advances. `os_audio`'s own header had promised since the day it was written that "if the codec is busy the tone is skipped rather than fought over", and nothing checked. It checks now (`board_audio_play_open()`), an alarm is still allowed to take the codec, and `svc_alarms` asks the player to stop first so what it takes has already been given up |
| **The music transport row was off-centre** | 🟢 **fixed.** Stop was a sixth control bolted onto the left of a row that is a symmetry — skip, step, PLAY, step, skip — so the play button sat thirty pixels right of centre and disagreed with the mode row underneath, which is centred. Stop moved to the mode row, where it belongs: everything in the transport row moves the position within what is playing, and stop is not a position. And repeat-one fits inside its button now: `⟳1` was spilling out of both sides of a circle sized for one glyph, because the theme's default button padding was eating the whole budget — these are glyphs in the middle of circles, and the circle is the padding |
| **Notifications had no sound at all** | 🟢 **found and fixed.** Three ringer modes were offered in Settings and in the control centre, `os_audio_alert_start()` existed, and the only callers of it were the timer and the alarm clock — so "Sonido" and "Vibración" were the same setting for every notification this OS produces. Notifications now chirp once (`os_audio_notify()`: one burst of two, against the alarm's twelve, because a message is not something to be dealt with). And a **fourth mode**, which is only expressible now that the sound and the buzz ask the ringer separately: sound + vibration, sound only, vibration only, silent. The order the four are read in is not the order they are stored in, and never can be — the numbers are on disk |
| **The vendor tables, fetched by the device** | 🟢 **built and proven on hardware.** They used to be built by a Python tool on a laptop and pushed in by reading the whole flash partition back with esptool, adding two files with littlefs-python and writing it again — documented, working, and done exactly once. Settings › Fabricantes now downloads both registries, parses them and writes the same two files: measured on the board, **3,830,836 bytes of IEEE CSV → 40,081 manufacturers, 209,204 of SIG YAML → 4,024 companies**, in about ninety seconds over Ethernet. It says when it last ran, checks for a network before it starts four megabytes, and deletes on a deliberate second tap. **The Python tool is gone**: `tools/build-vendor-db.sh` compiles the SAME `vendor_build.c` the firmware runs, so the simulator is filled by the device's own code and two parsers cannot drift apart over IEEE's quoting rules. While both existed they were compared on the real registries and produced byte-identical files — which is how three genuine bugs were found: duplicate OUI assignments the device was filing twice, a name truncation that counted characters instead of bytes (so a Chinese vendor's name came out at 189 bytes into a 64-byte field), and a quote-stripper that removed the closing quote from four company names that legitimately contain one |
| **The internal heap had 963 bytes left** | 🟢 **found by measurement, fixed, measured again.** A Meshtastic message never left the device: the AES accelerator could not allocate 72 bytes of DMA descriptors. The cause was not Meshtastic — the DMA-capable internal heap was **208 KB of 224 KB allocated** across ~1350 small blocks, because `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384` sends everything under 16 KB to internal RAM and LVGL builds its whole object tree out of ~120-byte pieces. Setting it to 0 takes the free DMA-internal heap from 6.6 KB to **56 KB** and its minimum-ever from 963 bytes to 55 KB — **and halves LVGL's frame cost** (850 µs → 412 µs average, 16.3 ms → 11.5 ms worst), because the allocator had been walking three nearly-full heaps before failing over. The mesh task's stack went 8 KB → 12 KB in the same pass: its reported headroom was 648 bytes, and it had been measured before the task had ever sealed a direct message |
| **The install curtain** | 🟢 **built.** A co-processor firmware write is the one thing in this OS that must not be interrupted, and it used to be a progress bar on a screen a back gesture could leave. `os_busy` covers the panel from the top layer: it outlives the screen that started it, swallows every touch, refuses the power menu and holds the screen awake, and it says in six languages what happens if the power goes. Verified in the simulator — taps on the back rail during a write do nothing, and the curtain lowers by itself when the slot has flipped |
| **Updating the co-processor from the P4** | 🟢 **proven on hardware.** 210,016 bytes pushed over SDIO, SHA-256 verified on the far side, booted from the other slot — `5990546-dirty` → `5990546-dirty@ota_0`. The manual USB-TTL flash in [coproc/README](../coproc/README.md) is now a one-time cost. Driven then from Settings › Co-processor; now from the **Updates** app, which reads the image from the card (U1) |
| **Joining a Wi-Fi network** ([analysis](PHASE5-WIFI-JOIN.md)) | 🟢 **built.** Warning before the password, phases published, every failure distinguished, all three credential shapes (open/OWE, PSK including WPA3, enterprise). Passwords are saved — **in plain text, a written-down debt until NVS encryption has a board** |
| `nvs_keys` partition + NVS encryption | 🔴 **not done, and now owed.** Wi-Fi passwords are stored in plain text until this lands — it stopped being theoretical the moment the device started keeping credentials. Both key-protection schemes burn eFuses irreversibly and cannot be validated without a board — [ARCHITECTURE §7.8](ARCHITECTURE.md) has the cost of each |
| `svc_net` generalised to two backends | 🟢 **done.** One status, two backends, Ethernet wins the merge because it costs nothing; the Wi-Fi half is a seam the co-processor fills |
| Vendor naming — IEEE OUI and Bluetooth SIG lookups | ✅ built (`vendor_db`); the data is fetched, not shipped |
| `app_ble` per-type detail screens (8), filters, identity cache | 🟢 **v1 done.** The detail carries the decoded payload, the advertised service list with its incompleteness said out loud, the cached GATT identity, a tracker warning above everything, and the consequence of a random address. Four filters with an honest count and empty state. **Left: only what needs the board** |
| **GATT over the link** | 🟡 **built, not yet proven on hardware.** The co-processor's NimBLE central role is on for one file (`coproc/firmware/main/gatt.c`) and nothing else: connect, discover, read the Device Information Service, drop the link. Results are STREAMED as `RID_LINK_MSG_GATT` records rather than answered as one reply — a walk is kilobytes and takes seconds, so a screen that showed nothing until the end would look broken. The BLE and Wi-Fi ears stand down for the duration and resume on their own; Remote ID is deaf meanwhile, which is why nothing here ever starts without a tap. `svc_gatt_available()` is now true on the board, so **app_ble**'s button appears. **Left: a real device walked end to end** |

> **`app_ble`'s blocker is gone.** `scan_dev_t` kept the device's `kind` and
> nothing under it, because `ble_adv_t`'s `svc_data` and `mfg_data` point into
> the caller's buffer and do not survive the parse. The table now keeps the
> DECODED payload — iBeacon UUID and major/minor, Eddystone URL and telemetry,
> the Apple Continuity type — in separate slots rather than a union.
>
> The union is what makes it interesting. It would have saved ~76 bytes a device
> and been wrong: an Eddystone beacon **rotates** UID, URL and TLM from one
> address, so last-wins storage shows the URL for about a second in three and
> nothing the rest of the time, which reads as a broken radio. The same rotation
> was relabelling the row "Eddystone TLM" every few seconds; telemetry now says
> how a beacon is doing without changing what it is.
>
> The company id was the same story and is fixed: the table keeps it now, which
> is what let the SIG lookup name a maker.

> **The vendor tables are data, and the repository ships none of it.** IEEE's OUI
> registry and the Bluetooth SIG's assigned numbers are published, but published
> is not redistributable under GPL-3.0, and a megabyte of somebody else's table
> is not something to vendor on an assumption. **The device fetches and builds them itself** — Settings › Fabricantes, which downloads the two registries, parses them and writes the same two files. `tools/build-vendor-db.sh` compiles the SAME builder for the host so the simulator can be filled; the Python version that used to live here is gone, because two parsers that have to agree about IEEE's quoting rules is a bug waiting to be written. It builds
> both files into `/store` — internal flash, not the microSD; without them the
> scanners show the address, which is what they show for an unknown vendor
> anyway. **On this device since 2026-09-03:** 40,059 IEEE blocks and 4,024
> Bluetooth SIG companies, 902 KB of the 5,952 KB partition.

> **`aircraft_store` is not missing.** See Phase 5 below: the reference
> implementation is the in-RAM table this project already has.

---

## Phase 0 — Board bring-up & multi-target skeleton  ⚙️ 🟡

Stand up the project on the base T-Display-P4 and prove the two-target build works.

- ESP-IDF **5.5.4** project scaffold: `main/`, `board/` wrapper over `lilygo_device_driver`,
  `sdkconfig.defaults[.t_display_p4|.t_display_p4_air]`, `partitions.csv`.
- Bring up: display (MIPI-DSI) + LVGL + touch, backlight PWM, SD mount, power/PMIC + fuel gauge,
  I2C bus scan.
- Multi-target selection wired to the driver's Kconfig choice. **Base target builds**; the **AIR
  target **now builds** (`build_t_display_p4_air/aether.bin`, 2.7 MB) — the driver deps it needed are
  vendored as submodules under `libraries/`. It has never run on hardware; the AIR IMU and
  magnetometer are wired since 2026-09-30 (`board_read_motion`), the audio codec still is not.

> ### The driver: pinned to a `main` commit, vendored as submodules
>
> **Now at `b1e4cea`** (2026-09-28), with `cpp_bus_driver` at `acf1ba2` — again
> the exact pair LILYGO's own `lilygobox-espidf` pins. All three P4 targets build.
>
> - **`b1e4cea` moved a decision into the application.** `DeinitPower()` on V2
>   and the AIR no longer drops the peripherals' 3.3 V enable; the new
>   `SetPower3v3Enabled()` does, and the caller is expected to isolate the
>   GPIOs first — a rail cut with signal lines still driven back-powers the
>   chips, and an I2C part can come back locked. `board_prepare_power_off()`
>   now does both, the way LILYGO's `cdc2c29` does. Without it the rail would
>   have stayed up through our deep sleep. Unmeasured on either board.
> - **Restart is a power cycle on V2 and the AIR**, adopted from LILYGO's
>   `cdc2c29`: `board_restart()` shuts the drivers down, isolates the GPIOs,
>   cuts 3V3 and deep-sleeps 5 s on a timer so the parts discharge — a warm
>   reset never took their power away, and LILYGO saw chips come back locked.
>   An image pending OTA verification or a switched boot partition still gets
>   `esp_restart()`, so the bootloader's rollback is not bypassed. The power
>   menu, the language change and the factory reset all go through it; V1 keeps
>   `esp_restart()`. Unmeasured on either board.
> - `acf1ba2` only changes HI8561 gesture logging.
>
> **Before that, `96bf067`** (2026-09-23), with `cpp_bus_driver` `83f8871`.
> V1 flashed on it and booted clean (one ROM banner, no missing peripheral, the
> ICM-20948 detected, the whole keyboard accessory up on its new bus). What the
> eight commits since `00e4138` changed:
>
> - **`f13a77d`, breaking.** `status()` → `chip_status()`; the per-chip
>   `IsPt4103Ready`, `IsSy7200aReady`, `IsHi8561TouchReady`, `InitSx1262`,
>   `IsSx1262Ready` went private behind `IsScreenBacklightReady`, `IsTouchReady`,
>   `InitRadio` + `radio_type()`. The keyboard's backlight became its own
>   `keyboard_sy7200a` — **on V2 the old name, `sy7200a`, is the screen's**, so
>   the rename is not cosmetic. And the keyboard expansion is now shared between
>   V1 and V2 (Phase 9).
> - **V1's buses moved.** The onboard I²C is on LP I²C now, and the accessory's
>   on a hardware port instead of bit-banged — the bus the sub-GHz antenna switch
>   used to lose transactions on.
> - **`96bf067`: V1 autodetects its IMU**, ICM-20948 or QMI8658 + QMC6309, and
>   `board_read_accel` / `board_read_mag` now follow `imu_type()`. The second
>   variant's axes are **not verified**: the compass frame was only ever measured
>   on the ICM-20948.
> - `9d8e0d7` … `0193cd0` and `cpp_bus_driver` `83f8871`: the AXP517 rewrite
>   (PD/PPS sink, NTC, 64 mA termination). Aether does not drive the AXP517 yet,
>   so this is inventory, not a change.
> - `lewisxhe/sensorlib` 0.4.1 is now pulled in for V1 as well (the QMI8658 and
>   QMC6309 come from it), and `bhi2xy_sensorapi_cpp_bus_driver` for V2.
> - The AIR spiffs-include bug is **still present** at `96bf067` and at `b1e4cea`; the patch stays.
>
> **Before that, 2.3.0** (`00e4138`, 2026-09-15), with `cpp_bus_driver` 2.3.0
> (`ea846e9`) and the three bridge libraries at 1.1.0. What that bump cost,
> since "update the submodules" understates it:
>
> - **Header renames.** `lilygo_device_driver_library.h` → `lilygo_device_driver.h`,
>   and the per-device headers moved under `device/<board>/`. Three files here.
> - **`Es8311::SetClockReconfig` → `ReconfigureClock`.** A rename, but the
>   compiler helpfully suggests `SetClockCoeff`, which is *half* of it — the
>   codec's dividers without the I2S peripheral's clock. Taking the suggestion
>   compiles, links, and plays audio at the wrong speed. There is now a comment
>   at the call site saying so.
> - **PCF8563 rewritten** around the datasheet. `CheckClockIntegrityFlag()` is
>   gone and unmourned: it returned true when integrity was *good*, which is the
>   opposite of what its name says, and this repository had already been bitten
>   by that. `GetTime()` now returns the VL flag alongside the time, from the
>   same burst read. `TimeAlarm` → `Alarm`, and arming is two calls because
>   `SetAlarm()` deliberately restores the previous interrupt-enable rather than
>   setting it.
> - **An upstream bug.** `t_display_p4_air/driver.cpp` at 2.3.0 uses
>   `SpiffsConfig` / `InitSpiffs()` without including the header 2.3.0 moved
>   them into, so **the AIR target does not compile as published**. One line,
>   carried in `tools/patches/`.
> - **Two local patches were found only because the bump refused to check out
>   over a dirty submodule** — including the OV2710 alternate-address detect
>   that is the reason the camera works at all. Both are now tracked in
>   `tools/patches/` with a README, which is what should have existed before.
>
> The `compatibility_2_x.h` shim upstream ships absorbs the `*Guide` → `*Base`
> and `HardwareI2c1` → `HardwareI2c` renames. It is documented as going away in
> 3.0.0, so that is a bill deferred, not paid.
>
> **`00e4138` (2026-09-15), taken on top**, adds shared USB-host/Ethernet
> helpers. It carries one more breaking change that cost this repository
> nothing only because nothing here calls it: `SetUsbHostPowerEnabled()` is now
> **V2-only** on `TDisplayP4Driver` — V1's implementation was deleted outright,
> and the AIR's became a no-op returning true. On V2 the pin also moved, from
> `kUsbPhyPowerEn` (XL9535 IO13) to `kUsbHostPowerEn` (IO10), with a new
> `InitUsbHostPower()` beside it. Anything that later wants USB-host power has
> to ask per board, and on the AIR must not believe the return value.
>
> It does **not** add a dependency: `idf_component.yml` is unchanged between
> `978365b` and `00e4138`, so the `iot_usbh_ecm` / `iot_eth` components the
> commit message mentions are the example repository's, not the driver's.
>
> The AIR spiffs-include bug is **still present** at `00e4138`; the patch stays.
>
> Previously pinned to
> [`2a039bd`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/commit/2a039bda881b8ec07b15ae3d6b39134af4b5a65e)
> (`main`, 2026-08-07, version 2.1.1), vendored under `libraries/` as a git
> submodule together with the four libraries it needs. History below, because the
> reasoning matters and one conclusion in it was wrong.
>
> A `git:` dependency takes any ref in `version:` — tag, branch or SHA — so a
> commit could always have been pinned if it were fetchable. It was not, and the
> reason is one line of the driver's own `idf_component.yml`:
>
> ```yaml
> usp_cpp_bus_driver:
>   path: "../usp_cpp_bus_driver"
> ```
>
> A **local sibling path**, not a registry name and not a git URL — so the
> component manager has nowhere to look. Verified rather than assumed:
> `usp_cpp_bus_driver` is 404 on GitHub under Xinyuan-LilyGO and 404 on the
> Espressif registry, as are `stsw-st25rfal002_cpp_bus_driver` and
> `bhi2xy_sensorapi_cpp_bus_driver`. And it is not only an AIR problem: that
> first one is matched for `T_DISPLAY_P4`, our base target.
>
> **The ask, tracked in [issue #1](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/issues/1),
> has been answered — and the answer is no, with a workable alternative.**
>
> LilyGO [replied on 2026-08-07](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/issues/1#issuecomment-5210931002).
> They confirm the driver cannot be consumed as a standalone `git:` dependency,
> and they **will not** publish the supporting libraries to the Espressif
> registry. That is deliberate, not an oversight: several are hardware-specific
> bridge components released in lockstep with the driver, and keeping them as
> submodules is how they pin compatible revisions together.
>
> **Two things in our own analysis above need correcting.** The 404s were real
> but the conclusion drawn from them was too strong: the libraries are not
> unpublished, they are published **under the `Llgok` account** rather than
> under `Xinyuan-LilyGO`, which is the only place we looked. Verified:
>
> | Repository | | |
> |---|---|---|
> | [`Llgok/cpp_bus_driver`](https://github.com/Llgok/cpp_bus_driver) | public | GPL-3.0 |
> | [`Llgok/usp_cpp_bus_driver`](https://github.com/Llgok/usp_cpp_bus_driver) | public | GPL-3.0 |
> | [`Llgok/stsw-st25rfal002_cpp_bus_driver`](https://github.com/Llgok/stsw-st25rfal002_cpp_bus_driver) | public | GPL-3.0 |
> | [`Llgok/bhi2xy_sensorapi_cpp_bus_driver`](https://github.com/Llgok/bhi2xy_sensorapi_cpp_bus_driver) | public | GPL-3.0 |
>
> **All four are GPL-3.0, so vendoring them alongside this repo is clean.**
>
> **The supported route is git submodules in a sibling layout**, demonstrated by
> [`lilygo_device_driver_example`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver_example):
> every library sits under `libraries/` as a sibling, so the driver's own
> `path: "../usp_cpp_bus_driver"` resolves, and `main/idf_component.yml` points
> at the driver with `override_path`. Pinning a commit is then a `git -C
> libraries/lilygo_device_driver checkout <sha>` — which is how `2a039bd` above
> is pinned.
>
> **What this changes for us:**
>
> - **The pin is achievable.** Everything in the table below becomes reachable —
>   including `SetEsp32c6PowerEnabled` for a real airplane mode and
>   `SetScreenSleep` for the panel half of screen-off.
> - **The AIR target stops being blocked.** The note further up says AIR is
>   deferred to Phase 8 "gated on the public driver". The deps are public and
>   GPL-3.0; that gate can go. The `board/` AIR path is already written.
> - **The cost is the clone.** Building stops being `git clone && idf.py build`
>   and becomes `git clone --recursive`, with a `libraries/` tree and four
>   submodules to keep in step. That is a real change for anyone building this
>   and belongs in the README before it belongs in the build.
>
> **Not done yet — this is a decision, not a chore.** Weigh the power APIs and
> AIR against pinning ourselves to four submodules under a personal account.
>
> ### What 66 commits of `main` would buy us
>
> Worth knowing, because most of it is power and we have nowhere else to get it.
> v2.1.0 offers `SetSleep(SleepLevel, bool)` and little else; the target commit
> has a per-peripheral surface:
>
> | New API | What it is for here |
> |---|---|
> | `SetEsp32c6PowerEnabled(bool)` | **Airplane mode that actually cuts the co-processor**, rather than only telling it to stop |
> | `SetScreenSleep(bool)` | The panel half of screen-off, which `board_screen_off()` currently does with the backlight alone |
> | `SetRadioPowerState`, `SetAudioPowerEnabled`, `SetCameraPowerEnabled`, `SetEthernetPowerEnabled`, `SetSdPowerEnabled`, `SetUsbHostPowerEnabled` | Per-subsystem rails. Wider than this table originally claimed |
> | `SetL76kSleep`, `SetIcm20948Sleep` | GNSS and IMU, both of which we already power on demand |
> | `SetEs8311PowerState` | The audio codec, idle most of the time |
> | `SetSx1262/Lr2021/Cc1101/Nrf24l01PowerState` | Per-radio, for Phase 6 and the keyboard accessory |
> | `IsBq27220Ready()`, `IsXl9535Ready()`, … | Presence probes for chips we currently assume are there |
> | `Deinit*` / per-peripheral `Init*` | Bring a thing down and back without a reboot |
>
> **One measured number worth copying out before it is lost:** commit `a8220bc`
> says `kUsbPhyPowerEn` must be left permanently ON on the ESP32-P4 or the board
> draws **an extra 20 mA**. That is a vendor measurement nobody derives from a
> schematic.
>
> **It touched `board/` and only `board/`**, as predicted. What actually broke
> was not the renames listed here but the `cpp_bus_driver` 2.2.0 rewrite:
> `xyzFloat` became `Icm20948::Vector3`, `getMagValues`/`getGValues` became
> `ReadMagnetometer`/`ReadAcceleration`, and `Xl95x5::Value` was dropped for a
> plain level. Nine errors, all in `board.cpp`.
>
> One thing improved in passing: the old accessors returned `void` and could not
> distinguish a live reading from a dead bus, so a failed transfer surfaced as
> (0,0,0) — a valid-looking "north" and a valid-looking "flat". The 2.2.0 calls
> return `bool` and `board_read_mag`/`board_read_accel` now propagate it, plus
> the magnetometer's `overflow` flag, which the datasheet says invalidates the
> sample.
>
> **Not wired yet, deliberately:** `SetEsp32c6PowerEnabled` into airplane mode
> and `SetScreenSleep` into `board_screen_off`. Both are one line, and both cut
> power to something that has to come back. That needs a board on a desk, not a
> compiler — Phase 8.
>
> **What it costs.** Cloning is `--recursive` (the driver has nested submodules
> of its own, via `usp_cpp_bus_driver` → `Lora-net/usp`), and five pinned
> submodules now have to be moved in step. Four of the five are under a personal
> account, `Llgok`. All GPL-3.0.
- Partition table: single app partition + dedicated **NVS** (settings survive a reflash), no
  dual-OTA (updates are over cable — ARCHITECTURE §7.7).
- Prove the display with a **direct-draw test pattern** to the esp_lcd panel; log device info.

**Gate:** the **base** target builds (done — `aether.bin` on ESP-IDF 5.5.4); on hardware the panel
shows the test pattern and the serial log prints model, resolution, panel type, keyboard/mic
presence and SD status; a file reads/writes on the SD. (AIR build is gated on the public driver.)

> LVGL "hello" + touch input land in **Phase 1** (they belong to `os_ui`). The C6↔P4 link
> heartbeat moves to **Phase 3**, where the C6 sniffer firmware exists to talk back. See
> PHASE0.md (see the README for the build).

---

## Phase 1 — OS shell  🟡

> **Core shell built — builds clean on 5.5.4, not yet run on hardware (no board in CI).**
> Done: **LVGL port** (`os_ui`) + **rotation** (auto/fixed); **app framework + shell** (`os_core`:
> registry, status bar with clock/battery, nav bar, app switching); **Home springboard** (clock +
> icon grid + customizable background); **notification shade** (`os_notify`: swipe-down / status-bar
> tap, per-app icon + text, tap-to-open); **on-screen keyboard** (`os_input`); **screen power**
> (`os_power`: configurable auto-off, per-app wake lock, brightness); **per-app i18n** (`os_i18n`
> owns the language only; cold-restart to switch); **Settings** app (iOS grouped list).
>
> **LVGL 9.6 (2026-09-28)** 🟡 **built and simulated, not yet run on the board.** 9.6.0 is the
> floor (`main/idf_component.yml`), and nothing `LV_DEPRECATED` is used any more: the per-flag
> setters (`lv_obj_set_hidden()` …) replace `lv_obj_add/remove/has_flag()`, `lv_draw_rotate()`
> replaces `lv_draw_sw_rotate()`, and private headers come in through `lvgl_private.h`. All three
> P4 images build with no LVGL warning; the simulator was compared against 9.5 screen by screen —
> the differences are glyph and diagonal-line anti-aliasing, and right-aligned or centred text that
> no longer counts a trailing space. `LV_USE_PPA` stays off (see `sdkconfig.defaults`).
>
> **From the UI review of `lilygobox-espidf` — implemented (✓) / remaining:**
> - ✓ **Boot flow:** splash (`os_setup`) → **first-boot** (once): **① language** (applied
>   immediately, no restart) → **② device name** → **③ enable lock screen?** → **Home**; later boots
>   honor prefs. (④ co-processor mode Wi-Fi/Remote ID lands with Phase 3.)
> - ✓ **Control center** (combined Android shade, `os_ctrl`): **3-state ringer** (Sound/Vibrate/
>   Silent, `os_audio`), **rotation-lock**, **Remote ID bg**, **Meshtastic bg**, **brightness +
>   volume** sliders (volume via ES8311 `board_set_volume`).
> - ✓ **Navigation stack** in `os_core` (`os_view_push/pop` + edge-back gesture) → **Settings is a
>   list of sections → detail screens**: Display, **Date & time** (24h, DST-aware timezone, date
>   format — via `os_time`), Battery (**BQ27220 fuel gauge**: status, %, time-to-full/empty, health,
>   cycles, last-charged), Home, Lock, Language, Network, About, and **Factory reset**.
> - ✓ **Lock screen** (`os_lock`): swipe-up or optional numeric **PIN**; re-locks on wake;
>   on/off + PIN in Settings.
> - ✓ **iOS-style keyboard** (`os_input`): a **custom Latin-1 LVGL font** (`assets/aether_font_16`,
>   Montserrat fallback for symbols) is the default UI font, and the shared keyboard uses **real
>   per-language layouts** — QWERTY (EN/IT), QWERTY+ñ (ES), QWERTY+ç (PT), **AZERTY** (FR),
>   **QWERTZ** + ä/ö/ü/ß (DE) — with an arrow **shift**, a `123` symbols page, and **long-press
>   accent popovers** (á à â ä …, floating above the finger). Own key handler (the stock
>   `lv_keyboard` typing cb is removed) so tap = base letter, hold = accents (no double-insert).
> - ✓ **Networking — Ethernet (base, runtime-gated, `svc_net`):** IP101 over RMII (reset via the
>   XL9535), DHCP, **SNTP time**, and a **Settings → Network** connection-info screen.
>
> - ✓ **Numeric keypad** (`os_input_bind_number`): number/PIN fields open a 0-9 keypad. The
>   Settings PIN is a **fixed 6-digit** value (validated on save, with inline helper/error text).
>
> - ✓ **Landscape**: the keyboard is sized as a fraction of the screen (clamped), so rotating no
>   longer buries the field being typed into. Everything else already adapts — the shade is a
>   percentage, viewers and the map use flex-grow, and Settings details scroll.
>
> **Phase 1 is feature-complete (builds clean on 5.5.4).** **Per-app notification mute is done**:
> Settings → Notifications lists the apps that can actually raise one and silences them
> individually, where silenced means no banner and no buzz but still in the shade and still
> counted — with the sentence saying so next to the switches. **`os_storage` is done** too: the microSD layout in one header, a recursive `ensure` that replaced
> six hand-rolled `mkdir`s, and a per-directory walk so Settings says WHERE the card went.
> Still open: physical keyboard (accessory), and — the big one — **on-device validation** (nothing
> is hardware-tested yet).

The app framework and everything non-app-specific.

- `os_core`: app registry + lifecycle + event bus + service supervisor.
- `os_ui`: LVGL theme, status bar (time/battery/badges), launcher grid, notification center.
- `os_input`: **central virtual keyboard** (shared `lv_keyboard`, per-language layout) + a
  **real physical-keyboard driver** for the keyboard accessory (TCA8418 keypad + XL9555 expander
  + SY7200A backlight + LEDs), feeding the same focused textarea, with the landscape-while-typing
  override. The accessory's **RF chips (CC1101 / nRF24L01 / ST25R3916 / LR1121) stay in backlog** —
  only the input side lands here.
- `board/` **accessory detection**: probe the TCA8418/XL9555 on I2C port 3 **at boot only** (no
  hot-plug) so the physical keyboard is used when present and the OS falls back to the on-screen
  keyboard when not.
- **Rotation** in the display + input layer: fixed (0/90/180/270) **and** auto (accelerometer),
  portrait default, keyboard forces landscape. PPA-accelerated; touch transformed.
- `os_notify`, `os_settings` (NVS model), `os_i18n` (ES/EN + catalog plumbing), `os_power`,
  `os_storage`.
- Settings app: brightness (`board_set_brightness()`, PWM/AMOLED-agnostic), **rotation**, language,
  notifications (framework, even if few apps yet), device info, **time (with a configurable
  GPS-sync interval; the GPS source lands in Phase 4)**, **factory reset** (clears NVS, leaves SD),
  service background toggles (wired but services land later).

**Gate:** launcher shows registered apps for the target; opening/closing apps respects
lifecycle; changing brightness and language works live; **the shared keyboard raises for any
textarea and typing works; with the keyboard accessory attached its physical keys type into the
same field (backlight/LEDs controllable) and the on-screen one hides; without it the OS falls
back cleanly; rotation switches (incl. auto) and touch stays aligned; the keyboard forces
landscape and restores on dismiss**; a test notification appears in the center with badge +
optional buzz; settings persist across reboot.

---

## Phase 2 — Apps: Compass · Camera · Recorder · Music · Files  🟢

> **Started.** `app_compass` is built (needle + heading + in-app calibration); compiles clean on
> 5.5.4 but heading calibration/tilt/axis mapping need tuning on real hardware. `app_files` is
> built (browse `/sdcard` via POSIX, folder drill-in with an up button, text preview, delete).
> `app_music` is built: **WAV + MP3** playback off the microSD through the ES8311 (new
> `board_audio_play_*` HAL over the codec's I2S). MP3 uses the **Helix** decoder
> (`chmorgan/esp-libhelix-mp3`); **ID3v2/ID3v1 tags are parsed in-tree** (UTF-8 output) so the
> list and now-playing show title/artist/album. Track list + now-playing with play/pause,
> prev/next, progress and volume; playback runs in its own task so it keeps going while you
> browse.
> `app_recorder` is built: records the ES8311 mic to 16-bit WAV in `/sdcard/recordings`
> (new `board_audio_rec_*` HAL over the codec's I2S ADC), with a record button + elapsed
> timer, and a list of takes that play back through the speaker and can be deleted.
> Gated on `board_info()->has_mic`; capture and playback share the codec channel, so the
> UI keeps them mutually exclusive.
> `app_gallery` is built: lists JPEG/PNG from `/sdcard/DCIM` (falls back to `/sdcard`) and
> shows them full-screen with prev/next and delete; `app_gallery_show(path)` opens straight
> onto one image (for the Camera thumbnail). Files are read into PSRAM and decoded from
> memory, since LVGL's FS drivers are off.
>
> `app_camera` is built: CSI preview + shutter that saves JPEG to `/sdcard/DCIM`, with a
> thumbnail of the last shot that opens the Gallery on it. The camera does **not** come from
> the LILYGO driver (v2.1.0 ships only IPA JSON, no sensor/CSI code) — `board_camera_*` drives
> Espressif's **`esp_video`** through V4L2 ioctls (sensor SCCB on I2C port 2, SDA 20 / SCL 21;
> `esp_cam_sensor` supplies the OV2710), and `board_jpeg_encode_rgb565()` uses the P4's
> **hardware JPEG encoder**.
>
> **Phase 2 is feature-complete on paper — none of it has run on hardware.**
>
> **Compass and Level rebuilt on LILYGO's official method (2026-09-30)**, from
> `lilygobox-espidf` 5db8622 (their compass app with calibration). What changed, and
> what is and is not verified:
>
> - **One motion frame per board, in `board.cpp`.** `board_read_motion()` replaces
>   `board_read_mag`/`board_read_accel`: accelerometer, gyroscope and magnetometer in
>   the accelerometer's own right-handed frame, with LILYGO's magnetometer alignment —
>   V1 ICM-20948 `(x,−y,−z)`, V1 QMI8658+QMC6309 as-is, V2 BHI260AP+QMC6309 `(−y,−x,z)`,
>   AIR BHI260AP+QMC6310N `(x,y,−z)` (the BHI rows carried back from LILYGO's mirrored
>   frame). **The old V1 mapping `(y,x,−z)` was the MPU-9250's**; a 90° "case offset"
>   hid it while the device lay flat, and it cost up to 21° at a 10° tilt. Flat, the
>   new V1 row reproduces exactly the bearings measured against a phone, so the offset
>   is gone. **The gyroscope is read on all four IMU variants now, and the AIR's IMU and
>   magnetometer are wired for the first time.** V2/AIR rows are LILYGO's, unmeasured here.
> - **`svc_motion`**: a 50 Hz task (off the LVGL task) running LILYGO's quaternion
>   fusion (`mag_fusion.c`: gyro-integrated, gravity at 2.5 rad/s gated to ±0.2 g,
>   field correcting yaw only with a 0.6 s time constant) and their calibration
>   (`magcal.c`: axis-aligned ellipsoid, offset + per-axis gain, RMS ≤ 3 %, 3-D
>   coverage, four stable checks, 60 s timeout). Stored as frame 4 in NVS
>   `compass/cal`, so every older calibration is discarded and must be redone.
> - **The calibration card** (still opened from first-run setup and Settings ›
>   Sensors) teaches the tumble with LILYGO's tilt ring; turning flat on the table is
>   now refused, since it cannot pin the vertical offset. The Compass corrects for
>   the display rotation; the Level reads the fused gravity instead of raw samples.
> - **Verified:** host tests (`test_mag_fusion.c`: handedness, tilt to 60°, face down,
>   gyro sign, jolts; `test_magcal.c`: recovery within 3°, flat turn, still device,
>   the desk sweep and a passing magnet refused), all three P4 builds, and the
>   simulator (a tilted device keeps its bearing). **Not verified on hardware:** the
>   V2/AIR axes, the gyro signs on each part, the rotation correction's sign, and the
>   Level's two `SIGN CHECK` sites (unchanged: its frame is still the accelerometer's).

Validate the framework with self-contained apps.

- **Compass:** read magnetometer + accel, tilt-compensated heading, calibration flow.
- **Camera:** MIPI-CSI **low-res preview** on an LVGL canvas; full-res **JPEG** capture (HW
  encoder) to `/sdcard/captures`; basic gallery thumbnail. Video is backlog.
- **Recorder:** runtime-gated on `board_has_mic()`; record WAV mono (codec ADC over I2S) to
  `/sdcard/recordings` and **play recordings back** through the speaker; if the keyboard
  accessory is present, its **Record** key launches/toggles it.
- **Music:** play audio from the microSD (WAV; MP3 via a decoder — cf. `lilygobox-espidf`'s
  `mp3_decoder`), with a now-playing view + list; uses the ES8311 codec + shared volume.
- **Files:** browse the microSD (`/sdcard`), open/preview images and text, delete/rename; the
  common file surface Camera/Recorder/Music/Maps save into.

**Gate:** compass tracks north and survives a figure-8 calibration; camera shows a live preview
and a saved photo opens from SD; Recorder records + plays back (mic-gated); Music plays a track
from SD with working volume; Files lists the SD and opens an image.

---

## Phase 3 — GPS & offline maps  ⚙️ 🟡

Split in two: the GPS lands first and gets its own app, so the sensor is fully exercised
(and debuggable) **before** the map depends on it.

### 3a — GPS + GPS Info app  🟢

- `board_gps_*` over the driver's `L76k` class: `ReadData()` gives raw NMEA, and
  `SetNmeaSentenceOutput(kGsv, …)` / `SetGnssConstellation()` let us turn on per-satellite
  reporting and multi-constellation.
- **NMEA parser in-tree** (no suitable registry component): RMC/GGA (position, altitude, speed,
  course, fix quality), GSA (satellites *used*, fix 2D/3D, DOP), GSV (satellites *in view* with
  PRN, elevation, azimuth, C/N0). Constellation comes from the talker id (`$GP/$GL/$GB/$GA`).
- `app_gpsinfo` — tabs, modelled on the GPS Info Android app:
  - **Sky:** polar plot by azimuth/elevation, coloured per constellation, filled when used in the
    fix, in-view/in-use counters, rotated by the magnetometer heading (reuses Compass work).
  - **Signal:** per-satellite C/N0 bars (`os_list`), sorted, with an in-use marker.
  - **Status:** fix type, lat/lon, altitude, speed, course, HDOP/PDOP, satellites, TTFF.
- Settings → GNSS: constellations, update rate, **set system time from GNSS** (with the interval
  we already promised in Settings → Date & time), cold/warm/hot restart, GPS power toggle.
- Optional stretch: an **AR** view (satellites over the camera preview) — cheap now that the
  camera and compass exist. Not in the main scope.

**Gate (host):** the NMEA parser is the one piece testable without hardware — feed captured
sentences, assert the parsed fix/satellite set. **Gate (hardware):** satellites appear in Sky and
Signal, the fix goes 2D→3D outdoors, and the system clock can be set from GNSS.

### 3b — Offline slippy map  🟡

- Renderer over `/sdcard/maps/{source}/{z}/{x}/{y}.jpg`, decoded with the **P4 hardware JPEG
  decoder**; pan/zoom; **LRU cache of decoded tiles** (a 540x1168 screen shows ~3x6 tiles, and a
  decoded 256x256 RGB565 tile is 128 KB, so ~2.3 MB live — cache, never decode per frame).
- Overlay: own position + heading from 3a.
- **OSM attribution ("© OpenStreetMap contributors") is displayed whenever OSM-derived tiles are
  rendered** — required by the ODbL however the tiles arrived.
- Ships `tools/fetch-tiles.py` so users can build a tile tree at personal scale.

**Gate:** map pans/zooms smoothly from SD tiles and the GPS marker tracks.

---

## Phase 4 — Online maps  🟡

Download missing tiles and cache them on the microSD (if present), inspired by
[wadamesh](https://github.com/ALLFATHER-BV/wadamesh).

- **Format decision: JPEG, not PNG.** OSM only serves PNG; wadamesh solves this with a
  server-side transcode to JPEG q80. JPEG suits us doubly because the P4 decodes it in hardware.
- **Default provider: Wadamesh**, using `http://tiles.wadamesh.com/{z}/{x}/{y}.jpg`.
  Downloads are enabled by default and require a connected network and mounted microSD.
  Cached tiles remain available offline. Settings also accepts a custom URL template
  with optional `{apikey}` and sources already stored on the card.
- Background fetch queue: only missing tiles, rate-limited, identifying User-Agent.
- Settings → Maps: source/URL, download on/off, "Ethernet only" vs "also Wi-Fi", cache usage +
  **clear cache**, and **area prefetch** at a chosen zoom.

> **Built.** `svc_tiles` owns the policy and a rate-limited download queue;
> `app_maps` requests tiles it can't find and offers an area prefetch. Downloads
> use **Wadamesh by default** when connected, caching under `maps/osm`.
> Existing configured providers are retained. Only **JPEG** is accepted — the renderer decodes in
> hardware, so a PNG would cache as a tile that never draws; it is rejected and
> counted instead. Today the only network path is **wired Ethernet**; Wi-Fi
> arrives with the C6 in Phase 5.

**Gate:** panning over uncached area downloads and caches tiles; going offline still renders them.

---

## Before Phase 5 — agreed blockers  🟡

Two items settled with the user after the landscape review. **Both land before Phase 5 starts.**

### B1 — Review every app icon  ✅ done

The Home mockup made it obvious: **Files and Maps were indistinguishable** — same
`LV_SYMBOL_DIRECTORY`, same `0x2f9e44`, the identical hex. Three further pairs shared a
glyph and were told apart only by colour. Root cause: LVGL's built-in symbol set is far
too small for the app count.

Fixed by baking our own icon font from **Material Symbols Outlined** (Apache-2.0, GPL-3
compatible): `aether_icons_28` for the 66 px launcher tile and `aether_icons_20` for the
38 px notification badge — two faces because LVGL fonts are fixed-size bitmaps, not
scalable. Sixteen glyphs, +6.7 KB in the image. Every app descriptor now carries a unique
glyph; only **Maps changed colour** (`0x2f9e44` → olive `0x6a9e1f`).

Five glyphs are **reserved ahead of their apps**: Calendar, Notes, Calculator, Remote ID
(`radar`) and Meshtastic (`chat`). The Calculator in particular has no analysis and no
phase — it is an icon for an app nobody has agreed to build yet.

`tools/gen-fonts.sh` is the reproducible record: glyph table, codepoints, both sizes, the
post-generation include patch and the header. Previously the only trace was the `Opts:`
line lv_font_conv leaves in the generated `.c`.

> **Licensing defect found while doing this — since fixed.** `aether_font_16.c`,
> the UI text font, had been generated from `/Library/Fonts/Arial Unicode.ttf`, a
> proprietary Monotype face shipped with macOS: its bitmaps were being
> redistributed in this GPL-3.0 repo with no licence to do so, and the build only
> reproduced on a Mac that had that file.
>
> It now comes from **Roboto** (SIL OFL 1.1), checked into
> `components/assets/fonts/` so the build needs no network and no system font.
> The replacement was chosen by measuring rather than by eye: at 16 px Roboto is
> **0.9% narrower** than the Arial it replaces, so nothing that fitted before can
> overflow. DejaVu — already in the tree, and the obvious lazy choice — measured
> **11% wider**, and 14% on German compounds, which are the tightest strings we
> have. The regeneration also added the typographic punctuation that was missing:
> the em dash had been rendering as an empty box on the Home warning banner.

### B2 — Two new apps: Calendar ✅ · Notes ✅

Requested as the next build item, **ahead of Phase 5**. Process agreed with the user:
**functionality analysis first, validate, only then implement.** Analysis lives in
[NOTES-CALENDAR.md](APPS.md), rev. 2; no code starts until it is validated.

**Calendar is done** — three levels (years / year / month), no events, with a continuous
vertical month scroll and `cal_dates` host-tested underneath. It does not use `lv_calendar`
after all: the year level needs twelve mini-months the widget cannot draw, and rolling our
own also makes the first day of the week a runtime locale rule instead of LVGL's
compile-time constant. **Notes is done too** — see [NOTES.md](APPS.md). It brought three OS-level pieces with it:
`os_text` (UTF-8 index arithmetic, host-tested, because LVGL reports selections in character
indices and slicing those as byte offsets corrupts accented text), `os_clipboard` (neither
LVGL nor this OS had one), and `os_input_bind_multiline` + `os_input_hide` — the keyboard had
no newline key at all, since every field before this one was a single line.

> **Notes was redesigned against UI-DESIGN on 2026-09-11**, after the whole app
> was photographed in both orientations. Six things the pictures showed, and the
> pictures are the reason each was believed: the editor drew prose at 16 px while
> its own list had already moved to `body`-26; sideways it set a ~135 character
> line, because nothing capped the width; the delete box was hand-built on the
> app root, so it had no scrim — the editor behind it stayed live — and §15's
> grep gate could not see it, since that gate looks for `lv_layer_top()`; the app
> drew its own 38 px back button with the shell's 96 px one below it; a row spent
> two lines saying a title and a date and nothing about the note; and there was
> no way to find a note at all.
>
> It is now one column at **90 % of the available width** in both orientations
> (measured off the root, so the landscape rail is accounted for), `body`-26 in
> the editor, the delete through `os_modal`, the editor a **pushed view** so back
> and the edge swipe are the shell's, rows showing the first line of the body and
> a relative time, and a search field. The design was built in LVGL and validated
> in the simulator *before* it was written here — three of its bugs were caught
> that way, and one of them (an `LV_SIZE_CONTENT` wrapper around a
> `LV_PCT(100)` textarea, which LVGL resolves to 5264 px rather than to an error)
> was invisible in every screenshot and only `--smoke` could see it.

Decisions already taken: user data on the **microSD** (so Notes is SD-gated and no internal
filesystem is needed), **Calendar v1 carries no events** — a date viewer only, which drops
storage, reminders and recurrence from scope — and **provisional icons now**, with the full
review deferred to B1. Remaining risk is concentrated in one place: **multi-line text entry
has no caller anywhere in the tree**, so the note editor cannot be sized from the code.

### B3 — Calculator  ✅ done

Basic and scientific, four layouts, modelled on iOS. Analysis and the two departures from
it in [CALCULATOR.md](APPS.md).

- `calc_engine` — a recursive-descent evaluator with **no LVGL and no hardware**, so it is
  host-tested: precedence, associativity, angle modes, factorial and percent, the y-th
  root, malformed input, formatting. Around 60 assertions in `test/host/`, joining the GNSS
  parser as the only things in this repo verifiable off-device. The tests earned their keep
  immediately — one caught `strtod` happily reading `0x10` as hex through a guard whose
  comment claimed it could not.
- `app_calculator` — three key tables (4×5, 5×4, 6×5 plus its `2nd` variant) rearranged per
  orientation, not reflowed; session-only history in RAM; memory register; Deg/Rad/Grad.
- Keypad faces subset from **DejaVu Sans**, already vendored by LVGL with its licence. This
  avoids widening the Arial-Unicode-derived text font, which would have deepened the
  licensing defect B1 turned up.

---

### B4 — Drag to rearrange the Home  🟡

The order shipped today is grouped by purpose and fixed in `app_main.c`. It is a
guess about how one person uses one device, and the honest answer is to let the
user place the icons — which also makes the initial order matter far less.

Real work, not a tweak: a long press to pick a tile up, a moving gap so the row
reflows under the finger, dropping onto a slot, and the order persisted in NVS
keyed by app id (never by index — apps get added). The launcher currently walks
`os_app_at()` in registration order; that becomes a stored permutation with
unknown ids appended, so a firmware update that adds an app does not scramble
what the user arranged.

Worth doing after hardware, not before: dragging is exactly the interaction a
mouse validates badly and a thumb decides.

> **Built** anyway, on request. The mechanics are verified by driving real
> drags in the simulator — a tile moves slot, the arrangement survives
> reopening, a stored order naming apps that no longer exist is skipped and one
> missing newly-added apps appends them rather than scrambling. What is NOT
> verified, and what the caveat above was about, is whether the long-press
> threshold, the 1.1x lift and the slot-snapping *feel* right under a thumb.
> That is still a hardware question.
>
> Three LVGL behaviours had to be suppressed for a drag to survive at all, none
> of them obvious: the grid scrolling instead of the tile moving, the scroll
> CHAIN handing the press to an ancestor after three pixels, and — past 50 px —
> the movement becoming a gesture that bubbled to the shell, where a rightward
> flick means "go back" and rebuilt Home mid-drag.

---

## Phase 5 — Remote ID (+ C6 dual-mode)  ⚙️ 🟠

Port the `esp32-p4` detector, replace web/MAVLink with a local LVGL UI.

- Vendored `rid_link`, `opendroneid`; `svc_rid` on the P4.
  > **`aircraft_store` is not being ported, and its absence is a decision.** The
  > reference implementation is the in-RAM table this project already has as
  > `rid_table` — ingest, expire, track history — plus JSON for a web page and a
  > MAVLink stream, both of which were dropped. Nothing is missing from the port.
  >
  > What was *tried* and rejected is the thing the reference never had:
  > **persisting the log to flash**. Even folding the live table in once every
  > 30 s, and only while something is overhead, a device parked under a flight
  > path rewrites a 20 KB blob continuously. LittleFS wear-levels; it does not
  > make the writes free. A history worth keeping is worth a design that is not
  > "write the whole table again" — and it is not what Phase 5 is for.
  >
  > Aircraft therefore live in RAM and are gone at reboot, on purpose.
- `app_remoteid`: live aircraft list (`os_list`) + detail with tech badge, RSSI, IDs, position.
- New-aircraft → `os_notify`; background toggle honored via the supervisor.
- **C6 dual-mode:** **Remote ID sniffer** (promiscuous Wi-Fi + BLE) **or** normal **Wi-Fi + BT**
  (`esp-hosted`). Mutually exclusive — one radio; switching **reboots the co-processor**.
  Default = Remote ID; first-boot asks; changeable in Settings.
  > **Open decision — analysed, see [PHASE5-ANALYSIS.md](PHASE5-ANALYSIS.md).** The doubt above
  > double-counts: both modes need the same Wi-Fi and Bluetooth stacks, so a combined image is a
  > few hundred KB larger, not twice the size — and RAM only ever runs one mode. The analysis
  > recommends **one binary**, SDIO for both transports (deleting the UART re-mux), and finds two
  > blockers for OTA: the P4 has no second app slot, and no BOOT line reaches the C6.
- **New screens this pulls in (previously under-scoped):** a full **Wi-Fi setup flow** — scan
  list, password entry, saved credentials, reconnect, forget — and generalizing `svc_net` from
  "Ethernet" to a network service with two backends and one unified status.

**Consequence to design around:** with the C6 sniffing Remote ID there is **no Wi-Fi**, so online
tiles then work only over **wired Ethernet**. In the field with Remote ID on, maps are
cache-only — which is why Phase 4's **prefetch** is a headline feature, not a nicety.

**Gate:** a real Remote ID transmitter appears per technology; notification fires; disabling the
background toggle powers the C6 down when the app is closed; switching to Wi-Fi mode reboots the
C6 and the device gets an IP; switching back restores Remote ID.

---

## Phase 6 — Meshtastic over LoRa  🟠

**App audit (2026-09-23).** Opening Meshtastic no longer reloads stale SD data
over live messages and NodeInfo; tapping a message notification opens its
conversation; repeat messages in a conversation update one notification in
place. New NodeInfo names now refresh the open list. The simulator covers the
notification → thread path with a message still awaiting its periodic save.
Unread conversations now aggregate into one notification when several have
traffic. Each card shows the unread count and up to three recent messages, so
new arrivals do not replace the only visible preview. Alerts can be silenced
per channel or for direct messages in
Settings or from a conversation's long-press menu. IDs remain the honest fallback until a
node's NodeInfo arrives; its 72-hour recommended broadcast interval means some
names can take time. Opening a nameless node heard within five minutes now sends
a bounded directed NodeInfo request, and the detail still offers a manual one.
The handheld uses CLIENT_MUTE only. Its configuration and UI no longer carry a
role, and the router has no relay path.

**The analysis and every decision taken live in
[PHASE6-MESHTASTIC.md](PHASE6-MESHTASTIC.md).** Summary only here.

**Scope: LoRa only. MQTT is out** — no internet bridge and none of the config
tree hanging off it.

The radio is behind a seam. `mesh_phy` has two implementations —
`mesh_phy_board.c` on the device, over `board_lora_*()` and Semtech's own SX126x
driver (RadioLib and Arduino left the project with the driver update), and a
fake one that makes the whole stack host-testable. **`board_lora_*()` drives
the SX1262 on V1 only**; the V2's LR2021 and the AIR's LR1121 report no radio.

**M0 is done and shipped**: colour emoji, everywhere in the OS. Not a
Meshtastic feature as such, but Spanish mesh traffic is full of them and the OS
used to draw every one as a box. `lv_imgfont` binds 135 Noto Color Emoji images
(SIL OFL 1.1, ~440 KB at two sizes) to codepoints and hangs them off
`aether_font_16.fallback`, so **every label in the OS gained emoji from one
line** — notes, contacts, calendar events, and mesh messages when they arrive.
The keyboard's `USER_2`, `USER_3` and `USER_4` pages are the three-page picker;
the third was chosen from a real node list and carries the hop-count keypad
(1️⃣–9️⃣ 0️⃣, which are three codepoints, drawn by a lookup that sees the next
one) and the Spanish flag ([PHASE6-MESHTASTIC.md](PHASE6-MESHTASTIC.md) §9.2). The first
analysis said monochrome; building it proved that wrong, and the reversal with
its evidence is in [PHASE6-MESHTASTIC.md](PHASE6-MESHTASTIC.md) §5.2.

Then five tranches: **M1** the stack with a fake PHY (the majority of the work,
none of it needing hardware) · **M2** the real radio · **M3** Settings, including
**joining and sharing a channel by QR**, which reuses C1 and C2 outright ·
**M4** the app: channels, direct messages, node list with hop counts and
positions · **M5** the mesh layer in Maps, behind a new layers button.

**Gate (host):** decrypt and decode known-good captured packets; round-trip a
text message. **Gate (hardware):** exchange text with a stock Meshtastic node on
**SFNarrow**; nodes and positions populate; a message raises a notification.

> **The base hardware gate is passed.** The board exchanged SFNarrow channel
> traffic and PKC direct messages with a stock T-Deck Plus in both directions,
> with acknowledgements. The first 2026-08-19 capture established reception;
> subsequent hardware work established transmission too. The newer v2 changes
> in the status table above still need their own hardware check.

Two things worth carrying up here because they are easy to get wrong:

> **27 dBm is a chip limit, not a legal one.** 869.618 MHz sits in the
> 869.4–869.65 sub-band, which permits the higher power at a 10 % duty cycle —
> that is *why* SFNarrow uses it. An earlier note in this repository claimed it
> exceeded the EU868 limit; that was wrong and is corrected in the analysis. The
> real ceiling is the **SX1262 and LR1121 PAs at +22 dBm**, so a node asking for
> 27 transmits 22. The service always transmits at 22; there is no power
> setting.

> **SFNarrow is not a preset.** It is `use_preset = false` plus hand-entered
> BW/SF/CR and a frequency override, so the preset list has to be ours rather
> than Meshtastic's enum. The stock EU868 table is **pinned** against firmware
> v2.7.26.54e0d8d (seven stock presets plus SFNarrow; the 500 kHz Turbo presets
> cannot fit EU868). Stock presets derive their slot from the primary channel's
> name exactly as upstream does, so LongMod tunes slot 2 (869.5875 MHz).

- **v2:** PKC direct messages, favourites and received device metrics are done.
  Full channel QR links now preserve explicit frequency settings. Traceroute is
  implemented with an adaptive node view and route result. Live return delivery
  remains under field check after a request was seen crossing the mesh while
  the handheld still waited for the reply.
  Quoted replies and reactions are built and await field checks. Waypoints and distance/bearing are built and
  simulator-verified only (see PHASE6-MESHTASTIC.md, v2 status).
  Position broadcast and direct-message timeout/retry are built and await field checks.
  This handheld now broadcasts measured battery/voltage and radio-use telemetry at most every
  30 minutes while Meshtastic is on; field verification is pending.
- **Also built, beyond the original tranches:** a manual channel editor
  (public / random own key / clear), an Internal/MMCX antenna choice that
  resets to internal each time the radio starts, swipe-to-delete for direct
  conversations, and node search, sort and favourites filter.
- **Open gaps (audit 2026-09-28):** no LoRa backend for LR2021 (V2) or LR1121 (AIR); no saved
  encrypted frame in the host suite (payload captures exist). Details in
  [PHASE6-MESHTASTIC.md](PHASE6-MESHTASTIC.md) §10.

---

## Phase 7 — Real-hardware integration, field test & soak (base)  ⚙️ 🟠

⛔ **Cannot start.** The board was due and the courier lost it.

### The five assumptions everything else rests on

Each is load-bearing: if one is false, work already built has to change. None can
be answered without hardware.

| # | Assumption | Where it came from | What breaks if false |
|---|---|---|---|
| 1 | `esp_wifi` can switch between promiscuous sniffing and station mode **without a reboot** | [PHASE5-ANALYSIS](PHASE5-ANALYSIS.md) §1.1 | The whole no-reboot mode design; switching Wi-Fi on would restart the co-processor |
| 2 | The P4 can drive **SDIO2 as a host while SDIO1 runs the microSD** | [PHASE5-ANALYSIS](PHASE5-ANALYSIS.md) §2 | The link transport; back to the UART re-mux that §2 deleted |
| 3 | The **SDIO2→UART re-mux** on the LILYGO board behaves as documented | [ARCHITECTURE](ARCHITECTURE.md) §2 | The fallback for #2 disappears too |
| 4 | ~~The **SKY13453 antenna switch** does not force LoRa and the C6 to share a path~~ **ANSWERED — it selects between the on-board LoRa antenna and the MMCX socket, and has nothing to do with the co-processor.** Measured on the device; see [BOARD-BRINGUP](BOARD-BRINGUP.md) | [ARCHITECTURE](ARCHITECTURE.md) §2 | — nothing; the radio model stands |
| 5 | `WakeUp` is readable as a GPIO at boot | [PHASE5-ANALYSIS](PHASE5-ANALYSIS.md) §1.1 | Only affects the rejected strapping option — the least costly of the five |

### Then, in order

- Flash both chips; confirm the link comes up and the mode negotiation works.
- The Phase 5 gate: a real transmitter appears per technology; the notification
  fires; the toggle stops the receiver; switching to Wi-Fi mode gets an IP and
  switching back restores Remote ID.
- Check the two `SIGN CHECK` sites in the Level app against real gravity.
- Camera and Recorder against real hardware — the simulator deliberately fakes
  neither.
- Power budget and a soak run.

## Phase 8 — T-Display-P4-AIR  ⚙️ 🟠 · no longer blocked on the driver

**The driver blocker is gone.** It was real of the published v2.1.0, whose manifest wired bus
drivers only for `T_DISPLAY_P4`. The commit now vendored under `libraries/`
([`2a039bd`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/commit/2a039bda881b8ec07b15ae3d6b39134af4b5a65e),
v2.1.1) supports AIR, and the `usp_*` / `stsw-st25rfal002` components it needs are vendored beside
it as submodules. **The AIR target builds and links** — `build_t_display_p4_air/aether.bin`,
2.7 MB, 74% of the app partition free.

What remains is hardware and the peripherals nobody has wired yet, not a missing driver.

- Complete AIR bring-up in `board/` (LR1121, GNSS, QMC6310N/BHI260AP, ES8389, AXP517).
- ~~**The C5 build** of `coproc/firmware` for Remote ID on AIR.~~ **Built** — the same tree with `esp32c5` as the target, the 5 GHz channels in the sweep and the band derived from the channel instead of hard-coded to 2.4. 988 KB of a 1.875 MB slot. Unflashed: no AIR board.
- **NFC** (`app_nfc`, ST25R3916 via ST RFAL over I2C): read UID/dump ISO14443A/B + ISO15693, save
  to `/sdcard/nfc`, emulate saved cards. v1 = read/save/emulate; MIFARE key attacks later. AIR
  first (the base+keyboard variant, ST25R3916 on SPI, stays backlog).
- **Infrared** (`app_ir`, RMT + NEC): learn a code, save to `/sdcard/ir`, replay.
- Fold AIR into the Phase 7 integration/soak pass.

**Gate:** all cross-target apps run on AIR; C5 sniffer detects Remote ID; NFC reads and re-emits a
card UID; IR learns and replays a remote button.

---

## Phase 9 — T-Display-P4 V2.0  🟠 · builds, unverified, no board

**What happened.** `lilygo_device_driver` 2.3.0 (2026-09-10) added a second
hardware revision of the base board. Different co-processor (C5), PMIC
(AXP517), codec (ES8389), radio (LR2021) and backlight (SY7200A), and no RTC.

**What 2.3.0 got wrong about it, and this phase copied.** 2.3.0 compiled the
keyboard expansion, the NFC reader and every motion sensor for V1 only, and this
phase read that as "V2 deletes the NFC reader, the IMU and the keyboard". The
driver's next week (`8ce6b4d`, `f13a77d`, 2026-09-16/17) and LILYGO's own V2
firmware (`lilygobox-espidf` `4c28db0`) say otherwise: **the same keyboard
accessory fits V2** on its own pins, V2 has a **BHI260AP + QMC6309**, both
panels are detected, and the power key is GPIO 11. The full table is
[BOARD-BRINGUP §5d](BOARD-BRINGUP.md).

**The trap, and why it is written down here.** V1 and V2 are the *same* Kconfig
device — `CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4` is set for both — separated
only by a second choice, `DEVICE_VERSION_V1` / `_V2`, defaulting to V1. They
also share one C++ class, `TDisplayP4Driver`, whose members are `#if`-d on that
macro. So a V1-shaped call fails at the member, late and one file at a time, and
a V2 build that loses its `SDKCONFIG_DEFAULTS` does not fail, it silently
produces a V1 binary.

`board.cpp` splits three ways (`BOARD_IS_BASE` / `BOARD_IS_V2` /
`BOARD_IS_AIR`) with `BOARD_HAS_*` macros where boards genuinely overlap — now
including `BOARD_HAS_KBD_EXPANSION` and `BOARD_HAS_PANEL_CHOICE` for V1 + V2.
The accessory's files (`board_nfc`, `board_subghz`, `board_nrf_scan` and the two
Flipper SPI bridges) test for any T-Display-P4. The pins that differ and that C
files carry as bare numbers (GDO0 25/30, NFC IRQ 26/27) switch on the version
and are `static_assert`ed against the driver's.

**What is actually wired on V2**, as opposed to compiled:

| | State |
|---|---|
| Screen, touch, backlight, camera, SD, haptics | shared code; the AMOLED/TFT choice now follows the driver's detection as on V1 — believed right, unproven |
| Keyboard accessory — keyboard, backlight, LEDs, NFC, Sub-GHz, nRF24 scan | **the V1 code**, on V2's pins through the driver. Unproven |
| IMU (BHI260AP) / compass (QMC6309) | **wired**: accelerometer and gyroscope through the BHI260AP's FIFO (LILYGO's scales, 4096 LSB/g and ±2000 dps), compass through SensorLib, aligned to the accelerometer with LILYGO's table (`board_read_motion`). **Axes are LILYGO's, unmeasured here** |
| Power key (GPIO 11) | **wired** into `os_power`'s existing long-press state machine |
| GNSS (L76K) | **the V1 code, verbatim.** V2 moves the module's pins and adds a PPS line, so its constellation strap is unknown |
| Radio (LR2021) | sleep/standby only. V2's driver drops `RadioOperatingMode` — one part, soldered — so the call names the chip |
| Co-processor (ESP32-C5) | the AIR's image, unchanged. SDIO2 pins are identical to V1's (18/19/14–17), so `components/coproc` needed nothing |
| Power / battery (AXP517) | **not wired.** Same hole as the AIR. The driver now configures PD, charge current and NTC by itself; the external-battery selector (GPIO 8) is readable through `IsExternalBatterySelected()` |
| Audio (ES8389) | **not wired.** Same hole as the AIR |
| Volume keys (BOOT 35 / KEY 26), front LED, OTG, USB Ethernet | **not wired.** LILYGO drives all four (`4c28db0`, `4eb7249`, `3560686`) |
| RTC | **absent by design** — V2 uses the P4's internal RTC. `board_rtc_*` returns false, as on the AIR |

**Gate:** a V2 board boots, the panel comes up, the peripheral row in Settings
reports what §5d says is there, and the keyboard accessory types. Nothing before
that is a claim.

---

## C · Codes, and the apps they feed  ✅ all four rounds done

Four rounds, agreed 2026-08-03. Reading and writing 2D codes, and the two
personal-data apps that make a scanned code worth something.

**The library is ours on purpose.** `components/codes/` rather than a vendored
QR decoder, because the intent is to grow into 1D barcodes and possibly Data
Matrix, and the parts that would be shared are exactly the parts a QR-only
dependency hides: adaptive binarisation and GF(256) arithmetic are roughly 40%
of a barcode reader, and payload parsing does not depend on the symbology at
all. Adding EAN-13 afterwards should be one file, not a project.

The two halves are not the same size. The encoder is ~800 lines, deterministic,
and verifiable against any phone. The decoder is ~1800 plus real tuning, and is
the only part that needs photographs to be believed. Hence the split below.

**Nothing a code says is ever executed on its own.** A code describes something;
what happens next is always an explicit tap. This is not only a safety position:
there is no browser here, so a URL could not be opened even if we wanted to.

### C1 — Generate  ✅ done

`components/codes/`: `gf256.c`, `qr_encode.c`, `payload.c`. QR model 2, versions
1–20, all four error-correction levels, numeric/alphanumeric/byte modes.

Three places to share from, and no more: a Wi-Fi network from Settings (you type
the password — the device does not know it), a note, and the GNSS position as
`geo:`. One shared code view, screen brightness raised while it is open and
restored on the way out.

**Capped at version 20** — about 660 bytes in byte mode at ECC M. On a 540 px
screen that is 5 px per module, which any phone reads. Version 40 would hold
1273 bytes at 2.8 px per module, which is a lottery. A note longer than the cap
says so instead of drawing something unreadable.

Built and verified. The encoder was judged by macOS's Vision detector — 62
symbols, four correction levels, three modes, seventeen versions, all read back
byte for byte, with a deliberately corrupted table entry as the control. All
three sharing points work end to end: the code is read back out of the
simulator's own framebuffer, so what is verified is what reaches the panel, not
what the encoder believed it produced.

`os_codeview` draws the symbol at exactly its final size rather than scaling an
image — LVGL's transform interpolates, and an interpolated QR is a blurred QR.
It raises the panel with `board_set_brightness()` and NOT
`os_power_set_brightness()`, which persists: turning the screen up to be
photographed must not rewrite the user's preference. It takes a wake lock for
the obvious reason.

### C2 — Read  ✅ done

`bitmap.c`, `qr_detect.c`, `qr_decode.c`, plus the payload types.

Camera scans whenever it is open, four times a second, **on its own task** — a
scan must never run on the LVGL thread. The Gallery scans the RGB565 buffer the
viewer already decodes, so it costs nothing extra there. One code goes straight
to its information; several go to a list first.

One information view with nine faces: Wi-Fi, location, link, text, long text,
contact, event, phone/SMS, and unrecognised — which is the common case in the
wild and gets shown raw rather than guessed at. Actions that this device cannot
perform are visible but off, **with the reason written on the button**, because
a touch screen has no hover to hide an explanation in.

The link screen separates the host from the rest of the address and colours it.
A QR is unreadable to a person, so the destination is the only defence against a
code stuck over another one; it is the reason `open` would not exist here even
with a browser.

Also in this round: `app_notes_create(text)`, so reading a code can end in
something saved rather than only copied.

**Test corpus comes from C1.** Our own encoder generates the QRs, and rotation,
perspective, blur, noise and low contrast are applied to them. Reproducible, and
ships no third-party images — the same rule as the Music fixtures. It proves
synthetic robustness and *not* real photographs; only the board closes that.

**Not supported, deliberately:** Micro QR, Kanji mode, QR model 1, Structured
Append, and Data Matrix / Aztec / PDF417.

**Where it stands.** Through `codes_scan_rgb565`, which is the entry point the
Gallery and the camera actually call, the reader decodes **164 of 165** corpus
images. Through `codes_scan_gray` it decodes **162**; the difference is two
noisy images, and it is not luck — 5-6-5 quantisation rounds the luma to six
bits and that is enough to stop per-pixel noise breaking the finder ratios.

Clean, rotated by 7 degrees, rotated by 90, blurred, dimmed, lit by a gradient,
small at three pixels a module, noisy, and 17 of 18 strong-perspective images
all read.

The one that misses is `long_e3_persp`: version 12, 65 modules at 6.4 pixels a
module, under the full keystone. Its size is now estimated correctly and its
finders are found, but one homography cannot describe 65 modules that
accurately — the far modules land near four pixels. Big symbols are normally
gridded piecewise from *all* their alignment patterns (version 12 has six per
axis) rather than from a single four-point map, and that is what this last image
wants. It is a real piece of work, not a tweak.

**The Gallery reads codes and the information view is built.** Opening a photo
scans the RGB565 the viewer has already decoded -- so it costs nothing extra --
and a banner appears over the picture naming what was found. `os_codeinfo` is
one screen for all nine payload types, with the actions this device can honestly
perform and the ones it cannot shown off with the reason written on the button.
`os_notes_import` puts text into Notes from anywhere in the OS.

**The camera scans the preview**, on its own task at four scans a second. It has
to be a task: a scan is tens of milliseconds against a 30 fps preview, so doing
it in the UI timer would drop every third frame. The scanner copies the newest
frame under the lock and scans the copy — the capture task rewrites the shared
one thirty times a second, and a scan reading it in place would see half of two
frames. Same banner as the Gallery, same rule: nothing is ever acted on, the
banner says what was found and waits to be pressed. It clears after eight empty
scans running, because a code at arm's length drops out for a frame whenever the
hand moves and a banner that flickers is worse than one that lingers.

Verified in the simulator against a real code held to the Mac's camera.

**A task-lifecycle bug went with it.** `on_destroy` set a stop flag and returned;
`on_create` started a capture task only `if (!s_running)`. Since
`board_camera_get` waits for a frame before giving up, leaving the camera and
coming straight back caught the old task still running, started nothing, and
then the old task exited — a dead preview until the app was left and entered
again. Both tasks now carry the epoch of the opening they belong to and retire
when it is no longer current, so the new pair always starts and nothing waits on
the UI thread for the old one.

Six separate faults were found in the reading path, and every one of them was
located by comparing against known truth at a stage rather than by reading the
code: a transposed axis (image Y grows downward, so the cross product's sign is
the opposite of the textbook one), thirty format modules being counted as data
(they sit in row 8 and column 8, just outside the corners the map was marking),
and a module size averaged over diagonals whose steps cover sqrt(2) pixels.

Through all of them, across all 165 images, it produced **zero wrong text and
zero false positives**. That was the half worth having correct first, and it
stayed correct through every change below.

**How perspective was actually fixed, after eight wrong guesses.** The corpus
warps the top edge in by 14% of the frame — a harder keystone than a phone held
at a normal angle produces. Every one of the eight rejected hypotheses assumed
the fault was the fourth corner, the one with no finder under it, and every one
of them tried to *locate the alignment pattern* in the picture and put the
corner there. All eight failed, because under a strong keystone the pattern sits
exactly where the current guess is worst: the search looks in the wrong place
with the wrong probe size.

Two things were wrong, and neither was the one being chased.

*The version was one out.* `guess_size` divided the span between two finder
centres by a module width averaged over all **three** finders. Under a keystone
the span is foreshortened while an average that includes the third finder is
not, so the count came up short — by a whole version on **13 of the 18** tilted
images, and every one of those 13 failed to read. This had been invisible for
the whole investigation because nothing ever printed the estimated size next to
the true one. One line of diagnostic output ended eight hypotheses.

*The fourth corner was also wrong,* as suspected, but it is findable without
ever locating the alignment pattern. `qr_refine` scores a candidate grid by
**crispness**: for every module, how far its 3x3 vote is from unanimous. A grid
that sits right reads nine-for-nine almost everywhere; a grid that is off
samples across module boundaries and the votes split. It needs no known modules
at all, so it can be asked about the data area — which is most of the symbol,
and is nowhere near where the eight searches were looking. Coarse pass at one
module per step out to eight modules, then four halvings. On the 18 tilted
images this finds a perfect grid on 16 and a 2-module-error grid on a 17th.

Both fixes ship. `scan.c` also tries the neighbouring versions on failure and
lets Reed-Solomon adjudicate, as this code does everywhere else. All of it runs
**only after the cheap grids have failed**, so an image that already read pays
nothing.

**Measured honestly: `guess_size` earned no reads.** It corrects 13 of 18 size
estimates, but the corpus scores 162 with it and 162 without, because the
version-retry in the fallback was already absorbing the error. It is kept
because it is correct at what it computes and makes the first attempt the right
one, which matters for camera preview — not because it moved the number. Do not
credit it with the win.

**Also measured and not kept:** refining all four corners rather than only the
fourth. It costs 25% more time and recovers nothing.

Two cautions for whoever picks this up. One measurement in an earlier session
was taken across two different builds and briefly looked like a contradiction in
the detector; it was not — compare like with like. And a scoring function that
looked useless was simply miswritten: its finder test described a 5x5 alignment
bullseye rather than a 7x7 finder, so it charged 18 penalties to a *perfect*
grid and its minimum sat on garbage. Check an objective against a known-good
input before concluding the objective is wrong.

### C3 — Contacts  ✅ done

`/store/contacts.vcf` on the internal LittleFS partition, **not the card**: an
address book has to survive a missing microSD and an app reflash, which is what
that partition is for. One file rather than one per contact, because `os_store`
can only read and write, and because it is how `svc_alarms` already works.

**The file IS a .vcf.** Not a private format with an importer bolted on. Import
appends, export copies, and — the part that matters — properties we do not model
survive, because they are never discarded in the first place. `BDAY`, `ADR`,
`URL`, any `X-`: kept verbatim, shown read-only, re-emitted on export.

Flash wear is not the `aircraft_store` problem: that was a write per aircraft
sighting, continuously. This is a write per deliberate action, tens per year.

**`os_store` needs `remove()` and `rename()`.** Without write-to-temp-then-rename
a power cut mid-save takes the whole address book with it.

Reads vCard 2.1 / 3.0 / 4.0 — line unfolding, `QUOTED-PRINTABLE` and `BASE64`
(2.1 encodes accents that way constantly), `\n \, \;` escapes, structured `N`
and `ADR`, `CHARSET`, many cards per file, and the `item1.TEL` group prefix iOS
exports. Writes vCard 3.0 in UTF-8, which both iOS and Android accept.

Fields: given and family name, organisation and title, several phones and emails
with labels, and a note. The name is split in two rather than vCard's five
because typing on this screen is expensive and two is the minimum that sorts a
list correctly.

**Photos are discarded on import**, and the import summary says how many, so it
is not a silent loss. Initials on a colour derived from the name — the same
colour for the same contact, always. Storing them whole would need 40 MB for 200
contacts against a 5.8 MB partition.

Import from Contacts, scanning the card for `.vcf`; a summary of new, duplicate
and skipped is shown **before anything is written**. Duplicate means same
display name *and* a shared phone or email; either alone merges relatives.
Delete by swiping, the gesture Notes, Files, Gallery and Recorder already teach.

Sharing a contact as a code emits **MECARD**, not vCard: MECARD was designed to
fit in a symbol, and a vCard 3.0 with several fields passes the version-20 cap
easily.

**Not supported:** photos, groups, favourites, sync of any kind, automatic
duplicate merging, and calling or texting — there is no telephony and there will
not be.

**Built, and the analysis above holds** — with three corrections worth having
in writing.

*`os_store` did not need `rename()`.* `os_store_write` already wrote to `.tmp`
and renamed, so the atomicity the note was worried about was there. What it
did NOT have was atomicity: it called `remove(path)` first, leaving a window in
which no file existed under the name the reader looks for — a power cut in that
gap loses the book the dance exists to protect. LittleFS's rename replaces
atomically, as POSIX's does, and this partition is only ever LittleFS, so the
pre-remove is gone. `os_store_remove()` was added and is used to make an empty
book the file's absence rather than an empty file.

*Duplicate detection compares phone numbers from the right.* Requiring equal
length called `+34 600 11 22 33` and `600112233` two different numbers, which
is exactly the pair that arises when one phone stores the country code and the
other does not. Last nine significant digits, minimum seven.

*Counted lines are phrased "label: n".* "1 fotos" and "1 ya están" were both
wrong, and with six languages and no plural machinery the only phrasing that is
right for every number is `Fotos descartadas: %d`. Worth remembering for any
future screen that counts something.

**Verified**: 15 host-test groups on the parser, all with expectations derived
from RFC 2426, RFC 6350 and the 2.1 spec rather than from our own output. On
screen, with a generated fixture carrying the things that actually break a
parser — 2.1 QUOTED-PRINTABLE with a soft line break, iOS `item1.` group
prefixes, a photo, a duplicate written without a country code, a card with no
name — the import summary reported **6 new, 1 already here, 1 without a name,
1 photo dropped**, which is what the file holds. Sharing round-trips
end to end: contact → MECARD → QR → screen → read back by our own scanner,
accents intact.

**Where it went on Home, and why it is not at the end.** Contacts sits fourth in
the second row, immediately after Notes. The three personal apps — what you
write down, who you know, when you have to be somewhere — read as one run, and
that is worth the row boundary it pushes Calendar across. It also fills the grid
to exactly five rows of four and moves Remote ID down beside the two radio apps,
where it always belonged.

Inserting rather than appending costs almost nothing, and this is the part worth
knowing: the stored home order is a list of app **ids**, so anyone who has
arranged their icons keeps that arrangement and simply finds Contacts appended
at the end. Only a device with no stored order sees the shipped one at all —
which is also why the simulator showed Contacts last until its saved order was
cleared. That is the documented behaviour working, not a bug.

**The editor follows the phone convention, after a round of review.** Three
things were wrong with the first cut, all of them visible the moment it was put
beside iOS's:

*A phone's type has to be editable.* It was shown in the field's caption and
could not be changed, so a number imported as WORK stayed WORK. It is a picker
now — mobile, home, work, main, fax, other for a phone; home, work, other for an
email. The screen shows them translated and the FILE keeps the raw vCard TYPE,
so the card still means something to whatever reads it next. A type the card
carried that we do not offer (iOS writes plenty) lands on "other" rather than
disappearing from the list and changing silently on save.

*Only the rows that exist are shown,* with a green + to add another. Four empty
slots each for phone and email filled the screen with nothing and pushed the
note off the bottom. Each row carries a red − of its own.

*Birthdays are a modelled field.* BDAY used to survive as an unmodelled property
— preserved, but not editable and not shown as a date. It now parses every
spelling that arrives: 3.0's `1984-03-12`, 2.1's basic `19731129`, and 4.0's
`--0229` for a birthday with no year, which is how plenty of people record one
and which the editor keeps by leaving the year blank. The leap-year rule is the
Gregorian one, so 1900 is rejected and 2000 is not. A BDAY we cannot read is
still kept verbatim, because losing what we merely failed to understand is worse
than not modelling it.

**Not done, and deliberately**: photos, groups, favourites, sync, automatic
duplicate merging, and calling or texting.

### C4 — Calendar with real events  ✅ done

**Built.** `/store/calendar.ics` is a real .ics, for the reason the address book
is a real .vcf: import appends, export copies, and unmodelled properties
survive. `svc_calendar` owns the file, the events, the reminders and the
birthday index; `app_calendar` reads through it, which is what lets a reminder
fire with the app closed.

**`dirfmt` is shared.** vCard and iCalendar are the same RFC 2425 content-line
format — folding, the `NAME;PARAM=V:value` split, the group prefix, the
escapes. One copy, so a folding bug is fixed once. vcard's 18 test groups
stayed green across the extraction, which is what made it safe.

**The RRULE subset refuses to guess.** FREQ/INTERVAL/BYDAY/COUNT/UNTIL and
EXDATE are expanded; everything else — BYSETPOS, an ordinal BYDAY like `3MO`,
BYMONTHDAY lists — is marked opaque, kept verbatim, re-emitted intact, and the
event shows on its start date alone. Treating `3MO` as every Monday would put
an appointment on four days it is not on. The editor shows such a rule and
never offers it, so a tap cannot turn a rule we did not understand into one we
invented.

**Three timing rules in the service**, each written against a real annoyance. A
reminder more than an hour late does not fire, so a device switched on after a
week does not dump yesterday into the shade. A live reminder is UPDATED rather
than re-posted — `os_notify_update` changes the body in place — and only when
the phrase would actually read differently, three or four times rather than
sixty. And birthdays are not scheduled at all: they are a question about the
address book, asked at boot and on unlock, with the last day shown in NVS.
Because the lock screen is optional, the day-change tick is the second way in.

**Storage limits, and a bug they exposed.** Settings › Storage grew the
internal partition: usage, the item counts, and the prune (default one month,
count first, and an event that still repeats is never deleted whenever it
started). Writing that surfaced that Contacts discarded every `book_save()`
result — a contact stayed on screen looking saved and was gone at the next boot.
See C3. `os_store_read` returning -1 for both "missing" and "too big" was the
worse half: an unreadable file read as an empty book and the next save
overwrote it. Neither store writes over a file it could not read now.

**The arithmetic worth knowing**: 512 contacts and 512 events are about 330 KB
of a 5.8 MB partition, so the record caps bite long before the flash does.
"Nearly full" is a robustness path, not an everyday one — which is exactly why
it had to stop being silent.

**Verified on screen**, against a seeded .ics: a weekly MO/WE/FR class lands on
5, 7, 10, 12, 14, 17, 19, 21, 24, 26, 28 and 31 August; a five-day all-day
holiday covers the 13th to the 17th and stops; the opaque monthly rule shows on
the 17th alone. Deleting an event from the day panel took the file from four
VEVENTs to three and redrew the month. The prune counted 1 of 6 — the 2025
one-off — and left the 2019 series that still runs, then deleted exactly that
one.

**Not done, deliberately**: CalDAV or sync of any kind, attendees and
free/busy, VTODO/VJOURNAL, attachments, several calendars, and per-event time
zones. And creating an event could not be script-verified in the simulator
because it needs typing and `--tap` does not type; the refusal path (an event
with no title is not saved) and the delete path were verified instead.


The Calendar app becomes able to hold events rather than only draw dates, and
gains an entry point so a scanned `VEVENT` can become one. It can also read the
`BDAY` that C3 will already have been preserving without using.

### The property that ties them together

Each round switches a reason off rather than adding a screen. C2's information
view ships with "save contact" dark and the reason written; C3 lights it up
without touching that screen. C4 does the same for "add to calendar", and
associating with a Wi-Fi network — which belongs to Phase 5, not here — would do
it for "connect".

## Cross-phase / continuous

- Host unit tests kept green (`rid_link`, mesh crypto/parse, i18n completeness).
- Each app ships its i18n catalog with all initial languages.
- Power budget tracked as services are added (RAM in PSRAM, task priorities, sleep behavior).
- **UI metrics — specified, not built.** 🟠 [UI-DESIGN.md](UI-DESIGN.md) states
  what a layout has to hit: this is a 2× panel, so Material's 48 dp minimum
  touch target is **96 px**, and almost nothing in the OS meets it — the nav
  bar's back button is 52 × 45 px, a quarter of the recommended area. The
  document is written and **none of the shell work it describes has started**:
  the 40 px status bar carrying the title, the 96 px bottom bar with back and
  home, the landscape rail with a configurable side, paged Home, the spacing
  and type scales, and `--audit-touch` to enforce any of it. The type scale is
  additionally blocked on generating a second Latin-1 font face (APP-PATTERN
  §3). Sequence it as its own phase before the next batch of apps: every app
  built to the old metrics is another one to re-measure.
- **Shared UI components — analysed, not built.** 🟠 UI-DESIGN.md Part 2. Every
  modal in the OS is hand-built on `lv_layer_top()`: five of them, with five
  card widths, four radii, three card colours and two that have no scrim and so
  are not modal at all. The analysis says build `os_modal` (with a bottom-sheet
  variant, which covers the filter panel case), `os_empty` for the thirteen
  apps that have an empty state, and `os_actionbar` *after* the shell above;
  and it says **not** to build a configurable dialog or a confirmation
  component, with the reasons. Enforced by one greppable rule: outside
  `os_modal`, `os_notify` and `os_input`, nothing calls
  `lv_obj_create(lv_layer_top())`.
- **Bug: the PIN modal draws boxes instead of accents.** 🔴 Confirmed on screen.
  `ask_pin_to_clear()` in `app_settings.c` pins no font on a top-layer overlay,
  so Settings › Bloqueo › Borrar shows `PIN (6 d□gitos)` in Spanish and
  Portuguese — the fourth instance of the APP-PATTERN §3 layer-top trap.
  `--audit-fonts` reports `0 bad` because it cannot reach a modal that needs a
  PIN set and a tap to appear. A one-line fix where it is; UI-DESIGN §13 is the
  fix that stops it recurring. Very likely a fifth: the lock screen's French
  swipe hint, unverified because no check in the repo can render that screen.

## Deferred / backlog

> **IEEE 802.15.4 capture — decided against, 2026-09-04, and not a backlog
> item.** The co-processor does have the radio, and
> [PHASE5-ANALYSIS.md](PHASE5-ANALYSIS.md) §8.3 costed it honestly: a separate
> protocol on the same 2.4 GHz front end, so a genuine third **mode** that
> cannot run beside Remote ID rather than another filter on the same reception.
> That price is the reason. Every hour spent on it is an hour the Remote ID
> receiver is off, on a device whose whole point is that it is listening — and
> nothing was asking for Thread or Zigbee. `RID_LINK_MODE_154` is gone; the
> value it held is now `RID_LINK_MODE_QUIET`, which is what the OTA quiesce had
> been using it for all along.
>
> Rejected in the same analysis, and still: Thread border router (stationary
> mains infrastructure, the wrong device shape) and Matter controller (a
> product, not a feature).

- **BLE scanner + unwanted-tracker detection, and Wi-Fi survey.** *(Partly built
  — see the note at the end of this entry.)* Cheaper than
  they look: PHASE5-ANALYSIS §8 shows they receive *exactly* what the Remote ID
  sniffer already receives and simply keep what it discards, so they run
  concurrently with Remote ID rather than as separate modes. The real cost is
  link bandwidth — the C6 must deduplicate and rate-limit before sending — which
  means `rid_link` needs message types for non-RID observations **from the
  start**.
  > **Shape (§10, revised):** **two apps.** §9 proposed a single `app_scan` with
  > a Bluetooth tab and a Wi-Fi tab; once the requirements became specific — EMA-
  > smoothed RSSI, log-distance estimates, manufacturer-data parsing, a channel-
  > overlap graph, a signal-over-time graph and channel rating — Wi-Fi alone
  > became a four-view app, so `app_ble` and `app_wifi` are separate.
  > Tracker detection is still **not** an app: it is `svc_trackers` (a background
  > watch that correlates a repeated address against the GNSS fix), a Settings
  > toggle, a notification, and a flag on the row in `app_ble`. The value is the
  > alert, not a screen. Its limitation — trackers that rotate their address
  > quickly are not caught — belongs on screen, like the Alarms banner.
  > Two things fall out of §10 and are cheaper to honour early than to retrofit:
  > the EMA / distance / channel-rating maths belongs in a host-tested
  > `scan_metrics` component, and the OUI (~35,000 entries, ~1 MB) and Bluetooth
  > SIG company tables must be **files in `storage`**, not arrays in flash.
  > **Alcance cerrado de `app_ble` (§11.10):** v1 son 15 pantallas, todas en
  > escaneo **pasivo** — lista ordenable, ocho detalles (uno por tipo de aparato),
  > filtros, caché de identidades, ajustes y el aviso de rastreador. Las 7
  > pantallas de GATT van con el diferido de abajo. El ajuste de polling no se
  > construye.
  > **GATT extraction (§11)** — reading model/firmware/serial/battery from the
  > Device Information Service — is **feasible but deferred**, and deliberately
  > not part of `app_ble` v1. It is the one part of the scanner that *transmits*,
  > so Remote ID goes deaf while a connection is open, and the headline devices
  > (AirPods, Watch, HomePod, anything paired and in use) refuse anyway. Scope it
  > as a developer's tool — one device, explicit action, never a sweep. **What
  > must be reserved now** is a request/response message class in the link: it is
  > currently C6→P4 telemetry only.
  > **80/160/320 MHz cannot be observed on the base board** — those widths exist
  > only in 5/6 GHz and the C6 is 2.4 GHz only; HT40 is the ceiling here, and the
  > AIR's dual-band C5 is what lifts it.

  > **Built so far (host-tested, no board):** `scan_metrics` (EMA, log-distance,
  > channel crowding), `ble_adv` (advertisement parser, ASan-clean against
  > hostile payloads), `scan_table` (dedup, ageing, deterministic order),
  > `svc_scan`, `app_ble` (list, detail, sort) and `app_wifi` (four views).
  > **The feed is synthetic and every screen says so** — there is no C6 firmware,
  > no SDIO link and no board, so nothing here has seen a real advertisement.
  > `svc_trackers` and its alert are **built** — host-tested, and the story
  > asserts the watch is running. Still to come: filters, the identity cache,
  > the decoded per-kind payload `app_ble`'s detail screens need, and then
  > everything that needs hardware.

- **A "Red" app — who is on this network. Implemented, awaiting hardware verification.**
  A host list for the LAN: address, name, MAC, vendor, round-trip time, and how
  the host answered. Plus ping and traceroute against anything, local or not.

  **What made it look worth doing.** The pieces are mostly already here.
  `vendor_db_oui()` names a maker from a MAC and is host-tested. `etharp_get_entry()`
  walks lwIP's small ARP cache. The app runs a bounded ARP sweep, mDNS queries,
  ICMP ping with RTT history, a TCP check of eight ports and a route trace.
  Ping and route accept IPv4, DNS names and `.local` names. `esp_ping` does not
  expose Time Exceeded replies as hops despite allowing a configurable TTL, so
  traceroute matches the quoted probe in raw ICMP replies instead.

  **What the fields are actually worth**, since the obvious list does not
  survive contact:
  - *Hostname* is the second most valuable field after the address, because
    `192.168.1.35` says nothing. It comes from mDNS (which is what names Macs,
    printers and everything domestic), reverse DNS (works when the router
    resolves its own DHCP leases) or NetBIOS. **mDNS is now a dependency**;
    reverse DNS and NetBIOS remain outstanding.
  - *MAC and vendor* are only true for the local segment — anything routed
    returns the router's MAC — and a phone with a randomised MAC has no vendor.
    Both need saying on screen or the field lies.
  - *"Up/down"* is redundant: being in the list IS up. What is worth showing is
    HOW it answered — ARP, ICMP or TCP — because a host that answers ARP and not
    ICMP exists and has a firewall, and that is information.
  - *OS guess* is the one to refuse in its usual form. Real fingerprinting needs
    crafted packets and a signature database of megabytes. The honest version is
    the TTL bucket — 64 Linux, 128 Windows, 255 network gear — which is a hint,
    is defeated by hop count, and must be labelled as one or dropped. Same rule
    as the opaque RRULE and the carried Wi-Fi band: do not guess in a field that
    reads like a fact.
  - Missing from the obvious list and worth more than the OS guess: **open ports
    from a short fixed set** (631 open is a printer), **advertised mDNS
    services** (better still — the device saying what it is instead of us
    inferring), first/last seen for consistency with `scan_table`, and marking
    the gateway and ourselves.

  **No LAN topology.** On one L2 segment there is nothing to draw: everything is
  one hop away and the switches are invisible. A star with the router in the
  middle is decoration. Traceroute IS real topology — a path is genuinely linear
  and draws itself as a list of hops — so that is where the idea belongs.

  **The active-scan boundary.** An active sweep is different in kind
  from what this OS does today: the Wi-Fi and BLE scanners are passive, and a
  host sweep sends packets to machines that did not ask, which trips an IDS on
  any corporate network. Default to the network we are actually on, derived from
  address and mask with no free-range field. The app states that Explore sends
  ARP requests. The Wi-Fi station backend now exists and the launcher gates
  the app on an active IPv4 connection through either transport.

  IPv6 is out: NDP discovery is a different mechanism and half-doing it is worse
  than saying no. `svc_netscan` owns network work off the LVGL task and
  `app_net` presents its snapshots. The simulator builds the screens without
  probing the host's LAN. The LAN list now shows per-host RTT, gateway/self
  labels and a known MAC manufacturer. The V2 image builds with 21% of its app
  partition free. **Still open:** hardware checks for both interfaces, name
  coverage beyond advertised mDNS and persistent first/last-seen timestamps.

- Meshtastic v2 is **no longer backlog** — it is phase 6v2 in the table above, because the DM
  privacy gap is a correctness problem rather than a feature somebody might want.
- **Keyboard accessory RF apps:** the physical keyboard itself lands in Phase 1. **2.4 GHz
  (nRF24L01) is done** — see the row above and [ESPECTRO.md](ESPECTRO.md). Still backlog is
  whatever is left of **sub-GHz (CC1101)** and NFC via its ST25R3916. Note these RF chips share
  SPI1 with the SX1262 (LoRa), so bus arbitration is part of the work.
- Cellular app (nRF9151) on AIR.
- MIFARE Classic key cracking / magic-card cloning on NFC.
- CJK/Cyrillic languages (per-language SD fonts).
- Ethernet-based features on the base board.
