# Phase 6 — Meshtastic over LoRa

The reasoning behind Phase 6. Status lives in [ROADMAP.md](ROADMAP.md) and
nowhere else; this file carries the *why*, the decisions already taken, and the
things that will be forgotten if they are not written down.

**Scope, decided:** LoRa only. **No MQTT** — no internet bridge, no
uplink/downlink toggles, and none of the configuration tree that hangs off
them. That is the half of Meshtastic that makes least sense on a device carried
out of range of everything.

---

## 1. The radio, and the seam that makes it replaceable

The base board has an **SX1262**; the AIR has an **LR1121**. Both on SPI1, and
the public driver (v2.1.0) drives them through **RadioLib**, which is an Arduino
library — its header is `radiolib_cpp_bus_driver_library.h` and the entry point
is `InitSx1262()` over a `RadioLibHal`.

The driver's `main` has already moved off RadioLib (commits `c7f7140`,
`b4bd873`, `e702c56`), but onto `usp_cpp_bus_driver`, which
[cannot be fetched by anyone outside LILYGO](ROADMAP.md#phase-0). So the choice
today is RadioLib or writing our own SX1262 command layer.

**Decision: RadioLib now, behind a seam.** Everything above the radio talks to
one interface:

```c
typedef struct {
    bool (*configure)(const mesh_radio_cfg_t *cfg);   /* freq, bw, sf, cr, power */
    bool (*send)(const uint8_t *buf, size_t len);
    void (*set_rx_handler)(void (*fn)(const uint8_t *, size_t, int rssi, float snr));
    uint32_t (*airtime_ms)(void);                     /* for the duty-cycle budget */
} mesh_phy_t;
```

Two implementations, never both linked:

| | When | Notes |
|---|---|---|
| `mesh_phy_radiolib.cpp` | now | over the driver's `RadioLibHal`; the ONLY file in the project that touches Arduino |
| `mesh_phy_sx1262.c` | later | our own commands, or the driver's `SetSx1262*` once `usp_cpp_bus_driver` is published |
| `mesh_phy_fake.c` | tests | reads and writes packets from files; the whole stack is host-testable with it |

RadioLib already arrives through `llgok/arduino_cpp_bus_driver`, which v2.1.0
pulls in regardless — so this adds nothing to the binary that is not there
today. What it buys is that swapping it later is **one file**, and that M1 below
can be finished and tested before any radio exists.

---

## 2. Transmit power — the chip decides, and it says 22

The community SFNarrow config says **27 dBm**. Two separate facts, and the
usual reading of them is wrong:

**The frequency is not the problem.** 869.618 MHz sits inside the
**869.4–869.65 MHz** sub-band, which in the EU permits substantially higher
power (commonly cited as 500 mW ERP, i.e. 27 dBm) at a **10 % duty cycle** —
and that is precisely *why* SFNarrow chose that frequency. An earlier note in
this project said 27 dBm "exceeds the EU868 limit"; that was wrong for this
sub-band and is corrected here.

**The chip is the problem.** The SX1262's PA tops out at **+22 dBm** and the
LR1121's high-power PA likewise. Neither board carries an external amplifier.
So a node configured for 27 dBm transmits at 22 and says nothing about it.

**What we do:** offer the range the fitted chip actually supports, show the
ceiling on the screen, and when a config arrives asking for more — an imported
community preset, a QR — **say it was clamped** rather than display 27 and emit
22. The duty-cycle budget is shown for the same reason: at 10 % it is a real
constraint, not a formality, and the radio screen already has a place for it.

> To verify on hardware before shipping any number: the actual conducted power
> at each setting, and whether the driver's RadioLib path exposes the SX1262's
> high-power PA configuration or leaves it at the default.

---

## 3. Presets — EU868, all of them, plus SFNarrow

The list is **ours**, not Meshtastic's enum, for one reason: **SFNarrow is not a
preset**. It is `use_preset = false` with hand-entered bandwidth, spreading
factor and coding rate *plus* a frequency override. A UI built around the enum
cannot express it, so each entry in our list carries its full parameter set and
SFNarrow is a first-class row like any other.

**SFNarrow, verified from the community document:**

| Field | Value |
|---|---|
| Region | EU 868 |
| Use preset | **off** |
| Bandwidth | 62.5 kHz |
| Spreading factor | SF 7 |
| Coding rate | 4/5 |
| Frequency override | **869.618 MHz** |
| Frequency slot | 4 |
| Hop limit | 5 |
| TX power | 27 dBm *(clamped to the chip — see §2)* |
| Boosted RX gain | on |
| Channel 0 | name `SFNarrow`, PSK `AQ==` |

`AQ==` is the **default key**: it encrypts, it does not protect. Anyone on the
same preset reads the traffic. The channel screen says so.

**The stock presets** (ShortTurbo through LongSlow) must be **pinned against the
Meshtastic version we target** before a single number is written into code. They
are widely published and easy to get almost right, which is the dangerous kind
of easy: a wrong coding rate does not fail, it just never decodes. Treat the
table as unverified until it is checked against the firmware's own
`RadioInterface` definitions and against meshtastic.es for the Spanish usage.

---

## 4. What the mesh actually does, and what we implement

The list below exists because the first two passes at this analysis missed
half of it. Meshtastic is not "text over LoRa".

### In v1

| Feature | Why it earns its place |
|---|---|
| Primary + secondary channels (8 slots) | The mesh has them; a client that only does channel 0 cannot join a group |
| **Join / share a channel by QR** | The `meshtastic.org/e/#…` link is base64 protobuf — **we already have the reader (C2) and the generator (C1)**. Best-value integration in the phase |
| Text on a channel | The point |
| **Direct messages** | Addressed to a node number instead of broadcast. Works **without PKC** |
| Acknowledgements and retries | `want_ack`; a message with no ack must say so rather than look sent |
| Node list with **hop count** | `hop_start − hop_limit` from the header, plus the neighbour it arrived through |
| **Node position** | Latitude, longitude, altitude, and distance/bearing against our own GNSS |
| **Nodes on the map, with a layers button** | The map already draws Remote ID aircraft on `s_air` with the same projection; mesh nodes are a second layer. The button says what is DRAWN, never what the radio listens to |
| Our own position broadcast, with precision | See §5 — this is a privacy decision, not a setting |
| **Rebroadcast mode** | Whether we relay other people's traffic. On a battery handheld this is the single biggest power and airtime decision |
| Device role (CLIENT / CLIENT_MUTE) | The honest pair for a handheld. `ROUTER` on a battery device is antisocial |
| Duty-cycle and airtime budget | A 10 % limit is a real constraint; the radio screen shows what is spent |
| Message notification | Fires with the app closed, through `os_notify` |

### In v2, deliberately not v1

- **PKC direct messages** (X25519 + AES-CCM). Without them a DM is *addressed*,
  not *private from the channel* — and the UI must say exactly that rather than
  imply otherwise.
- **Waypoints** — shared map pins. Pairs naturally with the Maps layer and is
  genuinely useful in the field; it is v2 only because it needs the map layer
  from v1 to exist first.
- **Traceroute** — asks the mesh for the actual path to a node. The best answer
  to "how does this reach me", and a small module.
- **Telemetry** — other nodes' battery and voltage, plus channel utilisation,
  which is what tells you the mesh is congested rather than broken.
- **Canned messages** — fixed quick replies. An on-screen keyboard is slow and
  a glove makes it slower; this is worth more here than on a phone.
- Favourites and ignored nodes.

### Out, and why

- **MQTT**, entirely — decided.
- **Remote administration** (configuring another node over the air). It is a
  whole permission model and a second config surface. The community document's
  section 2 describes it; it is not v1 or v2.
- **Store & forward** — belongs to a mains-powered router, not a handheld.
- **Range test** — floods the channel by design.
- **Neighbour info**, **detection sensor**, **audio/codec2**.
- **Time from the mesh**: we have GNSS and SNTP. Worth reading as a fallback
  only if it turns out both are commonly absent.

---

## 5. Position privacy is a decision, not a checkbox

Broadcasting our own position puts a person's location on an unencrypted-by-
default channel that anyone within range can hear. Meshtastic offers a precision
control; we should surface it as a *choice with a stated consequence*, defaulting
to **off**, and never turn it on as a side effect of anything else.

The same argument applies to the channel QR: it carries the key, so whoever
photographs it is in. The sharing screen says that on the screen, not in a
manual.

---

## 6. Storage

- **Configuration → internal flash** (`/store`), beside contacts and the
  calendar. Survives a missing card and a reflash.
- **Data → microSD**: messages, NodeDB, positions. The app therefore sets
  `.needs_sd = true` and explains itself when there is no card.

The NodeDB is rewritten often. It must be written **to a temporary file and
renamed**, not updated in place, or one power cut takes the whole node list —
the same rule `os_store_write` already follows for the internal partition.

---

## 7. Where the app goes

**Called "Meshtastic"** — it is the name of the network it joins, and calling it
anything else would leave people wondering whether it interoperates.

Home currently ships five rows of four, the last being the radios and system:
`remoteid · ble · wifi · settings`. Meshtastic is a radio app and belongs in
that row, which means Settings moves to a sixth row on its own.

That is the honest cost and it is the right trade: Settings is the one app
people open deliberately rather than reach for, so its position matters least,
and a lone icon on the last row is a cosmetic problem where putting Meshtastic
anywhere else is a comprehension problem. As with Contacts, anyone who has
arranged their own Home keeps that arrangement — the stored order is a list of
app ids, so only a device that has never been rearranged sees the shipped order
at all.

---

## 8. Tranches

| | What | Gate |
|---|---|---|
| **M1** | `mesh_phy` + fake PHY, packet header, AES-CTR (mbedTLS), nanopb from the pinned `.proto`, flood router, NodeDB | **Host**: decrypt and decode known-good captured packets; round-trip a text message through the encode path |
| **M2** | `mesh_phy_radiolib` on `InitSx1262()`, duty-cycle accounting, config applied | **Hardware**: exchange text with a stock Meshtastic node on SFNarrow |
| **M3** | Settings: region, presets, custom parameters, channels, join/share by QR, node identity, rebroadcast mode, position privacy | Config survives a reboot; a scanned channel QR joins the right slot without touching the primary |
| **M4** | The app: conversations, channel threads, direct messages, node list, node detail | A message with no ack is visibly unacknowledged |
| **M5** | Maps: mesh node layer and the layers button | A layer switched off stops being drawn and changes nothing about the radio |

M1 is the majority of the work and **none of it needs hardware**, which is the
whole reason the seam in §1 comes first.

---

## 9. Still to settle

1. The stock EU868 preset table, pinned against a named Meshtastic version.
2. Whether the driver's RadioLib path exposes the SX1262 high-power PA, and the
   real conducted power at each setting.
3. Whether `mesh_phy` needs a second entry point for the LR1121's different
   command set, or whether RadioLib hides that difference completely.
