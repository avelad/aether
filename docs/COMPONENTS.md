# Which component, when

Every screen is made from the same parts, so that what a person learns in one
app works in the next. This page says which part answers which need, with an
example of each. **It is a rule, not a catalogue**: an app that needs one of
these things uses the shared component, and does not draw its own.

[UI-DESIGN](UI-DESIGN.md) says how big things are and why;
[APP-PATTERN](APP-PATTERN.md) how an app is built. What a program can check of
this page, `npm run lint:ui` checks (§12).

All of it is in the app API (2.0) except where a row says *system only*.

## 1. Pick by need

| The screen has to… | Use | Not |
| --- | --- | --- |
| Switch between the sections of an app | `os_tabs()` | chips, `lv_tabview` |
| Choose one of a few values in view | a row of `os_chip()` | a dropdown, tabs |
| Hide some rows of a list | `os_chip_filter()` and `os_choice_open()` | one chip per value |
| Change the order of a list | `os_chip_sort()` and `os_choice_open()` | a button that cycles |
| Say a list has nothing in it | `os_empty()` | a card with a sentence |
| Ask or show something over the screen | `os_modal_open()` | an object on the top layer |
| Show how strong a signal is | `os_signal_create()` | a number, a coloured dot |
| Write a number with its unit, a size, an age | `os_fmt_*()` | `printf("%.1f MHz")` |
| Show a download or a copy under way | `os_fmt_transfer()` under a bar | its own sentence |
| Colour a neutral or a state | `OS_C_*` | a hexadecimal |
| List hundreds of rows | `os_list` (*system only*) | a loop that builds them all |
| Delete a row | `os_swipe_row_create()` (*system only*) | a delete button per row |
| Change the volume | nothing: the control centre does | a slider |

## 2. Colours

`os_palette.h` has every neutral and every state. An app adds **one accent**,
its launcher colour, and the colours its data needs.

```c
#include "os_palette.h"
#define C_ACCENT 0x2dd4bf

lv_obj_set_style_bg_color(card, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
lv_obj_set_style_text_color(sub, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
```

| For | Colour |
| --- | --- |
| The ground of a screen | none: the shell paints it, black on AMOLED |
| A row or a card, a sheet, a button | `OS_C_CARD`, `OS_C_SHEET`, `OS_C_BTN` |
| What is read, what goes with it, what is barely needed | `OS_C_TEXT`, `OS_C_DIM`, `OS_C_FAINT` |
| Good, attention, wrong | `OS_C_GOOD`, `OS_C_WARN`, `OS_C_BAD` |
| A button that starts, one that destroys | `OS_C_GOOD_FILL`, `OS_C_BAD_FILL` |
| Text over any fill | `os_palette_on(fill)` |

Red means wrong or irreversible. A weak signal, an old reading or an empty list
is neither: grey.

A colour that is data (a resistor's bands, a channel, a planet) stays the app's,
with a name: `#define C_SKY 0x0d1b3a`, never a bare hexadecimal in a call.

## 3. Sections: `os_tabs`

For the two to five sections of one screen. The one in view is white over a line
of the app's accent. They share the width, drop to a smaller text where a
language needs it, and scroll sideways if even that does not fit.

```c
#include "os_tabs.h"

lv_obj_t *tabs = os_tabs(page, C_ACCENT);
os_tab(tabs, T(T_DEVICES), true, tab_cb, (void *)0);
lv_obj_t *t = os_tab(tabs, T(T_FRAMES), false, tab_cb, (void *)1);
os_tab_count(t, unread);          /* 0 shows nothing */

os_tabs_set(tabs, 1);             /* when the screen is not rebuilt */
```

Sideways, where height is short, the tabs share a row with the chips: put both
in an `os_chips()` row and give the tabs `lv_obj_set_flex_grow(tabs, 1)`.

### What an app remembers

An app opens the same way every time: on its first section, with the whole list.

| Remembered | Not remembered |
|---|---|
| The order of a list | The section in view |
| Settings: a radio's band or channel, units, thresholds | The filter, the search and a band that hides rows |
| What the person made: favourites, names, keys | Pause, the place in a scrolled list, an open sheet |

A filter left on from another day hides things, and the list looks broken. The
order hides nothing. Set the second column in `on_create()`: a built-in app's
`static` outlives its screen, so leaving it alone is remembering it.

An app opened to show one thing (from a notification, from Maps, back from a
viewer) goes to that thing instead.

## 4. Choices: `os_chip`

A pill, for a secondary choice whose answers are worth seeing at once: a band, a
source, a shelf. On, it wears the accent.

```c
#include "os_chips.h"

lv_obj_t *row = os_chips(page);
os_chip(row, "433 MHz", band == 0, C_ACCENT, band_cb, (void *)0);
os_chip(row, "868 MHz", band == 1, C_ACCENT, band_cb, (void *)1);
```

A chip that opens a sheet of answers ends in a down arrow
(`"%s " LV_SYMBOL_DOWN`). More than five answers go in a sheet.

**Tab or chip?** A tab changes *what kind of thing* the screen shows (stations,
frames, keys). A chip changes *which ones*, or how.

## 5. Filter and sort

Always the same two chips over the list, filter first. A chip says *Filter* or
*Sort* while the list is as it comes; once it is not, it is lit and names the
choice, so a list that hides rows says so.

```c
os_chip_filter(row, s_only ? T(ONLY_T[s_only]) : NULL, C_ACCENT, filter_cb, NULL);
os_chip_sort(row, s_by ? T(BY_T[s_by]) : NULL, C_ACCENT, sort_cb, NULL);

static void sort_cb(lv_event_t *e)
{
    const char *names[] = {T(T_RECENT), T(T_SIGNAL), T(T_NAME)};
    const os_choice_group_t by = {.names = names, .count = 3, .chosen = s_by};
    os_choice_open(OS_CHOICE_SORT, &by, 1, C_ACCENT, NULL, sorted, NULL);
}
```

A built-in app keeps the order with `os_sort.h`; a card app, in its own settings
file.

```c
s_by = os_sort_load("files", 3);  /* in on_create(); 0 is the usual order */
os_sort_save("files", index);     /* in sorted() */
```

One question with one answer closes the sheet on the tap. Several questions, or
answers that add up (`.several`), keep it open until *Close*. A list the filter
emptied offers the way out:

```c
os_chip_filter_clear(os_empty(list, T(T_NONE_PASS), NULL), C_ACCENT, clear_cb, NULL);
```

## 6. Nothing to show: `os_empty`

```c
#include "os_empty.h"

os_empty(list, T(T_LISTENING), T(T_LISTENING_WHY));
os_empty(list, T(T_NO_NOTES), NULL);     /* needs no explaining */
```

The title says what is missing; the hint **why, and what to do**. A radio that
has heard nothing looks like a radio that is off, so a screen that listens
always always has the hint. It goes inside the list, not beside it.

The same empty list has several causes. Ask for each, in this order, and say the
one that holds:

| Cause | Title | Hint |
|---|---|---|
| What it needs is off or missing | *No receiver*, *Bluetooth is off* | what to do, with its button when a tap solves it |
| Something else has it for now | *Joining a network* | when it comes back |
| It is working | *Searching for networks* | how long the first one takes |
| There is nothing | *No notes yet* | how to make one, or none |

`nothing()` in `app_wifi.c` does this. Never say *nothing here* about something
that was not looked for.

## 7. Over the screen: `os_modal`

`OS_MODAL_SHEET` for choices and options, `OS_MODAL_CENTRE` for a question or a
notice. The shell closes it when the app does; the app closes it when it is
answered. The button that accepts is on the right.

```c
lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
```

## 8. Rows and margins

- What a screen says starts `OS_MARGIN` (32 px) from each edge.
- A row is at least `OS_ROW_MIN` (96 px) tall: the name at 26 px, and under it
  one line at 20 px, dim, its parts joined with ` · `.
- The reading (signal, distance, age) is in a column at the right.
- A name that does not fit moves sideways, `os_ui_label_scroll_circular(label)`:
  two devices often differ only in their last letters. The line under it is cut
  with an ellipsis instead, so that a row never has two things moving.
- **Cards** (`OS_C_CARD`, radius 12, `OS_TOUCH_GAP` between them) for rows that
  open something or hold more than two lines. **Lines** (a 1 px `OS_C_LINE`
  under each row, to the edge of the glass) for long lists that are skimmed:
  Bluetooth, Wi-Fi, Notes, the Store.

## 9. Signal and figures

```c
#include "os_fmt.h"
#include "os_signal.h"

lv_obj_t *sig = os_signal_create(row);
os_signal_set(sig, OS_SIGNAL_LORA, -97);          /* two amber bars, "-97 dBm" */
os_fmt_mhz(s, sizeof s, 869525000, 3, 4);         /* "869.525 MHz", "869,525 MHz" */
os_fmt_ago(s, sizeof s, 300);                     /* "5 min ago" */
```

A whole number with its unit reads the same in every language and may be
written directly (`"%d km"`). Decimals, percentages, sizes and ages go through
`os_fmt`. The thresholds are in [UI-DESIGN §29](UI-DESIGN.md).

## 10. Something under way

A bar, and one line under it, the same wherever something is copied or
downloaded: *1.2 of 4.8 MB · 350 kB/s · 10 s left*. What is not known yet is
left out.

```c
static os_fmt_rate_t s_rate;      /* zeroed when it starts */

const uint32_t bps = os_fmt_rate(&s_rate, done, esp_timer_get_time());
os_fmt_transfer(s, sizeof s, done, total, bps);
```

## 11. Words

`tools/ci/glossary.json` has the one translation of each common word in the five
other languages: *Save* is *Speichern* in every app, never *Sichern*. A text
whose English is a term of the glossary takes its translations as they are.

- A button is a verb: *Save*, *Search*, *Try again*.
- An option names what one gets: *Signal* in the order sheet, not *Sort by
  signal*.
- An error says what happened and what to do: *The download arrived damaged. Try
  again.*
- The straight apostrophe, and the ellipsis as one character (…).
- A word used in three places goes into the glossary.

## 12. The checker

```bash
npm run lint:ui
```

CI runs it on every pull request. It fails on:

| Rule | What it finds |
| --- | --- |
| `palette` | a palette colour written as a number, or a bare hexadecimal in a call |
| `figures` | decimals, percentages and sizes put together with `printf` |
| `tabs`, `chips`, `signal` | a home-made version of the shared component |
| `volume` | an app that changes the volume |
| `strings` | a text no source uses |
| `words` | a translation that is not the glossary's, a curly apostrophe, three dots |

A line that is right to break a rule says why, on itself or the line above:

```c
/* ui-ok(palette): the ink of a printed ticket */
```

A file that paints a picture of its own is listed with its reason in
`OWN_COLOURS`, in `tools/ci/check-ui.mjs`.

What it cannot see, a person has to: that the tabs are sections, that the empty
state explains itself, that the screen works in both orientations, on both
panels and in the longest language. Those go through the simulator
([sim/README](../sim/README.md)).
