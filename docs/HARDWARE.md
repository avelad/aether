# Hardware: the boards, measured

> **Facts and measurements, not status.** What works on each board lives in
> [ROADMAP.md](ROADMAP.md). This document is what the hardware is when measured
> — which is not always what the datasheet or the vendor driver says — plus how
> the LILYGO driver is used and the questions still open.
>
> Unless a variant is named, the measurements describe the V1 test unit. **V2
> and the AIR have not been officially released by LILYGO yet**, and neither has
> run Aether here: §§5d–5e are read from LILYGO's published driver and
> repositories, not measured.

---

## 0. The V1 test unit

From the board's own log rather than from a datasheet:

| | |
|---|---|
| Silicon | **ESP32-P4 rev v1.0** — pre-production. efuse block rev v0.3 |
| Panel | **RM69A10 AMOLED, 568×1232** (a second V1 has the HI8561 TFT) |
| PSRAM | 32 MB, hex (x16), 200 MHz, AP vendor die |
| Radio | SX1262, auto-detected by the driver (the second V1 has an LR2021) |
| Gauge | BQ27220 |
| microSD | 4-bit bus, sector 512 |
| Internal heap after boot | ~198 KiB free, plus the 32 MB PSRAM pool |
| Ethernet | IP101, up ~13 s after boot |

**The AMOLED is its own light source**: brightness is a DCS command, which is
what `board_set_brightness` does when `screen_type()` is not `kHi8561`. The
readiness table asks for a backlight only on the HI8561, so an AMOLED board
reports no missing peripheral.

### Boot time

`Init(kSync)` takes **5180 ms**, and the device shows nothing until it returns.
Most of it is two things: the L76K (2.6 s — `InitL76k()` opens the UART at 9600,
waits out a sentence that never comes, because the module keeps 115200 while the
3V3 rail stays up, then retries at 115200) and the driver *printing* (both
LILYGO libraries `printf` every bus configuration and chip ID, 22.8 KB during
`board_init()`, on a 115200-baud console that blocks the writer). So:

- V1's `board_init()` runs the same parts in the same order as
  `InitDrivers(kSync)` itself (`driver_init_v1()`), minus the L76K and minus the
  driver's own 52 MHz card mount. At boot the receiver is only put to sleep;
  `board_gps_start()` identifies it on first use, on the gnss task (2.5 s), and a
  failure there reaches `board_degraded()`.
- `CONFIG_LILYGO_DEVICE_DRIVER_LOG_LEVEL_WARNING` and
  `CONFIG_CPP_BUS_DRIVER_LOG_LEVEL_WARNING` in `sdkconfig.defaults`. Set them to
  INFO to debug a driver.

Driver init takes **1434 ms**, and `app_main()` returns at 4.5 s. **`kAsync` is
not used**: it runs every part's init in its own task at once, and the XL9535's
`GpioWrite()` is an unlocked read-modify-write of a port that carries the SD
power, the co-processor enable, the radio reset and the GNSS wake line together —
two tasks writing the same port can lose a bit. It would also leave every reader
of `Is*Ready()` unable to tell "not yet" from "failed". V2 and the AIR call
`Init(kSync)`.

### The panel lights only with the stream running

`Rm69a10::Init()` ends its sequence with `SLPOUT` and `DISPON` and *then* calls
`StartTransmit()` to bring the DPI stream up, so `DISPON` arrives with no video
behind it, and this panel does not stay on through that; the sequence also sets
brightness to 0. Every software check passes regardless — `InitRm69a10 success`,
DCS writes, DSI transfers, flush-ready, correct pixels in the frame buffer —
while the panel stays black. LILYGO's application re-issues `SetScreenSleep(false)`
(`SLPOUT` then `DISPON`) once the stream is running, and so does Aether.

The check that settles a dark panel is solid colours pushed straight at it,
before LVGL draws anything: every other instrument confirms what was *sent*, not
that the panel is *emitting*.

### Stack frames

A frame larger than its task's stack faults only once there is data in it, so it
is not found by reading. The tree is checked with **`-Wframe-larger-than=4096`**
on all three P4 targets; large locals (a day's calendar events, a QR decoder's
working set, Sub-GHz's signal list on the LVGL task) live in static or PSRAM
buffers instead. Two frames are over the threshold by design, both on the LVGL
task with 16 KB of stack: `draw_aircraft()` (~4.5 KB) and `vcard_parse()`
(~4.4 KB). **Re-run that flag after any work that adds buffers.**

### GNSS

**The constellation is a hardware pin.** L76K hardware manual §3.2, pin 18
`SET`: **floating selects BeiDou + GPS, low selects GPS + GLONASS.** V1 pulls it
low, so the receiver emits `$GPGSV` and `$GLGSV` and no BeiDou, and there is no
constellation setting. **PCAS04 does not persist** — the manual says so
(「掉电不保存」, not saved across power loss).

**C/N0 decides a fix.** The signal view prints dB-Hz beside each bar. Demodulating
the 50 bps navigation message needs roughly 35–40 dB-Hz; below 30 a satellite
cannot deliver its ephemeris, and a receiver that never demodulates one never
fixes, however many satellites it lists. A receiver correlating noise lists
satellites anyway: elevation and azimuth empty, a set that churns, PRNs that
cannot be visible from where it is (QZSS from Spain). On the V1 test unit an
outdoor capture showed exactly that — median C/N0 27 dB-Hz, GPS peaking at 33 —
and the cause was the antenna path, ~10 dB short.

**Open:** two GLONASS satellites (70 and 86) reported at the same strength,
nearly the same position, for more than a day — impossible for an 11 h 15 m
orbit. Unexplained.

**Why not ESP-IDF's `nmea_parser`.** In `parse_gsv`,
`index = 4 * (esp_gps->sat_num - 1) + item_num / 4` depends only on the message
number within its own GSV group, with no constellation dimension: `$GBGSV,3,1,…`
overwrites the slots `$GPGSV,2,1,…` has filled. `num` is `uint8_t`, so BeiDou's
401–437 block truncates; the array holds 16; it installs and owns the UART that
LILYGO's driver already owns; and it is an example, not a registered component.
Aether's parser keys satellites by constellation and ages entries out.

**The L76K runs at 115200, not 9600.** LILYGO's driver falls back to putting both
the bus and the module at 115200. At 9600 the symptom is bytes with no complete
`$` sentence. **The wake pin is parked low by the driver** (`InitL76k()` writes
`kGpsWakeUp`, XL9535 IO11, to 0 — module asleep, UART silent);
`board_gps_start()` calls `l76k->Sleep(false)` and waits **300 ms** before the
UART is valid.

### The SKY13453 picks an antenna, not a radio

VCTL selects between two LoRa antennas: RF1 on the board and RF2 on the MMCX
socket — **high is the on-board antenna, low is the socket** (the polarity
`ALLFATHER-BV/wadamesh` documents for the same XL9535 pin, our
`kSky13453Vctl`). Measured by alternating the two once a minute for eight
minutes, logging the sender of each packet: moving VCTL changes what is heard,
and on the one node heard by both with a usable sample the external antenna is
4 dB stronger. The co-processor's path is unaffected.

**Every boot selects the on-board antenna**, because transmitting into an empty
socket damages a PA, and a device that remembered "external" would do that the
first time somebody unscrewed the antenna. External is a session choice in
Settings › Antennas (V1), and whichever is chosen serves both directions.
Only that control moves the switch: Meshtastic, Air traffic, Espectro,
Sub-GHz and the Walkie share the choice, and switching any of them off and
on keeps it until the next boot.

### Two pin names that differ between sources

`wadamesh` and LILYGO's driver agree on fourteen of sixteen XL9535 pins:

| Pin | wadamesh | LILYGO driver |
|---|---|---|
| IO6 | `IO_5V_EN` | `kAudioPowerEn` |
| IO10 | `IO_VCCA_EN` | `kUsbPhyPowerEn` |

Nothing needs the answer; if a power-rail question ever appears, this is the pair
to be suspicious of. `wadamesh` also power-cycles the rails at boot, which
nothing measured here needs.

---

## 1. The two questions that shape the design — answered

**The antenna switch.** The SKY13453 does not force LoRa and the co-processor to
share a path, so Meshtastic is not exclusive with Remote ID: it selects between
the on-board LoRa antenna and the MMCX socket (§0).

**Does screen-off cut the backlight?** On the RM69A10 **AMOLED** the panel is the
light and brightness is a DCS command. On the HI8561 TFT (the second V1, and the
AIR) the backlight is a separate PWM driven with LILYGO's quadratic map and 10 %
floor. What remains to measure on the AMOLED is whether panel sleep saves
meaningfully more than blanking (§3).

---

## 2. Airplane mode reaches the rails

`os_radio_apply()` runs at boot and `rails_follow()` after every change, so the
co-processor rail follows the preference. Measured on V1:

- With airplane mode on, the C6 does not answer on SDIO (28 ms); with its rail
  on, the same attempt answers in 34 ms, so the method tells a live chip from a
  dead one. Leaving airplane mode and switching Remote ID on brings the link back
  in ~1.8 s (the 1.55 s power cycle in `coproc_start()` plus enumeration), with
  both ears hearing again.
- **The rail is released through whoever holds the link.**
  `os_svc_set_coproc_release()` asks the station and the receiver to stop, and
  the last one off the link cuts the rail in `coproc_stop()`. No bus errors, the
  station disassociates cleanly, and the chip does not answer afterwards. Cutting
  the rail under a running link would produce SDIO timeouts and a station status
  still saying *connected*.
- **A boot in airplane mode does not power the C6**: the update sync waits until
  a co-processor radio is switched on (`os_update_radio_on()`), or until an I/Q
  session or a 2.4 GHz sweep powers the chip with every radio off: that waits
  for the sync first (`os_update_before_coproc()`), so an app never meets the
  image of a previous system.
- **The link's DMA buffers are taken at boot** (`coproc_init()`), whether or not
  a radio is on. With an app from the card open, the largest free DMA block on
  V1 is 6 KB and the receive buffer is 8 KB: asked for only then, every request
  fails on a link that came up.
- **The link shares its SDMMC controller with the microSD**, and
  `sdmmc_host_deinit_slot()` counts slots without checking which one it is
  given. `coproc_stop()` may run twice in a row, so it gives its slot up once
  per start; a second time would shut the controller down under the card.
- Switching Wi-Fi off alone (Bluetooth still on) drops the station, and the
  receiver comes back with the BLE ear only.

Cutting the rail reboots the co-processor, so leaving airplane mode is a cold
start: ~1.8 s, short enough not to need the chip's own sleep instead.

---

## 3. Power policy, per peripheral (V1)

The driver calls are in `device/t_display_p4/driver.h`. V2/AIR have different
audio and battery paths (§§5d–5e).

| | State | Why it matters |
|---|---|---|
| Audio | **done** | `SetEs8311OperatingMode()` on all four paths: `kPlayback` when a track starts, `kCapture` when recording, `kSleep` on both stops. Stopping the I2S channel stops the *data* and powers nothing down — the ADC, DAC and analogue bias would stay on. Every capture sets the ADC scale-up (reg `0x16`, digital, 6 dB a step) to 30 dB, LILYGO's V1 value; `InitEs8311()` leaves 18 dB. Measured on V1 against the same sound: +12 dB, speech from a nearby speaker peaks at −16 dBFS |
| IMU | **done** | It follows the screen. Auto-rotate reads the accelerometer continuously whatever is on screen, but a device in a pocket has nothing to rotate, so `os_power` sleeps it with the display |
| GNSS | **done** | `board_gps_stop()` calls `l76k->Sleep(true)` and `svc_gnss` runs a hold-based power policy |
| Screen | open | `SetScreenSleep(bool)`; the panel is the light on the AMOLED, so what is left to measure is whether sleep beats blanking |
| Power off | **built** | The power menu calls `board_prepare_power_off()`. V1 has no power button — `OS_POWER_BUTTON_GPIO` is -1 and the task does not start; the Power tile opens the menu. V2/AIR use GPIO 11, active-low (§5c) |
| Boot | **done: 1434 ms driver init** | L76K identified on first use, driver logging at WARNING (§0) |

*Each needs a current measurement either side to be worth anything. **A power
change nobody measured is a power change nobody made.***

---

## 4. Boot that degrades, and touch gestures

**Per-peripheral init status.** A peripheral that fails to initialize does not
stop the device: `board_init()` logs it at WARN and Settings › About shows it as
a red row. **The screen is the one exception**: with no panel there is nowhere to
report anything. `AETHER_SIM_DEGRADED="haptics, GNSS, radio"` makes the row
visible in the simulator.

**Touch gestures.** The touch API exposes `gesture`, `edge_touch` and
`SetGestureWakeEnabled(bool)`. A double-tap to wake is a real feature on a device
whose only other way in is a touch or, on V2/AIR, the power button; edge events arrive as events, not as
phantom touches at (0,0), which the simulator cannot reproduce.

---

## 5. What LILYGO's own application does

`lilygobox-espidf` runs on the same driver; read as evidence, not as a shopping
list.

- **Power-off charging.** `db6d89c` boots into a minimal charging screen when the
  device is plugged in while off — five seconds at 30 % brightness, then dark —
  using the driver's `InitMinimal()` (expander, power path, regulator, gauge).
  **Aether has no behaviour for a device plugged in while off.**
- **Restart is not power-off.** `6e39211`: a restart must not run the power-off
  sequence — dropping the rails and coming straight back is a slower, more
  fragile reboot than `esp_restart()` (but see §7 for V2/AIR's deliberate power
  cycle).
- **Double-tap to wake**, `ea92927`: 350 ms maximum tap, 550 ms between taps,
  100 px radius.
- **The charging indicator.** On the AXP517 a status that goes false the moment
  the battery reports full makes a device on a cable at 100 % stop saying so.
  Aether reports an `external` power field and Settings uses it; the time
  estimate does not count down to empty while plugged in.
- **Touch failure.** LILYGO's AIR first tolerated a failed touch init (`9d74c11`)
  and later blocked startup on one (`a07d5da`) — both are defensible; Aether
  continues (§4).

## 5b. The microSD

**Removal is noticed by asking the card.** There is no card-detect line in use
(V2 declares one on GPIO 49, which Aether leaves alone; AIR assigns GPIO 49 to
KEY), so `board_sd_poll()` sends the card a status command about once a second
and takes two misses in a row as a removal. A reply is not enough: a card that
lost its supply for a moment can keep answering while stuck sending data, with
every read failing, so that state counts as a miss too and the card is powered
again. `stat("/sdcard")` cannot tell:
ESP-IDF answers for the root of a volume without touching the card, and on V1
it still succeeds 15 s after the card has lost power.

**The volume is parked, never unmounted.** `esp_vfs_fat_sdcard_unmount()` frees
the volume's mutexes and context under any task inside a file operation, so
`board.cpp` wraps it and `esp_vfs_fat_sdmmc_mount()`. On a removal it takes
FatFs's volume mutex, which waits for the operation in flight, and swaps the
disk behind the volume for one that is never ready: open files and new calls
get an error, and nothing is freed. When a card answers again, FatFs is first
made to forget the old one, so it cannot write that card's allocation table
over the new card, and then the real disk goes back. A file opened before the
removal stays invalid afterwards; its owner has to close it. Both paths go
through the driver, which owns the `sdmmc_card_t` and cuts the card's power.

Measured on V1 by cutting the card's power while two tasks read, wrote and
listed it without pause: **78 of 78** removals are noticed in 1.5–1.8 s and
bring the card back with its data intact, three of them from the stuck state,
and internal memory does not shrink. With ESP-IDF's unmount in its place, 9 of
15 removals panic.

**Open:**

1. **A card pulled by hand, and swapped for a different one**: the figures above
   cut the card's power rather than its contacts.
2. **USB mass storage** (LILYGO `1d4f883`) — Files is the app that would want it.

## 5c. The power button

**V1 has none.** Its `config.h` declares only BOOT 35, so `OS_POWER_BUTTON_GPIO`
is -1 there and `os_power_button_start()` returns without starting a task; the
Power tile opens the power menu.

**V2 and the AIR have one on GPIO 11.** V2's `config.h` declares BOOT 35,
KEY 26 and POWER 11; the AIR's declares BOOT 35, KEY 49 and POWER 11.
[`os_power.c`](../components/os_power/os_power.c) reads GPIO 11 on both as a
pulled-up input, low when pressed, following LILYGO's AIR HAL
([`power.cpp`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/1bf385bf148764dcbbb540d16a95967ca406ea0c/main/hal/device/t_display_p4_air/power.cpp)).
The state machine in `os_pwrbtn.c` has no hardware in it and is host-tested
through a bounce, a press held at boot, and the 49.7-day tick wrap. Short presses
toggle the screen, long presses open the power menu.

## 5d. The V2 board

> The V2 has not been officially released by LILYGO yet. Everything below is
> read from LILYGO's published driver and repositories, not measured.

V2 is a second revision under the same driver device choice, close to V1: the
keyboard expansion (keyboard, backlight, LEDs, CC1101, nRF24L01, ST25R3916) is
shared with V1 on V2's own pins, and LILYGO's own V2 HAL enables the accessory's
radios, reads V2's power key and two volume keys, runs OTG on both USB ports and
drives a USB Ethernet adapter.

**Infrared is planned, not declared.** [LILYGO's current V2 design](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/20#issuecomment-8170285695)
has an emitter and a receiver, the AIR's VSMY14940 and TSOP75338, tentatively on
GPIO 0 (TX) and GPIO 1 (RX). LILYGO confirms neither the pins nor the function
until its prototype tests finish, and expects every unit of a production version
to match. The published V2 schematic (2026-10-16) predates the change and the
driver does not declare it, so Aether has no infrared on V2.

### Board inventory and wiring reference

Sources: the
[V1 config](../libraries/lilygo_device_driver/src/device/t_display_p4/v1/config.h),
[V2 config](../libraries/lilygo_device_driver/src/device/t_display_p4/v2/config.h),
[AIR config](../libraries/lilygo_device_driver/src/device/t_display_p4_air/config.h),
[shared panel/camera config](../libraries/lilygo_device_driver/src/device/t_display_p4/config.h)
and the accessory configs for
[V1](../libraries/lilygo_device_driver/src/device/t_display_p4/v1/keyboard_expansion_config.h)
and [V2](../libraries/lilygo_device_driver/src/device/t_display_p4/v2/keyboard_expansion_config.h).
Detected alternatives are supported board configurations, not a claim that every
unit carries all of them.

| | V1.0 | **V2.0** | AIR v1.0 |
|---|---|---|---|
| ESP32-P4 silicon | v1.0 on the test unit; Aether targets v1.0–v1.99 | v0.0–v1.99 per LILYGO's OTA target; Aether targets v1.0–v1.99 (includes v1.3) | v3.1–v3.99 per LILYGO's OTA target; explicitly selected in Aether |
| Co-processor | ESP32-**C6** | ESP32-**C5** | ESP32-C5 |
| Charger / battery monitoring | LGS4056HDA + BQ27220 | **AXP517**, Type-C sink, NTC; PD/PPS policy exposed to the app | AXP517, Type-C sink, NTC |
| Audio codec | ES8311 | **ES8389** + NS4150 amp | ES8390 + NS4150 amp |
| Radio | SX1262 (or LR2021), autodetected | **LR2021**, fitted | LR2021, fitted |
| Panel / touch | HI8561 TFT 540×1168 with its touch controller, or RM69A10 AMOLED 568×1232 + GT9895; detected | **same two, detected** | same two, detected |
| Camera profiles | SC2336 / OV2710 / OV5645, selected at build; test unit is OV2710 | Same profiles; Aether selects OV2710, fitted sensor unverified | Same profiles; fitted sensor unverified |
| Camera regulator | SGM38121 | SGM38121 | SGM38121 |
| Keyboard expansion | TCA8418 / XL9555 / CC1101 / nRF24L01 / ST25R3916; SDA 46, SCL 45, INT 48, backlight 47 | **same accessory**, SDA 45, SCL 46, INT 47, backlight 48 | none |
| NFC reader | ST25R3916 on accessory, SPI CS 27 / IRQ 26 | **ST25R3916 on accessory**, SPI CS 28 / IRQ 27 | ST25R3916 onboard, I²C `0x50` / IRQ 13 |
| CC1101 | CS 36, GDO0 25, GDO2 33 | **CS 31, GDO0 30, GDO2 29** | — |
| nRF24L01 | CS 54, CE 53, IRQ 32 | **CS 34, CE 33, IRQ 32** | — |
| RTC | PCF8563 | **none** — the P4's internal one | RX8130CE (§5e) |
| IMU / magnetometer | ICM-20948, **or** QMI8658 + QMC6309 | **BHI260AP + QMC6309** | BHI260AP + QMC6309 |
| Haptics | AW86224 | AW86224 | AW86224; shared Aether vibration API |
| Ethernet | IP101 PHY | **onboard RTL8152B**, GL852G USB hub port 2 | no onboard Ethernet declared |
| USB host power API | — | **XL9535 IO10** + AXP517 boost | no API in the AIR driver |
| GNSS / cellular | L76K (22/23), no cellular | **L76K** (37/38, PPS on 36), no cellular | nRF9151 cellular/GNSS; UART TX 22 / RX 23, RTS 20 / CTS 21 |
| TFT backlight | PT4103 on GPIO 51, ≤ 1 kHz PWM | **SY7200A on GPIO 50**, 20 kHz PWM | SY7200A on GPIO 50, 20 kHz PWM |
| Battery | 1000 mAh nominal | 1000 mAh nominal; onboard/external selector on GPIO 8 | 1000 mAh nominal |
| Keys | BOOT 35; power-key GPIO unknown | **power 11**, BOOT 35 / KEY 26 (volume up/down) | power 11, BOOT 35, KEY 49 |
| Front LED | none declared | XL9535 IO12 | XL9535 IO16 |
| 3V3 enable | XL9535 IO0; driver keeps it on | **GPIO 12** | GPIO 12 |
| I²C port 1 (SDA / SCL) | 7 / 8 (LP I²C) | **9 / 10** (LP I²C) | 9 / 10 (hardware I²C) |
| I²C port 2 (SDA / SCL) | 20 / 21 (hardware I²C) | **54 / 53** (hardware I²C) | 54 / 53 (hardware I²C) |
| Infrared | none declared | planned by LILYGO, tentative TX 0 / RX 1; not in the driver | VSMY14940 TX 28 / TSOP75338 RX 29 |
| External UART selector | none declared | none declared | XL9535 IO11, P4/C5 selection |
| ADL161 signals | none declared | none declared | TRIG IO3 / RESET IO4; peripheral function not established by the driver |

V1 and V2 put the radio on SPI2 SCLK 2 / MOSI 3 / MISO 4, with CS **24 on V1**
and **7 on V2** and BUSY 6. V1's radio reset/interrupt signals are on XL9535
IO16/IO17; V2's reset is on IO15 (inverted), power on IO16 and interrupt (DIO11)
on GPIO 5. The AIR's LR2021 has its own pins: SCLK 6 / MOSI 5 / MISO 4, CS 7,
BUSY 8, reset GPIO 3, power XL9535 IO5 and interrupt (DIO11) on **GPIO 2**.
These differences belong to the board driver; the RF-switch DIOs (6, 7, 8, 10)
and the 3.0 V TCXO are the same on V2 and the AIR.

The AIR silicon range is specified by LILYGO's
[OTA device configuration](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/f032f6af68815d218288c2a0c4f7d02aa3971eee/ota_release/devices/t-display-p4-air.json),
not a local chip readout. `sdkconfig.defaults.t_display_p4_air` selects the
v3.x silicon family and minimum v3.1; ESP-IDF 5.5.5 sets the maximum to v3.99.
LILYGO's [V2 OTA target](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/f032f6af68815d218288c2a0c4f7d02aa3971eee/ota_release/devices/t-display-p4.json)
specifies v0.0–v1.99. Aether selects the <3.0 family with minimum v1.0 for
V2, covering v1.3; the exact revision of a V2 unit has not been read locally.
The <3.0 and >=3.0 families require separate binaries in ESP-IDF.

The microSD's four-bit SDMMC bus is CLK 43 / CMD 44 / D0 39 / D1 40 / D2 41 /
D3 42 on all three. The co-processor's SDIO bus is CLK 18 / CMD 19 / D0 14 /
D1 15 / D2 16 / D3 17. V2 declares SD detect GPIO 49; AIR uses that pin for KEY.
SD power is active-low on V1 (IO15), active-high on V2 (IO17) and AIR (IO0). See
§5b for removal detection and the per-variant mount flags.

| I²C device | Address | V1 bus | V2 bus | AIR bus |
|---|---|---|---|---|
| XL9535 | `0x20` | port 1 | port 1 | port 1 |
| SGM38121 | `0x28` | port 2 | port 2 | port 2 |
| BQ27220 / PCF8563 | `0x55` / `0x51` | port 1 | — | — |
| RX8130CE | `0x32` | — | — | port 1 |
| AXP517 | `0x34` | — | port 1 | port 1 |
| ES8311 / ES8389 / ES8390 | `0x18` / `0x10` / `0x11` | ES8311, port 2 | ES8389, port 1 | ES8390, port 1 |
| AW86224 | `0x58` | port 2 | port 1 | port 1 |
| HI8561 touch / GT9895 | `0x68` / `0x5D` | port 1 | port 2 | port 2 |
| ICM-20948 or QMI8658 + QMC6309 | `0x68` or `0x6A` + `0x7C` | port 2 | — | — |
| BHI260AP | `0x29` | — | port 2, INT 51 | port 2, INT 51 |
| QMC6309 | `0x7C` | above | port 2 | port 1 |
| Onboard ST25R3916 | `0x50` | — | — | port 1, IRQ 13 |

The accessory has its own XL9555 (`0x20`) and TCA8418 (`0x34`) on port 3, not
the onboard devices at the same addresses. Its backlight is an independent
SY7200A at 20 kHz on both V1 and V2, and its I²C is a hardware port on both
boards.

| I²S signal | V1 ES8311 | V2 ES8389 | AIR ES8390 |
|---|---|---|---|
| ADC data / DAC data | 11 / 10 | 21 / 22 | 33 / 32 |
| BCLK / MCLK / WS | 12 / 13 / 9 | 23 / 13 / 20 | 31 / 30 / 34 |

Both codec drivers (V2's ES8389, the AIR's ES8390) expose separate input/output
`esp_codec_dev` handles, with a default 44.1 kHz, 16-bit stereo format. The AIR
additionally inverts DAC1's output polarity for its speaker wiring
(`ConfigureEs8390OutputPolarity()`).

**Two traps from the table.**

- **The reset polarity is inverted.** V2's `xl9535` block says
  `kScreenRstActiveLevel = 1` / `kTouchRstActiveLevel = 1` where V1 says `0`:
  screen, touch, BHI260AP and LR2021
  resets go through an NMOS inverter. Same for the SD power enable, active-high
  on V2 and active-low on V1. Anything that writes those pins directly rather
  than through the driver is wrong on one of the two boards.
- **The accessory's pins are not V1's.** Some are bare numbers in C files that
  cannot include the C++ driver header — the CC1101's GDO0
  (`flipper_subghz_rx.c`), the NFC IRQ (`flipper_hal_nfc_irq.c`) — and they
  switch on the version, with a `static_assert` in `board_subghz.cpp` /
  `board_nfc.cpp` that fails the build if the driver moves them.

### Audio: the ES8389 and ES8390 backend

`board_audio_*()` carries PCM16 stereo at the requested sample rate and
`board_set_volume()` takes a percentage. On V2/AIR one backend in `board.cpp`
serves both codecs through the driver's `esp_codec_dev` handles (the ES8390 is
driven through the ES8389 codec interface); `board_audio_ready()` is true once
the driver has created them, which also enables the volume keys and panel
(BOOT 35 up; KEY 26 on V2, KEY 49 on AIR down). Not yet run on hardware.

| Layer | Responsibility | Codec dependency |
|---|---|---|
| [`board.cpp`](../components/board/board.cpp) and LILYGO's driver | Codec modes, I²S clock, PCM transfers, volume, wake/sleep | All concrete ES8311 and `esp_codec_dev` calls are here |
| [`app_music`](../components/app_music/app_music.c) | WAV/MP3 decoding, mono-to-stereo expansion, PSRAM ring, pause/resume | Board API; track sample rate varies |
| [`app_recorder`](../components/app_recorder/app_recorder.c) | Capture/playback tasks, WAV files and level envelope | Board API; 16 kHz, PCM16 stereo |
| [`os_audio`](../components/os_audio/os_audio.c) | Saved volume/ringer policy, 16 kHz tones, notification/alarm arbitration | Board API |

The backend follows LILYGO's V2 `audio.cpp`:

- **Wake and sleep are the driver's.** `SetEs8389OperatingMode()` /
  `SetEs8390OperatingMode()` `kActive` opens both handles at the driver's
  44.1 kHz and turns the NS4150 on; `kSleep` closes both and turns it off.
  Playback and capture each hold the codec awake, and the last of the two to
  stop puts it to sleep.
- **A rate change closes and reopens both handles** at the new rate, as
  LILYGO's `Configure()` does: they share the codec and the I²S clock, and
  closing either one disables the codec. With MCLK in use the codec follows the
  new clock by itself. `esp_codec_dev_open()` writes nothing to register 0x45,
  so the AIR's DAC1 polarity correction (made once by the driver at init)
  survives the reopen.
- **Volume** is `esp_codec_dev_set_out_vol()` with the percentage on its default
  curve (-50 dB to 0 dB, 0 = mute), as in LILYGO's firmware. A closed handle
  refuses it, so the value is kept and applied on the next wake. V1's headroom
  and 24 dB window were measured on V1's speaker and are not used here.
- **Transfers are whole or nothing.** `esp_codec_dev_write()` / `_read()` return
  a status, not a count (1 s I²S timeout), so the board returns the full length
  or 0.
- **No settle or discard.** V1's 180 ms playback settle and 300 ms capture
  discard are the ES8311's analogue start-up; nothing is measured for these
  codecs, and LILYGO's path writes immediately.

Music and the Recorder ignore a failed start; `has_mic` follows codec
initialization, which on these boards is when the handles exist.

**NS4150 is the speaker power amplifier**
([datasheet](https://dl.espressif.com/dl/schematics/NS4150B.pdf)): a class-D
stage after the codec. V2 enables it through XL9535 IO7, AIR through IO17;
`SetEs8389OperatingMode()` (V2) / `SetEs8390OperatingMode()` (AIR), with
`kActive/kSleep`, open/close the codec handles and control that enable.

### USB host and Ethernet (V2 only)

The V2 evaluation schematic (pages 2/6) connects an onboard RTL8152B to GL852G
port 2 and Type-A to port 4. Ethernet receives SYS-5V independently of the Type-A
IO10 load gate; there is no RMII/IP101 path on V2. The reference is LILYGO's
`usb_host_service.cpp`, `usb_ethernet_manager.cpp`, `ethernet_transport.cpp`
and V2 `ethernet.cpp` at
[`384a4e6`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/tree/384a4e6905b2d769bb92cf7eee45ac667b207211/main/hal/usb).

Aether selects ECM configuration 2 for VID/PID 0BDA:8152, filters GL852G
05E3:0610 port 2, and uses pinned `iot_usbh_ecm` 0.4.0 / `iot_eth` 1.1.0 with
CDC. It keeps LILYGO's transport details: USB short-packet termination,
late-client device discovery, explicit CDC port closure and a stable local MAC
derived from the P4 without writing the controller's OTP. The ETH_DEF netif
persists across driver sessions so routing and mDNS cannot keep a freed pointer.
Device presence, link and DHCP are distinct states; no timer assumes a link and
no unknown speed/duplex is reported as measured.

The battery/PD worker is the only runtime writer of USB power settings. It keeps
boost enabled while Ethernet or Type-A needs it, gates IO10 for Type-A alone, and
never changes Type-C's sink role/RBFET for these consumers. Type-A power defaults
off; Ethernet has its own remembered preference. Stopping one leaves the other's
rail and host reference intact; shutdown joins USB clients and host cleanup
before stopping the power worker. Settings exposes Type-A power separately, with
cached applied/error status. Type-A has host infrastructure and power but no
MSC/HID class driver; Type-C reverse power and host data are not built (IDF 5.5.5
permits host on either P4 controller, one at a time).

Source selection, component-manager conditions, linker wrappers and USB Kconfig
options apply only to V2: `check_usb_isolation.py` verifies that V1 and AIR
compile and embed none of the USB modules, and their image sizes are unchanged by
them. `bash test/host/run_usb.sh`, `python3 test/host/run_board_battery.py` and
`python3 test/host/run_usb_ui.py` exercise power truth tables and failures,
host-task ownership and cleanup, PD wire/deadline tests, USB UI states and
translations. A physical V2 owes topology/descriptors, DHCP/DNS/traffic, cable
transitions, concurrent Wi-Fi/SD/radios, boost voltage/current, PD charging and
power-off tests.

### Battery and charging (V2 and AIR)

`board_init()` runs the driver's synchronous `Init()`, which initializes the
AXP517, selects Type-C sink mode and configures ADC/NTC protection; both configs
describe a 1000 mAh pack and a 10 kΩ/B3950 NTC with 50 µA bias.
`board_battery_read()` reports SOC, SOH, pack voltage/current, V × I power, cycle
count and NTC pack temperature through a one-second worker cache. The first boot
read primes it before LVGL starts; later UI reads never touch I2C. Three failed
polls invalidate the cache without inventing cable-only power; a failed boot
initialization is retried every five seconds. Shutdown joins the worker before
the driver releases the PMU bus.

This follows LILYGO's V2/AIR battery providers at
[`c16d7df`, V2](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4/v2/battery.cpp)
and [AIR](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4_air/battery.cpp).
VBUS stays external at ChargeDone; Aether marks that state full, with charging
false. LILYGO's [charge filter at `384a4e6`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/384a4e6905b2d769bb92cf7eee45ac667b207211/main/hal/device/common/axp517_charge_filter.h)
applies: net discharge overrides active charging, a ±30 mA dead zone keeps a
stable state, and display SOC 100 % alone does not prove termination. The
temperature is the pack's NTC, unlike V1's gauge die temperature.

Capacity is **estimated**, not a measured mAh register: nominal × valid SOH, then
× SOC for remaining charge. Missing/zero SOH stays unknown in the health field
and uses nominal capacity for the estimate, as LILYGO does. Time uses that
capacity and direction-matching net current outside the ±30 mA dead zone; an
idle cable has no countdown. The driver's raw gauge time registers have no
documented units and are unused. V2's EX_VBAT selector (GPIO 8 read low; it does
not detect whether a pack is connected) suppresses capacity/time estimates,
because the nominal 1000 mAh describes only the internal pack.

**Charging.** The controller applies LILYGO's `ChargeProfile` (4.2 V, 512 mA
runtime/suspend/shutdown, 128 mA precharge, 64 mA termination); the board's NTC
protection stays enabled. A profile setup failure sets zero charge current
without disabling the system buck and retries after five seconds.

**PD on V2.** `battery_info().default_pd_config` is a policy for an
application-owned `Axp517Sink`, **not a negotiated contract**: up to 12 V / 2 A,
a 12 V preference, PPS enabled but not preferred. As in LILYGO's firmware, PD
negotiates input power only: Aether clears the config's `manage_charge_current`,
so the 512 mA `ChargeProfile` remains the only writer of the charge current.
The battery worker polls the sink at LILYGO's cadence — 2 ms while an exchange
may be in flight, 10 ms on a contract, 20 ms with no source, 100 ms after a
failed poll; battery/NTC sampling stays at 1 Hz and is deferred during
negotiation or voltage settling, so it cannot consume the PD sender's 30 ms
response window. Fixed power is preferred over equivalent PPS, with 100 ms
enable debounce and battery presence required. Only actual PMIC VBUS matching
the contract (±10 %) permits the negotiated input limits; that reading needs the
VBUS voltage ADC channel, which the board driver's `InitAxp517()` enables. PPS
renews every five seconds. Failure restores the fallback input/charge limits, requests withdrawal by
hard reset and waits for detach/replug. Shutdown disables the sink before joining
the worker; autonomous charging/NTC settings persist. Host tests feed fixed
PDO/PPS APDO and control-message wire words into the vendored Sink and check
selection, rejection, deadlines, voltage settling, renewal, failure fallback and
shutdown. The AIR applies the charging profile on its initialized 5 V input
path; V2's 12 V/PPS limits are not transferred to the AIR without board ratings.

None of this is verified against a physical charger or PMU ADC.

### LoRa on V2

V2 uses V1's LR2021 backend. `BOARD_HAS_MESH_LORA` covers V1/V2; SX1262-specific
branches are V1-only. V2 uses `InitLr2021()` and `SetLr2021OperatingMode()` for
its own CS, power, reset and interrupt wiring; configuration, sub-GHz PA tables,
RX/TX, airtime, RX watchdog and radio/bus locking are shared. LILYGO's V2 and AIR
radio providers declare `supports_external_antenna = false`, so Settings shows
the on-board/MMCX selector only on V1.

**V1's LR2021, on air** (the TFT + LR2021 unit, internal antenna, against a stock
T-Deck on the same desk): tuned to SFNarrow at 869 617 981 Hz, BW 62.5 kHz, SF7,
CR 4/5, 22 dBm. The T-Deck received our NodeInfo and channel text at -36..-38 dBm,
SNR 12.5; we received its channel text at -35 dBm, SNR 13.5. Direct messages were
acknowledged both ways by the target itself: ours in 0.26 s; the T-Deck's (PKC)
after one retransmission. On LongFast (869.525 MHz, SF11) it decoded six packets
from the real mesh at -102 dBm, SNR 8.75, none malformed. Not measured: conducted
power, range, and the 2.4 GHz path (no 2.4 GHz LoRa peer). V2's LR2021 has not
been on air here.

### What Aether wires on V2

The keyboard expansion (keyboard, backlight, LEDs, NFC, sub-GHz, 2.4 GHz scan),
the AMOLED/TFT choice, microSD, haptics, LR2021 LoRa, BHI260AP motion and QMC6309
compass, the shared L76K path, the C5 link, USB Ethernet and Type-A power, battery
and charging, and the power key on GPIO 11. The camera uses shared code, but V2's
`sdkconfig.defaults` calls its OV2710 supply profile a guess; the driver selects a
camera profile at build time rather than identifying the sensor, so the fitted
sensor and its rails need verification. The L76K PPS pin is not used.

**Not verified on hardware:** ES8389 playback/recording (backend built, §Audio).

`board_init()` logs a failed `Init()` and carries on — only a missing panel is
fatal — which is also the policy LILYGO's driver examples follow.

## 5e. The AIR board, and its onboard peripherals

> The AIR has not been officially released by LILYGO yet. Everything below is
> read from LILYGO's published driver and repositories, not measured. LILYGO
> [expects to release it](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/34#issuecomment-8172941827)
> in the first quarter of 2027, with no exact date.

The AIR uses `TDisplayP4AirDriver`, a separate class from V1/V2: its
[header](../libraries/lilygo_device_driver/src/device/t_display_p4_air/driver.h),
[implementation](../libraries/lilygo_device_driver/src/device/t_display_p4_air/driver.cpp)
and config are linked in §5d. ROADMAP Phase 8 owns the status.

**No onboard Ethernet.** The AIR's
[`svc_net` build](../components/svc_net/CMakeLists.txt) selects
[`net_air.c`](../components/svc_net/net_air.c), which reports wired Ethernet
unavailable and forwards the merged connection status to hosted Wi-Fi. The IP101
PHY, ESP32 EMAC and their GPIO/DMA paths are excluded at link time — the AIR ELF
has no `esp_eth_mac_new_esp32`, `esp_eth_phy_new_ip101` or `emac_esp32_*`
symbols (`bash test/host/run_air_net.sh`) — saving 70,288 bytes of image. The
common 802.3/lwIP interface used by hosted Wi-Fi stays.

**Two panels, detected.** Like V1 and V2, the driver detects an HI8561 TFT
(540×1168, touch `0x68`, SY7200A backlight on GPIO 50 at 20 kHz) or an RM69A10
AMOLED (568×1232) with a GT9895 (`0x5D`), and Aether's panel code is shared
across the three boards. BHI260AP shares port 2 with touch and the SGM38121
camera regulator; the QMC6309 is on port 1, unlike V2's on port 2. Panel
operation, the fitted camera sensor/profile and the motion axes are unverified.

**The radio is an LR2021**, configured by `InitLr2021()` exactly as V2's: 3.0 V
TCXO, RF-switch DIOs 6/7 (HF RX/TX), 8 (LF) and 10 (HF), interrupt on DIO11
routed to GPIO 2. It runs Aether's one LR2021 backend: Meshtastic (sub-GHz and
2.4 GHz), ADS-B, Sub-GHz (receive, decode, replay over its OOK modem), the
Espectro LR2021 bands, and the Walkie once an audio backend exists. There is no
antenna selector.

**NFC is onboard, without the keyboard.** `CreateDrivers()` constructs an
ST25R3916 on port 1 I²C at `0x50`, IRQ GPIO 13. `InitDrivers()` does not call its
init; Aether calls `InitSt25r3916()` before the UI starts and drives it over I²C
through the same Flipper bridge as V1/V2 ([NFC](apps/NFC.md)).

**The nRF9151 is the cellular/GNSS module.** Its power enable is XL9535 IO1; the
driver constructs UART1 at 115200 baud with TX 22 / RX 23 and RTS 20 / CTS 21.
`InitNrf9151()` powers it and calls the
[AT driver](../libraries/cpp_bus_driver/src/chip/uart/nrf9151.h), which checks the
model with `AT+CGMM` and exposes version queries and `SendCommand()`.

**Aether drives the nRF9151 as the AIR's GNSS.** `board_gps_*` powers it on first
use from the gnss task and sends LILYGO's sequence from `lilygobox-espidf`
`t_display_p4_air/gps.cpp`: `AT+CFUN=0`, `AT%XSYSTEMMODE=0,0,1,0`, `AT+CFUN=31`,
NMEA notifications on, `AT#XGNSS=1,0,1` (continuous, 1 Hz, no cloud assistance).
Stop sends `AT#XGNSS=0` and `AT+CFUN=0`, then cuts power. A hot, warm or cold
restart is `AT#XGNSSDEL` with mask `0`, `0x001` or `0x57f` (Nordic's Serial Modem
reference); factory is the same as cold, because every start re-sends the whole
configuration. Cellular is not integrated; LILYGO makes GNSS and cellular
mutually exclusive.

Read off sources rather than measured:

- **The module runs LILYGO's build of Nordic's Serial Modem.** Upstream has
  `#XGNSS`, `#XGNSSDEL` and `#XGNSSPOS`, but no NMEA on the AT UART. LILYGO's one
  published fork
  ([T-Display-K230-nRF9151](https://github.com/Xinyuan-LilyGO/T-Display-K230-nRF9151),
  `serial_modem_k230/patches/`) adds it, writing each sentence as
  `#XGNSSNMEA: <sentence>` and naming the switch `AT#XNMEA=1`; LILYGO's AIR app
  sends `AT#XGNSSNMEA=1` instead. Aether tries `#XNMEA` first and then
  `#XGNSSNMEA`; if both are refused, GNSS is reported as degraded.
- **NMEA shares the UART with AT replies.** `board_nrf9151_nmea.c` passes on only
  whole sentences: prefixed or bare lines that start with `$`. An AT command
  reads the UART up to its `OK`, so the filter drops its partial line after each
  one. Host-tested against the producer's format (`test/host/test_nrf9151_nmea.c`).
- **GPS and QZSS only.** Nordic specifies no other constellation for the nRF9151.
  GSV/GSA arrive only if the firmware was built with
  `SM_GNSS_OUTPUT_NMEA_SATELLITES` (the K230 build is).
- **No LNA configuration is sent.** Nordic notes that `AT%XMAGPIO`/`AT%XCOEX0`
  may be needed, depending on the hardware; LILYGO sends neither.

The first check on a real AIR is a capture of this UART, to confirm the command
name and the notification format.

**Haptics.** The driver initializes the AW86224 and loads the `12k_041230_235`
RAM waveform library; `BOARD_HAS_AW86224` includes the AIR, so
`board_haptic_play()` uses the same sequence and gain policy as V1/V2.

**Infrared.** The board config declares TX 28 / RX 29, for a VSMY14940 emitter
and a TSOP75338 receiver: final for production, per LILYGO. Its
[`infrared.cpp`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4_air/infrared.cpp)
creates P4 RMT RX/TX channels at 1 MHz timing resolution and transmits with a
38 kHz carrier, 33 % duty cycle and active-high polarity, sending and decoding
NEC frames. Aether's AIR-only infrared app is built on that ([INFRARED](apps/INFRARED.md)).

**Real-time clock.** The AIR has an RX8130CE at `0x32` on I²C port 1. The
driver's `Init()` brings it up and enables its backup-supply charger.
`board_rtc_rx8130ce.cpp` reads it at boot and sets it, in UTC, whenever GNSS or
the Internet gives the time, as V1 does with its PCF8563. A time is refused
while the chip flags a power loss (VLF) or a stopped clock (STOP), and then the
P4's internal RTC, GNSS, Internet or mesh supply it. Unlike the PCF8563's, that
flag does not clear with the time: the write clears it last, so a write cut
short never leaves a wrong time trusted. LILYGO's firmware uses this chip only
on the T-Glasses-P4, where it stores local time; on the AIR it uses the P4's
internal RTC. The driver declares no interrupt pin for the chip, so its alarm is
unused. How long the backup supply keeps the time is unknown.

**Other declarations.** The driver declares ADL161 TRIG/RESET on IO3/IO4 and
parks them low during initialization and shutdown; the signal names do not
establish what the attached peripheral does. `SetUartTarget()` selects the
external UART between P4 and C5 through IO11 (no user-facing policy).
`SetLedEnabled()` controls the front LED on IO16, which follows the shared
notification reminder policy (ARCHITECTURE §6); polarity and visibility are
unverified. POWER 11 has the shared reader (§5c); BOOT 35 and KEY 49 have the
volume controls, hidden until an audio backend exists.

### V2 and AIR XL9535 control maps

The names keep the driver's IO numbering (IO0–IO7, IO10–IO17). An em dash means
no assignment in that board's config, not a measured spare pin. Do not reuse one
board's expander bit on the other.

| XL9535 pin | V2 | AIR |
|---|---|---|
| IO0 | L76K reset | SD power |
| IO1 | L76K wake | nRF9151 power |
| IO2 | — | BHI260AP reset |
| IO3 | — | ADL161 trigger |
| IO4 | C5 BOOT | ADL161 reset |
| IO5 | C5 enable | LR2021 power |
| IO6 | Screen reset | AW86224 reset |
| IO7 | NS4150 amp enable | — |
| IO10 | Type-A USB host power | USB PHY power |
| IO11 | Touch reset | External UART P4/C5 selector |
| IO12 | Front LED | C5 enable |
| IO13 | — | Touch reset |
| IO14 | BHI260AP reset | Screen reset |
| IO15 | LR2021 reset | C5 BOOT |
| IO16 | LR2021 power | Front LED |
| IO17 | SD power | NS4150 amp enable |

**Power.** The AIR's driver initializes the AXP517 and ES8390 and leaves the
LR2021 asleep; Aether's battery reader and charging profile are built (§5d), and
the audio backend wakes the ES8390 only while playing or recording. Shutdown isolates
GPIOs before cutting peripheral 3V3 on GPIO 12, and restart uses the same 5 s
timed deep sleep as V2 (§7). The AIR declares no onboard Ethernet and no
keyboard expansion.

## 6. Open measurements

1. **Power budget, the rest**: Wi-Fi associated, Ethernet with a link, brightness
   levels, GNSS, and the draw on the USB side (charger included).
2. **AMOLED sleep versus blank** (§3).
3. **microSD pulled by hand**, and swapped for another card (§5b).
4. **Power-off charging** (§5).
5. **V2 and the AIR**: display/touch, card insertion/removal, camera/profile,
   motion axes, C5 link/update, haptics, power-key short/long presses and
   restart/power-off; on V2 the accessory; on the AIR, a capture of the nRF9151's
   UART first (§5e).

### 6.1 Power budget, battery side (V1)

The board's own BQ27220 measures the system: on battery alone, `Current()` and
`Voltage()` are the system's draw. States stepped through by the firmware with
the USB cable unplugged (20 s to settle, then 40 one-second samples each; the
spread within a window was 1–3 mA). Pack ~3.85 V, brightness 100 %, the lock
screen showing. `Current()` agrees with the pack: SoC fell 8 % of 1000 mAh in
13.5 min at a mean ~400 mA.

| State | mA | W | vs. its baseline |
|---|---:|---:|---|
| Screen off, everything off | 164 | 0.63 | the floor |
| Screen on, everything off | 366 | 1.43 | screen ≈ +200 mA |
| + Ethernet driver on, no cable | 365 | 1.43 | ≈ 0 |
| + Meshtastic receiving (SX1262) | 371 | 1.45 | +5 |
| + Bluetooth (co-processor, BLE ear) | 445 | 1.72 | +79 |
| + Remote ID (both ears) | 455 | 1.76 | +89 |
| + Wi-Fi on, not associated (survey) | 460 | 1.77 | +94 |
| Remote ID + Meshtastic + Ethernet, screen on | 468 | 1.79 | |
| Remote ID + Meshtastic + Ethernet, screen off | 258 | 0.99 | |

- **The floor is 164 mA with the screen dark and every radio off** — about 6 h on
  the 1000 mAh pack (with the DSI stream running; see below).
- **The co-processor costs ~80–95 mA whatever it listens with**: one radio
  receiving is the cost, so BLE alone is nearly as dear as Remote ID's two ears.
  Its rail off (airplane mode, or no co-processor radio on) is the saving.
- LoRa receive and an idle Ethernet driver are nearly free.
- The default kit in a pocket (Remote ID + Meshtastic, screen off) is 258 mA:
  **about 3.9 h**.
- The gauge's `AveragePower()` reads about a tenth of this, so Settings shows
  V × I (`board_battery_read()`).

On the cable the gauge reads charging at ~138 mA at a reported 100 % (4.16 V, the
end of the taper). **Open:** once, just after a full power cycle (battery switch
off and on, USB attached), the board reported *no battery* for a while with the
switch on; not reproduced.

**Screen-off stops the DSI stream.** Once the panel is in SLPIN, the DPI panel and
the DSI bus are deleted, and rebuilt on wake (8–9 ms) before the lock screen is
drawn; the panel keeps its registers, so no init sequence is replayed. Same
method (15 s settle, 30 samples), mesh receiving:

| State | mA |
|---|---:|
| Screen on (lock screen) | 157 |
| Screen off, stream running under a sleeping panel | 135 |
| Screen off, stream stopped | 118 |

About **17 mA, 13 %** of the screen-off draw. Verified on the RM69A10 AMOLED; the
HI8561 TFT (and so the AIR) keeps the stream running until it is tried.

**The CPU clock stays at 360 MHz.** With the DPI panel gone its
`ESP_PM_CPU_FREQ_MAX` lock goes too, so `CONFIG_PM_ENABLE` with a lower floor
could take hold — but below the PSRAM's 200 MHz, IDF 5.5.5 retunes the MSPI on
every switch (`clk_utils.c`, `mspi_timing_change_speed_mode_cache_safe`: stall the
other core, freeze the cache), and drivers switch the clock every time they take
and drop their locks. Within seconds to minutes a switch deadlocks: an
interrupt-watchdog panic in `esp_ipc_isr_release_other_cpu` under `do_switch`, or
a hardware watchdog reset (`HP_SYS_HP_WDT_RESET`) with no panic. It happens with
floors of 180, 90 and 40 MHz, so on this board there is no lower frequency that
avoids the retune. Frequency scaling is off.

**With the battery switch on, an EN reset boots to download mode.** An EN reset
over the CH343 (from `idf.py monitor`, esptool or a hand-driven RTS pulse) brings
the P4 up in download mode (`boot:0x307`) every time; a cold boot (USB out,
switch off, USB in) boots normally. Unconfirmed: the strapping pin GPIO 35 is also
RMII TXD1, and the Ethernet PHY stays powered across an EN reset.

---

## 7. The LILYGO driver, as vendored

**Pinned at `d25dba8`**, with `cpp_bus_driver` at `50c072b` — the pair LILYGO
released together for the AIR's LR2021, ES8390, QMC6309 and panel detection
(and the 3.0 V LR2021 TCXO on every board). All three P4 targets build.

**Submodules in a sibling layout.** The driver's `idf_component.yml` declares
dependencies as local sibling paths (`path: "../usp_cpp_bus_driver"`), so it
cannot be consumed as a standalone `git:` dependency, and LILYGO will not publish
the supporting libraries to the Espressif registry
([issue #1](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/issues/1)):
several are hardware-specific bridge components released in lockstep with the
driver. The supported route is the one
[`lilygo_device_driver_example`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver_example)
uses: every library under `libraries/` as a git submodule, so the sibling paths
resolve, and `main/idf_component.yml` points at the driver with `override_path`.
Hence `git clone --recursive` (the driver has nested submodules of its own, via
`usp_cpp_bus_driver` → `Lora-net/usp`). Four of the libraries are published under
the `Llgok` account, all GPL-3.0:

| Repository | | |
|---|---|---|
| [`Llgok/cpp_bus_driver`](https://github.com/Llgok/cpp_bus_driver) | public | GPL-3.0 |
| [`Llgok/usp_cpp_bus_driver`](https://github.com/Llgok/usp_cpp_bus_driver) | public | GPL-3.0 |
| [`Llgok/stsw-st25rfal002_cpp_bus_driver`](https://github.com/Llgok/stsw-st25rfal002_cpp_bus_driver) | public | GPL-3.0 |
| [`Llgok/bhi2xy_sensorapi_cpp_bus_driver`](https://github.com/Llgok/bhi2xy_sensorapi_cpp_bus_driver) | public | GPL-3.0 |

Local changes to a submodule are kept as patches in
[`tools/patches/`](../tools/patches/README.md).

**Power-off and restart, per board.**

- **V2 and the AIR: `Set3v3PowerEnabled(false)` is the application's.**
  `DeinitPower()` does not drop the peripherals' 3.3 V enable; the caller isolates
  the GPIOs first and then cuts it — a rail cut with signal lines still driven
  back-powers the chips, and an I2C part can come back locked.
  `board_prepare_power_off()` does both, the way LILYGO's reference firmware (`lilygobox-espidf`) does.
- **Restart is a power cycle on V2 and the AIR**, as in LILYGO's reference firmware:
  `board_restart()` shuts the drivers down, isolates the GPIOs, cuts 3V3 and
  deep-sleeps 5 s on a timer so the parts discharge. An image pending OTA
  verification or a switched boot partition gets `esp_restart()`, so the
  bootloader's rollback is not bypassed. The power menu, the language change and
  the factory reset all go through it. Unmeasured on either board.
- **V1 shuts its drivers down before `esp_restart()`**. V1 cannot cut its 3V3,
  and a bare warm reset hangs **1 in 12** boots: the DSI host's read of the panel
  ID (`panel_io_dbi_rx_param()`) waits for ever and the screen stays dark,
  because the panel and its reset line are on the XL9535, which a P4 reset does
  not touch. With `board_prepare_power_off()` first — screen deinitialised, reset
  held low — **47 of 47** restarts come up.
- **The card is closed at shutdown, not unmounted.** Any task may be inside a
  file operation, and `esp_vfs_fat_sdcard_unmount()` frees the volume's mutexes
  under it: an assert in `_lock_close()` or `spinlock_acquire()` that cuts the
  shutdown short. FatFs runs every operation under one mutex per volume, so
  `board.cpp` wraps the unmount and, once a shutdown has begun, takes that mutex
  and keeps it: the operation in flight finishes, later ones wait until the
  reset, and only then do the SDMMC slot and the card's power go. Nothing is
  lost by it, because `f_mount(NULL)` writes nothing to the card; a file open
  for writing keeps what its last sync or close wrote, either way. Measured on
  V1 with two tasks reading and writing without pause: **12 of 12** restarts
  panic when it is unmounted, **0 of 13** when it is closed; 7 of 7 power-offs
  reach deep sleep. A card pulled while running is parked instead (§5b).
- **No frame is drawn while the panel is deleted.** The shutdown refuses new
  flushes and waits for the copy in flight. The power menu and Settings restart
  from the LVGL task, so nothing else draws meanwhile; an installed update
  restarts from its own task and holds `os_ui_lock()` for it. Measured on V1
  with the screen invalidated every 5 ms: 3 of 12 restarts draw on a deleted
  panel without this, 0 of 12 with it.
- **The DW-GDMA stays clocked through the shutdown, on every board.** Deleting
  the DPI panel deletes the DW-GDMA channel that feeds it, and ESP-IDF 5.5.5's
  `channel_destroy()` gates the block's clock before it frees the channel's
  interrupt. On V1 that interrupt shares its line with JPEG, every DMA2D channel
  (so the PPA), I2C1 and LP_I2C; one of them firing in between makes
  `shared_intr_isr()` read `0x50081030` unclocked, a load access fault that cuts
  the shutdown short and turns a power-off into a restart.
  `board_prepare_power_off()` therefore holds a second, idle channel
  (`dw_gdma_hold_clock()`) and never gives it back: a reset or deep sleep always
  follows, and `esp_restart()` aborts the block's channels when it finds the
  clock on. Measured on V1 with that window stretched to 50 ms and the PPA
  busy: **7 of 7** restarts panic without the second channel, **0 of 7** with it.
  Unstretched, neither panicked in 38 restarts each, so that run gives no
  natural rate. V1 also enters deep sleep and wakes on the timer with the
  channel held (2 of 2); V2 and the AIR are unmeasured.
- **`esp_restart()` waits for the cache sync in flight.** ESP-IDF 5.5.5 resets
  the other core wherever it is and then writes the L1 cache back. If the reset
  caught that core inside `esp_cache_msync()`, the first write to the cache's
  sync registers (`CACHE_SYNC_MAP`, `0x3ff1009c`) is a store access fault and
  the restart ends as a panic. `board_restart()` registers a shutdown handler,
  run after ESP-IDF's own, that takes the spinlock every sync runs under and
  keeps it. Measured on V1 with the other core syncing without pause: **34 of
  59** restarts panic without it, **0 of 58** with it.

**API notes worth knowing.**

- **`Es8311::ReconfigureClock`** reconfigures the codec's dividers *and* the I2S
  peripheral's clock. `SetClockCoeff`, which the compiler suggests for the old
  name, is only the first half: it compiles, links, and plays audio at the wrong
  speed. The call site says so.
- **PCF8563.** `GetTime()` returns the VL (clock integrity) flag alongside the
  time from the same burst read. Arming an alarm is two calls because `SetAlarm()`
  restores the previous interrupt-enable rather than setting it.
- **Accessors return `bool`.** `board_read_motion()` propagates a failed
  transfer, plus the magnetometer's `overflow` flag (the datasheet says it
  invalidates the sample), instead of reporting (0,0,0) — a valid-looking "north"
  and "flat".
- **`radio_type()`** answers which LoRa chip V1 carries after `InitRadio()`;
  per-chip inits are private.
- **`keyboard_sy7200a`** is the accessory's backlight; on V2 `sy7200a` is the
  screen's.
- **`SetTypeAUsbPowerEnabled()` is V2-only** (XL9535 IO10, the Type-A load
  switch only; the AXP517 boost is a separate call). V1 has no implementation
  and the AIR no API. `board_usb_power.cpp` drives both halves itself.
- **The AIR names parts by chip, like V2**: `InitLr2021()` /
  `SetLr2021OperatingMode()`, `IsEs8390Ready()` / `SetEs8390OperatingMode()`,
  `IsQmc6309Ready()` / `SetQmc6309Sleep()`, and `screen_type()` in its own
  `t_display_p4_air::device` namespace. Board code aliases `ScreenType` per
  target so the panel paths are shared.
- **`kUsbPhyPowerEn` stays on.** LILYGO measures an extra
  **20 mA** on the ESP32-P4 when it is switched off — a vendor measurement nobody
  derives from a schematic.
- The `compatibility_2_x.h` shim absorbs the `*Guide` → `*Base` and
  `HardwareI2c1` → `HardwareI2c` renames, and is documented as going away in
  3.0.0.

---

## 8. Board variants: the V1/V2 Kconfig trap

V1 and V2 are the *same* Kconfig device — `CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4`
is set for both — separated only by a second choice, `DEVICE_VERSION_V1` / `_V2`,
defaulting to V1. They also share one C++ class, `TDisplayP4Driver`, whose
members are `#if`-d on that macro. So a V1-shaped call fails at the member, late
and one file at a time, and **a V2 build that loses its `SDKCONFIG_DEFAULTS` does
not fail: it silently produces a V1 binary.**

`board.cpp` splits three ways (`BOARD_IS_BASE` / `BOARD_IS_V2` / `BOARD_IS_AIR`)
with `BOARD_HAS_*` macros where boards overlap — `BOARD_HAS_KBD_EXPANSION` and
`BOARD_HAS_PANEL_CHOICE` for V1 + V2, `BOARD_HAS_MESH_LORA` for the shared LoRa
backend (SX1262-only code keeps `BOARD_IS_BASE`), `BOARD_HAS_AW86224` for all
three. These macros are file-local; the accessory's files (`board_nfc`,
`board_subghz`, `board_nrf_scan` and the two Flipper SPI bridges) test for any
T-Display-P4. The pins that differ and that C files carry as bare numbers (GDO0
25/30, NFC IRQ 26/27) switch on the version and are `static_assert`ed against
the driver's.

Settings derives `SETTINGS_HAS_ANTENNA_SELECTOR` from Kconfig: Settings ›
Antennas (`settings_antenna.c`) and the status bar's EXT compile only on V1. The
simulator keeps both layouts and selects visibility from its board fixture. An
excluded code path does not establish a missing physical peripheral.

---

## 9. Battery reporting on V1

**Settings › Power & battery is live.** Every value is a label rewritten on a
one-second timer, from the BQ27220: draw (mA), power, voltage, temperature, and
capacity against capacity when new. The draw is the one that earns its place —
switching a radio on moves it by tens of milliamps (§6.1), and no other screen on
the device can say what a feature costs. Measured against the pack: 4.10 V,
970 of 1000 mAh.

**Direction from the status flags, not the sign.** TI's datasheet and
`cpp_bus_driver`'s header disagree about which sign is discharge, so the current
is used as a magnitude and the flags say the direction.

**The status bar tells charging from plugged-in.** Bars for the level on battery
(green / amber < 35 % / red < 15 %), a bolt while charging, a green plug when full
on a cable, and a blue plug with no percentage when the battery is not connected.
Two gauge facts under it:

- `BatteryStatus()` [DSG] is clear in CHARGE *and* in RELAX (TI SLUUBD4A §1.1.11),
  so `charging` needs ≥ 40 mA — a magnitude, which keeps the disputed sign out of
  it.
- **The battery switch is invisible to BATTPRES.** Switched off with USB in,
  BATTPRES stays set, SOC freezes and 0–9 mA flows (560 mA the moment it is
  switched back on). So a cable in, nothing going in and below 95 % is reported as
  "battery disconnected" after 5 s; at or above 95 % it is a finished charge,
  because the LGS4056H terminates before the gauge sets FC (seen idle at 97 %).

CHGINH is not used: the gauge's temperature is its own die, which heats under
charge (38 → 46 °C in 30 s), and the charger ignores the flag at 45 °C. The
Settings temperature row on V1 is that die, not the cell. Settings › Power &
battery has a Power source row and an "External only · Battery disconnected"
screen.

**Open:** the keyboard's 2×21700 pack — the keyboard carries no gauge, charger or
ADC tap, and whether it feeds VBUS or VBAT decides whether a configurable capacity
means anything; asked upstream in
[Xinyuan-LilyGO/T-Display-P4#32](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/32).
