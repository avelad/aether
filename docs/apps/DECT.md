# DECT Scanner

**From the Store** · [Install DECT Scanner](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD · T-Display-P4 V1 · Wi-Fi off

**Pauses:** [Meshtastic](MESHTASTIC.md) · Bluetooth

The bases of the cordless phones around you: who is on which channel, and how
strong.

![DECT Scanner in portrait](../images/apps/dect-portrait.png)
![DECT Scanner in landscape](../images/apps/dect-landscape.png)

## What it does

- Lists the bases heard, home or business, and marks the new ones.
- Follows one with a large signal, to walk towards it.
- Shows what a base announces: encryption, authentication and whether it takes
  a new handset now.
- Shows how busy each of the ten channels is.
- Keeps the names you give them.

## Good to know

- It does not say whether a phone is in use, and never shows numbers or
  conversations.
- It does not know who made a base or how far it is.
- Europe's DECT only.

## How it works

The bases of the cordless phones around the device: who each one is, on which
channel, how strong it comes in and what it announces. An external app: it
lives on the microSD, is released apart from Aether (`app-dect-v<version>`),
needs API 2.0 and receives through the app radio API, `os_rf.h` IQ
([RADIO.md](../RADIO.md) §5). Its sources are `apps/dect/`. It only listens.

## 1. Screens

**The list.** One card per base, in the order they were heard: its name, or
*Base* and the last four digits of its identity; when it was last heard, or
*New* if no earlier opening of the app had heard it; home or business, with the
antenna's number; its channel, its identity (RFPI) and its signal. Three
filters: all, new, business. A base shows once two of its frames have been
read.

**A base.** Its signal, large, whether it goes up or down, and the last
minute's line. While this screen is open the radio waits for that base only,
so it is the screen to walk with. **Name** gives it one; **Details** shows its
identity, the channels it may use, its slot, and what it announces: GAP,
authentication, encryption, and whether a handset can be registered now. Each
of those comes in a frame of its own, so what has not come yet says *Waiting
for it*.

**Channels.** The strongest each of the ten channels was in the last minute,
whoever sent it. A channel is chosen on the chart or with the arrows, and its
bases open from there.

Sideways a base's signal and its data are beside each other, and the list has
two columns.

**What it leaves out, on purpose**
- Whether a phone is being used. A handset's frames and a base's pages for them
  are not read: they say when somebody is at home or on a call.
- The maker. The identity carries a code, but the list of who has which is not
  public.
- A distance. Bases send up to 24 dBm but may send less, and a wall takes more
  than twenty metres of air do. The signal is a percentage of what the receiver
  can tell, and only compares moments and bases.
- Conversations and numbers.

Names and identities are kept in the app's data on the card, 256 of them, to
know the new ones from the old. Nothing sends them.

## 2. What can be received

Only the T-Display-P4 V1 has the receiver, its ESP32-C6 (capability `iq`).
Europe's DECT is ten carriers from 1881.792 to 1897.344 MHz, 1.728 MHz apart;
the bands of other regions are not looked at, nor DECT NR+.

A base sends in every 10 ms frame, in the same slot and carrier, whether there
is a call or not, until it moves to a better one. With more than one antenna,
each is a base of its own in the list.

The co-processor's radio is one: Meshtastic, Bluetooth and the Wi-Fi scans
pause while the app listens. With the Wi-Fi connection on it says so, and its
button turns the Wi-Fi off and starts listening; the Wi-Fi comes back when the
app closes.

## 3. How it receives

| File | What it does |
|---|---|
| `dc_air.c` | The receiver's task: takes bursts, tunes, sets the gain and asks for the next |
| `dc_rx.c` | Finds the frames in a burst and reads their bits |
| `dc_msg.c` | What a frame says |
| `dc_track.c` | The bases heard, their history, and when each sends next |
| `dc_book.c` | The names and the bases known, on the card |
| `dc_dsp.c` | The Fourier transform |

**The frame.** GFSK at 1.152 Mbit/s, ±288 kHz: 32 bits that open the slot,
the S-field, and 64 of A-field, of which 16 are a CRC. Bases and handsets open
with opposite bits, so handsets are told apart before anything is read. It is
written from EN 300 175 parts 2, 3, 5 and 6;
[esp-dect](https://github.com/ESP-DECT/esp-dect) was the proof that the chip
can hear it.

**Finding it.** A burst is 16384 samples at 16 MS/s, 1.02 ms. One transform of
all of it gives every carrier: each is cut out, filtered and brought to 4 MS/s
by a shorter transform back. The frequency from sample to sample is compared
with the S-field wherever the power is over the noise. The mean of those 32
bits, half of them ones, is the base's own frequency error, and with it taken
out the 64 bits that follow are read. Only a right CRC counts.

**The two halves.** At 16 MS/s the receiver is flat for 10 MHz, so the ten
carriers take two tunings, 1886.112 and 1893.024 MHz, by turns. Each holds
five or six, and neither has one on its centre, where the receiver hears
itself.

**One base.** The clocks of the base and the board hold for seconds, so once a
frame is heard the next burst is asked for on another one, 110 ms ahead
([CELLS.md](CELLS.md) §3 says why). While something it announces is missing,
the frame asked for is the one of sixteen that carries it. After eight that do
not hold it, the base has moved and the app looks for it over the ten carriers.

**The gain.** Fixed steps, not the receiver's own control, or levels could not
be compared. The most sensitive one finds bases. For a base that is followed,
the gain goes down when it nears the converter's limit and comes back up as
the signal falls; each change starts the session again, some three seconds.

**Whose a frame is.** Most frames carry the identity. The others belong to the
base that sends on that carrier and that place in the 10 ms; when two could be,
to nobody.

## 4. Measured on V1

Indoors, with the board's own antenna and neighbours' bases only.

| | |
|---|---|
| Reading a burst of 16 MS/s on the P4 | 33 ms at the median, 83 ms at most |
| Bursts looked into, searching | 22 a second |
| Bases found | 6 in 5 s, 9 in 45 s |
| Readings of a base that is followed | 6 to 10 a second |
| Gain index 50 against 70 | 17 dB less |
| Gain index 30 against 70 | 34 dB less |
| Noise of a channel at index 70 | 36 to 38 dB under full scale |
| Weakest base read | 34 dB under full scale |

The gains are a fit over five bases, each measured at every index in two
rounds, leaving out what came within 3 dB of full scale, where the receiver no
longer tells how strong a signal is; the fit is off by 1 dB (rms). The
scale of the percentage comes from the same table: 1 % is the weakest base
read, and 100 % what fills the converter at the least sensitive step.

Checked by hand, not logged: walking towards a base with its screen open, the
signal rises as it should; and the button that turns the Wi-Fi off works.

**Owed:** a run of the released package.

## 5. Tests

`test/host/test_dect.c` runs the receiver against invented bases.
`test/host/dect_air.c` is a transmitter written from the standard, with its own
CRC by long division. A fake co-processor on virtual time samples ten bases
with clocks up to 10 ppm off, with the real one's limits: requests taken only
between bursts, four of them held, some 110 ms late. It covers frames down to
13 dB, 50 kHz off and cut at either end of the burst; noise, handsets and
frames with one bit wrong, none of which may be read; the messages against the
standard's bit numbers; a neighbourhood searched for a minute, a base that
falls silent, one that is followed and moves, somebody walking up to one and
away through every gain; a session that ends; and the notebook, full and
broken.
