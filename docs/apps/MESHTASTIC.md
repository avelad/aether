# Meshtastic

**Included with Aether**

**Needs:** microSD

Messages over LoRa radio, with no phone, network or subscription. It talks to
any [Meshtastic](https://meshtastic.org) device around you.

![Meshtastic in portrait](../images/apps/meshtastic-portrait.png)
![Meshtastic in landscape](../images/apps/meshtastic-landscape.png)

## What it does

- Channels and private, encrypted conversations, with delivery state, replies,
  reactions and muting.
- Lists the nodes heard: signal, battery, distance, position, telemetry and the
  route to them.
- Shares places as waypoints, with one person or a whole channel, and shows
  them on [Maps](MAPS.md).
- Joins and shares channels with a QR code.
- Notifies you with the app closed, per channel and per conversation.
- Lets you decide who receives your position, and how precisely.

## What each radio can do

V1 carries an SX1262 or an LR2021, depending on the model. V2 and the AIR carry
an LR2021.

| | LR2021 | SX1262 |
|---|:-:|:-:|
| **433 and 868 MHz** | ✅ | ✅ |
| **2.4 GHz** | ✅ | — |

## Good to know

- It never relays other people's messages.
- It has no internet bridge (MQTT), remote administration or store-and-forward.
- The regions are the European ones and 2.4 GHz.
- Other apps that borrow the LoRa radio pause it; the status bar says so.

## What it needs

Messages and nodes are kept on the microSD.

## How it works

> **Design, not status.** What is built and what has been checked on the air
> lives in [ROADMAP.md](../ROADMAP.md) (Phase 6) and nowhere else. This file is
> how the client works, why, and the evidence its decisions rest on.

**Scope, decided:** LoRa only. **No MQTT** — no internet bridge, no
uplink/downlink toggles, and none of the configuration tree that hangs off
them. That is the half of Meshtastic that makes least sense on a device carried
out of range of everything.

---

## 1. The radio, and the seam that makes it replaceable

V1 detects an **SX1262 or LR2021**; V2 and the AIR have an **LR2021**. The
pinned driver uses native Semtech C drivers through `usp_cpp_bus_driver`'s
`Sx126x` and `Lr20xx` C++ adapters. Their `Invoke()` interface forwards official
functions, including radio IRQ routing and status commands. V1's public
initialization API is `InitRadio()`; V2 and the AIR use `InitLr2021()`.

The driver brings no RadioLib or Arduino dependency
([HARDWARE §7](../HARDWARE.md)). The seam earns its place anyway: different
radio chips need their own board backends, and the fake PHY makes the protocol
stack testable without hardware.

**Decision: one seam, native implementations.** Everything above the radio talks
to one interface (`components/meshtastic/include/mesh_phy.h`, abridged):

```c
typedef struct {
    bool     (*configure)(const mesh_radio_cfg_t *cfg);  /* freq, bw, sf, cr, power, sync, boost */
    bool     (*send)(const uint8_t *buf, size_t len);    /* false when the duty budget is spent */
    void     (*set_rx_handler)(mesh_phy_rx_cb_t fn, void *user);
    uint32_t (*airtime_ms)(void);                /* our TX this rolling hour */
    float    (*channel_utilization_pct)(void);   /* all LoRa activity, last minute */
    float    (*air_util_tx_pct)(void);           /* our TX, last hour */
    int8_t   (*max_power_dbm)(void);             /* the fitted PA's ceiling */
} mesh_phy_t;
```

Two implementations, never both linked:

| | When | Notes |
|---|---|---|
| `mesh_phy_board.c` | device | policy only — duty-cycle budget, utilisation buckets, and the radio task (priority 3, below LVGL) that owns RX and TX, woken by the radio's interrupt (§1.1). Chip calls live in `board_lora_*()` in `board.cpp` |
| `mesh_phy_fake.c` | host tests, simulator | packets go to and come from a callback; the whole stack is host-testable with it |

**Board backends.** `board_lora_*()` is built on all three boards. On V1,
`InitRadio()` probes for an SX1262 and then an LR2021. V2 and the AIR use
`InitLr2021()`, which their drivers configure identically (3.0 V TCXO, the same
RF-switch DIOs, IRQ on DIO11), and share V1's LR2021 configuration, RX/TX,
airtime, SPI locking and receive watchdog; only initialization and sleep calls
follow the selected board at compile time. V2 and the AIR are built, not tried
on air.

SX1262 silicon can tune both 433 and 868 MHz, but its RF module and antenna
determine which band a particular unit supports. Settings offers EU_433 and
EU_868 to the user on SX1262 and LR2021 devices; the user chooses the band that
matches the fitted module and antenna. This is not a claim that every module is
dual-band. SX1262 image calibration follows the selected band (430–440 MHz or
863–870 MHz).

On V1, LILYGO confirms that the LR2021 shares its RF interface between
sub-GHz and 2.4 GHz, and that the SKY13453 internal/external switch applies
to both (VCTL high internal, low MMCX1) — it does not restrict 2.4 GHz to
either ([T-Display-P4#33](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/33)).
Aether offers `LORA_24` on V1 with either antenna; the protection that matters
is the 5 dBm HF cap, applied by frequency. The internal
antenna is the one fitted for the purchased sub-GHz variant, so it may be poorly
matched at 2.4 GHz — a range limit, not a safety one. Settings shows no 2.4 GHz
antenna note. V2 LR2021 variants use MMCX1 for sub-GHz and a dedicated MMCX2
path for 2.4 GHz.
V2's and the AIR's LR2021 take 2.4 GHz through the HF RF-switch DIOs their
drivers configure. Settings offers LORA_24 only for LR2021. The LR2021 HF PA is limited to 5 dBm on this board; its sub-GHz PA is
limited by the fitted band and driver table. V1's LR2021 is verified on air on
868 MHz against a stock node and at 2.4 GHz by the user. V2's and the AIR's
LR2021 need hardware checks. Hardware evidence
and remaining gates belong in [ROADMAP Phase 6](../ROADMAP.md#phase-6--meshtastic).

### 1.1 Radio interrupts

Radio events are GPIO interrupts that notify one radio task, with bounded
recovery checks behind them. Measured on V1 below; V2/AIR hardware validation is
tracked in [ROADMAP Phase 6](../ROADMAP.md#phase-6--meshtastic).

#### How it works

- `board_lora_irq_attach()` puts a GPIO ISR on GPIO 5 on V1/V2 and GPIO 2
  on AIR (V1: the XL9535's INT, falling, pull-up; V2/AIR: the radio's line, rising). The ISR only calls
  `vTaskNotifyGiveFromISR()`. Where attaching fails, the same task polls
  instead: RX every 50 ms, TX completion every 5 ms.
- One task, `mesh_rx` in `mesh_phy_board.c`, owns RX and TX. `phy_send()`
  exposes `submit()` / `result()` over a four-slot cooperative scheduler.
  `board_lora_tx_access()` scans before starting TX, and `board_lora_service()`
  reports TX_DONE/TIMEOUT. The service stays available while a job waits. The LoRa mutex and `radio_bus_lock()` are held only
  for each command, not for the whole airtime.
- `board_lora_service()` handles one event per call and the task drains until
  nothing is left. With the IRQ attached it first checks the line (V1: reads
  both XL9535 input ports, which also acknowledges INT; V2/AIR: the GPIO
  level) and skips SPI when it is quiet. A full pass once a second ignores the
  line: it runs the receive watchdog and catches a lost edge.
- The board aborts an RF transmit at its modem timeout plus 500 ms and
  restores receive. Profile changes and radio stop cancel prepared jobs before
  changing hardware; terminal outcomes are consumed once. CAD has a separate
  modem-symbol deadline and never treats a missing verdict as a clear channel.
- **V1 touch storm.** The touch controller's INT is an XL9535 input too, and
  it shares the expander's I²C bus. Dragging a finger produces ~2 150 edges in
  half a minute, each costing two expander reads. After a wake that finds
  nothing, the task waits 50 ms before reading the expander again; a send
  cuts the wait. The XL9535's INT also clears itself when an input returns to
  its last-read value, so edges keep arriving, but they cost only a
  notification.

#### Measured on V1 (SX1262)

Counters over one-minute windows, the stock T-Deck `!0f18702b` as the peer:

| | Polling fallback (by construction) | IRQ, idle | IRQ, finger dragging (no pause) | IRQ, finger dragging (50 ms pause) |
|---|---|---|---|---|
| Task wake-ups / min | 1 200 | 60–90 | 2 227 | 371 |
| Radio status reads (SPI) / min | 1 200, plus 5 ms TX polls | 55–70 | 111 | 112 |
| XL9535 reads (I²C) / min | 0 | ~130 | ~4 300 | ~760 |
| IRQ edge → packet read | 0–50 ms wait | 1.23–1.35 ms (median 1.26, n = 38) | — | ≤ 50 ms |

- 25/25 direct messages from the T-Deck were acknowledged by V1 itself
  (`from = !a0e1c2ca`, not an implicit relay ACK) across three firmware
  builds. V1 sent each ACK 0.3–0.6 s after reading the DM. The 1.4–21 s
  round trips the T-Deck reported are its own channel access and the mesh.
- TX_DONE is handled 6.4 ms after its edge, most of it re-arming receive
  (`StartReceive()`); the bus is not held during the airtime.
- Touch response with the 50 ms pause is indistinguishable by hand.
- Not measured: CPU load, packet loss in bursts or a multi-hour soak, V1's
  LR2021, V2 and AIR (no boards). The RF receiver stays powered, so no battery
  saving is claimed.

#### Why interrupts

Polling RX every **50 ms** at priority 3 and TX completion every **5 ms** costs
about 20 receive-status checks a second with no packets at all. (The receive
watchdog checks the mode at most once a second; `svc_mesh`'s 500 ms service loop
is separate.)

An IRQ notification removes the wait for the next poll and avoids empty status
transfers. It particularly helps the LR2021's single-packet RX: after a packet
it returns to standby, so earlier processing and re-arming shorten the interval
during which another packet cannot be received. The RF receiver stays powered;
no battery saving is claimed.

#### Wiring and the upstream implementation

The definitions below come from the pinned driver; they establish the software
wiring reference, not a measured interrupt path on the boards.

| Board | Radio event signal | P4 interrupt input |
|---|---|---|
| V1, SX1262 or LR2021 | `gpio::xl9535::kRadioDio1 = Xl95x5::Pin::kIo17`, with `kSx1262Dio1` / `kLr2021Dio1` aliases | Shared XL9535 `INT`, `gpio::xl9535::kInt = 5` |
| V2, LR2021 | DIO11, configured as `LR20XX_SYSTEM_DIO_FUNC_IRQ` | Direct `gpio::lr2021::kInt = 5` |
| AIR, LR2021 | DIO11, configured as `LR20XX_SYSTEM_DIO_FUNC_IRQ` | Direct `gpio::lr2021::kInt = 2` |

V1 therefore **does define a radio event signal**. It reaches the P4 through
the expander, rather than as a dedicated GPIO. GPIO 5 names different signal
paths on V1 and V2, and the AIR uses GPIO 2; do not use one unconditional GPIO
handler for all boards. Use the Kconfig target/version at compile time. Source:
[V1 config](../../libraries/lilygo_device_driver/src/device/t_display_p4/v1/config.h),
[V2 config](../../libraries/lilygo_device_driver/src/device/t_display_p4/v2/config.h),
[AIR config](../../libraries/lilygo_device_driver/src/device/t_display_p4_air/config.h).

The change described in [LILYGO issue #20](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/20)
is the direct P4 connection on V2. It is not evidence that their firmware
already services LoRa with a GPIO ISR. Reviewed against `lilygobox-espidf`
`main` at `5f278355e3b7f1b4c5abc8fcf9cc012d53f91529`:

- [V1 `PollRadioState()`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/5f278355e3b7f1b4c5abc8fcf9cc012d53f91529/main/hal/device/t_display_p4/v1/radio.cpp#L1246)
  reads the LR2021 event level through the XL9535 over I²C, then reads/clears
  radio IRQs over SPI when high. Its SX1262 path reads IRQ status over SPI.
- [V2 `PollRadioState()`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/5f278355e3b7f1b4c5abc8fcf9cc012d53f91529/main/hal/device/t_display_p4/v2/radio.cpp#L604)
  reads GPIO 5 and reads/clears LR2021 IRQ status only when high.
- The [Radio view timer](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/5f278355e3b7f1b4c5abc8fcf9cc012d53f91529/main/ui/views/radio_view.cpp#L8488)
  calls `PollRadioEvent()` every **120 ms**. Their LoRa paths remain polled,
  including those that first check the electrical IRQ level.

The board driver initializes the LR2021 with its IRQ routing mask set to
`NONE`. The application must enable the events it consumes, with
`lr20xx_system_set_dio_irq_cfg(DIO11, mask)` on every board.
The driver's `Invoke()` API exposes these commands, and `PlatformHal` offers
`InitGpioInterrupt()` / `DeinitGpioInterrupt()`, so no new vendor API is needed
to attach the P4 handler.

#### Rules the implementation keeps

1. **Keep the ISR small.** Notify the task with a FreeRTOS `FromISR` API;
   perform no SPI/I²C, mutex acquisition, allocation, logging or LVGL work in
   the ISR. Reuse the GPIO ISR service and obey its IRAM requirements.
2. **Give one worker ownership of radio state.** Route RX, TX, configuration,
   sleep and stop through it, including TX completion notifications to the
   synchronous sender. Retain `mesh_phy_t`, duty-cycle accounting and packet
   callbacks. Waking only `mesh_rx` would leave a 5 ms TX poll in place and
   could deadlock if the sender holds the radio mutex while waiting
   for a completion that the receive task must process.
3. **Preserve bus arbitration.** Keep the radio mutex and `radio_bus_lock()`
   around transfers, in their established order. Release the shared SPI bus
   before waiting for a notification: CC1101, nRF24 and NFC must still run.
   Keep the worker below LVGL's priority; no UI work from an ISR.
4. **Drain latched events before waiting again.** Enable RX_DONE, TX_DONE,
   TIMEOUT and the chip's CRC/header/length error flags. Read, handle and clear
   pending status in task context, then re-arm RX as required. Notifications
   may coalesce; their count is not a packet count. Check the pending level
   after handler installation and before blocking, and cover events arriving
   during flag clearing/re-arming. Direct radio IRQs are active-high; V1's
   shared expander INT is active-low. Prefer edge notifications with draining
   to an unmasked level ISR that runs continuously while the line is asserted.
5. **Coordinate the V1 expander.** Prove the IO17 → XL9535 INT → GPIO 5 path
   on V1, then identify/fan out pending inputs in task context. Touch, IMU,
   RTC and C6 wake signals share the expander. Reads acknowledge its input
   state: `Xl95x5::ClearIrqFlag()` reads both input ports. Coordinate every
   consumer that can acknowledge a port; a radio-only handler must not
   discard another peripheral's event, nor may another reader consume the
   only edge that would wake the radio task. Account for both assertion and
   deassertion of the radio output. Polling stays available as the fallback.
6. **Keep recovery and lifecycle bounded.** Retain the mode watchdog at a
   low frequency (once a second), TX
   deadlines and recovery from missed notifications or failed transfers.
   Clear stale flags and notifications on reconfiguration, sleep/resume and
   restart. Disable/mask the handler before tearing down drivers or task
   state, and wake blocked waits when configuration or stop requests arrive.
7. **The AIR uses the same backend.** Its LR2021 routes radio events through
   the same worker contract, on GPIO 2.

#### Validation

- All three P4 targets build. Deterministic host event sequences cover
  notification-before-wait, coalesced events, concurrent RX/TX, TX timeout,
  reconfiguration, sleep/resume and stop; the fake PHY keeps its protocol and
  duty-budget behavior.
- On V1: radio events alongside touch, IMU and RTC activity, each expander
  consumer, and notifications and recovery with the screen dark.
- Owed on V2 and AIR: GPIO 5 assertion, RX_DONE/TX_DONE and error/timeout
  handling, packet exchange with a stock peer, and sleep/resume.
- Owed everywhere: CPU load, and loss and duplicate delivery measured with
  sequence-numbered packets from an independent sender during bursts and a
  multi-hour soak, with the accessory radios and co-processor active.

Code entry points: [mesh PHY worker](../../components/meshtastic/mesh_phy_board.c),
[board radio HAL](../../components/board/board.cpp),
[GPIO interrupt HAL](../../libraries/cpp_bus_driver/src/platform/esp_idf/platform_hal.cpp)
and [expander reads/acknowledgment](../../libraries/cpp_bus_driver/src/chip/i2c/xl95x5.cpp).

### 1.2 The receiver's gain, per packet (LR2021)

The LR2021's ROM latches the AGC step it used for each packet, G1 (least gain)
to G13 (most), and `GetLoraPacketStatus` (0x022A) returns it as byte 9 of a
10-byte answer; the datasheet and Semtech's driver stop at 6 bytes. lr2021-re
found it (`docs/agc-gain.md`). The board reads the 10 bytes after each packet,
the PHY hands the step up with the RSSI and SNR, and the node detail shows it
under them as `AGC G13`. It is not stored in the node file, so a node loaded
from the card shows none until it is heard again, and an SX1262 reports none.

What it tells: a weak packet heard at full gain is just far away; a weak
packet at a low step was heard while something else strong enough to turn the
gain down was on the air — a nearby transmitter desensing this radio.

Measured on V1 (LR2021 SKU), the real mesh on SFNarrow: 72 packets at −104 to
−108 dBm read G13, and 4 from a node a few metres away at −16 and −26 dBm read
G1, while the live step register (0xF30154 bits 23:20) read G13 each time —
the byte is the packet's step, not the current one. Bytes 6–8 are a signed
24-bit frequency offset that groups by sender (about +490, −400 and +180 for
three of them); its units are not established, so it is not shown.

---

## 2. Transmit power and airtime

The radio is configured in **conducted dBm** and uses the fitted PA's per-band
board limit: up to 22 dBm on sub-GHz bands (the LR2021 LF PA table is limited
to 20 dBm below 700 MHz), and 5 dBm on LR2021 at 2.4 GHz. The service applies no
antenna margin and does not silently lower the selected board output to an
ERP/EIRP-derived value. Settings labels the value as
conducted power; actual ERP/EIRP also includes antenna gain, so the antenna and
regional power rules must be checked for the selected installation. Aether does
not claim regulatory approval from the modem profile alone.

This board cap is independent of the regional airtime budget. Budgets are
rolling-hour packet airtime charged only after the modem enters TX, including
transmits that subsequently time out. Queuing, CAD busy/fault and local refusal
consume no airtime. Changing profiles does not clear
them. EU_868 and EU_N_868 share the same accounting window because they occupy
the same 869.4–869.65 MHz sub-band. EU_866 has a 2.5% budget (90 seconds per
hour) in its region metadata, but **transmission is disabled** until network,
APC or equivalent mitigation and spectrum-access requirements have been
resolved for this CLIENT_MUTE device. The Settings notice says that Aether will
not send messages, announcements or location on EU_866. No duty-cycle figure or
transmit-power setting by itself demonstrates compliance.

`svc_mesh_stats()` supplies three distinct figures: detected channel activity
in the last minute; our packet airtime divided by the full hour (also the
`DeviceMetrics.air_util_tx` percentage); and the fraction of the active regional
budget consumed. Channel activity includes TX, decoded RX and modem-reported
CRC/header failures. It is not a measurement of every RF interferer.

### 2.1 Channel access, congestion and automatic hops

Every Meshtastic transmission, including ACKs and alerts, uses random
utilization-dependent backoff followed by CAD. An active reception finishes
first. SX1262 uses four symbols; LR2021 uses four on sub-GHz and eight on
2.4 GHz. Detection hands directly into RX, preserving pending RX flags. A clear
verdict starts TX under the same board/SPI lock. The lock is released during
CAD, backoff and RF airtime. Busy or failed scans defer the copied frame;
no retry attempt or duty budget is spent. CAD does not enable `EU_866` TX.

`mesh_access` is a clock-injected, allocation-free scheduler. Priority order is
ACK/receipt, alert, manual traffic, routine metadata. Eight service slots and
four prepared slots each reserve space for urgent traffic. Backoff does not
reserve the modem, while a scan or RF transmission already running finishes
before the next job. Manual jobs have a two-minute queue/access deadline and
show a failed state if it expires; Settings shows channel wait and the latest
outcome. Borrowing the radio for Espectro defers access; profile changes cancel
old jobs. ACK windows start after actual RF completion and use packet airtime,
modem slot time, contention and the frozen hop budget, with up to three actual
DM transmissions. The complete recipient ACK gets a path-length allowance; a
relay echo is not taken as delivery. A
retry retains the packet ID, nonce, signature and ciphertext; only the mutable
next-hop byte can change as the route recovers (§5.1).

`congestion_control = on|off` and `adaptive_hops = on|off` default to **on**.
They never enable position or telemetry sharing. Congestion control stretches
periodic position, telemetry and NodeInfo intervals above 40 online nodes:
`base × (1 + (online − 40) × 2^SF / (BW_kHz × 100))`. Online means heard on
this profile and actual frequency within two hours. Restored node entries
without a live RF observation do not inflate this count. The configured interval remains the base;
My node shows the effective interval, or no value while sharing is off.
Routine metadata waits at 25% channel activity or half the regional TX budget.
Only one report of each kind waits; unsent prepared metadata is refreshed after
30 seconds so a backlog cannot accumulate stale positions or readings. Routine
NodeInfo uses a three-hour base. Manual announcements keep manual priority.

Automatic hops apply exclusively to our periodic Position, Telemetry and
NodeInfo broadcasts. Chats, DMs, alerts, waypoints, traceroute and directed
identity exchanges retain their configured hop budget. This node remains
**CLIENT_MUTE**, without forwarding other nodes' packets. Directed next-hop
hints for our own traffic are described in §5.1.
The hop history is passive and profile-local: 128 uniformly sampled hash
records, eight distance buckets and a 13-hour seen bitmap. Admission/filtering
sampling denominators rise at 80% capacity; counting keeps the elevated filter
for 13 hourly rolls before stepping down. The 40–80 affected-node walk follows
Meshtastic 2.8.2 HopScalingModule. A ten-second EMA (weight 1/128), 20% engage /
12% release thresholds and three consecutive five-minute confirmations gate
reductions. Recommendations update hourly; quiet networks regain one hop per
hour. Density alone does not lower hops. Cold or expired histories fall back
to the user's maximum and a recommendation never exceeds it.

Four radio contexts share an atomic, SHA-256-checked checkpoint in internal
LittleFS (`/store/mesh-history.bin`), independent of the card. The context digest
binds the identity, actual frequency, region, bandwidth, spreading factor,
coding rate, signature policy, each channel's enabled/AEAD state and each
enabled channel's name and PSK. Raw identity/channel keys are not serialized. A fifth context
replaces one slot. Saving is supervisor-owned: a 30-second debounce and at most
one successful write per minute; failures retain RAM state and back off for
five minutes. An abrupt shutdown can lose the latest uncheckpointed minute.

Recovery requires a trustworthy UTC clock; an unknown clock defers loading.
Absolute age includes time powered off. Future checkpoints, clock rollback or
large clock discontinuities discard the affected evidence; histograms expire
after 13 hours. A delayed clock cannot overwrite already collected live data.
Congestion estimates, EMA, live neighbors and request/ACK evidence are never
restored. Automatic hops start at the configured maximum. Recovered histograms
need 40 distinct newly decoded, policy-accepted RF peers with known hop counts
and fresh congestion confirmations before reducing it. During this validation
period, the recommendation is at least the largest freshly observed distance
plus one, bounded by the configured maximum. The conservative validation lasts
until the saved histogram's window has aged out.

A reliable local GPS fix can invalidate the active context after movement more
than 500 m from a fixed saved anchor; incremental movement cannot drag that
anchor along. Only a local 0.001-degree anchor is stored. The first reliable fix
also separates observations gathered without a location. Validation reads only
an already available fix: it neither acquires GPS nor enables position sharing.
A fix must be no older than five seconds, use at least four satellites and have
HDOP above zero and no greater than five. Without GPS, fresh RF learning still
works; restored route probes stay disabled. Already prepared or transmitted
frames can finish; subsequent preparations use the current policy.

Independent scheduler/count vectors run in `test_mesh_access.c` and the private
checkpoint wire fixture in `test_mesh_history.c`. The production service runs
separate-process restart, movement, clock, channel-binding, corruption and
failed-write checks through `test/host/run_mesh_history.py`. The six-language
controls run through `test/host/run_mesh_air.py` on both panels/orientations.
Physical validation is recorded in ROADMAP Phase 6.

---

## 3. Regions, modem presets and community profiles

These are separate parts of configuration. A **region** selects Meshtastic's
canonical frequency geometry, hash/slot rules, regulatory metadata and airtime
budget. A **modem preset** is a standard LoRa parameter set. A **community
profile** combines a region and standard or explicit modem parameters with its
own channel name, key and optional frequency override. A community name is
never exported as a made-up Meshtastic modem enum.

The operational regions and slot geometry follow the current Meshtastic
[`RadioInterface.cpp`](https://github.com/meshtastic/firmware/blob/develop/src/mesh/RadioInterface.cpp)
and modem parameters follow
[`MeshRadio.h`](https://github.com/meshtastic/firmware/blob/develop/src/mesh/MeshRadio.h):

| Region | Frequency geometry | Default | Airtime / TX policy |
|---|---|---|---|
| `EU_433` | 433–434 MHz; 0 spacing, 0 padding | `LongFast`, channel-name hash | 10% metadata; the first 250 kHz slot starts at 433 MHz and its full width crosses the 433.05 MHz harmonised edge, so that channel is rejected without moving it |
| `EU_868` | 869.4–869.65 MHz; 0 spacing, 0 padding | `LongFast`, channel-name hash | 10%; shared accounting with `EU_N_868` |
| `EU_866` | 865.6–867.6 MHz; 400 kHz spacing, 37.5 kHz padding; 865.7 / 866.3 / 866.9 / 867.5 MHz centers for Lite | `LiteFast`, channel-name hash | 2.5% (90 s/h); receive-only until spectrum access and mitigation are resolved |
| `EU_N_868` | 869.4–869.65 MHz; 0 spacing, 10.4 kHz padding | `NarrowSlow`, fixed slot 1 | 10%; shares the `EU_868` airtime history |
| `LORA_24` | 2400–2483.5 MHz; 0 spacing, 0 padding | `LongFast`, channel-name hash | LR2021 only; 2.4 GHz preamble is 12 symbols; board PA cap is 5 dBm |

`EU_874` and `EU_917` are protocol region codes but have no operational
entries in the current upstream table, so Aether does not offer them. Amateur
radio allocations need a separate policy for identification, traffic content,
power and duty-cycle restrictions; they are not enabled by choosing one of
these profiles.

### Standard modem catalogue

Bandwidths are **sub-GHz / LORA_24**. Presets shown in Settings are filtered by
region and radio controller. `ShortTurbo`, `MediumTurbo` and `LongTurbo` use
500 kHz below 1 GHz and 1.625 MHz at 2.4 GHz. Their 500 kHz sub-GHz variants
fit `EU_433` but not `EU_868`; the 1.625 MHz variants are not offered on LR2021
because its reviewed controller has no 1.625 MHz LoRa bandwidth enum.

| Preset | Bandwidth | SF | Coding rate | Regions offered |
|---|---:|---:|---:|---|
| `LongFast` | 250 / 812.5 kHz | 11 | 4/5 | `EU_433`, `EU_868`, `LORA_24` |
| `LongSlow` | 125 / 406.25 kHz | 12 | 4/8 | `EU_433`, `EU_868`, `LORA_24` |
| `MediumSlow` | 250 / 812.5 kHz | 10 | 4/5 | `EU_433`, `EU_868`, `LORA_24` |
| `MediumFast` | 250 / 812.5 kHz | 9 | 4/5 | `EU_433`, `EU_868`, `LORA_24` |
| `ShortSlow` | 250 / 812.5 kHz | 8 | 4/5 | `EU_433`, `EU_868`, `LORA_24` |
| `ShortFast` | 250 / 812.5 kHz | 7 | 4/5 | `EU_433`, `EU_868`, `LORA_24` |
| `LongMod` | 125 / 406.25 kHz | 11 | 4/8 | `EU_433`, `EU_868`, `LORA_24` |
| `ShortTurbo` | 500 / 1,625 kHz | 7 | 4/5 | `EU_433`; 2.4 GHz controller support required |
| `LongTurbo` | 500 / 1,625 kHz | 11 | 4/8 | `EU_433`; 2.4 GHz controller support required |
| `LiteFast` | 125 kHz / — | 9 | 4/5 | `EU_866` |
| `LiteSlow` | 125 kHz / — | 10 | 4/5 | `EU_866` |
| `NarrowFast` | 62.5 kHz / — | 7 | 4/6 | `EU_N_868` |
| `NarrowSlow` | 62.5 kHz / — | 8 | 4/6 | `EU_N_868` |
| `MediumTurbo` | 500 / 1,625 kHz | 9 | 4/5 | `EU_433`; 2.4 GHz controller support required |

Seven stock presets are offered in EU_868, including `LongSlow` for
interoperability. The three 500 kHz sub-GHz Turbo presets are
not a blanket European exclusion: the 1 MHz `EU_433` plan can fit them, while
the 250 kHz `EU_868` plan cannot. LR2021's unavailability of the separate 1.625
MHz wide-LoRa mode also keeps 2.4 GHz Turbo out of its UI.

### Community profiles

Settings presents standard modem presets and community profiles for the
selected region in one **Radio profile** selector. Choose a region first;
community profiles from other regions do not appear in its list. Standard
entries keep their canonical Meshtastic names; community entries are tagged
“Community” and show their profile name in Settings and throughout the
Meshtastic app. That display name never replaces the canonical modem preset
used by channel hashing, radio setup or QR export.

Community profiles remain separate from the standard modem catalogue:

| Profile | Region / modem | Channel and radio settings |
|---|---|---|
| `SFNarrow` | `EU_868`, `use_preset=false`, BW 62.5 kHz, SF7, CR 4/5, slot 4 | Channel `SFNarrow`, key `AQ==`; calculated center 869,618,750 Hz. An imported explicit override such as 869,618,000 Hz is kept exactly. It stays `SFNarrow`, is never renamed to `NarrowFast`, and is never migrated to `EU_N_868`. |
| `Medium24` | `LORA_24`, standard `MediumSlow` (BW 812.5 kHz, SF10, CR 4/5) | Override 2,482,000,000 Hz; primary channel `Medium24`, key `AQ==`, hop limit 3. The QR carries `use_preset=true`, `MEDIUM_SLOW=3`, `LORA_24=13` and the frequency override; it does not invent a `Medium24` modem enum or use the 250 kHz sub-GHz value. |

Applying `Medium24` changes the radio and starts from its own primary channel;
the channels of the profile it replaces are kept, not overwritten (see
*Switching profiles* below). Existing position and privacy preferences remain
unchanged; MQTT, location sharing and other publishing settings are not
enabled as a side effect.

Meshtastic display names participate in channel hashing, so Aether keeps their
canonical spelling. The standard enum `LONG_MODERATE` is displayed and hashed
as `LongMod`, not `LongModerate`. When `use_preset=false`, QR exports carry the
explicit modem parameters; the community profile's visible name is not used as
a modem enum. Slot arithmetic and the full occupied channel width are checked
before applying a config. This rejects the first `EU_433` channel that extends below 433.05 MHz and any rounded `LORA_24` slot
whose occupied width crosses 2483.5 MHz, without silently shifting a channel or
changing the hash's slot count.

A `/store/mesh.cfg` without a region loads as `EU_868`, keeping channel names
and keys, node identity, position settings and explicit frequency overrides; a
`preset=SFNarrow` line loads as the explicit modem parameters with its exact
channel, key, identity and frequency.

### Switching profiles

A channel belongs to the mesh it was set up on, and that mesh is a **radio
profile**: the region, the modem (standard preset, community profile or custom
parameters) and an explicitly pinned slot or frequency
(`mesh_config_profile_id()`). The people on a private channel created on
`LongFast` are on `LongFast`; moving the radio to `MediumFast` does not bring
them along. A stock node's default channel is named after the preset
(`Channels::getName()`), so the default channel of `LongFast` and the default
channel of `MediumFast` are two different channels.

So each profile owns its channel set. Saving a configuration on another
profile (`mesh_config_save()`, the one path Settings, the app, scanned codes
and beacon offers all take) puts the outgoing set away in
`/store/mesh_profiles.cfg` (`mesh_profiles.h`) and brings back the incoming
profile's set, or its defaults the first time: the default primary, or a
community profile's own channel. Nothing is deleted by a switch:

- **Every channel a person configured is kept**, with or without messages: a
  private channel's key cannot be recovered from the air.
- **The untouched default primary is kept only when it has messages.** Without
  them there is nothing to lose and it comes back on its own; a profile tried
  for a minute leaves nothing behind.
- **A code that replaces the configuration** keeps its own channels in their
  slots and merges the kept set of its profile behind them: the same channel
  once, the others in free slots, their history moved with them.
- **At most eight profiles are kept**; a ninth evicts the one put away longest
  ago, with its channel history.

In the app, the chat list shows only the live profile's channels. Kept profiles
are listed under **Other radio profiles**, with their channel and message
counts and unread badge. Opening one lists its channels under their own names
(the default channel kept from `LongFast` still reads `LongFast`); their threads
are readable and not writable, because their slot numbers belong to the live
profile's channels on the air. Each kept profile offers **Switch radio to …**,
which is the same save Settings makes, and **Forget this profile**, behind a
question, which deletes its channels, keys and channel history; direct chats
stay. `svc_mesh` refuses a send to a channel conversation of a kept profile.

Direct conversations belong to the person, not to the radio, so they stay in
the list across profiles. A peer last heard on another profile reads **Heard on
…** in the list and a warning in the thread; sending is still allowed, because
they may have moved too and the delivery mark says whether it arrived. Inside a
direct thread, a centred line marks where the profile its messages went over
changed.

The presets, region geometry and configuration loading have host known-answer
tests. The QR
vectors are hand-computed protobuf bytes checked independently of the encoder;
physical LR2021 exchange for `Medium24` remains unverified.

---

## 4. What the mesh actually does, and what Aether implements

Meshtastic is not "text over LoRa".

### Features

| Feature | Why it earns its place |
|---|---|
| Primary + secondary channels (32 local slots) | Aether accepts more locally than stock Meshtastic clients' 8 slots; slot numbers are local, while packets identify the channel by hash |
| **Join / share a channel by QR** | The `meshtastic.org/e/#…` link is base64url protobuf. The codec and both join/share screens are built, including the explicit frequency in full links. Joining happens from the code reader (`os_codeinfo`); sharing offers "Channel only" (`?add=true`) and "Channel and radio" |
| **Manual channel editor** | Built. Meshtastic › Chats › Add › Create opens it: name, and Default (AQ==), Generate key, Enter key or No encryption. Generated 32-byte keys are shown before saving and can be regenerated. Manual keys accept Base64/hex (1-byte shorthand or 16/32 bytes); invalid/weak lengths are refused. Slot 0 cannot be deleted |
| Text on a channel | The point |
| **Direct messages** | Addressed to a node number instead of broadcast. Current Meshtastic peers require PKC; our X25519/AES path is built and checked on hardware |
| Acknowledgements and retries | Incoming acknowledgements and routing errors update message state. A direct message has up to three actual transmissions with airtime/contention-derived ACK windows after RF completion; exhaustion becomes UNACKED |
| Node list with **hop count** | `hop_start − hop_limit` from the header. The relay byte is stored (`relay_low_byte`) but not shown. The list searches name, short name and `!id`, sorts by recent/name/hops/signal and filters to favourites |
| **Node detail** | Names, `!id`, hardware model, role, their status (§4.5), hops, RSSI/SNR and, on the LR2021, the receiver's AGC step for that packet (§1.2), position, battery, voltage, Channel Util, Air Util TX, uptime, channel-1 current, last heard. Actions: ask who this is (nameless nodes), view on map, message (only when their key is known), trace route, favourite |
| **Node position** | Received coordinates are shown; altitude is stored. The detail opens Maps centered on that node. The detail adds distance and compass bearing from our own GNSS fix when there is one |
| **Nodes on the map, with a layers button** | The map draws Remote ID aircraft on `s_air` with the same projection; mesh nodes are a second layer. The button says what is DRAWN, never what the radio listens to |
| Our own position broadcast, with precision | See §6 — a recent GNSS fix is sent on the first permitted channel with channel-specific precision and shared movement/interval limits; off by default |
| Device role — **CLIENT_MUTE** | Fixed for this handheld; it never relays other nodes' traffic |
| **Telemetry** | Receive device, environment, air-quality, power, health, soil/water, host and radio/traffic statistics. Node details select a report type, show received fields and age, and offer directed queries (§4.3b). My node → Telemetry controls our optional device/pack-current broadcasts and answers (§4.3a) |
| Duty-cycle and airtime budget | Region-specific rolling-hour accounting is enforced and shown in Settings › Meshtastic › Radio; EU_866 is 90 s/h but receive-only, and EU_868 / EU_N_868 share usage — see §2 |
| Message notification | Fires with the app closed, through `os_notify`. **Per channel and for direct messages separately** — see §4.1 |
| Antenna choice | V1 only: Settings › Antennas (its own section, because the LR2021's other apps share the antenna) offers Internal / External (MMCX) through the SKY13453; 2.4 GHz works on either (5 dBm cap). V2's LR2021 uses its separate 2.4 GHz MMCX2 path; the AIR's LR2021 has no antenna selector |
| Conversations | Four sections, Chats / Nodes / Pins / My node (§4.3). Chats lists channels and directs under two headings. A direct conversation is deleted by swiping its row; channel conversations cannot be deleted. Long-press a row to mute or unmute its alerts |

Conversation rows follow their content height, with a 112 px minimum. The
last-message preview shows at most two visual lines and preserves explicit
and empty line breaks; CRLF is displayed as one break. Hidden text ends in dots.
Headings and mute notices each have their own line. Opening the conversation
shows the unchanged complete message. The ordinary flex list fits all
`CONV_MAX` (56) rows in its first page, so variable heights do not need a fixed
virtual-row pitch.

### 4.3 How it looks

**Four places, always in sight.** Chats, Nodes,
Pins and My node are a segmented control on each section's own screen when
upright, and a rail down the left of **every** view when sideways — a node's
detail still says "Nodes" beside it. My node holds our identity, status and one
Edit name and status action; its editor saves explicitly, so Cancel or leaving
it discards the draft. Chats offers Add channel beside the channel heading: scan
a QR, use an invitation link or create a channel. Sharing the full configuration
is there too. Settings keeps the radio controls in its standard
cards, without identity, channels, position controls or duplicate message
switches. Position sharing and its precision and movement rules live under
My node → Location.
Telemetry sharing, its interval and individual readings live under
My node → Telemetry (§4.3a).
Back pops one view and leaves the list as it was (filters, search, scroll); the rail goes to the top of a section from
anywhere, clearing the search and keeping the favourites filter and the sort,
which are preferences. Each view is `[rail | body]`; the rail exists in both
orientations and is only shown sideways, so a rotation changes flags and flex
flow and creates nothing inside `SIZE_CHANGED`.

### 4.3a Telemetry sharing

My node → Telemetry saves each change immediately in `/store/mesh.cfg`:
`telemetry = on|off`, `telemetry_every` in seconds and `telemetry_fields` as a
bitmask. The master switch starts off, including configurations without these
keys. The five device fields start selected; battery current starts unselected.
Turning sharing off preserves both the selection and interval, and receiving
other nodes' telemetry remains enabled. An enabled master with no selected
fields sends nothing and asks the user to select a value.

| Bit | Reading | Meshtastic field |
|---|---|---|
| 0 | Battery percentage or external power | `DeviceMetrics.battery_level` |
| 1 | Battery voltage, V | `DeviceMetrics.voltage` |
| 2 | Detected channel activity, last minute | `DeviceMetrics.channel_utilization` |
| 3 | Our transmitted airtime, last hour | `DeviceMetrics.air_util_tx` |
| 4 | Seconds since boot | `DeviceMetrics.uptime_seconds` |
| 5 | Magnitude of pack current, mA | `PowerMetrics.ch1_current` |

The interval choices are 15/30 minutes and 1/2/4/6/12/24 hours, with 30 minutes
selected initially. Each selected telemetry variant uses its own packet on the
primary channel, with the channel's encryption and signing policy. Current
therefore adds a separate power packet; a current-only selection emits no
DeviceMetrics packet. Missing readings are omitted, and an empty report is
never sent. Zero current is a valid reading when the pack is present.

Enabling or editing the selection schedules the first report after one minute,
subject to the interval since that variant's last successful send. Subsequent
successful reports wait the effective congestion-scaled interval; refusal or unavailable readings
retry after five minutes. Device and power reports have separate deadlines.
Radio off, a disabled primary channel and the existing regional/airtime gates
prevent transmission. Switching radio profiles does not restore a different
telemetry preference. A saved change applies without retuning: queued reports
from another selection are discarded before transmission, while a frame already
in flight can finish. Radio restarts preserve the last-send interval within the
current boot.

The battery cache provides current through the V1 BQ27220 and the V2/AIR AXP517
paths (`HARDWARE` §5d). This is pack current magnitude, not USB input current.
V1's temperature is the gauge die; V2/AIR report pack NTC temperature. Neither is
published as ambient or body temperature. There is no ambient or health sensor
configured for transmission. SOH, cycle count, estimated capacity and calculated
watts remain local battery diagnostics; the selected standard wire fields do
not represent them. Received uptime and channel-1 current appear in node detail
and remain in memory, like received voltage.

**One palette.** Violet (`0x7b61ff`, the app's Home colour) for selection, the
primary action and unread counts; red only for what went wrong. On the AMOLED
the ground is true black (`os_ui_color_bg()`, shared with the shell) and the
cards step down so they do not float; the TFT keeps its near-black.

**Rows with avatars.** A node is a circle in a colour derived from its number,
with its short name (or the last four hex digits, the firmware's default short
name); a channel is a rounded square with a hash. The same colour heads that
node's bubbles in a channel thread. Node rows add the signal's bars over its dBm
([Signal](../components/signal.md)), and a battery column sideways. Search, the favourites
filter and the sort share one row; the sort is a sheet.

**Node information** keeps the full name and role in the header only. The name
uses `os_label_scroll()` on one line when it does not fit. Message,
Map and Favourite share one row; their labels also scroll when needed. The
node's status stays under its identity. Portrait stacks the information;
landscape puts identity and actions on the left, with traceroute and readings
on the right.

**Traceroute stays inside node information**, in a folding card. Only Query,
Refresh or Retry starts a transmission: opening the node, live rotation,
language changes and folding only display the service's snapshot. The last
result belongs to its target; another node shows Not queried. A manual query
shows queue/wait status and the 30-second countdown, then opens the received
route with per-link SNR and the return path. Hop slots prefer short names, with
a scrolling full-name/ID fallback. Long paths wrap into rows of up to four
nodes; an unavailable return route is stated explicitly. Closing the card
releases its UI timer and wake lock; the radio service owns the request.

**Who can read it, in the thread's header and the channel's information** —
a label and a colour, no explanation:

| Label | When | Source |
|---|---|---|
| Not encrypted | PSK empty or index 0 | `mesh_psk_kind()` |
| Default key | index 1 (`AQ==`), or the default key written out | the published key, `1PG7OiApB1nwvP+rz05pAQ==` |
| Known key | the other one-byte indices or their expanded default-key variants | publicly known keys, without implying a node public/private key pair |
| Weak key | any other length, which the firmware zero-pads | |
| Private · AES-128 / AES-256 | 16 / 32 bytes | |
| End-to-end | a direct, with the peer's public key (X25519 + AES-CCM) | `svc_mesh_can_dm()` |
| Waiting for their key | a direct without it — sending is refused | |

**A tap on any message** opens a sheet: the message quoted, five reactions and
"+" for the catalogue, then Reply, Copy text, a direct message to the sender
(channels), their node and the message's details (time, conversation,
security, hops, state, attempts, packet id). Our own unacknowledged message
says how many attempts failed and offers *Send again*, which sends a new copy
and leaves the failed one marked. Per-message RSSI/SNR is not stored, so the
details do not show it.

**Send my location**, in a direct conversation only: the first row of the
📍 sheet when there is a fresh fix (and a clock to date the expiry) -- and with
neither, no row at all. One tap makes a pin at our position, named "My
location", locked to us, expiring in one hour, and sends it sealed through
`svc_mesh_waypoint_send_to()`, the editor's own path; it lands in the thread as
a pin card with its map button. There is no live location: re-sending every few
minutes would spend the airtime budget.

**The thread's header** names the conversation and its security; tapping it
opens the node (a direct) or the channel's information: its slot and preset,
its security, its alerts switch, a share link carrying that channel alone in
add mode, Settings, *Clear conversation* behind a question and, on any channel
but the primary, *Remove channel* behind a question that names it. Removal is
`svc_mesh_channel_remove()`, the same call Settings makes: the slot is cleared
and saved, its history, unread mark and notifications go, its alert switch is
reset so a later channel in that slot does not inherit it, and the radio is
reconfigured. A swipe on the channel row was considered and not built: the same
gesture deletes only a direct's messages, and a channel's key is not something
to lose to a flick.

Checked in the simulator on both panels in both orientations
(`--test-mesh-ui`, `--test-meshtastic`, `--test-input`, `--audit-touch`,
`--audit-fonts`); not yet tried by hand on the device.

### 4.3b Queries and readings in node details

A node's detail contains **Request location** and **Request telemetry**, with a
selector for Device, Environment, Air quality, Power, Health, Soil and water,
Host system, Radio statistics and Traffic management. Opening the view or
selecting a report is read-only. The same view is reachable from Maps.
Portrait places received readings after the node's metadata and the query
controls last, below the readings. Landscape uses the detail's two columns.
Rotating moves the existing cards and preserves the selected report and query
state. Pending queries hold the screen awake and release the hold when the
view closes or the query finishes.

Queries are directed `POSITION_APP` or `TELEMETRY_APP` packets with
`want_response`; telemetry carries an empty selected oneof. Our NodeInfo
precedes the first query to a peer so it can address its response. PKI is used
when its public key is known; otherwise the primary channel carries the query.
Each query kind is limited to one request per minute across peers. Waiting
starts after radio completion, with a 30-second data-response timeout. The
sender, request ID, port and telemetry variant must match. A radio ACK,
another sender, another variant or a periodic report cannot complete it. Fast
responses also match when RF completion precedes supervisor consumption. Late
reports can update readings without reviving a timed-out request. No response
means unknown availability; the screen does not assert that sharing is off.

Aether answers directed location requests only while location sharing is on,
with a fresh valid GNSS fix and the primary channel's effective precision.
The public-channel cap applies; replies omit altitude and timestamps. Reply
hop budgets account for the request's observed path, matching the pinned
RoutingModule rule. Incoming requests enter a bounded queue; GNSS/battery
snapshots and reply construction run on the mesh supervisor, outside the PHY
receive task. The position reply throttle is three minutes. Telemetry answers are opt-in through
the same master switch and individual fields as periodic sharing, with a
one-minute throttle per kind. Only DeviceMetrics and the selected pack current
can originate here. Changing the selection or switching sharing off withdraws
prepared answers; an RF transmission already started can finish. There are no
additional environmental or health sensors or acquisition controls.

The receive codec follows the protobuf revision pinned by firmware
`v2.8.2.d5f1619`. It accepts scalar fields of DeviceMetrics, EnvironmentMetrics,
AirQualityMetrics, PowerMetrics (channels 1–8), LocalStats, HealthMetrics,
HostMetrics, TrafficManagementStats and SoilWaterMetrics, plus the host text.
The deprecated repeated environment temperature array is skipped; indexed
temperature fields are supported. Unknown fields are
skipped, malformed variants/wire types are rejected, and nonfinite readings
are omitted. The basic weather sanity limits remain in force.

A bounded PSRAM cache retains the latest 64 `(node, variant)` reports in RAM;
the least recently updated report is replaced when full. It clears on radio
reconfiguration. Snapshots have a local receipt time. Optional fields absent from that report
are not zero or attributed a newer age; non-optional statistics and host
scalars follow protobuf's zero defaults. Empty request selectors do not become
received readings. Host byte counts retain 64-bit precision, host load divides the wire value
by 100, and particle counts retain their `/0.1 l` unit. Host text is truncated
at a UTF-8 boundary. These received readings do not change our sharing settings
or enable local acquisition. Existing device/weather summaries remain available
in the node model.


### 4.1 Notifications and favourites

Both use the app's message and node stores; notification references are handled
by the OS and consumed when the app opens.

**Notifications configurable per conversation.** One switch for direct
messages and one per enabled channel, on a long-press of the conversation row
and in the channel's information (stored as a bit mask
in NVS namespace `mesh_alert`, not in `mesh.cfg`) — the same stored setting, because
nobody walks to Settings to silence a channel that is bothering them right now.
Silencing is not leaving: a muted channel still receives and still counts
unread, and the difference shows the moment it is opened.

**A conversation being read is not notified, and nothing is read unseen.**
The open thread tells `svc_mesh_set_viewing()` which conversation is in front
of somebody -- the thread on top, in the app in front, with the screen on and
unlocked -- and `refresh_notes()` skips it the way it skips a muted one. The
same test gates marking messages read: the thread keeps running behind a dark
or locked screen, and marking arrivals read there would make the lock screen
light up with a notice that vanishes before anybody unlocks. The notice stays
until the thread is seen again, and is read then. The app re-checks every
700 ms; a message in the moment between the screen going
off and that check is announced quietly when the check runs.

**Tapping a notification opens the conversation it came from — the seam is
built.** `os_notify_post_ref()` stores an opaque string beside the notification
and `os_notify_take_ref()` hands it back as the app comes forward; nothing in
`os_notify` interprets it. It is consumed on read, so opening the app by hand
afterwards does not land back on the same conversation, and the **shade path
captures it from the tapped card** rather than by looking up the app id —
several notifications from one app can be waiting, and opening the newest when
the oldest was tapped is the wrong conversation. The Calendar wants the same
thing for an event, which is why it lives there and not here.

**Several unread conversations collapse into one summary.** A busy mesh cannot give a banner per
packet. The rule is: one unread conversation posts its own line and opens that
thread; two or more become a single "7 unread messages in 3 conversations" that
opens the list. `os_notify_update()` replaces a notification in place, matched on app id and *title*, without re-sliding the
banner or adding another unread — so the title stays "Meshtastic" and only the
body changes.

**Favourites** (`mesh_nodedb.c`). The node list is 107 entries on a real Spanish
mesh, and sorting by last-heard buries exactly the node somebody cares about. A
favourite pins to the top **even when it has not been heard for days**, which is
precisely when it is worth seeing. Two rules, both with negative controls: a **full table never evicts a favourite** — one that vanished the
moment the mesh got busy would be the opposite of pinned, and on 107 nodes busy
is normal — and when *every* slot is pinned, a new node is **refused rather than
swapped in**, which is honest and rarer than losing the nodes somebody chose.

The order is computed on insert, not on read: a list that re-sorts while
somebody is scrolling moves the row out from under their thumb, and on a mesh
where a packet lands every few seconds that would be constant.

**Capacity and retention.** The table holds **2048 nodes** in
PSRAM. When full, it replaces the least recently heard node that is **neither
a favourite nor a saved direct correspondent**. If every entry is protected,
new entries are refused; existing peers continue updating normally.

Opening a direct chat, receiving a direct message or sending one saves a
`has_chat` marker with the node (`@C1` in `nodes.txt`). It is independent of
the bounded message history, so losing the last message to the 300-message
limit or expiry does not lose the peer's name, position or public key. The
empty chat remains in Chats and can still receive a private waypoint. Explicit
chat deletion clears the marker; a favourite remains protected independently.
Its encryption label reflects the saved key even with the radio switched off.

`mesh_nodedb_prune()` forgets unprotected nodes unheard for **30 days**. The
service runs it on restore and every hour, including while the radio is off,
using monotonic time for scheduling and requiring a plausible wall clock for
expiry. Removal increments the node revision so an open list refreshes, and
the service defers the card write to its normal save cycle. Startup restores
nodes and messages together **before pruning**, so a direct correspondent is
marked from the message files even when those messages have already expired. Maps and
Meshtastic use the same restore path and never reload over live traffic.

Verification: `test_mesh_nodedb.c` checks independently written chat-marker
records, mixed protected full tables and full-capacity names/keys/statuses under
ASan/UBSan. `test/host/run_mesh_retention.py --retention-only` exercises message files
without chat markers, hourly maintenance with the radio off, ring rollover, card
reload and actual swipe deletion on TFT/AMOLED in both orientations. The table
occupies 528 KiB of PSRAM in the V1 link map; the shared temporary text buffer
is bounded at 448 KiB. Device latency and a long-running radio soak are unmeasured.

Two rules, both with negative controls. **A favourite or saved chat is never pruned** — a
repeater somebody depends on going quiet for a month is exactly when they want
to see that, not to have the evidence deleted. And **a clock that jumped
backwards prunes nobody**: `last_heard_s` is wall clock, so an SNTP step or a
GNSS fix correcting the RTC puts every timestamp in the future, and unsigned
arithmetic would then make every node look ancient and empty the list in one
call. The position timer faces the same clock step and answers "send anyway";
here the safe answer is "touch nothing".

**No microSD is not our screen to draw.** `.needs_sd` is the established
pattern: the launcher tile dims to 40 %, the app refuses to open, and a tap
shows a five-second explanation. An in-app "insert a card" screen would be a
second answer to a question the OS already answers. The only hand-written part is the `WHY_*` entry in
`app_launcher.c` — see [Built-in apps](../BUILT-IN-APPS.md).

### 4.2 The conversation thread

**A timeline that changes at its ends.** The message store's revision is
global: a message on another channel, or an acknowledgement for another chat,
moves it. Rebuilding the whole thread on every move would delete every bubble
and drop the reader back at the newest one, every 700 ms on a busy mesh.

`tl_build()` lays the conversation out as one list, oldest first, with the
channel's pins woven in by time, each entry carrying a signature of everything
its drawing depends on (delivery state, reactions, a shared pin's fields).
`thread_sync()` compares that list against what is drawn: new entries are
appended, an entry whose signature changed is redrawn where it stands, and a
change elsewhere in the store touches nothing. Only an entry leaving the middle
(a pin lapsing, the store dropping its oldest) redraws the run, and then around
the bubble that was on screen. `os_list` is not used: its virtual mode needs
fixed-height rows, and its pages grow downwards — a chat needs variable
heights, the newest at the bottom, and older ones arriving above.

- **Upwards without a button.** The newest 20 entries are drawn on open. Within
  a screen of the top, 10 more are inserted above, from a timer rather than the
  scroll event, and the scroll grows by exactly their height, so the bubble
  being read does not move. The top line says "Loading earlier…" while there is
  more, and "Start of the conversation" at the oldest message the store holds.
- **The way back down**, as in WhatsApp: a round button in the corner once the
  end is more than a screen away. Messages arriving while the reader is up
  there are counted on it; one tap goes to the newest message and marks the
  conversation read through it. Far up a long thread (more than 40 entries
  drawn) it starts again from the newest page instead of keeping a few hundred
  bubbles. At the
  bottom a new message scrolls into view and is not counted.
- **Unread.** Counts show the full number, including totals above 99. The
  portrait Chats caption stays centered with its badge at the top right.
  The "New messages" divider stays where it was placed on open.
  With more unread than fit on screen, the thread opens at the divider rather
  than at the last bubble, and the button counts the unread still below.
  If the card history is still being restored, opening waits for it before
  placing the divider or advancing the reading position. Received messages are
  marked read as their bottom edge reaches the visible feed, while the app is
  in front, unlocked and the screen is on. The button and Chats badge count
  the remaining unread as the reader scrolls. The position is saved with the
  history for channels and direct conversations; leaving and reopening resumes
  at the first remaining unread. Scrolling back never increases the count.
- **Sender names** are repainted on every drawn bubble, so the senders on
  screen pick up their NodeInfo name as soon as it arrives.

Checked in the simulator (`--test-mesh-ui`, both panels, portrait and
landscape): another channel's message leaves every bubble at the
same pixel, three arrivals while reading are counted and move nothing, an
acknowledgement redraws in place, each load from the top keeps the anchor
bubble's position, and an open with fourteen unread lands at the divider.
Measured on V1 in landscape (timing every `lv_timer_handler`
pass, 120 seeded messages kept in RAM only): opening the
thread is one 151 ms pass with 20 bubbles (253 ms with 40); a message on
another channel costs at most 4.9 ms and moves nothing; three arrivals while
reading are counted and leave the top bubble at the same pixel; each load from
the top keeps the anchor at y = 136 and holds one pass for 82 ms with 10
bubbles (172 ms with 30) — a plain scrolling frame there is ~46 ms. About half
of a load is LVGL laying out the new wrapped labels; marking read and
refreshing notifications are ~5 ms. The button returns to the end and hides.

### 4.4 Critical alerts

**What upstream does, read from the code.** The protocol calls `ALERT_APP`
(11) "same as Text Message but used for critical alerts" (`portnums.proto`).
The Android app raises it as its own critical notification, even over the
conversation on screen, and only conversation mute silences it
(`MeshDataHandlerImpl.kt`). The firmware also treats as an alert any text that
carries an ASCII BEL while an alert-bell output is enabled, and that one breaks
through mute (`MeshService::isAlertPayload`). No official app was found that
sends one.

**Received.** Port 11, or text with a BEL (the BEL is removed), is filed as a
message marked `alert` (stored as an `al:1` token, host-tested) and drawn with a
red edge and "ALERT" in the thread and a ⚠ in the list. It rings through
`os_ring` -- the alarm's mechanism: full screen in front of the lock, the tone
through Silent, the buzz, the screen held on -- **even when the conversation is
muted**: it is an alert. At most one ring a minute per sender (the rest are
filed, marked, silent); it stops by itself after 60 s. *Silence* stops it and
keeps its notice (reference `a` + the conversation's); *Open* goes to the
conversation. The clock alarm outranks it. Alerts are left out of the ordinary
message notice, which they would duplicate.

**Sent.** A long press on Send offers *Send as alert*; it always asks first,
with the text, where it goes and that conversation's security label. It goes on
port 11 with a BEL appended, so a stock node rings its alert bell too; our copy
is marked and kept without the BEL. One per conversation every 30 s.

Checked in the simulator on both panels (`--test-meshtastic`): both received
forms, muted conversation, once-a-minute, 60 s stop, Silence, Open, and the
frame we send decoded off the air. The user has validated hardware functionality;
status is recorded in ROADMAP Phase 6.

### 4.5 Node status

A node publishes one short sentence about itself — "En refugio Góriz",
"Batería baja" — on `NODE_STATUS_APP` (port 36), a `StatusMessage` with one
string of at most **80 bytes** (`mesh.options`). Firmware 2.7.20 and later
carry it (`StatusMessageModule`); the Meshtastic design decision is
[meshtastic/design#115](https://github.com/meshtastic/design/issues/115), and
Android, iOS and the stock screens (BaseUI) all draw it; the T-Deck's colour UI
(`device-ui`) does not.

**Theirs.** Shown under the name in the node list (Notes glyph, ordinary text
colour, never tinted) on one line that scrolls when it does not fit
(`os_label_scroll`), because the list is virtual at a fixed row
height; and as the first card of the node detail, whole, with how long ago it
arrived. The search matches it. An empty status clears what we held — proto3
sends `""` as zero bytes, and that is how a node takes its sentence back. It is
never a notification: it is not a message to anybody. Stored with the time
heard in `/sdcard/Meshtastic/status.txt` (`num heard text`, a file of its own
because 80 bytes would double the longest line of `nodes.txt`), so a reboot
does not hide it for up to the 12 hours a stock node takes to repeat it.

**Ours.** Meshtastic › My node › Edit name and status: a one-line field
with its byte count ("41 / 80 bytes" — an "ñ" costs two and an emoji four;
the cut is made on a character boundary). Save applies the names and status;
Cancel, Back and a section change leave the stored identity unchanged. The
profile shows the status and when it last went out. Clearing the field and
saving removes the status. `svc_mesh` sends it as the firmware does: a broadcast
on the primary channel,
no acknowledgement, two minutes after the radio comes up and every 12 hours,
plus at once when it changes. Clearing it sends one empty status so the mesh
forgets the old sentence; with no status nothing is sent. Stored as
`status = …` in `/store/mesh.cfg`.

Checked: the codec against `StatusMessage` bytes serialized by Google's
protobuf from the upstream `mesh.proto` (host); in the simulator, a received
status through the radio path into the list (one line, scrolling) and the
detail, ours sent on a change and cleared with an empty one, both panels and
both orientations; V1 compile. The user has validated hardware functionality;
status is recorded in ROADMAP Phase 6.

### 4.6 Detection sensors

A node with a PIR, a reed switch or a radar on a pin runs the firmware's
`DetectionSensorModule` and sends **text** on `DETECTION_SENSOR_APP` (port 10):
`"<name> detected"` when the pin triggers and `"<name> state: 0|1"` as a
heartbeat on a timer, with an ASCII BEL appended to the first when `send_bell`
is set. The sender refuses to transmit on the public default channel, so these
arrive only over a private one. Android files them as text, iOS as text with a
sensor badge plus a per-node log and chart, the T-Deck's screens as text.

Here they are filed in their conversation as text, marked (`sn:1` an event,
`sn:2` a heartbeat, in `messages.txt`), and drawn as a sensor's: the radar mark
and "Sensor" above the text, with an amber edge for an event and quietly for a
heartbeat. **An event** counts as unread and notifies like a message; with a
BEL it is a critical alert (§4.4). **A heartbeat** is stored and nothing more —
not unread, no notification, and not counted when the thread places its "New
messages" divider — or a sensor reporting every few minutes would keep its
conversation permanently unread and bury the event it guards.

The node list marks a sensor with the radar beside its name and, when the node
publishes no status (§4.5), says what it last detected and when. The node
detail has a Sensor card: the last event, how long ago, whether the latest
heartbeat says it is triggered now, and the events in the last 24 hours. All of
it is derived from the message store rather than kept twice, so it survives a
reboot with the history. The radar glyph is the one the icon fonts already
carry (U+F04E, Remote ID's), not a regenerated font.

Checked: the classifier and the store tokens against the firmware's own texts
(host); in the simulator, a heartbeat, an event and a BEL event through the
radio path — unread, notification, ring, the row and the detail card — and the
thread on both panels; V1 compile. The user has validated hardware functionality;
status is recorded in ROADMAP Phase 6.

### 4.7 Acknowledged pages (Aether private v1)

A long press on **Send** keeps **Send as alert** and adds **Page with
confirmation**. It is available in direct chats only. The confirmation sheet
shows the recipient, encryption and text, and explicitly says that the receiver
needs Aether. A page is limited to **159 UTF-8 bytes**. Sending another page to
the same peer within 30 seconds is refused by the service, including resends.

**Compatibility is deliberately explicit.** Upstream
[protobufs#1052](https://github.com/meshtastic/protobufs/pull/1052) reserves
`PAGING_APP = 38` only; its description says the `PagingPacket` / `Page` /
`PageAck` schema will accompany the firmware module for review. This feature
therefore uses **PRIVATE_APP (256)** with an Aether-specific envelope. It neither
sends nor interprets this private format on port 38, and does not fall back to
text or `ALERT_APP`. A stock device's radio ACK must never be presented as a
human confirmation. Moving to port 38 requires a verified upstream schema and
interoperability vectors.

The sender's chat card separately shows transport delivery and **Waiting for
human confirmation**. Only a matching, sealed human receipt from that peer
changes it to **Confirmed by recipient**. Five minutes changes the wording to
**No human confirmation yet**, without expiring the page; a late receipt still
settles it. A receiver reports a deliberate confirmation, not that its owner
is safe or intends to act.

**Receiver policy.** Favourites may interrupt through `os_ring`; other senders
leave a quiet notification and a pending card with the same explicit action.
Receiving a page never grants permission to interrupt subsequent pages. The
ring shows the sender, full message, **Silence** and **Confirm receipt**, with
wrapped prose and two panes sideways. The active page lasts at most 60 seconds;
further pages wait without replacing it. Priority is alarm, critical mesh alert,
page, timer. Sound follows the `os_ring` alarm policy (including Silent), and
vibration follows the master haptic policy.

**Silence is not confirmation.** Opening the shade or chat, marking messages
read, unlocking, timeout and duplicate reception never generate a human receipt.
On a locked screen, the ring hides the sender and body. Its primary action
returns to the lock screen; after unlocking the user must explicitly confirm
from the pending chat card. Opening or discarding the notification does not
resolve that card. Notifications carry a page-and-direction-specific reference.

**Reliable intent, bounded delivery.** The button records the user's confirmation
and receipt packet id in the history. The mesh worker saves it before queueing
the receipt; no UI callback writes the card or waits for radio airtime. A receipt
uses the direct-message retry path: up to three actual transmissions, each with
an airtime/contention-derived transport-ACK window and the regional airtime limit. Failure leaves **Confirmation
could not be delivered** and **Retry confirmation**. Retrying uses a new receipt
packet id; a repeated page may also retry the already confirmed intent. Duplicate
pages are not filed or rung twice. Queued receipt intents resume after reboot;
restoring a page never starts its old sound. Unresolved pages are protected from
history eviction and age pruning. If all 300 history slots are protected, a new
message is refused rather than erasing an unresolved page.

The message file carries an optional `pg:` metadata token after `sn:`, parsed
only in a file with the `# paging-v1` header, so text written without it can
never be read as a confirmed page. Literal text starting with `pg:` is guarded
with an explicit empty token, like `al:` and `sn:`.

**Private wire contract.** Both kinds are direct, PKC-sealed `Data` on port 256,
with `want_ack` in the radio header and no automatic `want_response` request:

| Offset | Bytes | Meaning |
|---|---|---|
| 0 | 4 | ASCII `AEPG` |
| 4 | 1 | Version, `1` |
| 5 | 1 | Kind: `1` page, `2` human confirmation |
| 6 | 2 | Reserved, both zero |
| 8 | 4 | Page id, little endian |
| 12 | 0–159 | UTF-8 text for a page; absent for a confirmation |

A page id is its original radio packet id; retries retain it. A confirmation
has its own radio packet id and references the original page in the envelope.
The sender and direction are part of the identity. Zero ids, unknown versions
or kinds, nonzero reserved bytes, malformed UTF-8, NUL/ASCII control characters other
than newline, empty pages and confirmations carrying text are refused. Broadcast
and channel-encrypted lookalikes are never accepted as pages or human receipts.

Validation: `test/host/test_mesh_paging.c` uses independently specified wire and
card bytes, malformed cases, direction/peer checks and protected-history limits.
`python3 test/host/run_mesh_paging.py --shots /tmp/aether-paging-shots` exercises
real pointer hold/taps, the send menu, privacy under lock, silence and
read negative controls, sealed packets in both directions, lost-receipt retries,
late confirmations and card reload. It captures both panels/orientations and the
receiver in all six languages. Hardware checks are tracked in ROADMAP, not here.

### 4.8 Mesh beacons

A node in beacon mode (firmware 2.8, `MeshBeaconModule`) broadcasts a
`MeshBeacon` on `MESH_BEACON_APP` (port 37): a welcome of up to 100 bytes and,
optionally, an **offer** — a channel (name and PSK), a region, a modem preset
and a frequency slot. It goes out zero-hop, at most once an hour, and possibly
on a preset other than the one it advertises, so only neighbours hear it and
only where they already listen. The firmware never applies an offer; the
clients ask. Android files it and notifies once when it is new and not already
joined; iOS feeds it to its mesh-discovery scan. The T-Deck's screens show
nothing. The client editor's rules are
[meshtastic/design#140](https://github.com/meshtastic/design/issues/140).

**One button, never two.** Every channel on a radio shares the primary's
region, modem and frequency (a slot hashed from the primary's name unless
pinned). So the offered channel can be *added* only when its mesh resolves to
exactly our radio; anywhere else, joining means *switching* the whole radio.
`mesh_beacon_plan()` (in `mesh_url.c`, beside the QR codec it reuses) resolves
the offer the way any node on that channel would — the advertised slot when
given and valid, else the region's pinned slot, else the hash of the offered
name — and compares the frequency, bandwidth, spreading factor and coding rate
with ours, so a community profile such as SFNarrow and a region's fixed slot
compare as what they are. The incoming planner uses the local modem for an
absent preset; interpreting that omission as the advertised region's default
is an interoperability gap. The answer is one of: text only, already joined,
**add**, **switch**, or
unsupported (a region or modem we cannot express). It is pure: whether this
radio can tune there is asked when joining. At EU_868's 250 kHz every 250 kHz
modem has one slot, so there the modem alone decides.

**The flow.** `svc_mesh` keeps the last eight beacons heard (sender, RSSI,
offer) and posts one notification per new beacon — not for its hourly repeats,
and not when it offers the channel we are already on. Opening it shows the
invitation sheet: who sent it and how loud, their message, the offer beside
ours (radio, frequency, region, security; amber where it differs), what
joining would do, and the one button. **Add channel** puts it in a free slot
through `mesh_url_join()` in add mode, radio untouched. **Switch to this
mesh…** asks again, then joins in replace mode with their region, modem and
slot — the channels become theirs, exactly as a "Channel and radio" QR — and
turns general location sharing off. Imported channels have no position
permission and require local consent. A full channel list or a frequency this radio
cannot use is refused and said. Beacons are not stored across a reboot, and an
ignored invitation is gone.

**Sending.** My node → Mesh invitations is visible only when the primary
channel and radio can be represented faithfully: a standard modem preset on
an exact regional frequency slot. Custom modems (including SFNarrow) and
off-grid frequency overrides have no invitation entry. Their radio settings
are preserved, and full configurations can be shared through the channel/radio
QR. Compatible profiles offer **Broadcast once** and a separate periodic
switch, off by default. The offered channel is selected
explicitly; the announcement is sent on the primary channel with the current
radio settings. Its preview names both the offered and transport channels.
A private channel requires confirmation that the invitation includes its
shared key. Acceptance is bound by SHA-256 to the selected slot, offered
name/key/AEAD mode, primary transport name/key/AEAD mode, region, frequency and
modem. Saving a changed configuration clears an invalid binding and turns the
schedule off. Neither changing a channel nor returning to a radio profile
silently authorizes a different invitation.

The message has a **60-byte UTF-8 budget**, matching the upstream nanopb
configuration; received invitations retain the separate 100-byte limit.
Periodic intervals are 1, 3, 6, 12, 24, 48 or 72 hours. Enabling a schedule
waits one interval before its first announcement. A manual broadcast leaves
the periodic switch as selected. All announcements share a one-hour minimum
between actual transmissions during a boot session; a manual transmission
also advances the periodic deadline. Reception remains enabled independently.

`mesh_beacon.c` serializes the official port-37 payload: message,
ChannelSettings (name, PSK and `use_aead`), region, optional preset and an
explicit frequency slot. A standard preset includes enum zero when LongFast
is offered. Custom modems cannot be offered: the wire reference at protobuf commit
`8d0ed0c135f91ad1d6f9c60bc341277d64946bce` defines an absent preset as the
region's default preset. MeshBeacon has no custom-modem or arbitrary-frequency
fields. Off-grid frequency overrides cannot be represented by a regional slot
and are refused by the outgoing codec. Aether does not retune temporarily
to advertise on other presets and does not split invitations into ordinary
chat messages for older receivers.

The service sends zero-hop broadcasts with no ACK or response request,
through the shared signing/AEAD, background-priority, CAD/LBT and regional
airtime machinery. Scheduled announcements also obey congestion deferral.
The UI distinguishes queued, transmitted and failed from actual PHY results;
transmitted does not imply a neighbour received it. Disabling or changing an
invitation withdraws pending snapshots before RF submission. A transmission
already on air can finish, and its airtime still counts. Invitations create
no outgoing chat record.

Checked: the codec against `MeshBeacon` bytes serialized by Google's protobuf
from the upstream `mesh_beacon.proto` (host), the plan against EU_868 LongFast,
MediumFast and SFNarrow's slot 4 (869.61875 MHz) and slot 3, joins into a free
and a full list; in the simulator, received zero-hop beacons through the radio path —
joined offers silent, one notification per beacon, the sheet from the
notification, add and the confirmed switch; V1 compile. Not yet from a stock
node in beacon mode. Outgoing host tests pin the complete protobuf bytes;
service tests cover actual frames, signing, opt-in, cooldown, schedule and
pending-disclosure cancellation. Both panels, orientations and six languages
are checked in the simulator. Outgoing interoperability with stock 2.8 nodes
remains a hardware check.

### 4.9 Passive mesh discovery

**My node → Find meshes** starts a manual, passive exploration of the configured
region. The catalogue contains all standard presets allowed by that region and
the fitted radio's frequency/bandwidth limits, compatible community profiles,
the exact current configuration and compatible saved channel sets. Public
presets use their default public primary and regional frequency slot; they do
not inherit a custom frequency override. Current and saved entries retain their
exact channels and frequency. An active community profile has one entry: its
current configuration takes precedence over the community template, including
an explicit frequency override and extra private channels. Saved alternate
configurations remain available. Entries with the same RF parameters but different
channel sets remain distinct. The current profile, public LongFast and public
MediumFast are selected initially when available. Listening time per entry is
1, 5, 10 or 15 minutes; the screen shows the total before starting.

A session pauses normal Meshtastic communication and remains active after
leaving the app. It holds the OS screen wake lock through exploration and
home-radio restoration, including outside the app. Completion, Stop and error
recovery release only this session's hold and restart the normal idle timeout.
Pending transmissions, retries or queries must finish before
it starts. The service reserves the LoRa chip against background borrowers;
foreground radio tools interrupt exploration. A PHY-level receive-only gate
prevents chat, ACK, query, periodic and direct-driver transmissions. Retuning is
serialized with RX callbacks. Received frames contribute only to the selected
entry's observations: no ordinary chat, node database, routing, mesh time,
position, geofence or notification state is populated from the exploration.

Results count distinct origins and decoded packets on known channels, collapse
relay copies by origin/packet ID, and show median RSSI/SNR. They rank by nodes,
then packets, SNR and RSSI. A quiet dwell means no decodable traffic was heard;
it does not establish that no mesh exists. Unknown private channel keys cannot
be discovered. Each entry holds up to 256 distinct nodes, a rolling 256-packet
duplicate window and the last 128 signal samples; a reached counting limit is
shown. The bounded catalogue holds 32 entries. Results remain in RAM for this
boot session and are replaced when preparing another exploration.

Completion, Stop, radio-off, a settings change or a foreground borrower restore
the original physical radio before normal traffic resumes. A failed restore
keeps transmission gated and retries every two seconds. Exploring never writes
temporary radio settings to `mesh.cfg`; a newer settings change is applied by
the normal supervisor after restoration.

A heard result offers a separate **Change mesh** confirmation. It applies only
the chosen radio/channel set to the latest local identity, stores the outgoing
profile and retains saved private channels in free secondary slots. On the
same RF profile, an outgoing private primary is also preserved as a secondary.
Insufficient capacity refuses the switch. Position, telemetry and mesh
invitations are disabled; channel position permission starts disabled for the
selected set. A changed current RF profile or channel identity/key invalidates
the session's apply action.

Independent catalogue, wire, duplicate, ranking and configuration vectors run
in the mesh host suites. `test/host/run_mesh_discovery.py` checks the production
service's passive gate, storage isolation, completion/interruption, restore
failure/retry and selected-channel persistence. Its six-language UI flow checks
both panels and orientations, including wrapping, button centring and metric
separation. Multi-preset reception from stock nodes remains a hardware check in
[ROADMAP](../ROADMAP.md#meshtastic-28-coverage-and-remaining-gaps).

### More features

- **PKC direct messages.** X25519 + AES-CCM;
  sending waits for the recipient's public key.
- **Waypoints and geofences.** `WAYPOINT_APP`, port 8, follows `mesh.proto`
  and `WaypointStore` / `GeofenceModule` in firmware `v2.8.2.d5f1619`.
  - **Wire.** `id`=1, optional sfixed32 latitude/longitude=2/3, expiry=4,
    lock owner=5, name=6 (30 UTF-8 bytes), description=7 (100 bytes), Unicode
    icon=8, radius in metres=9, bounding box=10, notification flags=11–13.
    A box contains sfixed32 west/south/east/north fields 1–4. A circle and a
    box form a union. A box-only import has no wire centre: its displayed
    midpoint does not become a coordinate when shared. Inverted or unsupported
    boxes remain inspectable and cannot be armed. Boxes do not wrap across
    the antimeridian. Circles use spherical distance, including across ±180°.
  - **Local storage.** 64 definitions in PSRAM, newest change first, under
    `/sdcard/Meshtastic/waypoints.txt`. `W` records contain point/content/TX
    fields; `G` records contain geometry, local preferences, destination scope,
    radio-profile provenance and the channel name at reception/publication.
    Files containing only `W` records load as points with alerts off and an
    unknown profile. Preferences never silently adopt the current profile.
    Own pins and armed zones are protected from eviction by incoming waypoints.
    Writes close a temporary file before committing it; a `.bak` record
    remains recoverable through FAT's two renames. A failed local save rolls
    memory back, including queued transmit states. Local saves and preference
    writes run on the geofence worker, with completion/error shown in the UI.
  - **Ownership and expiry.** Incoming locks must name their sender and pass
    the stored owner's lock. A private local definition cannot be overwritten
    by a received packet. Deletion retains a tombstone until expiry, or 30 days
    for a non-expiring pin. Expiry 0 and `INT32_MAX` mean never; a retraction
    shares the same ID with expiry 1. Without a valid clock an expiry is not
    inferred. Expiry, deletion, reboot and changing geometry produce no crossing.
  - **Creation and sharing.** The editor offers point, circle and rectangle;
    imported combined shapes remain combined until explicitly changed. New
    circles start at 250 m; the radius field accepts 1–100000 m. A rectangle's
    two corners are adjusted in Maps. **Save here** is the default and sends
    nothing. A new shared definition can target one channel or an existing
    direct chat with a known public key. Editing retains that destination and
    ID. **Share zone** explicitly sends a copy on a selected channel or into an
    existing sealed direct chat, without changing the local definition's scope.
    Opening, arming or crossing a zone never sends a packet.
  - **Packet budget.** Sharing preflights the actual Data envelope, signature
    policy and channel/PKI cipher overhead. An oversized definition is refused
    before queueing; fields and required waypoint signatures are never dropped
    to make it fit. There is no fragmentation. A broadcast uses no ACK; its
    queued/sent/repeated state describes radio progress. A direct share uses
    PKI encryption, delivery ACKs and the direct message's retry machinery.
  - **Receiver-local alerts.** Every zone starts off. Entry, exit, favourites
    and the target (my node, other nodes, both) are independent saved choices.
    Both targets and entry/exit are initially selected; other-node filtering
    initially selects favourites. Receiving a new zone ignores all incoming
    notification flags. An update preserves local preferences. Sharing clears
    flags 11–13, matching upstream `WaypointStore`; a remote author cannot arm
    this device. The shared definition's lock does not restrict local preferences.
  - **Background evaluation.** A dedicated worker runs independently of both
    apps and blocking LoRa airtime. At most 4096 zone/source pairs live in
    PSRAM; exhausted tracking is visibly partial. The first definite position
    establishes a baseline. Changes to a zone's geometry/preferences reset
    only its own baselines; text edits do not reset them. Duplicate/older
    source timestamps are ignored. Remote positions expire after ten minutes
    based on monotonic receipt age, independently of other packets from that
    node. A valid but already old/far-future source timestamp is refused.
    Radio suspension clears remote baselines; recovery starts with a baseline.
  - **Uncertainty.** A declared precision cell must clear the border completely
    before confirming a crossing. An unspecified precision is shown as such.
    The spatial hysteresis is 10 m, bounded to 10% of a circle's radius for
    small circles. This is Aether's anti-jitter policy, not an upstream constant.
    A missing position or uncertain border is never interpreted as an exit.
  - **Own node.** Any active own-node zone takes one independent GNSS hold,
    shared across zones, only while global GPS is enabled. **Enable GPS** is an
    explicit action offered beside the paused status. Disabling global GPS is
    respected immediately; enabling alerts never changes that preference or
    position-broadcast settings. Own fixes must be valid and at most five
    seconds old. GPS loss/recovery clears the own-node baseline. HDOP is not
    treated as a distance accuracy. Background GPS uses battery; the shared
    service retains its two-minute warm-start linger after release. Remote
    monitoring continues while own GPS is paused, and own monitoring continues
    while the mesh radio is off. Other nodes must match the zone's radio profile.
  - **Maps and Pins.** Areas have translucent fills and selectable borders
    below their pins. Their drawing is clipped independently of centre-point
    visibility. Opening a zone fits its complete geometry. The draft picker
    previews a moving centre/corner and preserves the draft on confirmation,
    Cancel, Back and rotation; it has a bottom panel in portrait and a side
    panel in landscape. Geometry uses LVGL vector primitives over the existing
    map compositor. Pins filters all/points/zones; zone details expose alert
    preferences, source scope and geometry. Tracked positions show inside,
    outside, uncertain/stale status and source coordinates in pages of 32,
    with a map action. Counts cover the complete tracked set.
  - **Events.** Crossings use ordinary local notifications and the shell's
    sound/silence policy, grouped per zone. The reference opens the recorded
    crossing with its source, time, coordinate and map action. The most recent
    50 events are stored at `/sdcard/Meshtastic/geofence-events.txt`; baselines
    are deliberately not persisted. The zone's recent-crossing list refreshes
    while open. No critical alarm, radio alert or acknowledgement is generated
    by a crossing.
  - **Verification.** `test_mesh_geofence.c` uses literal protobuf bytes and
    independent spherical-distance cases, including the dateline, coarse
    precision, stale/duplicate data, separate targets, unrelated edits and the
    pair limit. `test/host/run_mesh_geofence.py` exercises production receive,
    notifications, background GNSS and share preflight, plus native controls
    and screenshots in six languages, both orientations and both panels.
    Physical GPS boundary walks, battery impact, crowded-mesh soak and stock
    2.8 geofence exchange remain hardware checks. Point waypoints and PKI
    shares have separate stock-node and mobile-client validation in ROADMAP.
- **Replies and emoji reactions.** Text replies
  carry `reply_id`; tapbacks carry the emoji flag and the referenced packet ID.
  The chat shows a compact quote above replies and reaction counts on the
  original message. Both survive a restart, and an unavailable original is
  identified by packet ID. Long-press a message to reply or react.
- **Traceroute.** The node view starts a
  port-70 RouteDiscovery on the primary channel. It tracks queueing, the radio
  send, response, routing errors and a 30-second timeout, and shows named outward and
  return hops with quarter-dB SNR when reported. This CLIENT_MUTE device also
  answers traces addressed to it without relaying other packets. Incoming
  replies on any configured channel are matched by target and request ID, and
  the service logs unmatched replies.
- **Favourites** (§4.1).
- **Distance and bearing to a node** (node detail, and for waypoints), from our own fix; nothing is shown without one.

### Ports, and what CLIENT_MUTE does with them

The port numbers are checked against the upstream
[`portnums.proto`](https://github.com/meshtastic/protobufs/blob/master/meshtastic/portnums.proto).
`CLIENT_MUTE` means this handheld never relays another node's packet. It still
receives channel traffic and answers requests addressed to itself.

| Port | Behaviour |
|---|---|
| `TEXT_MESSAGE_APP` (1) | Receive and send channel text, PKC direct messages, quoted replies and emoji reactions; route acknowledgements update status |
| `POSITION_APP` (3) | Receive and store node positions; send our own position only when enabled, GNSS has a recent fix, and the configured movement/interval policy permits it |
| `NODEINFO_APP` (4) | Receive and store names, key and advertised role (including proto3's omitted default `CLIENT`); directed identity requests send our full User with `want_response`, including the fixed CLIENT_MUTE role, and responses carry the request ID. Unknown text senders trigger rate-limited identity requests; opening a node missing a name or role that was heard in the last five minutes can ask once per minute. A peer can suppress its reply when its own airtime limits apply |
| `ROUTING_APP` (5) | Receive ACK/NAK and answer directed `want_ack`; no relay |
| `TELEMETRY_APP` (67) | Receive Device, Environment, Air quality, Power channels 1–8, Health, Soil/water, Host, LocalStats and TrafficManagementStats reports; node details show present fields and receipt age (§4.3b). Directed requests/answers respect the sharing master and individual selections. Only configured device readings and pack current originate here (§4.3a). Basic environment limits are −90…70 °C, 0…100 %, 300…1100 hPa; invalid fields are dropped individually |
| `TRACEROUTE_APP` (70) | Send route requests, decode matching replies, answer requests addressed to us; no relay |
| `WAYPOINT_APP` (8) | Received, stored, shown and sent (see *More features*) |
| `NODE_STATUS_APP` (36) | Received into the node list (§4.5); ours sent on the primary channel on a change, two minutes after the radio comes up and every 12 h, and an empty one when cleared |
| `MESH_BEACON_APP` (37) | Received (§4.8): an invitation from a nearby mesh, kept and announced once; joined only on a press, by adding the channel or switching the radio, whichever its radio makes possible. Explicit one-time or periodic emission under My node, zero-hop on the primary transport channel, with a selected offered channel and disclosure consent |
| `DETECTION_SENSOR_APP` (10) | Received (§4.6): filed in its conversation as a sensor's message; an event notifies, and rings as an alert with a BEL; a heartbeat is stored, never unread. Never sent |
| `ALERT_APP` (11) | A critical alert (§4.4): received on port 11 or as text carrying an ASCII BEL, filed marked, and rung full screen; sent on port 11 with a BEL appended |
| `TEXT_MESSAGE_COMPRESSED_APP` (7) | Ignored, by decision (see *Out, and why*) |
| Other registered or private ports | Header can identify the sender, but the payload is ignored; no generic application handler |

The node list may therefore show an ID when a packet is only a visible mesh
header, its channel cannot be decrypted, or no `User` packet has reached us.
This is not evidence that every such sender has a broken NodeInfo codec. The
automatic request is limited to decoded text senders and nameless nodes heard
in the last five minutes to avoid a request storm.
Telemetry, the identity exchange and traceroute were checked against a stock
peer (next section), QR links too (*QR links on V1*,
below). Traceroute to a peer without cached NodeInfo was not.

### Field check against a stock T-Deck

A V1 running Aether and a T-Deck Plus on stock 2.7.26.54e0d8d, both on the
Mac's USB, on SFNarrow, a metre apart. The T-Deck was driven through the
Meshtastic Python library; Aether through a serial harness calling the same
`svc_mesh` API the app calls. Every line was seen decoded on the far side, not
inferred from our own log.

| Checked | Result |
|---|---|
| Channel text, both ways | ✓ |
| PKC direct message, both ways, with ack | ✓ we ack theirs sealed; a stock retry of a DM we already acked is acked again |
| NodeInfo announce, and our answer to their request | ✓ CLIENT_MUTE role and key; the answer carries their `request_id` |
| Their NodeInfo | ✓ names, model, key |
| Telemetry, both ways | ✓ battery (101 on USB), voltage, Channel Util, Air Util TX |
| Their position | ✓ stored as sent, already truncated by *their* channel's `position_precision` |
| Quoted reply and reaction, both ways | ✓ `reply_id`, `emoji = 1` |
| Alert (port 11) from them | ✓ received; full-screen ring and sending validation are recorded in ROADMAP Phase 6 (§4.4) |
| Traceroute, both ways | ✓ the reply comes back, SNR towards and back reported |
| Waypoints, both ways, on a channel and sealed to one node | ✓ icon, expiry, description; the sealed one acked |
| DM retries with the T-Deck unable to transmit | ✓ SENDING through three attempts, then UNACKED; acked on a retry once it transmits again |
| Asking a node we do not know for its NodeInfo | ✓ on our side — asked once, with our full User, acked by the T-Deck; it did not answer, for the stock reasons below |

**Three rules the check pins down**, each with a test:

1. **A relay repeating our DM is not its delivery.** The echo rule is for
   broadcasts; a DM waits for its recipient's ack.
2. **Our NodeInfo request carries our own User.** Stock firmware files the User
   a NodeInfo carries under the sender, so an empty request would show us on the
   peer with no name, role or key. Android puts its own User in a request; so do
   we.
3. **The node list stores both names.** A short name survives a reboot, and a
   nameless node stays nameless rather than coming back as `!<num>` — which
   would read as introduced, so it would never be asked again.

**Stock NodeInfo replies are rationed** — read from the T-Deck's own log
(`security.debug_log_api_enabled`), not inferred:

- A node answers **a given requester at most once per 12 hours**, and the
  clock starts when a request is *heard*: `NodeInfoModule` is promiscuous, so a
  request we send to **some other node** starts it too. On a live mesh, where
  we ask unknown text senders, a stock neighbour may not answer us for half a
  day.
- It sends **no NodeInfo within ~10 minutes of its last**, scaled by
  congestion: `1 + (online − 40) × 2^SF / (BW_kHz × 100)`. On SFNarrow (SF7,
  62.5 kHz) with ~90 nodes online that measured **1251–1398 s**, growing with
  the mesh. A request inside that window goes unanswered *and* starts the
  12-hour clock, so a node that has just booted cannot usefully be asked for
  ~20 minutes.
- `lora.tx_enabled = false` silences a stock node without a reboot, which is
  how the retry test was run.

### QR links on V1

- **Join.** A full link with four channels (SFNarrow, Iberia, Test, Madrid),
  photographed and opened from the Gallery, showed all four in the preview and
  replaced the configuration; text on Iberia then went both ways. The preview's
  channel list drags in landscape (`--test-mesh-ui` drags an eight-channel
  preview).
- **Share.** The iOS app read our "Channel and radio" QR as those four channels
  plus region EU868, preset off, 62.5 kHz, CR 4/5, SF7 and an override of
  869.618 MHz, which is SFNarrow. It was read, not saved: the phone had no radio
  paired. The app labels every channel *Unencrypted* because it calls any key
  shorter than 3 bytes that (`SaveChannelQRCode.swift`,
  `psk.count < 3 ? "Unencrypted" : "Encrypted"`); the link does carry the
  one-byte default key. Functional hardware validation is recorded in ROADMAP Phase 6.

### Position broadcast, Aether to Aether

A second Aether (`!a0e1c2ce`, same firmware) outdoors with a fix; the V1
indoors on SFNarrow, logging the position decoder. Three broadcasts arrived directly, 0 hops,
−51 to −61 dBm: two at 11 bits and one at 16 (the precision was changed
between them on purpose), each truncated to the middle of its square, no
altitude, as §6 says. The node list offers *View on map* for it.

**`precision_bits` is field 23 of `Position`; field 11 is `PDOP`**
(`meshtastic/protobufs`, `mesh.proto`). Stock nodes send PDOP values such as
75–203, which a decoder confusing the two would read as impossible precisions.
The host vector carries PDOP 11 *and* precision 32, so a codec that confuses
them fails — a vector encoded by the codec under test would agree with it.
The user has also checked that a stock receiver shows our position correctly.
The 11- and 16-bit truncation checks above use Aether receivers.

**Caution for the next field check.** A NodeInfo injected through a client
*as the local node*, without `macaddr`, overwrote that node's own entry; on the
next boot the firmware found its number "in use by another MAC" and picked a
random one (`!f6973ca4` became `!0f18702b`). Never send a hand-built User as
the local node.

### Out, and why

- **MQTT**, entirely — decided.
- **Remote administration** (configuring another node over the air). It is a
  whole permission model and a second config surface. The community document's
  section 2 describes it; not built.
- **Store & forward** — neither client nor server is implemented. Client
  recovery needs a compatible reachable server; server operation needs a node
  that stays powered and listening.
- **Range test** — floods the channel by design.
- **Neighbour info**, **audio/codec2**. (Detection-sensor messages are
  received, §4.6; there is no sensor pin to send from.)
- **Canned messages** and **ignored nodes** — decided: not wanted.
- **Compressed text** (port 7, Unishox2) — decided: not wanted.
  Stock firmware neither sends nor decompresses it (both paths are commented
  out in upstream `Router.cpp`), so a mesh of stock nodes never carries it.

---

## 5.1 CLIENT_MUTE on this handheld

This handheld is always **CLIENT_MUTE**: it sends and receives its own traffic
and never relays packets for other nodes. The role has no setting or saved
field. The receive deduplicator remains necessary because neighbours can send
several copies of the same packet.

### Confirmed next-hop routing

Our own directed packets can carry a learned next-hop hint while the role
remains CLIENT_MUTE. A 64-destination RAM cache uses 32 recent directed sends
and 128 directly heard neighbors. A successful decoded ACK or recognized data
reply must match a transmitted request and its intended destination. A relayed
response confirms a route only when the same relay carried an exact-ciphertext
echo of our original packet. A direct response can confirm the destination
itself. Echoes alone never establish delivery or a route.

Hints use the relay's low byte on the wire, but the resolver retains full node
IDs. Unknown, ambiguous, self and zero relay bytes do not become preferences.
Only policy-accepted direct radio observations enter the neighbor resolver;
MQTT and undecodable traffic cannot seed it. Exhausting its neighbor capacity
makes hint selection fall back safely. Route hints expire after 30 minutes,
neighbor observations after two hours and request evidence after 15 minutes.
Reconfiguration and reboot restore unexpired hints only as candidates from the
matching checkpoint context. Candidates require a fresh local fix within 500 m
of their saved anchor and an unambiguous relay heard directly in this session
within 120 seconds. Each gets one provisional selection; without a fresh
successful exchange, the next selection floods. The consumed-probe flag is
checkpointed. Saving or restarting never extends the original 30-minute expiry.
Missing GPS, an expired route, a changed context or detected movement falls back
to flooding while ordinary live route learning remains available.

The first send and ordinary retry use a fresh, unambiguous hint when available.
The last of three DM transmissions clears it and falls back to managed flooding.
Only byte 14 changes: packet ID, nonce, signature and encrypted payload are
retained. The recipient's response is still required for delivery; no packet
for another node is forwarded. Query timeouts also discard the target's hint.

## 5.2 Emoji, because the mesh already speaks in them

Spanish Meshtastic traffic is full of emoji, and a missing one is *silent*:
`--audit-fonts` checks the strings we ship, not the text somebody else sends us.

**Colour.** LVGL fonts are alpha bitmaps: `lv_font_conv --bpp 4` stores four bits of *alpha* per
pixel and the colour comes from the label at draw time, so a font has nowhere to
put a second colour. But LVGL ships `lv_imgfont`, which maps a codepoint to an
image and hands back an `lv_font_t*` that drops into the same `.fallback` chain.
It is a Kconfig option, not a port.

Monochrome is not enough. At 16 px the boxed-letter glyphs read fine — 🆗 and 🆘
are legible — but 😀 😂 🙂 😉 😅 collapse into five near-identical circles, ❤ comes out as a
hatched outline, and the skin-tone modifiers render as cross-hatched squares.
A picker of five indistinguishable faces is not a picker.

Two facts made the colour path safe, both read out of LVGL rather than assumed:

- `lv_draw_sw_letter.c` passes the label's text colour as `img_dsc.recolor`, but
  `lv_draw_image_dsc_init()` memzeroes the descriptor and nothing sets
  `recolor_opa`, so it stays `LV_OPA_TRANSP` and the image keeps its colours.
  **If a future LVGL starts setting `recolor_opa`, every emoji becomes a
  silhouette.** That is the line to watch on an upgrade.
- `lv_imgfont`'s callback returning NULL lets the fallback walk continue, so a
  codepoint we do not carry still reaches LVGL's placeholder box.

**Noto Color Emoji** (SIL OFL 1.1) is the source, in its **CBDT bitmap** form —
not the COLRv1 build from `google/fonts`, which Pillow's FreeType rasterises to
an empty bitmap. CBDT carries a single 109 px strike and FreeType refuses every
other size, so `tools/gen-emoji.py` renders at 109 and resamples down.

**It slots into the font chain**, which is what makes it small:

- `aether_font_16` carries the LVGL symbols itself and has no other fallback, so
  `aether_font_16.fallback = emoji_font_text()` is one line in `os_ui.c` and one
  in `os_ui_sim.c`, and every label in the OS draws emoji without a single call
  site knowing.
- The keyboard replaces the maps for `SPECIAL` and `USER_1`, which leaves
  **`USER_2` free** for the picker. No new widget.

**Cost:** 135 glyphs on three picker pages (§9.2 has the measured size). Two
sizes because LVGL images are fixed
bitmaps: 18 px sits on a line of the 21 px UI font, 28 px is the picker, where an
18 px glyph on an 84 px key looks like a mistake.

**The first page (45, `GROUPS` in `tools/gen-emoji.py`)**, chosen for what a
mesh conversation needs rather than for what is popular on a phone:

| Group | |
|---|---|
| Answers | 👍 👎 ✅ ❌ ❓ ❗ 🆗 🙏 |
| Trouble | ⚠️ 🆘 🔥 🚑 |
| Faces | 😀 😂 🙂 😉 😅 😎 🤔 😢 ❤️ 🎉 |
| Where | 📍 🗺️ 🧭 🚶 🚗 🏍️ 🚲 🏔️ 🌲 |
| Weather and time | ☀️ 🌧️ ⛈️ ❄️ 🌙 ⏰ |
| Kit | 🔋 📡 🔦 🎒 ☕ 🍺 |

**Two details.**

*Variation selectors.* Several of these are a base character plus U+FE0F —
❤️ is U+2764 U+FE0F, ⚠️ is U+26A0 U+FE0F. LVGL's `lv_text_is_marker()` skips
U+200B–200F (so the **ZWJ** in 👨‍👩‍👧 is already dropped for us) and U+FEFF, but
**not** U+FE0F, so a heart would draw as a heart followed by a box. Rather than
filter strings on every path, U+FE0F is carried as a **1×1 transparent image**:
it resolves, occupies nothing, and no call site has to know. The skin-tone
modifiers U+1F3FB–1F3FF get the same treatment, so 👍🏽 degrades to 👍 — which is
what Unicode says a modifier means when it cannot be applied, and Android users
send it constantly.

*What we do not have.* A small set means incoming messages will carry emoji we
have never seen, and LVGL's answer is a box. That is the honest signal and it is
kept. A ZWJ sequence we do not carry reads as one box per person rather than as
one box per codepoint, because LVGL drops the joiners itself. If that turns out
to read as corruption in real traffic, collapsing a run of boxes into a single
placeholder is a message-path job, not a font one.

Meshtastic carries an **emoji flag** and `reply_id` on Data. The app uses both
for reactions and quoted replies, checked both ways with a stock T-Deck.

## 6. Position privacy is a decision, not a checkbox

Broadcasting our own position puts a person's location on an unencrypted-by-
default channel that anyone within range can hear. Meshtastic offers a precision
control; we surface it as a *choice with a stated consequence*, defaulting to
**off**, and never turn it on as a side effect of anything else.

**Meshtastic › My node › Location** has a general sharing switch, a channel
permission list and a shared interval/movement detail. General sharing and all
new channel permissions default to **off**. Each channel detail has its own
permission switch and precision selector (11, 12, 13, 14, 15, 16, 19 or 32 bits,
labelled as approximate area size or "Exact"). Enabling a channel starts at the
coarsest precision. Disabling the general switch preserves channel choices but
stops periodic positions and query replies. Importing or replacing a channel
never grants position permission; a changed primary channel in a community
profile needs its own consent. Saved profile channels retain their local choices.
A device-wide configuration authorizes only its primary channel during migration.

The interval is shared: 15 min, 30 min, 1 h, 2 h or 4 h (default 2 h). Movement
uses a shared distance of 50 m–1 km (default 100 m) with a fixed 1800-second floor.
Following Meshtastic 2.8, the first enabled channel with a nonzero permission is
the periodic broadcast channel; multiple permissions do not multiply broadcasts.
The overview names that channel. The supervisor holds GNSS only while general
sharing and at least one channel permission are on, and sends only from a recent
fix. A failed radio send backs off for 30 seconds.

Channel-addressed queries use that channel's own permission and precision,
including when the response is sealed with PKI. A PKI query has no channel
context and uses only the primary channel's permission; it cannot borrow a
private secondary channel's consent. Revoking consent cancels unsent prepared
responses and periodic positions. Frames already on air can finish.

Known/public key aliases, their expanded default-key family and unencrypted
channels are capped at **15 bits** (about 1.5 km), including with channel AEAD.
Each selector offers the effective range for its channel. A private 16- or
32-byte key permits finer precision. The radio enforces the same cap before
encoding coordinates, independently of the UI and saved preference. Altitude
and timestamps are omitted from outgoing positions.

**The rule is the firmware's** (`truncateCoordinate()` in
`src/mesh/PositionPrecision.cpp`, v2.7.26.54e0d8d):

```
truncated = coord & (UINT32_MAX << (32 - precision));
truncated += (1UL << (31 - precision));
```

The second line is the one that would be left out, and leaving it out is a leak
rather than a rounding detail: masking alone snaps every position to the **low
corner** of its square, so a listener who knows the precision knows you are
north-east of the reported point and never south-west of it. Adding half a
bucket reports the middle, and the error says nothing extra. There is a negative
control for exactly that.

Two consequences:

- **Fail closed.** Upstream's `getPositionPrecisionForChannel()` fails closed
  when there are no module settings, because defaulting a primary channel to 32
  leaks an exact position on a sharing-disabled channel. Anything of ours that
  cannot determine a precision returns 0 — no position — never 32. Turning the
  switch on lands on the **coarsest** offered option, never on exact.
- **The screen says metres, not bits.** "13 bits" tells nobody anything; "~6 km"
  tells them what they are agreeing to. The labels are computed from the same
  bucket arithmetic the truncation uses, so they cannot drift from it. The unit
  is centimetres: metres would floor sub-metre squares to 0, which already
  means both "nothing sent" and "exact".

Position permission is stored as `chN.pos_bits` in internal configuration:
zero denies sharing on that channel. The device-wide `pos` switch is an
independent stop control, and interval/movement preferences are common. Channel
imports discard position permission from their input. The coordinate and
precision fields on air remain standard Meshtastic `POSITION_APP` fields.

The same argument applies to the channel QR: it carries the key, so whoever
photographs it is in. The sharing screen says that on the screen, not in a
manual.

**And the link has two modes, which is a bigger distinction than it looks.**
Read out of Meshtastic-Apple's `MeshtasticChannelURL.swift` and its tests:

- `#<payload>` **replaces** the receiver's channel list *and their radio
  configuration*. It is how somebody hands over a whole setup.
- `#<payload>?add=true` **adds** channels and carries **no LoRa config at all**,
  so joining a friend's group cannot silently move your radio onto their preset.

Only the sender knows which they meant, so the sharing screen has to offer the
choice and the join screen has to say which arrived. The `?add=` may sit inside
the fragment or as an ordinary query — the official parser takes either, so we
take either.

**Sharing is opt-in.** Position starts disabled and cannot be enabled by an
invitation or radio-profile change. This follows Meshtastic 2.8's opt-in policy;
Aether applies independent channel permissions and broadcasts on the first permitted channel.

---

## 6.1 Mesh time as a fallback

The source order is **GNSS/Internet > valid RTC (board or retained internal) >
mesh > no time**. `os_time` serializes source checks and clock writes, so a
concurrent authoritative sync wins over fallback time. A valid local RTC blocks
mesh updates, and GNSS/Internet can correct either RTC or mesh time.

A decoded, policy-accepted `POSITION_APP` on the primary channel can supply UTC
only when the local clock has no source. The sender must report an internal or
external acquisition source; manual, missing and unknown sources do not qualify.
MQTT, duplicates, our own echoes, secondary channels and implausible dates are
excluded. Coordinate fields are not required for receiving time, and accepting
it never enables local position sharing, telemetry or GPS. The RX task queues a
candidate; the supervisor applies it within five seconds or drops it.

Fallback is adopted once until a better source appears. It is never written to
an independent board RTC. Its weak provenance is stored separately in NVS, so a
warm retained internal clock does not turn mesh time into authoritative RTC time.
A successful local sync clears that provenance. `os_time_is_set()` means a usable
clock exists; `os_time_is_trusted()` requires RTC or authoritative sync. Routing
and hop-history checkpoints use only the latter and cannot be validated by mesh
time alone. The configured timezone is unchanged. The simulator uses an isolated
clock offset and never calls `settimeofday()` on its host.

Independent channel-policy vectors and production-service tests cover private
periodic sends, channel-specific/PKI query permissions, public precision caps,
prepared-response withdrawal and time-source priority. Separate process restarts
check weak-clock provenance. Both panels/orientations and all six languages run
through `test/host/run_mesh_position.py`; physical stock-peer interoperability
remains tracked separately in ROADMAP.


## 7. Storage

**Configuration** is `/store/mesh.cfg`, text, one `key = value` per line,
PSKs in base64 exactly as every Meshtastic app shows them — not a protobuf blob,
because this file is the one thing a person may need to read or repair by hand
when a radio will not talk to the mesh, and `AQ==` beside a channel name is a
diagnosis where `0x01` in a hex dump is a puzzle. Parsing and formatting are
pure string functions with no dependency on `os_store`, which is what makes them
host-testable.

Three behaviours worth stating because they are decisions, not details:

- **A bad line is counted and skipped, never fatal.** Refusing a whole
  configuration over one unreadable line strands a device with no way back. The
  count is returned so a caller can say the load was not clean rather than
  pretend it was.
- **`mesh_config_format()` never truncates.** A half-written config would load
  as a perfectly valid one with channels missing, which is worse than no file.
- **General position off stops every channel.** Per-channel precision zero
  independently denies sharing. Stored channel choices survive the general
  stop switch, and importing channels never supplies consent.

One coupling: **changing the preset changes the default channel's hash**,
because an empty channel name resolves to the preset's name.
`mesh_config_reprepare()` exists to make forgetting that hard, and a round-trip
test covers it. It is also why each radio profile keeps its own channel set
(§3, *Switching profiles*): `/store/mesh_profiles.cfg` holds the sets of the
profiles not in use, one `[profile]` section each, in the same `key = value`
form with only the radio and channel keys -- never the identity or its private
key.

The node number is **CRC-32/ISO-HDLC of the persistent X25519 public key**,
matching Meshtastic 2.8. The ID and private key are saved together before they
can be advertised. A configured private key is retained; adopting its derived
ID preserves chosen names, channel configuration and conversations. Sent
messages remain locally owned through their `from = 0` marker. The saved
`previous_node` repairs locks on locally owned waypoints when the card is
available; it does not claim ownership of another node's pins. Peers identify
the device by its public-key ID and may retain a separate entry for another ID.


- **Configuration → internal flash** (`/store`), beside contacts and the
  calendar. Survives a missing card and a reflash.
- **Data → microSD**: `/sdcard/Meshtastic/nodes.txt` (up to 2048 nodes, positions,
  public keys and independent direct-chat markers included), `/sdcard/Meshtastic/status.txt` (their statuses,
  §4.5) and `/sdcard/Meshtastic/messages.txt` (up to 300
  messages). `svc_mesh` writes them at most once a minute, from its own task,
  when something changed. The app sets `.needs_sd = true` and explains itself
  when there is no card.

**Configuration changes reach the radio.** Name, position, preset, hop limit
and channel changes all save and then call `svc_mesh_reconfigure()`, which
retunes on the service's next tick (it caches the preset, channels and hop limit
when the radio comes up). Position sharing is under My node → Location; radio
region and profile are in Settings.

The NodeDB is rewritten often. It must be written **to a temporary file and
renamed**, not updated in place, or one power cut takes the whole node list —
the same rule `os_store_write` follows for the internal partition. The list is
text for the same reason the config is: a node list
that will not load is exactly the thing somebody wants to look at, and a
half-written line costs one node where a truncated struct array costs the file.
The name goes **last on the line** because real Spanish node names contain
spaces and emoji.

The service restores both files, marks direct correspondents, then
**prunes** unprotected old nodes and expired messages. Pruning is skipped when
the wall clock is not plausible yet. Lines
from the file go through the same `mesh_nodedb_heard()` as packets do: **a file
is a packet somebody could have edited**, so node 0, the broadcast address and a
99-hop entry are rejected or clamped identically.

**Messages are one file for every conversation**, not one per thread. LoRa
traffic is rare — a busy Spanish channel is a few messages an hour — so a single
file with a conversation key per line stays small, loads in one read, and makes
"delete this conversation" a rewrite rather than a directory walk. Same
write-and-rename, same month-long prune, same "a file is a packet somebody could
have edited".

Three details that are not obvious:

- **A conversation carries its radio profile.** The conversation token is
  `c<slot>` or `d<node>`, followed by `@<profile>` in hex: channel slot 0 on
  `LongFast` and slot 0 on `MediumFast` are different conversations, and a
  direct message records the profile it went over. A line without the suffix
  belongs to the profile that loads it. `nodes.txt` records the profile each
  node was last heard on as `@P<profile>` after the chat marker.
- **Text is escaped.** A message can contain a newline: the keyboard has a
  newline key. A raw one would split a message into two lines, the second of
  which would fail to parse and vanish. Backslash too, or unescaping would eat
  it. There is a test carrying both plus an emoji.
- **A message left SENDING does not reload as SENDING.** Nothing is retrying it
  — the device was switched off — so it comes back UNACKED. Reloading it as
  in-flight would show a spinner that can never finish, which is the opposite of
  what the gate asks for.

**The message model has three outgoing states:** SENDING, DELIVERED after an
acknowledgement, and UNACKED after an explicit routing error, local packet-build
failure, or three unanswered transmissions. The service retries with the same
packet ID and exact serialized payload after each airtime/contention-derived ACK
window, and waits a final response window after the third actual transmission
before ending in UNACKED. Waiting for CAD is not an attempt. A late or duplicate ACK does not
resurrect a message already given up on.

### exFAT: not supported

**ESP-IDF 5.5 cannot mount exFAT.** `FF_FS_EXFAT` is hard-set to `0` in the
FatFs the IDF vendors (`components/fatfs/src/ffconf.h`), and there is **no
Kconfig option** to turn it on — `grep EXFAT components/fatfs/Kconfig` returns
nothing. Long filenames, its prerequisite, are on.

The consequence is concrete: **cards over 32 GB ship formatted exFAT**, because
that is what the SD Association specifies for SDXC and what Windows and macOS
produce by default. A new 64 GB card does not mount, and that is
indistinguishable from no card at all.

**FAT32 only.** Vendoring FatFs with `FF_FS_EXFAT 1` (and `FF_LBA64`) would mean
owning a filesystem driver to support a format Espressif have chosen not to
ship. **Not built, and worth doing:** when mounting fails, read sector 0 and
look for the `EXFAT ` signature at offset 3, so the message is "this card is
exFAT, format it as FAT32" instead of "no card".

---

## 8. Where the app goes

**Called "Meshtastic"** — it is the name of the network it joins, and calling it
anything else would leave people wondering whether it interoperates.

`main/app_main.c` registers it straight after Contacts, so on a Home that has
never been rearranged it is the **first icon of the third row**
(`meshtastic · calendar · calculator · stopwatch`). Anyone who has arranged
their own Home keeps that arrangement — the stored order is a list of app ids.

---

## 9. Verification

Each part of the client is checked against something that is not itself: the
firmware's source at a pinned tag, foreign vectors, outside tools and a stock
node on the air. The host part needs no hardware, which is why the seam in §1
exists.

## 9.1 The protocol core, against the firmware

Host-tested (`test/host/test_meshtastic.c`), every expected value read out of
the firmware at tag **v2.7.26.54e0d8d** rather than from documentation:

- the **16-byte header** — `src/mesh/RadioInterface.h`, whose struct carries the
  comment "has to exactly match the wire layout". Packed and parsed byte by
  byte rather than memcpy'd, so the format is stated in code and cannot drift
  with a compiler flag;
- **PSK expansion** — `Channels::getKey`. The stored PSK is *not* the key: a
  single byte is an index into the published default key, so the ubiquitous
  `AQ==` means "the default key unchanged" and index 2 bumps only its **last**
  byte;
- the **channel hash** — `Channels::generateHash`, an XOR of the name and the
  *expanded* key. The primary channel's name is stored as `""`, so a channel
  actually named "Default" does not hash like the default channel;
- the **AES-CTR nonce** — `CryptoEngine::initNonce`: the packet id as a
  little-endian **uint64** (the wire field is 32 bits; the top four bytes are
  zero), then the node number, then four zero bytes that are the counter.

Each has a negative control — the header written big-endian, the PSK index
bumping the first byte, the nonce writing the id as a uint32, the cipher calling
`setkey_dec` instead of `setkey_enc`, the nonce replaced by zeros — and the
suite fails on every one. Every one of those mistakes round-trips against
itself, which is exactly why a round-trip test would pass and mean nothing.

### Protobuf, hand-written rather than generated

Meshtastic uses **nanopb**, which is not in the Espressif registry, so taking it
would mean another vendored dependency plus a Python code generator in the
build. ESP-IDF ships `protobuf-c`, but that needs `protoc-c` installed and
allocates freely on the heap.

The surface required is small and flat: `Data`, the payload of every channel
message, is **nine scalar fields with no nesting**, and most of the rest is the
same shape. Protobuf's wire format is self-describing enough to skip what it
does not recognise — a field from a newer firmware is stepped over by wire type
— which makes a targeted reader safe rather than brittle.

So `mesh_proto.c` is a few hundred lines, allocates nothing, and keeps the host
suite dependency-free. **The risk accepted is interoperability**: a generated
codec cannot get a field number wrong and this can. It is pinned field by field
against `meshtastic/protobufs` **v2.7.26**, tested against hand-computed wire
bytes, and fuzzed with 200 000 random buffers under ASan and UBSan.

**Bounds live in the primitives.** A failed decode scrubs its output on every
failure path, so no caller is left holding a payload pointer and a length taken
from the wire. The bounds checks that matter are in the public
`mesh_pb_bytes`/`mesh_pb_skip` primitives — inside `mesh_data_decode` the
reader's end-of-buffer test would catch an overrun anyway — and that is where the
negative controls are aimed.

### Whole frames, and receive deduplication

`mesh_msg.c` is where the pieces meet: build a frame from a `Data`, or take one
apart. Receiving is not "decrypt with the channel key" — the header carries a
one-byte channel **hash**, collisions are expected, so a receiver walks every
configured channel whose hash matches, decrypts a **copy** with that key, and
asks the protobuf parser whether the result makes sense. The first channel that
yields a parseable `Data` wins. Decrypting in place would corrupt the frame for
the second attempt, which the tests check with a deliberately colliding decoy
channel.

A successful **CTR** decode supplies no authentication: a wrong key can produce
parseable bytes. Channel AEAD checks a 12-byte CCM tag, PKI checks the pairwise
tag, and XEdDSA verifies the sender's signature when its key is available.
The configured signature policy is applied before deduplication, node updates,
notifications or ACK generation (§9.2d).

`mesh_router.c` keeps a bounded record of received packet identities so a
packet repeated by neighbours reaches the app once. It never relays. The tests
check both a new sender and a repeated packet:

- a packet's identity is **(from, id)**, not either alone — two nodes may pick
  the same packet id and that is not a duplicate;
- a packet repeated by a neighbour remains a duplicate even when its relay
  header changes.

**Foreign fixtures.** `test_mesh_payloads.c` holds a User and a Position logged
off the Extremadura mesh. A whole encrypted frame a stock T-Deck (2.7.26) sent on
SFNarrow, as the V1 received it, is checked byte for byte — a round trip through
our own writer could not catch a codec change that stays self-consistent.

## 9.2 Evidence from a real device

Screenshots of `client.meshtastic.org` driving a **LILYGO T-Deck Plus** on
firmware `2.7.26.54e0d8d`, with 107 nodes in its list.

### What it confirms

- **Eight channel slots** in the stock T-Deck client, the first three named
  (`SFNarrow`, `Iberia`, `Madrid`) and the rest `Cnl 3`…`Cnl 7`. Aether's local
  table has 32 slots; the slot number is not carried in radio packets.
- **Supported PSK lengths: 256-bit, 128-bit, 8-bit, empty** — exactly the four
  forms `mesh_key_expand()` implements, including the 8-bit index.
- **A channel name under 12 bytes, blank for the default** — the 12-byte limit
  and, more importantly, *blank means default*, the empty-name rule the channel
  hash turns on.
- **Names are byte-bounded UTF-8.** The long name occupies at most 24 useful
  bytes, matching Meshtastic 2.8 NodeInfoLite, with a 25-byte buffer including
  NUL. The wire User decoder accepts its 40-byte buffer and the node database
  keeps a complete prefix. The short name uses 2–4 bytes. Both names are
  editable in Meshtastic › My node; typed and loaded text never ends inside
  a multibyte character.
- Channel role is `PRIMARY` / `SECONDARY` / `DISABLED`, "only one PRIMARY
  allowed", and device telemetry goes out on the primary.

### What it pins down

- **The bandwidth field is a CODE, not kilohertz.** The LoRa screen of a device
  running SFNarrow shows **62**, and `bwCodeToKHz()` maps 62 → 62.5 kHz (also
  31→31.25, 200→203.125, 400→406.25, 800→812.5, 1600→1625); reading 62 as
  62 000 Hz is 800 ppt off and decodes nothing. The struct field is named
  `bandwidth_code` so the mistake cannot be made by reading it, and a test
  covers it.
- **Position broadcast defaults.** The device ships with a **7 200 s** (two hour)
  interval, which is ours too, and **smart position** — send after moving 100 m,
  no more often than a floor — which beats a fixed timer on something that
  spends hours stationary. `mesh_position_should_send()` has three details that
  are the whole point: the **floor** is checked before the distance, or a brisk
  walk transmits continuously; the distance uses the **cosine of the latitude**,
  without which east-west movement is overstated by 23 % at Spanish latitudes;
  and a clock that jumps **backwards** — an SNTP step, a GNSS fix correcting the
  RTC — sends rather than wrapping into "never again" and taking the node off the
  map until reboot. The floor is 1800 s (§9.2b).

### What it adds to the node list

The stock list carries **hardware model** (`T_DECK`, `HELTEC_V3`,
`TRACKER_T1000_E`, `SEEED_SOLAR_NODE`…), **MAC address**, an **encrypted**
padlock per node, and **SNR shown as dB *and* a percentage**; its map has a
**filter** button and a **count badge** on the layers button.

**Of these, Aether shows the hardware model.** MAC address, the per-node
padlock, SNR as a percentage, the map filter button and a count badge are not
built (the layers sheet shows a count per layer instead).

The node detail resolves the numeric hardware ID using Meshtastic's official
`HardwareModel` enum. The 150 current names are bundled in
`components/meshtastic/mesh_hw_model.c`; refresh that file before a firmware
build with `python3 tools/update-meshtastic-hardware.py`, which reads
`meshtastic/protobufs/meshtastic/mesh.proto` and needs network access only when
refreshing. An ID absent from the bundled list is shown as a number. The node
file stores the numeric ID so it resolves against a newer list later.

### Message actions and channel invitations

Message actions use 32 px headings, 26 px action labels and 20 px sender
metadata. Portrait stacks the actions; landscape uses two columns. Reactions
open a full view with 96 px targets, a message reference and a paged emoji grid.
Rotation preserves the current range and message. A failed send keeps the
picker open and displays the service error; a successful send returns to the
conversation with the original channel and message reference.

The generator emits `aether_emoji_catalog`, containing all 136 selectable glyphs,
including the keyboard's opener face. Reactions calculate capacity from the
canvas; the keyboard takes 45 entries per page. Both consume that catalogue, so
changing a source group and regenerating the font adds pages without editing
either UI. Invisible sequence continuations and receive-only aliases are
rendering details. In the keyboard, the opener types its face when already on an
emoji page.

Meshtastic lists configured channels in Chats and offers Add channel. Joining
accepts a camera QR or a pasted invitation link, then shows the affected
channels and key type before applying it. Add-only links distinguish an update
of a channel already present from a new secondary channel; full invitations
explicitly offer **Replace configuration** and explain whether radio settings
change. Imports prepare a copy and reject partial placement when slots are full;
failed saves keep the preview open. Removing a secondary channel requires a
named local confirmation, deletes its chat and history, and keeps the primary
channel. Cancelling a confirmation changes nothing. `os_codeinfo` stores all six
languages in `i18n/T/*.json`, generated by the same CMake helper as Settings.

`--test-mesh-ui` exercises these flows and captures both orientations on TFT
and AMOLED, in all six languages, with isolated NVS and SD fixtures. It proves
host UI behavior; it does not exercise a physical camera or transmit on hardware.

### The emoji set, from real traffic

Real node names include **AGILA 🚐**, **Owl 🦉 Trafic 🚐**, **MU_JJP1🏔️🌍☀️**,
**Gardoqui Solar ☀️✏️**: **emoji appear in node names, not only in messages**, so
they are needed in the node list and on the map — which the global font fallback
gives. 🚐 in particular looks like a convention for a mobile node.

**Three picker pages of 45.** Ninety glyphs on one screen is a search, not a
choice, and a picker you have to read is slower than the keyboard it was meant to
save you from, so pages are stepped to with an arrow in the same place on each.
Page 1 (`GROUPS`) is what a mesh conversation needs; page 2 (`GROUPS2`) is hands,
more faces, animals, vehicles and objects, and the glyphs seen in node names open
their groups: 🚐 leads transport, 🦉 nature, 🌍 and ✏️ objects.

**Page 3 (`GROUPS3`) is what a mesh says about itself.** Counted on a real dump —
742 node names, 39 reactions and the message history of a T-Display on the Madrid
mesh — 194 of the 237 nodes with an emoji in their name used one outside the
first two pages, and 28 of the 39 reactions were keycaps. Page 3 is chosen by
count: every glyph with four or more uses, then the rest in order of use (where
two tied at one, the one somebody *typed* in a message goes first). The top of
the list, by nodes: 🗼 69 (a node on a tower — by far the commonest), 🌞 36
(solar; nobody uses ☀ for it), 📟 18 (handheld), ⛰️ 15, 🔌 15 (mains), 🌐 12,
then the hop-count keypad.

**Keycaps and flags are not one codepoint.** `2️⃣` is `2 U+FE0F U+20E3` and 🇪🇸 is
two regional indicators. Two facts about LVGL make it tractable, both read in its
source:

- `lv_font_get_glyph_dsc()` hands every font in the fallback chain the codepoint
  *after* the one asked about, whenever the head font's `.kerning` is `NORMAL` —
  the default, because `--no-kerning` only leaves out the tables. So the image
  callback sees the pair and draws the keycap or flag **at the first
  codepoint**; U+FE0F, U+20E3 and the flag's second indicator resolve to an
  invisible 1 px image.
- The digit is in the primary face, which wins before a fallback is consulted.
  `emoji_attach()` wraps the UI faces' lookup to answer "not found" for a digit
  followed by U+FE0F or U+20E3, which sends it down to the emoji face. It is
  stateless, so the measuring and drawing passes agree.

The text on the wire and on the card is ordinary Unicode; there are no private
codepoints. Backspace in the picker removes what you *see* as one character (a
keycap is three codepoints, a flag two, a joined sequence up to four), because
LVGL's own delete takes one codepoint at a time and would strip the invisible
parts first. 🇪🇦 (Ceuta and Melilla) is drawn with the Spanish flag by Noto and so
is a receive-only alias, not a slot; ♂ and ♀ are invisible so 🚶‍♂️ degrades to 🚶
rather than leaving a box. The four symbols whose default presentation is text
(⛰ 🛰 ⛱ 🗳) are typed with U+FE0F so a phone shows them as the emoji; pages 1 and
2 send the bare codepoint.

Verified in the simulator against the real dump: the keycaps draw as reaction
chips and in the picker, adjacent flags draw as two, and each backspace removes
exactly one glyph. **Cost:** 136 glyphs at two sizes is **441.5 KB** of pixels.
Regenerating needs Noto Color Emoji **pinned to the `v2.047` tag** (upstream's
`main` has no `fonts/` directory) plus Pillow and fontTools; the bitmap is read
from the CBDT table by glyph name, because a keycap is a GSUB ligature and Pillow
has no raqm here to apply one. Adding or removing a glyph is an edit to
`GROUPS`/`GROUPS2`/`GROUPS3` in `tools/gen-emoji.py` and a regenerate, because
those lists emit both the images and the keyboard palette.

### 9.2b Checked against two outside sources

#### The community configuration generator

[meshtastic.es's generator](https://meshtastic.es/docs/generador-configuracion) was
asked for SFNarrow, Madrid, regional, and its URL fed to `mesh_url_decode()`
unchanged:

```
https://meshtastic.org/e/#ChESAQEaCFNGTmFycm93KAEwARIYCAAYPiAHKAU4A0ADSAFoAXWNZ1lEyAYB
```

Everything comes out as the page describes it: one channel named `SFNarrow`, PSK
one byte `0x01`, `use_preset=false`, spreading factor 7, coding rate 5, region 3
(EU_868), hop limit 3, bandwidth code **62 → 62 500 Hz** (§9.2), and an explicit
`override_frequency` of 869.617 98 MHz rather than slot arithmetic. It is the
URL codec's foreign vector produced by a generator rather than a test suite.

Full QR links carry that frequency through `mesh_url_join()`, `/store/mesh.cfg`,
shared QR generation and the common resolver used by Settings and the radio.
Add-only links leave the receiver's radio unchanged. A replacement link with an
unsupported preset, region, hardware combination or occupied channel width is
refused before changing channels or keys.

#### The best-practice guide

[meshtastic.es/docs/buenas-practicas](https://meshtastic.es/docs/buenas-practicas),
against what this firmware ships:

| Guidance | Aether |
|---|---|
| Hop limit 3, never 7 | 3 ✅ |
| CLIENT_MUTE for personal and indoor nodes | **CLIENT_MUTE**, fixed |
| Mobile position: 1800 s minimum, smart position off | smart on, **1800 s floor** |
| Device metrics from this handheld | **On, every 30 min** (first one a minute after the radio comes up): battery, voltage, Channel Util, Air Util TX. Metrics received from other nodes are shown |
| Environmental metrics off | ✅ — no sensor, none sent; stations' readings are received and shown |

Two deliberate departures:

- **The fixed role differs from Meshtastic's default (CLIENT).** This is a
  handheld with a whip antenna that lives in a pocket, which is the exact shape
  the guide asks to mute; a node repeating from inside a bag spends its battery
  and everyone's airtime relaying packets it barely heard. There is no role
  setting.
- **Smart position stays on.** The guide says disable it for mobile nodes; the
  1800 s floor reaches the same ceiling — at most one position per half hour —
  while keeping the part that beats a timer, which is that a node sitting still
  says nothing at all.

### 9.2c Direct-message privacy

Since [Meshtastic 2.5.0](https://meshtastic.org/blog/introducing-new-public-key-cryptography-in-v2_5/)
each node generates an X25519 key pair and publishes the public half in its
NodeInfo; a direct message is encrypted and authenticated with **AES-CCM** under
a key derived from the sender's private key and the recipient's public one, with
four extra bytes of nonce. Only the recipient can read it. A direct message
encrypted with the channel key would be readable by **everyone on that
channel** — on the default channel, whose key is published, by **everyone** —
and upstream drops one as a "legacy DM". So Aether sends direct messages only
with PKC, and requires the peer's public key before sending.

### The wire format, read out of the firmware

`mesh_pkc` implements it. Every number below is from meshtastic/firmware's
`CryptoEngine.cpp`, because the two ends produce different ciphertext if any of
them is wrong and neither notices until nothing decodes:

| | |
|---|---|
| Key agreement | X25519, then **SHA-256 of the shared point** — the raw point is never the key |
| Nonce | a 16-byte buffer of which **only the first 8 are used**: packet id (LE u64) at 0, sender node at 8, and the extra nonce at **4**, overwriting the packet id's high half when non-zero |
| AEAD | AES-CCM, 32-byte key, 8-byte nonce, **no associated data**, 8-byte tag |
| Trailer | ciphertext ‖ tag(8) ‖ extra nonce(4); the decoder reads it at `len - 12` |

**The sender's node number never reaches the cipher.** It is written at offset 8
and AES-CCM is handed eight bytes, so nonce uniqueness rests entirely on the
packet id's low 32 bits and the extra nonce — which is presumably why the extra
four bytes exist at all, since 32 bits alone would collide well within a
device's life.

Three foreign vectors hold it down: RFC 7748 §6.1's key exchange (Alice's and
Bob's keys and the secret they must agree on), the same document's clamping
rules, and SHA-256 of the RFC's shared secret. Byte order is X25519's classic
trap — mbedTLS is big-endian, X25519 is little-endian — and a reversed
implementation returns 32 perfectly plausible bytes that agree with nobody. Only
somebody else's vectors catch that.

Two details of the implementation: `mbedtls_ecp_mul` **refuses to run on a
Montgomery curve without an RNG** and fails rather than skipping the blinding, so
it is always given one. And a "third party cannot read this" test must change a
bit that clamping keeps — flipping bit 0 of a private key changes nothing after
the clamp, so the third party would derive the identical key. The clamp has an
assertion of its own.

### The plumbing, and what the screen says

- **The key pair lives in `mesh_config`**, private half only — the public one is
  derived, because a stored pair can disagree with itself. Written as hex and
  refused whole if it is short or malformed: half a key is not a key, and
  adopting one means every peer encrypts to an identity nobody can decrypt to.
  **In plain text, like the Wi-Fi passwords, and worse** — this key opens every
  direct message ever sent to this node.
- **Peers' public keys live in the NodeDB, and persist to the card.** Without
  persistence every reboot would forget every key and block every direct message
  until the peer's NodeInfo arrived. There is no channel-key fallback.
- **A second, different key for a number we already know is REFUSED.** A node
  does not change its key in normal operation, so a new one is either that node
  factory-reset or somebody standing in the middle — and the two are identical
  bytes. Taking the new one silently would make the second case free.
- **The thread screen offers only what will arrive.** When the peer's key is
  known the thread sends normally; when it is not, the compose bar is disabled,
  the thread says "Waiting for their public key…", and a directed NodeInfo
  request is sent. The node detail and the bubble menu offer "Message" only when
  `svc_mesh_can_dm()` is true. The first DM to a peer each boot is preceded by our
  NodeInfo, addressed to them.

**Verified:** the send path calls `mesh_pkc`, NodeInfo carries our public key,
and PKC direct messages crossed the air in both directions with a stock node.

### 9.2d Meshtastic 2.8 security

The wire reference is firmware `v2.8.2.d5f1619` and its protobufs at
`8d0ed0c135f91ad1d6f9c60bc341277d64946bce`. The arithmetic backend is a
verbatim subset of `meshtastic/Crypto` at
`1c817c2f27aa4593e07d0f7e13b3dbf8d980bcae`, with source and license notices in
`libraries/meshtastic-crypto`. AES-CCM and X25519 use mbedTLS; all radio signing
and verification run on worker tasks.

**Signature policy** is saved with the identity under My node › Edit:

- **Compatible** is the default. It accepts unsigned traffic and does not sign
  outgoing packets. A malformed signature or one that fails against a known
  key is rejected.
- **Balanced** signs broadcasts and NodeInfo/position unicasts when the signed
  envelope fits; a requested signature that cannot fit fails the send rather
  than publishing unsigned content. Unsigned identity updates from a known signer are refused,
  except on an authenticated channel. Other unsigned traffic remains usable.
- **Strict** additionally requires authentication. PKI direct messages and
  authenticated channels qualify without XEdDSA; routing, traceroute and key
  verification have the upstream bootstrap exceptions. Traceroute payloads are
  mutable at each relay and are never signed.

A signature covers version, sender, packet ID, recipient, port, request/reply
IDs, reaction flag, bitfield presence/value, response flag and payload. The
mutable relay/hop fields are excluded. A first-contact signed NodeInfo must
carry the signing key and its CRC-derived ID. Known keys cannot be silently
replaced. The node database persists which peers have signed; received message
details distinguish a verified signature from content whose signature was not
verified. This authenticates a node key, not a human identity.

**Authenticated channels** are optional per channel, including the primary,
from channel details or channel creation. The flag survives profile storage,
invitation import and QR export as `ChannelSettings.use_aead`, field 8. It XORs
`0xAE` into the channel hash and selects AES-CCM with a 13-byte nonce,
`LE32(from) || LE32(to)` associated data and a 12-byte tag. Every participant
must select the same mode; a failed CCM packet never falls back to CTR. The
existing PKI direct-message format is separate and retains its own 8-byte tag
and 4-byte extra nonce. A public channel key remains public with AEAD enabled.

**Delivery proof** is `Routing.ack_proof`, field 4: the first 8 bytes of
`HMAC-SHA256(pairwise_key, "ack" || LE32(from) || LE32(to) ||
LE32(request_id) || routing_without_proof)`. The pairwise key is
`SHA256(X25519)`. Unknown Routing fields are retained byte-for-byte when the
proof is appended or removed. Verification is gated on an outstanding direct
packet and bound to the intended recipient. Proofs are advisory, matching
2.8.2: ordinary delivery ACKs remain compatible, while message details report
verified, invalid or unverified proof separately. A radio proof never confirms
that a person read a message or acknowledged an Aether page.

`python3 test/host/run_mesh_security.py --all` checks the mesh host suites with
ASan/UBSan on project code. Independent fixtures use Python's standard HMAC
and CRC, RFC 8032 group arithmetic, and OpenSSL-backed Ed25519/AES-CCM;
`test/host/fixtures/mesh_security_vectors.py` reproduces them. The simulator's
`AETHER_TEST_MESH_SECURITY_ONLY=1 --test-meshtastic` exercises the production
receive/transmit gates, first contact, rejected packets sharing an ID with a
valid packet, signed announcements, proved ACKs and AEAD/Strict interaction.
Physical interoperability status belongs in ROADMAP Phase 6.

### 9.2e Official reference and compatibility boundaries

Status and priorities belong in [ROADMAP Phase 6](../ROADMAP.md#phase-6--meshtastic).
The reference set is:

- Firmware [`v2.8.2.d5f1619`](https://github.com/meshtastic/firmware/tree/v2.8.2.d5f1619),
  with protobufs [`8d0ed0c1`](https://github.com/meshtastic/protobufs/tree/8d0ed0c135f91ad1d6f9c60bc341277d64946bce).
  It is an Alpha release; `v2.7.26.54e0d8d` is the Beta release.
- Development firmware [`a8f6f580`](https://github.com/meshtastic/firmware/tree/a8f6f580476f0884965bc24fc94e6c0f24867dcb),
  58 commits beyond that tag, with `version.properties` set to 2.8.3 and
  protobufs [`42625d0d`](https://github.com/meshtastic/protobufs/tree/42625d0d9f54b4a84aafc9da97804b23ad4bba93).
- Official documentation [`0c02d499`](https://github.com/meshtastic/meshtastic/tree/0c02d499bdad36db9bd685532e3c8c9fc3d4c1a7/docs).
  Its current English tree contains 346 Markdown/MDX files. The coverage
  inventory includes configuration, modules, protocol/developer material,
  Android/Apple client flows and hardware pages; compatibility analysis focuses
  on the first four. Other boards' enclosures, flashing instructions and native
  Linux features do not imply missing functionality on this P4 handheld.

The tagged functions take precedence over general documentation when the two
describe different signature policies. `Router::checkXeddsaReceivePolicy()`
and `perhapsEncode()` in 2.8.2 implement the policy described in §9.2d; the
general encryption-limitations page describes a stricter Balanced policy.
The `security` configuration page explicitly documents 2.8.2 behaviour.

**Receive admission and message bounds.** Stock
[`Router::perhapsDecode()`](https://github.com/meshtastic/firmware/blob/v2.8.2.d5f1619/src/mesh/Router.cpp#L1028)
rejects channel-encrypted text addressed to an unlicensed node. Stock
[`MeshModule::callModules()`](https://github.com/meshtastic/firmware/blob/v2.8.2.d5f1619/src/mesh/MeshModule.cpp#L116)
limits ordinary modules to broadcasts and packets addressed to the receiver.
Aether applies both checks before signature admission, packet deduplication,
delivery acknowledgements, history and notifications. Channel-encrypted ALERT
traffic addressed to this node remains admissible; PKI text DMs remain usable.

Upstream `mesh.options` bounds `Data.payload` at 233 bytes. Aether retains that
payload plus a terminator in `MESH_TEXT_MAX`; clipped text ends at a UTF-8
boundary. A 232-byte modern text with a present zero bitfield fits a 255-byte
frame and retains an emoji crossing byte 198 intact. On transmit,
`svc_mesh_text_limit()` sizes the actual Data envelope with signature policy,
channel AEAD or PKI overhead, reply ID, reaction flag and alert BEL. Oversized
text is rejected before greeting packets, queue entries and history are created.
The composer shows the byte count and effective limit while preserving the
draft and disabling Send. With Balanced and a plain broadcast, the limit is
166 bytes: 239 radio-payload bytes minus port (2), payload tag/length (3),
bitfield (2) and signature field (66). A reply subtracts another five bytes.

**Zero-hop packet identity.** Outgoing Data explicitly carries `bitfield`,
including value zero, before envelope sizing and XEdDSA signing. Bit 1 mirrors
`want_response`; bit 0 does not authorize MQTT forwarding. Stock
`classifyHopStart()` and `shouldSkipHandleForPostDecodeHop()` use this presence
to distinguish a modern zero-hop packet from pre-hop firmware under the default
`MESHTASTIC_PREHOP_DROP` policy. The service test inspects the emitted zero-hop
MeshBeacon envelope and verifies its signature, separately from payload vectors.

**Identity exchanges.** Stock
[`NodeInfoModule::allocReply()`](https://github.com/meshtastic/firmware/blob/v2.8.2.d5f1619/src/modules/NodeInfoModule.cpp#L143)
applies global send floors and requester suppression. Aether uses a 60-second
floor between directed NodeInfo responses and twelve hours per requester in a
bounded 16-peer RAM cache. A pending reservation prevents consecutive requests
from queueing multiple responses. Only actual RF transmission stamps these
windows; queue/build/cancellation failure releases the reservation. Retuning
preserves the windows within the boot. User-initiated announcements and key
greetings remain independent of this incoming-request throttle.

User public keys over 32 bytes are rejected before deduplication or identity
updates. The independent `42 21 01` plus 32 zero bytes fixture exercises that
bound; a valid 32-byte replacement with the same packet ID remains admissible.

[`User.is_unmessagable`](https://github.com/meshtastic/protobufs/blob/8d0ed0c135f91ad1d6f9c60bc341277d64946bce/meshtastic/mesh.proto#L1081)
is optional bool field 9. The node database retains its presence and value in
version-marked capability tokens. Explicit true disables user-message actions
and displays a localized explanation; explicit false permits messaging when a
public key is available. Aether applies the announcement to text, alerts,
pages and shared waypoints, checking at admission, encoding and prepared-frame
completion so queued messages and retries can be withdrawn. Position/telemetry
queries, identity/traceroute exchanges and protocol receipts remain available.
Separately, `mesh_nodedb_set_pkc()` refuses a changed key without exposing a
conflict state or recovery flow; human key verification remains a distinct gap.

**Beacon representation and clocks.** An incoming offer without a preset uses
the advertised region's default. An EU_868 offer selects LongFast at
869525000 Hz even when the receiver uses custom SFNarrow; joining applies the
planned preset. Explicit preset zero remains LONG_FAST. Custom/off-grid
outgoing offers are unavailable (§4.8).

The host suites pin protobuf bounds, optional capability values, persistence
and regional-default plans. `test/host/run_mesh_conformance.py` exercises the
production service on the fake radio and the six-language composer on both
panels/orientations. It counts decoded response frames with matching request
IDs, checks rejection before ACK/history, full-length UTF-8 reception, exact
signed size boundaries and withdrawal after a capability change.

[`TransmitHistory`](https://github.com/meshtastic/firmware/blob/v2.8.2.d5f1619/src/mesh/TransmitHistory.cpp)
persists emission timestamps separately from routing and hop observations.
Aether's beacon `sent_us` and `next_us` use current-boot monotonic time only.
Restoring a route/hop checkpoint does not restore an emission schedule or the
manual-broadcast cooldown. Development `MeshBeaconBroadcastModule::runOnce()`
waits the remaining interval, retries an airtime-blocked due beacon with a
bounded backoff, and handles a configuration save during scheduling.

**Telemetry and position scope.** An exhaustive scalar-field/name comparison
between the pinned `Telemetry` oneof and `mesh_telemetry.c` covers Device,
Environment, AirQuality, Power, LocalStats, Health, Host,
TrafficManagementStats and SoilWater. The unmatched telemetry field is the
deprecated repeated `EnvironmentMetrics.one_wire_temperature` field 23; its
scalar replacements 32–39 are covered. Receiving these readings needs no local
environmental or health sensor. Acquisition and transmission from extra
sensors are outside this handheld's hardware scope.

Remote position decoding retains coordinates, altitude, time, acquisition
source and precision. It does not retain speed, course, satellite count or
fix-quality fields. Outgoing position packets deliberately contain coordinates
and precision rather than the complete upstream position flags. Reply policy
preserves the request channel's authorization, with primary-only permission
for channel-less PKI requests; it does not borrow permission from another
private channel. This is the approved local privacy policy, separate from
stock's event-channel `replyOnPositionChannel()` behaviour.

**Development surfaces.** The following are distinct from the 2.8.2 wire
baseline:

- [`NmeaTimeEstimator` and `PpsDiscipline`](https://github.com/meshtastic/firmware/tree/a8f6f580476f0884965bc24fc94e6c0f24867dcb/src/gps)
  estimate serial-arrival uncertainty and discipline clock phase/rate. Aether
  adopts integral GNSS UTC through `os_time_set_utc()`; PPS use requires a
  verified pulse path on each board. Source priority and sub-second accuracy
  are separate properties.
- `LoRaConfig.transparent_mode` and the corresponding Router path expose raw
  complete LoRa frames through the client API without mesh processing. It is
  a host-controlled modem mode, not another mesh-routing role.
- [`ScreenMirror::copyChunk()`](https://github.com/meshtastic/firmware/blob/a8f6f580476f0884965bc24fc94e6c0f24867dcb/src/graphics/ScreenMirror.cpp#L423)
  delivers display frames; the protocol includes `DisplayFrame`,
  `DisplayPalette`, mirror admin commands, typed client notifications and BLE
  address metadata. These depend on the stock local-client API absent here.
- DMShell is opt-in on the native host and admits PKI packets from admin keys;
  a local API packet claiming `from == 0` cannot authorize a shell. Linux
  command-backed sensors and step-counter/display ports belong to their
  respective host or hardware integrations, not mandatory LoRa interoperability.
- `FEM_LNA_Mode.AUTO`, sensitive-field metadata, TakTalk voice profiles and
  SerialHAL SPI-transaction definitions are schema additions. A schema or enum
  alone is not evidence of a complete end-to-end feature on this hardware.

RadioLib changes such as buffered SPI, SetTx status checks and keeping the TCXO
powered in standby must be mapped to the Semtech/LILYGO commands Aether
actually issues. The shared radio bus, nonblocking CAD→RX handoff and IRQ
worker already have local implementations. Their sustained-interference,
hidden-node, multi-hop and 2.4 GHz matrix remains a physical validation
requirement; a matching method name or a clean compile does not establish it.

### 9.3 The Maps layer, checked by position

The node dots are not accepted because dots appear. Their screen positions are
predicted from the seeded coordinates and the projection — the favourite at
(186, 510) in portrait — and the rendered frame puts it at (186, 511). That is the
check that catches a projection that is plausible but wrong; counting dots is
not. The layer switch is checked the same way: five node clusters on screen with
it on, exactly one left with it off, and that one is the legend dot inside the
sheet itself.

- **The card has a way out.** It opens from a tap or from another app handing an
  aircraft over; tapping the map off it dismisses it, which is what maps do and
  costs no chrome, and an X makes that visible for the case where nobody tapped
  anything to summon it. Taps that land ON the card are excluded, and a pan does
  not dismiss it.
- **Maps loads the node list itself**, so on a fresh boot the layer is not empty
  just because the Meshtastic app has not been opened — an empty layer looks
  exactly like a quiet mesh.
- **ASan builds of the simulator** find use-after-free in screens that keep
  pointers into a view `os_view_pop()` has freed:

  ```
  cmake -S . -B build-asan -DCMAKE_C_FLAGS="-fsanitize=address -g -O1" \
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address"
  ```

## 10. Still to settle

1. Whether `usp_cpp_bus_driver`'s SX126x configuration selects the SX1262
   high-power PA for +22 dBm, and the real conducted power.
2. **Radio variants and IRQ servicing.** IRQ servicing (§1.1) is verified on
   V1's SX1262; V2 and the AIR's direct GPIO 5 path, and a soak with loss
   counts, are owed.
3. exFAT detection on a card that does not mount (§7).
