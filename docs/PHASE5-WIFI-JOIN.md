# Joining a Wi-Fi network — decisions, and what is left to build

> **This document carries the reasoning, not the status.** What is built and what
> is not lives in [ROADMAP.md](ROADMAP.md), in one place, because two files that
> both claim to know end up disagreeing. Read this for *why* a decision went the
> way it did.



The network **information** screen is built. **Joining** is not, and waits for
the co-processor to exist. This records the five decisions taken before writing
anything, and specifies the deferred half in enough detail that it need not be
argued again.

Mockup of the whole flow — seven screens and the failure table:
<https://claude.ai/code/artifact/bee28a04-5649-4826-bc8c-1baa8ce7981c>

---

## 1. The five decisions

| # | Question | Decided |
|---|---|---|
| 1 | Where the password lives | **Add `nvs_keys` and enable NVS encryption**, before Wi-Fi exists |
| 2 | Saved networks | **Store the password; never reconnect unasked** |
| 3 | On disconnect | **Remote ID comes back automatically** |
| 4 | Per-network random MAC | **No — the real MAC, always** |
| 5 | Password field | **Masked, with a "show" button** |

### 1.1 The encryption is not there, and it blocks storing anything

`PHASE5-ANALYSIS §3.2` decided long ago that credentials live on the P4, in NVS.
Going to implement it revealed that half of that was never built:

- `partitions.csv` has **no `nvs_keys` partition**.
- Neither `CONFIG_NVS_ENCRYPTION` nor `CONFIG_SECURE_FLASH_ENC_ENABLED` is set.
  What `sdkconfig` *does* carry is `CONFIG_SOC_FLASH_ENC_SUPPORTED` and its
  siblings — those are **chip capabilities, not configuration**, and they are
  easy to skim and mistake for the real thing.

A password stored today is readable by anyone who dumps the flash.

**This wants doing before the first device holds data**, because it is a
partition-table change: free now, a migration later. Not urgent this week —
there are no devices — but it is the first item of the Wi-Fi work.

### 1.2 Why it never reconnects on its own

On a phone, rejoining as you walk in the door is convenience. Here it means the
device **switches the aircraft receiver off by itself**, silently, and the
reason — you are near your router — is not evident when you notice. So the
password is remembered to save retyping it, and joining stays an explicit act.

The asymmetry with airplane mode is deliberate. Leaving airplane mode restores
**nothing**, because restoring would mean transmitting unasked. Disconnecting
from Wi-Fi **does** bring Remote ID back, because it only receives — and because
that is what makes the trade acceptable: the warning beforehand can promise it.

---

## 2. Built: the information screen

Everything it shows comes from **having listened**. The fields that only exist
once you are on the network — address, gateway, DNS — are **absent**, not shown
as dashes: a column of dashes does not inform, it just looks broken. They arrive
with the section that can fill them.

There is no "Join" button either. Joining needs the co-processor, and this
codebase's rule is that a control which cannot work is worse than no control —
`os_ctrl`'s screenshot tile already follows it.

| Group | Fields |
|---|---|
| Signal | Now (dBm + bars), last 60 s drawn from the `hist[]` ring |
| Network | Security, channel, band, PHY, BSSID, heard for, beacons |

The trace scales to its own min and max with a 6 dB floor, so a steady signal
reads as steady rather than as a line pinned to the edge.

`scan_phy_str()` moved from `app_wifi` into `scan_table` while building this. A
second copy is exactly how the "nax" bug comes back — 11n and 11ax concatenated
with no separator — and this project has been bitten three times already by one
derivation living in two places.

---

## 3. Built: joining a network

**Built, with one deliberate omission.** The three screens exist, the eight
failures are distinguished, and `svc_net` carries two backends behind one
status. What is NOT built is **saving the password** — §1.1 made encrypted NVS
the prerequisite for keeping one, and that is deliberately deferred (the two key
protection schemes both burn eFuses and need a board; ARCHITECTURE §7.8). So the
password is used and forgotten, the screen says so where it is typed, and
"saved networks" waits for the encryption rather than shipping a plaintext one.

The Wi-Fi radio does not exist either. `net_wifi_ops` is a seam in the shape of
`mesh_phy`: the simulator fills it, the co-processor fills it when it lands, and
nothing above changes. `AETHER_WIFI_RESULT` picks the outcome, which is what
makes the seven failure screens reachable at all — you cannot ask a café to put
up a captive portal at the moment you want to check the wording.



### 3.1 The warning comes before the password

The step a phone does not need. Joining **stops Remote ID** — the C6 runs the
sniffer or esp-hosted, never both (`ARCHITECTURE §8.1`) — and the user cannot
deduce that. Asking for the password and warning afterwards is the wrong order:
by then they have already spent the effort.

The warning must promise that **disconnecting brings Remote ID back**
(decision 3), and say that **wired Ethernet has no such cost**: `svc_net` never
touches the co-processor, so it serves time, tiles and OTA with the receiver
still listening.

### 3.2 Progress must publish the phase, not spin

The connecting state has to say where it got to — mode switched, associated,
address obtained — because **three of the eight failures are only distinguishable
by how far it got**. A spinner with no phase forces guessing, and guessing is
what produces the useless "could not connect".

### 3.3 Failures

| Cause | What it says | What the user can do |
|---|---|---|
| Password rejected | "Incorrect password." | Retype it. **The field keeps what was typed** — clearing it punishes a one-letter slip, which on a 20-character WPA key thumbed into a small screen is the norm, not the exception. |
| Out of range | "Network not found." | Move closer. **Never ask for the password again**: it is not what failed. |
| Associated, no address | "Connected, but the network gave no address." | Telling this apart matters: the password *was* right. |
| Captive portal | "This network wants a browser sign-in." | Nothing — **Aether has no browser**. Hotels and airports will not work, and that has to be said. |
| WPA3 required | "This network requires WPA3, which this device does not support." | Nothing. Say it **when the beacon is read**, before asking for a password. |
| Airplane mode on | Already covered by the five-second message that exists. | Turn it off, or switch just Wi-Fi back on. |
| Co-processor not responding | "The radio co-processor is not responding." | The ugly one: it must **return to sniffer mode and confirm Remote ID revives**. A half-finished mode switch leaves the device with no radio at all. |
| Hidden network | Does not appear in the list, by definition. | Needs "Other network…" with the SSID and security typed by hand. Separate screen. |

### 3.4 To settle with the board in hand

- **Saved networks in the list.** iOS separates "My networks" from "Other
  networks". With decision 2 the split is still useful as a record of which
  passwords are known, but it does not matter until there are passwords.
- **Retries**: how many, and how long to wait before giving up.
- **What happens if Remote ID does not revive** on the way back from hosted mode.

---

## 4. What this work exposed

**`svc_scan` was not fully a service.** Starting it had been centralised weeks
earlier, but the *poll* was still an app's side effect: four apps called
`svc_scan_poll()` from their own timers and nothing else did. The Settings Wi-Fi
screen was the first non-app consumer, and it showed zero networks while the
scanner was running and had heard twelve. `os_core` drives it now.
