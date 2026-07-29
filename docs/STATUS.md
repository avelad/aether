# What is left

A stock-take of the plan in [ROADMAP.md](ROADMAP.md), taken from the tree rather
than from memory: 19 apps, 6 services, 12 host-test binaries, no board.

---

## The one fact that reframes everything else

**Nothing has ever run on hardware.** Not one line. Phases 0 through 4 are
written, compile clean on ESP-IDF 5.5.4, and behave correctly in a simulator on a
Mac — and every phase gate in the roadmap is phrased as *"on hardware"*. None has
been run.

That is 19 apps' worth of assumptions about a display, a touch panel, a PMIC, a
fuel gauge, a magnetometer, an accelerometer, a codec, an SD slot and an Ethernet
PHY, none of which has been contradicted by reality even once. The simulator
proves layout and logic. It cannot prove timing, RAM, power, thermals, or that a
thumb can hit anything.

**The cost of this grows.** Every phase built blind adds assumptions that a
single afternoon with the board would either confirm or demolish — and demolition
gets more expensive the more code stands on top.

---

## Phase 5 — the headline is missing, the side quest is built

This is the most misleading part of the status. Phase 5 is *Remote ID*. What
exists is the **listening infrastructure** that came out of its analysis:

| Built and host-tested | Verified against |
|---|---|
| `scan_metrics` — EMA, log-distance, channel crowding | hand-computed expectations |
| `ble_adv` — advertisement parser | real payloads, ASan-clean against hostile input |
| `scan_table` — dedup, ageing, deterministic order | hand-computed, negative-controlled |
| `svc_scan` — the tables three apps read | this Mac's own radios |
| `svc_gatt` — the request/response class §11.7 wanted | a real iPhone, byte-for-byte fixture |
| `app_ble`, `app_wifi` | screenshots against real air |

**Remote ID: the receiving half is now built and reads a real transmitter.**
See [PHASE5-REMOTEID.md](PHASE5-REMOTEID.md). Built since: `odid` (vendored
libopendroneid plus our container recogniser), `rid_table` (aircraft keyed by
UAS ID, ODID accumulated, tracks) and `app_remoteid` (list and detail). Its
fixtures are advertisements captured off the air, and a drone broadcasting
Remote ID is routed to the aircraft table and kept out of `app_ble`.

**What is still missing is everything with a radio in it:**

- `coproc/firmware-c6` — **does not exist.** No sniffer, no dual-mode, no image.
  Without it only BLE 4 legacy is reachable, which is what the Mac gives us.
- `rid_link` — the C6↔P4 protocol. The reference implementation has a proven one
  (COBS + CRC-16, with OTA-over-link); nothing of it is ported yet.
- The map overlay: aircraft marker and track over `app_maps`.
- `svc_rid` as a service in its own right — today `svc_scan` owns the aircraft
  table because it owns the feed.
- The **mode switch**: first-boot question, Settings toggle, C6 reboot on change.
- The **Wi-Fi setup flow** the analysis called previously under-scoped — scan
  list, password entry, saved credentials, reconnect, forget — plus generalising
  `svc_net` from "Ethernet" to two backends behind one status.

And two blockers the analysis found that no amount of P4 code resolves: **the P4
has no second app slot**, and **no BOOT line reaches the C6**, so neither can be
updated over the air as the hardware stands.

> Practically, most of this is blocked on a board anyway: a Wi-Fi sniffer cannot
> be developed against a Mac, and the link has two ends.

### `app_ble` v1 — 4 of 15 screens still open

| | |
|---|---|
| built | list, sort sheet, one generic detail, and all seven GATT screens |
| **missing** | **filters**, **identity cache**, **`svc_trackers`** and its alert, and the **eight per-type details** (Continuity, tracker, iBeacon, Eddystone, sensor, unconfigured, mute, random address) — today there is one detail for everything |
| **missing** | the **OUI (~35,000 entries) and Bluetooth SIG tables** as files in `storage`; without them a BSSID has no vendor and a company id has no name |

The GATT screens shipped ahead of v1 because they could be verified against real
devices. That was worth doing, but it means the v1 scope is now the *older* debt.

---

## Phase 6 — Meshtastic: nothing exists

`meshtastic_proto`, `svc_mesh`, `app_mesh` — no components. The host gate
(parse + decrypt + decode known-good captures) is genuinely achievable without a
board and is the natural way in, exactly as the roadmap says: bottom-up, host
tests first. Nothing has started.

## Phase 7 — integration and soak: cannot start

Concurrency, RAM budget in PSRAM, multi-hour soak, battery discharge, thermals,
SD hot-removal, sleep/wake, link loss. Every item needs the board. This phase is
the accumulated bill for everything above.

## Phase 8 — AIR: blocked outside our control

LILYGO's public driver (v2.1.0) still does not wire the AIR target, and the
`usp_*` / `stsw-st25rfal002` components are unpublished. `board/`'s AIR path is
written and compiles the day that changes. Nothing to do but watch.

---

## Smaller things still owed

- **Phase 1 leftovers**, named in the roadmap and still true: the physical
  keyboard accessory, per-app notification mute, an `os_storage` helper.
- ~~No i18n completeness test.~~ **Built** — `test/host/i18n_check.py`, run
  first by `run.sh` across all 22 tables. It catches a string dropped from the
  *middle* of a row (which shifts every later id in that language), a format
  specifier that differs between languages (undefined behaviour the moment
  someone switches), a missing designated initialiser, and an empty
  translation. A row that is merely short at the END is harmless — the trailing
  entries are NULL and `T()` falls back to English, which this entry previously
  got wrong.
- **Backlog, unchanged:** 802.15.4 sniffer (analyse first), keyboard-accessory RF
  apps (CC1101 / nRF24 / NFC, sharing SPI1 with the SX1262), Meshtastic v2,
  cellular on AIR, MIFARE key attacks, CJK/Cyrillic via SD fonts.

---

## What I would do next, in order

1. **Get the board and run Phase 0's gate.** One afternoon. It either confirms
   four phases of assumptions or starts a correction that only gets dearer.
2. **The i18n test.** An hour, and it retires a whole class of silent bug.
3. **Finish `app_ble` v1** — filters, cache, trackers, the per-type details.
   All of it is verifiable against the Mac's radios today, with no board.
4. **Meshtastic's host gate.** Parse, decrypt and decode captured packets. Pure
   host work, and it de-risks the largest remaining phase.
5. **Remote ID** last of the code, because it needs the C6 and the C6 needs a
   board.

Items 2–4 are real work that does not need hardware. Item 1 is the one that
decides whether any of it stands.
