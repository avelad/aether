# The shell

What the system draws around the apps: Home, the bars, the control centre, the lock
screen, the volume panel and the first-time setup. How an app uses it is in
[Design](design/README.md) and [Components](components/README.md); how it is built is
here.

## Home

Four columns upright and eight sideways, with seven rows upright (28 apps a page) and
three sideways (24). When there are more apps, Home adds pages by itself. Pages snap
sideways, never scroll down, and show dots only when there is more than one.

- Icons are 108 px upright and 104 px sideways. A name wider than its cell scrolls
  round on one line.
- Capacity comes from measuring the label and the room left. The height a full page
  leaves over is shared between its rows, and every page uses that spacing.
- The order is a list of app ids in NVS, which keeps the ids of apps that need the
  keyboard while it is away. The order of the widgets is the order on screen, so
  dragging changes one thing only, and a dropped app never opens.
- Turning the screen keeps the page of the app that was first, and cancels a drag.

`python3 test/host/run_launcher.py` checks both panels, the six languages, the four
angles, dragging, the keyboard's arrival, gates and pages. `--shots <directory>` keeps
the pictures.

## The bars

| | Upright | Sideways |
| --- | --- | --- |
| Status bar | 48 px, at the top | 48 px, at the top |
| *Back* and *Home* | A 96 px bar at the bottom | A 96 px rail at one side |

A bar at the bottom would cost height, which is what a sideways screen lacks. The
rail's side is chosen in **Settings › Display** and is relative to the screen, not to
the device. Each key is 96 × 96 px; the bar has no padding, so a key reaches the edge
of the glass. There is no list of recent apps, because opening an app replaces the one
before, and no gesture to go back.

The corners of the panel are rounded, so what sits in them is inset by 40 px
(`OS_CORNER_INSET`). The keyboard is on the top layer and covers the bar: a flow with
a field gives its own way out.

The ground comes from `os_ui_color_bg()`, `os_ui_color_bar()` and
`os_ui_color_nav()`: black on the AMOLED, nearly black on the TFT.

### Status icons

Each icon is shown only while it is true. A radio in use is shown by the app that uses
it, from the claims of `os_svc.h`: one icon per claim, at most four and then `+N`.

| Icon | Means |
| --- | --- |
| Meshtastic, violet | On and listening |
| Meshtastic, dim violet with an amber dot | On, with its radio lent to another app |
| An app's icon, teal | That app is receiving |
| An app's icon, red | That app is transmitting |
| Air traffic, teal | Remote ID or the LR2021's choice is listening |
| Air traffic, dim amber | The LR2021's choice waits for an app to give the radio back |
| Connected machines, amber | An app from the card accepts connections |
| `EXT` | V1 is using its external LoRa antenna |

### Who has the LR2021

The app on screen goes first, then the ADS-B receiver, then Meshtastic. Whoever is
displaced pauses and comes back alone, with one notification while it lasts that names
the app using the radio (`os_ctrl_chip_tick()`). Apps do not repeat it.

### The camera hole

V1's TFT has a camera through the glass: a ring of about 62 px centred at (270, 47),
taller than the status bar. `OS_CAMERA_CUTOUT_SUPPORTED` is on for V1 only, and
`os_ui_camera_cutout()` checks the panel.

- Upright, the status bar is 88 px tall (`OS_CUTOUT_SAFE_TOP`), with the clock at one
  side of the ring and the battery at the other. Apps get 540 × 984 and need not know.
- Sideways the hole falls in the middle of the rail, and *Home* moves to its lower third.
- What is drawn from the top of the glass asks `os_ui_cutout_top()`.

The simulator draws the ring with `--panel tft`.

## The control centre

It opens by swiping down, or by tapping the status bar. At the top are its controls:
round buttons in four columns upright and eight sideways, and, as options, brightness,
volume (V1) and what is playing. Below are the notifications.

**Settings › Control center** chooses the controls and their order. Screenshot is hidden
at first and needs a card. A control that cannot work now keeps its place in the order,
and hiding one never switches its radio off. The tiles read the radios again once a
second while the shade is open, because an app can take one under it.

- Meshtastic is off, on, or amber and *Paused* while its radio is lent.
- Rotate changes between upright and sideways, keeps the choice and closes the shade.
  It is hidden while the keyboard holds the screen sideways.

## The lock screen

It has two phases. Waking shows the information: clock, date, notifications and the
music that is loaded. Swiping up unlocks or, with a PIN, opens the page to type it.

- With a PIN, notifications show only the app and how many. Without one, they show a
  preview.
- The PIN page has the prompt, the dots, the keys and *Back*, with nothing else. Turning
  the screen keeps the digits typed; sleeping clears them.
- Opening from a notification works after unlocking. Typing or cancelling the PIN does
  not mark anything as read; unlocking does.
- While locked every physical key belongs to the lock: Enter or Up asks to unlock,
  digits and Backspace work on the PIN page, Escape cancels. Touch is always enough.

`--test-lock` covers it, and `--audit-touch` measures its keys before unlocking.

## The volume panel

On V2 and the AIR, BOOT raises the volume and KEY lowers it. V1 has no such keys: its
volume is in the control centre.

- A press changes two points. Holding repeats after 320 ms, every 40 ms. Both keys at
  once cancel, and a key held since the start is ignored until released.
- The panel closes 1.8 s after the last touch. It leaves the screen under it alive, so it
  is built on the top layer and not with `os_modal`.
- With the volume slider of Settings on screen, the keys move the slider and the panel
  stays away. A finger on a control owns the volume until it lifts.
- With the screen off the keys change the volume without waking it.
- A worker samples the keys, apart from LVGL's drawing. Another applies the volume and
  writes it to NVS five seconds after the last change.
- Without working audio there is neither panel nor slider.

CMake chooses the sources: V1 has no code or texts of this. `--test-volume` checks both
boards. Neither the keys nor the sound have been tried on a V2 or an AIR.

## The first-time setup

It runs before the shell: language, name, time and zone, an optional PIN, the microSD
when there is none, the compass and a final review. Only the last action writes the
preferences and `setup/done`, so an interruption starts again at the language. A write
that fails leaves the mark unset and offers *Retry*.

- Names are at most 31 bytes, never cutting a character. A time typed by hand must
  exist in the chosen zone.
- Setting the time by itself does not switch a radio on.
- The card has no detection line, so the wizard looks at the board's mount state and a
  background task retries. An exFAT card is named as such: it has to be FAT32. It never
  formats a card.
- The orientation chosen is kept with the rest.

`test/host/run_setup.py --full` walks it on both panels, in both orientations and six
languages, with restarts in the middle.

## Long lists

LVGL has no list that creates only the rows in view. `os_list_set_virtual(list,
row_height)` does: a transparent child carries the full height, and only the rows on
screen plus eight at each side exist.

- `os_list_set()` starts a new list from the top; `os_list_update()` keeps the place, and
  needs an identity for each row, because the same position can become another item.
- A row under a finger is kept until it can be removed.
- `os_list_click_blocked()` says whether a tap only stopped the list. Row callbacks ask
  it before opening or deleting.
- If the height would pass LVGL's range, the list falls back to pages.

It needs a fixed row height. `--test-os-list` checks 5,000 rows. A folder of 1,000 files
kept the screen between 152 and 215 objects wherever it was scrolled, in the simulator.

## The top layer

`lv_layer_top()` is shared by the lock screen, the banner, the shade, the keyboard and
the modals. The last one created is drawn last. Two rules follow:

- Outside `os_modal`, `os_notify` and `os_input`, nothing creates an object on it.
  `test/host/run.sh` fails on any other; the full screens that need it, such as a ringing
  alarm, are listed there with their reason.
- An object on it does not inherit the theme's font. `os_modal` sets it; an exception sets
  its own, or accents are drawn as boxes. `--smoke` and `--audit-fonts` look for it.

What must stay on top while it lasts, such as a ringing alarm, checks and moves itself to
the front, because the lock screen may appear after it.

## Automatic checks

| Command | Finds |
| --- | --- |
| `--smoke` | Every app in both orientations: content below a fold that does not scroll, the wrong font |
| `--audit-fonts` | Every app in six languages: characters that cannot be drawn, clipped text, text off the screen |
| `--audit-touch` | Controls too small to touch, with their position |

`--audit-touch` measures with `lv_obj_get_click_area()`, so an enlarged area counts. It
counts shapes and not controls, `(app, width, height)` in steps of 8 px, because a list
has as many rows as there are devices nearby. An app that passes its number fails.

A surface built only when it opens does not exist for a check unless something opens it:
add it to the sweep.
