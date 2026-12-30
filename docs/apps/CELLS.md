# Cell Scanner

**From the Store** · [Install Cell Scanner](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

**Can pause:** [Meshtastic](MESHTASTIC.md) · Bluetooth

The mobile phone cells around you, read from what each one broadcasts to every
phone.

![Cell Scanner in portrait](../images/apps/cells-portrait.png)
![Cell Scanner in landscape](../images/apps/cells-landscape.png)

## What it does

- Finds 2G cells at 900 MHz, NB-IoT at 800 MHz, and 4G and 5G between 1850 and
  2700 MHz.
- Lists them by operator, with their frequency, width and signal.
- Opens a cell to read its networks, area, number and neighbours, and follows
  its signal.
- Draws the spectrum of each band with the cells over it.

## What each board receives

| | V1 with SX1262 | V1 with LR2021 | V2 and AIR | What pauses |
|---|:-:|:-:|:-:|---|
| **2G** · 925–960 MHz | — | ✅ | ✅ | Meshtastic |
| **NB-IoT** · 791–821 MHz | — | ✅ | ✅ | Meshtastic |
| **4G and 5G** · 1850–2700 MHz | ✅ | ✅ | — | Meshtastic and Bluetooth. Wi-Fi has to be off |

2G and NB-IoT are received by the LR2021, and 4G and 5G by V1's ESP32-C6. V2 and
the AIR have not been tried on real hardware yet.

## Good to know

- It does not receive 3G, or cells outside those bands: they appear only as
  neighbours.
- It does not place cells on a map: they do not broadcast where they are.
- It joins no network, follows no phone and sends nothing.

## How it works

The 2G, 4G, 5G and NB-IoT cells around the device: whose they are, their frequency and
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

**Cells.** One row per cell under its operator, those not read yet last: 2G, 4G,
5G or IoT, frequency, width (a 2G one, its channel and cell number; an NB-IoT
one, where its carrier is against the operator's 4G), who shares it (*with DIGI*), whether it is standalone 5G
or offers 5G, and its signal. The filter shows one technology, and says how many
cells of each there are. 3G cannot be received, nor 2G on a board without the
LR2021 (§2): their filters list the ones that 4G cells announce as neighbours,
and by whom. *Search* looks for what is chosen (below) and names each cell it finds:
until there is a first cell its progress is in the middle of the screen, and
then in the line above the list;
*Read all* reads each one whole; *Spectrum* opens the bands. The last search is
kept on the card and is there when the app opens again; the app never starts
one by itself.

**What to search.** On a board with the LR2021 the first screen asks, with a
switch each: 2G (900 MHz, about 2 min), NB-IoT (800 MHz, about 3 min) and, with
the co-processor's radio, 4G and 5G (1850–2700 MHz, about 5 min), which are one
because they share the bands and the pass over them. Below, how long the chosen
ones take together and what pauses meanwhile. Once there is a list, the chip
*Looks for* beside the filter names the choice and opens the same switches in a
sheet, while *Search* stays one tap. The choice is a setting: it is kept on the
card, as what is left out, so a board that receives more searches that too. At
least one has to be on. With only 4G and 5G to receive nothing is asked.

A search replaces the cells of the kinds it looks for. The others stay, with the
time they were last received (*from 18:10*, or the day if it is another), and
give up their place first when the list is full.

**A cell.** It reads itself on opening, message by message, and then follows
its signal once a second while it is open, with a graph of the last minute.
Frequency, band, width and the range it occupies; its networks, tracking area,
cell number (a 4G one as base station and sector) and physical code; whether
it offers 5G, lets phones in, its reference power and antenna ports; and how
many frequencies it announces of each generation. What a cell does not
broadcast is not shown.

A 2G cell has its beacon's frequency and channel (ARFCN), the channels it uses
and how much they add up to, its network, location area, cell number, base
station code (BSIC) and whether it lets phones in. Under that, the channels of
the beacons it announces: the ones received here are filled and open their
cell.

An NB-IoT cell, the network for meters, trackers and other things, has the
frequency it sends on and the one things answer it on, where its carrier is
(the guard band of a 4G one, inside it, or a channel of its own), the levels of
coverage it serves (up to three: things in worse places get their messages
repeated more), and the other carriers it announces, beside its network, area,
number, code, access, power and antenna ports.

With too little signal it says so and offers *Read
again*: a window is often enough.

**Neighbour map.** The cell in the middle and what it announces around it, by
generation: filled when a cell is received here on that frequency, outlined
when it is only announced; the cells on its own frequency are one node, with
their count. A tap says the frequency, band and operator. It shows
technologies, not directions: a cell does not broadcast where it is.

**Spectrum.** The level of 791–821 and 925–960 (with the LR2021), 1850–1880, 1930–2000, 2110–2200 or 2620–2690 MHz
from the last search, with each cell over what it occupies. A tap names it and
opens it; a 2G cell's other channels, which are not together, are then lines of
their own; *Measure again* takes only that band.

The screen stays on while the app is open, searching or not.

The signal is relative, in dB at the receiver's fixed gain, with the system's
four bars (two from 20 dB, three from 28, four from 38): it compares places and
moments, and is not dBm.

## 2. What can be received

There are two receivers, and a board shows what its own can hear. The
ESP32-C6 of the T-Display-P4 V1 receives 4G and 5G between 1850 and 2700 MHz;
the LR2021, the LoRa chip of V2, AIR and some V1, receives 2G and NB-IoT. The manifest
asks for `radio`, which every board has; a V1 with the SX1262 has 4G and 5G
only, and a board with the LR2021 and no C6 has 2G and NB-IoT only.

| | |
|---|---|
| Bands searched | 1850–1880 (B3/n3 upper part, B2/B25), 1930–2000, 2110–2200 (B1/n1, B4/B66), 2620–2690 (B7/n7) |
| 2G | GSM 900, extended band included: 925.2–959.8 MHz, channels 975–1023 and 0–124. Not 850, 1800 or 1900 |
| NB-IoT | 800 MHz (B20): carriers from 791.1 to 820.9 MHz, every 100 kHz, in a guard band, inside a 4G carrier or alone. Not 700, 900, 1800 or 2100 MHz |
| 4G | FDD, 3 to 20 MHz wide, 1, 2 or 4 antenna ports |
| 5G | FDD with 15 kHz synchronisation signals, whose control channel is 48 blocks wide and one symbol long |
| Not read | TDD (B38, B41/n41); 5G with 30 kHz signals; 1.4 MHz cells' messages; 4G and 5G below 1850 or above 2700 MHz, such as 700, 800, 900 and 3500 MHz |
| 3G | Not received; shown as 4G cells announce it |

A 5G cell that only works beside a 4G one (non-standalone) may broadcast no
system information: it is listed with its frequency and code, with no name.

The co-processor's radio is one: Meshtastic, Bluetooth and the Wi-Fi scans
pause while the app receives, and come back 5 s after it ends. The Wi-Fi
connection takes that radio whole: with it on, a search that includes 4G and 5G does its 2G and NB-IoT part and
then says so, with a button that turns the Wi-Fi off (`os_rf_wifi_off()`) and
goes on from there. The Wi-Fi comes back when the app closes: the setting is not
touched. 2G and NB-IoT need none of it: they pause Meshtastic only.

The LR2021 needs a decent antenna: the external one, chosen in Aether's
settings, hears far more than the internal.

## 3. How it receives 4G and 5G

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
| `cl_rrc.c` | The messages: SIB1 and what neighbours the others announce (4G SIB2–SIB7 and SIB24; 5G SIB2, SIB4 and SIB5; NB-IoT SIB2–SIB5) |
| `cl_plan.c` | Operators' names |
| `cl_tables.c` | The 3GPP tables, as data |
| `cl_g_air.c`, `cl_gsm.c` | 2G (§4) |
| `cl_n_air.c`, `cl_nb.c` | NB-IoT (§5) |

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

## 4. How it receives 2G

A GSM cell is a set of 200 kHz channels, one of them its beacon, always on the
air at full power. The LR2021 streams a channel at 250 kS/s
([RADIO.md](../RADIO.md) §5) and `cl_g_air.c` treats the stream as one long
recording: a place in it is a count of samples, what is wanted is copied out,
and what was not read in time is skipped without losing the count.

**Finding.** The search takes the 174 channels one by one, 115 ms each. A
beacon sends a pure tone, 67.7 kHz over the carrier, five times every 235 ms;
`cl_gsm_tones()` looks for a stretch as long as that with most of its energy in
one frequency. One frame after a tone comes the synchronisation burst, with the
station's code and the number of the frame. Its ten check bits pass by chance
now and then, so a cell counts only once a broadcast message, with forty, has
been read. Two cells far apart can share a channel: up to four are told apart
by where their frames fall. The one found is read at once until it says whose
it is, for at most three of its cycles of 1.9 s: coming back would take
longer.

**Reading.** The frame number says when each message goes out: eight
multiframes of 235 ms carry system information 1 to 4 in turns. A burst is
brought to two samples a symbol, its echoes are measured on the known sequence
in its middle (five symbols of them) and undone by going through all their
combinations, forward and backward; four bursts make a message. SI 1 has the
cell's own channels; SI 2, 2bis and 2ter its neighbours'; SI 3 its number, area
and network; SI 4 the last two again. The channel lists come in seven formats
(TS 44.018 10.5.2.13), all of them read.

Only frames 2 to 5 of each multiframe, the broadcast channel, are looked at.
Paging is in others of the same carrier, and nothing asks for those.

**Following.** Once a second, the next tone: that it is there says the cell
still is, and the chip says how strong the channel is.

A stream that breaks is started again and its channel looked at once more; what
a reading already had counts. All of this runs in the search's second task, on
core 0: the reader of the radio's stream takes half of core 1.

2G goes first in a search and NB-IoT after it, since they need neither the co-processor nor the
Wi-Fi off. If the LR2021 does not start, 4G and 5G are searched all the same.

## 5. How it receives NB-IoT

An NB-IoT carrier is 180 kHz wide, twelve subcarriers of 15 kHz, so it fits
whole in the same 250 kS/s stream as a 2G channel, and `cl_n_air.c` shares that
stream's count of samples. Everything a cell says of itself is on the one
carrier.

**Finding.** The search takes the 299 places of the 100 kHz raster one by one,
115 ms each. `cl_nb_find()` looks for the primary signal, the same for every
cell and sent every 10 ms: the 115 ms are folded over each other, frequency by
frequency, and the secondary signal, every 20 ms, then says which of the 504
codes the cell has and where in eight frames it is. A carrier sits 2.5 or
7.5 kHz off the raster, or on it, and the radio's own clock moves that by up to
2.8 kHz more. A 2G beacon or a first cell gives the clock's error away: from
then on a third of the frequencies are enough with a beacon, and a ninth with a
cell of its own, whose pilots say it better. Without 2G before it, the search
takes the clock the last one ended with, and repeats itself without it if that
finds nothing, as the kept clock may be another board's. The radio is sent on to the next
channel while the last one's samples are worked on.

A primary signal answers by chance now and then, and 4G and 2G carriers make it
do so more: in a sweep of the band by itself, tens of places. None of them has
a message behind it, so a cell counts only once its SIB1, with a 24-bit check,
has been read.

**Reading.** The master block comes in eight parts of 80 ms, each sent eight
times, and says the frame, the antenna ports, where the carrier is and how SIB1
is sent. SIB1 takes eight subframes and comes 4, 8 or 16 times every 2.56 s; it
says whose the cell is, and when the other messages go out. Of those, SIB2 has
the frequency to answer on, the levels of coverage and the power; SIB4 and SIB5
the neighbours. The repeats of a message add up until its check matches: that
is what NB-IoT is made for, and it lets a cell under the noise be read.

While it reads, each subframe's pilots correct the frequency, and the place a
twentieth of what they say. Only the subframes of the messages asked for are
looked at. When the work falls behind what the radio holds, half a second, it
goes on from the first frame there still is. Paging goes out in others, and nothing asks for those.

**Following.** Once a second, eight subframes of the master block: the level is
the carrier's own, its pilots' share of what the chip says of the channel, so a
strong 4G beside it does not count.

## 6. Measured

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

2G, on a V1 with the LR2021 and its external antenna, indoors, with the whole
system running:

| | |
|---|---|
| Cells found | 31 of three operators, 28 of them named: the other three too weak |
| Search of the band | 1 min 20 s to 2.5 min, with no break in the stream |
| A cell's page, everything it says | 1 to 3 s |
| Looking through 115 ms for tones | 68 ms of the P4; 290 ms at most, on a pure tone |
| One synchronisation burst, one message | 4 ms, 10 ms |

Beside an independent decoder (Python, from the same specifications) on 23
recordings of real channels: 494 synchronisation bursts against 478, 88
messages against 90, and none that differed.

NB-IoT, on the same board and place, with the whole system running:

| | |
|---|---|
| Cells found | 7 on five carriers of three operators, all in guard bands and all named |
| Search of 2G and NB-IoT together | 3 min 54 s, with no break in the stream |
| Search of NB-IoT alone | 2 min 44 s with the clock unknown, the first cell at 5.5 s; 2 min 22 s with the last search's clock |
| A cell's page, everything it says | 2.5 to 11.6 s; 22 s or more for one about as strong as what covers it, and not always whole |
| Looking through 115 ms for cells | 0.84 s of the P4 with the clock unknown, 0.25 s after a 2G beacon |
| One subframe | 0.38 ms, of the 1 ms it lasts |
| Trying for the master block, one frame in eight | about 65 ms |
| One message of 440 or 680 bits | 7 ms, 10 ms |

Several cells of an operator share a carrier, and where they arrive about as
strong as each other they cover each other: on such a carrier a search finds
one, or none, and not the same one each time.

V2 and AIR carry the same LR2021 and are not measured.

## 7. Tests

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

`test/host/test_cells_2g.c` checks the 2G codes against libosmocore's published
vectors, the lists against an encoder written from TS 44.018 annex J, and the
session and the reader against `sim/gsm_air.c`, a transmitter written from the
specifications: noise, echoes, clocks off, two cells on a channel, a stream that
starts over and a radio that does not start.

`test/host/test_cells_iot.c` checks the NB-IoT messages against ones with
invented contents packed by srsRAN's ASN.1 encoder, whole, cut short and at
random, and the session and the receiver against `sim/nb_air.c`, a transmitter
written from the specifications: one and two antenna ports, each place a
carrier can be, both ways of scrambling, a signal under the noise, clocks off,
two cells on a carrier, a stream that starts over, a P4 that falls behind and an
empty band.

The simulator receives the same made-up air (`AETHER_SIM_LORA=lr2021`), through
`os_rf.h` and the app itself.
