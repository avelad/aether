# Sky

**From the Store** · [Install Sky](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

**Optional:** GPS · Internet

The sun, the moon, the planets and what is coming in the sky, for where you are
and any day from 1900 to 2100.

![Sky in portrait](../images/apps/sky-portrait.png)
![Sky in landscape](../images/apps/sky-landscape.png)

## What it does

- **Sun**: rise and set, twilights, golden hours, the length of the day and a
  whole year in one drawing.
- **Moon**: phase, distance, rise and set, and a calendar with the moon of each
  day.
- **Planets**: a map of the sky through the night, and when each one can be
  seen.
- **Events**: eclipses seen from here or elsewhere, meteor showers, seasons and
  supermoons.
- **Satellites**: when the space station and others can be seen, and when
  weather and amateur radio satellites pass, with their corrected frequencies.

## Good to know

- The times are for a flat horizon: it does not know your mountains or the
  weather.
- It does not warn you while it is closed.
- Satellites need the internet once, to download their orbits. Everything else
  works without it.

## What it needs

The clock has to be set. Your position comes from GPS, or you type it in. The
internet is only for the satellites.

## How it works

The sun, the moon, the planets and what is coming in the sky, for where the
board is and any day from 1900 to 2100: golden hours, moonrise, eclipses,
meteor showers and which planets are up tonight. And when the space station
and other satellites pass, to see them or to hear them. An external app: it
lives on the microSD, is released apart from Aether (`app-sky-v<version>`) and
needs no radio. Everything is worked out on the board; only the satellites'
orbits come from the internet, and stay on the card. Its sources are
`apps/sky/`, built for API 2.0 ([SDK](../sdk/README.md)).

## 1. Screens

Five tabs. Sun, Moon, Planets and Satellites share a day, chosen with the
arrows or the calendar; Events has a year of its own.

**Sun.** The day's drawing: the sun's height hour by hour over the colour of
the sky, the moon dotted, and a finger on it gives the height, direction and
time at any minute. Under it, the next blue or golden hour and how long is
left, and a table with morning and evening side by side:

| Row | The sun is |
|---|---|
| Dark night | under −18° |
| Nautical | −12° to −6° |
| Blue hour | −6° to −4° |
| Golden hour | −4° to +6° |
| Rise, set | at −0.833°: the upper edge, refraction included |

Then the day's length and how it differs from the day before. Where the sun
stays down or up all day, the app says so and until when, and a twilight in
one piece takes one row. *The year* draws every day of a year as a column, so
the seasons and the clock changes are seen at once, with solstices and
equinoxes.

**Moon.** The disc as it looks from this hemisphere, how much is lit, the
distance, when it rises, is highest and sets, and the next four phases. It is
the moon that is up now, or the one that rises that day; `+1` and `−1` mark a
time on the next day or the one before.

**Planets.** The sky as a map: the zenith in the middle, north up and east to
the right, as in Compass. The slider goes from sunset to sunrise. The list
says between what hours each of the five is seen with the naked eye: the sun
under −6° and the planet over 3°, to within ten minutes. One opened adds its
brightness, distance and how long its light takes. Fifteen bright stars are on
the map for reference; *Settings* hides them. Uranus and Neptune are not
there: the naked eye does not see them.

**Events.** A year of them, with what comes next on top, and a filter:

- **Eclipses of the sun**, with begin, maximum, end, how much is covered and
  the drawing of it. They change with the place, so *Work it out elsewhere*
  takes other coordinates without touching the board's position.
- **Eclipses of the moon**, with each contact and whether the moon is up.
- **Meteor showers**, the seven main ones: the two best hours in the dark, how
  high they come from and how much the moon lights the sky.
- Seasons, phases, and **supermoons**: full moons nearer than 360,000 km.

**Satellites.** Three groups, each with what passes next on top and the list
under it:

- **Visible**: what is seen with the naked eye tonight and the six nights
  after: the space station, Tiangong and Hubble, or every bright satellite and
  rocket stage CelesTrak lists, tonight only.
- **Weather** and **Amateur radio**: the passes of the next 24 hours, by day
  too, of the 21 satellites whose frequencies the app knows.

The filter also sets the lowest height worth listing, 10° to 40°. A pass opens
with its track on the map of the sky, dotted where the satellite is up but not
seen, and when and where it appears, is highest and goes. While it passes, the
screen follows it each second: where to look, or the frequency to listen and
transmit on, corrected for the Doppler shift. *More* lists that satellite's
passes for ten days.

**Calendar.** The moon of each day and a dot on the days with an event. The
month's name opens a picker by month, year and ten years.

## 2. Position and clock

The position is asked for once, from the GPS or typed in, and kept in `/sdcard/appdata/sky/settings`. With the GPS chosen, each
opening listens quietly for up to three minutes and takes a new position if
the board has moved more than about two kilometres. It is used for nothing
else and leaves the board nowhere.

Without a clock nothing would be right, so the app says that it is missing;
the GPS sets it, and choosing a date works meanwhile. Times are in the board's
time zone, also when an eclipse is worked out for somewhere else.

The system's number keyboard has digits only, so each coordinate has beside it
a button for the decimal mark and one with its letter, which changes north for
south or east for west. A minus from a real keyboard is taken too.

## 3. The satellites' orbits

They come from [CelesTrak](https://celestrak.org) through `os_http.h`: three
small CSV files, kept as they arrive in `/sdcard/appdata/sky/`. The repository
carries none of that data. CelesTrak blocks who asks too often, so:

- the first download is only on request; after that the app renews orbits over
  a day old when Satellites is opened, unless *Settings* says not to;
- a group is never asked for twice within two hours;
- a refusal, or an answer that is not a list of orbits, stops everything for
  two hours, and no answer at all for fifteen minutes. That is kept on the
  card, so closing the app does not get around it.

An orbit ages, since the air slows satellites in ways nobody can foresee:

| From the orbit's date | The app |
|---|---|
| over 3 days | says so in the pass |
| over 7 days | marks the times with ≈ and suggests going out earlier |
| over 30 days | works out nothing |

A satellite crosses the sky in minutes, so this tab needs the clock set:
choosing a date is not enough. The passes are searched for in turns of 12 ms,
so the screen goes on meanwhile.

The frequencies are in the app (`sky_radio.c`), from the
[SatNOGS DB](https://db.satnogs.org), CC BY-SA 4.0.

## 4. How it is worked out

`sky_astro.c`, in the C of the app, with no tables to download:

- **Sun**: the leading terms of VSOP87 for the Earth, with nutation and
  aberration.
- **Moon**: the full tables 47.A and 47.B of Meeus' *Astronomical
  Algorithms*, and parallax: from the ground the moon is up to a degree lower.
- **Planets**: JPL's approximate elements, made for 1800 to 2050 and a few
  minutes of arc worse by 2100.
- **Eclipses**: the discs of sun and moon as seen from the place, and the
  Earth's shadow with Danjon's enlargement.
- **Showers**: the International Meteor Organization's solar longitudes,
  rates and radiants.

- **Satellites** (`sky_orbit.c`): SGP4, the model these orbits are made for,
  for those that go round in under 225 minutes. One is seen when it is over
  the lowest height, in sunlight, and the sun is under −6° here.

The P4 has no double-precision unit: doubles are kept for time, and the
series are in single precision.

Checked against independent references (`test/host/test_sky.c` and
`test_sky_orbit.c`):

| What | Reference | Within |
|---|---|---|
| Rise, set and twilights, six places and dates | US Naval Observatory | 1.1 min |
| Phases | US Naval Observatory | 1 min |
| Solstices and equinoxes | US Naval Observatory | 1.5 min |
| Eclipse of the sun: A Coruña 2026, Dallas 2024, Albuquerque 2023 | US Naval Observatory | 20 s; how long it is total, 12 s |
| Ten eclipses of the moon, 2025 to 2097 | NASA's catalogue | 20 s at the maximum; each part, 4 min |
| Positions in 1905, 2026 and 2095 | JPL Horizons | planets, 0.2° |
| SGP4, five satellites | the vectors published with *Revisiting Spacetrack Report #3* | 0.03 km |
| The space station seen from Greenwich | JPL Horizons | 0.7 km, which is the aberration of light the app leaves out |

What that does not cover:

- **The horizon.** Mountains, buildings and height move the rise and the set
  far more than the calculation is off.
- **Far dates.** How the Earth's rotation will drift is a forecast: around
  2100 the forecasts differ by more than a minute.
- **The edge of an eclipse.** The moon is a smooth disc here, so within a
  kilometre or two of the limit a total eclipse may not be one.
- **Showers.** The rate is for a perfect sky with the radiant overhead, and a
  year can be better or worse than the usual.

## 5. Limits

- The sun's drawings are safe; the sun is not. The eclipse's screen says to
  use certified glasses, and that the exception is only while it is total.
- It does not alert when it is closed.
- How bright a satellite gets is not worked out: a pass on the list may be a
  faint one.
- Satellites over 225 minutes a turn, the high ones, are not followed.
- The app runs on V1, tried by hand, without the satellites: their download
  and how long the search takes there are to be tried. Neither how long a
  screen takes to draw nor the position from a real fix has been measured.

## 6. Tests

- `test/host/test_sky.c`: the table above, the time zones, dates from 1900 to
  2100, times before 1970 (negative) and places where the sun does not set,
  under the sanitizers.
- `test/host/test_sky_orbit.c`: the satellites' rows of the table, the CSV with
  parts missing, and the passes against a second-by-second search.
- `test/host/run_appload_ui.py` (`--sky` runs its steps alone): the app as
  built for the card, with the clock the test sets: no clock, no position, one
  typed in, the eclipse of 12 August 2026, the position from the simulated
  satellites, and what is kept. The passes run on invented orbits from the
  script's own server, which refuses the first request and counts the rest.
