# Wi-Fi: joining a network, and where the password lives

> **Reasoning, not status.** What is built and verified lives in
> [ROADMAP.md](ROADMAP.md) (Phase 5). The station itself runs on the
> co-processor ([COPROCESSOR.md](COPROCESSOR.md)): it associates and moves
> layer-2 frames over the link, and DHCP, DNS, TLS and every socket live on the
> P4 (`coproc/firmware/main/sta.h`, `components/svc_net`).

This records the five decisions taken before the join flow was written, the one
that was later overruled, and the open eFuse decision behind encrypting stored
passwords.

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

[COPROCESSOR §3](COPROCESSOR.md) decided that credentials live on the P4, in
NVS. Going to implement it revealed that half of that was never built:

- `partitions.csv` has **no `nvs_keys` partition**.
- Neither `CONFIG_NVS_ENCRYPTION` nor `CONFIG_SECURE_FLASH_ENC_ENABLED` is set.
  What `sdkconfig` *does* carry is `CONFIG_SOC_FLASH_ENC_SUPPORTED` and its
  siblings — those are **chip capabilities, not configuration**, and they are
  easy to skim and mistake for the real thing.

A password stored today is readable by anyone who dumps the flash.

It is a partition-table and eFuse change, so it is cheapest before devices
hold data. §1.3 is where it stands.

### 1.2 Why it never reconnects on its own

On a phone, rejoining as you walk in the door is convenience. Here it means the
device **switches the aircraft receiver off by itself**, silently, and the
reason — you are near your router — is not evident when you notice. So the
password is remembered to save retyping it, and joining stays an explicit act.

The asymmetry with airplane mode is deliberate. Leaving airplane mode restores
**nothing**, because restoring would mean transmitting unasked. Disconnecting
from Wi-Fi **does** bring Remote ID back, because it only receives — and because
that is what makes the trade acceptable: the warning beforehand can promise it.

### 1.3 The eFuse decision, deferred on purpose (2026-09-04)

Going to implement the encryption turned up two things worth writing down
before anybody argues them again.

**The passwords were never in NVS.** §1.1 decided they would live in NVS and
`net_creds` put them in a LittleFS file, so "turn on NVS encryption" would not
have protected them at all. They are in NVS now, as one blob of the same text —
unencrypted, but where encryption can reach them. That move was worth making
ahead of the decision: afterwards it is a rebuild, whereas from a file it would
have been a data migration on a device somebody is already using.

**An eFuse is a one-time bit inside the SoC, not an address in flash.** That
distinction decides the whole question, because the two key-protection schemes
differ enormously in what they cost:

| Scheme | eFuses | Can you still flash by cable? |
|---|---|---|
| **HMAC** (`NVS_SEC_KEY_PROTECT_USING_HMAC`) | one key block of six, purpose `HMAC_UP` | **yes, unchanged** — the IDF docs say this scheme reaches secure storage *without* flash encryption |
| **Flash-encryption-based** | the flash key in `BLOCK_KEY0`, read- and write-protected, plus `SPI_BOOT_CRYPT_CNT` | development mode: only encrypted images, a counted number of times. **Release mode: never again — new plaintext images can ONLY arrive over OTA** |

Two things that look like differences and are not:

- *"Encrypting the file ourselves avoids the eFuse."* It does not. The key has
  to come from somewhere, and every somewhere that is not a read-protected
  eFuse — baked into the image, derived from the MAC, derived from anything the
  flash dump also contains — is obfuscation rather than encryption. The only
  eFuse-free answer that is honest is a passphrase typed at boot.
- *"A file can hold several networks and NVS cannot."* Both hold sixteen. The
  file already did; `NET_CREDS_MAX` has always been 16.

So the real choice is between **NVS + HMAC** (one eFuse block of six, Espressif's
crypto, cable flashing unaffected, and the existing NVS contents become
unreadable once) and **not storing passwords at all**, which is what §1.1
originally asked for and §3 overruled. The second has got *less* attractive
since: Wi-Fi is about to be the AIR's only route to the network, so it will be
used far more often than when that trade was made.

**Deferred.** Nothing is burned, and the storage move means nothing has to be
migrated when it is decided.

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

`scan_phy_str()` moved from `app_wifi` into `scan_table` while building this. A
second copy is exactly how the "nax" bug comes back — 11n and 11ax concatenated
with no separator — and this project has been bitten three times already by one
derivation living in two places.

---

## 3. Joining a network

Three screens, every failure distinguished, `svc_net` carrying two backends
(Ethernet and Wi-Fi) behind one status, and passwords remembered.

**Decision 1 is overruled, deliberately and with the debt written down.** §1.1
made encrypted NVS the prerequisite for storing a password. The encryption needs
a board — both key-protection schemes burn eFuses irreversibly (ARCHITECTURE
§7.8) — and holding the feature hostage to it means retyping a twenty-character
WPA key every single time. So passwords are stored **unencrypted** (first in
`os_store`, in NVS since §1.3), and:

- the screen where a password is typed says so, in as many words;
- the file itself carries the warning in its header comment;
- `net_creds.h` opens with what must happen before this ships.

The thing §1.2 forbids is still forbidden: remembering the password and
remembering to *connect* are different promises, and only the first is kept. A
saved network comes back with its password in the field and still waits to be
told to join, because rejoining unasked would switch the aircraft receiver off
by itself.

**Decision 5's "WPA3 unsupported" failure is gone, because it was wrong.** The
[C5](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-guides/wifi-security.html)
and
[C6](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c6/api-guides/wifi-security.html)
both support WPA2, WPA3-Personal (SAE) with `CONFIG_ESP_WIFI_ENABLE_WPA3_SAE` on
by default, WPA2/WPA3 transition selected automatically, WPA3-Enterprise, OWE,
PMF optional and required, SAE-PK and H2E. The only thing this device genuinely
cannot join is a **captive portal**, because it has no browser.

So the join form has three shapes, chosen by `scan_auth_credentials()`:

| Shape | Networks | What is asked |
|---|---|---|
| `SCAN_CRED_NONE` | open, OWE | nothing — but opposite warnings: open traffic is readable by anyone, OWE gives every client its own key |
| `SCAN_CRED_PSK` | WPA, WPA2, **WPA3**, transition, WAPI, WEP | one password. WPA3 is a WPA2 network with a better handshake and needs no extra field |
| `SCAN_CRED_ENTERPRISE` | WPA3-Enterprise, the 192-bit suite | identity, username, password — and the warning that without a CA certificate nothing checks who is at the other end |

`net_wifi_ops` is a seam in the shape of `mesh_phy`: the simulator fills it,
the co-processor fills it on the board (`net_hosted.c`), and nothing above
changes. In the simulator `AETHER_WIFI_RESULT` picks the outcome, which is what
makes every failure screen reachable — you cannot ask a café to put up a
captive portal at the moment you want to check the wording.



### 3.1 The warning comes before the password

> **Superseded, and the analysis below is kept for its reasoning only.** The
> screen is gone (a full-screen warning between somebody and the thing they
> asked for teaches people to tap through warnings), and the cost it named
> turned out to be smaller than stated: a station stops the **Wi-Fi survey**,
> not Bluetooth, which coexists with it. Remote ID and Wi-Fi remain exclusive
> at the toggle, so there is no state in which a warning would have anything to
> warn about. See [COPROCESSOR §14](COPROCESSOR.md).

The step a phone does not need. Joining **stops Remote ID** — one Wi-Fi MAC
cannot both hop channels and hold an association — and the user cannot deduce
that. Asking for the password and warning afterwards is the wrong order:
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
| Airplane mode on | Already covered by the five-second message that exists. | Turn it off, or switch just Wi-Fi back on. |
| Co-processor not responding | "The radio co-processor is not responding." | The ugly one: it must **return to sniffer mode and confirm Remote ID revives**. A half-finished mode switch leaves the device with no radio at all. |
| Hidden network | Does not appear in the list, by definition. | Needs "Other network…" with the SSID and security typed by hand. Separate screen. |

### 3.4 Still to settle

- **Saved networks in the list.** iOS separates "My networks" from "Other
  networks". With decision 2 the split is still useful as a record of which
  passwords are known, but it does not matter until there are passwords.
- **Retries**: how many, and how long to wait before giving up.
- **What happens if Remote ID does not revive** on the way back from station mode.

---

## 4. What this work exposed

**`svc_scan` was not fully a service.** Starting it had been centralised weeks
earlier, but the *poll* was still an app's side effect: four apps called
`svc_scan_poll()` from their own timers and nothing else did. The Settings Wi-Fi
screen was the first non-app consumer, and it showed zero networks while the
scanner was running and had heard twelve. `os_core` drives it now.
