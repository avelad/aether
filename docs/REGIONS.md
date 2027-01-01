# Regions and radio rules

Aether is developed in the European Union, for use in the European Union: its
bands, channels and airtime limits are chosen with the EU's radio rules in mind.
It may work in other places, but nobody checks there that it works, or that
using it is legal.

## What that means for you

- **In the EU**, this is where Aether is developed and tried. Countries still differ in
  the details, and your country's rules come first.
- **Anywhere else**, including European countries outside the EU, you use it at
  your own risk. A band that is free in the EU can belong to somebody else where
  you are: 868 MHz and PMR446 are not licence-free in the United States, for example.
- **Everywhere**, whoever transmits is responsible for the frequency, the power,
  the time on air and the antenna. Transmit only where your rules allow it, and only to
  equipment you own or are authorised to operate. Some places also restrict
  what you may listen to.

Aether is not a certified radio product, and designing for the EU's rules is not
a declaration of conformity. It comes **without any warranty, and its authors accept no
liability**, in the EU or outside it, as sections 15 and 16 of the
[GPL-3.0](https://github.com/avelad/aether/blob/main/LICENSE) say.

## What follows the EU today

| | What it is made for |
|---|---|
| [Meshtastic](apps/MESHTASTIC.md) | The regions EU_433, EU_868, EU_N_868 and EU_866 (receive only), with their airtime limits, and 2.4 GHz |
| [Walkie Talkie](apps/WALKIE.md) | The 16 analogue channels of PMR446 |
| [LoRaWAN](apps/LORAWAN.md) | Europe's 868 MHz band. It only listens |
| [APRS](apps/APRS.md) | The LoRa channels of Europe, Poland and the United Kingdom. It only listens |
| [DECT Scanner](apps/DECT.md) | Europe's DECT carriers. It only listens |
| [FM radio](apps/FM.md) | Europe's sound settings and 0.1 MHz steps. It only listens |

**Aether does not enforce every limit.** [Sub-GHz](apps/SUBGHZ.md) sends a saved signal
on the frequency it was recorded on, whatever band that is, and does not
count its time on air. On the LoRa radio it sends at the most the board allows,
which can be above the limit of the band. Meshtastic's power is the
one at the radio, before the antenna adds its gain.

There is no setting for the country: Aether does not know where you are, and does not
adapt by itself.

## Adding another region

Changes for other regions are welcome, and **the community supports them**: the people who
use Aether there write them, try them and keep them working. The project
reviews the code, but cannot try it on the air or say whether it is legal there.

Open an [issue](https://github.com/avelad/aether/issues) first, saying which region and
which apps. A pull request is accepted when:

1. **The EU stays the default**, and nothing changes for whoever does not choose the
   new region.
2. **The region is chosen by the user.** It is never guessed.
3. **Every limit has its source**: the band, power and airtime, with a link to
   the regulator's own text.
4. **What cannot be confirmed does not transmit.** Receive only is a good first step.
5. **Somebody has tried it on a board, where it is legal**, and the pull request says which
   board and what was seen.
6. **This page lists it** as supported by the community, with the
   GitHub name of whoever looks after it.

A Meshtastic region also needs its channel plan, checked against Meshtastic's own,
and an antenna made for its band.

Problems that only happen in one of those regions are for its community to solve. If a
region stops working and nobody looks after it, it can be removed.

## Regions supported by the community

None yet.
