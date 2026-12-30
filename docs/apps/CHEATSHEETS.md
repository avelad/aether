# Cheat sheets

**From the Store** · [Install Cheat sheets](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

Twelve reference tables, always at hand.

![Cheat sheets in portrait](../images/apps/cheatsheets-portrait.png)
![Cheat sheets in landscape](../images/apps/cheatsheets-landscape.png)

## What it does

- **Radio**: the NATO alphabet, Morse, Q codes, PMR446 channels, ISM bands,
  Wi-Fi channels, amateur bands and aviation emergency frequencies.
- **Hardware**: ASCII, HTTP status codes and resistor colours, with a
  calculator in both directions.
- **Field**: the Beaufort scale.
- Filters by group and keeps your favourites.

## Good to know

- No search.
- National rules can differ from the regional band tables; the sheets say so.

## How it works

Twelve reference sheets for radio, hardware and the field, as an external app:
it lives on the microSD, is released apart from Aether
(`app-cheatsheets-v<version>`) and needs no radio or network
([SDK](../sdk/README.md)). Its sources are `apps/cheatsheets/`.

## 1. The sheets

| Sheet | Group | Content |
|---|---|---|
| NATO alphabet | Radio | The 26 letters and the ten digits in the ICAO spelling (Zero, Wun, Too, Tree, Fower, Fife, Six, Seven, Ait, Niner), each with its Morse code |
| Morse code | Radio | Letters, digits, 14 punctuation marks and 8 prosigns, in the ITU-R M.1677-1 forms |
| Q code | Radio | 28 codes, from QRA to QFU, with their meaning in the app's language |
| PMR446 | Radio | The 16 analogue/DMR channels at 12.5 kHz and the 32 dPMR channels at 6.25 kHz |
| ISM bands | Radio | 433, 868, 915 MHz and 2.4 GHz with power and duty cycle, EU or US |
| Wi-Fi channels | Radio | 2.4, 5 and 6 GHz, widths 20 to 320 MHz, EU or US, with the overlap |
| Amateur bands | Radio | HF, VHF and UHF band edges of the IARU Region 1 and Region 2 band plans |
| Aviation emergency | Radio | Squawk 7500, 7600, 7700, 7000 and 1200; 121.5 MHz, 243.0 MHz and 406 MHz; MAYDAY and PAN-PAN |
| ASCII | Hardware | 128 codes in decimal, hexadecimal, binary and as the character |
| Resistors | Hardware | The colour code as a calculator, a reverse calculator and a table |
| HTTP status codes | Hardware | 62 codes by class, with the names of RFC 9110 and the IANA registry |
| Beaufort | Field | Forces 0 to 12 with the wind in knots and km/h |

The list filters by All, Favorites, Radio, Hardware and Field. A star on a
sheet's title bar adds it to the favourites. Back returns from a sheet to the
list.

Every label and note is in the six languages of the system. The tables that
are the same everywhere (codes, frequencies, HTTP reason phrases, which stay
in English as in the RFCs) are not translated; where a number has a decimal
part, the mark follows the language (a point in English, a comma in the rest).

The column headings of a table stay pinned at the top of the sheet while its
rows scroll, and leave with the table's last row. The sheets whose rows sit
under group titles alone (Morse, HTTP, aviation emergency) pin nothing.

## 2. Resistors

**Calculator.** 4, 5 or 6 bands. Tapping a band of the drawing selects it and
the palette below it sets its colour, then moves on to the next band. A colour
the selected position does not allow is dimmed. The result is the value with
its prefix, the tolerance, the temperature coefficient (6 bands), the range
the tolerance leaves, and either "standard E24/E96 value" or the nearest one.

Roles by band count (IEC 60062): 4 bands are digit, digit, multiplier,
tolerance; 5 bands are digit, digit, digit, multiplier, tolerance; 6 bands add
the temperature coefficient. Gold and silver are multipliers (×0.1, ×0.01) and
tolerances (±5 %, ±10 %). Tolerances are brown ±1, red ±2, orange ±0.05,
yellow ±0.02, green ±0.5, blue ±0.25, violet ±0.1, grey ±0.01 %; the
temperature coefficient is black 250, brown 100, red 50, orange 15, yellow 25,
green 20, blue 10, violet 5 and grey 1 ppm/K.

**Reverse.** The value is typed on a keypad with its unit (Ω, kΩ, MΩ, GΩ) and
the drawing shows the bands. A value that has more significant digits than the
bands carry is shown rounded and says so; one no multiplier reaches says that
no colours exist for it. The tolerance chips list the colours the tolerance
position allows.

**Table.** Colour, digit, multiplier and tolerance for the twelve colours, and
the temperature coefficient of the nine that carry one.

The standard values are the E24 and E96 series of IEC 60063.

## 3. Radio

**PMR446** (ECC Decision (15)05): channel *n* of the 12.5 kHz plan is
446.00625 + (*n* − 1) × 0.0125 MHz; channel *n* of the 6.25 kHz dPMR plan is
446.003125 + (*n* − 1) × 0.00625 MHz.

**ISM** limits follow ERC/REC 70-03 as Commission Decision 2006/771/EC
harmonises it for the EU: 433.05–434.79 MHz at 10 mW ERP and a duty cycle
below 10 %, or 434.04–434.79 MHz at 10 mW and 100 % for channels of 25 kHz or
less; 868.0–868.6 MHz at
25 mW and 1 %, 868.7–869.2 MHz at 25 mW and 0.1 %, 869.4–869.65 MHz at 500 mW
and 10 %, 869.7–870.0 MHz at 25 mW and 1 % (5 mW and 100 % as well), and
2400–2483.5 MHz at 100 mW EIRP. The 868 MHz duty cycles are the alternative to
the spectrum-access techniques the decision also allows. For the US (FCC 47 CFR 15.247) 902–928 MHz
and 2400–2483.5 MHz are 1 W. 433 MHz is not an ISM band in the US and 868 MHz
is not available there; 915 MHz differs by country in the EU, so the sheet
says so rather than giving a figure.

**Wi-Fi** lists the channels of a band at a width, as the channel plan of
IEEE 802.11 defines them:

- 2.4 GHz: 20 MHz channels 1–13 (EU) or 1–11 (US); 40 MHz is the pair of
  adjacent channels. Channels 1, 6 and 11 do not overlap.
- 5 GHz: up to channel 140 (5725 MHz) in the EU, and U-NII-1 to U-NII-3 up
  to channel 165 in the US (the indoor-only U-NII-4 channels above 5850 MHz
  are not listed); channels that need DFS are marked.
- 6 GHz: 5945–6425 MHz in the EU and 5925–7125 MHz in the US, where 20 MHz
  channel 2 (5935 MHz) sits below channel 1. Widths go up to 320 MHz, which
  come in two sets (320-1 centred on 31, 95, 159; 320-2 on 63, 127, 191) whose
  channels overlap.

The widths a band allows are the only ones offered; changing band moves to
20 MHz when the chosen width is not allowed there.

**Amateur bands** are the band edges of the IARU band plans for Region 1
(Europe, Africa) and Region 2 (the Americas). National rules differ: 6 m in
Region 1 is 50–52 MHz where it is allocated, and 70 cm in Region 2 is
420–450 MHz in the US but 430–440 MHz in most other countries; the sheet's
note says so.

## 4. On the card

The favourites are `/sdcard/appdata/cheatsheets/fav`
([EXTERNAL-APPS §11](EXTERNAL-APPS.md#11-an-apps-data)), 3 bytes: format
version 1, then a 16-bit bitmask (bit *n* is the sheet in list position *n*)
in little-endian order. A file of another version is ignored.

## 5. Code

- `apps/cheatsheets/src/cs_logic.c` (`cs_logic.h`): the colour code and its
  inverse, the E-series, the Wi-Fi channel plans and the PMR446 frequencies;
  pure C, checked by `test/host/test_cheatsheets.c` against vectors taken from
  the standards.
- `apps/cheatsheets/src/cs_data.h`: the tables that need no translation.
- `apps/cheatsheets/src/cheatsheets.c`: the screens. A tap changes the state
  and asks for a redraw from an `lv_async_call`; the widgets that were tapped
  are deleted by it, which cannot happen inside their own event. The pinned
  headings are a copy of the heading row laid over the scroller, placed from
  its scroll position (`lv_obj_get_scroll_y`): LVGL has no sticky
  position, and a row moved inside the scroller would be drawn under the rows
  that follow it.
- `apps/cheatsheets/i18n/T/`: its strings in the six languages.

The sheets have no search: the app API has no system keyboard (`os_input`)
to type into a text field.
