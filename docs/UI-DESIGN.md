# How a screen is laid out

APP-PATTERN says how an app is *built*. This says how big things have to be,
and why — the numbers a layout has to hit before anyone can use it with a
thumb.

It takes Material Design as the starting point, because Material is the only
mainstream system that states its touch minimums as **physical** sizes rather
than pixel counts, and physical is the only thing that survives a change of
panel. It does not take Material's components: this is a 43 mm-wide instrument
with 24 apps, not a phone.

Part 1 (§1–§9) is metrics: how big a thing has to be. Part 2 (§10–§17) is
ownership: which of these things an app should not be building at all. Part 3
(§18–§23) records the specifications of individual screens and of the long-list
mechanism, as built.

> **Reading this document.** §3, §11 and §12 keep the *before* measurements
> that motivated the work; they do not describe the shipping shell. The shell in
> §4 is built — a 48 px status bar, a 96 px navigation bar in portrait, a 96 px
> right rail in landscape — as are paged Home (§5), the touch and type scale
> (§2, §7, through `os_metrics.h` and the generated 20/26/32 px faces), and
> `os_modal` and `os_empty` (§13). Open audit findings are reported by
> `--audit-touch` and `--audit-fonts` themselves, not written down here.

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
48 px here, it is 96. That one sentence is the whole reason this file exists:
the codebase was written as though 1 px were 1 dp, so everything in it is
roughly half the physical size it was meant to be.

Both conversions round the same way on both panels, so a size expressed in dp
or mm is portable and a size expressed in px is not quite. **Design in the
table above; write px into the code.** And never write 540: read the panel.

```c
int32_t w = lv_display_get_horizontal_resolution(NULL);
```

## 2. What a finger needs

A fingertip is 8–10 mm across and does not shrink because the screen did. Both
major systems put the minimum in the same place — Material 48 dp = 7.62 mm,
Apple 44 pt ≈ 7.0 mm — and on this panel that is:

| | px | mm | Where |
|---|---|---|---|
| **Absolute floor** | **88** | 7.0 | nothing tappable may be smaller |
| **Standard** | **96** | 7.7 | list rows, buttons, bar controls |
| **Comfortable** | **112** | 9.0 | primary actions, anything used while walking |
| **Gap between targets** | **16** | 1.3 | two controls closer than this merge under a thumb |

### The visual size and the touch size are different numbers

This is the rule that makes the rest affordable, and it is Material's own: a
24 dp checkbox carries a 48 dp touch target. Density on screen and density
under a finger are separate decisions, and only the second one is a hard
minimum.

LVGL does this directly, and **the OS does not use it once**:

```c
lv_obj_set_ext_click_area(icon, 24);   /* grows the hit area, not the drawing */
```

So a 48 px icon button in a toolbar is fine as long as its hit area reaches 96.
Reach for padding first — a target that is big because the row around it is big
is also visibly big, which is better — and for `ext_click_area` when the visual
really must stay small.

### The exemption, so the rule keeps its authority

> A control that is the **only** way to do something must meet the floor. A
> control that duplicates a gesture, or an action reachable elsewhere, may sit
> below it.

Without this clause half the small toggles in the OS are violations nobody will
ever fix, and a rule that is broken everywhere stops being read. With it, the
40 px status bar stays legal — tapping it opens the shade, and so does swiping
down — while a 30 px delete button that exists nowhere else does not.

**Declared, not described.** The status bar carried exactly that sentence as a
prose comment for months while nothing on earth checked it. The exemption is now
`os_touch_exempt(obj)`, called where the control is built: a claim about *why*
this one is allowed to be small, in a form a checker can read.

### And one case the floor cannot reach: arithmetic

> Seven columns of 88 px is **616 px on a 540 px panel**.

A month grid has seven columns because a week has seven days, and the panel is
the width it is. The calendar's day cell is **69 × 88** — it meets the floor on
the axis that is free and misses on the axis that is spoken for. That is written
down here rather than left as a violation someone keeps re-discovering, and it
is the *only* place in the OS where the geometry, not the design, is the
constraint.

## 3. The pre-migration baseline

Measured off real frames before the shell, type and touch work landed. These
numbers are retained as the baseline that the later sections close, rather than
as current implementation values:

| | Today | In mm | Against the 96 px standard |
|---|---|---|---|
| Nav-bar back button | 52 × 45 | 4.2 × 3.6 | **25 % of the area** |
| Settings row | 51 px pitch | 4.1 | 53 % |
| Notes / Contacts buttons | 30 × 30 | 2.4 | 10 % of the area |
| Launcher tile | 96 × 110 | 7.7 × 8.8 | **already right** |
| Body text (`aether_font_16`) | 16 px em | 1.28 | Android's smallest body is 2.22 mm |

The launcher was the one place someone picked the right number. Everything else
— including the back button, the most-used control in the OS, 12 px from the
screen edge — was about half of what it should be.

The reason this survived so long is worth stating, because it will happen
again: **on a desktop it looks correct.** The simulator draws 540 px on a
monitor where they span 140 mm, not the 43 mm they span in the hand. Judging a
touch target from a screenshot is judging it at three times its real size.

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

Landscape ends up with *more* height than the 464 px available in the
pre-rail shell, which is the point: height is the scarce axis when the screen
is on its side, and a rail spends width, which is the axis with room.

### What goes where

- **Status bar — the clock, the unread dot, the battery, and the title.**
  Always. It is the same bar in both orientations and the clock never appears
  anywhere else. It is read, not operated, so the 48 px is a type decision, not
  a touch one; tapping it to open the shade is exempt under §2.
- **Navigation bar / rail — back and home, 96 × 96 each.** Nothing else. There
  is no recents: `os_app_open()` replaces, there is no multitasking to switch
  between.
- **Portrait puts them side by side; landscape centres home.** Back is at the
  left end of the bar and home beside it; in the rail, back stays at the top and
  **home sits in the middle**. This is a departure from the first version of
  this line, which said "the same end of the rail" — built, it looked like the
  chrome had fallen over: two keys stacked at one end of 528 px. Back belongs
  where the eye returns from the title, home where the thumb rests.
- **Both keys come from our own icon set**, not LVGL's FontAwesome. Mixing them
  put the two 11 px out of line with each other — measured on a frame, the arrow
  sat on its key's centre and the house sat below it, because FontAwesome draws
  arrows on the em and its house on the baseline. Material Symbols draws every
  glyph on one grid, which is why the launcher's tiles line up.
- **The bar carries no padding and no gap.** The theme's own inset the keys by
  11 px and put 11 more between them — the same defect §3 names in the old back
  button, a target that stops before the glass does.

**Home is a dedicated control.** The previous shell only offered a rightward
flick or repeated Back; the current bar supplies the visible affordance whenever
Home is not already open. Global swipe-to-go-back is disabled; navigation uses
the Back and Home controls.

### The ground is the panel's black

The screen, the view roots and both bars take their colour from
`os_ui_color_bg()` / `os_ui_color_bar()` / `os_ui_color_nav()` (`os_ui.h`):
**true black on the AMOLED**, where a black pixel is a pixel switched off, and
the old near-black on the TFT, whose backlight shines behind every pixel
anyway. An app with a transparent root inherits it; an app that paints its own
surfaces should step them down on the AMOLED so they do not float (Meshtastic
does, §4.3 of its doc). The rest of the apps still carry their own hex and move
over one at a time. Whether near-black cards smear when scrolled over true
black on this panel has not been checked on the device.

### Which side the rail is on

Configurable in **Settings › Display › Rail side**, default **right**.

The side is relative to **the screen**, not to the device: "right" is the right
of what you are looking at, so turning 90° versus 270° puts it on opposite
physical edges. That is what every other system does and it is the predictable
answer; anchoring it to a physical edge means knowing which way you turned.

### The shade

Swiping down still opens it. The status bar is still the tap target, in both
orientations, because that is where the clock is. Nothing about the shade moves.

### The camera hole (V1 TFT)

The V1's HI8561 TFT has a front camera punched through the glass, centred on
the top short edge. Measured from a photo against the panel's 540 px width
(2026-10-19): a ring of about **62 px**, centre **(270, 47)**, lower edge near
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
bottom** (about 2.5 mm). Its background still spans the display and its reserved
height is unchanged. Column gaps are 4 px and row gaps 8 px: narrower column gaps
recover the width spent on the inset, including the eleven-column German layout.
The six-row emoji page uses 4 px row gaps and top padding so its 28 px glyphs
still fit in landscape. This perimeter applies to every keyboard mode. LVGL
also extends the outer keys' hit areas into part of that padding; the inset is
for the visible keycaps, not a requirement to discard near-edge touches.

## 5. Home — **built**

Home uses a compact springboard: **four columns in portrait and eight in
landscape**, with three landscape rows on both shipping panels. The current
22 apps (23 with the keyboard's NFC) fit on one page in all six languages.
There is no duplicated large clock: time stays in the status bar and a single
20 px date caption stays in the status bar across all apps, honoring the date format settings and refreshing each second across midnight. No “Applications” heading or side panel.

Icons are **108 px upright and 104 px sideways**, with the existing 40 px icon
face scaled to 1.125×. Labels use the 20 px Latin-1 face and show complete names.
A label is **one line in both orientations**: a name wider than its cell scrolls
round (`os_ui_label_scroll_circular`, the Now Playing marquee) instead of
wrapping. Sideways used to balance a long single word across two lines at a
UTF-8 boundary, and "Temporizador" and "Actualizaciones" came out clipped while
the upright marquee read them whole — so both orientations now do the same.

The root retains the shell's safe corners. Page margins are 24 px upright and
16 px sideways; column gaps 16/12 px, row gaps 8 px. Width is shared across the
columns and capacity comes from the measured label and available content sizes.
If more apps or larger labels exceed capacity, Home uses horizontal snap pages
and shows dots only for multiple pages; indicators are included in the height
calculation. Pages have no hidden vertical scroll.

**Flex wrapping is intentional:** DOM child order remains the canonical visual
order used by drag-and-drop. The saved order is still app IDs in NVS, including
keyboard-dependent IDs while the accessory is absent. Reordering recomputes row
heights after the release event; it must never launch the dropped app.

Live rotation rebuilds the composition after layout, keeps the current page's
anchor by app ID, cancels an active drag and consumes its remaining held touch.
Resource refreshes preserve the anchor too. Background and order reset retain
their existing settings and distinct scopes; reset starts from the shipped order.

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

The point is the shortness of the list. Every integer from 0 to 18 currently
appears as a padding somewhere in the codebase, which is why no two screens
have the same rhythm: 2, 3, 4, 6, 7, 8, 9, 10, 12, 14, 16, 18 are all in use,
most of them once.

**32 px is the screen margin.** Content starts 32 px from the edge, on both
panels. The back button currently starts 12 px in — 1 mm from the bezel, where
the digitiser is least reliable and the thumb is already off the glass.

## 7. Type

The scale we want, and it is not the scale we can render today:

| Role | px | ≈sp | em, mm | Use |
|---|---|---|---|---|
| caption | 20 | 10 | 1.6 | metadata, secondary values, page labels |
| body | **26** | 13 | 2.1 | anything a person reads as prose |
| title | 32 | 16 | 2.6 | screen and section headings |
| display | 48 / 64 | | | clocks, headings, a compass bearing |

`aether_font_16` is **8 sp** — half of Android's smallest body style and below
its smallest label. It reads on a monitor and is fatiguing in the hand.

### The debt this depended on, and what it cost to clear

It used to be that **exactly one face in this OS could render Spanish, and it
was 16 px**: `DISPLAY_RANGE` in [tools/gen-fonts.sh](../tools/gen-fonts.sh) is
ASCII only, so `aether_display_20`, `_28` and `_48` cannot draw *avión* — see
APP-PATTERN §3. A type scale was blocked on generating a second Latin-1 text
face, and no screen could adopt body-26 before that existed.

**It is no longer blocked** — the three faces exist, and **Settings is the first
screen to use them** (§16 step 8). The cost, measured rather than guessed: the
binary went from `0x28dab0` to `0x2abbd0`, **122 KB** against the ~60 KB
estimated here, with 73 % of the partition still free. `tools/gen-fonts.sh` now builds the UI scale from one function, so
every size carries Latin-1 *and* the 37 LVGL symbols; a size that cannot draw a
chevron is a size nobody can use.

Measured from the target objects rather than estimated:

| Face | Flash | Role |
|---|---|---|
| `aether_font_16` | 17.4 KB | what everything uses today |
| `aether_font_20` | 25.2 KB | caption |
| `aether_font_26` | **39.1 KB** | body |
| `aether_font_32` | 55.7 KB | title |

The three new ones total **120 KB** in a 10 MB partition holding a 2.67 MB
image — 1.2 %. The 60 KB estimated above for the 26 px face was pessimistic by
half; the real number is 39.1 KB.

Regenerating left `aether_font_16.c` **byte for byte identical**, which is what
says the refactor changed the spelling and not the recipe.

## 8. Landscape, still

Everything APP-PATTERN §5 says continues to apply, with better numbers: every
screen must work on its side, roots do not scroll unless asked, absolute
offsets only add up at one aspect ratio, and a layout that must genuinely
differ has to be rebuilt on `LV_EVENT_SIZE_CHANGED`.

What changes is that there are now **four** canvases, not two — two
orientations on each of two panels — and the smallest of them is the TFT in
landscape at 1072 × 492. Fit that one and the rest follow.

## 9. Checking it

A rule with no tool rots. Everything else here that matters is enforced by
something that fails: `gen-i18n.py` refuses to build unsorted keys,
`--audit-fonts` counts boxes, `--smoke` finds content below an unscrollable
fold. Touch targets need the same.

**`--audit-touch` exists.** It walks every app in both orientations and asks
`lv_obj_get_click_area()` — the expanded rectangle, so a 46 px circle with
`ext_click_area 24` is legal at 94 — of every object that is clickable, visible,
has a handler, and is not `os_touch_exempt`. It also runs inside `--smoke`.

**It found the worst touch bug in the OS on its first run.** The calendar put
the click handler on the day *label*, centred in its grid cell and sized to its
own text: **the 1st of the month was a 9 × 21 px target**, 0.7 mm across against
a fingertip of 8–10, with ~68 px of dead cell around every date. It is now a
69 × 88 cell that fills the square — **32× the area**. Two more fell out of the
same look: August lost its 31st when the rows were fixed (grid *gutters* are
`pad_row`, which `pad_all` does not touch, so six rows plus five gutters no
longer fit), and every month drew a different day size because the height was
`rows × 46` while the descriptor always divided by six.

**The gate is a ratchet on shapes, not on controls.** 525-odd controls in this
OS are under the floor; a gate that failed on all of them would be switched off
within a day. And counting *instances* does not work either — BLE came back 15,
17, 18 and 22 on four consecutive runs, because its list has one row per
Bluetooth device in the room, which is not a property of this code. So the unit
is the set of distinct `(app, width, height)` pairs quantised to 8 px: a list of
forty short rows is one defect, because the row builder is one place. **65
shapes**, recorded per app, and any app that grows past its number fails.

What it does not catch, said plainly rather than left to be discovered: a
control shrinking inside an app whose shape count is unchanged.

**The hole it had, now closed.** `harness_unlock()` dismisses the lock screen
before every check so the rest of the sweep can reach the apps — so the one
surface every user meets *before anything else* was the one surface no check had
ever looked at. This document said so and nothing acted on it; the PIN keys were
**52 × 52**, and it took somebody noticing by eye. `--audit-touch` now walks
`lv_layer_top()` **first, before unlocking**, and `--shot lock` photographs it.

Portrait only, and that is a FINDING rather than a shortcut: rotating with the lock overlay up left the shell in
a state the app sweep never recovered from — the calendar came back with 12
findings instead of 287 because its month scroller was empty. Rotating ONCE is
fine — `--shot <app> --landscape` does exactly that before unlocking — so it is
the return trip, under the overlay, that loses something. **Whether a person can
reach it** (rotate while locked, rotate back, unlock) is now an open question in
§17. One orientation checked beats two plus a sweep that has quietly stopped
working; the landscape lock screen is verified by photograph instead.

The negative controls, both of them: `DAY_ROW` 88 → 40 fails with `calendar has
8, baseline 7`; `PIN_KEY` 112 → 52 makes the lock walk name every key and fails
the run. Restoring either passes.

And the standing rule from APP-PATTERN §8 applies double here: **looking at a
screenshot is not checking a touch target.** On the desk it is three times its
real size. The only honest check is the number.

---

# Part 2 — What the shell should own

Everything above is a number an app has to hit. This part is the other half of
the same problem: **which of these things should an app be building at all?**


### `--audit-fonts` checks two more things, and one of them nearly did not

**Clipping, in every language.** `--smoke` reports labels wider than their box,
but only in whatever language the device is set to — one of six, and never the
longest. German's compounds are what overflow. `--audit-fonts` already opens
every app in every language, so the check costs nothing there and now runs in
all six.

**Text off the side of the panel**, which is the check that actually bites.
Comparing a label to its parent turned out to be far weaker than it reads: most
parents are `LV_SIZE_CONTENT`, so a label that grows simply takes its parent
with it, off the edge, and the comparison stays happy. Setting the theme to
32 px — which visibly ruins screens — produced **zero** findings from it.

> This matters beyond the check, because "smoke reports zero clipped labels" had
> been offered several times in this document as evidence that a type change was
> safe. It was weaker evidence than it sounded.

The new one asks the question that cannot be argued with: is the ink inside the
display? **Its negative control took three attempts and each failure was the
same mistake** — an exception broad enough to excuse everything:

1. Excusing anything with `GESTURE_BUBBLE` cleared, meaning to spare Maps' pan
   surface. That is most of the OS.
2. Excusing any scrollable ancestor — and LVGL's default `scroll_dir` is
   `LV_DIR_ALL`, so *almost every container* qualified.
3. Excusing an ancestor with **real horizontal content to scroll to**, which is
   what a horizontal scroller actually has. This one fires.

A label parked at x = -400 is invisible to the first two and reported by the
third. Without that control all three would have shipped as "zero findings".
## 10. The bar for extracting a component

This codebase has done it twice, and both times for the same reason.

`os_list` exists because LVGL has no virtual list and every app with a few
hundred rows would have built its own paging. `os_swipe` exists because Notes
and the Recorder each grew a swipe-to-delete, and in **both** the gesture *was*
the deletion — one careless flick and the item was gone (APP-PATTERN §4).

So the bar is not "these look similar". It is:

> **Two or more apps have independently got the same thing wrong, and the
> duplication is what made it possible.**

Applied honestly, that bar says yes to some of the candidates below and no to
others. The no's matter as much: a component nobody needs is a second thing to
keep in step with the first.

## 11. Before `os_modal`: five modals, and five of everything else

Every modal in the OS was hand-built on `lv_layer_top()`. Here is the variation
the shared component replaced:

| | Scrim | Card width | Radius | Card colour | Font pinned |
|---|---|---|---|---|---|
| Launcher, "why is this dimmed" | black 50 % | 84 % | 14 | `1c2128` | per label |
| BLE, confirm GATT walk | black 70 % | 88 % | 16 | `1c2128` | on root |
| BLE, filter sheet | black 60 % | 92 % | 14 | `1c2128` | on root |
| Settings, PIN to clear PIN | **none** | 86 % | 12 | `161b22` | **nowhere** |
| Calculator, overflow menu | **none** | 210 px | 14 | `2a2a2c` | on root |

Five widths, four radii, three card colours, three scrim opacities, and two
with no scrim at all. **Not one of those differences is a decision.** They are
the residue of starting from a blank `lv_obj_create()` five times.

Two of them are not merely inconsistent:

- **A modal with no scrim is not modal.** Settings' PIN box and the
  Calculator's menu leave the screen behind them live and touchable. The
  Calculator's gets away with it because its menu closes on any tap; the PIN
  box does not.
- **The scrim is also the dismiss target.** Where there is one, tapping it
  closes the modal. Where there is not, there is no way out except the button.

## 12. The PIN modal failure that `os_modal` closed

Before the migration, `ask_pin_to_clear()` built its box directly on
`lv_layer_top()` and **pinned no font at all**. Its first label is `T_LOCK_PIN`,
which in Spanish is `PIN (6 dígitos)`.

Settings › Bloqueo › Borrar, in Spanish, with a PIN set:

```
PIN (6 d□gitos)          ← the modal
PIN (6 dígitos)          ← the same string, one row above, on the app root
```

That was APP-PATTERN §3's layer-top trap in a shipping screen. It was the
**fourth** instance: the converter's unit picker, the keyboard's accent
popover and a message in the Level app were the first three, and each was
fixed where it was found.

**Nothing caught it, and nothing could have.** The audit only inspects text
rendered during its sweep; this modal needs a PIN and a tap on *Borrar* to
appear. The current implementation calls `os_modal_open(OS_MODAL_CENTRE)`, so
the modal root receives the generated Latin-1 font and the standard scrim.

A fifth was very likely and was **not confirmed**: the lock screen's swipe hint
([os_lock.c:215](../components/os_lock/os_lock.c:215)) is a label on the
top-layer overlay with no font pinned, and `L_SWIPE` in French is
`Glissez pour déverrouiller`. It is stated here as unverified because no check
in this repo can reach that screen at all — `harness_unlock()`
([main_sim.c:756](../sim/main_sim.c:756)) unlocks on purpose so the rest of
the sweep can get past it, which means the lock screen is the one surface
every automated check is guaranteed to miss.

**This is the argument, and it is not about tidiness.** A rule that requires a
caller to remember the font, scrim and teardown gave the same failure repeated
chances. `os_modal` makes those properties structural; the lock overlay remains
a deliberate full-screen exception rather than a modal card.

## 13. What was built

### `os_modal` — built first

It owns the scrim, the card, the font, the dismissal and the teardown, and
nothing else:

```c
/* A card over a scrim on the top layer. Returns the card to fill; the scrim,
 * the font, tap-outside-to-close and the teardown belong to os_modal. */
lv_obj_t *os_modal_open(os_modal_pos_t pos);   /* CENTRE or SHEET (bottom) */
void      os_modal_close(void);
bool      os_modal_is_open(void);
```

What it makes structural instead of remembered:

| | Before | Now |
|---|---|---|
| Theme font on the top layer | remembered 9 times out of 12 | set once, on the root every card descends from |
| Scrim | 3 of 5 | always, and it is the dismiss target |
| Teardown in `on_destroy` | per app; the top layer outlives the app root | one owner, one close |
| Z-order against the lock screen and the shade | `app_alarms` re-asserts on a timer; nobody else does | one place that knows |
| §2 metrics on the buttons | per app | one card, one set of numbers |

The migrated call sites now share this ownership. **`SHEET` is the bottom-panel
case** — the BLE filter sheet is a card aligned to the bottom instead of
centred, so it is one enum value rather than a second component.

### `os_empty` — built, and smaller than it looks

Thirteen apps have an empty state. They are drawn three different ways in two
different greys with three different top paddings — Notes `8a949e` at 40 px,
the Recorder `7d8590` at 16 px, BLE a two-label container.

But the reason to build it is the second line, not the first. Only **BLE and
Remote ID** explain *why* the list is empty:

> "Battery-powered sensors advertise every few seconds. Give it time."

Every other app says "No notes yet" and stops. A component with a mandatory
title and an optional hint makes "does this need explaining?" a question the
author has to answer, which is the part a style guide cannot do.

```c
void os_empty(lv_obj_t *parent, const char *title, const char *hint);
```

### `os_actionbar` — measured, and **not** built

The shell exists now, so this was the moment to build it. Measuring the three
call sites first is what stopped it, because the premise above was wrong on two
of the three:

| | Gallery viewer | Notes toolbar | Recorder transport |
|---|---|---|---|
| where | bottom, above the nav bar | **above the editor** | **top of the screen** |
| what | 3 round icon buttons, 46 px | 5 text buttons | **1** round button, 84 px |
| background | transparent | `161b22`, radius 8 | none |
| padding / gap | 0 / 14 | 4 / `SPACE_BETWEEN` | — |
| when | always | hidden until a selection | always |

Only Gallery's is a bottom strip of buttons. Notes' is a **contextual selection
toolbar** that appears above a text editor when text is selected — which is
where both major systems put it too — and the Recorder's is a **single primary
button**, not a bar at all.

So the count is one, and §14's own rule applies: *one instance is not a
pattern.* Building a shared component here would mean widening it until it fits
a selection toolbar and a record button, which is how a shared component becomes
a worse version of three bespoke ones.

**What measuring them did find**, and what to do instead: Gallery's three
buttons are **46 px** and sit directly above the nav bar's **96 px** keys. That
is §2's problem, not §13's, and `--audit-touch` now has it on its list.

## 14. What not to build

- **A configurable dialog.** No `os_dialog(title, body, n_buttons, ...)`.
  `os_modal` hands back a card and gets out of the way; the moment it starts
  taking a button list it starts needing an escape hatch, and the escape hatch
  is what everyone will use.
- **A confirmation component.** There is exactly one confirmation in the OS
  (BLE's GATT walk). The other five destructive actions go through `os_swipe`,
  where the deliberate second tap *is* the confirmation, and that was decided
  on purpose. One instance is not a pattern.
- **Anything covering the Calculator's converter picker or the ringing alarm.**
  Both are full screens that happen to live on the top layer, not cards over a
  scrim. Forcing them through `os_modal` would mean widening it until it fits
  everything, which is how a shared component becomes a worse version of five
  bespoke ones.
- **The keyboard and its accent popover.** `os_input` already owns them and
  already gets them right.

## 15. The rule that makes it stick

A component only helps the code written after it. What keeps the next author
from opening a blank overlay is that this is **greppable**:

> Outside `os_modal`, `os_notify` and `os_input`, nothing may call
> `lv_obj_create(lv_layer_top())`.

That is one line in a check, it names the three legitimate owners, and unlike
"remember to pin the font" it cannot be forgotten quietly. It belongs next to
`--audit-touch` (§9), and between them they cover the two failures this
document was written about: things too small to hit, and things drawn in the
wrong font because they were built somewhere unusual.

## 16. Order

The counts in the completed steps below are the remediation milestones recorded
when each pass landed. The live simulator total is the result at the top of this
document; do not read an older intermediate count as a current audit result.

> **Step 1 is done.** The status bar carries the title at 48 px, the navigation
> bar is 96 px with back and home at 96 × 96 each, it hides on Home, and in
> landscape it becomes a rail down the right — one band that re-flows on
> `LV_EVENT_SIZE_CHANGED` rather than two layouts.
>
> The rail is not decoration, and the sweep proved it before anyone looked at a
> screenshot. Putting the bar at the bottom in **both** orientations spends
> height, which is the scarce axis sideways: it left Camera, Gallery and the
> Stopwatch each with **153 px** of content below an unscrollable fold. Turning
> it into a rail spends width instead and three of the four went away.
>
> **The former app failure is addressed:** Meshtastic's node detail is now
> scrollable with bounded fields and a landscape metadata/actions layout. The
> earlier 4,791px non-scrollable-fold measurement is historical, not current.


1. **The shell** (§4) — bottom bar, rail, status bar. Everything else measures
   itself against it.
2. **`os_modal`** — **built**, and it answers §17's open question with a
   number: the card is 92 % wide up to a **640 px ceiling**, about 51 mm and
   roughly 70 characters, because a percentage that is fine in portrait is 900
   px of line length sideways. One radius (16), one card colour (`1c2128`), one
   scrim (black 60 %), all chosen from the five that existed rather than
   invented.

   **All five have moved**, plus BLE's sort sheet, which was a sixth nobody had
   counted. Settings' PIN box got a scrim it never had and a font it cannot
   lose; both BLE sheets prove `SHEET` is one enum value rather than a second
   component; the launcher's explainer shed three `set_style_text_font` calls;
   and the Calculator's overflow menu kept its top-right anchor and its 210 px
   while gaining the scrim §11 says it was missing.

   **That last one is why `os_modal_open()` returns the card instead of taking a
   description of one.** An overflow menu is anchored to the control that opened
   it, and a menu in the middle of the screen is not an overflow menu — so the
   caller re-aligns the card it was handed. No third enum value, and §14's rule
   against widening holds.

   **The check is now a gate.** `test/host/run.sh` fails on any
   `lv_obj_create(lv_layer_top())` outside the three owners and four documented
   exemptions — the ringing alarm, the converter picker and the lock overlay are
   full screens under §14 and §17, and the launcher's drag ghost is a proxy that
   follows a finger and carries no text at all. Adding to that list needs a line
   saying why.
3. **`os_empty`** — **built**, three of the thirteen moved.

   The component takes `title` and `hint`, and `hint` is a **parameter rather
   than an option** for the reason §13 gives: only two apps in this OS explain
   why a list is empty, and the difference matters most exactly where the cause
   is invisible — a radio that has heard nothing looks identical to a radio that
   is off. Passing NULL is allowed and correct for Notes, but it is now a
   decision somebody made.

   **All eight moved**, and every one was photographed against an empty store
   rather than declared done because it compiled: Notes, Contacts, the Recorder,
   the Calculator's history, Gallery, Wi-Fi, Remote ID and BLE.

   Eight, not thirteen — the earlier count was an estimate and the grep behind
   it was loose. Two of the five it over-counted are not empty states at all:
   Settings' `D_MESH_CHAN_EMPTY` labels an unused channel slot in a row, and
   BLE's detail view reuses the same string for "this device aged out while you
   were reading about it", which means *gone*, not *not yet*. Gallery's "no SD
   card" is an error, not an emptiness. They stay as they are.

   **Wi-Fi is the one that earns the second line.** An empty network list has
   two causes that look identical — the receiver is listening and the air is
   quiet, or there is no receiver — and `svc_scan_source()` has known which
   since it was written, with nothing in the OS ever asking. It does now, and
   the honest answer on a board with no C6 is not "give it a moment".

   **Looking at Gallery found two bugs older than this component.**
   `os_list_create()` takes `flex_grow 1`, so the message, added as a sibling
   *after* the list, was pushed off the bottom of the screen: it has never once
   been visible. And it was built in `on_create`, so walking into an empty
   folder gave a blank screen. It now lives inside the list, in `refresh_view`,
   and follows navigation.
4. ~~**`os_actionbar`**, once 1 exists.~~ **Measured and dropped** — see §13.
   The three call sites turned out to be three different things, only one of
   which is an action bar. Measuring them cost an hour and saved a component.
5. **The checks** — **both exist.** The top-layer grep gates `test/host/run.sh`;
   `--audit-touch` runs standalone and inside `--smoke`, and its first run found
   a 9 × 21 px tap target in the calendar.

   **The debt it measured, in shapes** (§9 explains the unit): 65 at first
   measurement, **36 now** — see step 6.
6. **The list rows**, which were most of the debt. §2 asks for 96 px; every row
   in the OS was `LV_SIZE_CONTENT`, so its height was whatever the text happened
   to need — 39 px in Music, 41 in Gallery and Files, 49 in Settings, 64 in
   Meshtastic, 77 in BLE. Not one of those was a decision about a finger.

   **65 shapes → 36, and 526 controls → 379, in eight edits.** The largest was
   one line: `os_swipe_row_create()` builds the rows for Contacts, Files,
   Gallery, Notes and the Recorder, and a minimum there fixed five apps at once
   — including the revealed delete buttons, which `--audit-touch` had been
   reporting as "88 × 41" because they copy the height of the row they hang off.

   The number now lives in **`os_metrics.h`**, which depends on nothing. It had
   been three things that could not see each other: prose in §2, a `TOUCH_FLOOR`
   in the checker, and nothing at all in the apps. Putting it in `os_core.h`
   would have made a swipe row — a leaf widget — depend on the shell, the GNSS
   service and the board.

   **A minimum, not a height**, so a two-line row still gets its second line.
   And two lists needed their content re-centred afterwards: Notes and
   Meshtastic flow as **columns**, where the vertical axis is the *main* one, so
   the argument that centres them is the first — the other four flow as rows,
   where it is the second. That is why the alignment is set per caller and not
   once inside `os_swipe`.

   **What is left is no longer rows.** 36 shapes, and they are chips, icon
   buttons and toolbar controls: Wi-Fi's band chips at 85 × 30, the Timer's
   presets at 80 × 34, Maps' 44 × 44 controls, the Calculator's 40 × 40. Those
   want `ext_click_area` (§2: the visual size and the touch size are different
   numbers) rather than a bigger drawing.
7. **The lock screen**, which no check had ever seen. Its PIN keys were 52 × 52
   — 4.2 mm — and eleven of them 14 px apart. They are now **112**, §2's
   *comfortable*, because a PIN is typed one-handed in a hurry and a wrong digit
   costs the whole entry. Nothing had been forcing 52: the grid was pinned to
   200 px wide for no stated reason, and three 112 px keys with two 16 px gaps
   is 368 px on a 540 px panel.

   Making the keys bigger exposed two things hiding behind them. The spacer
   under the 8 was `LV_OBJ_FLAG_HIDDEN`, which takes an object **out of the flex
   layout**, so the last row collapsed to `[0][del]` and centred itself — the
   zero sat under the 1, where no keypad on earth puts it. And its label had no
   text, so making it visible drew LVGL's own placeholder, `Text`.
8. **§7's type scale, adopted — Settings first.** This document said no screen
   could take `body`-26 before a second Latin-1 face existed. **It exists**:
   `aether_font_20/26/32` are generated from the same range as the 16, so
   *Rotación* and *Sí* draw. Settings' rows now read at 26 with 20 px values,
   56 px icons and a 32 px device name — because a 96 px row holding a 28 px
   icon and 16 px text is not a bigger row, it is **the same row with air around
   it**, which is what the first pass at §2 produced and it looked worse than
   the 49 px row it replaced.

   The value font is set **on the card**, not at each control: there are ten
   `lv_dropdown_create()` calls in Settings and no helper between them, so the
   card carries `caption` as its baseline and the labels pin `body` over it.

   **The cost, measured rather than estimated**: the binary went from
   `0x28dab0` to `0x2abbd0` — **122 KB** for the two new faces, against the
   ~60 KB this document guessed. 73 % of the partition is still free.

## 17. Still open after this

- **Sliders.** Six of them, and the minimum applies to the whole track, not the
  knob. Music's is 6 px tall with 7 px of knob padding — a 20 × 20 px grab
  handle, 1.6 mm, under a comment calling it "a thumb-sized target"
  ([app_music.c:1380](../components/app_music/app_music.c:1380)). The clearest
  case in the codebase of a number that was right on a monitor. Whether that
  wants a component or just a style is not answered here.
- **The shade** against §2 and §7. Lock layout, notification privacy and input
  now have dedicated `--test-lock` coverage; other shade ergonomics remain open.
- **Landscape for the modals.** A card at 84 % of the width is 900 px wide when
  the screen is on its side, which is a line length nobody can read. `os_modal`
  needs a maximum width in dp, and this document does not yet say what it is.
### ~~Rotating while locked, and back~~ — answered, and it was not a bug

`--audit-touch` reported that rotating the lock screen to landscape, back, and
then unlocking left the shell **mislaid**: the calendar came up with two
tappable shapes instead of 287. It was written up here as a possible product
bug that nobody had checked.

**Somebody checked.** The story harness now performs exactly that sequence —
turn, turn back, unlock, open the calendar — and it comes up with all **728** of
its objects. The step is in `--story`, so it stays checked.

What the audit was actually seeing is a **budget**, and it is the third time
today the same root cause turned up: after a rotation the calendar needs roughly
600 ticks to repopulate its month scroller, and the sweep gives every app 90.
The other two were the Recorder reporting 4 × 4 "controls" it had caught
mid-layout, in two different code paths that settled for different lengths of
time.

> **A check that measures an unsettled screen invents findings.** It cost an
> entry in this section, a portrait-only compromise, and two flaky gates before
> the pattern was visible. The fix each time was to wait; the lesson is that the
> waiting has to be the same wherever one check runs from.

### The audit of all twenty-two apps

Every registered app was photographed at once, as a contact sheet, which is the
only way this kind of drift is visible — a single screenshot always looks fine.

**What it found is one defect, repeated.** The rows grew to 96 px for a finger
and the text inside them stayed 16 px, so a bigger cell read as a mistake rather
than as bigger. It was already fixed in Settings and the three card browsers;
the sheet showed the same thing in **Notes, Contacts, the Recorder, BLE and
Meshtastic**, and those are now on §7's scale too — `body` on the row so icons
and avatars grow with it, `caption` on the line underneath. Contacts' avatar
went 38 → 56 px in the same breath.

**The two lists were then closed together**, because they were the same list:
every tab bar and chip row was both under §2's floor and under §7's scale.
Wi-Fi's tabs and band chips, Meshtastic's four tabs, the Timer's presets,
Calendar's month arrows and its "Hoy" chip, BLE's filter and sort — all now
96 px with `body` or `caption` on them. **36 shapes → 22**, and six apps
(Wi-Fi, Meshtastic, the Timer, BLE, Music, Files) dropped out entirely.

**`ext_click_area` is finally used**, on Maps' overlay controls, which is the
case §2 wrote it for: they sit *on* the map, so growing them to 88 px would
cover a quarter of what the person is looking at. The drawing stays 44 px and
the hit area reaches 88. The OS had not used it once.

**The type change broke two buttons and the check caught it.** The Stopwatch's
and the Timer's actions were 104 px circles; at `body`-26 "Reiniciar" is 99 px
in a 64 px content box, and German's *Zurücksetzen* is longer still. A circle
only holds a word that happens to be short in the language you are testing in.
They are **pills** now — width from the label, height §2's *comfortable* 112 —
which is what a label-bearing action should have been.

### What the first pass got wrong, and the number that came out of it

**Growing the drawing was the wrong tool for a chip.** Every tab and chip was
taken to 96 px *drawn*, and it came back as "horrible y enormes": three band
filters the size of landing-page buttons, month arrows bigger than the dates
they scroll. Android draws a chip at 32 dp and iOS at 32 pt — **64 px here** —
and both reach the floor with an invisible margin instead. `OS_CHIP_H`,
`OS_CHIP_EXT` and `OS_CHIP_GAP` in `os_metrics.h` are that, with the gap set to
exactly twice the reach so two chips' hit areas **meet without overlapping**.

**`os_touch_reach()`** is the general form: pass the size you just set and it
grows the hit area to the floor. Its comment carries the two things that bite —
padding first, because a target that is big because its row is big is *visibly*
big; and check the gap, because `ext_click_area` grows all four sides. Contacts'
two header buttons sat 8 px apart and had to be spaced to 24 before either could
reach, or the one drawn last would have swallowed the other's taps.

**36 shapes → 4.** The rest went the same two ways: a chip where the drawing
should stay small, an explicit height where it should not. Calendar's day panel,
its month header and the "+ añadir evento" link; the Camera's thumbnail, which
is a preview rather than a button and keeps its 56 px; Gallery's and Music's
folder-up buttons; Alarms' add.

**What is left, with where to find it** — the report now prints the corner, which
is what turns "settings 52x30 unlabelled" into something a reader can put a
finger on:

| | | |
|---|---|---|
| calendar | 79 × 88 day cells | arithmetic: 7 × 88 = 616 on a 540 px panel |
| calendar | 1105 × 58 @10,172 | landscape only, unlabelled |
| maps | 52 × 30 @494,298 | transparent, over the map — nothing is drawn there |
| settings | 52 × 30 @488,157 | unlabelled |

The last three are invisible objects, not controls somebody sees and misses.
They want identifying before they want resizing.

**And one flake, fixed by measuring a settled screen.** The ratchet failed about
one run in four with `recorder 4x4` and `24x24` — not small targets, but a row
caught mid-layout, because the Recorder rebuilds its list on a timer and 25
ticks was not enough. It settles for 90 now. A check that fails at random is a
check people learn to re-run.

---

# Part 3 — Screen specifications

## 18. The keyboard accessory and the lock screen

The [LILYGO T-Display P4 Keyboard](https://lilygo.cc/products/t-display-p4-keyboard)
is an optional accessory, not part of the guaranteed input surface. Every app
and the lock must remain usable through touch without it, in portrait and
landscape. NFC is the existing hardware-dependent exception: its reader rides
the accessory, so `app_nfc` declares `needs_keyboard` and the shell hides/gates
it using the stable `board_keyboard_present()` capability. Preserve that gating.
Attaching the accessory can hold landscape if the user's keyboard-rotation
setting is enabled; it must not force an assumption in the layout itself.

The lock has two phases. Waking always shows the information screen: clock,
date, notification summaries/previews and the shared music card when a track
is loaded. The clock and media geometry no longer depend on whether a PIN is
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

A configured PIN still limits notifications to app names/counts, using 20px
captions and non-actionable cards. Without a PIN, previews use 26px body text,
a minimum 96px card and at most two wrapped lines. With music loaded, previews
scroll in the space left above the player. Notifications reconcile in the
information screen even while the PIN page is visible; arrivals do not change
the phase or reset the attempt. Stable notification identities determine what
a preview opens after unlocking. Locking closes banners/shade and blocks
notification activation until unlock. Stored notifications can still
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
options. Rotation resizes existing rows without replacing live controls.

Rows retain 96px touch targets, 56px coloured icon tiles, 26px titles and 20px
live summaries beneath the titles. Section headings use 20px text;
the chosen device name uses 32px text. Margins are 16px and
columns are separated by 24px. The airplane switch keeps its original action;
all other rows open the existing detail screens. All copy uses the six
application language tables.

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

Remote ID uses Aether fonts, existing Material Symbols and native LVGL cards.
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

Layers have an explicit 96px close action, 96px whole-row toggles, position
counts and an explanation that only visualization changes. They do not operate
radios. The opening control remains usable to close the panel again.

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
layer visibility. Normal detail navigation remains unchanged.

The database capacity is 2048. Its SD text budget covers full names and public
keys for every slot; temporary buffers are allocated only for load/save. Node
list indexes are 16-bit so entries beyond 255 can be searched and sorted.

## 23. Long lists: `os_list` virtualisation

LVGL 9.6 has no virtual list that maps data indices onto recycled rows (it
deprecates `lv_list` and recommends a plain flex column), but it has the scroll
events, coordinates and child operations to build one. `os_list` does.

**Before**, "Show more" rebuilt every row from zero to the shown count on each
press, so widget memory and update time grew with how far the user had read.

**Now**, `os_list_set_virtual(list, row_height)` enables a fixed-height window:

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

Meshtastic conversations use the normal flex list: `CONV_MAX` bounds it to
56 cards, below the default page size of 60. Each card follows its heading,
optional mute notice and one- or two-line preview, with a 96 px touch floor.
The preview preserves explicit and empty line breaks, treats CRLF as one
break, and adds dots for hidden text. The complete message stays unchanged.

**What it does not bound**: the apps' own metadata arrays (Files, Gallery and
Music still hold one entry per item), thumbnails and decoded files. True row
*reuse* — `create(parent, type)` plus `bind(row, index, data)` over a pool — would
cut allocation churn further; the create/delete window already bounds peak
widget memory.

**Checked by** `--test-os-list` (5,000 synthetic rows; jumps to 0, 500, 2,500 and
4,999; mounted-child bound and row identity; reset on a new data set), part of
`test/ui/run.sh`. A 1,000-file directory in the simulator held the screen at
152–215 LVGL objects wherever it was scrolled, and the scroll path passed under
AddressSanitizer. Heap use and frame time on hardware are not yet measured.

## 24. Stopwatch and Alarms

Both apps use the TFT canvas as their minimum and the same physical sizes on
AMOLED. The stopwatch places its reading and 112 px actions beside the lap
table in landscape; portrait stacks them. Digits use a dedicated 88 px subset,
hundredths stay at 48 px, and hours reduce the main face to 64/48 px. Lap time
and accumulated time have distinct 20 px headings. Leaving still pauses the
watch; the screen now states that behavior.

The alarm editor has a 264 px time/Save column and a flexible options column
sideways. Seven 88 px day targets with 16 px gaps fit the latter on TFT.
Portrait shows the repeat summary and opens a 4+3 picker of 96 px day targets,
with once/weekdays/all presets. Save stays visible without scrolling. Labels
are edited in a pushed view with Cancel in the header and keyboard OK accepting
the draft. Delete is a 96 px header target followed by shared confirmation.

Alarm list rows are 192 px upright (time, label, repeat) and 108 px sideways
(time beside label/repeat). Switches draw at 64×36 with 26 px extra reach;
content reserves their space. The summary updates when toggles or the next
minute change. Rotation rebuilds on an LVGL timer, outside SIZE_CHANGED,
preserving the draft and active label input. Rebuilds and row refreshes wait
until a pointer press ends, so the first tap and a live summary update cannot
replace a pressed control. The shared ringing takeover uses
separate information/action columns sideways and a larger clock.

The `--test-clocks` simulator suite covers both panels, both orientations, six
languages, touch sizes, label/keyboard visibility, draft preservation at four
rotation angles, persistence, cancel/delete confirmation and stopwatch laps.
Device touch comfort and redraw timing remain hardware measurements.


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
including when the shade covers Sound & haptics. V1 retains its control-centre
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
V1 compiles the original sources unchanged, and links no volume component code
or translations. This also preserves V1 source line tables during verification.

Checked with `--test-volume` on V2/AMOLED and AIR/TFT in portrait and landscape,
plus unavailable-audio and V1 cases, raw key timing vectors and real simulator
captures. Hardware key response and ES8389 playback remain unverified.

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
Native simulator captures are compared with the accepted proposal outside the
repository. Touch comfort and redraw timing still need a device measurement.

## 27. Meshtastic identity, channels and position

Meshtastic has four sections: Chats, Nodes, Pins and My node. Portrait uses the
20 px caption face for all four segment labels, with complete scrolling labels
and an 88 px hit area. Landscape keeps the app rail, with four 104 px rows so
all sections fit the TFT's 492 px app height. My node uses the existing split
layout, one explicit editor action, and Save/Cancel for identity drafts.
The Location row opens a pushed detail screen using the same split layout and
section rail. Sharing and its privacy note sit in one card; precision, interval,
movement and minimum distance sit in another. Portrait stacks the cards, while
landscape places them side by side. Settings keeps the radio cards and no longer
duplicates the position controls.

The channel heading in Chats uses a transparent “+ Add” action with an 88 px
touch target. Creation names the choices Default (AQ==), Generate key, Enter key
and No encryption. The selected choice has a short explanation; manual and
generated keys are visible, accept paste, and preserve their draft on rotation.
Save validates Base64/hex input before writing anything. Joining, creation and full
configuration sharing belong there; each channel's information owns its alerts
and removal. Settings keeps its standard scrolling radio cards, with no duplicate
identity, channel, position or alert controls. Power reads simply 22 dBm.
