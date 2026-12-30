# FM radio

**From the Store** · [Install FM radio](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD · LR2021 · FM antenna

**Pauses:** [Meshtastic](MESHTASTIC.md)

Listens to broadcast FM, from 87.5 to 108 MHz.

![FM radio in portrait](../images/apps/fm-portrait.png)
![FM radio in landscape](../images/apps/fm-landscape.png)

## What it does

- Searches the band and lists the stations it finds.
- Shows the name, the type of programme and the text the station sends.
- Keeps favourites, with the station's name or your own.
- Plays through the speaker or the headphones.

## Good to know

- Mono only, no recording, and it stops when you close it.
- The internal antenna is far too short: connect an FM antenna to the external
  connector, and choose the internal one again afterwards.

## How it works

Broadcast FM, 87.5 to 108 MHz, on the LoRa radio: play a station, search the
band, see the name and the text each station sends (RDS) and keep favourites.
An external app: it lives on the microSD and is released apart from Aether
(`app-fm-v<version>`). Its sources are `apps/fm/`, built for API 2.0
([SDK](../sdk/README.md)). The receiver is the firmware's
(`components/os_fm`, `os_fm.h`), because it needs more than an app may do: a
radio stream read on time, a demodulator on the P4's vector unit and the audio
output.

It runs on a board with an **LR2021**. On one with an SX1262 it is not on Home
and the Store says so: that chip tunes the band but heard no station in it.

## 1. Screens

**Player.** The frequency with an arrow each side: a press moves 0.1 MHz, held
it runs. Under it the station's name, its programme type and its text; the dial
with the stations of the last search as dots; and how well it comes in. The
grid has *Stations*, *Save* and the favourites, and the row at the bottom goes
to the station before or after (favourites and found together), and stops or
listens.

- The name the user typed wins over the one the station sends. *RDS* beside a
  name says that it came by radio just now.
- The text is shown only when it says more than the name does.
- *Good signal*, *Weak signal* and *No station*, and the dB beside them, come
  from the stereo tone over its noise (§3): they say how it sounds. A mono
  station counts as none. The chip's own dBm are not shown: on V1 a clean
  station read −102 and an empty gap −80.
- With the internal antenna chosen and a poor signal, the card says so and
  where to change it. The app has no antenna or volume control: they are in
  *Settings › Antennas* and the control centre.

**Stations.** That tone along the band as the last search saw it, the
favourites and what was found, with the star that keeps one. *Search* goes through the band, silent,
and then listens up to 5 s to each station for its name; a station pressed
meanwhile plays at once. Cancelled, the search before it stays. On V1 with an
external antenna the band took 44 s and the names of its 30 stations 70 s more,
9 of them with one: a name can take longer than the search waits, and comes
when the station plays. The first time, the list searches by itself.

**The first time** a notice says that Meshtastic neither receives nor sends
while the radio plays, and that an FM antenna on the external connector needs
the internal one chosen again afterwards: Meshtastic transmits through the
antenna selected, and an FM antenna is not made for it.

Leaving the app stops the sound. Opened again, it plays where it was, unless
it was stopped. It keeps its state, favourites and last search in
`/sdcard/appdata/fm/`.

## 2. The radio

The LR2021 gives its raw I/Q, 8 bits each, over SPI:

| Setting | Value | Why |
|---|---|---|
| Rate | 250,000 pairs a second | 500,000 leaves 1 ms in the chip's 1024-byte FIFO, less than the gaps the full system has |
| Filter | 250 kHz | 200 kHz loses 13 to 23 dB of stereo tone on two of the stations tried |
| Gain | fixed, step 10 | automatic gain changes in the middle of the stream |

The reader is a task on core 1 at priority 22, woken by a hardware timer every
640 µs before each read of the FIFO's level. Without the timer, a reader
spinning at low priority was cut 23 times in 20 s while the screen redrew; with
it, none in three runs of 20 s, and the FIFO never passed 616 of its 1024
bytes. It takes 55 to 62 % of core 1 while it plays (V1).

The **antenna** decides what is heard. Indoors on V1, the stereo tone of four
strong stations came 0 to 4 dB over the noise on the internal antenna and 25 to
34 dB on an external one.

## 3. From the radio to the speaker

`fm_demod.c`, on core 0 at priority 5, about 20 % of it:

1. The angle between each pair and the next is the signal: sound, stereo tone
   and RDS together.
2. A filter and one sample in five give 50 kHz mono, then 48 kHz for the
   output, with Europe's 50 µs de-emphasis. The sound is mono.
3. The **19 kHz tone** every stereo station sends is compared with the empty
   gaps at 17 and 21 kHz. Over 20 dB is a clean station, 10 dB a weak one. It
   is what tells a station from its neighbour's edge, and the search asks for
   12 dB and a carrier within 50 kHz of the step.

The sound waits in a buffer 150 ms ahead, so a late moment in the system is not
heard. Another station takes 0.1 s to tune. An alarm takes the speaker and gives
it back (both tried on V1); an ordinary notification stays silent while the
radio plays, as with Music. Music stops when the radio starts.

The demodulator's state is in memory with `MALLOC_CAP_SIMD`: LP RAM, which a
plain internal allocation may return, faults on the vector unit's loads.

## 4. RDS

`fm_rds.c` reads the 57 kHz subcarrier (IEC 62106): programme name (PS), text
(RadioText), type (PTY). Its carrier and its bit clock are off by the same
proportion, up to 135 ppm in one of the stations heard, so the decoder measures
that first and corrects both.

A name is shown once it has come whole and twice. Some stations use it to
send a sentence in turns of eight letters (`RADIO`, `ACTIVA`, `EUROPA`): the
turns are joined. Letters the system's fonts do not have are shown without
their mark (Š as S).

What 30 s of each station gave at one place in Madrid, on an external antenna,
through this decoder (blocks read whole):

| MHz | Name | Blocks |
|---|---|---|
| 92.2 | VIDA FM | 99 % |
| 97.7 | LOS40SUR | 96 % |
| 100.2 | DIVINAFM | 94 % |
| 102.1 | RADIO ACTIVA EUROPA | 78 % |
| 102.7 | KISS FM | 74 % |
| 96.9 | R MARIA | 66 % |
| 107.4 | WAVE FM | 51 % |
| 103.7 | ECUASHYR | 40 % |

The text was empty or the name again in all of them, so do not expect song
titles.

## 5. Limits

- Mono, and no recording or background playing.
- Meshtastic does not listen meanwhile: it is the same radio.
- Weak and mono stations do not show up in a search; the arrows reach them.
- Europe's 50 µs de-emphasis and 0.1 MHz steps only.

## 6. Tests

- `test/host/test_fm.c`: the demodulator and the decoder against a separate
  station encoder (`sim/fm_air.c`): tone, level, noise, a neighbour's edge,
  names in turns, text, type, clock error and character sets, under the
  sanitizers.
- `test/host/run_appload_ui.py` (`--fm` runs its steps alone): the app as built
  for the card on a made-up band of seven stations: the notice, a search, a
  cancelled one, an empty band, favourites, a weak station, a radio that does
  not answer, and both orientations.
