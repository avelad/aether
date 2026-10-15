# Music

Music plays WAV and MP3 from the card. Sound requires the V1's ES8311;
V2/AIR share the UI but do not have this playback path. Status lives in
[ROADMAP](../ROADMAP.md#phase-2--core-apps).

## Screens and navigation

The catalog starts in `/sdcard/Music`, falling back to the card root. Folders
have a neutral folder icon. Songs show their own embedded APIC cover, title and
artist; an untagged song keeps its filename, and missing artwork uses a note.
A neighboring `cover.jpg`/`cover.png` is never assigned to a song. The catalog
uses one column in portrait and two in landscape, with virtual 112 px rows.

The system Back beside Home is the only Back control. Folder visits preserve
the parent path and scroll position. Back from the player reveals that same
catalog; Back from Queue reveals the player. Closing and reopening Music starts
at the opening folder. The folder title and item counts are passive labels.
Dragging a row cannot play it, including when a short list cannot scroll.

The player occupies the whole app canvas in either orientation. Portrait has
a large square cover; landscape keeps a sharp 112 px cover beside the title.
Controls are round: 96 px previous/next and secondary actions, with a 128 px
play/pause button. Queue and Stop remain visible at the top. Stop ends playback,
returns to the catalog and removes its bottom mini-player. That mini-player has
its own cover, title/artist and play/pause; tapping its text opens the player.
Seek, shuffle and repeat remain directly accessible. System volume stays in
the control center. There is no file-information or containing-folder menu.
The lock-screen and control-center bars keep unavailable Previous/Next actions
visible, dimmed and disabled, preserving transport positions. They update in
place when the queue advances or its repeat mode changes. A disabled tap does
not change the song or open Music.
Their shared card shows the song's embedded artwork (or a note), elapsed and
remaining time, a progress track, 96 px round Previous/Next controls and a
112 px Play/Pause control. Stop is a 64 px icon-only circle inside a 96 px
target at the upper right of the metadata header. Landscape keeps the header,
progress and centered transport on separate rows in a 287 px card; PIN metadata
uses a smaller cover/text without shrinking the transport. The control center
keeps the original full-width brightness and volume sliders, in that order,
above the music card. With media in landscape, the shade fills the screen and
reduces only its grip's spare padding so all controls fit.
The lock screen uses the full width without a PIN and keeps the keypad beside
the card with a PIN. Notification cards scroll in the space left above the
player, preserving access to the keypad and partial PIN through rotation.
Without a PIN, the time and date stay centered on separate lines at the top
in portrait, and in the free space above previews and the player in landscape.
With a PIN, the time and date also remain stacked and centered above the
player, including the left column in landscape.
In landscape with media, the prompt and PIN dots sit directly above the
112 px keypad; error feedback temporarily uses that whole header. Without
media, both the lock screen and control center retain their original layout;
Stop restores those layouts immediately.
Player, mini-player and system-card titles/artists reuse Home's circular-scroll helper:
text that fits remains still; overflowing text scrolls after the same pause.

## Work and allocation ownership

A single priority-2 worker on core 1 owns directory/stat/ID3 reads. Complete
catalog snapshots cross a mutex into an LVGL timer; an epoch invalidates late
results after navigation or closing. The metadata memo is worker-owned, keyed
by path, size and modification time, and capped at 4,096 tracks in PSRAM.
Catalog tables grow in PSRAM; the player's separate snapshot keeps playback
independent of the folder being browsed.

The shared `image_decode` worker reads and fits embedded JPEG/PNG artwork.
Its existing hardware JPEG/PPA paths and software fallbacks remain in use.
Images are drawn at native size; there is no LVGL image scaling. PNG alpha is
retained. The canvas tint samples one pixel rather than blurring a full frame
on LVGL. Unsupported JPEG hardware dimensions still take the software path.

There are 48 LRU thumbnail slots at 80 px, about 1.23 MB for fully populated
ARGB8888 pixels before alignment. Bound widgets pin their descriptors; deleting
a binding cancels an unneeded pending request. The key includes the song path,
file size, modification time and APIC range. Queue saturation retries later;
missing/corrupt art and cache pressure leave a note. Player art has a separate
single fitted bitmap and cancels obsolete requests on rotation/track change.
All pixels and the fixed history/cache metadata live in PSRAM.
System cards own their fitted artwork separately, through the same worker;
track changes/rotation cancel obsolete requests and release pixels after
detaching the LVGL image. Closed cards retain no decoded artwork. Progress is
published by the existing 250 ms LVGL playback timer, with unchanged labels
left alone so their circular animation is not restarted.

Decoder, PCM ring, writer priority and codec ownership are unchanged. UI timers
publish track transitions to the OS now-playing service; no high-priority timer
waits for the UI lock.

## Verification

`python3 test/host/run_music.py --shots /tmp/aether-music-shots` uses an isolated
card, store and NVS. It checks known per-song APIC colors in one mixed folder,
filename fallback, long-title clipping, missing artwork despite a folder PNG, physical label taps,
folder/scroll history, Queue, Stop, mini-player, system transport boundaries and
repeat modes, automatic advances, live rotation, short-list drag
suppression, 5,000-track virtualization/direct jumps, cancellation and six
language fonts. It runs portrait and landscape on both TFT and AMOLED. The
shared decoder suite also checks embedded PNG alpha. Captures stay outside Git.
System-card checks also cover known artwork changes and missing-art fallback,
known elapsed/remaining times, small Stop taps, circular geometry, all PIN keys
with three notification groups, partial PIN rotation and all six language fonts.
The follow-up layout pass compares 12 native no-media captures against the
original `044a4dd` UI: both panels/orientations, lock with/without PIN and
control center. All 12 are pixel-identical. Media tests check the original
full-width 52 px slider rows above the card, immediate original-layout restore
on Stop, the PIN header above its keypad and single-line error feedback in all
six languages. Volume-key checks exercise the landscape media card as well.
The portrait clock refinement compares all 16 panel/orientation/media/PIN
combinations against `f08975e` with native captures: the 14 unaffected
combinations remain pixel-identical. Clock layout checks cover notification
previews and removal, and live rotation while the player remains visible.
The 2026-10-15 revision passes Music, lock and volume simulator suites on both
panels. An additional `--test-ring` run fails its alarm-over-timer takeover;
the unchanged `044a4dd` baseline reproduces the same failure, so that suite is
not counted as passing for this revision.

### V1 measurements, 2026-10-15

The connected V1 has the 568 × 1232 AMOLED panel and keyboard. The comparison
uses the same real card and the 12 MP3 files in `2000 - El Viaje de Copperpot`,
starting with a fresh metadata cache after boot. These are individual measured
runs, not an FPS benchmark or a claim about every card.

| Opening the folder in landscape | Previous UI | New UI |
|---|---:|---:|
| Synchronous click handler | 468.5 ms | 2.8 ms |
| Longest UI pass, including deferred refresh | 542.6 ms | 105.3 ms |
| UI samples in the capture | 1,084 | 1,133 |
| Passes over 33 ms | 1 | 2 |

The new catalog labels became available after 584 ms (20 ms observation timer).
Total card/tag loading remains asynchronous; the improvement is the shorter UI
stall, not a faster card. These tracks contain 500 × 500 JPEGs that the hardware
codec rejects, so their thumbnails exercise the software fallback. Physical TFT,
V2/AIR performance and libraries of 5,000 real files on the device are unmeasured.

Two further playback windows exercised Queue/Back and both rotations, then a
cold Braveheart folder, thumbnail decoding and a physical pointer drag. The
writer completed 2,687 calls / 11,005,952 PCM bytes with zero ring-empty polls
and zero short returns from `board_audio_play_write()`; its longest call was
25.6 ms. These counters cover the app-to-codec handoff, not an acoustic capture
or a raw I2S DMA underrun counter. The playlist stayed on the original song
while browsing the other folder. Settled free memory was about 115 KB internal
and 20.7–20.9 MB PSRAM with the temporary measurement firmware.

The probes stored samples in PSRAM, ran UI actions from an LVGL timer, and
printed from a priority-2 task. They were removed before the final V1 build.
