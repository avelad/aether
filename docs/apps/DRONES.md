# Drone Detector

**From the Store** · [Install Drone Detector](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD · T-Display-P4 V1 · Wi-Fi off

**Pauses:** [Meshtastic](MESHTASTIC.md) · Bluetooth

Finds the DJI drones around you by the identification they send over their
video link, whether or not their Remote ID is on.

![Drone Detector in portrait](../images/apps/drones-portrait.png)
![Drone Detector in landscape](../images/apps/drones-landscape.png)

## What it does

- Lists the drones heard, with their signal and whether they are flying, and
  those of the last 30 minutes.
- Warns of a possible drone by its video link, before identifying it.
- Draws each one's signal over the last five minutes.
- On older drones (O2, O3), reads the model, height, speed, position, the
  pilot's position and the serial number.

## Good to know

- The newest drones (O4) encrypt their position, height, model and serial
  number.
- The first identification can take more than ten minutes, and finding none
  does not mean there is none.
- Reading O2 was checked on published recordings only, and O3 not at all.
- Only DJI. For any drone's Remote ID, use [Air traffic](TRAFFIC.md).

## How it works

The DJI drones around the device, by DroneID: the identification they transmit
in the same bands as their video link. Before a drone is identified, the app
can also tell that there is one by that link itself. An external app: it lives on the
microSD, is released apart from Aether (`app-drones-v<version>`), needs API
1.6 and receives through the app radio API, `os_rf.h` IQ
([RADIO.md](../RADIO.md) §5). Its sources are `apps/drones/`. It only listens.

DroneID is not Remote ID. Remote ID is the open broadcast over Wi-Fi and
Bluetooth that the law asks for, and [Air traffic](TRAFFIC.md) receives it.
DroneID is DJI's own, over its video radio (OcuSync), and is there whether
Remote ID is on or not. The app is apart from Air traffic because the two need
the co-processor in different ways: while it takes samples, Remote ID stops.

## 1. Screens

**Searching.** The app listens as soon as it opens: first for any drone's
video link, counting down, and then for DroneID, saying for how long.
Identifying a drone can take more than ten minutes (§4), and finding none does
not mean that there is none: both are on the screen.

**A possible drone.** A video link that no identified drone accounts for is an
amber row, *Possible DJI drone · Not identified*, with its own signal, and the
app goes on trying to identify it. It says that there is a link, not which
drone, where, or how many. It goes away 30 s after the link was last heard, or
when a drone is identified, is not kept in *Seen before*, and is not shown
while an identified drone is present: a second one that is not identified
would go unnoticed.

**The list.** One row per drone: its name, whether it flies, its radio, how
long since the last frame and four signal bars. A drone unheard for 60 s moves
to *Seen before*, and is forgotten after 30 minutes. Nothing is written to the
card, and closing the app forgets everything.

**A drone.** Its signal over the last five minutes, drawn the same for every
kind, then what is known of the transmission: its generation, whether its data
are open, the last frame, since when, how many and the channel. The line has
gaps where the drone was on its other channels.

| | O2, O3 | O4, O4+ |
|---|---|---|
| Name | The model, *DJI Mini 2* | The session's identifier, *DJI · 7F3A 91C2* |
| In flight, on the ground | Said by the drone | Deduced: frames with nothing in them come from a drone that has not taken off |
| Height, speed, position, pilot, serial number | Yes | Encrypted |

The signal is the ratio of the frame to the noise in it, in dB. It compares
moments; it is not a distance, and the app offers none.

Sideways the list and the chosen drone are beside each other.

**Settings**, behind the gear, kept in the app's data on the card:

| | Choices | |
|---|---|---|
| Warn of possible drones | **On**, off | Off, the radio is on DroneID all the time |
| First search | 10 s, **20 s**, 1 min | For links, on opening; it ends with the first one heard |
| Search again | No, 30 s, **1 min**, 5 min | One round of the band for links, every so often |
| DroneID channel | 2414.5, **2429.5**, 2444.5 MHz | The others carry O4 and O4+ only |

## 2. What can be received

Only the T-Display-P4 V1 has the receiver, its ESP32-C6 (capability `iq`). It
tunes 1850–2700 MHz: of DroneID's channels, those in 2.4 GHz. That does not
hide the drones that fly on 5.8 GHz: DroneID goes round the channels of both
bands whatever the video uses.

For DroneID the app stays on one channel, **2429.5 MHz** unless the settings
say another: both families of drones use it, and every drone comes back to it.

The video link is on the air all the time, and the remote and the drone share
its channel, but it moves over the band: for it the app goes round 2.4 GHz.
Only a link with 15 or 30 kHz between carriers is told, as O4+ sends it; the
other generations' are not checked, and one on 5.8 GHz is not heard.

| | O2, O3 | O4, O4+ |
|---|---|---|
| Every | 0.64 s | 0.64 s |
| Channels | 8 on a Mavic 2 | 7: 2414.5, 2429.5, 2444.5, 5756.5, 5776.5, 5796.5, 5816.5 MHz |
| Order | 13 frames on each, by a table of 32 | One frame on each, by a count of 256 modulo 7 |
| Back on ours | Up to 96 s later, for 8 s | 4.48 s later; 2.56 s once in 163.84 s, where the count wraps |

**What the generation shown means.** An encrypted frame says O4 or O4+, and
nothing in it tells which. An open one names its model, and the app says O2 or
O3 only where the maker's specifications of that model do: *O2 or O3*
otherwise. An empty one says nothing, but its rhythm does: seven steps apart is
*probably* O4 or O4+. The specification's author puts the seven-channel layout
from the Mavic 3 on, so a rhythm alone never decides what a later message
says otherwise.

**The encryption.** Each flight's key goes out wrapped with SM2 for a key that
DJI keeps in the AeroScope receiver's module. No public way to read it is
known, and the app does not try.

The co-processor's radio is one: Meshtastic, Bluetooth and the Wi-Fi scans
pause while the app listens. With the Wi-Fi connection on it says so, and its
button turns the Wi-Fi off and starts listening; the Wi-Fi comes back when the
app closes.

## 3. How it receives

| File | What it does |
|---|---|
| `dr_air.c` | The receiver's task: takes bursts and asks for the next |
| `dr_link.c` | Tells whether there is a video link in a burst |
| `dr_track.c` | The drones heard, their clocks, and when to listen for each |
| `dr_rx.c` | Finds a frame in a burst and turns it into soft bits |
| `dr_code.c` | Descrambling, rate matching, turbo decoder and CRC |
| `dr_msg.c` | The message, and the models' names |
| `dr_dsp.c` | The Fourier transform |

**The frame.** OFDM like LTE's, 15.36 MS/s, 600 carriers, eight symbols: six
of data and two references, Zadoff-Chu sequences of roots 600 and 147. The
older drones send a ninth symbol first, which carries nothing. The data are
one turbo block of 173 bytes with a CRC24; inside, a length, the message and a
CRC16. It is all written from the published descriptions:
[EdwardBlair/dji-droneid-spec](https://github.com/EdwardBlair/dji-droneid-spec),
[proto17/dji_droneid](https://github.com/proto17/dji_droneid),
[RUB-SysSec/DroneSecurity](https://github.com/RUB-SysSec/DroneSecurity) and
[luyii-code-1/dji-ocusync-droneid-research](https://github.com/luyii-code-1/dji-ocusync-droneid-research).

**Finding it.** A burst is 16384 samples at 16 MS/s, 1.02 ms, and a frame
0.57. The first reference is looked for on the centre 4 MHz, through short
transforms, and the best three places are measured again on every sample. It
matches even when the crystals are far apart; the second one does not, so the
offset is taken out first: its fraction of a carrier from the prefixes, and
the whole carriers, two to either side, by which one matches. Both references
have to be there: Wi-Fi reaches only ever one.

**The video link.** It is OFDM too, 9 or 18 MHz wide, with Zadoff-Chu symbols
among the ones that carry data
([huangjiansheng321-cloud/dji-drone-ocusync-research](https://github.com/huangjiansheng321-cloud/dji-drone-ocusync-research)
publishes its layout). Their root is not the same in every link, so no
reference can be matched: they are known by their shape. The phase of such a
symbol bends evenly over its carriers, so the step from each carrier to the
next turns at a steady rate whatever the root, and those steps make one pure
tone. How pure is the likeness, 0 to 1, and over 0.6 it is a link. The centre
3.84 MHz of a burst is enough, and it is looked into every 36 samples of
those, twice a symbol's prefix. An impulse and its echoes make a tone as well,
a slow one, which is left out.

**Sharing the radio.** A round is nine centres 8 MHz apart, from 2408 to
2472 MHz, six bursts on each. The first search goes round until a link is
heard or its time is up; later, one round at a time. Once there is a link,
the radio is on DroneID and looks at the link's own centre every 10 s, only
to know if it is still there. While an identified drone is being followed
there are no rounds at all.

**Following it.** A drone's frames fall on a 0.64 s grid of its own crystal,
which tells drones apart even when their frames say nothing. Two of them two
seconds apart measure that grid well enough to be waiting in the right
millisecond two minutes later. Between those moments the bursts follow each
other as fast as they come, so following one drone does not stop the search
for others. A frame that nobody could read counts only when another falls on
its grid. The drones of the newer kind are waited for where their count can
bring them back, 4.48 or 2.56 s on; the others, at every step.

**Asking ahead.** A burst is asked for 110 ms before
([CELLS.md](CELLS.md) §3 says why), and the session has no period.

**Which core.** While the system's radio task waits for a burst it keeps core 1
to itself, so the receiver runs on core 0, below the screen. It shares that
core with the drawing, so nothing on the screen is animated: the ring moves
twice a second. And it lets go of the core for a tick after every burst, or the
idle task never runs and the system's watchdog reports it every 5 s.

## 4. How long it takes

The bursts cover a small part of the time and the drone is seldom on the
channel, so the first frame is luck. Simulated on the calendars above, at
20 bursts a second:

| | Half the times within | Nine in ten within |
|---|---|---|
| O4, O4+ | 4.5 min | 12.6 min |

Those are with the radio on DroneID all the time. A round for links is 54
bursts, some 7 s at the rate of §5, so the default of one a minute leaves
DroneID about an eighth less; that is a calculation, not yet a measurement. An O2 takes about as long. Once heard, a drone is followed almost
frame by frame.

## 5. Measured

On V1 the app takes 21 bursts a second and looks into each in 46 ms, in either
orientation. With `lv_spinner` for a ring it is 18, and 54 ms.

With a DJI Mini 5 Pro (O4+) and a T-Display-P4 V1:

| | |
|---|---|
| Drone off | No frame in 1537 bursts |
| On, on the ground, with and without a position | One frame every 4.48 s, all empty |
| In flight, 50 to 400 m away, in a park with trees | 24 frames heard; 21 of the 23 kept were read, all with the same identifier |

Those come from recorded bursts. The receiver reads every frame that an
independent decoder does from them, byte for byte, and one more; and it finds
none in some 570 bursts that hold none.

The video link's detector alone, going round the band on V1 with the same drone
on the ground, in a flat with Wi-Fi around:

| | Bursts | Links | Highest likeness |
|---|---|---|---|
| Drone off, then its remote alone | 3431 | 0 | 0.44 |
| Drone and remote on, 3 min | 1472 | 160 | 0.95 |

With the drone on, the longest time without a link was 17 s, which is why the
warning lasts 30. It took some 108 ms a burst, so 8 a second.

O2 was checked with the two recordings that DroneSecurity publishes, brought
to 16 MS/s: all ten frames that were found in them, eight of a Mini 2 and two
of a Mavic Air 2, are read, and the model, serial number and places are the ones
their own reader gives. The app differs from it in two fields and the recordings
back the app: the state's bits count from the lowest (the Mini 2 without a position is
on the ground, the Mavic Air 2 4 m up is flying), and heights are decimetres
(that one climbs at 0.27 m/s and gains 0.3 m between two frames).

**Owed:** on the board, how soon the app warns and how much the rounds delay an
identification; how far a link is told, and with other models than this one; O2 received by the board itself, O3 altogether, other O4 models,
other countries' channels.

## 6. Tests

`test/host/test_drones.c` runs the receiver against invented drones.
`test/host/drones_air.c` is a transmitter written from the description, whose
coded bits for the specification's worked example match its published
SHA-256. A fake co-processor on virtual time samples a sky of drones on their
calendars, with noise, clocks that differ and the real one's limits: requests
taken only between bursts, four of them held, some 110 ms late. It covers
frames of both kinds down to 1 dB, 31 kHz off, with an echo and cut at either
end of the burst; noise and foreign OFDM; the messages and 20,000 random ones;
eleven minutes with a newer drone over four wraps of its count; ten with an
older one; a take-off; three drones at once; a session that ends; and a board
seven times slower. The video link is told in 48 invented bursts of any root,
both spacings and 4 dB up, and not in tones, impulses, chirps or OFDM without
its telling symbols; and the radio's time is followed through a link that
comes and goes, a drone that is identified, and every setting.
