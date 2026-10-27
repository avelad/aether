# Wi-Fi: joining a network, and where the password lives

> **Design, not status.** What is built and verified lives in
> [ROADMAP.md](ROADMAP.md) (Phase 5). The station itself runs on the
> co-processor ([COPROCESSOR.md](COPROCESSOR.md)): it associates and moves
> layer-2 frames over the link, and DHCP, DNS, TLS and every socket live on the
> P4 (`coproc/firmware/main/sta.h`, `components/svc_net`).

---

## 1. The decisions

| # | Question | Decided |
|---|---|---|
| 1 | Where the password lives | **On the P4, in NVS** (stored unencrypted; §1.1) |
| 2 | Saved networks | **Store the password; rejoin only networks marked for it** (§1.2) |
| 3 | Remote ID and the station | **Exclusive at the toggle**; switching Wi-Fi off brings Remote ID back |
| 4 | Per-network random MAC | **No — the real MAC, always** |
| 5 | Password field | **Masked, with a "show" button** |

### 1.1 Where the password lives

[COPROCESSOR §3](COPROCESSOR.md) puts credentials on the P4. They are in NVS, as
one text blob, and they are **not encrypted**, by decision
([ARCHITECTURE §7.8](ARCHITECTURE.md)): every real key scheme burns eFuses, and
people must be able to put other firmware on their board. Anyone who can read
the flash can read them. The stored text says so in its header comment.

Not the card: a network you joined is not data you carry between devices, and a
password on a microSD travels to whatever reads that card next.

### 1.2 Rejoining is per network, and opt-in

A password is remembered on the **attempt**, not on success, so a
twenty-character WPA key is typed once: a right password and an out-of-range
network look the same from here. Remembering a password and rejoining without
being asked are separate choices. Each network's form has a **Join
automatically** switch, off by default and stored the moment it moves.

When the Wi-Fi switch goes on (including at boot), `svc_net_wifi_autojoin()`
walks the saved networks marked for it, **newest saved first** — the only order
the store can honestly give, since it records when a password was saved and not
when a network was last joined. "Not found" moves to the next network; any
other failure ends the walk. Specifically:

- **Never beside a cable.** With Ethernet connected the walk does not start, or
  stops: the traffic goes over the cable either way.
- **One retry of the same network** on an unasked rejoin, because an access
  point can refuse an authentication that looks exactly like a wrong key
  (reason 202, measured intermittently on V1 with a key that works). A join
  somebody is watching is not retried.
- **A busy co-processor is not a failed network.** At boot the co-processor
  update (`os_update_boot()`) can hold the link; the rejoin waits for it, up to
  eight tries of ~5 s each, several times the 6.5 s a co-processor update takes
  on V1.
- **Disconnecting by hand stops the walk**, so the device never moves on to the
  next network after being told to leave this one.

Airplane mode restores **nothing** when it is switched off, because restoring
would mean transmitting unasked.

---

## 2. The information screen

Everything it shows about a network comes from **having listened**. Fields that
only exist once you are on the network — address, gateway, DNS — are **absent**
until then, not shown as dashes: a column of dashes does not inform, it just
looks broken.

| Group | Fields |
|---|---|
| Signal | Now (dBm + bars), last 60 s drawn from the `hist[]` ring |
| Network | Security, channel, band, PHY, BSSID, heard for, beacons |

The trace scales to its own min and max with a 6 dB floor, so a steady signal
reads as steady rather than as a line pinned to the edge.

`scan_phy_str()` lives in `scan_table`, the one place every screen gets a PHY
name from, so 11n and 11ax are always written with a separator.

---

## 3. Joining a network

Three shapes of form, every failure distinguished, and `svc_net` carrying two
backends (Ethernet and Wi-Fi) behind one status.

The [C5](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-guides/wifi-security.html)
and
[C6](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c6/api-guides/wifi-security.html)
both support WPA2, WPA3-Personal (SAE, `CONFIG_ESP_WIFI_ENABLE_WPA3_SAE` on by
default), WPA2/WPA3 transition selected automatically, WPA3-Enterprise, OWE, PMF
optional and required, SAE-PK and H2E. The one thing this device cannot join is
a **captive portal**, because it has no browser.

The form has three shapes, chosen by `scan_auth_credentials()`:

| Shape | Networks | What is asked |
|---|---|---|
| `SCAN_CRED_NONE` | open, OWE | nothing — but opposite warnings: open traffic is readable by anyone, OWE gives every client its own key |
| `SCAN_CRED_PSK` | WPA, WPA2, **WPA3**, transition, WAPI, WEP | one password. WPA3 is a WPA2 network with a better handshake and needs no extra field |
| `SCAN_CRED_ENTERPRISE` | WPA3-Enterprise, the 192-bit suite | identity, username, password — and the warning that without a CA certificate nothing checks who is at the other end |

`net_wifi_ops` is a seam in the shape of `mesh_phy`: the simulator fills it,
the co-processor fills it on the board (`net_hosted.c`), and nothing above
changes. In the simulator `AETHER_WIFI_RESULT` picks the outcome, which makes
every failure screen reachable.

### 3.1 Remote ID and the station

One Wi-Fi MAC cannot both hop channels for Remote ID and hold an association,
so the Remote ID and Wi-Fi switches are **exclusive at the toggle**: there is no
state in which joining silently stops the aircraft receiver, and no warning
screen between somebody and the network they asked for. A station stops the
**Wi-Fi survey**, not Bluetooth, which coexists with it
([COPROCESSOR §14](COPROCESSOR.md)). Wired Ethernet has no such cost: `svc_net`
never touches the co-processor for it, so it serves time, tiles and updates
with the receiver still listening.

### 3.2 Progress publishes the phase

The connecting state says where it got to — mode switched, associated, address
obtained — because **three of the failures are only distinguishable by how far
it got**. A spinner with no phase forces guessing, and guessing is what produces
the useless "could not connect".

### 3.3 Failures

| Cause | What it says | What the user can do |
|---|---|---|
| Password rejected | "Incorrect password." | Retype it. **The field keeps what was typed** — clearing it punishes a one-letter slip, which on a 20-character WPA key thumbed into a small screen is the norm, not the exception. |
| Out of range | "Network not found." | Move closer. **The password is not asked again**: it is not what failed. |
| Associated, no address | "Connected, but the network gave no address." | Telling this apart matters: the password *was* right. |
| Captive portal | "This network wants a browser sign-in." | Nothing — **Aether has no browser**. Hotels and airports do not work, and the screen says so. |
| Airplane mode on | The five-second airplane-mode message. | Turn it off, or switch just Wi-Fi back on. |
| Co-processor not responding | "The radio co-processor is not responding." | The link returns to sniffer mode so Remote ID can revive; a half-finished mode switch would leave the device with no radio at all. |
| Hidden network | Listed as "Hidden network", without its name. | Joining one needs its SSID typed by hand (§3.4). |

### 3.4 Open questions

- **What happens if Remote ID does not revive** on the way back from station mode.
- **Hidden networks**: a form for typing the SSID and security by hand.

---

## 4. Who polls the scanner

`os_core` drives `svc_scan_poll()`, not the apps: the scanner is a service, and
the Settings Wi-Fi screen (which is not an app) sees the same network table the
Wi-Fi app does.
