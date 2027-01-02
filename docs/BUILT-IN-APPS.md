# Built-in apps

How an app that comes in the firmware is put together. The screens are the same as in
any app: [Design](design/README.md), [Components](components/README.md) and the
[SDK](sdk/README.md) apply to both. Prefer an app for the card unless it needs something
the app API does not have.

## The descriptor

An app is a static `os_app_t` and a function that registers it.

```c
static const os_app_t LEVEL_APP = {
    .id = "level",             /* never changes: NVS and os_app_open() use it */
    .name = level_name,        /* a function: the name is translated */
    .icon = AETHER_SYM_LEVEL,
    .color = 0x30d158,         /* its tile on Home */
    .on_create = on_create,    /* builds the screen under root */
    .on_destroy = on_destroy,  /* releases timers, buffers and tasks */
};

void app_level_register(void) { os_app_register(&LEVEL_APP); }
```

It must be static: the system keeps the pointer.

Register it in three places: the call in `main/app_main.c`, the component in the
`REQUIRES` of `main/CMakeLists.txt`, and the same call, in the same order, in
`sim/main_sim.c`. The order is Home's.

## What an app needs

`needs_*` closes the door: the tile is dimmed, says why when it is tapped, and the app
goes back to Home if the thing disappears. `wants_*` only declares it: the app opens and
says itself what is missing.

| Field | Unavailable while |
| --- | --- |
| `needs_sd` | There is no microSD, or it is exFAT and has to be FAT32 |
| `needs_gps` | The receiver is switched off |
| `needs_internet` | Neither Ethernet nor Wi-Fi has an IP address. It says nothing about a server |
| `needs_radio` | None of the radios in its mask is on |
| `needs_keyboard` | The accessory is not attached. The tile is hidden, not dimmed |
| `present` | The function says no. It decides alone, and also hides the tile |

To choose, ask whether the screen is still worth something without it. Maps draws tiles
and aircraft without a position, so it has `wants_gps`: it shows a small notice in a corner
and offers to switch GPS on from the button that needs it. That tap is the only case in
which an app switches a receiver on.

`present` is for hardware that comes in more than one shape. Home calls it while drawing,
so it must be quick and change nothing. Everyone else asks through
`os_app_hardware_present()`.

A new gate of the first kind goes in `os_app_open()`, in `gates_tick()` (`os_core.c`), and in
the launcher, with its reason among the `T_WHY_*` texts.

### Radios

`needs_radio` is a mask, and one of its radios is enough:

```c
.needs_radio = OS_RADIO_RID | OS_RADIO_WIFI,
```

| Radio | Is | Chip |
| --- | --- | --- |
| `OS_RADIO_RID` | Remote ID | Co-processor |
| `OS_RADIO_WIFI` | The Wi-Fi connection | Co-processor |
| `OS_RADIO_BT` | Bluetooth connections | Co-processor |
| `OS_RADIO_MESH` | Meshtastic | LoRa |

Which of the first three can be on together is the co-processor's rule
([Architecture §8.1](ARCHITECTURE.md)). Read them with `os_radio_on()` and change them with
`os_radio_set()`, never in NVS: NVS cannot tell "never set" from "off", and Remote ID is on
at first. An app never starts or stops `svc_scan`; `gates_tick()` does.

### Using a radio chip

An app that drives a chip claims it with `os_chip_claim(chip, app_id, false)` before
starting it and releases it with `os_chip_release()`. The claim is what the
[status bar](SHELL.md#status-icons) shows and what makes Meshtastic and the ADS-B receiver
wait. `os_chip_set_tx()` marks that it transmits. The shell drops the claims of an app that
closes.

## Speaking to an app that is closed

The system has the clock and the app has the words, so the app registers a function and
the system calls it:

| Function | The app gives |
| --- | --- |
| `app_maps_set_detail_handler` | The way back from a map card to its details |
| `os_core_set_aircraft_notifier` | "New aircraft", in six languages |
| `os_core_set_tracker_notifier` | "A tag has followed you", with its limits |
| `os_core_add_tick` | Work to do once a second |

It is registered in `app_*_register()`, not in `on_create`, because the app may never have
been opened. The system must work when nobody registered. It also avoids two components
that need each other.

## Its life

`on_create(root)` builds and `on_destroy()` releases everything: timers above all, and
whatever hangs outside `root`. `on_resume()`, optional, runs when a view on top closes;
`os_view_pop()` does not build the first screen again, so a list that a detail can change
is refreshed there.

Turning the screen sends `LV_EVENT_SIZE_CHANGED`. See
[both orientations](design/layout.md#both-orientations).

## Texts

Each app has its texts in `i18n/<TABLE>/<language>.json`, one per line and sorted by key.
`tools/gen-i18n.py` runs in every build and writes the enum and the table, which are not in
Git:

```c
#include "app_level_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
```

The build fails on keys out of order, on a key that English does not have and on a format
specifier that differs from the English one, which would read the wrong argument. A missing
translation is a warning, and English is shown.

A file can have two tables, in two folders. If the enum is declared somewhere else, a file
`external-enum` in the folder says so, and a line `base: NAME` gives the first id.

The general words are in `os_words.h` ([Words](design/words.md)).

## Fonts and icons

`tools/gen-fonts.sh` makes the text fonts, the display ones and the icons
([Typography](design/typography.md), [Icons](design/icons.md)). A new icon takes its code
from Material Symbols' `.codepoints` file. A new `LV_SYMBOL_*` goes in `SYMBOL_RANGE`, and a
character for the big figures in `DISPLAY_RANGE`: neither is inherited, and a missing one is
drawn as a box.

LVGL's Montserrat 14 is compiled because LVGL requires a default font. Nothing is drawn with
it.

## Keeping data

Settings go in NVS, under a namespace with the app's id. Check what `nvs_open()` returns,
close it always, and start from defaults that are already valid. Files on the card are
replaced with `os_save.h`: opening the old one to write, or removing it before renaming,
loses it if the power goes.

## Typing

`os_field()` and `os_search()` do everything here by themselves ([Field](components/field.md)).
An editor that is not a field, such as the page of Notes, does it by hand:

- `os_input_bind()`, `os_input_bind_number()` or `os_input_bind_multiline()` registers the
  text area. Binding does not start typing: a touch or `os_input_focus()` does.
- `os_input_set_autocap()` goes after the last bind, which resets it. It is on for names,
  messages and prose, and off for passwords, addresses, users, keys, paths and searches.
- With the keyboard on screen, the view shrinks and the field scrolls into sight. A fixed
  editor can reserve the room itself with `os_input_set_kb_cb()`, and unregisters it when it
  closes.
- `os_input_hide()` ends typing. Do not clear `LV_STATE_FOCUSED` by hand.
- On one line, Enter raises `LV_EVENT_READY`; on several, it adds a line.

Capitals follow the same rules on the screen and on the accessory: the start of the text, a
new line, and after `.`, `?` or `!` and a space. Text that was loaded or pasted keeps its
case.

With the accessory, the arrows move a ring to the nearest control and Enter presses it.
Inside a field they only move the cursor, and Escape leaves it. A control can be reached if
it is clickable, has a callback of its own and holds no other that can be reached, so inner
containers have neither.

## Tests

Logic without LVGL or hardware goes in its own component, with a test in `test/host/`. The
expected values come from a reference, never from the code. Then:

```bash
test/host/run.sh
```

```bash
./sim/run.sh --smoke
```

```bash
npm run lint:ui
```

### The rules `lint:ui` checks

| Rule | What it finds |
| --- | --- |
| `palette` | A palette colour written as a number, or a bare hexadecimal in a call |
| `figures` | Decimals, percentages and sizes put together with `printf` |
| `tabs`, `chips`, `signal` | A home-made version of the shared component |
| `pieces` | A function that only repeats `os_label()` or `os_box()` |
| `cards` | A card or a notice with corners and a colour of its own |
| `buttons` | A button or a switch made by hand |
| `fields` | A text field, a drop-down list or a slider made by hand |
| `wide` | The two resolutions compared instead of `os_wide()` |
| `copy` | A copy that does not say so |
| `touch` | A piece that scrolls and that no finger can hit |
| `shared` | A text that `os_words` already has |
| `volume` | An app that changes the volume |
| `loading` | A spinner of its own, or a wait shown as an empty list |
| `names` | A label that cuts or moves its text by hand |
| `empty` | An empty list with no hint and no reason for it |
| `confirm` | A question before deleting that is not `os_confirm()` |
| `strings` | A text no source uses |
| `words` | A translation that is not the glossary's, a curly apostrophe, three dots |

A line that is right to break a rule says why, on itself or the line above:

```c
/* ui-ok(palette): the ink of a printed ticket */
```

A file that paints a picture of its own is listed with its reason in `OWN_COLOURS`, in
`tools/ci/check-ui.mjs`.
