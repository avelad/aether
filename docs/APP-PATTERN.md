# How an app is built

Every app in Aether follows the same shape. This is not style policing: each
rule below names the failure it prevents, and most of those failures show up only
on a screen, never in a build.

Read this before writing a new app or a new screen.

---

## 1. The descriptor

An app is a static `os_app_t` and one registration function. Nothing else is
public.

```c
static const os_app_t LEVEL_APP = {
    .id        = "level",          /* stable slug — NVS keys and os_app_open() use it */
    .name      = level_name,       /* function, not a string: the name is localized  */
    .icon      = AETHER_SYM_LEVEL, /* from aether_icons.h, never an LVGL symbol      */
    .color     = 0x30d158,         /* launcher tile accent, 0xRRGGBB                 */
    .on_create = on_create,        /* build the UI under `root`                      */
    .on_destroy = on_destroy,      /* release timers, buffers, overlays              */
};

void app_level_register(void) { os_app_register(&LEVEL_APP); }
```

The descriptor **must be static** — `os_app_register` stores the pointer, it
does not copy.

`.name` is a function because the display name changes with the language. A
string literal there would pin the app to whatever language was active when the
file was written.

### Gates

An app says what it cannot work without, and the OS enforces it in one place.

| Field | Unavailable while | Turned on in |
|---|---|---|
| `.needs_sd`  | no microSD is mounted | (insert a card) |
| `.needs_gps` | the GNSS receiver is switched off | control centre, or Settings › GNSS |
| `.needs_internet` | neither Ethernet nor Wi-Fi has an IP connection | Settings › Network |
| `.needs_radio` | **none** of the radios in the mask is on | control centre, or Settings › Background services |
| `.needs_keyboard` | the keyboard accessory is absent | attach the accessory |

`needs_internet` uses `svc_net_get().connected`: it means an IP link is up, not
that a public server is reachable. This also allows LAN-only networks. The
launcher dims the tile and explains how to connect; `os_core` refuses to open
it and returns Home if the connection disappears.

`needs_keyboard` is the one different hard gate: its tile is **hidden**, not
dimmed, when the accessory is absent. The accessory carries hardware such as
NFC and Sub-GHz, so showing an unusable tile to someone without it adds clutter.
The tile returns in its saved position when the accessory is attached, and an
open app is sent Home if it is removed.

`.present` is the same hidden door for hardware that comes in more than one
shape: when set it decides alone, and `needs_keyboard` is not consulted.
Espectro uses it — the keyboard's radios **or** the LR2021. It must be cheap and
free of side effects (Home calls it while drawing), and it is re-asked once a
second, including when the LoRa chip is identified after boot. Ask through
`os_app_hardware_present()`.

Use them only when the app is genuinely useless without that thing — the Compass
reads a magnetometer and works with no GPS at all, so it sets none of them.

#### There are TWO kinds, and picking the wrong one shuts a working app

`needs_*` is a **door**. `wants_*` is a **request**.

| | `.needs_*` | `.wants_*` |
|---|---|---|
| Home tile | dimmed to 40 % (`needs_keyboard` is hidden) | normal |
| Opening it | refused | opens |
| Turning the thing off while inside | sent Home | nothing happens |
| Where the person is told | a five-second toast on Home (`needs_keyboard` has no tile to tap) | inside the app, in its own words |
| Who explains it | `WHY_*` in `app_launcher.c` (`needs_keyboard` is hidden) | the app itself |

**Maps is the example.** It draws tiles from the card, pans under a finger and
plots the aircraft Remote ID hears, none of which needs a position of its own;
with `.needs_gps` it would refuse to open whenever the receiver is off. What it
cannot do without a fix is centre on you, and that is one button's problem, not
the app's.

So the test is not "does this app use the thing". It is: **with the thing off,
is there still something on this screen worth looking at?** If yes it is a
`wants_`, and the app owes the person two things in exchange for opening:

1. **Say what is missing, where they can see it.** Maps shows a small amber chip
   in the corner reading "No location". A corner, not a banner: a banner covers
   the thing they opened the app to look at, and the chip is describing a
   *setting* rather than a moment, so it must not fade away on its own.
2. **Offer to fix it at the point of use.** Maps' locate button stays visible and
   dimmed; tapping it — or the chip — opens a sheet that switches the receiver
   on. A control that silently ignores you is worse than one that is not there,
   and "there is nothing I can do about it" is only true until you give it
   something to do.

An app may switch the thing on **only** from that affordance, because a person
has just tapped a button that says so in words. Nothing else in an app may touch
a radio or a receiver.

`wants_*` costs nothing in `os_core`: the hard gate sites all key off
`needs_*`, so a soft permission is simply absent from them. That is the point.
Never set both for the same resource.

A gated app is **dimmed on Home and refuses to open**: `os_app_open()` returns
without switching, and the launcher tile is drawn at 40 % opacity. Tapping it
shows a five-second explanation naming the app and where to turn the thing on,
dismissed by a tap anywhere. Add a gate and that message appears for free — but
only if you also add the reason text to the `WHY_*` tables in
`app_launcher.c`, which is the one part that is not automatic.

#### `.needs_radio` is a mask, and any one bit will do

```c
.needs_radio = OS_RADIO_RID | OS_RADIO_WIFI,   /* either one opens the app */
```

A mask rather than a flag because the answer is genuinely plural. The Wi-Fi
scanner lists networks from the co-processor's promiscuous capture *or* from a
station scan; the BLE scanner sees advertisements whichever mode has the
Bluetooth radio powered. A single `needs_wifi` would shut the scanner off
exactly when Remote ID has the radio running.

| Bit | Radio | Chip |
|---|---|---|
| `OS_RADIO_RID`  | Remote ID sniffer | C6/C5, **sniffer mode** |
| `OS_RADIO_WIFI` | Wi-Fi station — internet | C6/C5, **hosted mode** |
| `OS_RADIO_BT`   | Bluetooth host — connections, GATT | C6/C5, **hosted mode** |
| `OS_RADIO_MESH` | Meshtastic | LoRa, its own chip (SX1262 or LR2021 on V1, LR2021 on V2 and the AIR) |

**The first three share one chip that runs one mode at a time** (ARCHITECTURE
§8.1), so Wi-Fi or Bluetooth coming on puts Remote ID out, and vice versa.
`os_radio_set()` enforces that; never write the NVS keys directly, or the rule
gets a second copy free to drift from the first.

Two things are deliberately *not* radios here. **GNSS** only receives, which is
why it has its own gate and why airplane mode leaves it running — as iOS and
Android do. **Ethernet** is a cable on the P4's own MAC (`svc_net`, base board
only), so "this needs the internet" does not mean "this needs Wi-Fi": tiles,
SNTP and OTA can all run over the wire with Remote ID listening.

Remote ID's default is ON. Read it through `os_radio_on()`, never by reading
NVS directly — NVS cannot tell "never set" from "set to 0" without checking the
return code, and getting that wrong means a factory-fresh device silently does
not listen for aircraft.

`os_core`'s gates_tick watches all four radios together and starts or stops
`svc_scan` on the change, sending you Home if the app you are in has lost every
radio it accepts. An app must never start or stop the service itself; a map has
no business switching a radio on.

### Claiming a radio chip

An app that drives a radio chip says so with `os_chip_claim(chip, app_id,
false)` while it uses it and `os_chip_release()` when it stops; the shell drops
every foreground claim when the app closes, whether the app released or not.
The claim is what the status bar shows (UI-DESIGN §4) and, for
`OS_CHIP_LORA`, what makes the LR2021 the app's: a background holder (the
ADS-B receiver) gives it back and waits until the last foreground claim goes.
Claim before starting the radio, so the background holder is already yielding,
or from the app's tick by asking the board whether the radio runs (Sub-GHz and
Espectro do this). `os_chip_set_tx()` marks a transmitter red. A claim is an
app id; the shell takes the icon and the name from the app.

If you add another **hard** gate, it belongs in the same three places as the
others: `os_app_open()`, the launcher's `gated` expression, and
`gates_tick()` in `os_core.c`. A **soft** one belongs in none of them — it is a
field on `os_app_t` that only the app itself reads.

### The registration seam

Five things in this codebase are wired the same way, and the sixth should be
too: **the OS owns the timing, the app owns the words.**

```c
/* app_traffic/traffic_rid.c */
void traffic_rid_register(void)
{
    app_maps_set_detail_handler(show_detail);
    os_core_set_aircraft_notifier(announce);   /* ← the seam */
}
```

| Setter | Who calls it | What the app supplies |
|---|---|---|
| `os_notify_set_provider` | os_core | how to resolve an app's icon, colour, name |
| `os_notify_set_header_builder` | os_core | the control centre inside the shade |
| `app_maps_set_detail_handler` | app_traffic | the way back from the map card to the aircraft detail |
| `os_core_set_aircraft_notifier` | app_traffic | "New aircraft", in six languages |
| `os_core_set_tracker_notifier` | app_ble | "A tag has followed you", and the limitation beside it |
| `os_core_add_tick` | any service | periodic work, run once a second |

**Why a seam and not a direct call.** Two reasons, and both are load-bearing:

1. **It breaks a dependency cycle.** `app_traffic` includes `app_maps.h` to
   hand an aircraft over; the map needing a way back would close the loop. The
   edge already runs one way, so the other direction registers.
2. **The event fires while the app is closed.** A new aircraft must notify
   whether or not Remote ID is on screen. os_core has the tick and no string
   table; the app has the strings and no timing. Neither half works alone.

**The convention**, so the sixth does not invent a sixth spelling:

- Named `<owner>_set_<thing>_<role>` — `role` is `handler` for something asked
  of the app, `notifier` for something told to it.
- Installed in the app's `*_register()`, never in `on_create` — an app that has
  never been opened still has to answer.
- The owner does nothing if nobody registered. Every one of these is optional,
  and the OS must run with the app absent.

### Registering

Add the app in **three** places or it will not exist:

1. `main/app_main.c` — the include and the `app_*_register()` call
2. `main/CMakeLists.txt` — the component name in `REQUIRES`
3. `sim/main_sim.c` — the same include and call, in the same order

The simulator mirrors `app_main.c` deliberately. If the two drift, the thing you
tested is not the thing that ships.

The launcher grid wraps every four icons, so the registration order *is* the
home-screen layout: four calls make a row. Order is grouped by purpose and is
deliberately not alphabetical — with six languages an alphabetical grid would
reshuffle itself whenever the language changed, and positional memory is half
the value of a grid.

### Lifecycle

`on_create(root)` builds under `root`; `on_destroy()` must release **everything**
— LVGL timers especially, and any object parented outside `root`.

Rotation arrives as `LV_EVENT_SIZE_CHANGED` on the root. Apps whose layout
differs between portrait and landscape rebuild on it:

```c
static void on_resize(lv_event_t *ev)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_root) return;
    s_was_wide = wide;
    lv_obj_clean(s_root);
    build_face(s_root);
}
```

If `build_face` creates an `lv_timer`, it must delete the previous one first —
otherwise every rotation leaves another ticker running.

`on_resume()` is optional and fires when a pushed detail view is popped and the
app's own root becomes visible again. **`os_view_pop()` does not re-run
`on_create`** — that would build a second copy of everything — so it reveals the
root exactly as it was left. An app whose root lists things the detail view can
change needs this, or it shows a stale list: add an alarm, come back, and the
new one is not there.

---

## 2. Text: six languages, always

The OS owns only the *current language*. Each app owns its strings, as JSON:

```
components/app_level/
├── app_level.c
└── i18n/
    └── T/                 ← one folder per table; T is the enum's stem
        ├── en.json        ← English is the key list AND the fallback
        ├── es.json
        └── fr.json …
```

```json
{
  "T_NAME": "Nivel",
  "T_NOSENSOR": "sin acelerómetro",
  "T_TAP_ZERO": "Toca para poner a cero"
}
```

One translation per line, **sorted by key**, and the .c holds four lines:

```c
#include "app_level_i18n_T.inc"     /* generated: the enum and the table */

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];   /* English is the backstop */
}
```

`tools/gen-i18n.py` runs from CMake on every build, so a translation cannot be
edited and forgotten. The generated `.inc` is not versioned: a checked-in
generated file fails *silently* — the old string simply stays — and a 570-line
diff for one new string hides the line that changed.

**The general texts are not in an app's table**: *Cancel*, *Save*, *Paused*,
*No microSD card*… are `os_word(OS_W_…)`, from `os_words.h`
([COMPONENTS](COMPONENTS.md) §11), and `npm run lint:ui` refuses a copy.

### What the generator refuses to build

Each of these is a build error naming the file and the key:

| | Why it is fatal |
|---|---|
| **Keys out of order** | Sorted keys are what make a translation findable and a diff small. Turning the discipline into something the machine insists on is the same argument as everything else here. |
| **A format specifier that disagrees with English** | `"%d devices"` against `"%s aparatos"` is undefined behaviour the moment somebody switches language: printf reads a pointer where an int was passed, and nothing warns because the format string is not a literal at the call site. |
| **A key English does not have** | A typo or a leftover, and it would otherwise sit there translated into nothing. |

A **missing** key is reported and not fatal: the entry is NULL and `T()` falls
back to English. Adding a string in English and translating it next week must
not break anyone's build — that is how bad translations get written in a hurry.

### Two tables in one file

Name the folder after the enum's stem: `i18n/T/` and `i18n/D/`. The accessor
stays in the .c, because a file with two tables cannot have two functions called
`T()`.

If the ids are declared somewhere else — `app_calculator`'s converter categories
are `conv_engine.h`'s, and `app_settings`' detail ids live in
`settings_internal.h` because two files draw from them — put a file called
`external-enum` in the folder saying so, and the generator emits only the table.
A line `base: NAME` in that file says the ids start at `NAME` and not at 0.

### The one place position still means something

`os_time`'s months and weekdays are positional on purpose: there the index *is*
January. They are not generated.

## 3. Fonts

> **Anything a person reads uses `aether_font_16`. Montserrat is for digits.**

`aether_font_16` (Roboto, generated by `tools/gen-fonts.sh`) carries Latin-1,
typographic punctuation, superscripts, maths and currency — every character the
six languages need.

**LVGL's built-in Montserrat faces carry no Latin-1 at all.** Not one accent.
Prose rendered in Montserrat turns `é ñ ü ç ó` into empty boxes, and — because
English has no accents — it looks perfect to whoever wrote it.

For **big readouts** there is `aether_display_48` — a compass heading, degrees
off level, a clock. It is a deliberate subset (digits, sign and separators, the
degree sign, the ellipsis, the four compass cardinals) because at 48 px a glyph
costs roughly nine times what it does at 16. Need another character? Widen
`DISPLAY_RANGE` in `tools/gen-fonts.sh` and regenerate. It falls back to
`aether_font_16`, so a surprise character comes out small rather than as a box —
and `--audit-fonts` still flags it.

`aether_display_20`, `_28` and `_48` carry **full ASCII** plus the degree sign,
the ellipsis and the maths operators, and each falls back to `aether_font_16`.

**Nothing in this OS draws with Montserrat.** Every size that can be turned off
is off — 152 KB of flash between 20, 28 and 48, much of it FontAwesome glyphs.
`aether_font_16` carries the 36 LVGL symbols (`LV_SYMBOL_OK`,
`LV_SYMBOL_TRASH`…) itself, baked from FontAwesome, so there
is no runtime fallback.

Montserrat 14 is *compiled*, and only for this: LVGL hard-wires it as
`LV_FONT_DEFAULT` and the Kconfig choice offers nothing else. The theme is
initialised with `aether_font_16`, so every object inherits ours from the first
frame and nothing is ever drawn with it. 13.4 KB of structural tax.

Adding a new `LV_SYMBOL_*` to the UI means adding its codepoint to
`SYMBOL_RANGE` in `tools/gen-fonts.sh` — it is not inherited from anywhere, so a
missing one draws as a box.

Watch for these:

| Looks numeric, is not | Why |
|---|---|
| the date under a clock | weekday and month names are localized |
| a device name | the user typed it, on a keyboard with accents |
| a "done" message | Spanish is `Se acabó el tiempo` |
| a `…` placeholder | Montserrat has no U+2026 either — use `aether_display_48` |

### The layer-top trap

**An object parented to `lv_layer_top()` does not inherit the display theme's
font.** It falls back to LVGL's default Montserrat.

Overlays, menus, popovers, pickers, the lock screen and modals all live on the
top layer, because a child of a flex root is laid out in flow instead of
floating — so this trap is on the path you must take. Without the font pinned,
"PIN (6 dígitos)" renders as "PIN (6 d□gitos)".

Pin the font explicitly whenever you parent to `lv_layer_top()`:

```c
s_picker = lv_obj_create(lv_layer_top());
lv_obj_set_style_text_font(s_picker, &aether_font_16, LV_PART_MAIN);
lv_obj_set_style_text_font(s_picker, &aether_font_16, LV_PART_ITEMS); /* matrices */
```

Widgets that name a font in their own theme style (`lv_keyboard`) escape this;
bare `lv_obj` and `lv_buttonmatrix` do not.

**The simulator enforces this.** `--smoke` and `--audit-fonts` both fail on any
string drawn on `lv_layer_top()` in LVGL's default font. That check is
language-independent on purpose: the missing-glyph check only fires in a language
that happens to use the character, so a modal can be correct in English and
broken in four other languages from one absent line. Catching the wrong FONT
finds the trap the moment it is laid.

It ignores objects with no text — an empty label cannot draw a box — and it
reads the part each widget actually draws with: `LV_PART_ITEMS` for a button
matrix, `LV_PART_MAIN` for everything else.

Also remember to tear overlays down in `on_destroy` — the top layer outlives
the app root, so an overlay left behind survives into the next app.

### The top layer has other tenants

`lv_layer_top()` is shared by the lock screen, the notification banner and
shade, the keyboard, and any app overlay. **Whoever is created last is drawn
last**, so `lv_obj_move_foreground()` only wins against what already exists.

If your overlay must stay on top for as long as it is up — a ringing alarm, say
— it has to re-assert itself, because something else can appear underneath it in
z-order terms and end up over it on screen. Let the screen time out while an
alarm is ringing and the lock screen lands straight on top of it. A cheap timer
that moves it forward when it is not already last is enough; check first so it
does not invalidate the screen every tick.

The same tenancy explains a second trap: **anything built on demand does not
exist while it is closed**, so `--audit-fonts` cannot see it. The audit opens the
control centre's shade on purpose; if you add another on-demand surface, open it
there too.

### Check it, do not hope

```bash
./sim/build/aether_sim --audit-fonts
```

Opens every app in all six languages and asks each label's font for every
character it draws, following the fallback chain exactly as the renderer does.
A missing glyph here is a box on the screen there. It must print `0 bad`.

Its one blind spot: it only sees text that is actually on screen during the
sweep. A string behind a condition the simulator cannot reach (a finished timer,
a missing sensor) is not covered — apply the rule by hand there.

### Adding a glyph

New icons go through `tools/gen-fonts.sh`, which regenerates both icon sizes and
the header. Codepoints come from the upstream Material Symbols `.codepoints`
file — **do not guess them**, several are not what you would assume. Verify the
glyph exists in the shipped TTF before relying on it; the codepoints list and
the font can drift.

---

## 4. Gestures

The shell reads a downward flick as "open the shade", from a handler on the
screen. There is no global swipe-to-go-back gesture; use the navigation bar
Back button. LVGL bubbles gestures up from the pressed object by default.

So **any full-surface drag interaction must stop that bubbling**, or dragging
can open the shade:

```c
lv_obj_set_gesture_bubble(s_stage, false);
```

Without it, panning Maps south or spinning the alarm rollers pulls the shade
down.

**Swipe-to-delete belongs to `os_swipe`, not to your app.** A swipe that
deletes on its own loses an item to one careless flick while scrolling.
`.deleted` in `os_item()` gives a row that slides aside to reveal a trash button;
deleting takes a second, deliberate tap on it, and swiping back puts it away. A
row that is not an `os_item` builds its contents into what
`os_swipe_row_create()` returns.

One trap it already handles, and which any gesture code will hit: **LVGL raises
`LV_EVENT_CLICKED` on the release that ends a swipe**, because press and release
landed on the same object. Left alone, every swipe-to-open is followed
immediately by a tap-to-close and the row snaps shut.

---

## 5. Landscape is not optional

**Every screen must work on its side.** Rotation is a system setting, not a
per-app opt-in, so a screen that only adds up in portrait is broken. The
simulator's smoke run sweeps both orientations.

The numbers are what make this bite. The shell takes **76 px** off the top —
a 28 px status bar and a 48 px nav bar — whichever way round the screen is, so
on the smaller panel portrait gives an app **540 × 1092** and landscape gives
**1168 × 464**. The height more than halves. A layout that comfortably stacks a
heading, a control, a text field and two buttons in portrait has under 470 px
for the same in landscape.

Two panels ship, and the app gets a different canvas on each — the AMOLED is
**568 × 1156** portrait, **1232 × 492** landscape. Read the numbers off the
display, never off this page:

```c
int32_t h = lv_display_get_vertical_resolution(NULL);
```

Three rules follow:

**Roots do not scroll unless you say so.** `os_core` hands out view roots with
`LV_OBJ_FLAG_SCROLLABLE` cleared. A screen taller than its root — the alarm
editor, in landscape — leaves everything below the fold unreachable, with no
error and no clipping indicator. If a screen can be taller than its root:

```c
lv_obj_set_scrollable(root, true);
lv_obj_set_scroll_dir(root, LV_DIR_VER);
```

**Absolute offsets only add up at one aspect ratio.** An icon, a time and
buttons placed at fixed distances from the edges look designed in portrait; in
landscape the icon draws on top of the digits and the buttons run off the
bottom. Use a flex column and let the layout do the
arithmetic, with a compact variant where the axis is tight:

```c
bool wide = lv_display_get_horizontal_resolution(NULL) >
            lv_display_get_vertical_resolution(NULL);
lv_obj_set_style_pad_row(root, wide ? 8 : 16, LV_PART_MAIN);
lv_obj_set_width(button, wide ? LV_PCT(52) : LV_PCT(76));
```

**A layout that must genuinely differ has to be rebuilt.** Reflowing is not
always enough — the Compass moves its dial from centred to a left-hand column,
which no amount of flex will do. Those apps rebuild on `LV_EVENT_SIZE_CHANGED`
(see §1), and must delete any timer they created before building another.

### Checking it

`--smoke` runs its entire sweep twice, portrait and landscape, and fails on any
container holding content past its bottom edge that cannot scroll to it:

```
E scroll: alarms has 4637 px below the fold and is not scrollable
```

It is not a substitute for looking: run
`./sim/run.sh`, rotate under Settings → Display, and open the screen you wrote.

## 6. Persistence

An app from the card keeps its data in its own directory on the card, through
`os_appdata.h` ([EXTERNAL-APPS §11](apps/EXTERNAL-APPS.md)): whole files,
replaced atomically, kept across updates. NVS is open to it only under its
own id. What follows is for built-in apps.

Small settings go in NVS under a namespace named after the app:

```c
nvs_handle_t h;
if (nvs_open("level", NVS_READWRITE, &h) != ESP_OK) return;
nvs_set_blob(h, "zero", buf, sizeof buf);
nvs_commit(h);
nvs_close(h);
```

Always check the `nvs_open` result and always `nvs_close`. Never assume a read
succeeded — load into defaults that are already valid.

---

## 7. Logic worth testing goes in its own component

Anything that is pure C — no LVGL, no ESP-IDF, no hardware — belongs in its own
component with a host test in `test/host/`, run by `./test/host/run.sh`.
`calc_engine`, `conv_engine`, `cal_dates`, `chrono` and `gnss_parser` all work
this way.

Expected values in those tests must be computed **independently**, from a
reference, never from the code's own output — a converter that agrees with
itself proves nothing.

---

## 8. Before you call it done

```bash
./test/host/run.sh                        # pure-C engines
cd sim && cmake --build build             # the simulator compiles the same app code
./build/aether_sim --smoke                # every app opens, scrolls, gets clicked
./build/aether_sim --audit-fonts          # no label draws a box, in any language
idf.py build                              # the firmware still links and fits
```

And then actually look at it: `./sim/run.sh`.

"It compiles" is not evidence. Neither is "it did not crash". A decoder can
return the right size and the wrong colours; a map can draw every tile it was
asked for and still leave a band of screen empty. Verify the thing the user
would notice.

## Text input and focus

A field is `os_field()` or `os_search()` ([COMPONENTS §8](COMPONENTS.md)), which
bind it, set its capitals by its kind and give it its look. What follows is what
they stand on, and what an editor that is not a field (Notes' page, Meshtastic's
composer) does itself.

Register each textarea with `os_input_bind()`, `os_input_bind_number()` or
`os_input_bind_multiline()`. Registration does not begin editing. Rebinding
replaces the input type without installing another handler. The shell supplies
an input scope for each active view; `os_modal` supplies a scope for its overlay.
Fields in covered views, disabled fields and hidden fields cannot receive text
or Tab navigation.

Views enter without focus or a virtual keyboard, except when the accessory is
present and the preference is **physical only**: the first eligible field then
receives focus. Touch or `os_input_focus()` explicitly begins editing. The
virtual keyboard appears when permitted, including a temporary fallback if
physical-only is selected but the accessory is absent. Attaching an accessory
does not select a field mid-session.

The default layout reduces the active view's height above the virtual keyboard
and scrolls the field into view. A fixed composer may instead register
`os_input_set_kb_cb()` to reserve its own overlap; the callback belongs to that
view and must be unregistered when its composer is destroyed. Closing restores
the viewport. `os_input_hide()` ends editing and clears focus and the keyboard's
binding; do not remove `LV_STATE_FOCUSED` manually. Single-line OK/Enter raises
`LV_EVENT_READY` before ending editing; multiline Enter inserts a newline.

**Capitalization follows the type of text.** After the final `os_input_bind()`,
call `os_input_set_autocap(ta, true)` for names, labels, messages and prose.
`os_input_bind_multiline()` enables it by default; use
`os_input_set_autocap(ta, false)` for multiline code or other literal content.
Rebinding resets this choice. Keep capitalization off for passwords (even when
revealed), URLs, email addresses, usernames, keys, hostnames, paths/filenames
and search queries. Password mode and numeric bindings also suppress it.

Both the virtual keyboard and the physical accessory capitalize a typed letter
at the start of text, after a line break, and after `.?!` followed by whitespace.
Quotes, brackets and Spanish `¿`/`¡` can precede it. The rule uses the cursor's
position, including when editing existing text; it is a heuristic with no
dictionary for abbreviations or proper names. Latin accents follow the same
case as their base letter. Loaded drafts, programmatic updates and pasted text
keep their original case, subject to the field's normal length/character limits.

On a capitalizing field the virtual key labels return to lowercase after the
initial letter. Tap the down arrow to keep the next letter lowercase instead;
automatic casing resumes after that letter. Tap the up arrow to keep typing
uppercase until the down arrow is tapped or editing ends. The accent picker
retains the case of the held key. Explicit uppercase from the physical keyboard
is preserved.
The physical accessory uses these rules in **both** and **physical only** modes;
**on-screen only** ignores accessory typing as usual. Attaching an accessory
does not change the field's capitalization policy.

**Arrow keys on the accessory.** With no field being edited, the arrows move a
ring (`LV_STATE_FOCUS_KEY`, drawn inside the control's edge) to the nearest
control in that direction within the same scope; Enter presses it the way a
finger does (PRESSED, RELEASED, SHORT_CLICKED, CLICKED) or starts editing a
field, Esc goes back (closing a modal first), and a touch clears the ring.
Inside a field being edited the arrows only move the cursor -- they never leave
it; Esc ends editing and leaves the ring on the field. Typing on a field the
arrows reached starts editing it; after Esc, keys type nothing until a field is
chosen again. A control is reachable if it is clickable, has an event callback
of its own (or is a bound field) and contains no reachable control: give inner
containers no callbacks and clear their `LV_OBJ_FLAG_CLICKABLE`, as for touch.
