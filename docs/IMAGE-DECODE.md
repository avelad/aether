# Shared image decoding

`components/image_decode` owns PNG and progressive-JPEG decoding for Gallery,
Files, Music and Maps.
It does not replace LVGL's global image decoder: the apps submit background
work and present decoded pixels, so decoding cannot be triggered by drawing an
encoded PNG on the UI task.

## Pixel contract

`image_decode_png()` takes bounded encoded bytes and returns an owned bitmap.
RGB565 composites transparency over a caller-selected `0xRRGGBB` background;
ARGB8888 preserves straight alpha in LVGL's B, G, R, A memory order. There is
no mutable decoder state shared between calls, and no widget/cache access.
Call it after LVGL initialization, from a background task.

The non-interlaced path uses the P4's ROM DEFLATE engine, a 32 KiB dictionary,
two scanlines and an RGBA conversion row. Bundled LodePNG parses color metadata
and converts a row; byte unfiltering supports all five filters. This avoids
full inflated and full RGBA intermediates when the output is RGB565. It checks
chunk CRCs, IDAT ordering, the zlib checksum and exact row counts, and supports
1–16-bit samples, palettes and tRNS. Adam7 uses bundled LodePNG's full-image
fallback, limited to 8-bit channels and subject to greater allocation pressure.

Inputs are capped at 4 MiB, dimensions at 65,535 per axis and decoded
RGBA-equivalent pixels at 12 MiB. Invalid/unsupported data or allocation
failure returns an empty bitmap. The host substitutes zlib; the row parser,
unfiltering and pixel conversion remain the production code.

## Files, fitting and completion

`image_decode_file()` reads a file or an embedded-image offset/length on a
worker. Clients can lower the encoded-size bound and require maximum source
dimensions. Music supplies each track's APIC offset/length, so embedded-image
reads and decoding both happen on the worker. The frame marker picks the JPEG
path. Baseline JPEG goes through the board's hardware codec and its TJPGD
fallback. Progressive JPEG (SOF2), which neither of them decodes, goes to
`image_decode_jpeg_progressive()`: stb_image's JPEG decoder
(`libraries/stb`, MIT/public domain), allocating in PSRAM, with its asserts
compiled out so a damaged file fails the decode instead of aborting. It builds
the whole coefficient image before converting colour, so its buffers come to
about w x h x 6 bytes, freed before it returns. Every JPEG path returns RGB565.

Fitting produces native-size pixels for the requested aspect-ratio box, up to
1232 px per axis. A private PPA SRM client supports RGB565 and straight
ARGB8888; the output buffer and allocation size satisfy the P4's alignment
requirement. SRM has four fractional scale bits: the IDF driver truncates a
ratio such as 80/500 to 2/16 and can return success after painting only 62 of
80 columns/rows. Hardware fits therefore require exact representable dimensions
on both axes and a tightly packed source stride. Other ratios and refused
transforms use a yielding nearest-neighbour fallback on the worker. Reductions
below 1/16 try two passes, subject to the same checks. The UI draws fitted previews
and covers at scale 256. Maps draws its tiles at its own zoom-zero presentation scale.

`image_decode_submit()` and `image_decode_cancel()` belong to the UI task.
A single priority-2 worker on core 1 processes a FIFO of at most 32 outstanding
requests; the thirty-third is rejected. Static queue state lives in PSRAM.
There is no allocation of encoded pixels in a queued request. An idle worker
exits after 200 ms, releasing its 12,288-byte stack; a later submission restarts
it. The 10 ms LVGL completion timer pauses when there are no requests.

A request can name alternates, tried in order in the same job: names inside
the path as a directory, or with `alternate_suffixes` endings appended to the
path itself (Maps reads `{z}/{x}/{y}` as `.jpg` then `.png`). When every
suffix fails, one more lookup sets `directory_absent` in the empty result if
the path's directory does not exist.

Completion runs on that timer, after the worker publishes an owned bitmap.
The callback may move it and clear the result; otherwise the service frees it.
Cancellation suppresses callbacks for queued, ready and active requests. An
active decoder finishes, discards its stale result, then processes the next
request. Unique IDs prevent a reused slot from publishing an old result.

## App responsibilities

| App | Shared path | Ownership retained by the app |
|---|---|---|
| Gallery | Synchronous PNG API on its image worker, RGB565 on white | Directory jobs, JPEG/PPA board path, virtual thumbnails, image epochs and QR analysis |
| Files | Asynchronous 80 px JPEG/PNG thumbnails and landscape stage preview, RGB565 on dark background; portrait opens Gallery | 24 cache slots pinned by mounted rows, preview descriptor and buffer, resize coalescing and close cancellation |
| Music | Asynchronous per-track APIC art fitted to the cover box, PNG ARGB8888 | Track identity, placeholder, cover descriptor and replacement cancellation |
| Maps | Asynchronous 256 × 256 card PNG tiles, RGB565 on black | LRU and viewport, pending-tile cancellation, one redraw for a batch; its own JPEG path |

Widgets and LVGL image-cache operations always remain on the UI task.
Closing a view detaches its images and frees its retained buffers; active jobs
may take longer to release their private temporary allocations.

## Verification

`python3 test/host/run_gallery.py` creates isolated cards and settings for both
shipping panels. Known-answer vectors check RGB565 mattes, BGRA straight alpha,
PNG filters, packed rows, 16-bit transparency, split IDAT and Adam7. Consumer
checks use real Files previews and live rotation, folder and APIC Music art,
complete offline Maps PNG viewports, queue bounds, UI-thread completion and
rapid close/reopen. The same harness runs under AddressSanitizer.

Device measurements and their scope live in [Gallery](apps/GALLERY.md).
Simulator layout and pixel tests do not establish P4 timing or allocation
behavior; ROM DEFLATE and PPA require the board.

`bash test/host/run_image_fit.sh` exercises the production fitter against a
PPA driver stub with the IDF 5.5.5 four-bit fractional scale contract. Known
solid RGB565/ARGB8888 frames must cover every output pixel for 500 x 500 to
80/112 px, non-square images, exact hardware ratios, two-pass reductions and
hardware rejection; a fitter that hands 500-to-80 to the PPA directly fails
at column 62. This is geometry/coverage evidence, not a hardware performance
measurement.

Measured on V1 AMOLED, on known solid-red frames: for 500 x 500 to
80 x 80, a direct PPA SRM call returns success with only 3,844 of 6,400 pixels
matching the reference, in both RGB565 and ARGB8888. The fitter produces all
6,400 expected pixels; 112 x 112 produces all 12,544, and the representable
128 x 128 to 80 x 80 case is correct on the PPA. These are bitmap coverage
checks, not loading-time or acoustic measurements.

On V1 AMOLED, an independent four-quadrant 128 × 128 RGBA PNG
decoded and fitted to 320 × 320 in 26.3 ms as RGB565 and 21.9 ms as ARGB8888.
Known red pixels and the transparent quadrant/matte were correct; both fits
completed on the PPA with zero rejected transforms. These two memory tests
exclude file I/O and do not establish album-loading latency or audio continuity.
