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

## 2. The Wi-Fi screen

Settings › Network › Wi-Fi answers three questions in the order they are asked:

| Part | What it shows |
|---|---|
| Wi-Fi switch | The station toggle (§3.1). |
| The card | The joined network: name, *in use* or *standing by* (amber, with "Ethernet has priority" when a cable carries the traffic), and IP · dBm · channel. While a join runs, its phase; otherwise *Not connected* or *Wi-Fi off*. Tapping it opens the joined network's screen. |
| Known networks | Saved networks in range, strongest first, then saved networks not heard now ("Saved · not in range"). A hidden network is always in the second group: its beacons never carry the name it was saved under. |
| Other networks | Everything else, then **Join a hidden network…** (§3.4). |

Each row is two lines, the name and the security under it, with the signal's
bars and dBm at the right ([Signal](components/signal.md)) — a hidden network adds its channel, which is the only other thing that tells
two of them apart. Tapping a row joins; the (i) opens §2.1. The joined network is
not listed again under the card. The list is built when the screen opens; the
card is rewritten every second.

The joined network's screen holds what the card leaves out: state, signal and
its last 60 s, PHY and channel, security, BSSID, then IP, mask, router and DNS,
then *Connect automatically*, *Share with a QR code*, *Disconnect* and *Forget
this network*. Security, BSSID and the trace come from the scanner matched by
name, so a hidden network shows the rest without them. The QR code needs the
saved password and is not offered for an enterprise network, whose identity the
format cannot carry.

### 2.1 The information screen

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
support WPA2, WPA3-Personal (SAE), WPA2/WPA3-Enterprise, OWE and PMF. The
co-processor image (`coproc/firmware/sdkconfig.defaults`) builds in SAE with
H2E and SAE-PK, Enterprise, OWE and PMF, and leaves out the Enterprise 192-bit
suite and the access-point side. `sta_connect()` offers PMF and both SAE
password derivations (hunt-and-peck and hash-to-element), so a WPA3-only
network, one in H2E-only mode and a transition-mode network (which joins with
WPA3) all take the same single password. The one thing this device cannot join
is a **captive portal**, because it has no browser.

**Roaming** between the access points of one network is the co-processor's
alone. The image builds in 802.11k (radio measurements), 802.11v (BSS
Transition Management), MBO and 802.11r (Fast BSS Transition), and
`sta_connect()` enables all four for every join; on an AP that offers none of
them nothing changes, and a network that advertises only FT key management
joins at all only because of 11r. The station moves when the **access point
steers it** (a BTM request): IDF's supplicant disconnects with reason 12 and
joins the AP it was pointed at, using FT where the network offers it — no
full handshake, and for Enterprise no EAP exchange per AP. `sta.c` keeps
reporting `CONNECTED` through that gap, so the P4 neither tears the station
down nor restarts DHCP for an address that stays valid; frames sent meanwhile
are lost and TCP resends them. A roam that has not landed within 10 s is
reported as the failure it then is. The station does **not** roam on its own
when the signal weakens: that is IDF's experimental roaming app, not built in.

The form has three shapes, chosen by `scan_auth_credentials()`:

| Shape | Networks | What is asked |
|---|---|---|
| `SCAN_CRED_NONE` | open, OWE | nothing — but opposite warnings: open traffic is readable by anyone, OWE gives every client its own key |
| `SCAN_CRED_PSK` | WPA, WPA2, **WPA3**, transition, WAPI, WEP | one password. WPA3 is a WPA2 network with a better handshake and needs no extra field |
| `SCAN_CRED_ENTERPRISE` | WPA2/WPA3-Enterprise, the 192-bit suite | identity, username, password — and the warning that without a CA certificate nothing checks who is at the other end |

An **Enterprise join** is PEAP or TTLS with MSCHAPv2 inside, the method the
access point offers. The username is what makes a join Enterprise: the form
refuses to join without one, a lone identity stands in for it, and an empty
identity sends the username as the outer identity. The three fields go from
`svc_net_wifi_join_eap()` through `net_wifi_ops.begin` to `coproc_sta_connect()`,
which appends them to `RID_LINK_REQ_STA_CONNECT` (rid_link.h has the layout).
On the co-processor `sta_connect()` arms `esp_eap_client` with them, enables
802.1X and floors the threshold at WPA2-Enterprise, so the credentials are
never offered to a PSK network of the same name; every personal join disarms
it again. There is **no CA certificate**, so the server is not authenticated —
which is the form's warning — and EAP-TLS (a client certificate) is not
offered. A refusal by the RADIUS server reads as "Incorrect password."
(`WIFI_REASON_802_1X_AUTH_FAILED`). The 192-bit suite is listed because
it is what the scanner hears; the image does not build it in, so such a
network refuses the join.

The Enterprise fields are an **appended tail** rather than a new request, so
either side may be the older one: a co-processor that predates the tail reads
the SSID and key and ignores the rest, and a P4 that predates it never sends
one. The P4 pushes its own co-processor image at boot (`os_update_boot()`), so
a mismatch lasts until that update.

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
| Hidden network not found | "Can't find "<name>". Check the name, capitals included, or move closer." | A mistyped name and a network out of range fail the same way, so both are named. Back returns to the form with the name still typed. |

### 3.4 Hidden networks

A hidden network leaves its name out of its beacons, so nothing the scanner hears
can be tapped to join it. **Join a hidden network…** opens a form: the name, the
security (None, WPA2/3, Enterprise — the same three shapes as the table in §3),
the fields that shape needs, and *Connect automatically*. A "Hidden network" row
from the scanner opens the same form with the security it was heard using
already chosen.

The co-processor needs nothing extra: `sta_connect()` configures the SSID and
`esp_wifi_connect()` probes for it by name, so a hidden network associates as a
visible one does, and `svc_net_wifi_autojoin()` rejoins it the same way, since
the walk uses the saved name and never the scan table.

The name is checked before anything is stored or sent: empty is refused, and so
is anything over 32 **bytes** (an "ñ" costs two, which the text field's
character limit cannot see). It is typed with capitalisation off — an SSID is
literal text. After *Join* the ordinary join screen takes over (§3.2, §3.3).

### 3.5 Open questions

- **What happens if Remote ID does not revive** on the way back from station mode.

---

## 4. Who polls the scanner

`os_core` drives `svc_scan_poll()`, not the apps: the scanner is a service, and
the Settings Wi-Fi screen (which is not an app) sees the same network table the
Wi-Fi app does.

**On a network, a survey has to be asked for.** The co-processor's one radio
stops listening to every channel when it joins, so the table would empty in a
minute (`SVC_SCAN_NET_TTL_MS`). The two screens that list networks, Settings and
the Wi-Fi app, call `svc_net_wifi_scan()` on every tick while they are open, and
`net_hosted.c` runs a survey at most once every 8 s. It is an active scan that
steps off the working channel, so nothing else asks for one: Espectro would see
its probes in the band it measures. `sta.c` reports each network's width and PHY
from the driver's record, as the sniffer does from the beacon.
