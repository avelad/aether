# File service

The microSD card of a running device, from a computer or a phone, over the
USB serial port or Bluetooth LE: browse, copy both ways, rename, delete, and
install apps; and installing Aether itself (§4.1). Every client speaks the same protocol: the web page (an app
store and a file manager, beside the flasher), the command line, and the
simulator's pseudo-terminal. Nothing on the card is reachable until the person
allows it **on the device**: by answering a question for the cable (or turning
that question off in Settings), by opening the Bluetooth connection screen for
Bluetooth.

The device side is `components/os_filesvc`, a task started at boot
(`os_filesvc_start()`, after the lock screen exists).

## 1. Access

`HELLO` answers without access: board, firmware version, whether there is a
card and its space, the app API and capabilities, the line rates. Every other
request but `ACCESS` and `BAUD` is refused until access is granted.

Over the cable, `ACCESS` opens a question on the device, a centred card with
**Allow** and **Deny**, unless it is turned off (below):

- Only the person answers. **Deny** or a tap outside the card is a no. If
  anything else closes the card (the shell starting up, another modal, Esc),
  it is not an answer: the question comes back once the screen has no other
  modal.
- A locked device refuses at once (`LOCKED`), and locking while the question
  is up ends it with `LOCKED`. The question gives up after 60 s.
- Granted access ends when the device locks, and after 10 minutes without a
  request.
- Each request counts as activity, at most once a second, so the screen does
  not time out and lock in the middle of a long copy. The timeout counts again
  from the last request.

**The question can be turned off** in Settings › Storage › Access over USB ›
Ask for permission. It is on by default and kept in NVS (`filesvc/usb_ask`), so
a factory reset turns it on again. Off, `ACCESS` over the cable is granted at
once on an unlocked device: any computer that is plugged in then reads and
changes the card. A locked device still refuses, and access still ends on a
lock and after 10 minutes without a request. Turning the question on ends, at
the next request, access that was granted without it.

**Over Bluetooth, `ACCESS` asks nothing.** The tunnel exists only while the
person has the connection screen open on the unlocked device, and the peer
either typed the pairing code shown there or was remembered from doing so:
that is the consent the question asks for. Access ends with the encrypted
link, on a lock, and after 10 minutes without a request. The connection screen
keeps the screen on while it is open.

**One session at a time.** The serial port and the Bluetooth tunnel each have
a task and a parser; requests are handled one at a time, and each answer goes
back through the port its request came in on. Access belongs to the port that
was allowed: the other one is refused (`ACCESS`) until it asks, and asking
moves the session and ends a transfer in progress.

## 2. Transports and line rate

| Where | Port |
|---|---|
| T-Display-P4 V1 | UART0, the console, behind the board's CH343 USB bridge (`1a86:55d3`) |
| V2, AIR | UART0, as on V1; the USB-Serial/JTAG port is not a transport yet |
| Every board | Bluetooth LE, through the co-processor's management peripheral |
| Simulator | a pseudo-terminal (§6) |

**Bluetooth** ([COPROCESSOR §7.4](COPROCESSOR.md)) carries the same frames over
two GATT characteristics: the client writes requests to RX and subscribes to
TX for the answers. On the device, Settings › Bluetooth › Connect a computer
or phone makes it visible for 5 minutes as `Aether XXXX`, shows the pairing
code, then the peer's name and the file being received; leaving the screen or
switching Bluetooth off disconnects, and with Bluetooth off the screen says so
and the device is not visible. The first connection pairs with the six digits shown; a
remembered peer reconnects without them, and only while that screen is open.
The same page lists the remembered peers by the name each gave when it
connected, with **Forget** on each and **Forget all**. There is no line rate:
`HELLO` lists no `bauds` and `BAUD` is refused; instead it carries `mtu`, the
connection's ATT MTU. The page writes its first requests with response, in
512-byte pieces; once `HELLO` names the MTU it writes without response in
slices of MTU − 3, one after another. Measured on V1 from Chrome on macOS
(MTU 247, 251-byte packets, 2M PHY, 30 ms interval granted): copies to the
card at about 30 KB/s. The browser sets that pace: the co-processor forwards
each write as it arrives and the P4 writes a 4 KB chunk to the card in about
7 ms, and keeping several writes in flight from the page sent no more.

On the P4, `svc_periph` holds the peripheral's state and two 32 KB stream
buffers; whichever task owns the `rid_link` (svc_scan's link task, or the
network worker while the station is up) sends what is queued and polls every
10 ms while a session is open.

`filesvc_uart.c` installs the UART0 driver (16 KB in, 8 KB out) and moves the
console onto it, so log lines and frames share one writer and a frame,
written in one call, never has a log line inside it. Text between frames is
the console; clients show it or skip it.

**Opening the port restarts a V1**: the bridge pulses RTS, which holds EN low,
as the port opens. Clients open it with DTR and RTS released and ask `HELLO`
for up to 30 s while it boots.

**Every link starts at 115200** and the client moves it with `BAUD`:

| Rate | Write | Read |
|---|---|---|
| 460800 | 45 KiB/s | 39 KiB/s |
| 921600 | 89 KiB/s | 72 KiB/s |
| 1500000 | 143 KiB/s | 104 KiB/s |
| 3000000 | 280 KiB/s | 162 KiB/s |

Measured on V1 (`5C84308131`) with the UI, the co-processor's log stream and
the mesh service running: one random MiB written and read back by
`tools/filesvc/filesvc.py`, SHA-256 checked, byte-identical. A write keeps
three requests in flight; a read waits for each answer, which is why it is
slower. 2000000 lost a request in its only run and is not offered.

These rates hold because the driver moves the 128-byte RX FIFO into its buffer
when it holds 32 bytes (`uart_set_rx_full_threshold`). At the driver's default
of 120, 8 bytes of headroom is 27 µs at 3 Mbaud, and a late interrupt loses a
byte of every long write.

The driver's interrupt runs on the core LVGL does not use (`ISR_CORE`). On
LVGL's, every write-back of a drawn area holds interrupts off for longer than
the FIFO's headroom: with the install curtain up, 14 of 300 requests of 4 KiB
went unanswered at 3 Mbaud, and none of 300 on the other core.

`BAUD` takes a rate and a flag:

- The device answers at the old rate, waits for the answer to leave, and
  switches.
- A new rate must be heard (a whole frame) within 5 s, or the device goes
  back to 115200. It also goes back after 30 s without a frame, so a client
  that left, or a rate that does not work, never leaves the port deaf to the
  next client, which starts at 115200.
- **`BAUD_NEXT_START`** also stores the rate in NVS (`filesvc/next_baud`) for
  the next start: the device listens at it from boot for 30 s, and the key is
  erased as soon as a frame is heard. This is for WebSerial, which changes
  speed only by closing and reopening the port, and on V1 reopening resets the
  board.

The Python client changes the open port's speed in place (pyserial) and asks
for 115200 again before closing. The web page asks for the rate with
`BAUD_NEXT_START`, reopens the port at it, and if `HELLO` does not answer in
20 s it reopens at 115200 and remembers that rate as failed in the browser
(`localStorage`), so the next connection tries the next one. While the page
sits idle above 115200 it sends a `HELLO` every 10 s.

## 3. Frames

```
0x00  COBS( 'A' 'F' type seq payload crc32 )  0x00
```

- **COBS** (Cheshire and Baker) keeps 0x00 out of the body, so a 0x00 always
  ends a frame and a reader joins the stream anywhere.
- `type` is the request; its answer carries the same type with 0x80 set.
  `seq` is the client's, echoed, so a client may send several requests before
  the first answer and match them up.
- `crc32` is IEEE 802.3, little-endian, over magic, type, seq and payload. A
  frame that fails it is dropped.
- A body holds at most 4096 bytes of file data plus 512 of the rest
  (`filesvc_proto.h`). Integers are little-endian. A path is one length byte
  and up to 200 bytes of UTF-8, relative to the card, `/`-separated, with no
  empty, `.` or `..` part and none of `\ : * ? " < > |`; `""` is the root
  where a request allows it.

`test/host/test_filesvc_proto.c` checks the C side against COBS reference
vectors, the CRC check value `0xCBF43926`, framing and the path rule;
`test/store/filesvc.test.mjs` checks the JavaScript client against the same
vectors and against an in-memory device.

## 4. Requests

| Type | Request | Payload | Answer after the status |
|---|---|---|---|
| 0x01 | `HELLO` | — | u16 protocol, u16 data max, u8 access, JSON |
| 0x02 | `ACCESS` | — | — (§1) |
| 0x10 | `LIST` | path, u32 first | u8 more, u16 count, entries: u8 flags (1 = dir), u32 size, u32 mtime, name |
| 0x11 | `STAT` | path | flags, size, mtime |
| 0x12 | `READ` | path, u32 offset, u16 length | the bytes |
| 0x13 | `PUT_BEGIN` | path, u32 size | — |
| 0x14 | `PUT_DATA` | u32 offset, bytes | — |
| 0x15 | `PUT_END` | 32-byte SHA-256 | — |
| 0x16 | `DELETE` | path | — (a file, or an empty directory) |
| 0x17 | `MKDIR` | path | — (an existing directory is fine) |
| 0x18 | `RENAME` | path, path | — (refused over an existing target) |
| 0x19 | `HASH` | path | 32-byte SHA-256 |
| 0x1A | `BAUD` | u32 rate, u8 flags | — (§2) |
| 0x20 | `INSTALL_BEGIN` | u32 size, the image's first 416 bytes | — (§4.1) |
| 0x21 | `INSTALL_DATA` | u32 offset, bytes | — |
| 0x22 | `INSTALL_END` | — | — |
| 0x23 | `NOTICE` | — | — (§4.2) |

The first payload byte of every answer is the status: `OK` 0, `ACCESS` 1,
`NOTFOUND` 2, `EXISTS` 3, `IO` 4, `REQUEST` 5, `NOCARD` 6, `HASH` 7,
`NOTEMPTY` 8, `STATE` 9, `LOCKED` 10, `DENIED` 11, `UNKNOWN` 12 (a request
type this firmware does not have), `IMAGE` 13, `SPACE` 14, `POWER` 15, `BUSY` 16
(§4.1).

`HELLO`'s JSON:

```json
{"board": "v1", "version": "1.0.0", "card": true, "total": 255908511744,
 "free": 26189922304, "install": 8126464, "baud": 115200, "bauds": [115200, 460800, 921600, 1500000, 3000000],
 "api": "2.0", "caps": ["audio", "gps", "haptic", "internet", "mic"]}
```

`install` is the largest system image the device can install by itself (§4.1),
the size of its other slot. Over Bluetooth `baud` and `bauds` are absent and `mtu` (the ATT MTU, §2) is
there.

**A write is atomic.** `PUT_BEGIN` opens `<path>.part`; `PUT_DATA` must come in
order; `PUT_END` carries the SHA-256 of the whole file, and only when what
arrived matches it does the device replace `<path>`. A cable pulled halfway, or a byte the line
changed, leaves the old file, never half of a new one where the loader would
find it. A `PUT_END` before the last byte discards `<path>.part` and answers
`STATE`: that is how a client cancels a write.

**A change under `apps/`** (a write, delete or rename) reads the card's apps
again (`os_appload_rescan()`), so Home shows an installed or removed app
without a restart.

FAT refuses a directory with something in it as "denied"; `DELETE` looks
inside and answers `NOTEMPTY`. Clients delete a tree file by file.

### 4.1 Installing the system

The device installs its own system image as it arrives, over the cable or
Bluetooth, with the progress on its screen. It needs neither a card nor access
to it, and it is **always asked on the screen**, whatever the port and the
setting for the card: *Install Aether X?*, with **Install** and **Cancel**.

1. `INSTALL_BEGIN` carries the size and the image's headers (`fw_image.h`).
   Before asking, the device refuses an image that is not a system for this
   board and silicon (`IMAGE`), one larger than the slot (`SPACE`), a battery
   below the Updates app's minimum (`POWER`), another install or the boot sync
   under way (`BUSY`), or a locked screen (`LOCKED`). The answer comes when the
   person has decided: `OK`, or `DENIED` after a no or 60 s.
2. `INSTALL_DATA`, in order, goes straight into the other slot through
   `os_update` (`os_update_stream_*`), under the same curtain as an install
   from the card. Its warning speaks of the cable, or over Bluetooth of staying
   on and nearby. A lock does not stop it: the person already accepted.
3. `INSTALL_END` validates the image and answers; 1.5 s later the device
   restarts into it. It is the combined install, so the co-processor follows on
   that start ([UPDATES §1](apps/UPDATES.md)).

At 3 Mbaud on V1 the 7.1 MiB of an image take 37 to 47 s, and the device
answers again about 8 s after the restart; the ROM loader takes 58 s to write
the same image, compressed.

Until the end the running system is untouched. An `INSTALL_END` before the last
byte cancels (`STATE`); a session that ends, or 15 s without data, does the
same, and the device goes on as it was.

**The client keeps the port open across the restart.** After a good
`INSTALL_END` on a line above 115200, the device stores that rate for its next
start, as `BAUD_NEXT_START` does. Reopening the port would reset a V1 while the
new image is still on probation, and its bootloader would go back to the old
one. The client stays silent for 3 s, because a frame heard before the restart
erases the stored rate, and then asks `HELLO`; a version other than the one
sent means the bootloader went back.

This route does not write the bootloader or the partition table; the ROM
loader's does.

### 4.2 The notice before the ROM loader

A write by the chip's ROM loader resets the P4, so nothing can be drawn during
it. `NOTICE`, sent just before, puts up a curtain that says the screen will go
off for a couple of minutes and that the cable must stay. It asks nothing and
needs no access: the words are fixed and it goes away after 20 s if no reset
comes. Only the cable has it.

## 5. Command line

`tools/filesvc/filesvc.py` (Python 3, pyserial):

```bash
python3 tools/filesvc/filesvc.py hello
python3 tools/filesvc/filesvc.py ls apps
python3 tools/filesvc/filesvc.py install dist/apps/walkie.aeapp
python3 tools/filesvc/filesvc.py install out/      # an unsigned app directory
python3 tools/filesvc/filesvc.py get DCIM/photo.jpg photo.jpg
python3 tools/filesvc/filesvc.py put notes.txt notes.txt
python3 tools/filesvc/filesvc.py mv a.txt b.txt
python3 tools/filesvc/filesvc.py rm b.txt
python3 tools/filesvc/filesvc.py firmware dist/t_display_p4/aether.bin   # §4.1
```

`install` with a directory copies an app while it is being written:
`manifest.json`, `app.elf` (or the simulator's `app.so`) and `icon.png` to
`apps/<id>/`, the id from the manifest, in one connection, the manifest last.
`--port` names the port (default: the only USB serial port there is). The
first command that needs access asks for it on the screen, unless Settings
turns the question off. A locked device refuses that at once, and opening V1's port restarts the board, which comes
up locked when a lock is set; so the client says so and asks again every 2 s
for up to 5 minutes, until the device is unlocked. `--baud auto`, the
default, moves to the fastest rate that answers; `--baud 115200` stays.

## 6. In the simulator

`AETHER_SIM_FILESVC=<path>` makes the simulator open a pseudo-terminal and
link `<path>` to it; any client opens that path as it would the board's port.
The card is the simulator's (`AETHER_SIM_SD`). A terminal has no line rate, so
`BAUD` is accepted and changes nothing, and the negotiation runs as on a
board. `--click-wait <label>` answers the access question from a script
(sim/README.md).

```bash
AETHER_SIM_FILESVC=/tmp/aether-tty ./sim/build/aether_sim
python3 tools/filesvc/filesvc.py --port /tmp/aether-tty ls
```

## 7. The web page

The device page (`tools/web/public/`) connects once, from the bar at its
top: `HELLO` names the board, its Aether version and its card, and the line
rate moves (§2). The bar asks for access when a tab needs it. Four tabs use
that connection: **System**, the installed and newest Aether, installing it
and a first install, with the full flasher under Advanced
([BUILD-AND-FLASH §2](BUILD-AND-FLASH.md#2-the-web-flasher)); **Apps**;
**Archive**; and **Files**. When Aether or an app on the card is behind, the page offers to
update everything. It is on GitHub Pages at `device/` and locally with:

```bash
npm run web -- --page device/                # catalogue from dist/apps/
npm run web -- --page device/ --apps <dir>   # another directory of .aeapp packages
```

The bar offers **Connect by USB** where the browser has WebSerial (Chromium
on a computer) and **Connect over Bluetooth** where it has Web Bluetooth
(Chromium on a computer and on Android; not iOS). Over Bluetooth the page asks
the browser for a device advertising the service, connects, waits up to 90 s
for `HELLO` (the first time, the person types the pairing code meanwhile), and
takes access without a button. Writes are retried while the browser is busy,
so the stream has no holes (§2).

- **Apps.** Allowing access lists what is in `apps/`: packages by their
  manifest, read from the package's head, and development directories by
  their `manifest.json`. The catalogue shows each app's name, version,
  description, category chip, required capabilities and those it also uses,
  marks the required ones the device lacks, and installs or updates. What an
  app may do on the network (`internet`, `lan`, `server`) is a line of its own
  that unfolds to one row for each. An update that asks for more than the
  installed version shows only what is new and asks before it installs;
  *Update all* does the rest and names the ones it leaves. A catalogue
  download is checked against its SHA-256. A package from a file is verified in the browser
  (Ed25519 by WebCrypto), with a warning when the key is not one the firmware
  trusts. The categories are `sdk/categories.txt`; an id the page does not
  know is shown as it is. Remove, after asking, deletes a package, or a
  development directory with every file in it; the app's `appdata/` stays.
- **Files.** Folders first, then files, with size and date: open a folder,
  go up by the breadcrumbs, upload by button or by dropping files on the
  folder, download, rename, make a folder, delete (a folder with everything
  in it, after asking). Images, audio and text (the card's own formats among
  them: `.sub`, `.nfc`, `.ir`, settings, logs) open in a viewer over the page
  without saving; text shows its first megabyte. Names the card cannot hold
  are refused before anything is sent, and an upload over an existing file
  asks first. Changes run one after another, in the order asked; reading a
  folder does not wait for them, so browsing goes on during a copy, and an
  upload keeps the folder it was dropped on.
- **Archive.** What the radios saved, by kind rather than by folder:
  Sub-GHz and infrared remotes (`library.tsv` in `subghz/` and `infrared/`,
  [SUBGHZ.md](apps/SUBGHZ.md), [INFRARED.md](apps/INFRARED.md)), NFC cards
  (`nfc/*.nfc`) and the NFC key dictionaries (`nfc/keys.txt`,
  `nfc/mf_ultralight_c_dict_user.nfc`, [NFC.md](apps/NFC.md)), with a search
  over names, protocols and UIDs. Remotes carry a favourite star.
  - A remote lists its buttons with each signal's protocol, key (or a RAW
    waveform), frequency and preset. Remotes and buttons are created,
    renamed, moved between remotes and removed; a parsed infrared button's
    address and command are edited in place, sized to its protocol, and new
    infrared buttons are typed in as protocol, address and command. An `.ir`
    with several signals that no remote uses is shown as a remote of its own
    and edited inside the file.
  - **Trash** is every `.sub` or one-signal `.ir` that no remote uses: a
    button removed from a remote, or a capture never added to one. Its file
    is still on the card, and it goes back into a remote from there. Removing
    a remote sends its buttons there. `.asub` recordings are listed but join
    no remote.
  - An NFC card is listed by the name given to it on the device, the
    `<card>.nfc.name` sidecar (or its `.bak` while a save is under way), and
    by its file name when it has none; the search also matches the file
    name. Rename sets that name, up to 32 characters, the same way the NFC
    app does, and leaves the file as it is; an empty name removes it.
    Deleting a card removes its name, backup and Classic shadow with it.
  - An NFC card shows its type, UID, ATQA/SAK and memory, `??` where a byte
    is unknown. Its UID and its blocks or pages are edited, and the result is
    saved as a new card beside the original, never over it. A new UID rewrites
    the card's own copy of it with its check bytes (block 0 of a Classic;
    pages 0 to 2 of an Ultralight or NTAG), and a Classic sector trailer
    keeps valid access bits or all three unknown.
  - Dictionary keys are hidden until shown; keys are added and deleted, and
    every other line of the file stays as it was.
  - **Import** takes `.sub`, `.ir` and `.nfc` files, Flipper Zero's among
    them, and places each by its `Filetype` line, not its name; Download
    gives the file as it is on the card.

  Every rule the page applies is the firmware's (`store/cardfmt.js`, checked
  in `test/store/cardfmt.test.mjs` against files written by Flipper Zero and
  the vendored infrared libraries). A change re-reads the file or index it
  changes just before writing it, and a file the device would refuse is
  shown, never rewritten. The Sub-GHz app keeps its own copy of the remotes
  while it is open and writes it back, so the page asks for the app to be
  closed during edits.
- **Progress and Cancel.** A copy, a download, a view or an install shows its
  bytes, percentage and speed, and **Cancel**. A cancelled download stops
  asking for chunks. A cancelled upload stops sending and ends with a
  `PUT_END` before the last byte, which the device answers `STATE` after
  discarding `<path>.part`: the card keeps the file it had.

**The catalogue** is built by `tools/web/catalog.mjs` from a directory of
packages: one `catalog.json` (format 1) with each app's manifest fields, file,
icon, size, SHA-256 and signer, and the trusted keys and categories, and
`catalog.txt`, the same for the device's Store in `key=value` lines
([STORE.md](apps/STORE.md#1-the-catalogue)). The local server makes both on
every request; the site's build makes them from the newest release of each app
(BUILD-AND-FLASH §3).

## 8. Limits

- V2 and AIR have not run the service: their UART0 is wired as V1's, and on V2
  GPIO 37 and 38 also go to the GNSS receiver. The USB-Serial/JTAG port, which
  has no line rate and no reset on open, is not a transport yet.
- One client at a time: a second program that opens the port takes it, and
  one session across the two transports (§1).
- Bluetooth has run on V1 only, from Chrome on macOS, at about 30 KB/s to
  the card (§2); Android has not been tried. Installing Aether over it (§4.1) has
  not been run on a board. The first install of
  Aether stays on the cable: the P4's ROM has no Bluetooth loader.
- Reads are one request at a time.
- Files over 4 GiB are not supported (sizes and offsets are 32 bits).
