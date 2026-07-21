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

## 1. Calendar — smaller than expected

### LVGL already has the widget 🟢
`CONFIG_LV_USE_CALENDAR=y` is **already enabled** in `sdkconfig`, with both header styles.
`lv_calendar` gives the 7×6 month grid, today's date, month navigation and
`lv_calendar_set_highlighted_dates()` (which is where events would eventually hook in).
This is not a grid we have to draw.

### Scope
- Month grid via `lv_calendar`, today highlighted, arrow or dropdown header for navigation.
- "Today" button to jump back after browsing.
- Date read from `os_time`, so it follows the RTC and the user's timezone.
- Not gated on anything — no card, no GPS, no network.

### The one real constraint 🔴
**First day of the week is compile-time in LVGL**, not runtime:
`LV_CALENDAR_WEEK_STARTS_MONDAY` is a `#if`, so it cannot vary per language while running.
Currently it is **not set**, i.e. weeks start on Sunday.

That would be a problem if our six languages disagreed — but they do not. Monday is the
convention in ES, FR, DE, IT and PT, *and* in British/international English usage; Sunday
starts the week specifically in the **US**. Since nothing in the OS is US-localized,
**setting it to Monday is correct for all six** and the constraint dissolves. Worth knowing
that adding an American English locale later would require a real fork of the widget.

### Localization
`lv_calendar_set_day_names()` and the dropdown header's month-name setter take our strings
at runtime, so the widget localizes cleanly. What we must supply:

- **Full month names** — `os_time.c` currently has abbreviations only.
- **Weekday names**, short form for the grid header (the widget wants seven strings).

These belong in `os_time`, not in the app: they are OS-level strings and the abbreviations
already live there. Six languages × two new string sets.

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
