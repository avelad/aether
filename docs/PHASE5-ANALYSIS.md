# Phase 5 analysis — C6 dual-mode, and updating over the air

**Status: analysis only. No code, no decisions taken.**

Four questions, answered against the board's actual wiring and the measured
sizes of what we already build rather than against how ESP32 projects usually
look:

1. can the two modes really live in **one** C6 firmware?
2. should the link be **GPIO/UART or SDIO**?
3. what is the C6's **4 MB flash** good for — and should it hold Wi-Fi
   credentials?
4. can we **download an update over the internet, park it on the microSD, and
   flash the P4 and/or the C6** from there?

Two of the four hit hard blockers that must be settled before any firmware is
written. Both are found below, with the evidence.

---

## 0. What is actually wired

This decides most of the rest, so it comes first. From the vendor driver's
`t_display_p4_config.h`:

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
entirely from **its own OTA slots** (§4.3), not from the modes. A plausible
layout is two app slots of ~1.8 MB plus NVS. That leaves little spare, which
answers the temptation below before it is raised.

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
