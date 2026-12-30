# Network

**Included with Aether**

**Needs:** Wi-Fi or Ethernet

Tools for the network you are connected to.

![Network in portrait](../images/apps/net-portrait.png)
![Network in landscape](../images/apps/net-landscape.png)

## What it does

- **Explore LAN** finds the devices on your network, with their name, address
  and maker.
- **Services** lists what they offer, such as printers and players.
- **Ping**, with a graph.
- **Route**: every hop to an address.
- **Ports**: which of 20 common ones answer.

## Good to know

- No answer does not prove that a device is off or a port closed.
- IPv4 only, and only your own network segment.
- A port's usual service is shown; what really answers may be another.

## What it needs

Ethernet is on V1.

## How it works

Network (`app_net`) provides IPv4 tools for the active Ethernet or Wi-Fi
connection. Status lives in [ROADMAP](../ROADMAP.md).
`svc_netscan` owns sockets and blocking queries on PSRAM-backed worker tasks;
LVGL only reads locked snapshots. Opening the app sends no discovery traffic.

## 1. Explore LAN

Explore sends ARP requests to the current segment, limited to the /24 containing
our address on larger networks. The list holds at most 128 hosts. ARP supplies
MAC addresses; locally administered MACs have no inferred IEEE vendor. ICMP
round trips are measured for discovered hosts, but a missing ICMP reply does
not prevent name discovery or prove that a device is off.

mDNS discovery starts alongside ARP. Reverse DNS runs as ARP discoveries arrive,
asking the gateway first and the active resolver second when they differ. The
total DNS wait budget is approximately 125 ms per host. Once service
discovery finishes, NetBIOS queries the remaining unnamed hosts, including
those which do not answer ping. ICMP measurement then completes the scan.

Names have deterministic precedence: **reverse DNS > mDNS hostname > NetBIOS**.
A later, lower-ranked answer never overwrites a higher-ranked name. The detail
view shows the name source independently of the evidence that a host exists.
An unanswered name lookup leaves the IP visible; named rows retain the IP below
and scroll long names on one line.

SSDP's `friendlyName`, manufacturer and model are separate descriptive fields,
not DNS hostnames or inferred operating systems. An SSDP device can remain
listed by IP while its friendly name appears in the detail view.

## 2. mDNS and DNS-SD

The discovery worker sends a PTR query for
`_services._dns-sd._udp.local` to `224.0.0.251:5353`. It binds an ephemeral UDP
port to the active IPv4 address, requesting RFC 6762 legacy unicast replies.
The shared parser validates the transaction, owner, record type, class, TTL and
bounded DNS compression. It preserves TCP and UDP types independently.

Enumerated types are followed by known types absent from the enumeration:
`_http`, `_https`, `_ssh`, `_ipp`, `_printer`, `_smb`, `_airplay`, `_workstation`,
`_ipps`, `_raop`, `_googlecast`, `_hap`, `_spotify-connect`, `_nfs`, and
`_sftp-ssh`, all over TCP. Empty enumeration still runs this fallback list.
Enumeration is capped at 32 types; the UI reports when discovery reaches its
limits instead of suggesting that the displayed services are exhaustive.

Service browsing uses the installed Espressif mDNS component, with three
asynchronous queries outstanding, each with a 1.2-second timeout and a 32-result cap. No new query
starts after 10.8 seconds of browsing; address resolution shares the
approximately 12-second browsing budget. Missing A records trigger a separate
hostname query, cached for the current discovery pass, including negative
answers. Queries already in flight are drained and freed on cancellation.

The catalogue lock serializes firmware discovery for overlapping LAN and
Services jobs. A completed catalogue can be reused for five seconds on the same
backend, address, mask and gateway. A cancelled catalogue is never reused. Each job
merges into its own snapshot: Services does not mutate a LAN scan.
Names and services are published as query batches finish.

The service list holds 64 entries shared by mDNS and SSDP. mDNS entries are
identified by instance and full service type (including transport), not by
hostname. Instance names, hostnames, IP addresses and ports remain distinct.
TXT metadata and IPv6-only addresses are not presented.

## 3. NetBIOS

Only the NetBIOS-over-TCP/IP **Node Status** client is implemented. A wildcard
NBSTAT (`0x0021`) query is sent directly to each unnamed host on UDP 137; there
is no SMB connection, broadcast name sweep, WINS registration or session
service implementation.

At most eight hosts are queried per batch, with a 350-ms receive window and
an approximately six-second global budget. Replies must match the peer,
source port and transaction. The parser validates the question, record owner,
compression, name count and required statistics bytes. It prefers an active
unique workstation name (suffix `00`), falling back to an active unique
file-server name (`20`). Group names, conflicting/deregistering names and
unsupported non-ASCII name encodings do not become hostnames. The unit-ID field
is not used to overwrite an ARP MAC address.

A host without NetBIOS, or with UDP 137 filtered, keeps the name or IP it
already has. NetBIOS is attempted regardless of ICMP results.

## 4. SSDP / UPnP

An `M-SEARCH` for `ssdp:all`, with `MX: 1`, is sent to
`239.255.255.250:1900`. The worker collects replies for 1.5 seconds before
fetching descriptions, preventing slow HTTP responses from hiding other
announcements. It retains at most 16 distinct USNs per pass and caches at most
eight description URLs. USNs distinguish different service/device advertisements
on the same host; repeated advertisements do not duplicate rows.

Announcements remain visible if a description cannot be downloaded or parsed.
Description URLs must be numeric `http://` URLs on the responding IPv4 host.
The firmware binds HTTP to the active interface; redirects and credentials are
not followed. HTTP uses a 500-ms socket timeout, bounded reads and a 16-KiB XML
limit. New description attempts stop after approximately four seconds of SSDP
work; this is an operation budget, not a measured worst-case hardware latency.

The bounded XML tokenizer reads direct fields of the root device, preserving
UTF-8, standard/numeric entities and CDATA. Embedded devices do not replace
the root device's identity. DTDs and external entities are rejected. Unsupported
or oversized descriptions leave the announcement usable without metadata.

Services labels entries as mDNS or SSDP. The port on an SSDP row is the
**description HTTP endpoint**, not a claim about every advertised UPnP service's
control port. Advertised types and manufacturer/model strings are device
claims, not fingerprints established by Aether.

## 5. Simulator and reproducible tests

The simulator's LAN/Services jobs launch `sim/lan_bridge.py` off the LVGL thread.
On macOS it uses the selected host interface, `ping`/`arp` for neighbours,
`dig` for reverse DNS and Bonjour's `dns-sd` for browsing/resolving services.
Enumeration, NetBIOS, SSDP headers, URL validation and device XML use the same
pure C parsers as the firmware, loaded through `libaether_discovery_wire`.
SSDP and mDNS advance concurrently; NetBIOS runs after other name sources.
Cancellation kills the subprocess group, and an address/backend/mask/gateway change cancels a running
job when observed by the UI snapshot poll.

A UI corpus is available without probing the host network:

```bash
cd sim
AETHER_LAN_FIXTURE=../test/host/fixtures/net-discovery.json \
  ./build/aether_sim --shot net /tmp/net-lan.bmp \
  --landscape --click 'Explore LAN' --wait-net-scan
AETHER_LAN_FIXTURE=../test/host/fixtures/net-discovery.json \
  ./build/aether_sim --shot net /tmp/net-services.bmp \
  --click Services --click 'Find services' --wait-net-scan
./build/aether_sim --test-net
./build/aether_sim --test-net --panel tft
```

The fixture selects `192.0.2.10/24` as the simulator's network and supplies
progressive DNS/NetBIOS/SSDP results, duplicate announcements, and a custom
service on TCP and UDP. It tests presentation and result merging; it is not
evidence of a real device responding to the protocols. `--test-net` tests
name precedence, separate metadata, both orientations, concurrent job ownership,
cancellation and a fresh restart. It automatically selects this corpus.

`test/host/run.sh` includes independent RFC-layout vectors, malformed packet
checks and localhost UDP/HTTP responders. Those responders check the actual
simulator transport requests and provide independent NetBIOS, DNS-SD and UPnP
answers to the shared C parsers. They require permission to bind local sockets.

Hardware validation must separately measure naming coverage and latency on V1
Ethernet and hosted Wi-Fi. Simulator screenshots, host packets and a successful
firmware build do not establish those timings or hardware memory behaviour.

### Validation

- The host suite passes, including four localhost transport/XML tests and
  independent known-answer/malformed-input vectors. The wire/merge tests also
  pass under AddressSanitizer and UndefinedBehaviorSanitizer.
- `--test-net` passes on AMOLED and TFT, each in portrait and landscape. The
  six-language font audit reports `0 bad`, and the smoke sweep reports Network
  as OK in both orientations.
- Real host-network DNS-SD enumeration returned 17 types, including an
  `_aether-test._udp` announcement registered with Apple's `dns-sd` for the
  test. The Services helper on the active Ethernet interface emitted 20 mDNS and
  16 SSDP advertisements, with metadata on all 16 retained SSDP entries and a
  limit notice for additional announcements. These counts describe retained
  advertisements, not unique devices or exhaustive coverage.
- Discovery has not been measured on the device; the V1 build and the host
  counts do not replace that check.

## 6. Other tools and boundaries

Ping, Route and Ports accept IPv4, DNS names and `.local` targets. Route matches
Time Exceeded replies to the original ICMP probe. Ports checks the documented
20 common TCP ports; its conventional labels are not service fingerprints.
Those three diagnostic jobs have their own simulator UI fixtures.

Discovery is IPv4 and local-link only. It does not implement IPv6/NDP, LLMNR,
OS fingerprinting, persistent first/last-seen tracking or routed discovery.

Wire references: [RFC 6762](https://www.rfc-editor.org/rfc/rfc6762.html),
[RFC 6763](https://www.rfc-editor.org/rfc/rfc6763.html),
[RFC 1002](https://www.rfc-editor.org/rfc/rfc1002.html), and
[UPnP Device Architecture](https://upnp.org/specs/arch/UPnP-DeviceArchitecture-v2.0-20140901.pdf).
