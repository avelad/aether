# NFC

**Included with Aether**

**Needs:** microSD · Keyboard accessory, except on the AIR

Reads contactless cards and tags, keeps them on the microSD, writes them back
and acts as them. The files are the same as a Flipper Zero's.

![NFC in portrait](../images/apps/nfc-portrait.png)
![NFC in landscape](../images/apps/nfc-landscape.png)

## What it does

- Identifies NFC-A, B, F, V and ST25TB cards.
- Reads MIFARE Classic, Ultralight, NTAG, NFC-V, ST25TB, DESFire and Type 4
  cards, with the keys you have or the dictionaries it carries.
- Saves, names, renames and deletes cards.
- Writes a saved card back, or clones it onto a magic card, checking every
  step.
- Emulates a card's identity and, for many Ultralight, NTAG and Classic cards,
  its memory.
- Recovers missing MIFARE Classic keys from one that works.

## What each board can do

| | V1 and V2 | AIR |
|---|---|---|
| **Reader** | On the keyboard accessory | Built in |
| **Identify, read and write** | ✅ | ✅ |
| **Emulate an Ultralight or NTAG** | Its memory | Its memory |
| **Emulate a MIFARE Classic** | Its memory, when every block and key was read | Its identity only |
| **Emulate an NFC-V card** | Its memory | — |

The AIR has not been tried on real hardware yet.

## Good to know

- A partly read card is always shown as partly read.
- Some protected Classic cards need a computer to work out the key.
- FeliCa cards are identified, not read, and transport cards show no balance.
- Use it only on cards that are yours.

## How it works

> **Design and structure, not status.** What works on hardware lives in
> [ROADMAP.md](../ROADMAP.md) (section K). This document is why NFC runs
> Flipper's code, how the port is put together, and the traps it handles.

V1 and V2 carry the ST25R3916 on the keyboard accessory over SPI, so `app_nfc`
is hidden without that accessory (`needs_keyboard`). The AIR carries the same
chip onboard over I2C, and builds and registers the same app without the
keyboard gate.

| Board | Transport | IRQ | App requires keyboard |
|---|---|---|---|
| V1 | Accessory SPI | GPIO 26 | Yes |
| V2 | Accessory SPI | GPIO 27 | Yes |
| AIR | Onboard I2C, `0x50`, SDA 9 / SCL 10 | GPIO 13 | No |

The AIR's driver exposes `InitSt25r3916()` but does not call it from its normal
`Init()`. Aether calls it before the UI starts, then puts the chip in low-power
mode; the NFC lifecycle wakes the reader for an operation and sleeps it
afterwards. The board layer selects the AIR's driver and uses the chip's
low-power API directly; V1/V2 use the accessory driver and its readiness check.
Each IRQ number is checked against LILYGO's C++ configuration with a
`static_assert` in `board_nfc.cpp`.

The Flipper bridge keeps its buffered command windows on every board. V1/V2
flush them as one hardware-CS SPI transaction. The AIR uses the initialized RFAL
I2C device: writes send the command and payload together, and reads use a
command write followed by a repeated-start read, without SPI dummy clocks. The
vendored Flipper code is the same on all three. During a Flipper operation the
RFAL bus device stays alive; a Deinit/Init cycle restores RFAL and its IRQ
handler afterwards.

`python3 test/host/run_nfc_transport.py` checks both register banks, test
registers, the 512-byte FIFO, passive-target memory (including its prepended
byte), direct commands and failed reads against ST's command format on all
three variants. `python3 test/host/run_nfc_ui.py` checks visibility, real NFC
label taps and accessory removal in both orientations, on both V1/V2 panels
and the AIR's TFT. These are host checks; the AIR's RFAL/Flipper read, write
and emulation paths need real tags and a reader on an AIR board.

The AIR's I2C and power helpers are compiled only into the AIR image; V1 and
V2 retain the SPI transport. The AIR shows 25 apps without a
keyboard, so its 24-tile landscape launcher has two pages; portrait fits one.

## Two stacks, one chip

- **ST's RFAL** does discovery and the simple memory reads and writes: NFC-A/B/F/V
  and ST25TB, identification from SAK/ATQA and memory dumps for T2T / NFC-V /
  ST25TB. FeliCa Lite-S, Japan IC and Octopus discovery also read public
  blocks. Other FeliCa models and non-ISO-DEP NFC-B discovery provide identity. Type-4B
  application reads keep RFAL ownership throughout; Type-4A content uses the
  Flipper path below. RFAL
  is driven from a **dedicated task calling the RFAL worker every 1 ms**, which
  is LILYGO's own cadence; ticked from the LVGL timer in 30 ms bursts, NFC-A
  works but the B/F/V anticollision fails in the gaps.
- **Flipper Zero's stack** does MIFARE Classic read, recovery and write,
  Ultralight/NTAG reads and restoration, magic cloning, Type-4A activation and
  all card emulation. `board_nfc` hands the chip between the two (see *The chip
  handoff*).

## Why Flipper's stack

The ST25R3916 is the chip the Flipper Zero uses, and Flipper's NFC stack is a
proven implementation of exactly the hard parts — MIFARE Classic's Crypto1
framing and the dictionary attack — under the same licence (GPL-3.0). It is
vendored verbatim, so an upstream sync is a copy.

## Layout

- `libraries/flipper-nfc/` — Flipper's tree, **verbatim**. Never edited. Refreshed
  by re-running `tools/vendor-flipper-nfc.sh` (records the upstream commit in
  `UPSTREAM.md`). This is `lib/nfc/` (the poller/scanner framework, every protocol,
  the helpers), `lib/drivers/st25r3916*` (the register driver), `lib/toolbox/`
  (bit_buffer, simple_array), `lib/bit_lib/`, and `lib/digital_signal/`.
- `components/flipper_core/` — **ours**, shared with sub-GHz: the chip-free Furi
  shim (threads, flags, mutexes, `FuriString`, GPIO sentinels) and the vendored
  `flipper_format` + stream layer over a Storage shim ([SUBGHZ.md §4.4](SUBGHZ.md#44-sub-is-flippers-format-for-real)).
- `components/flipper_nfc/` — **ours**: the ESP-IDF adaptation — the SPI bridge,
  the `furi_hal_nfc` rewrite, Classic recovery, Ultralight and magic runners, native file
  adapters and public DESFire/Type-4A readers. This is
  the only NFC-specific code Aether maintains.
- `tools/flipper-nfc-patches/` — the few patches re-applied on top of the
  verbatim tree by the vendor script.

## The seam (what the shim provides)

Flipper's NFC code is written against Furi, its own OS layer. Furi's concurrency
is built on FreeRTOS — which ESP-IDF also is — so most of it maps cleanly. The
shim has three parts, in dependency order:

1. **Furi core → ESP-IDF/FreeRTOS.** `<furi.h>` and friends:
   - `furi_check` / `furi_assert` / `furi_crash` → assert + `esp_system` abort.
   - `FuriString` → a compact string over a heap buffer.
   - `FuriThread`, `FuriMutex`, `FuriMessageQueue`, `FuriEventFlag`, `FuriTimer`
     → thin wrappers over FreeRTOS tasks / mutexes / queues / event groups /
     timers. `furi_thread_flags_*` are per-thread (one event group per task), for
     the sync API's cross-thread signal.
   - `furi_delay_ms` → `vTaskDelay`. `furi_hal_random_*` → `esp_fill_random`.
   - `furi_record_open/close` — a couple of call sites, minimal.
   - `flipper_format` and the stream layer are real, in `flipper_core`;
     `keys_dict` streams six-byte keys from microSD, with the embedded system
     dictionary as fallback. Malformed entries are skipped.

2. **`furi_hal_spi` / `furi_hal_gpio` → ESP-IDF.** SPI master on the ST25R3916's
   bus and pins, shared with the RFAL path, and GPIO + an ISR on the chip's IRQ
   line.

3. **`furi_hal_nfc` → Aether's ST25R3916 HAL.** The transceive engine: init, field
   on, the ISO14443-A poller frames, **transmit-with-custom-parity** and the
   IRQ-driven RX. Written for ESP-IDF against the vendored `st25r3916` driver,
   using Flipper's `targets/f7/furi_hal/furi_hal_nfc*.c` as the register/IRQ
   reference (that file is STM32-specific, so it is a reference, not a copy).
   The two STM32-specific pieces are rewritten for the P4: the IRQ is a per-board
   GPIO ISR feeding a FreeRTOS event group (`hal/flipper_hal_nfc_irq.c`), and the
   FWT/BlockTx timers are `esp_timer` one-shots (`hal/flipper_hal_nfc_timer.c`).

On top of the HAL, a trimmed `nfc_poller_defs` registers only the protocols the
port drives: `iso14443_3a`, `iso14443_4a` and `mf_classic` for reading and writing, and the
listeners of *Emulation* below.

The NFC app presents protocol metadata, memory and summaries for recognized
transport cards. NFC-F identifies FeliCa Lite-S from PMm
and reads its public blocks over RFAL. Read data accepts the card's 16-byte
2K3DES key as 32 hexadecimal characters. The reader checks IDm and PMm, writes
a fresh authentication challenge, verifies the card's MAC and authenticates to
the card before reading protected blocks. Only the authentication commands
write to the physical card. The memory viewer identifies each block by address
and shows unavailable bytes as `--`.

NFC-V uses RFAL for generic ISO15693
and ICODE SLIX polling, with native Flipper models for storage and emulation.
The official
[reading guide](https://docs.flipper.net/zero/nfc/read) is the functional baseline;
its coverage and the remaining integration work are tracked in ROADMAP §K.

## Selective reading

**Reading type** in **Read** defaults to **Automatic** each time the app opens.
Select NFC-A, NFC-B, FeliCa, NFC-V or ST25TB to restrict RFAL to that
technology. The MIFARE Classic, Ultralight/NTAG, DESFire and Type 4A choices
resolve up to five NFC-A candidates and activate matching ones. DESFire is
distinguished from the generic Type 4A choice by its read-only native version
command. A hybrid card can be read and saved separately for each responding
identity and protocol, including when two personalities share a UID. Further
Classic, Ultralight and ISO-DEP reads can select the resolved
stable NFC-A UID directly using CRC-checked cascade frames. Random NFC-A
identifiers use ordinary activation.

Applying a new choice restarts discovery. When a selected type has no response
yet, the app keeps looking and offers **Back to automatic**. The selection is
kept for successive reads while the app is open. Host transcripts cover
directed activation and DESFire probing. The simulator covers the hybrid
workflow and the NFC-V privacy shortcut in both orientations. Physical hybrid
cards remain an on-air check.

## Transport cards

**Transport data** opens a summary for a recognized live capture or saved
`.nfc`. Bip! (Classic 1K) shows balance in CLP, transfer-window end, and up to
three top-ups and three fare charges. Troika (Classic 1K/4K) groups decoded
Metro, Ediny and TAT tickets and shows their recorded balance, trip counts and
validity fields when the ticket layout supplies them. Opal (DESFire) shows
balance in AUD, weekly journeys and the last transaction time. ITSO (DESFire)
shows the card number and expiry date. Clipper (DESFire plastic and mobile
application layouts) shows the serial number, USD balance, wallet update time
and up to 16 indexed fares with operators and boarding times in UTC.
Podorozhnik (Classic 1K/4K) shows the RUB balance, total trips taken, most
recent ride and fare, and most recent top-up.

myki (DESFire) shows the card number reconstructed from the public metadata
file. TRT Tianjin Metro (Ultralight) shows the stored amount in CNY and purchase
time after verifying the redundant sale record. Moscow Social Card (Classic
1K/4K) shows the checked card number, expiry month and decoded Metro and surface
tickets. Zaragoza's Tarjeta Bus and Tarjeta Lazo (Classic 1K and 4K) show the
printed card number and up to six recent transactions. Stored-value cards show
the EUR balance and paid fares; personal Tarjeta Bus cards show the captured
subscription periods. The Classic reader includes the published Zaragoza keys
for the sectors holding these records. The layouts follow the
[Zaragoza and Aragon transport card specification](https://git.hloth.dev/hloth/zgz-transport).

Valencia SUMA and Móbilis issued by Renfe (Classic-compatible 1K/4K) are
identified by two sector keys. The summary shows remaining journeys when the
counter record is present. The ISO14443-4A T-mobilitat profile displays the
serial and check letters from the activation response, even without NDEF.
Both layouts follow [Metroflip](https://github.com/luu176/Metroflip).
The CRTM Madrid profile recognizes the DESFire BIT application by all 12
file IDs, types and sizes in a
[Multi card capture](https://blog.jupiterstation.net/2026/02/01/Flipper-101-Uses/#021-nfc-mifare-desfire).
It shows the file-read count and reports protected content. The Barcelona and
Madrid profiles do not decode tickets.

Renfe's regular Classic format shows the card dates and the remaining Bono 10
journeys when the corresponding records are present. CharlieCard selects the
active purse before displaying the USD balance, usage count and dates. Go card
shows the signed AUD purse, expiry and top-ups. SmartRider shows its AUD purse,
serial and fare history. Metromoney shows the GEL purse and card number.
Troika + Podorozhnik shows the two wallets separately. Umarsh shows the RUB
purse, card number and recorded dates. The layouts follow
[Metroflip](https://github.com/luu176/Metroflip) and Flipper's supported-card parsers.

Intertic 512AT tickets with the French `0x10` layout show remaining journeys,
expiry and the last recorded validation. Dubai's nol profile shows the card
number from its public DESFire file. T-money reads the KRW balance with a
read-only ISO 7816 command. On supported Calypso Navigo, OPUS and Rav-Kav cards,
the public content reader captures the Environment and attempts to read
contracts, counters and up to three recent event records where available. The
transport view shows contract validity and event times, plus remaining rides
for supported Navigo tickets and the Rav-Kav balance. Dates and counts are
shown only for records that were captured and match the profile layout. These
layouts follow [Metroflip](https://github.com/luu176/Metroflip) and
[Metrodroid](https://github.com/metrodroid/metrodroid).

Japan IC cards in the Suica family show the JPY balance and recent transaction
dates from service `090F`. Octopus displays the HKD balance from service
`0117` using the current deposit offset. Their public blocks are stored in
the native FeliCa Standard format. The layouts follow
[Metrodroid](https://github.com/metrodroid/metrodroid).

Classic recognition checks the known sector keys and only interprets blocks
marked as read. Zaragoza profiles verify the product code and block checksum.
DESFire recognition checks the application ID, expected file
types and available record bytes. The summary is computed from the captured
bytes and reflects the data stored on the card at capture time.
The layouts follow Flipper's
[supported-card parsers](https://github.com/flipperdevices/flipperzero-firmware/tree/dev/applications/main/nfc/plugins/supported_cards).

## Other card profiles

The memory view also interprets the supported-card layouts from
[Flipper Zero](https://github.com/flipperdevices/flipperzero-firmware/tree/dev/applications/main/nfc/plugins/supported_cards).
Aime and Banapass show captured access codes, checksums and applicable value
blocks. Amusement IC on FeliCa Lite-S shows the issuer and access code, and
Skylanders shows the figure ID and the name from Flipper's catalog. Disney
Infinity is recognized by its UID-derived key. Gallagher and HID decode the
captured credential fields. H World shows room and dates when present, while
Saflok, Onity, VingCard and HI! expose their verified identity. All-In-One shows
the serial and the remaining rides for layouts A and D. Microel, MiZIP and
WashCity show captured balances. MyKey shows its serial, production date,
operation count and available credit history.

Classic profiles check the captured block and key validity maps before using
a field. Public UID-derived Classic keys for the supported formats are tried
only during an explicit Classic data read. These profiles expose captured data
through the existing memory view and do not change the native file format.

## Key dictionaries

**Dictionaries** sits beside **Read** and **Saved**. It separates Classic
six-byte keys from Ultralight C sixteen-byte keys. Personal keys can be added
or deleted and are masked until explicitly revealed. The system view lists
the embedded Flipper dictionaries and the Classic profile keys as read-only.

The editor and the readers share `/sdcard/nfc/keys.txt` and
`/sdcard/nfc/mf_ultralight_c_dict_user.nfc`. It validates hexadecimal input,
rejects duplicates, and publishes changes through a flushed temporary file
with a recoverable backup. The standard Classic reader tries the first 512
personal keys. The Ultralight C dictionary action tries personal keys before
the embedded dictionary. Weak nested recovery publishes verified Classic keys
through the same storage path.

## MIFARE Classic

**Reading.** `board_nfc`'s MIFARE Classic path runs on Flipper's poller
(`components/flipper_nfc/flipper_nfc_mfc.c`); the app keeps its UI, store and
dictionary. The read runs Flipper's **async Standard dictionary attack** (its
state machine and key reuse), in one RF field session for the whole card:
`flipper_nfc_mfc.c` allocates an `nfc_poller`, answers its `RequestKey` events
from the dictionary, and extracts the found keys and read blocks from
`nfc_poller_get_data`. A 1K reads **16/16 sectors in ~5.5 s** against the full
dictionary (V1). Read data uses Standard mode; Recover keys uses Enhanced mode.

**Dictionary order.** The reader tries personal keys, bounded sector-specific
candidates for the supported arcade and vending profiles, the built-in Zaragoza
and Renfe profile keys for the detected Classic geometry, then Flipper's
`mf_classic_dict.nfc` (~2000 keys). The upstream asset is embedded in flash and
streamed to the poller line by line. Extraction iterates the
layout observed by the poller at `RequestMode`, bounded by the caller's buffer
capacity, and checks per sector and block what was actually found.

**Dictionary seed.** Each Standard sweep starts with the poller's observed
UID/ATQA/SAK and detected type, while its key and read-block maps start empty.
Classic data, poller and listener allocations follow Flipper's zeroed-memory
contract. Recycled heap bytes cannot become assumed keys or readable blocks.
The seed preserves the identity used for Crypto1's CUID.

**Capacity.** Mini, 1K and 4K use 5/16/40 sectors and 20/64/256 blocks. The first
32 sectors of a 4K have four blocks each; its final eight have sixteen. The
physical dump occupies 320/1,024/4,096 bytes in PSRAM; validity covers 256 blocks
and each known-key map covers 40 sectors. Identity comes from the card read by
the poller, including when it differs from the discovery result.

**Writing.** `flipper_mfc_write` restores only data blocks marked as read in the
saved file, using explicitly known keys stored in its trailers. Each write is
read back and compared. Complete means all 14/47/215 data blocks verified for Mini/1K/4K; any subset
is partial, with progress based on verified blocks. Trailers and block 0 are
never written. Unread blocks are never restored as zeroes.

**Synchronization.** The **Sync** menu on a complete saved Mini, 1K or 4K
shows which copy is active and switches between the original and modified
memory. Opening a saved card selects its modified copy when present.
**Update from card** reads all data blocks into a modified copy and publishes
only a complete result. **Write to original card** writes and verifies only
data blocks that differ between the saved copies. It skips blocks that already
match the requested data, so the write can be retried after an interruption.
The poller checks UID, ATQA, SAK, geometry and the manufacturer block against
the saved original, and checks the radio identity again on each activation
used for a block transfer. The original capture and any modified copy remain
available after writing. **Discard changes** removes the modified copy from
the microSD and selects the original.

## Classic key recovery

Recover keys starts from the selected card's known blocks and keys, checks its UID
against the presented card, and runs Flipper's enhanced nested state machine.
At least one working key is required for authenticated nested collection. The
embedded dictionary and `/sdcard/nfc/keys.txt` can supply that starting key.
Backdoor probes are excluded from this path.

Weak-PRNG nonce pairs are solved on the P4 with a bounded low-memory Crypto1
search adapted from the GPL-3.0 FlipperMfkey core. A jump-ahead PRNG preserves
Flipper's nonce calibration while avoiding repeated linear scans. Calculation
runs below the UI priority, yields regularly, and checks cancellation. Each
candidate must authenticate against the same UID in a separate RF read before
it is added to the result or appended to `keys.txt`. Capturing a response alone
does not increment the verified-key count.

Each session reserves a fresh `<uid>-NNNN.nested.log` on microSD. Native weak
and hard-nonce records include sector, key type, CUID, nonce, keystream and
parity. Storage failures stop the operation with an error; they never enter
upstream's assert-on-log-failure handler. Hard/static-encrypted captures that
the on-device solver cannot process are reported as requiring an external
calculation. There is no on-device hardnested solver or Darkside path. Supplying
externally recovered keys in `keys.txt` lets Read data authenticate and read them.

`run_nfc_recovery.py` checks independently generated mfoc key/keystream vectors
and cancellation under ASan/UBSan. `run_nfc_recovery_port.py` checks exact native
weak/hard log records, distinct sessions, storage failure, dictionary parsing and
PRNG/calibration known answers. These tests do not measure RF nonce collection, calibration
accuracy or computation time on a physical P4. The port-owned calibration
keeps only successful samples, bounds PRNG distances and retries failed
calibration three times before returning an error.

## DESFire and Type-4A/B content

Read public content activates ISO14443-4A, captures ATS, then identifies DESFire
with its native version response or selects the NFC Forum NDEF application.
The ISO-DEP seam handles request/response chaining, retransmission and bounded WTX;
ISO 7816 NDEF commands handle GET RESPONSE and corrected-Le retries.
Request fragments fit the minimum sixteen-byte frame size. NFC-B discovery
offers the same content actions when ISO-DEP is activated. Its read task uses
RFAL APDU exchange, calls the owning worker every millisecond and deactivates
before releasing the chip. The result captures the active session's PUPI,
which may change on another field activation.

DESFire exposes version/free-memory information, application IDs, key settings,
key versions, file IDs and file settings. Plaintext files with free read access
can supply standard/backup bytes, values and linear/cyclic records. Reads are
bounded to 32 applications, 32 files per application, 4 KiB per file and 12 KiB
of captured bytes. Protected files without a usable key and content beyond
these limits are marked incomplete.

Read with options accepts an application AID, key number and known key for
DES, 2K3DES, 3K3DES, AES-128 EV1 or AES-128 EV2. D40/EV1 mutual authentication checks the card's
rotated reader challenge before deriving a session key. Plain, MACed and
encrypted file reads use the current session; MAC/CMAC, CRC and padding are
verified before publishing protected payloads. EV2 uses AuthenticateEV2First,
separate AES session keys, a transaction identifier and a command counter.
MAC and Full responses must pass authentication before publishing bytes.
The AES paths use ESP-IDF's mbedtls implementation.

Only explicitly supplied credentials are attempted. A failed credential is
not retried in that operation. A closed PICC directory can still be read by
selecting the supplied application AID directly; the result remains incomplete
because other applications are unknown. File access rights select the supplied
key number, and changing applications clears the session. Keys are masked in
the form, are cleared between reads and on cancellation, and are not written
to `.nfc` files. Authenticated empty files retain an explicit read marker so
zero-length protected content is not confused with unread content.

**Write DESFire file** uses a supplied AES EV2 key and a stable seven-byte
UID. It selects the specified application and standard or backup data file,
checks access and bounds, and writes an explicit range of up to 128 bytes.
The reader checks the original bytes first and skips a write when the range
already matches. For a backup file it sends a MACed CommitTransaction once,
then reads back the committed range. A failed write or commit can trigger a
best-effort MACed AbortTransaction on the selected card. Cancelling before
commit tears down the RF session and drops pending changes. A lost commit
response leaves the outcome unverified. Reader ID registration, file creation
and key changes are outside this operation.

Type-4A/B NDEF reads select the application, parse its capability container, select
a publicly readable NDEF file and read NLEN/ENLEN plus up to 8 KiB of content.
The native ISO14443-4A/B document retains ATS or ATQB data and optional `NDEF file ID`,
`NDEF length` and `NDEF data` fields. Flipper can load the base document; these
additional fields preserve the NDEF payload for Aether.

The memory view displays NDEF Text (UTF-8 or UTF-16), URI and Smart Poster
records. It also displays UTF-8 vCard contact fields, Wi-Fi WSC credentials
(SSID, authentication mode and key when present) and Bluetooth Classic/LE OOB
addresses and local names. Plain-text and JSON media appear as text, Android
Application Records show their package name, and URI lists expose each link.
iCalendar previews the first event's captured summary, start/end fields,
location and description. Smart Poster records can show the target media type
and size. Connection Handover Request and Select records (version 1.x) display
their version and alternative-carrier references. The preview can also decode
the Bluetooth or Wi-Fi configuration records carried alongside them. The view
is read-only. Decoding uses the captured
bytes from NFC Forum Type-2, Type-4A/B and Type-5 tags, and MIFARE Classic sectors
listed in a verified MIFARE Application Directory. The hexadecimal view remains
available. The preview shows up to 16 decoded records and abbreviates values
that exceed its display limit. The reader validates message framing and
reassembles chunked records before interpreting them. Unsupported types are
available in the raw view.

ISO file mode selects a supplied five-to-sixteen-byte AID and two-byte file ID.
Bounded BER-TLV parsing recognizes FCI/FCP/FMD file size and structure. The
reader handles transparent files, record files, GET RESPONSE, corrected Le and
end-of-file status, with an eight-KiB capture limit and incomplete results at
bounds. `ISO application AID`, `ISO file ID`, `ISO length` and `ISO data` retain
that selection and its bytes in the native base document. A card with a stable
activation identifier can receive one optional ISO VERIFY using the supplied
one-byte PIN reference and exact encoded PIN bytes. The reader stops on
rejection and does not retry the PIN. Neither the PIN nor its reference is
saved. Profiles with their own access protocol require a matching implementation.

Passport access on compatible ISO-DEP A/B documents reads the EF.COM (011E)
file index. BAC uses 3DES secure messaging. PACE selects ECDH Generic Mapping
with AES-128 from EF.CardAccess and supports brainpoolP256r1 and secp256r1.
It accepts a six-digit CAN or the same MRZ input as BAC. The MRZ may be the
44-character second line of a TD3 document or the 24-character access input;
a TD1 identity card such as the DNIe uses its CAN. The app checks the three
MRZ field check digits before RF access.

The reader verifies the chip's authentication response and the MAC of each
protected response. The same BAC or PACE session reads DG1 and DG2 with
secure READ BINARY, including the extended offset command for larger files.
The holder view presents the given names, surname, nationality code, document
number, date of birth and expiry of a TD3 passport, or of a TD1 identity card
(such as the Spanish DNIe), which adds the personal number and sex from its
optional data. The dates retain the MRZ's two-digit year. Field values scroll
when they exceed their column width. The NFC worker decodes the portrait from
an ISO/IEC 19794-5 facial record: baseline JPEG on the hardware codec, JPEG
2000 (J2K codestream or JP2) through OpenJPEG (`components/img_j2k`), which
decodes only the wavelet levels the thumbnail needs. The holder fields remain
visible when the portrait is missing, unreadable or an ISO/IEC 39794-5 record.

The same session reads EF.SOD and, when EF.COM lists it, DG14. Passive
Authentication (`flipper_nfc_passport_auth.c`) compares the SHA-1/SHA-2 hash
of each group read with the LDS security object, verifies the Document
Signer's PKCS#1 v1.5, RSASSA-PSS or ECDSA signature over it, and verifies the
Document Signer certificate against the country signing CA keys built into the
reader: the three Spanish CSCAs from the BSI master list. Validity dates are
not checked, because the reader has no trusted clock. Chip Authentication
(`flipper_nfc_chip_auth.c`) runs ECDH with the DG14 public key, switches secure
messaging to the derived keys and proves them by re-reading DG1's first bytes;
a clone that copied DG14 without the private key fails that read. The view
shows each check and a verdict: genuine document (data and chip verified),
data signed by the issuer, authenticity not verified, or not authentic when
any check fails.

View memory shows the LDS and Unicode versions and the advertised data
groups. Credentials and session keys are operation-local. The holder view
keeps the fields, portrait and checks in RAM for the current reading session.
Captures retain only EF.COM. Terminal Authentication, fingerprint and iris
reads are outside this profile. The V1 keyboard's reader antenna is a small
flexible coil on a coaxial lead, in the hinge beside the case's metal strips.
MIFARE Classic cards read across it; a DESFire EV3 4K answers only with one
specific point of the card directly over that coil, and no ANT_TUNE setting,
ST's antenna auto-tune result included, widens that. Reading a DNIe 4.0 on
that reader, the same documents on the AIR's onboard reader and physical
passport interoperability are pending. The protocol and file layout follow
[ICAO Doc 9303 Part 11](https://www.icao.int/sites/default/files/publications/DocSeries/9303_p11_cons_en.pdf),
[Part 10](https://www.icao.int/sites/default/files/publications/DocSeries/9303_p10_cons_en.pdf)
and [BSI TR-03110 Part 3](https://www.bsi.bund.de/SharedDocs/Downloads/EN/BSI/Publications/TechGuidelines/TR03110/BSI_TR-03110_Part-3-V2_2.pdf?__blob=publicationFile&v=1).

Find ISO applications reads the public EF.DIR (2F00) as a transparent or
record file and presents its AIDs and printable labels in View memory. The
native capture retains the directory bytes. This lists the applications the
card advertises in EF.DIR. Cards without EF.DIR can use the explicit AID and
file selector.

The result reports application/file counts and files actually read. Its memory
view pages by application and file, shows captured versus declared bytes, and
identifies unread protected content. DESFire retains Flipper's native structured
application/file representation rather than flattening unrelated files into
physical memory offsets. The memory view itself is read-only.

`run_nfc_type4.py` checks independently authored DESFire, Type-4A/B NDEF and
selected ISO file transcripts, including a complete AES-authenticated application,
empty/protected/record files, ISO-DEP TX/RX chaining, WTX, bounds and cancellation.
The passport tests include BAC and PACE wire exchanges, a forged PACE token,
cancellation during authentication, secure DG1/EF.SOD/DG2 reads with a missing
portrait fallback, and Chip Authentication against an independent transcript
and a clone. `run_nfc_passport_auth.py` checks Passive Authentication with
OpenSSL-signed PKCS#1 and PSS objects, a tampered group, a forged signature and
an unknown or impostor CSCA; `run_j2k.py` decodes OpenJPEG-encoded J2K/JP2
vectors with resolution reduction and truncation. The simulator exercises the
holder view with a synthetic passport and identity card, portrait and checks.
The independent EV2 transcripts cover pre-read, write, authenticated commit,
best-effort abort, cancellation before commit, and read-back. Target vectors
cover an EV2 challenge, MACed directory access, chained encrypted data, and
denial when authentication or message integrity fails.
`run_nfc_desfire.py` checks NIST CMAC known answers and independent OpenSSL
authentication/session-key/plain/MAC/encrypted transcripts for all four key types,
plus altered-response rejection and secret cleanup. The references and exact
inputs are recorded in `test/host/fixtures/nfc-desfire-vectors.md`.
The UI runner's `--content-only` and `--content-languages` check credentials,
ISO file selection, rotation, masked input, literal AIDs and Back/Home cleanup.
Physical card interoperability remains a hardware
check; transcript fixtures do not establish RF timing.

## The chip handoff

RFAL and Flipper share the *one* ST25R3916 SPI device and its interrupt.
`DeinitSt25r3916()` does not merely release RFAL's ISR: it tears down the shared
SPI *device*, after which Flipper's bridge faults with
`spi_master: invalid dev handle` and the chip-ID read returns garbage ("Wrong
chip id"). So `mfc_task` does **not** deinit RFAL before a Flipper operation: it
leaves RFAL's live SPI device in place and lets `furi_hal_nfc_init` take over only
the interrupt's ISR (RFAL is idle meanwhile — the sole NFC task). Afterwards a
`DeinitSt25r3916` + `InitSt25r3916` cycle rebuilds RFAL's chip configuration and
re-installs its interrupt, which Flipper releases on the way out.

`furi_hal_nfc_init` reads the chip ID over the SPI bridge and waits on the ISR
for the oscillator/VDD measure, so a clean init proves the bridge, the ISR and
the `esp_timer` timers together. The `flipper_mfc` / `FuriHalNfc` logs show it on
the serial console (pty, not pyserial).

## Traps the port handles

- **Flipper's `malloc` zeroes, ESP-IDF's does not.** `mf_classic_poller_alloc`
  relies on zeroed memory to start `state` at `MfClassicPollerStateDetectType`
  (0); on a dirty heap `mf_classic_poller_run` would index its handler table out
  of bounds. `tools/flipper-nfc-patches/0001-…` initialises it, and the vendor
  script re-applies the patch, so the tree stays "verbatim + patches".
- **Task stacks are in bytes.** ESP-IDF's `xTaskCreate` counts bytes, unlike
  vanilla FreeRTOS, so the `FuriThread` shim passes Flipper's stack size straight
  through (the poller needs its full 8 KB).
- **The IRQ line can stay asserted.** Upstream's `furi_hal_nfc_get_irq` loops
  while the line is high; on this port that can hold a high-priority worker
  forever, so the loop is bounded.

## Emulation (the listener)

`flipper_nfc_emu.c` answers a reader as a card, on Flipper's ported **listener**
stack. It drives the protocol listeners directly, without the generic
`nfc_listener.c` front-end, which pulls in `nfc_device.c` (the all-protocols data
model plus `flipper_format` load/save) that the port does not carry. It builds the
same 1–2 element listener chain by hand — the way `nfc_listener_list_alloc()`
does — holding the emulated data itself:

- **UID mode** — `Nfc → iso14443_3a` only. The ST25R3916 answers ISO14443-3A
  anticollision (ATQA/SAK/UID) in **hardware target mode**; nothing else is
  served. Enough for access control that only checks the UID — any NFC-A card,
  including a MIFARE Classic.
- **Classic memory mode** — `Nfc → iso14443_3a → mf_classic`. The vendored
  listener handles authentication, nested authentication, encrypted reads,
  writes and value operations. The complete physical dump and both known keys
  per sector are required; incomplete dumps use UID mode.
  When a saved card stops emulating, including on leaving the app, changed
  data blocks are saved to its modified copy. Block 0 and sector trailers
  retain the original bytes in the saved copies. V1/V2 have the SPI MOSI route
  for custom-parity TX; AIR remains UID-only until a transparent TX route is
  verified and configured.
- **Ultralight/NTAG memory mode** — `Nfc → iso14443_3a → mf_ultralight`.
  The native models cover original Ultralight, NTAG203, Ultralight C,
  EV1 48/128, NTAG213/215/216, I2C 1K/2K and I2C Plus 1K/2K. Memory mode
  requires an identified model and every canonical page, including known secret
  pages. Partial or unidentified captures use UID mode. The I2C seam maps
  configuration/session registers to the poller's compact `.nfc` layout and
  distinguishes sector 1 user pages from sector 0 password/PACK addresses.

- **ISO15693 / ICODE SLIX memory mode** — `Nfc → iso15693_3`, with the
  `slix` child for an identified ICODE family. It requires complete memory and
  block security, plus SLIX2 system information and signature. Protected SLIX
  regions require the corresponding known credentials. Reader writes affect
  session RAM. On V1/V2 the ST25R3916 exposes demodulated edges on IRQ in
  transparent mode. GPIO timestamps decode reader frames and RMT generates the
  single-subcarrier response on MOSI. The listener owns the shared SPI bus
  during the transparent session. AIR has no configured transparent TX route.
  The host tests cover waveform coding and listener commands. Physical
  reader interoperability and RF timing remain to be verified.

- **FeliCa Lite-S memory mode** — `Nfc → FeliCa Lite-S`. The ST25R3916 uses
  NFC-F passive target mode at 212 kbit/s and answers wildcard polling from
  its target memory. The listener serves captured blocks and checks read
  permissions. With the known card key it answers reader challenges, verifies
  authentication writes and computes session MACs. Reader writes are limited
  to virtual authentication state. The path uses the chip's FIFO on V1, V2
  and AIR. Host tests cover NFC-F command frames and 3DES vectors, and
  interoperability with a physical reader remains to be verified.

- **Type 4A NDEF mode** serves the captured message via the NFC Forum NDEF
  application, Capability Container and read-only NDEF file. The ISO-DEP
  transport shares the DESFire target's frame chaining, retransmission and
  field reset. A Type 4A capture with NDEF enters this mode from Emulate.
  Type 4B NDEF remains readable. The ST25R3916 provides native target modes for
  NFC-A and NFC-F. NFC-B target mode needs a verified custom RF path on the
  board. Physical reader interoperability is pending.
  [ST25R3916 datasheet](https://www.st.com/resource/en/datasheet/st25r3916.pdf).

- **DESFire application mode** — `Nfc → iso14443_3a → DESFire`.
  The public action serves captured public directories, settings, standard and
  backup data, values and records. Read with options offers Emulate DESFire
  with key for a capture with application key settings. The user supplies an
  AID, cipher, key slot and hexadecimal key. Additional keys for the same
  application and cipher use comma-separated `slot=hex` entries. The target
  checks each slot and cipher against the capture and enforces its read access
  and communication mode.
  D40 accepts DES and 2K3DES. EV1 accepts DES, 2K3DES, 3K3DES and AES. The AES EV2
  selection also accepts EV1 AES authentication. AuthenticateEV2NonFirst
  requires an active EV2 session and derives new session keys while keeping
  the transaction identifier and command counter. Responses use the session's
  plain, MACed or encrypted format before fragmentation. Credentials stay in
  memory for the emulation session. Field loss and application selection end
  authentication. Both modes are read-only and use FIFO transmission. Host
  vectors cover authentication and protected reads. Physical reader
  interoperability remains a hardware check.

The `nfc_start` callback wraps each raw Nfc event as a generic event addressed to
the chain head, exactly like `nfc_listener_start_callback()`.

The chip handoff is the read's (above): `board_nfc`'s emulation task leaves RFAL's
live SPI device in place, lets `furi_hal_nfc_init` take the ISR, runs the
listener, then `Deinit`+`Init` restores RFAL. `flipper_emu_run` blocks the board
task until `stop`; the listener itself runs on Flipper's worker thread.

**Custom-parity TX.** The NFC-A listener sends ordinary frames through the
ST25R3916 FIFO. For Classic's encrypted parity, it enters transparent mode and
RMT drives the shared MOSI pin (GPIO 3 on V1/V2). The adapter generates SOF,
LSB-first data, explicit parity and four-bit ACK/NAK frames as fc/16 subcarrier
bursts, using cumulative rounding at 80 MHz. DMA sends the waveform without a
CPU bit-banging loop. The radio-bus lock covers the transparent command,
MOSI routing, complete waveform, routing restoration and receive-unmask command;
other radios cannot clock the bus during that window. The SPI device stays live.
The saved pin mux, output routing and output enable are restored on completion,
errors and teardown. RMT allocation failure reports an emulation error.

The [ST25R3916 data sheet](https://www.st.com/resource/en/datasheet/st25r3916.pdf),
§4.5.6 table 27, limits FIFO custom parity to reader mode, so the listener uses
transparent TX as [Flipper's HAL](https://github.com/flipperdevices/flipperzero-firmware/blob/7f0b6e1c14431708cfde75ae1ba13df59e868041/targets/f7/furi_hal/furi_hal_nfc_iso14443a.c)
does. AIR's public driver exposes I2C and IRQ without a configured MOSI/BSS route;
its memory emulation capability remains explicit rather than inferred from the
presence of the NFC chip. RF timing and authentication against a physical reader
remain hardware checks.

**mbedtls DES.** MIFARE Ultralight-C AUTHENTICATE answers a 3DES challenge, so
`mf_ultralight` pulls `mbedtls_des3_*`. Enabled with `CONFIG_MBEDTLS_DES_C` in
`sdkconfig.defaults`; `shim/mbedtls/include/mbedtls/des.h` redirects Flipper's
in-tree include to ESP-IDF's mbedtls. Nothing else in the port needs DES.

## Memory restoration and saved files

Ultralight Read data uses the native poller to classify all twelve models,
read their pages and capture version, signature, counters and tearing metadata.
The 16–492-page arrays use Flipper's compact I2C layout; sector selection is
explicit and requires the real four-bit ACK before the sector packet, so a NAK
cannot leave a restore writing into sector 0. Addresses above page 255 cannot
wrap into sector 0. An unidentified
Type-2 discovery keeps identity until this classification succeeds.

Fast NTAG213/215/216 discovery captures the public prefix through configuration;
PWD/PACK pages remain unknown until native authentication establishes them.
A saved complete single-sector source exposes Clone in both orientations.

The key form accepts an optional 8-hex-digit PWD or 32-hex-digit Ultralight C
3DES key, with capitalization disabled. Public reads never guess passwords.
A supplied key is authenticated once for reading; a failed authentication ends
that operation. C classification uses a challenge without guessing a key.
Hidden key/PWD/PACK pages remain unread unless authentication establishes them.
A public capture is a contiguous known prefix; I2C Plus 2K needs its PWD to
retain a complete multi-sector capture beyond the intervening secret pages.

**Unlock options** is available on recognized four-byte PWD models. NTAG215
offers Amiibo and NTAG213 offers Xiaomi filter, using Flipper's two UID-derived
profiles. Selecting a profile makes one attempt against the same UID and model.

**Unlock with reader** presents the captured NFC-A identity and serves known
Type 2 pages, version and signature where available. It accepts the first
CRC-valid five-byte PWD_AUTH and ends the listener. Unknown pages and writes
receive a NAK. The captured password stays in RAM until the user starts Read
data or leaves the flow. The separate read checks the same UID and model, tries
the password once and keeps PWD/PACK only as part of a verified memory capture.
The listener expires after 45 seconds and returns the chip to discovery on
cancellation. On-air interoperability with physical readers remains to be checked.

For an identified Ultralight C, Read data also offers Try dictionary. This
explicit read-only action streams `/sdcard/nfc/mf_ultralight_c_dict_user.nfc`
first, followed by Flipper's verbatim 48-key `mf_ultralight_c_dict.nfc` asset,
embedded at the same upstream revision as the NFC stack. The vendor script
fetches both Classic and Ultralight C assets. User files contain one sixteen-byte
hex key per line; whitespace, comments and lower-case hex are accepted, malformed
lines are skipped. User files are bounded to 64 KiB and 512 valid keys.
The six-byte Classic `keys.txt` dictionary remains separate.

Each candidate uses mutual 3DES authentication in a fresh activation pinned to
the selected UID. The card's rotated reader challenge must match before a key
is reported as verified. Searching stops at the first match; exhaustion continues
with the accessible public pages. A verified key does not establish complete
memory: pages 0–43 must also be read before the supplied key fills the four
write-only key pages in the native dump. Search progress counts actual candidates;
Stop, Back, Home and accessory removal cancel the operation. Public/manual reads
and ordinary writes never start a dictionary search. The result reports a
verified key or no dictionary match separately from complete/partial memory.
Physical dictionary timing and card interoperability require a hardware check.

Ordinary Write asks for the destination's key separately. It matches the model
and captured GET_VERSION, pins the selected destination UID across reactivation,
and restores only user pages. A partial capture can be restored when it contains
all user pages; emulation and magic cloning require complete memory. UID, OTP,
capability container, static/dynamic locks, counters, configuration, passwords,
3DES keys and I2C session registers are excluded. Every written page is read back.
A failed or interrupted write attempt is reported as incomplete; success requires
all planned pages to compare equal. The destination retains its own UID and keys.

NFC-V restore requires matching geometry and family and a complete source
capture. The destination has its own optional SLIX read and write passwords.
The reader checks for locked blocks that would need changing before writing and
verifies changed blocks by reading them back. SLIX2 block 79 is a service-cycle
counter and is excluded. Restore copies user blocks. The destination retains its
UID, credentials, locks and configuration.

ST25TB restore requires a complete dump and a destination with the same UID
product code. It copies ordinary user EEPROM from block 7 through 15 on the
512-bit models, 63 on the 2K model or 127 on the 4K models. Blocks 0–6, UID and
the system register at FF are excluded. The reader checks the destination's
lock register and existing bytes before programming, skips matching blocks and
reads back each programmed block. The block maps follow the
[ST25TB512-AT](https://www.st.com/resource/en/datasheet/st25tb512-at.pdf),
[ST25TB512-AC](https://www.st.com/resource/en/datasheet/st25tb512-ac.pdf),
[ST25TB02K](https://www.st.com/resource/en/datasheet/st25tb02k.pdf),
[ST25TB04K](https://www.st.com/resource/en/datasheet/st25tb04k.pdf) and
[SRIX512](https://www.st.com/resource/en/datasheet/srix512.pdf) data sheets.
Physical restore verification is pending.

## NFC-V and ICODE SLIX

Discovery captures up to 256 blocks of 1–32 bytes, with a bounded raw read if
Get System Information does not provide geometry. It distinguishes ICODE SLIX,
SLIX-S, SLIX-L and SLIX2 from their UID patterns. Get Multiple Block Security
Status or the Read Single Block option flag supplies block locks. SLIX2 also
reports its protection boundary, access flags, configuration locks and
originality signature. The memory view includes the SLIX2 counter block.

**Read data** on a password-capable ICODE card accepts the supported
eight-digit hexadecimal credentials. **Unlock NFC-V** is a secondary action
in the NFC-V reading mode, available before detection. It accepts a privacy password for a card that cannot
answer inventory. Hold one card near the reader. The read task keeps the RF
field up from the challenge through inventory and memory access. Physical
interoperability with protected tags remains to be verified.

`python3 test/host/run_nfc_v.py` checks native files, partial capture policy,
a fixed password transcript, reader frame decoding, response timing envelopes
and the upstream listeners. `--vicinity-only` on the NFC UI runner exercises
the idle shortcut, password forms, partial reads and board-specific emulation
availability in both orientations.

`python3 test/host/run_nfc_ultralight.py` steps the real native poller through
public and authenticated reads of all twelve models, checks NXP memory limits
and I2C addresses, exercises listener READ frames and verifies a fixed OpenSSL
3DES transcript. `--ultralight-only` and `--ultralight-languages` on the NFC UI
runner check credentials, complete/partial results, destination-key separation,
Back cancellation and both orientations across the five panel/board profiles.

## Magic identification and cloning

Normal discovery and explicit Classic/Ultralight reads check supported magic
backdoors and ATS signatures. The card shows Magic and its recognized generation
only after a positive result. Unrecognized cards, unavailable checks and
inconclusive Gen2/CUID cases add no badge. This is an observation of the physical
card, not a property inferred from its memory image; `.nfc` files do not retain it.

Identification is one bounded, UID-pinned pass without dictionary authentication
or writes. Gen4 uses the default-password revision query, without reading or
setting its configuration. A protected Gen4 can therefore remain unlabelled.
The discovery owner idles RFAL, runs the native check, restores the driver and
resumes discovery with its held-card cache intact. A cancelled check cannot
publish a result after the app leaves. Explicit memory reads also classify the
physical card rather than reusing an imported file's metadata.

Clone to magic card is separate from ordinary Write. Its generation coverage
follows the official Flipper NFC Magic plugin: Gen1A/Gen1B, Gen2/CUID and Gen4
GTU. Preparation reads the destination and shows its generation and UID;
a separate Clone action authorizes UID, memory and key replacement. Gen4 accepts
its own optional four-byte password, default `00000000`. Preparation performs no
clone writes. A Classic destination without a recognized Gen2 ATS is labelled
possible Gen2: identity alone does not establish that block 0 is writable.

The source must have consistent manufacturer UID/check bytes and full memory;
Classic additionally needs both keys and valid access conditions in every
sector. Gen1 requires a four-byte UID and matching Mini/1K/4K geometry. Gen2
requires matching geometry/UID length and known destination keys/access bits.
The Gen2 planner preflights every sector, uses Key B only when it is an
authentication key, and resets writable access bits only when permitted. It
copies data, other sector trailers, block 0, then sector 0's trailer. Reads and
authentication verify the new keys and contents; skipped or failed blocks cannot
produce success.

Gen4 supports Classic Mini/1K/4K and complete single-sector Ultralight/NTAG
models through NTAG216. Its one-byte backdoor slot addressing cannot represent
multi-sector I2C images; those sources are not offered for magic cloning.
The adapter zero-pads four-byte pages into the sixteen-byte write frame,
verifies each slot, copies supported version/signature/PWD/PACK metadata and
applies the thirty-byte configuration last. It sends no permanent-fuse command.
Gen1 writes and verifies block 0 last. Every completed clone requires a fresh
activation matching source UID, ATQA and SAK. Stop, Back or Home release the
worker; interruption can leave a changed destination. The source file is preserved.

`python3 test/host/run_nfc_magic.py` checks independent Proxmark command layouts
and NXP ACL cases; `run_nfc_magic_session.py` checks the actual session
adapter's identity and cancellation gates. The UI runner's `--magic-only` and `--magic-languages` exercise
all supported generation results, tentative identification, explicit confirmation,
partial copies and cancellation. These host checks do not establish physical
magic-card revision compatibility or reader acceptance.

## Antenna settings across the chip handoff

Before the Flipper HAL resets the ST25R3916, it saves RFAL's antenna-tuning
voltages (`ANT_TUNE_A/B`) and `IO_CONF2.aat_en`. It restores both voltages before
enabling their outputs, then applies the HAL's normal driver/supply settings.
The handoff preserves the board's matching profile; it does not run a new tuning
algorithm or raise transmitter power. Host register-order checks cover enabled
and disabled AAT profiles. The user confirms reliable reading across card
positions on V1 with the NFC keyboard. Numeric RF range and V2/AIR coupling
remain hardware measurements; host tests cannot establish them.

## Native `.nfc` files

Card dumps use Flipper NFC text format version 4 exclusively. The chip-free
upstream models and serializers load and save ISO14443-3A/B, ISO14443-4A/B,
ISO15693-3, SLIX, FeliCa Lite-S and supported Standard public blocks, ST25TB,
Classic, Ultralight/NTAG and DESFire data.
This is a protocol subset, not support for every Flipper extension or card family.
Classic uses native `??` tokens for unknown bytes and keys; NTAG retains version,
signature, counters, tearing flags and authentication-attempt metadata.
NFC-V/ST25TB UIDs use Flipper's human-facing byte order. ST25TB storage includes
the chip type, full memory and system OTP where the chip provides it.
FeliCa Lite-S stores IDm, PMm and 28 native block records with two status bytes
and 16 data bytes each. A verified key is stored in the CK record with an
`Aether FeliCa key known` marker. A file with that marker contains the card key
in clear text.
FeliCa Standard transport captures store the system, service and up to twenty
public blocks. Type-4 Calypso Environment records use the ISO file
representation. Optional `Aether Calypso records` stores up to eight
public records as tuples of two file-ID bytes, the one-based record number and
29 data bytes. T-money balance snapshots use the `Aether T-money balance`
metadata field.

Native files are limited to 128 KiB, with up to 64 KiB of structured content in
memory. Counts, identities, Classic token spelling/uniqueness, native data versions
and payload geometry are checked before actions are offered. Unknown Classic
blocks cannot become zero-filled writable blocks. Partial NFC-V reads use an
identity-only native model plus `Aether block count`, `Aether block size` and
`Aether raw memory`; Flipper ignores these optional fields, and Aether retains
the captured bytes without inventing missing data. Aether fields distinguish
known block security, verified passwords and SLIX metadata from absent values.
NFC-V restore requires a complete dump and known geometry. `Aether incomplete` marks bounded or protected
structured captures.
`Aether content checked` distinguishes an inspected DESFire directory from an
imported directory whose access flags alone cannot establish completeness.
`Aether empty files` records application/file identities for authenticated,
zero-length reads. These optional fields carry no credentials.

Saving goes through `os_save.h`: writes, flush, sync and close are checked before
publication, and the prior file stays as `.bak` between the two renames. Loading, including the Saved list, recovers a backup
when publication is interrupted. A successful save opens the card library;
failures keep the name form open with an error.

A modified Classic copy is a native Flipper `.shd` sidecar next to its
original `.nfc`. The Saved list shows one entry. Aether validates the identity,
geometry, completeness, manufacturer block and sector trailers before using
the sidecar. Both copies use the same recoverable file publication.

`python3 test/host/run_nfc_data.py` exercises independent native `.nfc`
fixtures, malformed/truncated data, unknown Classic blocks, partial NFC-V,
geometry checks and the Classic restore and synchronization policies under
ASan/UBSan. The simulator NFC suite checks both orientations, including the
Classic copy selection, emulation save on exit, wrong-card rejection, update
and discard flows. Physical synchronization and write timing remain hardware
checks.

One app timer polls discovery every 50 ms and operation progress at most every
150 ms. Leaving NFC cancels its hardware operation and deletes the timer before
the shell releases the widgets. A pending stop is not reported as an active read; the
read screen retries discovery after the worker releases the chip, without
blocking LVGL. Returning from Stop also resumes discovery while the last card
remains displayed; operation screens never restart RFAL behind the active worker. Switching from
a saved-card operation to Read cancels that operation before discovery resumes. `python3 test/host/run_nfc_ui.py --cancel-only` exercises
Back and Home during data reads, waits past a progress tick, and reopens NFC
in both orientations on all supported simulator panels.

## Classic protocol and waveform checks

`python3 test/host/run_nfc_listener.py` runs the actual vendored listener for
Mini/1K/4K against independently generated Crypto1 authentication, encrypted
READ/WRITE, ACK and parity vectors. Their source and inputs are recorded in
`test/host/fixtures/nfc-classic-vectors.md`; expectations do not come from the
listener under test. `python3 test/host/run_nfc_signal.py` compares RMT edges
with the PICC Manchester diagram and checks accumulated timing and bounds.

`python3 test/host/run_nfc_ui.py --classic-only --shots /tmp/aether-classic-shots`
reads and saves all three capacities, checks physical payload sizes, restores
actions, the plain Emulate label, partial-read validity and sector-list touch
scrolling in both orientations on V1/V2/AIR panels.
Host checks establish protocol logic, saved-data mapping and waveform encoding;
RMT pin routing, on-air timing, receiving-reader compatibility and real
Mini/4K reads/writes require hardware validation.

## Card library and interaction

NFC requires a mounted microSD through the shell's `needs_sd` gate, in addition
to the V1/V2 keyboard accessory gate. The app has Read and Saved tabs. Portrait
stacks the card and its actions; landscape gives each its own column. Saved
shows the library beside the selected card in landscape and opens a card's
full detail in portrait. Buttons use 96 px touch targets, with 88 px navigation
controls in landscape, 26 px body text and 20 px metadata.
Lists and overflowing card or action columns accept vertical touch drags.
Landscape memory uses a continuous virtual list with a bounded visible window.
The card summary fills the other column above a fixed Done action. Structured
files are parsed once per view rebuild and cached in 64-byte parts; scrolling
does not repeatedly parse the native document. Portrait retains Previous/Next
pagination and Done. Long names scroll inside
the text field and use ellipses in the fixed-height library rows.

A card can have an optional, editable display name of up to 32 characters.
The UTF-8 `.name` sidecar is next to the validated native NFC file. A capture
reuses a generated filename when its UID and protocol match. A protocol
suffix distinguishes another personality sharing that UID, while the first
capture can retain the separator-free UID filename. An interrupted backup
is checked before choosing a filename. Human names remain separate from FAT
paths. Imported filenames provide a display name when no sidecar exists.
Name changes use a temporary file and a recoverable backup, and leave the
card payload unchanged. Deleting a card removes its name and backup too.

Read data retains Classic block-validity and key masks for Mini, 1K and 4K.
The result identifies partial reads; the memory view marks unread
Classic bytes with `--`. Write and Emulate operate on the selected read or saved
card, using the board's validated restoration and emulation capabilities.
Every emulation action is labelled Emulate. Cancel, Back, tab changes and
leaving the app release the current hardware operation. Read, write and
emulation hold the screen awake while active.

The app claims the reader (`os_chip_claim(OS_CHIP_NFC, …)`) while a field is
up or an operation runs, and the status bar shows the NFC icon for exactly that
long. Reading, writing and emulation are stopped in the app. No foreground NFC
operation survives leaving the app. Rotation rebuilds the composition from the current state,
preserving the card, memory page and operation rather than restarting it.

`python3 test/host/run_nfc_ui.py --advanced-languages` checks public-content
results, protected-file visibility, native saving, recovery phases, cancellation
and the external-calculation result across six languages, both orientations and
all five shipping board/panel profiles.
