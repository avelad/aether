# Music

**Included with Aether**

**Needs:** microSD

Plays the music on your microSD, also while you use other apps.

![Music in portrait](../images/apps/music-portrait.png)
![Music in landscape](../images/apps/music-landscape.png)

## What it does

- MP3 and WAV, with title, artist and cover.
- Browses by folder, with a queue, shuffle and repeat.
- Shows a small player across the system and on the lock screen.

## Good to know

- No FLAC, AAC or OGG, playlist files, streaming or Bluetooth speakers.

## How it works

Music plays WAV and MP3 from the card, through the V1's ES8311 or the
ES8389 (V2) / ES8390 (AIR); the V2/AIR path is unverified on hardware. Status lives in
[ROADMAP](../ROADMAP.md#phase-2--core-apps).

## Screens and navigation

The catalog starts in `/sdcard/Music`, falling back to the card root. Folders
have a neutral folder icon. Songs show their own embedded APIC cover, title and
artist; an untagged song keeps its filename, and missing artwork uses a note.
A neighboring `cover.jpg`/`cover.png` is never assigned to a song. The catalog
uses one column in portrait and two in landscape, with virtual 112 px rows.
Folder names stay vertically centered beside their icon when they wrap to two lines.

The system Back beside Home is the only Back control. Folder visits preserve
the parent path and scroll position. Back from the player reveals that same
catalog; Back from Queue reveals the player. Closing and reopening Music starts
at the opening folder. The folder title and item counts are passive labels.
Dragging a row cannot play it, including when a short list cannot scroll.

The player occupies the whole app canvas in either orientation. Portrait has
a large square cover; landscape keeps a sharp 112 px cover beside the title.
Controls are round: 96 px previous/next and secondary actions, with a 128 px
play/pause button. Queue and Stop are centered icons without captions at the
top. Stop ends playback, returns to the catalog and removes its bottom
mini-player. That mini-player has its own cover, title/artist and play/pause;
tapping its text opens the player.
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
progress and centered transport on separate rows in a 287 px card. The control
center uses compact metadata without shrinking the transport. The control center
keeps full-width brightness and volume sliders, in that order,
above the music card. With media in landscape, the shade fills the screen and
reduces only its grip's spare padding so all controls fit.
The lock screen always shows the full-width music card in its information
phase. Its clock stays centered at the top in portrait and in the free space
above previews/player in landscape, regardless of whether a PIN is configured.
The upward unlock gesture opens a separate keypad if needed; that page hides
clock, notifications and music controls while playback continues. Back restores
the player and clears the PIN attempt. Sleep discards the attempt/error and
wake always returns to the information screen. Notification privacy still
follows the configured PIN. Stop restores the no-media information layout
in both the lock screen and the control center.
Catalog, queue, player, mini-player and system-card titles/artists use Home's
circular-scroll helper: each is one line, text that fits remains still, and
overflowing text scrolls after the same pause, so a long title never wraps
into the artist line under it.
The player reserves the font's full 40 px line height for its title, preventing
LVGL from starting a vertical circular animation on a short song name.

## Work and allocation ownership

A single priority-2 worker on core 1 owns directory/stat/ID3 reads. Complete
catalog snapshots cross a mutex into an LVGL timer; an epoch invalidates late
results after navigation or closing. The metadata memo is worker-owned, keyed
by path, size and modification time, and capped at 4,096 tracks in PSRAM.
Catalog tables grow in PSRAM; the player's separate snapshot keeps playback
independent of the folder being browsed.

The shared `image_decode` worker reads and fits embedded JPEG/PNG artwork of
up to 2 MiB encoded. Baseline JPEG goes to the hardware decoder; progressive
JPEG, which neither the hardware nor TJPGD decodes and which most store-bought
covers are, goes to stb_image in software (`libraries/stb`). Fitting uses the
PPA, with a software fallback. Measured on V1 from the image worker, decode
plus fit to an 80 px thumbnail: 0.29 s for a 500 x 500 baseline JPEG, 0.48-0.70 s
for an 800 x 800 progressive one, 1.84 s for 1400 x 1400 progressive and 2.14 s
for a 1.26 MB 1000 x 1000 PNG. A progressive decode's buffers (coefficients
plus RGB888) come to about w x h x 6 bytes of PSRAM, 3.8 MB at 800 x 800,
freed before it returns.
Images are drawn at native size; there is no LVGL image scaling. PNG alpha is
retained. The canvas tint samples one pixel rather than blurring a full frame
on LVGL. JPEG dimensions the hardware decoder refuses take the software path.
The PPA is used only when its 1/16 scale steps produce the exact fitted
dimensions. Other sizes use the yielding software fit on the image worker;
they never publish a partially painted bitmap as a complete cover. This applies
to catalog, player, queue and system-card artwork.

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
published by the 250 ms LVGL playback timer, with unchanged labels
left alone so their circular animation is not restarted.

UI timers publish track transitions to the OS now-playing service; no
high-priority timer waits for the UI lock.

## Verification

`python3 test/host/run_music.py --shots /tmp/aether-music-shots` uses an isolated
card, store and NVS. It checks known per-song APIC colors in one mixed folder,
filename fallback, long-title clipping, missing artwork despite a folder PNG, physical label taps,
folder/scroll history, Queue, Stop, mini-player, system transport boundaries and
repeat modes, automatic advances, live rotation, short-list drag
suppression, 5,000-track virtualization/direct jumps, cancellation and six
language fonts. It runs portrait and landscape on both TFT and AMOLED. The
shared decoder suite also checks embedded PNG alpha. Captures stay outside Git.
Regression checks exercise fitting titles after the marquee delay, horizontal
motion for long titles, icon-only Queue/Stop taps and JPEG artwork edges in
catalog, player and queue. The JPEG fixtures include 500 x 435 and 512 x 512
baseline sources and an 800 x 800 progressive one. `bash test/host/run_image_fit.sh` runs the production fitter against
the ESP-IDF 5.5.5 scale quantization contract, with independent solid-color
coverage expectations for both pixel formats, two-pass reductions and a
rejected hardware operation. AddressSanitizer and UBSan are enabled.
System-card checks cover known artwork changes and missing-art fallback,
known elapsed/remaining times, small Stop taps, circular geometry, transport
boundaries and the full-width sliders. Lock tests cover a real swipe
into the PIN page, direct touch and physical entry, Back, rotation between
phases, notification privacy/arrivals, partial attempts, incorrect PIN feedback,
and both touch and programmatic wake after screen-off. Media keeps playing
through PIN entry/cancellation. Both phases receive six-language font checks.

Native captures cover 24 panel/orientation/media/PIN/phase combinations. The
PIN page is pixel-identical with/without media in all four panel/orientation
pairs, and the eight no-PIN information views match the approved layouts.
Captures and design mockups stay outside the repository. Music, lock,
volume and timer/alarm simulator suites pass on TFT and AMOLED. Notification
LED checks also pass on V1/V2 (both panels) and AIR (TFT), including PIN entry
and acknowledgment only after a completed unlock.

### V1 measurements

A V1 with the 568 × 1232 AMOLED panel and keyboard, a real card and a folder of
12 MP3 files, starting with a fresh metadata cache after boot. These are
individual measured runs, not an FPS benchmark or a claim about every card.

| Opening the folder in landscape | Measured |
|---|---:|
| Synchronous click handler | 2.8 ms |
| Longest UI pass, including deferred refresh | 105.3 ms |
| UI samples in the capture | 1,133 |
| Passes over 33 ms | 2 |

The catalog labels are available after 584 ms (20 ms observation timer). Card
and tag loading are asynchronous: the UI task is never held for the card. These tracks contain 500 × 500 JPEGs that the hardware
codec rejects, so their thumbnails exercise the software fallback. Physical TFT,
V2/AIR performance and libraries of 5,000 real files on the device are unmeasured.

Two further playback windows exercised Queue/Back and both rotations, then a
cold Braveheart folder, thumbnail decoding and a physical pointer drag. The
writer completed 2,687 calls / 11,005,952 PCM bytes with zero ring-empty polls
and zero short returns from `board_audio_play_write()`; its longest call was
25.6 ms. These counters cover the app-to-codec handoff, not an acoustic capture
or a raw I2S DMA underrun counter. The playlist stayed on the original song
while browsing the other folder. Settled free memory was about 115 KB internal
and 20.7–20.9 MB PSRAM. The measurement stored samples in PSRAM, ran UI actions
from an LVGL timer, and printed from a priority-2 task.
