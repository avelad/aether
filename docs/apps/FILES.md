# Files

**Included with Aether**

**Needs:** microSD

The folders and files on your microSD.

![Files in portrait](../images/apps/files-portrait.png)
![Files in landscape](../images/apps/files-landscape.png)

## What it does

- Searches and sorts by name, date or size.
- Creates folders, and renames, copies, moves and deletes, one file or several.
- Shows text and pictures, and opens photos in the [Gallery](GALLERY.md) and
  songs in [Music](MUSIC.md).
- Never replaces a file that already exists.

## Good to know

- The search covers the folder you are in.
- Text is shown, not edited, and only its first 16 KB.

## How it works

Files browses the microSD from its root. It shows the card's actual folders;
there are no preset locations, category shortcuts or Locations menu. Status
belongs to [ROADMAP](../ROADMAP.md#phase-2--core-apps).

## Navigation and actions

The header shows the current folder and its path. Search filters names in the
current folder; it does not build a recursive index. The single sort selector
chooses name, newest modification or size, always keeping folders first. In
landscape it shares the header so the list and preview have more height.
Folder visits preserve the parent path, search and scroll position. Ordinary
launches start at the card root.

Tapping a filename opens its content. Its More menu contains Rename, Copy,
Move and Delete. The folder's More menu contains Select items, New folder and,
when the file clipboard is populated, Paste here. Sorting is not repeated there.
Selection replaces the per-row menus with one Copy/Move/Delete action bar.
There is no Information action or duplicate Open action.

Text opens in a reading view with only the system Back and Home controls.
Landscape also has an inline text/image preview. Text reads are limited to
16 KiB and explicitly marked when truncated; an incomplete UTF-8 character is
removed at that boundary. Read failures and unsupported binary previews have
different messages. Image rows use a 24-slot, 80 px RGB565 thumbnail cache;
only mounted rows pin descriptors or request images. The shared `image_decode`
worker fits images at native drawing size and cancels obsolete requests.

JPEG/PNG files open Gallery in their actual directory. WAV/MP3 filenames open
Music directly in its now-playing view and start the selected song.
Music's catalog worker loads the containing folder and metadata; its
playlist, player, artwork and OS controls own playback. Back or Stop from that
externally opened player restores Files' folder/search/scroll context. Queue's
Back returns to the player. Home discards the external return. Files has
no audio player of its own.

## File operations and ownership

A priority-2 worker on core 1 owns listing, stat, text reads and mutations.
Complete results cross a mutex into a 10 ms LVGL timer. Separate generations
invalidate superseded requests and all results on close. Text results also
require the current preview path; workers never manipulate widgets. All cold tables, history, snapshots and pixels use
PSRAM. The file clipboard is separate from `os_clipboard`, which holds text.

`file_ops` is the pure POSIX seam for bounded path assembly, FAT-compatible new
names, copying, moving and recursive deletion. Paths have a 512-byte capacity;
they are rejected rather than silently truncated. New names cannot contain FAT
control/reserved characters or end in a space/dot. The directory walker skips
hidden entries and paths exceeding its own bound.

Copies create destinations exclusively and never replace an existing item.
They include hidden children inside a copied folder. Cancellation/read/write
failure removes the newly created partial destination, preserving the source.
Power loss can leave a partial copy on the card. Moves and renames use the
volume's no-replace rename; the host adapters reproduce that contract rather
than POSIX rename's replacement behavior. A folder cannot be moved/copied into
itself. Recursive work is bounded at 32 levels. Host symlinks are not followed
when copying or moving; deleting a link removes the link itself.

Every delete has a confirmation, including files. The question explicitly
covers folder contents. Cancellation stops further work; already deleted items
are not restored. Batches stop at their first error and report completed
**top-level items**, not an invented recursive total. Copy progress counts bytes
actually written. A collision keeps both existing source and destination and
leaves the unfinished clipboard items available. Operations can be cancelled
from the inline progress view or Back; closing the app cancels pending work.

## Verification

`bash test/host/run_file_ops.sh` checks independently written bytes, long names,
FAT-invalid names, exclusive-destination races, hidden descendants, cancellation
cleanup and symlink behavior under AddressSanitizer/UndefinedBehaviorSanitizer.
It runs again with IDF FAT's zero-timestamp `fstat` contract; the copy checks
the opened descriptor's size and the named entry's size/modification time.

`python3 test/host/run_files.py --shots /tmp/aether-files-shots` supplies isolated
card/store/settings fixtures for both panels and orientations. It drives actual
pointer taps and fields for menus, copy/collision/rename/create/delete/selection,
text truncation, Gallery/Music handoffs and return, 5,000-entry virtualization,
scroll preservation, rotation, long paths and six-language fonts. Screenshots
stay outside Git. Host checks establish behavior/layout, not P4 timings or
physical-card power-loss recovery.
