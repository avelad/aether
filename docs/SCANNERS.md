# Scanners: Bluetooth, the Wi-Fi survey, trackers and GATT

> **Reasoning, not status.** What is built and verified lives in
> [ROADMAP.md](ROADMAP.md) (Phase 5). This document records why the scanners
> are shaped the way they are.
>
> **Section numbers are stable** and continue [COPROCESSOR.md](COPROCESSOR.md)
> (§0–§7, §12–§14), because code comments cite both documents by number.
> Where a later section supersedes an earlier one, both are kept and the later
> one says so: the earlier reasoning is why the later answer is shaped as it is.

**What was built, in one paragraph.** One passive reception on the
co-processor feeds three tables on the P4 through `svc_scan`: aircraft
(`rid_table`), Bluetooth devices and Wi-Fi networks (`scan_table`). Three apps
read them — `app_remoteid`, `app_ble` and `app_wifi` — and Settings reads the
network table for its join list. `svc_trackers` watches the device table in the
background. The arithmetic is `scan_metrics`; the vendor names come from files
the device downloads (`vendor_db`). GATT is one explicit, one-device read
(§11), run by a NimBLE central on the co-processor (`coproc/firmware/main/gatt.c`)
rather than the P4-hosted HCI design §11.3 leaned towards, because it needed
only the Device Information walk and the link's request/response class carries
the results.

---

## 8. The BLE scanner and Wi-Fi survey are not modes — they are filters

[COPROCESSOR §7](COPROCESSOR.md) filed "BLE scanner", "unwanted-tracker detection" and "Wi-Fi survey" under
*future features*. That undersells them, and the reason is worth spelling out
because it changes what they cost.

### 8.1 They listen to exactly what Remote ID already listens to

The original design stated what the sniffer firmware does:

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

### 8.1b The co-processor forwards raw advertisements, it does not extract

The first design had the sniffer "extract the OpenDroneID container bytes and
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
   Bounded tables with LRU eviction, the same shape as the P4's `rid_table`.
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
  other two, selected the same way ([COPROCESSOR §1.1](COPROCESSOR.md)).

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

Every BLE use proposed in [COPROCESSOR §7](COPROCESSOR.md) — Remote ID reception, the scanner, tracker
detection — is **passive scanning**. The device never advertises, never
connects, never pairs, never becomes a peripheral.

That is deliberate and worth keeping as a rule rather than an accident:

- nothing to pair, so no bonding database, no pairing UI, no key storage;
- nothing transmitted, so no BLE qualification questions;
- the device is invisible to what it observes, which is what a survey tool
  should be.

The one proposal that would have broken it — a GATT peripheral for a phone
companion app — is rejected in [COPROCESSOR §7.2](COPROCESSOR.md), and this is a second reason to keep it
rejected.

### 8.5 What this changes

- These three stop being "future modes" and become **apps on the existing
  sniffer stream**, which makes them far cheaper than [COPROCESSOR §7](COPROCESSOR.md) first implied.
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

`app_remoteid`, fed by the scanner service (§10.6).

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

**Proposal (superseded by §10.2): `app_scan`** — one tile, two tabs. It is the RF-tool counterpart to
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
| `app_remoteid` | app + scanner service | distinct subject, map overlay, notifications |
| `app_scan` | app, two tabs (BLE, Wi-Fi) | same question, same UI shape, one tile |
| tracker detection | **`svc_trackers`** + Settings toggle + notification + a flag in the BLE tab | the value is the alert, not a screen |
| 802.15.4 | **not being built** — the mode is exclusive with listening for aircraft | §8.3 |

Home goes from 17 tiles to 19. That no longer forces a regrouping the way it
did when Alarms landed, because **B4 shipped**: the order is a stored
permutation and anyone who dislikes where they fall can drag them.

### 9.6 What this implies for the layers below

- The Remote ID service should not be *only* RID. The stream carries BLE advertisements,
  Beacons and ODID containers; the natural shape is one link consumer that fans
  out to the aircraft table, a device table and a network table. Deciding that
  early cost nothing; retrofitting it would have cost a rewrite. It became
  `svc_scan` (§10.6).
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

The OUI list alone would eat a quarter of an app slot ([COPROCESSOR §6](COPROCESSOR.md)). But
this project now has somewhere for exactly this: **`storage`, the 7.81 MB
LittleFS partition**, with an atomic writer already proven by Alarms.

Both tables should be **files**, not arrays:

- they are **data that changes** — new vendors appear monthly — and a file can be
  refreshed **without a firmware rebuild** (the device now downloads and builds them itself — see the appendix);
- a missing file degrades gracefully: the app shows the raw address, which is
  what it would show anyway for an unknown vendor;
- the same argument settled where the co-processor image lives ([COPROCESSOR §6.2](COPROCESSOR.md)).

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
it.** The Wi-Fi setup flow ([WIFI.md](WIFI.md): scan list, password entry, saved
credentials, reconnect, forget) needs exactly the SSID/RSSI/security list that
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

The consequence flagged in §9.6 gets stronger, not weaker: **the Remote ID
service must be born as `svc_scan`** — a link consumer that fans out — because three apps and
Settings now read from it. Building it RID-first and retrofitting is the
expensive path, and it is now expensive in four places.

---

## 11. GATT extraction: feasible, but it stops being a scanner

Asked before deciding, which is the right order — because this is not "more of
§10". It changes a property the whole design rests on.

### 11.1 Mechanically: yes, and less work than it looks

Every piece is already in ESP-IDF 5.5, verified rather than assumed:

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

### 11.3 Where the host runs

Verified: **the P4 has no Bluetooth hardware at all** (`soc_caps.h` for esp32p4
defines neither `SOC_BT_SUPPORTED` nor `SOC_BLE_SUPPORTED`; the C6 has BLE 5.0+,
`SOC_ESP_NIMBLE_CONTROLLER`, and no classic BT). So the controller is on the C6.
The *host* has a choice, and it is not a wash:

| | NimBLE host **on the C6** | Controller on C6, **host on the P4** over HCI |
|---|---|---|
| C6 flash | host + client, against a **1.875 MB** slot ([COPROCESSOR §6.1](COPROCESSOR.md)) | ~nothing — VHCI bridge only |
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
claims in this document have been wrong before when read indirectly ([COPROCESSOR §6.4](COPROCESSOR.md)):

1. NimBLE host flash and RAM wherever it lands, against [COPROCESSOR §6.1](COPROCESSOR.md)'s budgets;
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

**`app_ble` v1 — as built:**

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
§11.10 could be built and verified against real devices before the board
arrived.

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

---

## Appendix — measurements and lessons from the build

### Wi-Fi survey over the link

**Proven on hardware.** Beacons and Probe Responses parsed on the co-processor — SSID, channel, width, PHY, and the strongest AKM rather than the first — because the P4 has no Beacon parser and a Beacon is hundreds of bytes where an advertisement is thirty. Measured: 966 frames handed over, 544 forwarded, 188 refused by the dedupe in 110 s. **It is not gated on the Wi-Fi toggle**: that toggle means the station, and gating the survey on it left the app permanently empty whenever Remote ID was on

### BLE observation over the link

**Proven on hardware, and in `svc_scan`.** Extended discovery, legacy and Coded PHY, passive. Measured: 59 sightings forwarded against 702 discarded by the dedupe in ten seconds, and the P4's frame count matched the co-processor's own. Sightings land in the same `scan_*_observe()` calls the host feed uses, so the tables cannot tell where they came from

### Remote ID over Wi-Fi NAN

**Built.** Left out of the first Wi-Fi build because a NAN service discovery frame buries the container three envelopes deep and guessing at the offsets would have filed arbitrary bytes as an aircraft. The offsets do not have to be guessed: `odid_from_wifi_nan()` reads them the way the reference implementation's transmitter writes them, sits in `odid_container` beside the BLE and Beacon unwrappers, and is host-tested against the same hostile input. The subtype filter was the other half — a NAN frame is an Action frame, and the capture only ever looked at Beacons

### One radio, two ears

**Measured and scheduled.** They cannot listen together: with a BLE scan running the coexistence arbiter gave the Wi-Fi capture **0 frames in 25 s**, and ~20 a second the instant the scan was cancelled. So the co-processor takes turns — 6 s BLE, 4 s Wi-Fi — and `MODE_SET` carries which ears the P4 actually wants, so an app nobody is reading does not cost the other one its share. On the board: 19–20 networks and 43 BLE devices alive at the same time, with an aircraft in the table throughout

### GATT over the link

**Walked on V1, 2026-09-30.** The co-processor's NimBLE central role is on for one file (`coproc/firmware/main/gatt.c`) and nothing else: connect, discover, read the Device Information Service, drop the link. Results are STREAMED as `RID_LINK_MSG_GATT` records rather than answered as one reply — a walk is kilobytes and takes seconds, so a screen that showed nothing until the end would look broken. The BLE and Wi-Fi ears stand down for the duration and resume on their own; Remote ID is deaf meanwhile, which is why nothing here ever starts without a tap. `svc_gatt_available()` is now true on the board, so **app_ble**'s button appears. Seven nearby devices walked end to end, all complete: the Device Information Service answered from a MacBook (`Apple Inc.`, `Mac14,9`) and an Apple Watch (`Watch7,2`), and a speaker gave its name (`Elite 200 ...`); one walk ran with the Wi-Fi station associated and the network carried on (16/16 pings after it). The same pass found `gatt_svc_t.first_chr` 0 for every service — the co-processor lists all services before any characteristic — which `app_ble` never read (it groups by `chr.svc`), now set by the first characteristic that arrives. **Left:** the live view (subscribing to a notify characteristic) has not been exercised on the board.

### `app_ble`: why the decoded payload is not a union

**`app_ble`'s blocker is gone.** `scan_dev_t` kept the device's `kind` and
nothing under it, because `ble_adv_t`'s `svc_data` and `mfg_data` point into
the caller's buffer and do not survive the parse. The table now keeps the
DECODED payload — iBeacon UUID and major/minor, Eddystone URL and telemetry,
the Apple Continuity type — in separate slots rather than a union.

The union is what makes it interesting. It would have saved ~76 bytes a device
and been wrong: an Eddystone beacon **rotates** UID, URL and TLM from one
address, so last-wins storage shows the URL for about a second in three and
nothing the rest of the time, which reads as a broken radio. The same rotation
was relabelling the row "Eddystone TLM" every few seconds; telemetry now says
how a beacon is doing without changing what it is.

The company id was the same story and is fixed: the table keeps it now, which
is what let the SIG lookup name a maker.

### The vendor tables, fetched by the device

**Built and proven on hardware.** They used to be built by a Python tool on a laptop and pushed in by reading the whole flash partition back with esptool, adding two files with littlefs-python and writing it again — documented, working, and done exactly once. Settings › Fabricantes now downloads both registries, parses them and writes the same two files: measured on the board, **3,830,836 bytes of IEEE CSV → 40,081 manufacturers, 209,204 of SIG YAML → 4,024 companies**, in about ninety seconds over Ethernet. It says when it last ran, checks for a network before it starts four megabytes, and deletes on a deliberate second tap. **The Python tool is gone**: `tools/build-vendor-db.sh` compiles the SAME `vendor_build.c` the firmware runs, so the simulator is filled by the device's own code and two parsers cannot drift apart over IEEE's quoting rules. While both existed they were compared on the real registries and produced byte-identical files — which is how three genuine bugs were found: duplicate OUI assignments the device was filing twice, a name truncation that counted characters instead of bytes (so a Chinese vendor's name came out at 189 bytes into a 64-byte field), and a quote-stripper that removed the closing quote from four company names that legitimately contain one

### Vendor tables are data, and the repository ships none of it

IEEE's OUI
registry and the Bluetooth SIG's assigned numbers are published, but published
is not redistributable under GPL-3.0, and a megabyte of somebody else's table
is not something to vendor on an assumption. **The device fetches and builds them itself** — Settings › Fabricantes, which downloads the two registries, parses them and writes the same two files. `tools/build-vendor-db.sh` compiles the SAME builder for the host so the simulator can be filled; the Python version that used to live here is gone, because two parsers that have to agree about IEEE's quoting rules is a bug waiting to be written. It builds
both files into `/store` — internal flash, not the microSD; without them the
scanners show the address, which is what they show for an unknown vendor
anyway. **On this device since 2026-09-03:** 40,059 IEEE blocks and 4,024
Bluetooth SIG companies, 902 KB of the 5,952 KB partition.

---

## 4. Power and battery

