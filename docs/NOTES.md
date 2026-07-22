# Notes — functionality analysis

**Status: built.** Supersedes §2 of
[NOTES-CALENDAR.md](NOTES-CALENDAR.md), which flagged the text editor as the one item that
could not be sized by reading the code. It has now been read properly, and the answer is
better than feared in one place and worse in another.

---

## 1. What LVGL actually provides — checked, not assumed

| Need | Status |
|---|---|
| Multi-line text | ✅ `lv_textarea` is multi-line by default, and `os_input_bind()` never forces one line — it only raises the keyboard on focus |
| Caret, and tapping to place it | ✅ `lv_textarea_set_cursor_pos()`, `lv_textarea_set_cursor_click_pos()` |
| Selection | ✅ **already compiled in** — `CONFIG_LV_LABEL_TEXT_SELECTION=y` |
| Reading the selected range | ✅ via `lv_textarea_get_label()` + `lv_label_get_text_selection_start/end()` |
| Setting the range (for Select all) | ✅ `lv_label_set_text_selection_start/end()` |
| Deleting a selection | ❌ **no API** — the string has to be rebuilt by hand |
| Clipboard | ❌ **does not exist anywhere**, in LVGL or in this OS |

So the earlier worry — that selection would have to be written from scratch — was wrong.
The pieces are there. What is missing is the glue, and three specific traps.

---

## 2. Trap one: there is no Enter key 🔴

`os_input`'s `handle_key()` maps `LV_SYMBOL_OK` to **closing the keyboard**, and there is no
newline key anywhere in any of the six layouts. Nobody noticed because every caller to date
is a single-line field: device name, PIN, tile URL, API key.

A note needs a real newline. It also must stay absent elsewhere — a newline in a PIN or a
device name is nonsense — so this becomes a **third binding** alongside `os_input_bind()`
and `os_input_bind_number()`: one that swaps the `OK` key for a newline key and leaves
dismissing the keyboard to a separate control.

---

## 3. Trap two: on a touchscreen, drag already means scroll 🔴

LVGL selects text by dragging across it. On a long note, dragging is also how the user
scrolls. Both cannot be the default, and making selection always-on would make a note
impossible to scroll.

**Proposal: selection is a mode.** A long press enters it, as on iOS. While in selection
mode a toolbar replaces the note's chrome — Select all · Copy · Cut · Paste · Done — drag
selects instead of scrolling, and leaving the mode restores normal scrolling. The mode is
visible, so the user is never guessing which behaviour a drag will produce.

The alternative, drag handles on the selection ends, is what phones do and is much more
work: hit-testing two small targets over text, keeping them on-screen, and behaving when
they cross. Not for a first version.

---

## 4. Trap three: character indices are not byte offsets 🔴

This is the one that quietly eats data. `lv_label_get_text_selection_start/end()` return
**character** indices. Our text is UTF-8 and the whole point of the custom font was
`á é í ó ú ñ ü ç ß`. Slicing a note at a character index treated as a byte offset cuts a
multi-byte character in half and corrupts the file — and only for users who type accents,
which is five of our six languages.

LVGL's own converters (`lv_text_encoded_get_byte_id`) live in `lv_text_private.h`, a private
header. Rather than reach into that, the proposal is a **small pure helper of our own**,
host-tested next to `chrono` and `cal_dates`: character index → byte offset, byte offset →
character index, and a bounds-safe slice. Ten lines and a dozen assertions, against a class
of bug that stays invisible until it has already damaged someone's notes.

---

## 5. Clipboard

A new `os_clipboard`: a fixed buffer, plus set/get/has. OS-level rather than app-level so
the next app that wants copy/paste inherits it, and so a value can eventually move between
apps. It holds plain text and nothing else.

Cut and paste are then:

- **Copy** — read the range, slice, store.
- **Cut** — copy, then rebuild the text without the range, `lv_textarea_set_text()`, and put
  the caret where the removal happened.
- **Paste** — if a selection exists, cut it silently first, then `lv_textarea_add_text()` at
  the caret.

`lv_textarea_set_text()` on every cut means the whole string is re-laid-out. For notes of a
few kilobytes that is fine; it would not be for a code editor.

---

## 6. Storage — unchanged from the earlier analysis

One file per note, `/sdcard/notes/<epoch>.txt`, plain UTF-8. Rationale stands: a single
index file would be rewritten on every save and is exactly what a mid-write power cut
destroys on a battery device with no graceful shutdown. Per-file, a torn write costs one
note. The list needs only the first line plus `stat()`, so rendering never reads a note in
full.

The app is **SD-gated** (`needs_sd = true`), dimmed on Home with the existing banner. Notes
are plain `.txt` you can read on a computer, which is the point of putting them on the card.

- **List** — newest-modified first, through `os_list` so paging is free. Title is the first
  line, iOS-style; a note whose first line is empty shows a localized "New note".
- **Edit** — open, type, autosave on close and on leaving the app. No save button.
- **Delete** — a trash control in the editor with a confirmation, because deleting the thing
  you are looking at is one tap away from deleting the thing you meant to keep.

---

## 7. The thing that worries me most

**Cut with no undo.** Selecting a paragraph and mis-tapping Cut destroys it with no way
back, and autosave means the file follows a second later. Every desktop editor has undo for
exactly this reason.

A single-level undo — one snapshot of the text taken before each destructive operation — is
cheap and covers the realistic accident. It is in §8 as a decision rather than assumed,
because it is scope.

---

## 8. Decisions taken

| Question | Decision |
|---|---|
| Undo | **Single level**, snapshotted before cut and paste |
| Selection trigger | **Long press** |
| A note emptied of text | **Deleted** when the editor closes |

Undo doubles as redo: applying it swaps the snapshot with the current text, so a mis-tapped
Undo is itself undoable. It deliberately does *not* cover ordinary typing — only the
destructive operations, which is where the accident lives.

## 9. What is not verified

Two behaviours here rest on reading LVGL rather than watching it, and both are central:

- **Whether `LV_EVENT_LONG_PRESSED` reaches the textarea** at all, given it already handles
  presses to place the caret. If it does not, selection mode never opens and the trigger has
  to move to a button.
- **Whether disabling scroll actually hands the drag to selection.** The theory is that with
  `lv_obj_set_scroll_dir(..., LV_DIR_NONE)` the textarea's own selection handling wins; that
  is inference from the source, not observation.

Everything else — that a note round-trips to the card, that the newline key types a newline,
that cut leaves accented text intact — is either covered by the host tests or is ordinary
file I/O. The two items above are the ones to try first on hardware.
