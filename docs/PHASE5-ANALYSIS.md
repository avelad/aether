# Phase 5 analysis — C6 dual-mode, and updating over the air

> **This document carries the reasoning, not the status.** What is built and what
> is not lives in [ROADMAP.md](ROADMAP.md), in one place, because two files that
> both claim to know end up disagreeing. Read this for *why* a decision went the
> way it did.



**Status: analysis only. No code, no decisions taken.**

Five questions, answered against the board's actual wiring and the measured
sizes of what we already build rather than against how ESP32 projects usually
look:

1. can the two modes really live in **one** C6 firmware?
2. should the link be **GPIO/UART or SDIO**?
3. what is the C6's **4 MB flash** good for — and should it hold Wi-Fi
   credentials?
4. can we **download an update over the internet, park it on the microSD, and
   flash the P4 and/or the C6** from there?
5. what are the C6's **three radios** actually good for here — and which do we
   adopt, defer, or reject? (§7)

Two of the four hit hard blockers that must be settled before any firmware is
written. Both are found below, with the evidence.

---

## 0. What is actually wired

This decides most of the rest, so it comes first. From the vendor driver's
`device/t_display_p4/v1/config.h` (was `t_display_p4_config.h` before driver 2.3.0):

| Line | Where it goes |
|---|---|
| SDIO2 CLK / CMD / D0–D3 | **GPIO 18, 19, 14, 15, 16, 17** — a full 4-bit SDIO bus |
| `kEsp32c6En` | XL9535 expander **IO14** (over I²C) |
| `kEsp32c6WakeUp` | XL9535 expander **IO13** (over I²C) |

That is the **entire** connection: six SDIO lines plus two expander pins. Note
what is *not* there:

> **There is no BOOT/strapping line from the P4 to the C6.** `kChipBoot = 35` in
> that file is the **P4's own** boot pin, not the co-processor's. This single
> fact decides question 4 and is developed in §4.2.

---

## 1. One firmware, both modes — yes, and the ROADMAP's doubt was misplaced

[ROADMAP.md](ROADMAP.md) Phase 5 records the open decision as:

> one combined binary (as first planned) vs **two OTA slots on the C6** selected
> by the boot flag. Linking both stacks into one image is a poor fit for the
> C6's flash/RAM; two slots is likely the sounder route.

That reasoning double-counts. The two modes are not two independent stacks:

| Component | Sniffer mode | Wi-Fi/BT mode | Shared? |
|---|---|---|---|
| `esp_wifi` driver + PHY | yes (promiscuous RX) | yes (station) | **shared** |
| Bluetooth controller + host | yes (BLE scan) | yes (BLE/BT) | **shared** |
| IDF core, FreeRTOS, heap, NVS | yes | yes | **shared** |
| SDIO slave driver | for the link | for esp-hosted | **shared** |
| OpenDroneID parse + `rid_link` | yes | no | sniffer only |
| esp-hosted adapter/serialisation | no | yes | hosted only |

The Wi-Fi and Bluetooth stacks dominate the image and **both modes need both of
them**. What actually differs is application logic on top: an ODID parser
against esp-hosted's RPC layer. That is a delta of a few hundred KB, not a
doubling.

**And RAM never holds both.** Flash stores two code paths; only one runs. In
sniffer mode the esp-hosted adapter is dead code that is never entered, and vice
versa. The "poor fit for the C6's RAM" concern applies to running both at once,
which nothing proposes.

So a single firmware is not merely possible — it is the arrangement that makes
the mode switch cheap. **The number to measure before committing** is the
combined image size, because §4.3 shows the C6's own OTA slots are what squeeze
it, not the modes.

### 1.1 The mode flag — and why it may need no flag at all

The current design (ARCHITECTURE §8.1) has the C6 read a **boot-mode flag** and
**reboot** to switch. With one firmware there is a better option, and the
missing strapping line rules out the obvious alternative:

| Where the flag lives | Verdict |
|---|---|
| A strapping pin the P4 drives | **Not available.** Only EN and WakeUp reach the C6, and neither is a boot strap. Whether WakeUp is even readable as a GPIO at boot is unverified. |
| The C6's own NVS, written over the link | Works, but makes the C6 stateful — and it is the chip that gets reflashed independently, so the flag can vanish under it. |
| **Nowhere: negotiated at boot over the link** | The C6 boots into a neutral state with neither stack started, the P4 tells it which mode, it starts that one. No strap, no C6 state, and **no reboot**. |

The third is only available *because* it is one firmware, which is a second
argument for the user's requirement. The P4 stays the single source of truth,
matching how it already owns every other setting.

> **To verify:** switching `esp_wifi` between promiscuous sniffing and station
> mode at runtime needs `esp_wifi_stop()` / re-init, and the BT controller may
> need the same. If that proves unreliable, the fallback is a C6 reset over
> `kEsp32c6En` followed by the same negotiation — still no flag, just slower.

---

## 2. The link: SDIO, and drop the UART re-mux

ARCHITECTURE §2 currently plans to **re-mux two SDIO2 lines as a UART** at
921600 baud for `rid_link`, and use SDIO only for esp-hosted. That was the right
call when the sniffer was going to be its own firmware. With one firmware it is
the wrong one.

**Bandwidth is not the question.** Remote ID frames are small and sporadic;
921600 baud (~90 KB/s) is ample. Wi-Fi for map tiles and OTA is not — it needs
SDIO. So the UART can only ever be the *second* transport, never the only one.

**Recommendation: SDIO for both modes.** What it buys:

- **It deletes an open hardware question.** "SDIO2→UART re-mux on the LILYGO
  board" is item 1 in ARCHITECTURE §13's list of things to verify. If we never
  re-mux, there is nothing to verify.
- **One transport, one driver** on the P4, instead of two plus the code that
  switches pin functions between them.
- **The link exists before a mode is chosen**, which is what makes §1.1's
  boot-time negotiation possible at all. A transport that only appears *after*
  the mode is selected cannot be used to select the mode.
- SDIO is what esp-hosted expects, so Wi-Fi mode is the stock configuration.

What it costs: `rid_link`'s COBS+CRC16 framing is designed for a byte stream. On
SDIO it becomes a packet channel and the framing is redundant — either keep it
(harmless, a few bytes per frame, and it stays diff-compatible with the
`esp32-p4` project we are porting from) or define a thin packet header. **Keep
it**; the compatibility is worth more than the bytes.

> **To verify:** the P4 driving SDIO2 as a host while SDIO1 runs the microSD.
> Two independent SDMMC slots should be fine, but "should" is doing work in that
> sentence and only a board settles it.

---

## 3. The C6's 4 MB — and where credentials must NOT live

### 3.1 What the flash is for

4 MB is generous for the co-processor's own needs and the pressure on it comes
entirely from **its own OTA slots** (§4.3), not from the modes. §6.1 works the
layout out exactly: after the bootloader, table, NVS, otadata and phy_init,
**1.875 MB per app slot** is what is actually left. That leaves little spare,
which answers the temptation below before it is raised.

### 3.2 Wi-Fi passwords on the C6: **no**

It is technically possible — the C6 has NVS and esp-hosted variants sometimes do
this. It would still be wrong here, for four reasons:

1. **It splits user data across two chips.** A factory reset would have to wipe
   two places; a backup would have to read two. The P4 already owns every
   setting, every alarm, every note.
2. **The C6 is the chip that gets reflashed independently.** ARCHITECTURE §8
   says so explicitly. Credentials stored there vanish on a co-processor update
   — silently, and at the worst moment.
3. **It is the wrong security boundary.** The P4 has NVS encryption and flash
   encryption available to it as the main application processor. Putting secrets
   on the peripheral, reachable over a bus, widens the attack surface for no
   gain.
4. **esp-hosted's own model puts credentials on the host.** The slave is told
   what to connect to; it does not decide. Going against that means fighting the
   component we are adopting.

**The C6 should be as close to stateless as we can make it**: firmware, and
nothing else. Wi-Fi credentials, the saved-network list, paired BT devices and
the connection history all belong on the P4 — in NVS for the secrets and, if the
list grows, in the LittleFS `storage` partition that Alarms just proved out.

Device lists and scan results are *transient* and belong nowhere permanent.

---

## 4. Update over the internet → microSD → flash

This is where the two blockers are.

### 4.1 Blocker 1: the P4 has nowhere to put a new image

```
nvs      data nvs      0x9000    128 KB
phy_init data phy      0x29000     4 KB
factory  app  factory  0x30000   10 MB   <- the running app, and the ONLY app slot
storage  data littlefs 0xA30000 5.81 MB
```

There is **one** app partition and no `otadata`. You cannot overwrite the
partition you are executing from, so **a downloaded image cannot be applied
today at all** — not from the SD, not from anywhere. Rollback is off as well
(`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` is not set).

This needs a **repartition**, which erases flash and so must be decided before
anything ships. The pleasant surprise is that it costs nothing:

| | now | proposed |
|---|---|---|
| app slots | 1 × 10 MB | **2 × 4 MB** (ota_0 / ota_1) |
| app size today | **2.0 MB measured** | same |
| `storage` | 5.81 MB | **7.81 MB** |

The `factory` partition is 10 MB against a 2.0 MB app — five times what it uses.
Two 4 MB slots still leave **twice** today's size for Remote ID, Meshtastic and
everything after, and hand 2 MB *back* to `storage`.

```
nvs       data nvs      0x9000   0x20000
otadata   data ota      0x29000   0x2000
phy_init  data phy      0x2B000   0x1000
ota_0     app  ota_0    0x30000  0x400000
ota_1     app  ota_1   0x430000  0x400000
storage   data littlefs 0x830000 0x7D0000
```

(Ends exactly at 0x1000000, as the current table does.)

> **The decision to take now:** 4 MB slots and 7.81 MB storage, or 5 MB slots
> and 5.8 MB storage. Nothing in the tree needs more than 4 MB, and map tiles
> are what actually consume storage — but this is a one-shot choice.

### 4.2 Blocker 2: the P4 cannot flash the C6

The classic approach is `esp_serial_flasher`: the host holds the target's
BOOT pin low, pulses reset, and speaks the ROM bootloader protocol.

**It cannot work here.** §0 established that only EN and WakeUp reach the C6.
Without a line to its GPIO9 strapping pin, the P4 has no way to put it into
serial download mode. `kChipBoot = 35` is the P4's own pin and is not connected
to the co-processor.

So **the C6 must update itself**: receive the image over the link, write it to
its own OTA partition, verify, and reboot into it. That is ordinary `esp_ota_*`
work on the C6 side, but it has two consequences:

- the C6 firmware must **always** carry an OTA receiver, in both modes — it is
  the only route in;
- it needs **two app slots in 4 MB**, which is what constrains the combined
  image (§3.1). Measure the combined build before fixing the slot size.

It also means a bricked C6 is only recoverable over USB by hand. A rollback
slot is not optional there — unlike on the P4, where it is merely wise.

### 4.3 What the flow would look like

Given both fixes, the shape is straightforward and the microSD is the right
staging area — a 2 MB image does not belong in RAM, and the card already holds
map tiles:

```
Internet ──► P4 downloads ──► /sdcard/update/*.bin  (+ manifest, + SHA-256)
                                      │
                        ┌─────────────┴─────────────┐
                        ▼                           ▼
              P4: esp_ota_write into        C6: stream over SDIO,
              the inactive slot,            C6 writes its own OTA
              verify, mark, reboot          slot, verifies, reboots
```

Points worth deciding up front rather than discovering:

- **Verify before applying, and verify what was applied.** A signature (or at
  minimum a SHA-256 in a manifest) checked on the P4 before writing, and the
  bootloader's own check after.
- **The two images must be versioned together.** A P4 build expecting a link
  protocol the C6 does not speak is a soft brick. The manifest should name both
  and the P4 should refuse a mismatched pair.
- **Only over Wi-Fi or Ethernet, never in Remote ID mode** — in sniffer mode
  there is no network at all, which is the same constraint that makes Phase 4's
  tile prefetch a headline feature.
- **Battery gate.** Applying an update below some charge is how devices die.

---

## 5. Summary of what this changes

| Question | Answer |
|---|---|
| One C6 firmware, both modes? | **Yes** — the stacks are shared, and RAM only ever runs one. The ROADMAP's doubt double-counted. |
| GPIO/UART or SDIO? | **SDIO for both.** Deletes the re-mux open question, gives one transport, and is what makes boot-time mode negotiation possible. |
| Mode flag? | **Possibly none** — negotiate over the link at boot, no strap, no C6 state, no reboot. Fallback is a reset plus the same negotiation. |
| Wi-Fi passwords on the C6? | **No.** The P4 owns user data; the C6 is the chip that gets reflashed independently. |
| Update from the internet via SD? | **Not today.** Two blockers: the P4 has no second app slot, and the P4 cannot put the C6 in download mode. Both fixable; the first needs a repartition decided before shipping. |
| C6 slots of 2 + 2 MB? | **No — 1.875 + 1.875.** A 4 MB part is not 4 MB of app slots (§6.1). |
| A `+2 MB` P4 partition for the C6 image? | **Not as a partition.** Same guarantee as a file in `storage`, without freezing 2 MB (§6.2). |
| Is a 4 MB P4 slot enough with Phase 6? | **Yes** — 2.45–2.75 MB projected, 61–69 % used, measured basis in §6.3. |

### Changes this implies to documents already written

- **ARCHITECTURE §2**: drop the SDIO2→UART re-mux; the link is SDIO in both modes.
- **ARCHITECTURE §8**: "No OTA-over-link" becomes "OTA over the link is the
  **only** way to update the C6", because no BOOT line exists.
- **ARCHITECTURE §8.1**: the mode switch need not reboot the co-processor.
- **ARCHITECTURE §13**: item 1 (the re-mux) disappears; add "SDIO2 host while
  SDIO1 runs the card" and "is `kEsp32c6WakeUp` readable by the C6 at boot".
- **ROADMAP Phase 5**: the open decision resolves to one binary.
- **partitions.csv**: a repartition is required for P4 OTA, and it is cheap.

Everything above is reasoning over wiring and measured sizes. **Nothing here has
been tried on a board**, and three of the claims — the SDIO2/SDIO1 coexistence,
the runtime Wi-Fi mode switch, and the combined image size — are the kind that
only hardware settles.

---

## 6. Sizing it properly — with Phase 6 counted in

Three follow-up questions, and two of them contained an arithmetic slip worth
catching before it became a partition table.

### 6.1 The C6 is **not** 2 + 2 — it cannot be

A 4 MB part does not hold two 2 MB app slots, because the app slots are not all
of the flash:

```
bootloader        0x000000 .. 0x008000     32 KB
partition table   0x008000 .. 0x009000      4 KB
nvs               0x009000 .. 0x00F000     24 KB
otadata           0x00F000 .. 0x011000      8 KB
phy_init          0x011000 .. 0x012000      4 KB
                  -> first 64 KB-aligned app offset is 0x020000
```

That leaves **3.88 MB for two slots — 1.94 MB each**. A clean 2 + 2 overshoots
by exactly 128 KB. The honest layout is **1.875 MB (0x1E0000) per slot**, which
rounds cleanly and leaves a little slack at the end.

So the real question for the C6 firmware is not "does 2 MB fit" but **"does the
combined image fit in 1.875 MB"**. That is the single most important number to
measure before writing any of it, and §1 argues it should — the Wi-Fi and BT
stacks are shared, and the delta is application logic.

### 6.2 The P4 does **not** need a `+2` partition for the C6 image

The proposal was `4 + 4 + 2 + 5.8`, the `+2` being somewhere to hold the C6
image on the way to the co-processor. The arithmetic works (10 MB of app and
co-processor plus ~0.14 MB of overhead leaves ~5.8 MB), but a **partition is the
wrong shape** for it.

A partition is a *fixed reservation*. The C6 image is a file: it has a size, it
gets replaced, and between updates the space is doing nothing. We already have
7.81 MB of power-fail-safe LittleFS in `storage`, which Alarms proved out. Put
the image there:

| | reserved partition | file in `storage` |
|---|---|---|
| costs | 2 MB, always | the image's actual size, only while present |
| leftover space | unusable | map tiles, notes, anything |
| replacing it | needs a fixed size forever | write and rename, atomically |
| survives without a microSD | yes | yes |
| version-paired with the P4 app | yes | yes |

The one thing a partition buys is not needing a filesystem to read it — but that
filesystem was chosen for power-fail safety and already holds the alarms. The
image is also verifiable by hash before use, so a corrupt read is caught either
way.

**Recommendation: `4 + 4 + 7.81`, with the C6 image shipped as a file in
`storage`.** That keeps the version pairing §4.3 asks for — the P4 update writes
both, so they can never drift — without freezing 2 MB into the layout.

### 6.3 Is 4 MB enough once Phase 5 *and* Phase 6 land?

Measured, not guessed. The app is **2,062,768 bytes today**, and the parts that
Phases 5 and 6 are usually assumed to add are largely **already linked**:

| Already paid for | Flash | Needed by |
|---|---|---|
| mbedTLS + mbedcrypto | **326 KB** | Meshtastic AES-CTR — already here for TLS |
| RadioLib | 19.7 KB (stub) | Meshtastic SX1262 — the library is vendored and linked |
| lwIP | 163 KB | already here for Ethernet; Wi-Fi reuses it |
| LVGL | 464 KB | every UI, including the new apps |

So the marginal cost is the application code, and our own 49 components total
just **295 KB** between them — a whole app averages ~15 KB.

| To add | Estimate | Basis |
|---|---|---|
| opendroneid + aircraft_store + `svc_rid` | 60–90 KB | parsing tables and a store |
| `app_remoteid` | ~25 KB | `app_settings` is 22 KB and is our largest |
| esp-hosted + `esp_wifi_remote` on the host | 100–200 KB | an RPC shim; the driver lives on the C6 |
| Wi-Fi setup screens | ~25 KB | a list, a keyboard field, saved networks |
| nanopb + the Meshtastic subset protobufs | 80–200 KB | generated code, and the range is the subset's width |
| RadioLib SX1262 driver, pulled in properly | 40–80 KB | currently only a stub is linked |
| `svc_mesh` router + NodeDB | ~40 KB | crypto already paid |
| `app_mesh` | ~25 KB | comparable to the others |
| **Total** | **395–685 KB** | |

> **Superseded for Meshtastic (2026-09-28).** RadioLib and nanopb never shipped:
> the LILYGO driver update replaced RadioLib with Semtech's SX126x driver, and
> the protobuf subset is a hand-written `mesh_proto.c`. The app is
> `app_meshtastic`. See [PHASE6-MESHTASTIC.md](PHASE6-MESHTASTIC.md).

That puts the P4 app at **2.45 – 2.75 MB**, or **61–69 % of a 4 MB slot**, with
roughly **1.25 MB of headroom** left for Phase 8 (NFC, IR) and the keyboard RF
apps.

**4 MB is viable.** 5 MB slots would leave more room but cost 2 MB of `storage`,
and storage is what map tiles actually consume — a single z14 city is thousands
of tiles. Prefer the headroom where it gets used.

> The widest band above is the Meshtastic protobufs, and it is the one to narrow
> first: taking all of the official `.proto` files generates far more code than a
> messaging client needs. ARCHITECTURE §9 already scopes v1 to one PSK channel,
> text, and a node list — generate only those messages.

### 6.4 Retracted: the 43 KB of SPIFFS does not exist

An earlier revision of this section claimed `libspiffs` cost **43.1 KB** of the
image, read from the linker map, and proposed reclaiming it. **That was wrong,
and the method was wrong.**

The map's archive-member list records what the linker *pulled in to consider*,
not what survived. ESP-IDF builds with `-ffunction-sections -Wl,--gc-sections`,
and checking the actual ELF settles it:

```
$ riscv32-esp-elf-nm build/aether.elf | grep -ci spiffs
0
```

**Zero SPIFFS symbols reach the binary.** The vendored driver does have an
unused `TDisplayP4Driver::InitSpiffs()` and does list `spiffs` in its REQUIRES,
but nothing calls it, so the linker discards the lot. There is nothing to
remove.

The lesson generalises to the rest of this document: **map-derived sizes are an
upper bound, not a measurement.** The font figures elsewhere here survive that
test — those symbols are present in the ELF and the 99.8 KB saving was measured
as a binary-size delta, not read off the map — but any future number taken from
the map should be confirmed against the ELF before it is acted on.

---

## 7. What the C6 can actually do, and what we should use it for

The co-processor has been discussed here as "the Wi-Fi/Remote ID chip". It is
three radios, and one of them has never been mentioned in any document in this
repository.

### 7.0 A correction first: there is no classic Bluetooth

ROADMAP Phase 5 says the alternative mode is "normal **Wi-Fi + BT**", and
ARCHITECTURE §8.1 promises "**BT peripherals**". The ESP32-C6 has **Bluetooth
5.3 LE only — no BR/EDR**. That rules out, permanently and at the silicon:

- A2DP — no Bluetooth headphones or speakers
- HFP — no headsets
- classic HID — no classic Bluetooth keyboard or mouse
- SPP — no classic serial port profile

Anything Bluetooth on this device is **BLE**, and both documents should say so
before someone plans a feature on the promise.

### 7.1 The three radios

| Radio | What the C6 has | Notes for this board |
|---|---|---|
| **Wi-Fi** | 802.11ax (Wi-Fi 6), **2.4 GHz only** | no 5 GHz — the C5 on the AIR is the dual-band part |
| **Bluetooth** | **BLE 5.3** — 2 Mbps PHY, Coded PHY (long range), extended advertising | no classic BT, see §7.0 |
| **802.15.4** | native radio for **Thread / Zigbee / Matter-over-Thread** | shares the 2.4 GHz front end with Wi-Fi; they contend |

The one-radio-at-a-time constraint from ARCHITECTURE §8.1 still governs: 802.15.4
is a **third contender for the same slot**, not a free extra.

That is a payoff of the single-firmware decision in §1, though. A third mode is
another branch selected at boot over the link — no new partition, no new image,
no new flashing story. **Which is why the cost was underestimated here:** what
this measures is how cheap the mode is to *add*, and §8.3 is about how expensive
it is to *be in*.

### 7.2 What each is worth on *this* device

The question is not what the chip supports but what a **handheld RF field tool
with a screen, a GPS, LoRa and a Flipper-style accessory** would do with it.

#### Wi-Fi — the reason Normal mode exists

| Use | Verdict |
|---|---|
| Internet for **online map tiles** and Phase 4 prefetch | the headline |
| **OTA updates** (§4) | now has a concrete design |
| **NTP** time sync | the RTC drifts; the GNSS needs sky |
| Wi-Fi **scanning / survey** — SSIDs, channels, RSSI, security | cheap: the driver is already there in Normal mode, and it fits the tool identity |

#### BLE — mostly already paid for

The Remote ID sniffer **already needs BLE extended scanning** (legacy
advertising and Coded PHY, per ARCHITECTURE §8). The scanning infrastructure is
therefore not a new cost, only a new UI:

| Use | Verdict |
|---|---|
| **Remote ID over BLE** | not optional — it is one of the four RID transports |
| **BLE scanner** — advertisements, RSSI, manufacturer data, name | near-free given the above; strongly on-brand |
| **Unwanted-tracker detection** — AirTag / SmartTag / Tile following you | a genuinely useful, privacy-positive feature built on the same scan |
| BLE **GATT peripheral** so a phone app talks to the device | needs a phone app written; large scope, unclear payoff |
| BLE **HID host** (keyboard/mouse) | the device already has a physical keyboard accessory over I²C |
| Exposing a **Meshtastic BLE interface** so a phone drives our node | building a product for someone else's app |

#### 802.15.4 — the overlooked one

| Use | Verdict |
|---|---|
| **Zigbee / Thread sniffer** — promiscuous capture, channel scan, PAN and device list | called the standout here, and **decided against** — §8.3. It sits beside CC1101 and nRF24 as a third band of the same tool, and it is the only one of the three that cannot listen while the device is listening for aircraft |
| **Matter controller** — commission and drive smart-home devices | enormous: the Matter stack, certificates, commissioning flows, fabric management, and Thread *and* Wi-Fi at once. Not a feature, a product |
| **Thread border router** | a border router is stationary mains-powered infrastructure. A battery handheld is the wrong shape |
| Zigbee end device / coordinator | niche; no story for why this device joins someone's Zigbee network |

### 7.3 The proposal

Three buckets, for a decision rather than a plan:

**Adopt now — Phase 5 as scoped**

- **Wi-Fi**: internet for tiles, OTA, NTP. This is what Normal mode is for.
- **BLE reception as part of Remote ID.** Not a choice — a RID transport.

**Future, and cheap because the groundwork is already there**

> §8 sharpens this: the first two are not future *modes* at all. They receive
> exactly what the Remote ID sniffer already receives and keep what it discards,
> so they run **concurrently with Remote ID** rather than instead of it.

- **BLE scanner + unwanted-tracker detection.** Reuses the extended scanning the
  RID sniffer needs; the marginal cost is an app and a strings table.
- **Wi-Fi survey.** Same argument on the other radio.
- ~~**802.15.4 sniffer** as a *third mode*.~~ **Not built, decided 2026-09-04.**
  The argument below was that it "most enlarges what the device is" and that a
  mode is cheap to add. The first half is true and the second is the mistake:
  what is expensive is not adding the mode, it is *being in* it. §8.3 works out
  why — see there.

**Reject**

- **Classic Bluetooth anything.** Not supported by the silicon (§7.0).
- **Thread border router.** Wrong device shape.
- **Matter controller.** Out of scale for this project; revisit only if the
  device's purpose changes.
- **BLE GATT peripheral / phone companion app.** Not until there is a reason a
  phone should be involved at all — this device is deliberately standalone.

> The three "future" items share a property worth stating: each is a **read-only
> receiver**. They observe and display, which is what this device is for, and
> they avoid the certification, pairing and state-management weight that comes
> with transmitting or joining networks.

### 7.4 What this changes in the documents

- **ARCHITECTURE §8.1** and **ROADMAP Phase 5**: "Wi-Fi + BT" → "Wi-Fi + BLE",
  and drop "BT peripherals".
- **ARCHITECTURE §8**: note that the C6's 802.15.4 radio exists and is a
  candidate third mode, so the mode selector is not designed as a boolean. *(The
  radio still exists and the selector is still an enumeration; the candidate is
  now `QUIET` rather than 802.15.4 — §8.3.)*
- **ROADMAP backlog**: add the BLE scanner, tracker detection and Wi-Fi survey,
  with this section as the rationale. *(All three built. The 802.15.4 sniffer
  was on this list and has been decided against rather than deferred — §8.3.)*

---

## 8. The BLE scanner and Wi-Fi survey are not modes — they are filters

§7.3 filed "BLE scanner", "unwanted-tracker detection" and "Wi-Fi survey" under
*future features*. That undersells them, and the reason is worth spelling out
because it changes what they cost.

### 8.1 They listen to exactly what Remote ID already listens to

ARCHITECTURE §8 states what the sniffer firmware does:

> Wi-Fi promiscuous (Beacon + NAN) and BLE ext-scan (legacy + Coded PHY),
> extracts the OpenDroneID *container* bytes and forwards them over `rid_link`.

Line up what each feature needs against that:

| Feature | What it must receive | Already received by the RID sniffer? |
|---|---|---|
| Remote ID over BLE | advertisements carrying ASTM service data | — |
| **BLE scanner** | **all** advertisements: address, RSSI, name, manufacturer data | **yes.** The radio already receives every advertisement; the sniffer discards the ones without ODID |
| **Tracker detection** | the same advertisements, watched over time for one that follows you | **yes**, same stream |
| Remote ID over Wi-Fi | Beacon frames with the ODID vendor IE, and NAN action frames | — |
| **Wi-Fi survey** | Beacon frames: SSID, channel, RSSI, security | **yes.** A survey *is* a Beacon reader, and Beacons are already being captured and parsed |

**Nothing new is received.** The radio work, the channel hopping and the scan
windows are identical; what differs is which packets survive the filter. A BLE
advertisement without ASTM service data is currently dropped on the floor — the
scanner keeps it. A Beacon without the ODID IE is dropped — the survey keeps it.

So these are not a fourth and fifth *mode* competing for the radio. They are
**additional views on a stream the device is already paying for**, and they can
run **with Remote ID active**, at the same time, which is the question that
prompted this section.

### 8.1c Measured: one stream, yes — but not at the same instant

§8.1 is right that nothing new is received and wrong about *when*. The two ears
cannot listen together. There is one 2.4 GHz path on the co-processor, and with
a BLE scan running the coexistence arbiter gives a promiscuous Wi-Fi receiver
**nothing at all**.

Measured on the board, because the firmware's own counters had never separated
the two and one pair of numbers cannot tell a deaf radio from a strict filter:

| | Wi-Fi frames handed to the callback | networks found |
|---|---|---|
| BLE observer scanning | **0** in 25 s | 0 |
| same firmware, BLE scan cancelled | ~20 per second | 21 |
| BLE scan restarted | frame counter freezes on the spot | — |

Halving the BLE scan window changed nothing, so it is not a matter of duty
cycle: what the arbiter reacts to is that a scan is running at all. ESP-IDF's
coexistence guide says as much in passing — the time-slice scheme is chosen by
the *Wi-Fi* status, and in `IDLE` status "RF module is controlled by Bluetooth
module". Promiscuous capture is never anything but idle, because it never
associates. The same guide's support table rates Wi-Fi Sniffer RX beside BLE
Scan as `C1`, "supported but the performance is unstable", which turns out to
mean this.

So the co-processor **takes turns**: six seconds of BLE, four of Wi-Fi, and the
tables on both sides outlive a turn by a wide margin (the P4 ages devices out at
30 s and networks at 60 s), so nothing disappears from a screen between them.
The dedupe tables and the Wi-Fi hop index survive a handover — a turn that reset
them would re-forward the whole street twice a period, which is the flood §8.2
exists to prevent, produced by the sharing that was supposed to be free.

Which ears run at all is the P4's to say, and `RID_LINK_MSG_MODE_SET` carries a
`RID_LINK_RADIO_*` mask for it. That is what makes the toggles mean something
physical rather than decorative: Remote ID wants **both** ears, because an
aircraft broadcasts over BLE *or* over a Wi-Fi Beacon and that is not the user's
choice to make; Bluetooth alone wants one; Wi-Fi alone wants the other, and gets
the whole radio rather than four seconds in ten of it.

### 8.1b Built: the co-processor forwards raw advertisements, it does not extract

ARCHITECTURE §8 has the sniffer "extract the OpenDroneID container bytes and
forward them". Held against §8.1's own table, that costs more than it saves.
The P4 feeds one raw advertisement to **both** `odid_from_ble_ad()` for the
aircraft table and `ble_adv_parse()` for the device table — `svc_scan.c` does
exactly this today against the host feed. Extracting on the co-processor would
mean sending the same advertisement twice, and would put a second copy of a
host-tested parser on the chip that is hardest to test and slowest to reflash.

So `RID_LINK_MSG_BLE_OBS` carries address, RSSI, flags and the advertisement
bytes as heard, and the P4 decides what they were. The co-processor keeps the
job §8.2 gives it — deduplication — and that job turns out to need no parsing
at all: forward when the payload **changes**, or when the repeat interval lets
it through. A drone re-broadcasting a new position changes on every message and
flows; a shop beacon repeating itself is dropped after the first. Measured on
the bench: 59 forwarded against 702 discarded in ten seconds.

ODID over Wi-Fi still arrives as `RID_LINK_MSG_ODID`. A Beacon is not an
advertisement and there is no second consumer for the rest of it.

### 8.2 What it does cost

This section read "and it is not the radio", and listed three costs "none of
them contention". §8.1c measured the contention: it is real, it is total, and it
is the first cost, not an absent one.

0. **The radio itself.** The two ears take turns, so each gets a share rather
   than all of it. Measured: Wi-Fi capture sees about 44% of its solo frame rate
   on a 40% share, and finds 19–20 networks against 21 with the band to itself.
   BLE was not measurably worse off. The cost is real and small; the claim that
   there was none was neither.

Then three more, which are what this section originally had right:

1. **Link bandwidth.** In a busy street the ODID matches are a trickle and the
   raw advertisement rate is a flood. Forwarding everything would swamp
   `rid_link`. The C6 must **deduplicate and aggregate before sending**: one
   record per device address, updated on change, rate-limited — not a firehose
   of frames. That is a design constraint on the link protocol, and it should be
   designed in from the start rather than discovered.
2. **C6 RAM.** Device tables live on the sniffer side to do that deduplication.
   Bounded tables with LRU eviction, the same shape as `aircraft_store`.
3. **P4 storage and UI.** Another list, another detail view; the `os_list`
   paging that Files and the Gallery already use handles the size.

### 8.3 Where the free lunch ends: 802.15.4 — and why it is not being built

The concurrency argument above does **not** extend to the third radio. Wi-Fi and
BLE share a 2.4 GHz front end and the C6 arbitrates between them — that is
ordinary and already happening. 802.15.4 is a **separate protocol on the same
front end**, and running it alongside Wi-Fi promiscuous capture means time-
slicing the antenna between two unrelated jobs. Both degrade: the sniffer misses
frames while the radio is on a Zigbee channel, and vice versa.

So the split is:

- **BLE scanner, tracker detection, Wi-Fi survey** — concurrent with Remote ID,
  because they are the same reception filtered differently.
- **802.15.4 sniffing** — a genuine third **mode**, mutually exclusive with the
  other two, selected the same way (§1.1).

> **DECIDED AGAINST, 2026-09-04.** Everything above stands as analysis; what it
> was missing is what the exclusivity actually costs *this* device.
>
> §8.1c later measured the same front end from the other side: BLE and Wi-Fi
> already cannot listen at once, so the co-processor takes turns between them
> and each ear is already giving up part of its share. 802.15.4 would not be a
> third ear in that rotation — it is mutually exclusive with the whole of it.
> Every minute in that mode is a minute this device is not listening for
> aircraft, which is the one thing it is for.
>
> Nobody asked for Thread or Zigbee, and a capture nobody asked for does not buy
> its way past that. `RID_LINK_MODE_154` is gone. The wire value survives as
> `RID_LINK_MODE_QUIET`, which is what `coproc_update()` had been using it for
> anyway — stand every radio down before pushing an image.

### 8.4 And yes: BLE here is only ever a receiver

Every BLE use proposed in §7 — Remote ID reception, the scanner, tracker
detection — is **passive scanning**. The device never advertises, never
connects, never pairs, never becomes a peripheral.

That is deliberate and worth keeping as a rule rather than an accident:

- nothing to pair, so no bonding database, no pairing UI, no key storage;
- nothing transmitted, so no BLE qualification questions;
- the device is invisible to what it observes, which is what a survey tool
  should be.

The one proposal that would have broken it — a GATT peripheral for a phone
companion app — is rejected in §7.3, and this is a second reason to keep it
rejected.

### 8.5 What this changes

- These three stop being "future modes" and become **apps on the existing
  sniffer stream**, which makes them far cheaper than §7.3 implied.
- The `rid_link` protocol needs **message types for non-RID observations** from
  the start, and a **dedupe/rate-limit policy on the C6 side**. Retrofitting
  either into a shipped protocol is the expensive version.
- The mode selector stays a small enumeration, not a boolean and not one mode
  per feature. It is `RID+scan` and `QUIET`; the third entry this line used to
  name was `802.15.4`, and §8.3 records why it is not being built.

---

## 9. How many apps, and which

§8 established that Remote ID, BLE scanning and Wi-Fi survey are one reception
filtered three ways. That is an *implementation* fact. It does not automatically
mean one app, or three — so this section asks the UI question separately.

### 9.1 The test used

This OS already has a shape for each answer, and the question is which one a
feature fits:

| Shape | When it applies | Precedent here |
|---|---|---|
| **Its own app** | a distinct purpose, its own mental model, worth a Home tile | Compass, Maps, Alarms |
| **A tab inside an app** | same mental model and same UI shape as its neighbour | GPS Info already uses `lv_tabview` |
| **A service + notification** | it must work with the app closed, and mostly wants to *tell* you something | `svc_alarms`, `svc_timer` |

Note the third is not an alternative to the first two — Alarms is a service
*and* an app. The question is whether the screen is where the value is.

### 9.2 Remote ID: its own app, as planned

Not a tab on anything. It has:

- a different subject — **aircraft**, not devices: an operator ID, a position, a
  velocity, a track over time;
- a **map overlay**, which nothing else here produces;
- **regulatory meaning**, which is why the device has the feature at all;
- **notifications** on a new aircraft, so it needs a service anyway.

`svc_rid` + `app_remoteid`, exactly as ARCHITECTURE §8 already scopes it.

### 9.3 BLE and Wi-Fi: **one** app, two tabs

Both answer the same question — *what is transmitting around me?* — and both
render the same way: a live list sorted by signal, with a detail view.

| | BLE tab | Wi-Fi tab |
|---|---|---|
| row | name or address, RSSI, last seen | SSID, channel, RSSI, security |
| detail | address, address type, manufacturer data, services, PHY | BSSID, channel, band, security, vendor |
| sort | signal, or last seen | signal, or channel |

Two apps whose rows differ only in which four fields they show would be two
tiles teaching the same interaction twice. `lv_tabview` is already in the tree
(GPS Info), the paged `os_list` already handles a list that grows without bound,
and one app means one strings table in six languages instead of two.

**Proposal: `app_scan`** — one tile, two tabs. It is the RF-tool counterpart to
what Maps is for navigation.

> A third tab is where an **802.15.4 sniffer** would have landed, and the reason
> it does not is the asymmetry this paragraph identified: selecting it would
> *switch the C6's mode* and therefore stop Remote ID. Written here as a UI
> problem — "the UI has to say so rather than silently trading one for the
> other" — it turned out to be the decision itself. §8.3 has it.

### 9.4 Tracker detection: a **service**, surfaced in the BLE tab

This is the one that looks like an app and is not.

What it actually does is watch, for a long time, while you go about your day,
and then **tell you something**. The screen is not where the value is — the
notification is. Making it an app would mean the feature only works while you
are staring at it, which is precisely when you do not need it.

It also needs something no other scanner does: **the GNSS fix**. "This address
has been near me for forty minutes" is weak; "…and I have moved three
kilometres in that time" is the actual signal. That correlation belongs in a
service that runs regardless of what is on screen.

So: `svc_trackers`, with

- a **toggle in Settings** (it is a background radio watch — the user must be
  able to switch it off, exactly like the GPS toggle);
- a **notification** when something has followed you, through `os_notify`;
- **suspects flagged in `app_scan`'s BLE tab**, so the list you already have
  gains a marker rather than a new screen growing beside it.

> **Honest limitation to write into the UI, not discover:** modern trackers
> rotate their Bluetooth address. Apple's separated-mode AirTags rotate slowly
> enough to be caught this way, but a tracker that rotates every few minutes will
> not be, and a detector that implies otherwise is worse than none. The same
> sentence-on-screen rule as the Alarms "only while powered on" banner applies.

### 9.5 The answer

**Two new apps and two new services**, not four apps:

| | Kind | Why |
|---|---|---|
| `app_remoteid` | app + `svc_rid` | distinct subject, map overlay, notifications |
| `app_scan` | app, two tabs (BLE, Wi-Fi) | same question, same UI shape, one tile |
| tracker detection | **`svc_trackers`** + Settings toggle + notification + a flag in the BLE tab | the value is the alert, not a screen |
| 802.15.4 | **not being built** — the mode is exclusive with listening for aircraft | §8.3 |

Home goes from 17 tiles to 19. That no longer forces a regrouping the way it
did when Alarms landed, because **B4 shipped**: the order is a stored
permutation and anyone who dislikes where they fall can drag them.

### 9.6 What this implies for the layers below

- `svc_rid` should not be *only* RID. The stream carries BLE advertisements,
  Beacons and ODID containers; the natural shape is one link consumer that fans
  out to `aircraft_store`, a device table and a network table. Deciding that now
  costs nothing; retrofitting it once `svc_rid` exists costs a rewrite.
- `rid_link` needs the non-RID message types from the start (§8.5).
- The C6 needs the dedupe/rate-limit policy from the start (§8.2), because the
  P4 cannot fix a firehose after the fact.

---

## 10. Re-analysis: the apps once the requirements are the real ones

§9 concluded "one app, two tabs" from a sketch of a device list and a network
list. The requirements are now specific — continuous telemetry, EMA-smoothed
RSSI, distance estimation, manufacturer-data parsing, a channel-overlap graph, a
signal-over-time graph, channel rating, HT/VHT width and full security detection
— and that conclusion no longer survives them. **A Wi-Fi analyser is on its own a
four-view app.** Bolting a BLE analyser onto it as a fifth and sixth tab would be
the same mistake §9 was trying to avoid, in the other direction.

This section supersedes §9.3 and §9.5.

### 10.1 What the hardware can and cannot deliver

Before designing screens, what the C6 can actually see. Two of the requested
features are partly out of reach, and it is better to know now:

| Requirement | Deliverable on the base board? |
|---|---|
| Open / WEP / WPA / WPA2 / WPA3 detection | **Yes, fully.** `wifi_auth_mode_t` already distinguishes OPEN, WEP, WPA_PSK, WPA2_PSK, WPA_WPA2, WPA3_PSK, WPA2_WPA3, OWE and five Enterprise variants |
| Channel, RSSI, SSID, BSSID | yes |
| PHY: 11b / g / n / ac / ax | yes — `wifi_ap_record_t` carries a flag per mode |
| **HT40** (40 MHz) | yes — the `second` field gives the secondary channel above/below |
| **80 / 160 / 320 MHz** | **No — and not for a software reason.** Those widths exist only in 5 GHz and 6 GHz, and **the C6 is 2.4 GHz only.** The struct has `bandwidth` and `vht_ch_freq1/2` fields, but nothing on this board can ever tune to a band where they are non-trivial. 320 MHz is Wi-Fi 7 in 6 GHz — further still |
| A 5 GHz channel graph | **No**, same reason. The reference screenshots show 2.4 GHz for a reason |
| Vendor name from BSSID ("NETGEAR", "ASUSTEK") | yes, but it needs an **OUI database** — see §10.4 |

> **The AIR changes this.** Its C5 is the dual-band part (2.4/5 GHz), so 80 and
> 160 MHz become observable there. The app should therefore be written against a
> capability the service reports, not against an assumption — and the base board
> should say "2.4 GHz" on screen rather than implying the band list is complete.

### 10.2 Three apps, not two

| App | Views | Why it is not a tab of something else |
|---|---|---|
| `app_remoteid` | list, detail, map overlay | aircraft, not devices; regulatory purpose; notifications |
| **`app_ble`** | list (sortable), detail | continuous telemetry per device, identification, manufacturer parsing |
| **`app_wifi`** | **AP list · channel graph · time graph · channel rating** | four genuinely different visualisations of one dataset |

Home goes from 17 tiles to 20. B4 makes that a non-event.

#### `app_ble` — what each screen holds

- **List:** name or address, an identification badge (AirPods, AirTag, Tile,
  Eddystone, iBeacon…), EMA-smoothed RSSI, estimated distance, last seen.
  Sortable by **signal / name / last seen**, as asked.
- **Detail:** address and address type (public vs random — which is what makes
  tracker detection hard, §9.4), advertising interval, PHY (1M / 2M / Coded),
  connectable or advertising-only, service UUIDs, service data, and the decoded
  manufacturer payload.
- **Tracker suspects** stay a flag on the list row, fed by `svc_trackers` (§9.4
  is unchanged).

#### `app_wifi` — the four views, and which want landscape

- **AP list** — SSID, BSSID, channel, width, security, vendor, RSSI. Portrait.
- **Channel graph** — the overlapping-parabola view. **Wants landscape**: it is
  13 channels across an axis, and 540 px of width squeezes it badly.
- **Time graph** — RSSI per AP over a rolling window. **Wants landscape** for the
  same reason.
- **Channel rating** — which channel is least crowded, ranked. Portrait: it is a
  list, and it is the view that turns the other three into an answer.

> This is the first screen in the project that genuinely *prefers* landscape.
> APP-PATTERN §5 requires every screen to *work* in both, which stands — but
> these two should invite the rotation rather than merely survive it.

### 10.3 The maths belongs in a host-tested component

EMA smoothing, the log-distance path-loss model, channel overlap weighting and
the channel rating are **pure arithmetic on numbers**, exactly like
`alarm_sched`, `conv_engine` and `cal_dates`. They should live in a
`scan_metrics` component with host tests, not inside an app:

- `ema(prev, sample, alpha)` — trivial, and trivial to get wrong at the first
  sample (seed with the reading, do not seed with zero, or every device appears
  at −100 dBm for a second);
- `distance_m(rssi, tx_power_at_1m, path_loss_exponent)` — the log-distance
  model. Testable against hand-computed values;
- `channel_rating(aps, channel)` — overlap-weighted crowding. The reference apps
  weight adjacent channels by how much they overlap, which is a table plus a sum,
  and is exactly the kind of thing that ships subtly wrong.

> **Say what the distance is.** Log-distance RSSI ranging is an *estimate* with
> error measured in metres, not centimetres: reflections, bodies and orientation
> move it. The UI should show it as approximate — the same
> honest-limitation-on-screen rule as the Alarms banner and the tracker caveat.

### 10.4 The databases are data, not code

Two lookup tables are needed, and they have very different weights:

| Table | Entries | As flash | Verdict |
|---|---|---|---|
| Bluetooth SIG company identifiers | ~3,600 | ~80 KB | borderline |
| IEEE OUI → vendor (for BSSIDs) | ~35,000 | **~1 MB** | **impossible in flash** |

The OUI list alone would eat a quarter of the 4 MB app slot §6.3 just sized. But
this project now has somewhere for exactly this: **`storage`, the 7.81 MB
LittleFS partition**, with an atomic writer already proven by Alarms.

Both tables should be **files**, not arrays:

- they are **data that changes** — new vendors appear monthly — and a file can be
  refreshed by the update mechanism in §4 **without a firmware rebuild**;
- a missing file degrades gracefully: the app shows the raw address, which is
  what it would show anyway for an unknown vendor;
- the same argument already settled the C6 image in §6.2.

Format should be a **sorted binary table with a fixed-size index**, so a lookup
is a binary search over a file rather than a parse — 35,000 entries is too many
to hold in RAM on a device also holding decoded map tiles.

> **Apple Continuity, Swift Pair, Fast Pair and Tuya parsing is
> reverse-engineered**, not documented by the vendors. It works, it is what every
> BLE analyser does, and it will occasionally be wrong or go stale. Worth a line
> in the code rather than a surprise later.

### 10.5 Settings reuses the service, not the app

The user's instinct is right and it points at the layering:

**`svc_scan` owns the network table; Settings and `app_wifi` are two readers of
it.** The Wi-Fi setup flow (ROADMAP Phase 5: "scan list, password entry, saved
credentials, reconnect, forget") needs exactly the SSID/RSSI/security list that
`app_wifi`'s AP view renders, and it must not scan independently.

There is one wrinkle worth designing around rather than discovering:

| | Sniffer mode (Remote ID on) | Normal mode (Wi-Fi on) |
|---|---|---|
| where AP data comes from | promiscuous Beacon capture on the C6 | `esp_wifi_scan` through esp-hosted |
| `app_wifi` works? | **yes** — this is §8's free lunch | yes |
| Settings can *connect*? | **no** — there is no station in this mode | yes |

So `app_wifi` is available in both modes, and Settings' Wi-Fi page must say
**why** it cannot connect while Remote ID is active rather than showing a dead
list. Same class of on-screen honesty as everywhere else in this OS.

The free lunch is not free of the radio — see §8.1c — but it is still lunch: in
sniffer mode the survey is fed by the same turns Remote ID is already taking
over Wi-Fi Beacons. What it must NOT be is gated on the Wi-Fi toggle. That
toggle means the station, and switching Remote ID on switches it off, so gating
the survey on it made the two mutually exclusive in the one place the hardware
does not require it: the Wi-Fi app opened (its `needs_radio` accepts either
radio) and stayed permanently empty.

### 10.6 Revised answer

**Three apps, two services, one host-tested maths component, two data files:**

| | Kind |
|---|---|
| `app_remoteid` | app |
| `app_ble` | app |
| `app_wifi` | app, four views |
| `svc_scan` | service — one link consumer, three tables (aircraft, devices, networks) |
| `svc_trackers` | service — background watch, notification, flag in `app_ble` |
| `scan_metrics` | pure C, host-tested: EMA, distance, channel rating |
| OUI + SIG company tables | files in `storage`, refreshable by update |

The consequence flagged in §9.6 gets stronger, not weaker: **`svc_rid` must be
born as `svc_scan`** — a link consumer that fans out — because three apps and
Settings now read from it. Building it RID-first and retrofitting is the
expensive path, and it is now expensive in four places.

---

## 11. GATT extraction: feasible, but it stops being a scanner

Asked before deciding, which is the right order — because this is not "more of
§10". It changes a property the whole design rests on.

### 11.1 Mechanically: yes, and less work than it looks

Every piece is already in ESP-IDF 5.5.4, verified rather than assumed:

- **`ble_gattc_read()`, `ble_gattc_disc_all_svcs()`, `peer_disc_all()`** — the
  NimBLE GATT client. `examples/bluetooth/nimble/blecent` is *exactly* this flow:
  connect, walk the tree, read a characteristic;
- **The Device Information Service constants are literally the field list quoted
  in the requirement** — `ble_svc_dis.h` defines `MODEL_NUMBER` (0x2A24),
  `SERIAL_NUMBER` (0x2A25), `FIRMWARE_REVISION` (0x2A26), `HARDWARE_REVISION`
  (0x2A27), `MANUFACTURER_NAME` (0x2A29), `SYSTEM_ID` (0x2A23) and `PNP_ID`
  (0x2A50);
- **Battery** is `ble_svc_bas.h`: service 0x180F, characteristic 0x2A19.

So "read model, firmware, hardware, serial and battery level" is not research.
It is a connect, a discovery walk, and seven reads.

### 11.2 But it is a *transmitter*, and that breaks §8's free lunch

The observation that started §8 was correct and important: **BLE is always a
receiver**, so the scanner keeps what the Remote ID sniffer already discards and
costs nothing. **GATT is not that.** A connection means transmitting: the radio
leaves the sniffer's channel-hopping schedule, negotiates, and then must honour a
connection interval for as long as it is held.

| | BLE scan (§10) | GATT extraction |
|---|---|---|
| radio role | receive only | **transmit + receive** |
| runs beside Remote ID? | **yes, free** (§8) | **no — the sniffer stops** |
| touches other people's kit? | no | **yes, actively** |
| needs the link to be bidirectional? | no | **yes** |

> **The headline cost is not code, it is that Remote ID goes deaf while a
> connection is open.** For a feature whose purpose is airspace awareness, that
> means GATT can never be automatic and never be a background sweep.

### 11.3 Where the host runs — and §6 already answered it

Verified: **the P4 has no Bluetooth hardware at all** (`soc_caps.h` for esp32p4
defines neither `SOC_BT_SUPPORTED` nor `SOC_BLE_SUPPORTED`; the C6 has BLE 5.0+,
`SOC_ESP_NIMBLE_CONTROLLER`, and no classic BT). So the controller is on the C6.
The *host* has a choice, and it is not a wash:

| | NimBLE host **on the C6** | Controller on C6, **host on the P4** over HCI |
|---|---|---|
| C6 flash | host + client, against a **1.875 MB** slot (§6.1) | ~nothing — VHCI bridge only |
| C6 RAM | host + connection state, against **512 KB** already holding sniffer buffers | ~nothing |
| P4 cost | none | host, against a **4 MB** slot and **32 MB PSRAM** |
| link traffic | parsed results | raw HCI packets, both directions |

**`esp_vhci_host_send_packet()` / `esp_vhci_host_register_callback()` exist on the
C6**, so the bridge is a supported path, not a hack — it is how esp-hosted
carries BLE. And §6 established the C6 is the scarce side and the P4 is not.
**Host on the P4** therefore looks right: it spends the resource we have.

It also means the GATT client is **P4 C code we can host-test the parsers of**,
rather than C6 firmware we can only debug over a link.

### 11.4 What it actually adds — the example, before deciding

A Xiaomi thermometer, the kind that sits in a hallway. What §10 alone shows:

```
4C:65:A8:D0:13:9F            −67 dBm    ≈ 5 m
  service data 0xFE95 …                 (Xiaomi Inc.)
```

You know it is Xiaomi-ish and roughly five metres away. After a GATT walk:

```
Manufacturer   Xiaomi Inc.          Battery   43 %
Model          LYWSD03MMC           Firmware  1.0.0_0130
Hardware       B1.4                 PnP ID    vid 0x038F pid 0x0001

Services  0x1800 Generic Access · 0x180A Device Information
          0x180F Battery · 0xEBE0 (vendor) temperature/humidity, notify
```

That is the difference between *"something Xiaomi is nearby"* and *"that is the
hallway thermometer, on stock firmware, and its battery is going"*.

### 11.5 The honest half: the headline devices will refuse

This is the part worth knowing before deciding, because it cuts against the
devices named in §10's own identification list:

| Device | Will a GATT walk work? |
|---|---|
| **AirPods (any generation)** | **No.** In an ear they are *in a connection* and no longer connectable; in the case, Apple exposes nothing useful to an unpaired stranger |
| **Apple Watch, HomePod, Apple TV** | **No.** Continuity advertisements are all you ever get |
| **AirTag** | Connects, but the interesting surface is behind authentication |
| **Anything paired and in use** | **No** — most peripherals are single-link and stop advertising as connectable |
| **Anything demanding bonding** | Reads return "insufficient authentication", and pairing someone else's device is not something this app should do |
| Idle sensors: thermometers, hygrometers, plant/BBQ probes, RuuviTag, Govee, Inkbird | **Yes** |
| Fitness bands away from their phone | usually yes |
| Smart bulbs/plugs before setup (Tuya especially) | **Yes**, and chatty |
| Beacons, asset tags | yes |
| **Dev boards and your own firmware** | **Yes — and this is the real use** |

So GATT does **not** make the identification in §10 better for the devices that
identification is *for*. Those are all identified from advertisements, which is
exactly why the manufacturer-data parsers exist.

### 11.6 Two products are hiding in one requirement

**(a) A developer's BLE tool** — nRF Connect, on the wrist, no phone. Walk your
own peripheral's service tree, confirm the DIS strings you flashed, watch a
notify characteristic. For a handheld built by someone writing firmware, this is
a genuinely strong fit, and it is the use that survives §11.5 intact.

**(b) An identification enhancer** — "connect to everything nearby to label it
better". This one **mostly does not work** (§11.5), stops Remote ID while it runs
(§11.2), and is the intrusive version: a new central connecting can drop a
device's existing link, so a bulk sweep would actively interrupt strangers'
headphones and watches.

> **Recommendation: build (a), refuse (b).** One device, chosen deliberately,
> one connection at a time, an explicit action on the detail screen — never a
> sweep, never automatic, never on a timer. Say on screen that connecting is an
> active interaction and that Remote ID pauses. Same on-screen-honesty rule as
> the Alarms banner, the tracker caveat and the distance estimate.

### 11.7 Verdict and what it costs

**Feasible: yes. Adopt: future, not now** — but with one thing reserved today.

| | |
|---|---|
| **Adopt now** | nothing — §10 ships without it |
| **Reserve now** | the **link must have a request/response class**, not only C6→P4 telemetry. This is the §9.6 lesson a third time: cheap to design in, expensive to retrofit |
| **Future** | the GATT client itself, as an explicit action inside `app_ble` |
| **Reject** | bulk/automatic connection sweeps (§11.6b) |

Three things must be **measured on real hardware**, not estimated — the size
claims in this document have been wrong before when read indirectly (§6.4):

1. NimBLE host flash and RAM wherever it lands, against §6.1's budgets;
2. whether HCI-over-link latency keeps a connection stable at the intervals real
   peripherals request;
3. how fast the sniffer recovers after a connection closes — because that gap is
   the actual price of the feature.

### 11.8 Where the boundary actually is (the part §11 left ambiguous)

**GATT always requires a connection. There is no partial GATT, no read without a
link.** What makes this confusing is that an advertisement can *name* GATT
services without giving you any of their content — it is a menu, not the food.

There are **three** levels, not two, and only the third is GATT:

| | **Passive scan** | **Active scan** | **Connection** |
|---|---|---|---|
| Does our radio transmit? | **no — pure listening** | yes, a tiny `SCAN_REQ` | yes, continuously |
| What arrives | the ADV payload | + a separate `SCAN_RSP` | the GATT server |
| Budget | **31 bytes** legacy, 251 extended | +31 bytes | no practical limit |
| Remote ID keeps working? | **yes, free (§8)** | mostly — brief transmits | **no (§11.2)** |
| Device knows we exist? | **no** | yes | yes, and may log it |

Verified in the IDF: `BLE_HCI_MAX_ADV_DATA_LEN = 31`,
`BLE_HCI_MAX_EXT_ADV_DATA_LEN = 251`, `passive:1` in `ble_gap_disc_params`, and
`BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP` as a *separate* report type.

> **Refinement to §8's "free lunch":** it is free for **passive** scan.
> Active scan — which is how you usually learn a device's name — transmits.
> Small, but not nothing, and `app_ble` should make passive the default so the
> Remote ID guarantee stays exact.

#### What a decoded advertisement actually contains

Three real payload shapes, decoded field by field:

```
Pulsómetro — 23 of 31 bytes
  len= 2 type=0x01 Flags
  len= 5 type=0x03 Complete 16-bit UUIDs -> 0x180D Heart Rate, 0x180A Device Info
  len=10 type=0x09 Complete Local Name   -> "Polar H10"
  len= 2 type=0x0a TX Power              -> -12 dBm

Termómetro Xiaomi — 25 of 31 bytes
  len= 2 type=0x01 Flags
  len=21 type=0x16 Service Data          -> 0xFE95 MiBeacon + 18 opaque bytes

Dispositivo mudo — 7 of 31 bytes   (what serious kit usually looks like)
  len= 2 type=0x01 Flags
  len= 3 type=0x02 INCOMPLETE UUID list  -> 0x180A Device Info
```

Three things follow, and they are the whole answer:

1. **`0x180A` in the list means "I have a Device Information Service". It does
   not give you one byte of it.** Manufacturer, model, firmware, serial are
   *characteristic values*, and values exist only behind a connection.
2. **Even the menu is unreliable.** The pulsómetro advertises 0x180D and 0x180A
   but *not* 0x180F — yet it has a battery service. That is why AD type **0x02 is
   literally named "incomplete list"**: 31 bytes is not enough, so devices drop
   entries. You cannot even enumerate services honestly without connecting.
3. **Service Data (0x16) is not GATT.** It is a blob the vendor *chose* to
   broadcast. The Xiaomi thermometer broadcasts its temperature because Xiaomi
   decided to; another vendor's thermometer broadcasts nothing at all. **What you
   get for free is entirely the device designer's choice, not a protocol
   guarantee.**

#### The same device, at each level

| | Passive/active scan (no connection) | After connecting (GATT) |
|---|---|---|
| Address | `A0:9E:1A:44:2B:07` | same |
| Name | "Polar H10" *(from SCAN_RSP)* | same |
| RSSI / distance | −67 dBm, ≈5 m | same |
| Services | "0x180D, 0x180A" — **names only** | **0x1800, 0x180D, 0x180A, 0x180F** — the real, complete tree |
| Manufacturer | — | `0x2A29` → "Polar Electro Oy" |
| Model | — | `0x2A24` → "H10" |
| Firmware / Hardware | — | `0x2A26`, `0x2A27` |
| Serial | — | `0x2A25` |
| Battery | — | `0x2A19` → 87 % |
| **Heart rate, live** | — | `0x2A37` **notify** — the actual measurement |

*(The GATT column is illustrative of the shape; the exact strings are whatever
the device reports.)*

**So the honest one-line summary:** without connecting you get identity and
signal; connecting is what turns *"a Polar strap is nearby"* into *"model H10,
firmware 5.x, battery 87 %, and here is the live BPM"*. Whether that trade is
worth stopping Remote ID is exactly the §11.6 decision — and it is why the answer
was "a developer's tool, on one device, deliberately", not a background sweep.

### 11.9 The proposed flow: right shape, wrong scope, wrong trigger

The sequence suggested — *open the app, get the list, connect to the ones with
GATT, read, disconnect, done; then add a polling setting to refresh* — is
**half correct, and the correct half is the half usually got wrong.**

#### What is right, and worth stating plainly

**Connect → walk → read → disconnect immediately** is exactly the correct shape.
The tempting alternative is to hold connections open "so the data stays fresh",
which would pin the radio, drain both batteries and keep Remote ID deaf
indefinitely. Taking the reading and dropping the link is the right instinct.

#### 1. "The ones that have GATT" is not a subset — it is all of them

**Every BLE peripheral has a GATT server.** Generic Access (`0x1800`) is
mandatory in the spec; `ble_svc_gap.h` defines it for exactly that reason. There
is no "has GATT" flag to filter on.

The only filter the advertisement actually offers is **connectable vs not** —
`BLE_HCI_ADV_RPT_EVTYPE_ADV_IND` versus `..._NONCONN_IND`. That excludes pure
beacons and nothing else. So "connect to the ones with GATT" resolves to
**"connect to everything that will let you"**, which in a flat, a café or a
street is a dozen to several dozen devices.

#### 2. The sweep is minutes, not seconds — and we do not control the clock

A connect-walk-read is roughly **37 ATT round trips** for a modest device (five
services, four characteristics each, at the default 23-byte MTU, counting the
"attribute not found" terminators each discovery phase pays). **Each round trip
costs at least one connection interval** — and the connection interval is the
*peripheral's* choice. We may request a faster one; a coin-cell sensor built for
two years of life will refuse.

The legal range is verified, not estimated: `BLE_HCI_CONN_ITVL = 1250 µs`, min
`0x0006`, max `0x0c80` — **7.5 ms to 4 seconds**.

| Peripheral's interval | one device | **sweep of 30** |
|---|---|---|
| 15 ms — aggressive, phone-like | 0.9 s | 0.5 min |
| 50 ms — typical accessory | 2.4 s | 1.2 min |
| 200 ms — low-power sensor | 8.2 s | **4.1 min** |
| 500 ms — coin-cell sensor | 19.8 s | **9.9 min** |
| 4000 ms — the legal maximum | 150 s | **75 min** |

**Remote ID is deaf for that entire duration.** A refresh cycle that blinds the
safety feature for ten minutes is not a refresh cycle, it is an outage.

#### 3. The failures are the slow path, not the fast one

§11.5 established that a large share of nearby devices refuse — already in a
connection, or demanding bonding. **You do not learn this cheaply.** blecent's
own connect timeout is **30 seconds**, and a device that is not connectable
simply never answers. If half of thirty devices refuse, that is **8 minutes of
pure timeout** on top of the table above, for nothing.

#### 4. Polling refreshes data that cannot change

This is the argument that settles it. Look at what a GATT walk actually returns:

| Field | How often does it change? |
|---|---|
| Manufacturer name `0x2A29` | **never** |
| Model number `0x2A24` | **never** |
| Serial number `0x2A25` | **never** |
| Hardware revision `0x2A27` | **never** |
| Firmware revision `0x2A26` | on a firmware update — perhaps once a year |
| PnP ID `0x2A50` | **never** |
| Service tree | only with firmware |
| **Battery level `0x2A19`** | slowly — days to weeks |
| Live values (heart rate `0x2A37`…) | constantly — but these want **notify on a held connection**, which polling is the wrong tool for |

**Everything except battery is immutable for the life of the device.** A polling
interval re-reads, at cost, data that is identical to what is already stored.
The right mechanism is not a timer, it is a **cache**.

#### 5. The cache key problem — and why it works out

The obvious objection to caching is address randomisation: rotate the address and
the key is worthless. But note which devices do which:

| | Rotates its address | Answers a GATT walk |
|---|---|---|
| Phones, Apple accessories, privacy-conscious kit | **yes** | **no** (§11.5) |
| Sensors, dev boards, unconfigured smart-home kit | mostly no — public static | **yes** |

**The cache is valid precisely where GATT works.** The devices that would break
it are the ones that never let you populate it in the first place.

So: a persistent table in `storage`, keyed by address, holding the walk result
and its timestamp. It survives reboots. Opening the detail screen for a
known device shows the cached identity **instantly and with the radio idle** —
which is a better experience than any polling interval could produce.

#### 6. The externality polling creates

Doing this on a timer is materially different from doing it once:

- **Many peripherals are single-link.** A new central connecting can drop the
  existing connection. Once is rude; every five minutes is a sustained denial of
  service against the headphones and watches of everyone nearby.
- **It drains other people's batteries.** A sensor budgeted for two years of
  advertising did not budget for a stranger connecting on a schedule.
- Some devices respond visibly — a beep, an LED, or entering pairing mode.

#### 7. The corrected design

| Step | Proposed | **Correct** |
|---|---|---|
| List | passive scan | ✅ same |
| Which devices | all connectable | **one, chosen by the user** |
| Trigger | automatic on open, then a timer | **explicit tap on the detail screen** |
| Walk → read → disconnect | yes | ✅ **exactly right** |
| Freshness | polling interval | **persistent cache in `storage`; it is immutable data** |
| Battery, the one mutable field | polling | on demand, or offer a refresh when the cached value is stale |
| Live characteristics | — | a deliberate "live" mode holding the connection **while the screen is open**, with Remote ID visibly paused |

> **The honest middle ground**, if a bulk pass is still wanted: an **opt-in
> "identify everything" that runs once** — foreground, progress bar, cancel
> button, Remote ID explicitly paused and shown as paused. In your own workshop
> with your own devices that is entirely reasonable. As a default, or on a timer,
> it is not: it blinds the safety feature for minutes and interferes with other
> people's equipment. Available, opt-in, and honest about what it does.

**So the polling setting should not be built.** What replaces it — a cache plus
an on-demand refresh — is less work, faster on screen, and does not blind Remote
ID or disturb the neighbours.

### 11.10 Final conclusion: the scope of `app_ble`

All 23 screens are drawn to the panel's real metrics (540 × 1168) — one thing
per panel, nothing mixed — and checked: none overflows the panel height, so
nothing drawn here ends up cut off on the board.

**`app_ble` v1 — being built:**

| | Screens | Radio |
|---|---|---|
| List with identification, sorted by signal / name / last seen | 1 | **passive** |
| Sort sheet, filters, empty state | 3 | passive |
| Detail per type: Continuity, tracker, iBeacon, Eddystone, sensor with telemetry, unconfigured smart-home device, silent device, random address | 8 | **passive** |
| Identity cache, scanner settings | 2 | none |
| Tracker alert (`svc_trackers`) | 1 | passive |
| Landscape | — | — |

**Deferred to the developer-tool phase:**

| | Screens | Why not now |
|---|---|---|
| Confirmation, walk, result, full tree, live mode, bonding failure | 6 | it transmits; Remote ID goes deaf; the link needs the request/response class that does not exist yet |
| Opt-in "identify everything" | 1 | same reason, and it only makes sense once the above is done |

**Not being built:** the polling-interval setting. The cache replaces it — GATT
fields are immutable apart from the battery level (§11.9.4).

**Three rules the design enforces on screen**, not merely in the code:

1. **Passive by default.** Active mode is an explicit switch in settings, with
   its cost stated: it emits a `SCAN_REQ`. That keeps §8's guarantee exact
   rather than approximate.
2. **Every field carries its provenance** — advertisement, GATT, cache, or our
   own arithmetic. That distinction took three rounds of analysis to pin down,
   so the interface should not blur it again.
3. **The limitations belong on screen**, not in the documentation: distance is
   an estimate, a tracker that rotates its address quickly is not detected, and
   connecting is an active act that can disturb somebody else's device.

### 11.11 Correction: GATT was tested, and §11.5 overstated the refusals

§11.5 predicted which devices would refuse a GATT walk. That prediction has now
been tested against real devices, from the simulator, using the same
CoreBluetooth bridge that feeds the scanners — and **it was too pessimistic.**

Of 40 advertisers in range, **19 were connectable**. Three were walked; three
answered:

| | What came back |
|---|---|
| An unidentified IoT device | a vendor service leaking `ssid`, a MAC and a provisioning UUID |
| **A robot vacuum** | hostname, software version `p25-705+9.3.6+I3.8.149`, its Wi-Fi MAC, and a full capability JSON — **all unauthenticated** |
| An Apple accessory | connected, exposed `0x180A`, and returned Manufacturer = "Apple Inc." |

The third one is the correction that matters. §11.5 said Apple kit refuses; this
one connected and served its Device Information Service. The narrower true
statement is that **Apple's *interesting* surfaces need pairing** — the identity
that Continuity already broadcasts is not withheld.

**What does NOT change** is everything §11.2 said about the board, because none
of that was ever about macOS: a connection transmits, the C6 leaves the
sniffer's channel-hopping schedule, and Remote ID hears nothing for the
duration. The simulator has a second radio and a mains supply; the handheld has
neither. So GATT stays a deliberate, one-device action there.

**Feasible in the simulator: yes, completely.** CoreBluetooth is a full GATT
client — connect, discover, read, notify — so the seven deferred screens of
§11.10 can be built and *verified against real hardware* without a board, which
is a much better position than designing them blind.

> **One constraint found by testing, which the design has to respect:** two
> `CBCentralManager`s in separate processes do not coexist. With the scan bridge
> running, a second scanner saw **zero** devices; stopping the bridge, it
> immediately saw forty. Scanning and GATT must therefore live in the *same*
> process — which is exactly the shape the C6 will have, where one radio serves
> both. Discovering that now is cheaper than discovering it after the link
> protocol is fixed.

And it forces the thing §11.7 said to reserve: a **request/response message
class** in the link. Building GATT in the bridge makes that shape exist and be
exercised before the C6 firmware depends on it.


## 12. The Remote ID switch, and what it turns off

Settings › Services and the control-centre tile both had a Remote ID toggle from Phase 4.
Neither did anything. Each had its own private copy of the same two NVS accessors, both
wrote `svc/rid_bg`, and **nothing read it** — the scanner ran regardless. The switch was
decoration, which is worse than no switch: it tells the user the receiver is off.

The supervisor those copies were waiting for now exists.

- `os_svc` (new component) owns the preference. It is its own component because os_core
  already depends on os_ctrl, and os_ctrl has to read the flag — putting it in os_core
  would close a dependency cycle.
- **The default is ON.** It is a receive-only safety feature, and a handheld that is
  silently not listening for aircraft is worse than one that says it isn't. This forced a
  real fix: NVS cannot tell "never set" from "set to 0" unless you check the return code,
  which neither old copy did.
- `os_core`'s status tick watches the flag. On a change it starts or stops `svc_scan`, and
  sends you Home if the app you are in depends on it.
- `os_app_t.needs_rid` gates the app the same way `needs_sd` and `needs_gps` already did:
  the launcher tile dims and `os_app_open()` refuses.
- **`svc_scan_stop()` now clears its tables.** Stopping used to only lower a flag, and Maps
  reads the aircraft table directly — so switching the receiver off left drones on the map,
  the one state the toggle exists to prevent.

Verified in the three states that matter, with a two-aircraft feed:

| Stored | Remote ID app | Maps |
|---|---|---|
| nothing (untouched device) | opens, 2 aircraft | — |
| `rid_bg = 0` | **refuses; `showing launcher`** | **0 aircraft** |
| `rid_bg = 1` | opens, 2 aircraft | — |

## 13. Two defects the tooling was hiding

**The firmware had not compiled since libopendroneid was vendored.** Its printf debug dumps
use `%u` for `uint32_t` — correct where that is `unsigned int`, wrong on riscv32 where it is
`long unsigned int` — and IDF builds with `-Werror=format`. Every check run up to this point
was a *simulator* check, a different toolchain that never saw it. `idf.py build` had simply
not been run. The fix downgrades the warning for that one vendored file rather than forking
a dependency that is meant to be updated by copying over it.

**`sim/run.sh` dropped every argument.** It ended `exec ./build/aether_sim` with no `"$@"`,
so `run.sh --shot ...` built, opened the interactive window, and hung until killed — looking
exactly like a check that ran and found nothing. Anything that prints headers and no results
should be suspected of this shape of bug first. The commands are now documented in
docs/SIMULATOR.md §8.

A third, smaller one: `--audit-fonts` cycles all six languages and `os_i18n_set_lang()`
persists, so the sweep left the device in Portuguese. A check must not change your settings;
it now puts the language back.

---

## 14. The radio model the toggles actually enforce

Phase 4 shipped two decorative switches. There are now five, and the rules
between them come from the hardware, not from taste.

| Radio | Chip | Excludes | Airplane mode |
|---|---|---|---|
| Remote ID | C6/C5, **sniffer** | Wi-Fi, Bluetooth | off |
| Wi-Fi (internet) | C6/C5, **hosted** | Remote ID | off |
| Bluetooth (GATT) | C6/C5, **hosted** | Remote ID | off |
| Meshtastic | **LoRa** — SX1262 (V1; LR2021/LR1121 not driven yet), SPI1 | nothing | off (it transmits) |
| GNSS | its own receiver | nothing | **stays on** |
| Ethernet | IP101 + the P4's own MAC | nothing | **stays on** |

Three consequences worth stating, because each one was nearly got wrong:

**Internet is not Wi-Fi.** `svc_net` is the base board's wired Ethernet and its
header says outright that it touches no co-processor. Map tiles, SNTP and OTA
can therefore run over the cable *while Remote ID is listening* — so nothing in
the UI may tell the user to switch Wi-Fi on "to get online" as though it were
the only route. §4 already said updates go "only over Wi-Fi or Ethernet".

**Meshtastic conflicts with nothing.** It is a different chip on a different
bus, so it runs beside Remote ID or beside Wi-Fi. It does transmit, which is
the only reason airplane mode turns it off.

**What the Wi-Fi exclusion is about, and what it is not.** "Wi-Fi excludes
Remote ID" is a statement about the **station** — joining a network for
internet, which needs esp-hosted and is a different firmware on the C6. It is
not a statement about *listening* to Wi-Fi. Remote ID's own sniffer reads
Beacons, so with Remote ID on, the survey and the BLE device list are both
alive; §8.1c is what they cost. A user who switches Remote ID on and finds the
Wi-Fi app empty has been told something about esp-hosted that they never
asked.

**GNSS is a receiver.** Airplane mode is about silencing transmitters, which is
why iOS and Android both leave GPS running — and why leaving it on is what
makes the mode useful on a plane at all, where Maps and Compass are exactly
what you want. Ethernet is a cable and emits nothing either.

Leaving airplane mode **restores nothing**. A mode whose exit silently powers
radios back up is one that transmits without being asked. Individually
switching a radio back on while airplane mode stays set is allowed, as on a
phone.

### Still unverified, and it would change this

ARCHITECTURE §2 leaves open whether the base board's **SKY13453 antenna switch**
forces LoRa and the C6 to share a path "in a way that breaks concurrent RX". If
it does, Meshtastic becomes exclusive with Remote ID too and the model above
needs a third arm. Nothing here can answer that without the board.

### What is policy and what is wiring

All of the above is enforced today in `os_svc` and `os_core`, and is testable:
the switches, the exclusion, the app gating and the messages all work in the
simulator. What does **not** exist yet is the half that talks to the hardware —
`rid_link`, the C6 firmware, the mode negotiation of §1.1, and any LoRa driver
at all. So `os_radio_set()` currently settles a preference that only `svc_scan`
reads. That is the right order: the policy is where the mistakes are cheap to
find, and the transport can land against rules that are already fixed.
