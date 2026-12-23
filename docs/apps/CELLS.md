# Cell Scanner

The 4G and 5G cells around the device: whose they are, their frequency and
width, how strong they are here and which neighbours they announce. An
external app: it lives on the microSD, is released apart from Aether
(`app-cells-v<version>`) and receives through the app radio API, `os_rf.h` IQ
([RADIO.md](../RADIO.md) §5). Its sources are `apps/cells/`. It only listens:
it joins no network and nothing is ever sent.

It reads what every cell broadcasts for any phone to choose it: the
synchronisation signals, the master block and the system information. It does
not read paging, which carries subscribers' temporary identities, and it
follows no phone.

## 1. Screens

**Cells.** One row per cell under its operator, those not read yet last: 4G or
5G, frequency, width, who shares it (*with DIGI*), whether it is standalone 5G
or offers 5G, and its signal. The chips show one generation. 2G and 3G cannot
be received (§2): their chips list the ones that 4G cells announce as
neighbours, and by whom. *Search* looks for cells and names each one it finds:
until there is a first cell its progress is in the middle of the screen, and
then in the line above the list;
*Read all* reads each one whole; *Spectrum* opens the bands. The last search is
kept on the card and is there when the app opens again; the app never starts
one by itself.

**A cell.** It reads itself on opening, message by message, and then follows
its signal once a second while it is open, with a graph of the last minute.
Frequency, band, width and the range it occupies; its networks, tracking area,
cell number (a 4G one as base station and sector) and physical code; whether
it offers 5G, lets phones in, its reference power and antenna ports; and how
many frequencies it announces of each generation. What a cell does not
broadcast is not shown. With too little signal it says so and offers *Read
again*: a window is often enough.

**Neighbour map.** The cell in the middle and what it announces around it, by
generation: filled when a cell is received here on that frequency, outlined
when it is only announced; the cells on its own frequency are one node, with
their count. A tap says the frequency, band and operator. It shows
technologies, not directions: a cell does not broadcast where it is.

**Spectrum.** The level of 1850–1880, 1930–2000, 2110–2200 or 2620–2690 MHz
from the last search, with each cell over what it occupies. A tap names it and
opens it; *Measure again* takes only that band.

The screen stays on while the app is open, searching or not.

The signal is relative: it compares places and moments with a fixed receiver
gain, and is not dBm.

## 2. What can be received

Only the T-Display-P4 V1 has the receiver, its ESP32-C6 (capability `iq`; the
Store and Home hide the app elsewhere). It tunes 1850–2700 MHz, so:

| | |
|---|---|
| Bands searched | 1850–1880 (B3/n3 upper part, B2/B25), 1930–2000, 2110–2200 (B1/n1, B4/B66), 2620–2690 (B7/n7) |
| 4G | FDD, 3 to 20 MHz wide, 1, 2 or 4 antenna ports |
| 5G | FDD with 15 kHz synchronisation signals, whose control channel is 48 blocks wide and one symbol long |
| Not read | TDD (B38, B41/n41); 5G with 30 kHz signals; 1.4 MHz cells' messages; anything below 1850 or above 2700 MHz, such as 700, 800, 900 and 3500 MHz |
| 2G, 3G | Not received; shown as 4G cells announce them |

A 5G cell that only works beside a 4G one (non-standalone) may broadcast no
system information: it is listed with its frequency and code, with no name.

The co-processor's radio is one: Meshtastic, Bluetooth and the Wi-Fi scans
pause while the app receives, and come back 5 s after it ends. With the Wi-Fi
connection on the app asks for it to be turned off.

## 3. How it receives

Every piece works on one burst of 16384 complex samples: 1.02 ms at 16 MS/s,
0.41 ms at 40 MS/s. A cell's messages repeat on a fixed calendar, so instead
of recording, the app works out when the next part goes out and asks for a
burst at that tick of the co-processor's 16 MHz clock (`os_rf_iq_at`). The
session has no period: on one, it is busy waiting for its next burst, and an
earlier one asked for is late. The next burst is asked for before working on
the last, so it arrives meanwhile.

| File | What it does |
|---|---|
| `cl_air.c` | The receiver's task: the search, a cell's reading, its following, the spectrum, and the file on the card |
| `cl_sync.c` | Finds 4G and 5G cells in a burst: primary signal, then secondary, the physical code, frequency offset and level |
| `cl_lte.c` | 4G: channel from the cell's pilots, master block, control channel, shared channel |
| `cl_nr.c` | 5G: the same for its broadcast, control and shared channels |
| `cl_code.c` | Tail-biting Viterbi, turbo, polar and LDPC decoders |
| `cl_rrc.c` | The messages: SIB1 and what neighbours the others announce (4G SIB2–SIB7 and SIB24; 5G SIB2, SIB4 and SIB5) |
| `cl_plan.c` | Operators' names |
| `cl_tables.c` | The 3GPP tables, as data |

**The clock.** Two crystals disagree by a few parts per million, which at
2.6 GHz is more than a 5G subcarrier's tolerance. Strong cells give the error
away, since theirs is far smaller. One burst's reading of it is off by up to
3 ppm, so the median of the last nine counts; it is kept with the search.
The search reaches some 3 ppm to either side, and a board can be further off
than that (one V1 measures -3.6 ppm, another -1), so the first one starts by
looking for the clock: one burst at each window says which are the strongest,
and up to four of those are searched over ±20 kHz until a clear cell or two
give the error. The kept clock may be another board's, on a card that moved: a
search that finds nothing with it looks for the clock again and repeats itself
once. What the co-processor's clock
reads now is reckoned from every burst's arrival; one that took longer over
the link moves it only a little, or every later request would be for a time
gone. A burst that is lost is asked for again.

**The search.** Each 10 MHz window takes up to 27 bursts whose steps walk
through 5 ms (4G) and 20 ms (5G). A window as quiet as the quietest is
searched for 4G only 7 times, but always 27 for 5G: a 5G carrier with nobody
on it sends so little that it looks like an empty window. The primary
signal's peak is looked for between samples too: halfway, a neighbouring
raster's own can pass it. A cell counts when its secondary signal is clear
once, or seen twice; one seen once and not clearly is looked for again, alone,
before it is dropped.

The search is limited by arithmetic, not by the radio. A burst's spectrum is
taken once, and each candidate carrier is correlated through short transforms
of its own bins, whose templates are kept already in the transform's order.
Two tasks share the candidates, one on each core: the receiver's own on core 1,
and one on core 0 below the screen's priority. If the second cannot start, the
first does it all.

**Naming.** Cells up to 10 MHz wide are read in one go at 16 MS/s. Wider ones
need 40 MS/s, and changing the rate restarts the session, so they are left for
the end, together. A 5G cell's SIB1 repeats every 16 frames, not always in
every second one: the app walks through all its places, soonest first.

**How far ahead to ask.** Each burst is asked for 110 ms ahead. The
co-processor may be handing over two others first: at 80 ms one request in six
comes too late, at 110 about one in two hundred, and each costs a third of a
second.

**A message** seldom fits one burst's quality or width. A 20 MHz cell is wider
than the receiver, so it is received in parts, retuned between them; and soft
bits of the message's repeats add up until its CRC matches. Nothing is shown
that has not passed its CRC. The 4G master block's has only 16 bits and is
tried in many ways, so two bursts have to agree, frame number included.

**Weak cells.** A reading gives up after a bounded number of repeats and says
that the signal is not enough, keeping what it did read.

## 4. Measured

On a T-Display-P4 V1, indoors, against real cells in Spain:

| | |
|---|---|
| Cells found | 12: eight 4G and two 5G carriers of Movistar (shared with DIGI), Orange and Vodafone, both 5G ones standalone; two 4G ones too weak to read |
| Search of the four bands | 2 min 20 s, 5 s a window of 10 MHz |
| Naming what it found | 1 min 40 s to 2 min 40 s more, the longer the more weak cells there are; the names appear one by one |
| *Read all*, 12 cells | 4 min 40 s |
| Opening the app from the card | 0.11-0.17 s; `app.elf` is 164 KB |
| Memory | 3.2 MB of PSRAM; the receiver's task has 6.5 of its 10 KB of stack left |
| Closing | nothing left behind, by the loader's count |

A burst takes about 40 ms over the link, and now and then 150. Over
770 recorded bursts, looking for the primary signal's peak between samples too
finds real cells 52 times instead of 49.

## 5. Tests

`test/host/test_cells.c` runs the receiver itself against invented cells
(network 001-01 and others that do not exist). `test/host/cells_air.c` is a
transmitter written from the specifications, 36.211/212/213/331 and
38.211/212/213/214/331, not from the decoder; a fake co-processor on virtual
time samples it with noise, a clock 1.9 ppm off and the real one's limits:
requests taken only between bursts, bursts that arrive 110 ms late, sessions
that never start. The search's second task runs there as a thread. It covers a
search over several cells, readings of 5, 10 and 20 MHz 4G cells and of a 5G
one, a cell too weak to read, an empty band, wrong readings of the clock, clocks 9 ppm off
either way, one kept from another board, and random messages, under the address and undefined-behaviour sanitizers.
