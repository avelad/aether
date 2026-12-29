# How a screen is laid out

APP-PATTERN says how an app is *built*. This says how big things have to be,
and why — the numbers a layout has to hit before anyone can use it with a
thumb.

It takes Material Design as the starting point, because Material is the only
mainstream system that states its touch minimums as **physical** sizes rather
than pixel counts, and physical is the only thing that survives a change of
panel. It does not take Material's components: this is a 43 mm-wide instrument
with nearly thirty apps, not a phone.

Part 1 (§1–§9) is metrics: how big a thing has to be. Part 2 (§10–§17) is
ownership: which of these things an app should not be building at all. Part 3
(§18–§32) is the specification of individual screens, of the long-list
mechanism and of the shared colours and controls. Open audit findings are reported by `--audit-touch` and
`--audit-fonts` themselves, not written down here.

---

## 1. The device, in millimetres

Two panels ship, and they are not the same size (ARCHITECTURE §2.2):

| Panel | Pixels | Diagonal | Density | Glass |
|---|---|---|---|---|
| HI8561 (TFT) | 540 × 1168 | 4.05″ | 318 ppi | 43.2 × 93.4 mm |
| RM69A10 (AMOLED) | 568 × 1232 | 4.1″ | 331 ppi | 43.6 × 94.6 mm |

Physically they are nearly the same piece of glass — about **43.5 × 94 mm**,
two thirds the width of a phone. The AMOLED just puts 5 % more pixels on it.

**Two conversions, and everything else follows from them:**

| | TFT | AMOLED | Use |
|---|---|---|---|
| pixels per dp | 1.99 | 2.07 | **2** |
| pixels per mm | 12.51 | 13.03 | **12.5** |

So **this is a 2× display, and every number in Material doubles.** 48 dp is not
48 px here, it is 96. Treating 1 px as 1 dp draws everything at half the
physical size it is meant to have.

Both conversions round the same way on both panels, so a size expressed in dp
or mm is portable and a size expressed in px is not quite. **Design in the
table above; write px into the code.** And never write 540: read the panel.

```c
int32_t w = lv_display_get_horizontal_resolution(NULL);
```

## 2. What a finger needs

A fingertip is 8–10 mm across and does not shrink because the screen did. Both
major systems put the minimum in the same place — Material 48 dp = 7.62 mm,
Apple 44 pt ≈ 7.0 mm — and on this panel that is (`os_metrics.h`):

| | px | mm | Where | Constant |
|---|---|---|---|---|
| **Absolute floor** | **88** | 7.0 | nothing tappable may be smaller | `OS_TOUCH_FLOOR` |
| **Standard** | **96** | 7.7 | list rows, buttons, bar controls | `OS_ROW_MIN` |
| **Comfortable** | **112** | 9.0 | primary actions, anything used while walking | `OS_TOUCH_COMFY` |
| **Gap between targets** | **16** | 1.3 | two controls closer than this merge under a thumb | `OS_TOUCH_GAP` |

`os_metrics.h` depends on nothing, so a leaf widget such as a swipe row can use
the numbers without depending on the shell.

### The visual size and the touch size are different numbers

This is the rule that makes the rest affordable, and it is Material's own: a
24 dp checkbox carries a 48 dp touch target. Density on screen and density
under a finger are separate decisions, and only the second one is a hard
minimum.

LVGL does this directly:

```c
lv_obj_set_ext_click_area(icon, 24);   /* grows the hit area, not the drawing */
```

`os_touch_reach(obj, w, h)` is the general form: pass the size you just set and
it grows the hit area to the floor. Reach for padding first — a target that is
big because the row around it is big is also *visibly* big, which is better —
and check the gap, because `ext_click_area` grows all four sides: two buttons
8 px apart cannot both reach, and the one drawn last swallows the other's taps.

**Chips** are drawn at 64 px (`OS_CHIP_H`, Android's 32 dp and iOS's 32 pt) and
reach the floor with an invisible 12 px margin (`OS_CHIP_EXT`); `OS_CHIP_GAP` is
exactly twice the reach, so two chips' hit areas **meet without overlapping**.
Growing the drawing to 96 px instead gives filters the size of landing-page
buttons and month arrows bigger than the dates they scroll. Maps' overlay
controls are the same case: they sit *on* the map, so they draw at 44 px and
reach 88.

### The exemption, so the rule keeps its authority

> A control that is the **only** way to do something must meet the floor. A
> control that duplicates a gesture, or an action reachable elsewhere, may sit
> below it.

Without this clause small duplicate controls become violations nobody will fix,
and a rule that is broken everywhere stops being read. With it, the status bar
stays legal — tapping it opens the shade, and so does swiping down — while a
30 px delete button that exists nowhere else does not.

**Declared, not described.** The exemption is `os_touch_exempt(obj)`, called
where the control is built: a claim about *why* this one is allowed to be small,
in a form a checker can read.

### And one case the floor cannot reach: arithmetic

> Seven columns of 88 px is **616 px on a 540 px panel**.

A month grid has seven columns because a week has seven days, and the panel is
the width it is. The calendar's day cell is 88 px tall and a seventh of the
panel wide — it meets the floor on the axis that is free and misses on the axis
that is spoken for. It is the *only* place in the OS where the geometry, not the
design, is the constraint.

## 3. Judging size on a monitor

**On a desktop a too-small control looks correct.** The simulator draws 540 px
on a monitor where they span 140 mm, not the 43 mm they span in the hand, so
judging a touch target from a screenshot is judging it at three times its real
size. The number is the only honest check (§9); the launcher tile's 7.7 × 8.8 mm
is the reference for what a comfortable target looks like on the glass.

## 4. The canvas

The shell owns two bars and hands the rest to the app.

**Portrait** — a 48 px status bar at the top, a 96 px navigation bar at the
bottom:

| | Status | Nav | App gets |
|---|---|---|---|
| TFT | 48 | 96 | **540 × 1024** |
| AMOLED | 48 | 96 | **568 × 1088** |

**Landscape** — the status bar stays across the top, the navigation becomes a
96 px **rail** down one side (Material calls this a navigation rail, and it is
its documented answer to a wide viewport):

| | Status | Rail | App gets |
|---|---|---|---|
| TFT | 48 | 96 | **1072 × 492** |
| AMOLED | 48 | 96 | **1136 × 520** |

Height is the scarce axis when the screen is on its side, and a rail spends
width, the axis with room. A bottom bar in both orientations would leave
screens such as Camera, Gallery and the Stopwatch with content below an
unscrollable fold in landscape.

### What goes where

- **Status bar — the clock, the unread dot, the battery, and the title.**
  Always. It is the same bar in both orientations and the clock never appears
  anywhere else. It is read, not operated, so the 48 px is a type decision, not
  a touch one; tapping it to open the shade is exempt under §2. The panel's
  corners are rounded, so corner content is inset 40 px (`OS_CORNER_INSET`,
  LILYGO's figure for this panel).
- **Navigation bar / rail — back and home, 96 × 96 each.** Nothing else. There
  is no recents: `os_app_open()` replaces, there is no multitasking to switch
  between. The bar hides on Home.
- **Portrait puts them side by side; landscape centres home.** Back is at the
  left end of the bar and home beside it; in the rail, back stays at the top and
  **home sits in the middle** — two keys stacked at one end of 528 px look like
  chrome that has fallen over. Back belongs where the eye returns from the
  title, home where the thumb rests.
- **Both keys come from Aether's own icon set**, not LVGL's FontAwesome:
  FontAwesome draws arrows on the em and its house on the baseline, which puts
  the two 11 px out of line. Material Symbols draws every glyph on one grid,
  which is why the launcher's tiles line up.
- **The bar carries no padding and no gap.** A theme inset would make each key a
  target that stops before the glass does.

**Navigation uses the Back and Home controls.** There is no global
swipe-to-go-back gesture; a downward flick from the top opens the shade.

### The ground is the panel's black

The screen, the view roots and both bars take their colour from
`os_ui_color_bg()` / `os_ui_color_bar()` / `os_ui_color_nav()` (`os_ui.h`):
**true black on the AMOLED**, where a black pixel is a pixel switched off, and a
near-black on the TFT, whose backlight shines behind every pixel anyway. An app
with a transparent root inherits it; an app that paints its own surfaces should
step them down on the AMOLED so they do not float (Meshtastic does, §4.3 of its
doc). Apps that set their own hex colours are moving to these one at a time.
Whether near-black cards smear when scrolled over true black on this panel has
not been checked on the device.

### Which side the rail is on

Configurable in **Settings › Display › Rail side**, default **right**.

The side is relative to **the screen**, not to the device: "right" is the right
of what you are looking at, so turning 90° versus 270° puts it on opposite
physical edges. That is what every other system does and it is the predictable
answer; anchoring it to a physical edge means knowing which way you turned.

### What the status bar's icons say

Each icon is shown only while it is true. A radio icon means the radio is
switched on (Wi-Fi, Bluetooth), GNSS means the receiver is powered now. **Air
traffic is one icon**, the same airports glyph as its control-centre tile,
whether Remote ID, the LR2021's choice or both are listening; it is not
repeated as the LR2021's owner. **A chip in use is shown by who uses it**, read from the owner registry
(`os_chip_*` in `os_svc.h`): one icon per claim, the owning app's own glyph,
oldest first, at most four and then `+N`.

| Icon | Means |
|---|---|
| Meshtastic, violet | switched on and listening |
| Meshtastic, dim violet with an amber dot | switched on, its LR2021 lent to another job: deaf and silent |
| An app's glyph, teal | that app holds a chip and receives |
| An app's glyph, red | that app is transmitting (the Walkie on air) |
| Air traffic, teal | Remote ID or the LR2021's choice (ADS-B, FLARM and ADS-L, FANET) is listening |
| Connected machines, amber | an app from the card accepts connections |
| Air traffic, dim amber | only the LR2021's choice is on, waiting for an app to give the radio back |

The CC1101, the nRF24 and the NFC reader appear the same way, as Sub-GHz,
Espectro or NFC, while their app has the chip. V1's `EXT` stays after them.

### The shade

Swiping down opens it, and the status bar is the tap target in both
orientations, because that is where the clock is.

The control centre at its top is **controls only**: round icon buttons with
captions, optional brightness and V1 volume sliders, and an optional Now Playing
bar when media is loaded. The wrapping grid uses four portrait columns or
eight landscape columns, with a fifth/ninth column when all nine controls are
present. There are no activity cards; an app's work is stopped in the app.

**Settings › Control center** selects visible controls and their order.
**Preview** opens the actual shade over the editor. Each row uses its control's
own icon and a neutral six-dot handle with a full-size touch target. The handle supports direct
dragging and tap-to-reveal Up/Down actions beneath its row. Dragging owns the
touch and edge-scrolls the editor; a tap without deliberate movement only
reveals the actions. Changes are committed immediately to NVS, with an error
message if saving fails.

The default visible order is Sound, Airplane, Traffic, Wi-Fi, Bluetooth,
Meshtastic, GPS and Rotate. Every control except Screenshot is selected.
**Screenshot is hidden by default** and requires microSD availability even when
selected. Temporarily unavailable controls keep their saved position. Hiding a control changes only
its shortcut, never its radio or service. Brightness, volume and media are
independent optional blocks; V2/AIR use the physical volume keys and lateral
panel and expose no shade-volume setting. Reset layout restores the shipped
order, visibility and blocks. Portrait and landscape share one order.

- **Meshtastic's tile has three states**: off, on (violet, "Meshtastic"), and
  on with the LR2021 lent (amber, "Paused"). A tap switches it off in either
  of the last two.
- **ADS-B has a tile only where an LR2021 can hear 1090 MHz.** On is teal;
  waiting for an app to give the radio back is amber, "Paused". It is session
  only, like the app's own button and its row in Settings.
- The tiles re-read the radios once a second while the shade is open, because
  an app can take the LR2021 under it.
- **Rotate** switches between portrait and landscape and saves the selected
  orientation, closing the control centre automatically. The tile is hidden
  while the keyboard is attached and **Landscape with the keyboard** is enabled.

**The app on screen comes first** on the LR2021, then the ADS-B receiver, then
Meshtastic. Whatever is displaced pauses and resumes on its own, and the user
is told: one notification ("Meshtastic paused", "ADS-B paused", or both)
naming the app that has the radio, posted when the pause starts and taken back
when it ends (`os_ctrl_chip_tick()`). Apps do not repeat Meshtastic's paused
state in their content.

### The camera hole (V1 TFT)

The V1's HI8561 TFT has a front camera punched through the glass, centred on
the top short edge. Measured from a photo against the panel's 540 px width
: a ring of about **62 px**, centre **(270, 47)**, lower edge near
**y = 78** — taller than the 48 px status bar. V2 and AIR have not been looked
at, so `OS_CAMERA_CUTOUT_SUPPORTED` (`os_ui.h`) is on for the V1 build only and
`os_ui_camera_cutout()` adds the runtime check for the TFT panel. **The AMOLED
is untouched**, and so is every other board.

- **Portrait: the status bar becomes two ears, 88 px tall**
  (`OS_CUTOUT_SAFE_TOP`, the ring's lower edge plus 10). Clock over date on
  the left, battery over the listening icons on the right, each ear stopping
  16 px short of the ring; nothing is centred. Apps get **540 × 984** and do
  not need to know the hole exists.
- **Landscape: only home moves.** Settings offers one landscape (90°), with the
  rail on the right, and the hole falls in the middle of the rail; back stays
  at the top, home takes the lower third, the middle stays empty.
- **Views drawn from the top of the glass** ask `os_ui_cutout_top()`: the
  first-boot wizard starts below it, the lock screen's clock starts 16 px below
  it, the notification banner drops to it, and the shade's grip grows past it
  with its arrow at the lower end.
- The simulator draws the ring on `--panel tft`, so screenshots show what the
  glass hides.

### The keyboard covers the bar

`os_input`'s keyboard is parented to `lv_layer_top()` and aligned to the bottom,
so while it is up it sits over the navigation bar. **The bar is not a
guaranteed way out while typing**, and there is no global back gesture. Any
flow that traps the user behind a keyboard has to provide its own escape.

The shared keyboard keeps its keycaps **32 px from both lateral edges and the
bottom** (about 2.5 mm), while its background spans the display. Column gaps are
4 px and row gaps 8 px: narrow column gaps recover the width spent on the inset,
including the eleven-column German layout. The six-row emoji page uses 4 px row
gaps and top padding so its 28 px glyphs fit in landscape. This perimeter applies
to every keyboard mode. LVGL also extends the outer keys' hit areas into part of
that padding; the inset is for the visible keycaps, not a requirement to discard
near-edge touches.

## 5. Home — **built**

Home uses a compact springboard: **four columns in portrait and eight in
landscape**, with seven rows upright (28 apps a page) and three sideways (24) on
both shipping panels. Upright, an eighth row would fit only by touching the
bottom edge, so the limit is seven. When there are more apps than a page holds,
Home adds horizontal pages by itself, including when one is installed from the
store. There is no duplicated large clock: time and a
single 20 px date caption stay in the status bar across all apps, honouring the
date format settings and refreshing each second across midnight. No
"Applications" heading or side panel.

Icons are **108 px upright and 104 px sideways**, the 40 px icon face scaled to
1.125×. Labels use the 20 px Latin-1 face and show complete names. A label is
**one line in both orientations**: a name wider than its cell scrolls round
(`os_label_scroll`, the Now Playing marquee) instead of wrapping, so
"Temporizador" and "Actualizaciones" read whole.

The root keeps the shell's safe corners. Page margins are 24 px upright and
16 px sideways; column gaps 16/12 px, row gaps at least 8 px. The
height a full page leaves over is shared between its rows and both ends, and
every page uses that spacing: a page with one app shows it at the top left.
Width is shared across the
columns and capacity comes from the measured label and available content sizes.
Pages snap horizontally and show dots only when there is more than one;
indicators are included in the height calculation. Pages have no hidden
vertical scroll.

**Flex wrapping is intentional:** child order is the canonical visual order used
by drag-and-drop. The saved order is app IDs in NVS, including
keyboard-dependent IDs while the accessory is absent. Reordering recomputes row
heights after the release event; it must never launch the dropped app.

Live rotation rebuilds the composition after layout, keeps the current page's
anchor by app ID, cancels an active drag and consumes its remaining held touch.
Resource refreshes preserve the anchor too. Background and order reset are
separate settings; reset starts from the shipped order.

Coverage: `python3 test/host/run_launcher.py` exercises both panels, all six
languages and four angles, bounds and complete labels, real pointer opening,
reordering, keyboard appearance/orientation, gates, reset, overflow paging and
rotation during a drag. It isolates NVS and SD; use `--shots <directory>` to keep
real LVGL captures. These checks prove layout and logic, not physical touch
comfort or device performance.

## 6. Spacing

Five values. Nothing else.

| Token | px | dp | Use |
|---|---|---|---|
| xs | **8** | 4 | inside a control; icon to its label |
| s | **16** | 8 | between related rows; the minimum gap between targets |
| m | **24** | 12 | between controls in a form |
| l | **32** | 16 | screen margin — the left and right edge of everything |
| xl | **48** | 24 | between sections |

The point is the shortness of the list: one-off paddings are what make two
screens' rhythms differ.

**32 px is the screen margin.** Content starts 32 px from the edge, on both
panels. Closer than that is the last millimetre before the bezel, where the
digitiser is least reliable and the thumb is already off the glass.

## 7. Type

| Role | Face | px | ≈sp | em, mm | Use |
|---|---|---|---|---|---|
| caption | `aether_font_20` | 20 | 10 | 1.6 | metadata, secondary values, page labels |
| body | `aether_font_26` | **26** | 13 | 2.1 | anything a person reads as prose |
| title | `aether_font_32` | 32 | 16 | 2.6 | screen and section headings |
| display | `aether_display_48` / `_64` | 48 / 64 | | | clocks, headings, a compass bearing |

`aether_font_16` is **8 sp** — half of Android's smallest body style and below
its smallest label. It reads on a monitor and is fatiguing in the hand, so it is
the theme's fallback, not a size to choose.

All four text faces are generated by one function in
[tools/gen-fonts.sh](../tools/gen-fonts.sh) from the same range: every size
carries Latin-1 *and* the LVGL symbols, so *Rotación*, *Sí* and a chevron draw
at any of them. A size that cannot draw a chevron is a size nobody can use. The
display faces are deliberate subsets (APP-PATTERN §3).

Measured from the target objects:

| Face | Flash | Role |
|---|---|---|
| `aether_font_16` | 17.4 KB | theme fallback |
| `aether_font_20` | 25.2 KB | caption |
| `aether_font_26` | **39.1 KB** | body |
| `aether_font_32` | 55.7 KB | title |

**A bigger row needs bigger type.** A 96 px row holding a 28 px icon and 16 px
text is not a bigger row, it is the same row with air around it, and reads as a
mistake. Rows carry `body` with `caption` on the line underneath, and icons and
avatars grow with them (Settings' icon tiles and Contacts' avatars are 56 px).
Where a screen has many controls with no helper between them, set `caption` on
the card as the baseline and pin `body` on the labels over it (Settings'
dropdowns).

**A label-bearing action is a pill, not a circle.** At `body`-26 "Reiniciar" is
99 px, and German's *Zurücksetzen* is longer still; a circle only holds a word
that happens to be short in the language you are testing in. The Stopwatch's
and the Timer's actions are pills — width from the label, height §2's
*comfortable* 112.

## 8. Landscape

Everything APP-PATTERN §5 says applies, with these numbers: every screen must
work on its side, roots do not scroll unless asked, absolute offsets only add up
at one aspect ratio, and a layout that must genuinely differ has to be rebuilt
on `LV_EVENT_SIZE_CHANGED`.

There are **four** canvases — two orientations on each of two panels — and the
smallest of them is the TFT in landscape at 1072 × 492. Fit that one and the
rest follow.

## 9. Checking it

A rule with no tool rots. Everything here that matters is enforced by something
that fails: `gen-i18n.py` refuses to build unsorted keys, `--audit-fonts` counts
boxes, `--smoke` finds content below an unscrollable fold, and touch targets
have `--audit-touch`.

**`--audit-touch`** walks every app in both orientations and asks
`lv_obj_get_click_area()` — the expanded rectangle, so a 46 px circle with
`ext_click_area 24` is legal at 94 — of every object that is clickable, visible,
has a handler, and is not `os_touch_exempt`. It also runs inside `--smoke`, and
it prints each finding's corner coordinates so a reader can put a finger on it.

**The gate is a ratchet on shapes, not on controls.** Counting *instances*
does not work: a list has one row per Bluetooth device in the room, which is not
a property of the code. The unit is the set of distinct `(app, width, height)`
pairs quantised to 8 px — a list of forty short rows is one defect, because the
row builder is one place — recorded per app, and any app that grows past its
number fails. What it does not catch: a control shrinking inside an app whose
shape count is unchanged.

**The lock screen is walked first.** `harness_unlock()` dismisses the lock screen
so the rest of the sweep can reach the apps, so `--audit-touch` walks
`lv_layer_top()` **before unlocking**, in portrait, and `--shot lock`
photographs both orientations. The rotate-while-locked, rotate-back, unlock
sequence is in `--story`, which checks the calendar comes up whole afterwards.

**Negative controls.** `DAY_ROW` 88 → 40 fails with `calendar has 8, baseline 7`;
`PIN_KEY` 112 → 52 makes the lock walk name every key and fails the run.
Restoring either passes.

> **A check that measures an unsettled screen invents findings.** After a
> rotation the calendar needs roughly 600 ticks to repopulate its month
> scroller, and a list rebuilt on a timer can be caught mid-layout as 4 × 4
> "controls". Each check waits for a settled screen, and the wait is the same
> wherever the check runs from.

**`--audit-fonts` checks two more things.**

- **Clipping, in every language.** `--smoke` reports labels wider than their box
  only in the device's current language — one of six, and never the longest;
  German's compounds are what overflow. `--audit-fonts` opens every app in every
  language, so it checks all six.
- **Ink outside the display.** Comparing a label to its parent is weak: most
  parents are `LV_SIZE_CONTENT`, so a growing label takes its parent with it, off
  the edge, and the comparison stays happy. The check asks whether the ink is
  inside the display, excusing only a label whose ancestor has **real horizontal
  content to scroll to** — not any scrollable ancestor (LVGL's default
  `scroll_dir` is `LV_DIR_ALL`, so almost every container qualifies) and not
  anything with `GESTURE_BUBBLE` cleared (most of the OS). A label parked at
  x = -400 is reported.

And the standing rule from APP-PATTERN §8 applies double here: **looking at a
screenshot is not checking a touch target.** On the desk it is three times its
real size. The only honest check is the number.

---

# Part 2 — What the shell should own

Everything above is a number an app has to hit. This part is the other half of
the same problem: **which of these things should an app be building at all?**

## 10. The bar for extracting a component

`os_list` exists because LVGL has no virtual list and every app with a few
hundred rows would otherwise build its own paging. `os_swipe` exists because a
swipe-to-delete built per app makes the gesture *be* the deletion — one careless
flick and the item is gone (APP-PATTERN §4).

So the bar is not "these look similar". It is:

> **Two or more apps get the same thing wrong independently, and the
> duplication is what makes it possible.**

Applied honestly, that bar says yes to some candidates and no to others. The
no's matter as much: a component nobody needs is a second thing to keep in step
with the first.

## 11. One modal, not five

A modal hand-built on `lv_layer_top()` picks its own scrim, card width, radius,
card colour and font, and five of them pick five of each — none of those
differences a decision. Two failures follow from building it by hand:

- **A modal with no scrim is not modal.** The screen behind it stays live and
  touchable.
- **The scrim is also the dismiss target.** Without one there is no way out
  except the button.

## 12. The font on the top layer

An object built on `lv_layer_top()` does not inherit the theme's font
(APP-PATTERN §3), and a modal reached only behind a PIN and a tap is a screen no
automated sweep can see. In Spanish, a PIN box without the font pinned draws
`PIN (6 d□gitos)` one row below the same string drawn correctly on the app root.

A rule that requires every caller to remember the font, the scrim and the
teardown gives the same failure repeated chances. `os_modal` makes those
properties structural: the modal root carries the generated Latin-1 font and the
standard scrim. The lock overlay is a deliberate full-screen exception rather
than a modal card, and pins its own font.

## 13. The shared components

Which component answers which need, with examples, is [COMPONENTS](COMPONENTS.md).
This section is the reasoning behind three of them; signal and figures are in
§29, colours in §30, choices in §31 and tabs in §32.

### `os_modal`

It owns the scrim, the card, the font, the dismissal and the teardown, and
nothing else:

```c
/* A card over a scrim on the top layer. Returns the card to fill; the scrim,
 * the font, tap-outside-to-close and the teardown belong to os_modal. */
lv_obj_t *os_modal_open(os_modal_pos_t pos);   /* CENTRE or SHEET (bottom) */
void      os_modal_close(void);
bool      os_modal_is_open(void);
```

| | |
|---|---|
| Width | 92 % up to a **640 px ceiling** — about 51 mm and roughly 70 characters; a percentage that is fine in portrait is 900 px of line length sideways |
| Radius, colour, scrim | 16, `1c2128`, black 60 % |
| Font | set once, on the root every card descends from |
| Scrim | always, and it is the dismiss target |
| Teardown | one owner, one close; the top layer outlives the app root |
| Z-order against the lock screen and the shade | one place that knows |

**`SHEET` is the bottom-panel case** — BLE's filter and sort sheets, the power
menu — one enum value rather than a second component. **`os_modal_open()`
returns the card instead of taking a description of one**, so an overflow menu
can be re-anchored to the control that opened it (the Calculator's keeps its
top-right anchor and its 210 px) without a third enum value.

### `os_empty`

```c
lv_obj_t *os_empty(lv_obj_t *parent, const char *title, const char *hint);
```

The reason for the component is the second line. Most empty states say "No
notes yet" and stop; the ones that matter explain *why* the list is empty —
"Battery-powered sensors advertise every few seconds. Give it time." `hint` is a
**parameter rather than an option**: passing NULL is allowed and correct for
Notes, but it is a decision somebody made.

**Wi-Fi earns the second line most.** An empty network list has two causes that
look identical — the receiver is listening and the air is quiet, or there is no
receiver — and it asks `svc_scan_source()` which, so a board with no
co-processor does not say "give it a moment".

An empty state lives
**inside the list**, not beside it: `os_list_create()` takes `flex_grow 1`, so a
sibling added after the list is pushed off the bottom of the screen, and one
built in `on_create` does not follow navigation into an empty folder. Labels
that only look like empty states stay as they are: an unused channel slot, a
device that aged out while you were reading about it (*gone*, not *not yet*), a
missing card (an error).

### No `os_actionbar`

Gallery's viewer, Notes' toolbar and the Recorder's transport look like the same
thing and are three different ones:

| | Gallery viewer | Notes toolbar | Recorder transport |
|---|---|---|---|
| where | bottom, above the nav bar | **above the editor** | **top of the screen** |
| what | 3 round icon buttons | 5 text buttons | **1** round button |
| when | always | only while text is selected | always |

Only Gallery's is a bottom strip of buttons. Notes' is a **contextual selection
toolbar** above a text editor — where both major systems put it — and the
Recorder's is a **single primary button**, not a bar at all. One instance is not
a pattern (§14); a shared component wide enough for all three would be a worse
version of each.

## 14. What not to build

- **A configurable dialog.** No `os_dialog(title, body, n_buttons, ...)`.
  `os_modal` hands back a card and gets out of the way; the moment it starts
  taking a button list it starts needing an escape hatch, and the escape hatch
  is what everyone will use.
- **A second tap as the question.** A button that turns into "Tap again" looks
  done after the first. What cannot be brought back is asked with `os_confirm`,
  which names it; a swiped row's red button (`os_swipe`) asks nothing, because
  the swipe was the first step. `os_confirm` takes one question and one verb,
  and never a list of buttons.
- **Anything covering the Calculator's converter picker or the ringing alarm.**
  Both are full screens that happen to live on the top layer, not cards over a
  scrim. Forcing them through `os_modal` would mean widening it until it fits
  everything, which is how a shared component becomes a worse version of five
  bespoke ones.
- **The keyboard and its accent popover.** `os_input` owns them.

## 15. The rule that makes it stick

A component only helps the code written after it. What keeps the next author
from opening a blank overlay is that this is **greppable**:

> Outside `os_modal`, `os_notify` and `os_input`, nothing may call
> `lv_obj_create(lv_layer_top())`.

`test/host/run.sh` fails on any other call site. Seven files are exempt, each
with its reason in the script: full screens that are not cards over a scrim (the
ringing alarm, the converter picker, the lock overlay, the power-off curtain,
the update curtain), the launcher's drag ghost (a proxy that follows a finger and
carries no text) and the volume HUD (§25, which must leave the screen live).
Adding to that list needs a line saying why. Between this gate and
`--audit-touch` (§9), the two failures this document is about are covered:
things too small to hit, and things drawn in the wrong font because they were
built somewhere unusual.

## 16. Rows, keys and grids

**List rows have a minimum height of 96 px**, not a fixed one, so a two-line row
gets its second line. `os_item` is that row in every list: an icon in 56 px, the
name and its line, and the readings at the right, with 12 px left clear there for
the list's scroll bar. Rows are parted by a line and not boxed: a 12 px
gap costs one row in nine, and boxes that all look alike part nothing. `os_swipe`, under it, gives a row its delete button, which takes the height
of the row it hangs off.

**Tab bars and chip rows** are `os_tabs` (§32) and `os_chips` (§31).

**The lock screen's PIN keys are 112 px**, §2's *comfortable*, because a PIN is
typed one-handed in a hurry and a wrong digit costs the whole entry; three
112 px keys with two 16 px gaps is a 368 px grid. The spacer beside the zero is
an invisible object, not `LV_OBJ_FLAG_HIDDEN`, which would take it **out of the
flex layout** and collapse the last row to `[0][del]` with the zero under the 1;
and it carries no label, because a visible empty label draws LVGL's placeholder
`Text`.

**Settings** reads at `body`-26 with 20 px values, 56 px icons and a 32 px device
name (§19).

## 17. Open questions

- **Sliders.** The minimum applies to the whole track, not the knob, and a slim
  track with a small knob is the clearest case of a number that is right on a
  monitor and wrong in the hand. Whether that wants a component or just a style
  is not answered here.
- **The shade** against §2 and §7. Lock layout, notification privacy and input
  have dedicated `--test-lock` coverage; other shade ergonomics are open.
- **Invisible objects the audit reports** — clickable areas on Maps and Settings
  that draw nothing. They want identifying before they want resizing.

---

# Part 3 — Screen specifications

## 18. The keyboard accessory and the lock screen

The [LILYGO T-Display P4 Keyboard](https://lilygo.cc/products/t-display-p4-keyboard)
is an optional accessory, not part of the guaranteed input surface. Every app
and the lock must remain usable through touch without it, in portrait and
landscape. NFC is the hardware-dependent exception: on V1 and V2 its reader rides
the accessory, so `app_nfc` declares `needs_keyboard` and the shell hides/gates
it using the stable `board_keyboard_present()` capability (the AIR's reader is
onboard). Preserve that gating.
Attaching the accessory can hold landscape if the user's keyboard-rotation
setting is enabled; it must not force an assumption in the layout itself.

The lock has two phases. Waking always shows the information screen: clock,
date, notification summaries/previews and the shared music card when a track
is loaded. The clock and media geometry do not depend on whether a PIN is
configured. Portrait keeps the clock at the top; landscape uses the full-width
media stack. Without media, landscape retains its separate preview column.

An upward swipe unlocks directly without a PIN, or opens a dedicated PIN page
when one is configured. That page contains only the prompt, dots, a 112px
keypad and a 96px Back target. It has no clock, notifications or media controls.
The landscape layout is a centered 400 x 529px block: a 25px inline header,
8px gap and the 368 x 496px keypad. Portrait reserves two lines for localized
error feedback so mistakes never move the keys. Back cancels the attempt and
returns to the information screen. Rotation preserves the current phase and
partial PIN; sleep clears the digits/error and returns to the information
screen. Wake resets that phase before lighting the panel.

A configured PIN limits notifications to app names/counts, using 20px
captions and non-actionable cards. Without a PIN, previews use 26px body text,
a minimum 96px card and at most two wrapped lines. With music loaded, previews
scroll in the space left above the player. Notifications reconcile in the
information screen even while the PIN page is visible; arrivals do not change
the phase or reset the attempt. Stable notification identities determine what
a preview opens after unlocking. Locking closes banners/shade and blocks
notification activation until unlock. Stored notifications can
sound/vibrate as configured.

All physical keys are claimed while locked. Enter or Up requests unlocking,
as the accessory equivalent of the swipe. Digits and Backspace only operate
in the PIN phase; Escape cancels it. Touch remains sufficient with no accessory.
Entering/cancelling a PIN or sleeping does not acknowledge notifications;
only a completed unlock does.

## 19. Settings home

Settings stacks five full-width sections in both orientations: Connections,
Display & sound, Security & preferences, Location & maps, and System.
Portrait uses one column of options; landscape uses two columns inside each
section, ordered left to right by row. One vertical scroll reaches all 20
options. Rotation resizes the rows without replacing live controls.

Rows retain 96px touch targets, 56px coloured icon tiles, 26px titles and 20px
live summaries beneath the titles. Section headings use 20px text;
the chosen device name uses 32px text. Margins are 16px and
columns are separated by 24px. The airplane row is a switch; all other rows
open their detail screens. All copy uses the six
application language tables.

### Settings details

All Settings details, including the nested network and database pages, use
32 px horizontal margins,
24 px top spacing, 32 px titles, 26 px prose and actions, and 20 px section
labels and secondary values. Content groups stack with 48 px separation in
portrait and use two columns with a 24 px gap in landscape. A single group
has a 640 px maximum width in landscape. Long labels and fields reflow above
their controls when a shared row would be cramped. Rotation changes geometry
without clearing drafts. PIN fields and
standard actions have 96 px targets; primary actions have 112 px targets.
The six named background choices use a three-column grid of 112 px rows.

Success feedback is local to the detail view, floats outside its layout and
expires after three seconds. Repeating an action restarts that lifetime.
Action labels stay stable, and validation or save errors remain by the form
or action. View destruction removes feedback timers and owned modals. Database status
shows what is installed; update success is a transient local message. Database
and cache deletion asks first, with `os_confirm`.
Unavailable database actions are disabled before a tap.

Brightness, volume, haptic strength and keyboard backlight show numeric
percentages. Notification switches read positively: checked means allowed.
Language selection remains a draft until Apply and restart. About keeps a
stable Save action for the device name, with local save feedback. Maps uses
an explicit Save action for the provider URL and key, validates tile URL
placeholders and shows live download counters. Saving either form reports
persistence failures without applying the proposed live value. Date and time
shows a live preview using the selected formats. The keyboard input preference
remains available without the accessory; its lighting controls follow presence.
The control-centre editor separates visible controls from optional blocks,
with a persistent page frame while its list changes.

GNSS diagnostics use `os_modal`: a scrollable list of four restart choices
and separate Cancel/Restart actions that remain visible in both orientations.
Factory mode requires a second confirmation. PIN removal uses the same modal
owner with a numeric password field and explicit Cancel/Remove actions.
The lock summary follows successful changes; the receiver summary follows
the GNSS service without acquiring a receiver hold.

## 20. Contacts

Contacts uses one explicit type scale in both orientations: 32px screen/contact
headings, 26px names, values, input and actions, and 20px field labels,
organisation/job metadata and result counters. Detail labels and values form
compact pairs with a 4px internal gap; screens use 16px margins and spacing.

Portrait stacks the toolbar and 96px search field. Landscape places them in
one row, reflowing on rotation without losing the query. Import has a text
label; Add, Import, Clear and detail actions have 96px targets. Clear appears
beside the search only while a query is present. The compact caption reports
matched/total contacts. Empty books and searches without matches use os_empty
inside the list, with the result counter hidden to avoid duplicate messages.

Search matches display names, organisations, every phone and every email.
Latin-1 case and accents are folded; phone spaces and separators are ignored.
Other UTF-8 scripts remain searchable. Filtered rows retain original book
indexes for opening/deleting, and editing/importing rebuilds the same filter.
Names and secondary values occupy one bounded line each with ellipsis.
Editor fields, type pickers and removal controls use 96px targets; add-field
actions make the whole row tappable. Detail action labels wrap within buttons.

## 21. Remote ID overview

Remote ID uses Aether fonts, Material Symbols and native LVGL cards.
Portrait stacks the title, two aircraft/position counters and aircraft list.
Landscape places the title and compact counters in one header, leaving the
full width below for aircraft. Aircraft rows remain reconciled.

There is no large receiver-status card, link-age indicator or simulator text.
The shell already gates the app on Remote ID being enabled. Counters come from
the aircraft table, and the empty state explains reception limits without
claiming the airspace is empty. All widgets use actual LVGL capabilities.

## 22. Maps controls and cards (M1–M8)

Map controls have fixed 96px effective targets with 112px spacing. Portrait
keeps zoom at the top and layers/location at opposite bottom corners; landscape
uses a top row. Selection never moves controls. Prefetch is only offered when
tile downloading is online. Hints are bounded clear of those targets.

The opaque selection card is a bottom card in portrait and a 376px side panel
in landscape, with a wrapping 32px identity, 26px primary data, 20px metadata,
an 88px close button and a 96px detail action. Overflow scrolls. A new selection
hidden by its card moves the camera once; received coordinates never change.

Aircraft use heading-oriented triangles (no heading stub for unknown direction);
nodes use green/amber circles. Both selected types have a halo and contrasted
labels. Hit storage covers all 2048 nodes, not just 24. Taps within a 44px radius
that include multiple entities offer a scrollable identity picker.

Layers have a title with a transparent 96px close target, subtle row dividers,
96px whole-row toggles and secondary position counts. They only change
visualization; they do not operate radios. Landscape places the panel at the
top left so all three rows fit without scrolling. The opening control remains
usable to close the panel again.

Location-off uses a bounded 560px dialog with an input-blocking scrim and 96px
actions. The location target stays visible while waiting for a fix; the separate
chip explains the wait even when tiles are missing. Touch does not require the
optional keyboard. Waiting for coverage appears only in that chip, never again
in the tile hint, including after tapping Location.

Maps and Meshtastic load nodes with the same 30-day policy: ordinary expired
nodes are omitted; favorites and saved direct correspondents remain. Saved
coordinates and last contact are identified separately, without inventing a position timestamp. The map card
shows unknown Remote ID height/speed and absent node RSSI as missing, not zero.

Node detail scrolls and reflows into metadata/actions in landscape. Field values
wrap within bounded columns; Message and Favorite are 96px. Details opened from
Maps expose a one-shot "Back to map" action and the shell Back uses the same
route. Both restore camera, user-selected zoom (even uncached), selection and
layer visibility. Details opened elsewhere navigate as usual.

The database capacity is 2048. Its SD text budget covers full names and public
keys for every slot; temporary buffers are allocated only for load/save. Node
list indexes are 16-bit so entries beyond 255 can be searched and sorted.

## 23. Long lists: `os_list` virtualisation

LVGL 9.6 has no virtual list that maps data indices onto recycled rows (it
deprecates `lv_list` and recommends a plain flex column), but it has the scroll
events, coordinates and child operations to build one. `os_list` does.

A paged list that rebuilds every row up to the shown count on each "Show more"
makes widget memory and update time grow with how far the user has read.
`os_list_set_virtual(list, row_height)` enables a fixed-height window instead:

- A transparent child carries the full logical height, so the scrollbar
  represents the whole list; mounted rows sit at their absolute index, with
  eight extra rows on either side to reduce churn. **Object count depends on the
  viewport, not on the number of items.**
- Scroll and size events move the window, guarded against re-entry. A row
  receiving a touch is kept until it can be removed safely; `os_swipe` clears
  its weak references when a row is deleted by scrolling.
- If `total × pitch` exceeds LVGL's coordinate range, the list falls back to
  paging.
- `os_list_set()` starts a new data set at the top; `os_list_update()` keeps an
  anchor. Sorting or insertion needs a stable identity from the app, because the
  same index may then mean a different item.
- **`os_list_click_blocked()`** is the shared activation guard: a finger that
  stops a moving list (or lands within the 120 ms settling interval, or moves
  too far) cannot open or delete the row beneath it. Row callbacks check it.

Large `os_list` callers use it, each with a fixed row height: Alarms (108 px),
Contacts, Files, Gallery, the Music library and queue (96 px), Notes (112 px),
and Meshtastic nodes (144 px). A new caller must choose a fixed height and
check its touch interactions before enabling it.

NFC's landscape memory view uses 36 px non-interactive text rows. Its virtual
window scrolls through every captured byte and file, while the other column
keeps the card summary and a fixed 96 px Done action. Portrait uses pagination.

Meshtastic conversations use the normal flex list: `CONV_MAX` bounds it to
56 cards, below the default page size of 60. Each card follows its heading,
optional mute notice and one- or two-line preview, with a 96 px touch floor.
The preview preserves explicit and empty line breaks, treats CRLF as one
break, and adds dots for hidden text. The complete message stays unchanged.

**What it does not bound**: the apps' own metadata arrays (Files, Gallery and
Music hold one entry per item), thumbnails and decoded files. True row
*reuse* — `create(parent, type)` plus `bind(row, index, data)` over a pool — would
cut allocation churn further; the create/delete window already bounds peak
widget memory.

**Checked by** `--test-os-list` (5,000 synthetic rows; jumps to 0, 500, 2,500 and
4,999; mounted-child bound and row identity; reset on a new data set), part of
`test/ui/run.sh`. A 1,000-file directory in the simulator held the screen at
152–215 LVGL objects wherever it was scrolled, and the scroll path passed under
AddressSanitizer. Heap use and frame time on hardware are not measured.

## 24. Stopwatch and Alarms

Both apps use the TFT canvas as their minimum and the same physical sizes on
AMOLED. The stopwatch places its reading and 112 px actions beside the lap
table in landscape; portrait stacks them. Digits use a dedicated 88 px subset,
hundredths stay at 48 px, and hours reduce the main face to 64/48 px. Lap time
and accumulated time have distinct 20 px headings. Leaving pauses the watch,
and the screen says so.

The alarm editor has a 264 px time/Save column and a flexible options column
sideways. Seven 88 px day targets with 16 px gaps fit the latter on TFT.
Portrait shows the repeat summary and opens a 4+3 picker of 96 px day targets,
with once/weekdays/all presets. Save stays visible without scrolling. Labels
are edited in a pushed view with Cancel in the header and keyboard OK accepting
the draft. Delete is a 96 px header target followed by shared confirmation.

Alarm list rows are 192 px upright (time, label, repeat) and 108 px sideways
(time beside label/repeat). The switch is the shared 88×48 one;
content reserves its space. The summary updates when toggles or the next
minute change. Rotation rebuilds on an LVGL timer, outside SIZE_CHANGED,
preserving the draft and active label input. Rebuilds and row refreshes wait
until a pointer press ends, so the first tap and a live summary update cannot
replace a pressed control. The shared ringing takeover uses
separate information/action columns sideways and a larger clock.

The `--test-clocks` simulator suite covers both panels, both orientations, six
languages, touch sizes, label/keyboard visibility, draft preservation at four
rotation angles, persistence, cancel/delete confirmation and stopwatch laps.
Device touch comfort and redraw timing are hardware measurements.


## 25. V2/AIR volume controls

Volume keys belong to the system and are compiled only for V2 and AIR. BOOT
raises media volume and KEY lowers it. A short press changes two percentage
points; holding starts repetition after 320 ms, then every 40 ms, with 40 ms
debounce. An initial held key is ignored until release; both held keys cancel.

The Android-style opaque lateral panel is 112 px wide (56 dp), with a 20 px
percentage, a slim 12 px track and a 64 px mute/restore action. Both controls
have 96 px effective touch targets; their expanded areas stay 22 px apart.
The capsule is 384 px tall in portrait and 320 px in landscape. The panel
clears the status bar and landscape
navigation rail, reflows on rotation and expires 1.8 s after interaction.

A visible volume slider in Sound & haptics owns the feedback: keys update its
value/percentage and suppress the duplicate panel. The V2/AIR control centre
has only the brightness slider; physical volume keys show the lateral panel,
including when the shade covers Sound & haptics. V1's control centre has a
volume slider. Pointer interaction owns the volume until
release; key events during that gesture are discarded, not replayed afterward.
Blank capsule space absorbs touches instead of activating content underneath,
but nothing outside the capsule is touched: it is built on the top layer
directly, not through `os_modal`, and is an exemption to §15's rule. A HUD must
not be modal — `os_modal_open()` would close whatever modal was up, dim the app
behind a scrim that eats the next tap and take the keyboard's focus.
On the lock screen the panel is informational and absorbs swipes without
operating controls or unlocking. With the screen off, keys adjust volume
without waking it.

When `board_audio_ready()` is false, the panel and Settings volume slider are
hidden, and physical volume keys have no effect. There is no unavailable-audio
message. Media volume does not change the notification ringer mode.

A low-priority GPIO worker preserves the sampling cadence independently of
LVGL redraws. A second worker applies/coalesces hardware volume and writes NVS
after five seconds since the last actual value change. A new change restarts
the deadline; release, repeated presses at a limit and unchanged setters do not.
All UI mutation stays on LVGL's task.

CMake selects adapter translation units for audio, Settings and the control
centre on V2/AIR; they include the shared implementations and add their seams.
V1 compiles the shared sources alone, and links no volume component code or
translations.

Checked with `--test-volume` on V2/AMOLED and AIR/TFT in portrait and landscape,
plus unavailable-audio and V1 cases, raw key timing vectors and real simulator
captures. Hardware key response and ES8389/ES8390 playback are unverified on hardware.

## 26. Timer

The timer uses the same physical controls on TFT and AMOLED, with the shell's
panel background (true black on AMOLED). Its three 112 px-wide rollers have
64 px selected digits and 20 px unit captions. Presets occupy a 3+2 grid of
96 px targets with 16 px gaps. Start is a full-width 112 px pill; zero duration
disables it and explains how to enable it. Presets only select a duration.

Portrait stacks the time and controls. Landscape gives setup a 52% time pane,
a 40 px gap and the remaining width for presets/Start. Counting uses a 48%
readout pane and a 48 px gap, with actions stacked to the right. The remaining
time uses 88 px digits, reduced to 64 px when hours appear. The progress arc
is 360 px upright and 320 px sideways. Running/paused state and duration stay
visible; a paused timer explicitly says it stays paused when the app closes.

Duration selection survives Cancel, closing and all four rotation angles.
Only an LVGL timer rebuilds after rotation, and it waits for pointer release.
The countdown itself remains in `svc_timer`, so rotating or closing does not
restart its deadline. Timer completion adds an explicit heading, overtime and
duration to the shared full-screen takeover. Timer and Alarms produce no
notification cards and offer no notification switch; sound, vibration, screen
wake and alarm-over-timer priority remain owned by `os_ring`.

`--test-clocks` covers setup/counting/pause/completion in six languages and both
orientations, pointer actions, the 88 px floor, unclipped text, zero duration,
draft retention, background counting and long hour values. `--test-ring` checks
Repeat/Stop/Snooze and alarm priority, including unchanged notification counts.
Native simulator captures are reviewed outside the repository. Touch comfort
and redraw timing need a device measurement.

## 27. Meshtastic identity, channels and position

Meshtastic has four sections: Chats, Nodes, Pins and My node. Portrait uses the
20 px caption face for all four segment labels, with complete scrolling labels
and an 88 px hit area. Landscape keeps the app rail, with four 104 px rows so
all sections fit the TFT's 492 px app height. My node uses the app's split
layout, one explicit editor action, and Save/Cancel for identity drafts.
The Location row opens an overview with a general sharing switch, independent
channel permissions and the selected periodic channel. Each channel opens a
permission/precision detail; interval and movement share a separate pushed view.
All use the split layout and section rail, stacking in portrait and splitting
in landscape. Toggle and navigation rows grow with wrapped titles and helper
text while preserving the switch width and touch target. Settings keeps the
radio cards; position controls live only here.

The channel heading in Chats uses a transparent “+ Add” action with an 88 px
touch target. Creation names the choices Default (AQ==), Generate key, Enter key
and No encryption. The selected choice has a short explanation; manual and
generated keys are visible, accept paste, and preserve their draft on rotation.
Save validates Base64/hex input before writing anything. Joining, creation and full
configuration sharing belong there; each channel's information owns its alerts
and removal. Settings keeps its standard scrolling radio cards, with no duplicate
identity, channel, position or alert controls. Power reads simply 22 dBm.


## 28. First-boot setup

The wizard runs before the shell. It shows language, device name, time and time
zone, an optional six-digit PIN with confirmation, microSD guidance when no
card is mounted, compass calibration and a final review. The last action saves
preferences and commits `setup/done` before handing the display to the shell.
An interruption before that marker starts at language on the next boot. Draft
name, language, zone, manual clock and PIN remain in RAM while navigating;
failed final writes leave the completion marker unset and offer Retry.
Calibration results belong to the motion service and are stored when a fit
succeeds; the wizard still starts at language after an interrupted attempt.

Portrait stacks the introduction and fields. Landscape places the introduction
at 42% of the content width and fields in the remaining space. The fixed footer
keeps the primary action visible; only the fields scroll. Back uses the shell
navigation geometry: a 96 px bottom bar in portrait and a 96 px right-hand rail
in landscape, with the arrow occupying the first third and no Home control.
The camera hole falls in the empty middle of the landscape rail. Buttons and single-line
fields are 96 px high, headings use the 32 px prose face and body text uses the
26 px face. The language grid uses two columns in portrait and three in landscape.
V1 TFT reserves the camera cutout above portrait content and in the right
landscape margin. AMOLED uses the shared true-black background.

A 48 px rotation control with a 96 px hit area sits beside the step count. It previews portrait or
landscape without rebuilding fields; the chosen fixed angle is persisted with
the final preferences. Portrait also disables the accessory landscape hold so
attaching the keyboard does not override that explicit choice. An incomplete attempt does not save rotation.
The shared input layer owns the keyboard. While typing, the wizard reserves its
height, hides its introduction/header and keeps the primary action and Back
above the keyboard.
Names capitalize sentences and are limited to 31 UTF-8 bytes without splitting
a character. PIN input accepts exactly six decimal digits; mismatched
confirmation cannot advance. Manual time accepts a real local calendar date and
time in the chosen zone, rejecting invalid dates and daylight-saving gaps.
Automatic time does not enable a radio: it uses the normal clock services after
the shell starts and distinguishes a valid clock from a pending sync.

The microSD card has no physical card-detect line, so the wizard uses the
board's cached mount state. Mount retries run on a background task; a timer
advances when a card becomes available. A mounted card omits the step in both
directions and reduces the step count. The wizard never formats a card.
The compass preview is centred on both axes within its illustration pane,
including after rotation. The compass card places its text and ring side by
side in landscape, with Start and Skip visible together; its successful or
skipped return leads to final review rather than completing setup itself.

`test/host/run_setup.py --full` exercises both panels, both orientations and six
languages with isolated NVS/store/card fixtures. It checks six-digit PIN
confirmation, calendar validation, conditional card routing, insertion during
the wizard, calibration entry/skip, final persistence and process restarts at
intermediate checkpoints and after completion. Screenshots remain outside the repository.

## 29. Signal, figures and the volume

One reading looks the same in every app, so a glance learnt in one works in
the next. Two shared components own it, and card apps get both (API 2.0).

**Signal** is `os_signal`: four bars over the reading with its unit, in a
row's right-hand column. An app names the kind of radio and gives the value;
the component decides bars and colour.

| Kind | 2 bars from | 3 from | 4 from |
| --- | --- | --- | --- |
| Wi-Fi | −75 dBm | −67 | −55 |
| Bluetooth | −85 dBm | −75 | −60 |
| LoRa | −105 dBm | −90 | −75 |
| FSK packets | −95 dBm | −85 | −70 |
| OOK remotes and sensors | −80 dBm | −70 | −60 |
| GNSS | 25 dB-Hz | 35 | 40 |

- **Three and four bars are green, two amber, one grey.** Weak is not an
  error, so it is never red.
- **The number always goes with the bars**, with its unit. Nothing heard is an
  em dash over empty bars, never zero.
- A reading that is none of these (a level over noise, a share of what the
  radio can tell apart) sets its own level with `os_signal_set_level()`, with
  its own unit in the text; the colours stay.
- A plot against time or frequency is not a reading: it keeps its own form.

**Figures** come from `os_fmt`: numbers, units, percentages, MHz, distances,
sizes, coordinates and ages, each in the person's language. An app never picks
a decimal mark, joins a unit by hand or keeps its own "5 min ago".

| What | Reads |
| --- | --- |
| Under five seconds | *now* |
| Older | *12 s ago*, *5 min ago*, *2 h ago*, *3 days ago*: one unit |
| Never, or not known | — |
| Distance | metres under 1 km, then kilometres |

**The volume is the person's.** It is set in the control centre, in Settings ›
Sound & haptics and with the volume keys, and nowhere else: no app carries a
volume control, and the app API has no call to set it.

## 30. The palette

`os_palette.h` holds the neutrals and the states of the whole system. Each step
has one use, so two screens cannot differ by a shade:

- **Four surfaces**, darkest first: the ground, a well (what is sunk into a
  card), a card, a sheet over the screen. A button is lighter than all of them.
- **Three greys for text**: what is read, what goes with it, and what is barely
  needed. The last is under 4.5:1 on a card, so nothing a person needs is in it.
- **Three states**: good, attention and wrong, each as an ink, as a fill dark
  enough for white text, and as a dim ground.

An app adds one accent, which is its colour in the launcher; the tabs, the lit
chips and its main button wear it. `os_palette_on()` picks dark or white text
for a fill by its luminance, because accents go from yellow to violet.

The ground is painted by the shell and not by the app: black on AMOLED, where a
black pixel is off, and the well's near-black on the TFT, whose backlight shows
through black.

## 31. Chips, filter and sort

A chip is drawn 64 px tall and tapped at 88 (§2); a row's 24 px gaps are where
the reaches of two neighbours meet.

**Filter and sort are one design in every list.** Two chips, in that order. At
rest they are dim and say what they do. In use they are lit and say what is
chosen, which answers the question an unexpected list raises, *why is that not
here?*, without a tap. The sheet they open has the same title, the same chips
and the same way to close everywhere.

**What hides rows goes behind Filter; what splits the content in parts stays in
view.** Bands, sources and shelves are places a person goes back and forth
between, so each is one tap away. A generation of cell, a kind of meter or
*only favourites* is set once and left.

## 32. Tabs

Underlined words over a hairline. They look nothing like chips on purpose: with
both as pills, a screen with sections, a filter and an order shows two rows of
the same shape that do different things.

The word in view is white rather than the accent, because a dark accent (the
violet of Meshtastic) does not reach 4.5:1 as text; the line under it carries
the colour. The bar is 88 px tall, §2's floor, with no invisible reach.

German and French need up to 40 % more width than English. The bar tries, in
this order: equal widths at 26 px, widths in proportion at 26 px, the same at
20 px, and scrolling sideways.
