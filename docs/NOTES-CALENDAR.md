# Calendar & Notes — functionality analysis (rev. 2)

**Status: awaiting final validation. No code written.** Rev. 2 folds in the decisions taken
after rev. 1; the questions that drove that round are recorded as settled below.

---

## 0. Decisions taken

| # | Decision | Effect |
|---|---|---|
| 1 | **User data lives on the microSD**, not internal flash | Notes joins the SD-gated set. No filesystem to mount — the card is already mounted for Files. |
| 2 | **Calendar v1 has no events** — a date viewer, nothing stored | Removes storage, reminders, recurrence and the editor from scope entirely |
| 3 | Recurrence, reminders, missed-reminder policy | Moot under decision 2. Recorded for whenever events arrive. |
| 4 | **Provisional icons now**, full review (ROADMAP B1) later | Two more approximations on a set that already has four collisions |

### What decision 1 costs, stated once

Notes will be **dimmed and unopenable without a card**, exactly like Files and Music, and a
note is only as safe as the card it sits on. The upside is real and probably the point:
notes are plain files you can pull out and read on a computer, and they survive a reflash
of the firmware. Recorded here so it is a known trade, not a surprise later.

### What decision 2 buys

More than it looks. Rev. 1 spent most of its length on event storage, tombstones, an in-RAM
index, a reminder timer, RTC alarms and the recurrence sinkhole. **All of it is gone.** A
calendar with no events stores nothing, so it is not SD-gated either — it works with no card
in the device. What remains is a rendering and localization problem.

---

## 1. Calendar — built, and larger than rev. 2 assumed

**Done.** Rev. 2 scoped a single month grid; the user then asked for three levels, which
changed both the shape and the technical choice underneath it.

### Three levels, one gesture axis each
- **Years** — a scrolling grid of 1900-2100, opening on the year you came from.
- **Year** — the twelve months of one year; a horizontal swipe changes year.
- **Month** — one month scrolling vertically into its neighbours without end. Its arrows
  are up/down rather than left/right, because that is the axis its gesture uses.

Tapping a cell descends, tapping the title ascends. Nothing else to learn.

### `lv_calendar` is not used, contrary to rev. 2
Rev. 2 said the widget gave the month grid for free, which was true of a single view. The
year level needs twelve miniature months it does not provide, and two renderers for the
same thing drift apart. One renderer at three scales instead.

That also removes a limitation rev. 2 had to flag: LVGL fixes the first day of the week at
**compile time**, so it could never vary per language. `os_time_week_start()` is a runtime
lookup, and adding en-US later is a table entry rather than a rebuild.

### `cal_dates`
Proleptic Gregorian arithmetic in pure C — no LVGL, no ESP-IDF, no libc time. Host-tested
alongside the GNSS parser and the calculator engine. Being free of `time_t` is what lets
the years view reach 1900, which no epoch on this device can express.

The ISO week rule is the part that earns the tests: a week belongs to the year holding its
Thursday, so 2025-12-29 is week 1 of *2026* and 2021-01-01 is week 53 of *2020*. Every
expectation was generated from Python rather than derived by hand — and one still caught
the author, not the code: February 2026 begins on a Sunday with 28 days, so Sunday-first it
is exactly four rows, not the five that had been asserted.

### No day view
The user replaced it. Tapping a day instead selects it and a footer line explains that
date — weekday, ISO week, day of year, days remaining. The information survives; the screen
does not.

### The risk that remains 🔴
The continuous month scroll is the most fragile thing in this repo. LVGL has no virtual
list, so the view keeps a window of nine month blocks and, on approaching either end,
inserts one and **corrects the scroll offset by exactly the height inserted**. If that
correction is off by a pixel the view judders once per month; if it recurses, worse. There
is a re-entrancy guard and both directions do the correction explicitly, but this is
behaviour that cannot be judged without hardware — the interaction with LVGL's momentum
scrolling in particular.

---

## 2. Notes — where the actual risk is

### Scope
- List of notes at `/sdcard/notes/`, newest-modified first, through `os_list` (paging free).
- Create, edit, delete. Title = first line, iOS-style — no separate title field.
- Plain text, autosave on close and on background. No save button.
- Timestamps through `os_time_stamp()`, so they follow the date-format and 12/24h settings.
- **SD-gated**: `needs_sd = true`, dimmed on Home with the existing banner when no card.

### Storage
One file per note, `/sdcard/notes/<epoch>.txt`. Rationale: a single index file has to be
rewritten on every save and is precisely what a mid-write power cut destroys — and this is a
battery handheld with no graceful shutdown. Per-file, a torn write costs one note. The list
view needs only the first line plus `stat`, so rendering never reads a note in full. Being
plain `.txt` is also what makes them readable on a computer, which is the point of putting
them on the card.

### Known gap — the biggest unknown in both apps 🔴
**Multi-line text entry has never been used.** `os_input` drives an `lv_textarea`, but every
caller today is a one-line field: device name, PIN, tile URL, API key. A note body needs
multi-line with scrolling, a caret that stays visible above the keyboard, and a way to put
the keyboard away without leaving the note. There is **no text selection and no clipboard**
anywhere in the OS — editing a long note means caret and backspace only. That is tolerable
for short notes and poor for long ones.

This is the item that could take an afternoon or could dominate the whole task. It is not
possible to size it honestly from reading the code; it needs to be tried.

### Out of v1
Search, folders, rich text, checklists, pinning. Search is the likeliest to be missed and is
cheap to add later — a linear scan over a few hundred small files — and it does not change
the storage shape, which is why it can wait.

---

## 3. Provisional icons (decision 4)

LVGL's symbol set has nothing resembling a calendar or a note, which is the whole argument
for B1. Until then:

| App | Symbol | Caveat |
|---|---|---|
| Calendar | `LV_SYMBOL_LIST` | Already used as a *row* icon inside Settings → Language. Different context, so tolerable provisionally, but it is a fifth collision. |
| Notes | `LV_SYMBOL_EDIT` | Unused anywhere. The cleanest of the remaining options. |

Colours must avoid the nine already in use — and must not repeat the Files/Maps mistake of
matching an existing hex exactly.

---

## 4. Effort

| Item | Size | Note |
|---|---|---|
| `os_time` locale expansion | Small–medium | 6 languages × full months + weekday names |
| Flip week start to Monday | Trivial | One sdkconfig line |
| Calendar app | **Small** | `lv_calendar` does the grid; we supply chrome and strings |
| Notes app | Small | List + editor over the existing SD mount |
| Multi-line editing in `os_input` | **Unknown** | The one item that cannot be sized from the code |

Net: decision 2 turned Calendar from the larger app into the smaller one, and no filesystem
work is needed at all now that data lives on the card. The remaining risk is concentrated in
a single place — the text editor.

As with every phase in this repo, none of this has run on hardware.

---

## 5. Parked for when Calendar gets events

Not lost, just not now: event storage on the card, reminder scanning via `esp_timer` +
`os_notify_post()`, the missed-reminder-on-boot policy (proposal was: fire only the last
hour), RTC alarms if power management ever lands, and recurrence — which remains the largest
single sinkhole available and should stay out until there is a reason.
