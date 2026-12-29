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
| Hold other objects | `os_box()`, `os_flex()`, `os_column()`, `os_row()` | `lv_obj_create()` and seven styles |
| Put a card, a line of name and value, a body that scrolls | `os_card()`, `os_pair()`, `os_scroller()` | a helper of its own |
| Write a text | `os_label()`, `os_label_wrap()` | `lv_label_create()` and three styles |
| Do something when tapped | `os_button()`, `os_button_main()`, `os_button_icon()` | `lv_button_create()` and six styles |
| Turn something on or off | `os_switch_row()` | `lv_switch_create()`, a pair of chips |
| Take a text, a number, a password | `os_field()` | `lv_textarea_create()` and `os_input_bind()` |
| Look for something in a list | `os_search()` | a field with a magnifier of its own |
| Choose one of many, in a form | `os_dropdown()` | `lv_dropdown_create()` |
| Drag a quantity between two ends | `os_slider()` | `lv_slider_create()` |
| List things, one per row | `os_item()` | a card or a flex row of its own |
| Say something on the screen itself | `os_notice()` | a coloured label |
| Say that the Wi-Fi has the radio | `os_wifi_busy_page()`, `os_wifi_busy_notice()` | a page of its own |
| Say Cancel, Save, Paused, No microSD card… | `os_word()` | its own translation |
| Switch between the sections of an app | `os_tabs()` | chips, `lv_tabview` |
| Choose one of a few values in view | a row of `os_chip()` | a dropdown, tabs |
| Hide some rows of a list | `os_chip_filter()` and `os_choice_open()` | one chip per value |
| Change the order of a list | `os_chip_sort()` and `os_choice_open()` | a button that cycles |
| Say a list has nothing in it | `os_empty()` | a card with a sentence |
| Say that something is being waited for | `os_loading_page()`, `os_loading_row()` | "Loading…", a spinner, a bar |
| Ask before deleting something | `os_confirm()` | a dialog of its own, a second tap |
| Show a name that may be long | `os_label_scroll()` | an ellipsis, two lines |
| Ask or show something over the screen | `os_modal_open()` | an object on the top layer |
| Show how strong a signal is | `os_signal_create()` | a number, a coloured dot |
| Write a number with its unit, a size, an age | `os_fmt_*()` | `printf("%.1f MHz")` |
| Say how much has been downloaded, and how fast | `os_fmt_transfer()` in the ring's line | its own sentence |
| Colour a neutral or a state | `OS_C_*` | a hexadecimal |
| List hundreds of rows | `os_list` (*system only*) | a loop that builds them all |
| Delete a row | `.deleted` in `os_item()` | a delete button per row |
| Copy an identifier, an address, coordinates | hold the value: `os_copy_on_hold()`; `os_pair()` has it | a copy button, a silent copy |
| Leave an editor with something typed | `os_view_ask()` in `on_back` | losing it, or always asking |
| Draw the screen again from one of its own events | `os_view_redraw()` | an `lv_async_call` and a flag |
| Know whether the screen is sideways | `os_wide()` | comparing the resolutions |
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

os_empty(list, T(T_NONE_SAVED), T(T_NONE_SAVED_WHY));
/* ui-ok(empty): the add button is on the same screen */
os_empty(list, T(T_NO_NOTES), NULL);
```

The title says what is missing; the hint **why, and what to do**. Leaving the
hint out takes a reason in the code. It goes inside the list, not beside it. A
list that is empty because its first row is still to come is not empty but
waiting: `os_loading_page()` (§10).

The same empty list has several causes. Ask for each, in this order, and say the
one that holds:

| Cause | Title | Hint |
|---|---|---|
| What it needs is off or missing | *No receiver*, *Bluetooth is off* | what to do, with its button when a tap solves it |
| Something else has it for now | *Joining a network*, with the ring | when it comes back |
| It is working | *Searching for networks*, with the ring | how long the first one takes |
| It could not be read | *Could not read this folder* | none: `os_chip_retry()` under it |
| There is nothing | *No notes yet* | none, when the button that makes one is on the screen |

```c
os_chip_retry(os_empty(list, T(T_FOLDERERROR), NULL), OS_C_BLUE, retry_cb, NULL);
```

A list with no items has no search field either: Notes shows its own with the
first note.

`nothing()` in `app_wifi.c` does this. Never say *nothing here* about something
that was not looked for.

## 7. Over the screen: `os_modal`

`OS_MODAL_SHEET` for choices and options, `OS_MODAL_CENTRE` for a question or a
notice. The shell closes it when the app does; the app closes it when it is
answered. The button that accepts is on the right.

```c
lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
```

### Before something is deleted: `os_confirm`

One question for all of it: what will happen, to what, what goes with it, and
*Cancel* beside the verb in red.

```c
#include "os_confirm.h"

static void delete_yes(void *arg) { … }

os_confirm(&(os_confirm_t){.question = T(T_DELETE_ASK), /* "Delete this note?" */
    .name = note->title,
    .yes = delete_yes});
```

| The verb | When |
| --- | --- |
| `OS_CONFIRM_DELETE` (the default) | it is gone from the device |
| `OS_CONFIRM_REMOVE` | it leaves this list, and what it stands for stays |
| `OS_CONFIRM_FORGET` | a network, a paired device, a profile |
| `OS_CONFIRM_CLEAR` | the contents go and the thing stays |

`.detail` says what goes with it; left out, it is *This cannot be undone*. If it
then fails, `os_confirm_failed()` says so.

**When to ask.** When a tap cannot bring it back. A favourite that one tap
returns needs no question. A row swiped aside shows its red button, and that
button deletes: the swipe was the first of the two steps. Nothing asks by
changing a button into *Tap again*.

A row that takes with it what it does not show, such as a folder, still asks.

A question with more than a yes in it (the Store's *Also delete its data*, a
waypoint's three answers) is its own `os_modal_open()`, in the same order and
colours.

### Leaving an editor: `os_view_ask`

Going back asks *Discard the changes?* when something was changed, and only then.

```c
static bool editor_back(void)
{
    return os_view_ask(changed());   /* the view's on_back */
}
```

A form that saves ends with `os_view_close()`, which asks nothing.

### Copying: `os_copy`

Holding a value copies it, and a short *Copied* says so. Every `os_pair()` does it
already; an identifier, an address or coordinates written with something else
take `os_copy_on_hold(label)`. A text the person chose to copy with a button goes
through `os_copy(text)`.

### On the screen itself: `os_notice`

What the person should know while they go on: it stays on the screen, asks
nothing and has the colour of its kind (`OS_NOTICE_INFO`, `GOOD`, `WARN`, `BAD`).

```c
#include "os_notice.h"

os_notice(page, OS_NOTICE_WARN, T(T_OLD_FIRMWARE));
```

An app that needs the radio the Wi-Fi is using says it with `os_wifi_busy_page()`
instead of its list, or `os_wifi_busy_notice()` over one that has something in it.
The button turns the Wi-Fi off, and the shell turns it on again when the app closes.

### Vibration

A tap that does something vibrates by itself, whatever it lands on. An app calls
`os_haptic_*` only for what is not a tap: a card that was read, a bubble that
reached the centre.

### The screen kept on

An app that **listens, records or measures while nobody touches it** holds the
screen for as long as it is open: `os_power_wake_lock()` in `on_create`,
`os_power_wake_unlock()` in `on_destroy`. One that shows what it already has
does not. Work that has an end (a scan, a copy) holds it until that end.

## 8. Rows and margins

- What a screen says starts `OS_MARGIN` (32 px) from each edge.
- A row is an `os_item()`: at least `OS_ROW_MIN` (96 px) tall, the name at 26 px,
  and under it one line at 20 px, dim, its parts joined with ` · `.
- The reading (signal, distance, age) is in a column at the right,
  `os_item_side()`.
- A **name** that does not fit moves sideways, `os_label_scroll(label)`: a
  person, a network, a file, a song; two devices often differ only in their last
  letters. The line under it, a message's preview and a button's caption are cut
  with an ellipsis, `os_label_cut(label)`, so that a row never has two things
  moving. No label sets that long mode itself.
- **Rows are parted by a line**, a 1 px `OS_C_LINE` under each, so that more of
  them fit and a long list is skimmed. **Cards** (`os_card()`) are for a block of
  figures or settings, never for one row.

### A list: `os_item`

```c
#include "os_item.h"

lv_obj_t *r = os_item(list, &(os_item_t){.icon = AETHER_SYM_PERSON,
    .tint = C_ACCENT,
    .title = name,
    .note = "Radio · 5 min ago",
    .chosen = s_wide && i == s_open,   /* the one beside it, sideways */
    .clicked = open_cb,
    .deleted = delete_cb,              /* swiped aside: a red button, and its tap */
    .user_data = (void *)i});
os_signal_set(os_signal_create(os_item_side(r)), OS_SIGNAL_BLE, rssi);
os_item_arrow(r);
```

- **The arrow only where the row leads to another screen.** One that chooses, or
  that opens beside the list, has none.
- **Every row that can be deleted is swiped aside** (`.deleted`), as well as from
  its own screen.
- **Going back leaves the list where it was**, with the row that was opened in
  view: the app remembers which one and calls `os_scroll_to(row)`.
- `os_item_more()` adds a third line; a row then grows with its lines.

### A form: `os_field`, `os_dropdown`, `os_slider`

```c
#include "os_field.h"

s_name = os_field(form, T(T_NAME), OS_FIELD_NAME, station->name, 24, C_ACCENT);
s_freq = os_field(form, T(T_FREQUENCY), OS_FIELD_NUMBER, "98.0", 6, C_ACCENT);
os_field_unit(s_freq, "MHz");
if (!valid) {
    os_field_error(s_freq, T(T_OUT_OF_BAND));   /* gone with the next letter */
}
```

The **kind** sets the keyboard, the capitals and what is hidden, so an app never
calls `os_input_bind()` for a field:

| Kind | For |
| --- | --- |
| `OS_FIELD_NAME` | names, messages, descriptions: sentence capitals |
| `OS_FIELD_TEXT` | what is taken literally: an address, a file, a user, a key |
| `OS_FIELD_NUMBER` | the numeric keypad |
| `OS_FIELD_SECRET` | hidden, with an eye |
| `OS_FIELD_PIN` | digits, hidden with no eye |
| `OS_FIELD_LONG` | prose on several lines |

`os_search()` is the one over a list. `os_dropdown()` is for five answers or more;
fewer are chips. `os_slider()` answers to 88 px though its track is 16.

### The pieces: `os_box` and `os_label`

An `lv_obj` comes with the theme's fill, border, corners and gaps, scrolls, and
keeps every tap that lands on it from the row it is in. The pieces of `os_box.h`
start with none of that.

| For | Use |
| --- | --- |
| A place of a size the app sets | `os_box(parent)` |
| The same with a colour: a bar, a mark, a well | `os_box_fill(parent, colour, radius)` |
| Things one under another, or side by side | `os_column(parent, gap)`, `os_row(parent, gap)` |
| Any other flow, such as rows that wrap | `os_flex(parent, flow, gap)` |
| A card with its margins | `os_card(parent)` |
| What it is, dim, and its value at the right; held, it is copied | `os_pair(parent, name, value, colour)` |
| The part of a page that scrolls | `os_scroller(parent, gap)` |

```c
#include "os_box.h"
#include "os_label.h"

lv_obj_t *body = os_scroller(page, OS_TOUCH_GAP);
lv_obj_t *card = os_card(body);
os_label(card, name, &aether_font_32, OS_C_TEXT);
s_level = os_pair(card, T(T_LEVEL), "", OS_C_TEXT);   /* the value's label */
os_label_wrap(body, T(T_WHAT_IT_MEANS), &aether_font_20, OS_C_DIM);
```

- One that answers a tap or a swipe, or scrolls, says so:
  `lv_obj_set_clickable(o, true)`. `os_scroller()` already does.
- A whole screen takes `os_box()`, not a fill: its ground is the shell's.
- `os_label()` is as wide as its text; `os_label_wrap()` as wide as its parent,
  on the lines it needs.

### The buttons: `os_button`

| For | Use |
| --- | --- |
| The thing the screen is for: one per screen, in the app's accent | `os_button_main(parent, text, accent, clicked, user)` |
| Anything else that is done from here | `os_button(parent, text, clicked, user)` |
| The way out nobody needs to look for: *Not now* | `os_button_quiet(parent, text, clicked, user)` |
| What cannot be brought back | `os_button_danger(parent, text, clicked, user)` |
| A symbol everybody knows, in a bar | `os_button_icon(parent, face, symbol, fill, clicked, user)` |
| The same inside a row, or over a map | `os_button_icon_small(…)` |
| A tile, or a row with its own things inside | `os_button_bare(parent, fill, radius, clicked, user)` |

```c
#include "os_button.h"

lv_obj_t *row = os_buttons(sheet);
os_button(row, os_word(OS_W_CANCEL), close_cb, NULL);
os_button_main(row, os_word(OS_W_SAVE), C_ACCENT, save_cb, NULL);
```

- A worded button is 96 px high and as wide as its parent; in a row, they share
  the width. A long text takes a second line and the button grows with it.
  `os_button_fit()` makes one as wide as its text.
- The words sit in the middle of the height, with a symbol
  (`os_button_set_icon()`) or without. `--audit-touch` measures it in every app,
  and that no bar cuts its buttons: a bar of buttons is `OS_ROW_MIN` high.
- An icon button is always round: 96 px, or 64 px that answer to 88.
- Off is `LV_STATE_DISABLED`; the colours follow. Change the text with
  `os_button_set_text()` and the colour with `os_button_set_fill()`.

### On and off: `os_switch`

```c
#include "os_switch.h"

os_switch_row(card, T(T_ALERTS), T(T_ALERTS_NOTE), s_alerts, C_ACCENT, alerts_cb, NULL);
```

The whole row is tapped. `alerts_cb` gets `LV_EVENT_VALUE_CHANGED` from the
switch: read it with `lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED)`.
A row that already holds an icon or a status takes `os_switch_in(row, …)`; one
that opens something of its own when tapped takes `os_switch()` alone.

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

One ring, everywhere. It **turns** while nobody knows how long is left, and is a
ring that **fills**, with the percentage inside, as soon as somebody does.

```c
#include "os_loading.h"

os_loading_page(list, T(T_READING), NULL, C_ACCENT);          /* instead of the list */
s_wait = os_loading_row(card, T(T_DOWNLOADING), "", C_ACCENT); /* one part of a screen */
os_loading_update(s_wait, 41, NULL, s);                       /* 41 %, and the line */
os_loading(row, OS_LOADING_SMALL, C_ACCENT);                  /* beside a line of text */
```

- It appears after 0.3 s, so what is quick does not flash.
- Never a percentage that is not measured: `OS_LOADING_UNKNOWN` turns.
- A screen that listens for as long as it is open shows the ring **only while
  its list is empty**. With the first row it goes.
- **A bar is a quantity**, not a wait: battery, storage, a level, a song's
  position. The one wait with a bar is the system's installation, which takes
  the whole screen.
- It moves 15 times a second and not at every frame, because the radios' apps
  decode on the core that draws. Each step redraws only the two ends that
  moved. On V1 the large ring on a plain screen takes 2.6 % of that core while
  it turns, and nothing once it is gone; redrawing it whole takes 3.3 %.

The line under a download or a copy is the same everywhere: *1.2 of 4.8 MB ·
350 kB/s · 10 s left*. What is not known yet is left out.

```c
static os_fmt_rate_t s_rate;      /* zeroed when it starts */

const uint32_t bps = os_fmt_rate(&s_rate, done, esp_timer_get_time());
os_fmt_transfer(s, sizeof s, done, total, bps);
```

## 11. Words

`tools/ci/glossary.json` has the one translation of each common word in the five
other languages: *Save* is *Speichern* in every app, never *Sichern*. A text
whose English is a term of the glossary takes its translations as they are.

**The general texts are in `os_words`**: the verbs of the buttons, *Paused*,
*Loading…*, *No microSD card*, *Not enough memory*… An app uses them by name and
has no translation of them:

```c
#include "os_words.h"
os_label(button, os_word(OS_W_CANCEL), &aether_font_26, OS_C_TEXT);
```

`os_words.h` lists them. An app that passes text ids around may mix them with
its own: they start at `OS_W_FIRST`, and its `T()` hands those on. The names of
figures (*Signal*, *Battery*…) and what only one app says stay in that app.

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
| `pieces` | a function that only repeats `os_label()` or `os_box()` |
| `buttons` | a button or a switch made by hand in an app |
| `fields` | a text field, a drop-down list or a slider made by hand in an app |
| `wide` | the two resolutions compared instead of `os_wide()` |
| `copy` | a copy that does not say so |
| `touch` | a piece that scrolls and that no finger can hit |
| `shared` | a text of an app that `os_words` already has |
| `volume` | an app that changes the volume |
| `loading` | a spinner of its own, or a wait shown as an empty list |
| `names` | a label that cuts or moves its text by hand |
| `empty` | an empty list with no hint and no reason for it |
| `confirm` | a question before deleting that is not `os_confirm()` |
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
