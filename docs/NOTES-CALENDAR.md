# Calendar & Notes — functionality analysis

**Status: proposal. Not approved, not started.** Written for review before any code is
written, per the agreed process (ROADMAP B2). Everything below is a claim to be argued
with, not a plan of record.

Two apps, analysed together because they share every hard problem: where the data lives,
how text gets typed, and how a reminder fires.

---

## 1. The decision everything else hangs on: where does the data live?

Aether has three candidate stores. Two of them are wrong, and the reason is worth stating
because it is not obvious.

| Store | Size | Verdict |
|---|---|---|
| microSD | card-dependent | ✗ **Gated.** Files, Music, Camera, Gallery and Recorder already refuse to open without a card (`app_launcher.c:154`). Putting notes there means *your notes disappear when you pull the card* — for a photo store that is honest, for a notepad it is a bug. |
| NVS | **24 KB** (`0x6000`) | ✗ Too small by an order of magnitude, and already shared with every setting in the OS. A key-value store is also the wrong shape for variable-length text. |
| `storage` SPIFFS | **9.94 MB** (`0x9F0000`) | ✓ The right home — internal flash, always present, survives reflash (it is a data partition). |

`partitions.csv` already reserves that partition and its comment calls it "reserved for
future on-flash use". This is that use.

> **Prerequisite — genuinely new work.** Nothing in the tree mounts it. A grep for
> `spiffs`/`littlefs` across `components/` and `main/` returns **zero hits**: the partition
> is declared and never touched. A filesystem mount, with failure handling and a format-on-
> first-boot path, is a task in its own right before either app can store a byte.

### SPIFFS or LittleFS?

The partition says `spiffs`, but that is a label, not a commitment. LittleFS is the better
engine for this data and the difference is not academic:

- **Power-loss safety.** SPIFFS corrupts if power is cut mid-write; LittleFS is designed to
  be power-fail resilient. This device is a battery handheld with no graceful-shutdown path
  — power *will* be cut mid-write eventually.
- **Real directories.** SPIFFS fakes them with `/` in flat filenames.
- **Mount time** degrades badly on SPIFFS as file count grows.

The cost: LittleFS is a managed component rather than in-IDF, and the subtype changes.
**Recommendation: LittleFS.** But it is the user's call, so it is question 1 below.

---

## 2. Notes

### Scope proposed for v1
- List of notes, newest-modified first, through the existing `os_list` (paging is free).
- Create, edit, delete. Title = first line, as iOS does — no separate title field to fill in.
- Body is plain text. Autosave on close and on app background; no explicit save button.
- Sorted by modification time; timestamps rendered through `os_time_stamp()` so they follow
  the user's date-format and 12/24h settings automatically.

### Storage shape
One file per note, `/data/notes/<id>.txt`, id = creation epoch. Rationale: a single index
file would have to be rewritten on every keystroke-flush and is exactly what corrupts on
power loss. Per-file, a torn write loses one note, not the library. The list view needs
title + mtime only, which is the first line + `stat` — no full read to render the list.

### Deliberately out of v1
Search, folders, rich text, checklists, pinning, sharing. Search is the one most likely to
be missed; it is cheap to add later (linear scan over a few hundred small files) and does
not change the storage shape, which is why it can wait.

### Known gap 🔴
**Multi-line text entry is unproven.** `os_input` drives an `lv_textarea`, but every current
caller is a single-line field (device name, PIN, tile URL, API key). A note body needs
multi-line with scrolling, a cursor that stays visible above the keyboard, and a way to
dismiss the keyboard without leaving the note. There is **no text selection and no
clipboard** anywhere in the OS. Editing a long note with only a caret and backspace is
tolerable; it is not good. Scoping this honestly is part of the work, not a detail.

---

## 3. Calendar

### Scope proposed for v1
- **Month grid** as the landing view: 7×6 cells, dots on days that have events.
- **Day view**: tap a day → chronological list of that day's events.
- **Event editor**: title, all-day or start/end time, optional note, optional reminder.
- **Reminder offsets**: at time, 5 min, 15 min, 1 h, 1 day before.
- No sync of any kind. There is no account system, no CalDAV client, and until the C6 lands
  in Phase 5 there is no Wi-Fi either. This is a local calendar and should be described as
  one in the UI rather than implying a sync that will never come.

### Storage shape
A single append-only file, `/data/calendar/events.dat`, of fixed-size records; deletion is a
tombstone flag, compaction on open when tombstones exceed a threshold. Events are small and
uniform, unlike notes, so fixed records buy a cheap in-RAM index at boot: a month view must
answer "which days in this range have events" without touching flash per cell.

### Reminders — how they actually fire
Verified: **no sleep support exists** (`esp_sleep`/`deep_sleep`/`light_sleep` appear nowhere
in the tree). The device is simply awake while powered. That makes reminders easy today —
one `esp_timer` at ~30 s scanning the in-RAM index, posting through `os_notify_post()` with
haptics — and it means the design must be revisited the day power management arrives, since
a sleeping device needs an RTC alarm to wake it. The PCF8563 does have alarm capability, so
the path exists; it is simply not needed yet.

**Open behaviour question:** reminders missed while the device was off. Fire them late on
boot, or drop them silently? Firing a stack of stale alerts is its own annoyance. Proposal:
fire only those missed within the last hour, drop the rest.

### Deliberately out of v1
**Recurrence.** "Every second Tuesday", exceptions to a series, editing one occurrence vs
all — this is the single largest sinkhole in calendar software and it would dwarf the rest
of both apps combined. Also out: multiple calendars, invitations, time-zone-per-event
(events are local time, which is the right call for a device with one user).

---

## 4. Cross-cutting work neither app can avoid

### 4.1 Localization gap 🔴
This is bigger than it looks. `os_time.c` has **abbreviated month names only**, and the
tree has **no weekday names at all**. A calendar needs, in all six languages:

- Full month names ("julio") for the header, alongside the existing abbreviations.
- Weekday names in two lengths — one-or-two-letter for the grid header, full for the day view.
- **First day of the week**, which is a locale rule, not a preference: Monday for
  ES/FR/DE/IT/PT, Sunday for EN-US. Getting this wrong makes the whole grid wrong.

This belongs in `os_time`, not inside the Calendar app — the strings are OS-level.

### 4.2 Icons
Two more apps means two more icons, into a set that already has **four collisions** and one
outright duplicate (Files/Maps: same glyph, same hex). LVGL's built-in symbols have nothing
resembling a calendar or a note. This is the argument for doing **ROADMAP B1 first** and
drawing real glyphs, rather than stacking two more approximations on top.

### 4.3 Settings and gating
Neither app is SD-gated or GPS-gated — that is the point of §1. They need a Settings section
for: default reminder offset, first-day-of-week override, and storage usage / delete-all.

---

## 5. Effort, honestly

| Item | Notes |
|---|---|
| Mount LittleFS + failure paths | Prerequisite, benefits everything after |
| `os_time` locale expansion | OS-level, 6 languages × 3 string sets |
| Notes app | Small — *if* multi-line editing behaves |
| Calendar app | The month grid and the editor are the bulk |
| Multi-line editing in `os_input` | **The unknown.** Could be an afternoon or could be the biggest item here |

Both apps are modest compared to Phase 5. The risk is not in their features; it is in the
two foundations they sit on — a filesystem never mounted and a text editor never used
beyond a one-line field. Neither has run on hardware, like everything else in this repo.

---

## 6. Decisions needed before implementation

1. **LittleFS or SPIFFS** for the internal partition. (Recommendation: LittleFS.)
2. **Recurrence in v1** — confirm it is out. (Recommendation: out.)
3. **Search in Notes v1** — in or out. (Recommendation: out; cheap to add later.)
4. **Missed reminders** on boot — fire recent ones, fire all, or drop. (Recommendation:
   fire only the last hour.)
5. **Icons before or alongside** these apps — B1 first, or provisional icons now.
