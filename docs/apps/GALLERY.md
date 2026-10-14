# Gallery

Gallery browses JPEG and PNG files on the microSD. Availability belongs to the
shell's `needs_sd` gate; the app has no separate missing-card screen or string.
Status and board verification live in [ROADMAP](../ROADMAP.md#phase-2--core-apps).

## Browsing and viewing

The initial folder is `/sdcard/DCIM`, or the card root when DCIM is absent.
The folder menu provides Camera and microSD shortcuts; folder tiles open their
children and Back moves to the parent. Files and Camera can open an image in
its actual directory, including nested folders. Hidden files are skipped.

The mosaic uses two columns in portrait and five in landscape. Its rows are
virtualized through `os_list`; only thumbnails intersecting the visible
viewport are requested. Folder covers use the first directly contained image,
without building a recursive index. Files sort by name or modification time,
with folders first. Captions retain the actual filenames.

The viewer contains a fixed image stage and up to three adjacent thumbnails.
They sit below the picture in portrait and beside it in landscape. Controls
have 96 px targets; More contains Information and a confirmed Delete action.
Information shows the name, directory, format, original pixel dimensions and
file size. Deleting runs on the file worker and returns to the updated folder.

A horizontal drag of at least 72 px changes one picture on release, with wrap
at either end. The horizontal displacement must exceed 1.5 times the vertical
displacement. The image stage keeps vertical gestures from opening the shell's
notification shade. The shell's Back and Home controls retain their meaning.
Rotation schedules reconstruction outside `SIZE_CHANGED`, then requests a
bitmap fitted to the new stage.

The QR control is hidden during analysis and after a negative result. It is
shown only for a detected code belonging to the current image. Selecting another
image immediately hides it and invalidates old results. Tapping it opens the
existing code-information flow; scanning never acts on a payload automatically.

## Work and memory ownership

One image worker on core 1, at priority 2, reads directories, deletes files,
decodes pictures and produces thumbnails. One separate QR worker scans a
bounded grayscale copy. Each has one active job; a new image replaces pending
photo/QR work rather than creating more tasks. Epochs reject results from an
older image or an app that has closed. Workers finish their current job after
close, free its result, and exit. A fast reopen can reuse the same workers.

The UI task owns widgets, descriptors and LVGL image-cache operations. It draws
native-size RGB565 bitmaps, never encoded files or scaled image widgets. The
24-slot thumbnail cache is capped at 240 × 240 pixels per slot (under 2.64 MiB
of pixels), independent of folder size. Offscreen and covered thumbnails are
unbound before their slots can be reused. Directory metadata still grows with
the number of entries and is stored in PSRAM. Large static queue/result state
also resides in PSRAM; task stacks retain the IDF byte-based sizes.

JPEG decoding uses `board_jpeg_decode_rgb565()`. Fitting uses `board_ppa_fit()`
with 128-byte-aligned output and allocation size. Reductions beyond the PPA's
1/16 minimum use two passes; refused transforms use a yielding CPU fallback on
the worker. Closing the viewer releases its fitted bitmap.

PNG decoding belongs to the common `image_decode` component, also used by
Files, Music and Maps. Gallery calls it from its existing image worker; the
other three apps use its bounded asynchronous file queue. App-specific
thumbnails, QR scanning and gallery navigation remain in Gallery.

Non-interlaced PNGs inflate through the P4's ROM DEFLATE engine into a 32 KiB
dictionary. Two scanlines and one RGBA conversion row feed the final RGB565
buffer. Header, palette and color conversion use the bundled LodePNG, while
the five byte filters follow [PNG section 9](https://www.w3.org/TR/png-3/#9Filters).
This avoids retaining a complete inflated image and another full RGBA image at
the same time. The streaming path handles 1–16-bit samples, palette/tRNS and
multiple IDAT chunks, checking CRCs, the zlib checksum and exact row counts.
Adam7 PNGs use bundled LodePNG's full-image fallback; that path supports up to
8-bit channels and can still fail under allocation pressure.

Transparency is composited onto white once, so transparent black QR exports
remain readable. A bounded grayscale image preserves the aspect ratio and adds
a 16 px white border for cropped codes. Large pictures are reduced by the PPA
before grayscale conversion; a bounded box-filter fallback handles allocation
pressure. The scanner receives at most 230,400 source pixels, at most 960 on
either axis, plus padding; the axis cap also bounds very narrow panoramas.

Encoded files are limited to 4 MiB. Dimension checks limit JPEG RGB565 or PNG
RGBA-equivalent pixel size to 12 MiB before decoding. These are allocation
limits, not a guarantee that every file within them will decode. Unsupported,
damaged or unavailable images show the existing load-error state. There is no
disk thumbnail cache, zoom, editing, EXIF rotation or video playback.

## Measurements: V1 AMOLED, 2026-10-14

The comparison used the same three generated files on the same mounted card:
1280 × 720 JPEG (61,243 bytes), 1480 × 1480 RGBA PNG (64,067 bytes) and a
248 × 248 transparent QR PNG (960 bytes). Bluetooth/Wi-Fi observation and
Meshtastic remained enabled, with 1,024 nodes and 300 messages restored.

A temporary probe stored durations around each `lv_timer_handler()` pass and
its after-refresh callback. It excluded task sleep; sorting and UART printing
ran on a separate priority-2 task. Thus these are UI-pass durations, **not FPS
or end-to-end image loading times**. Opens returned to Home and reopened the
same file; the asynchronous implementation's opening callback only queues work.
Visible native RGB565 descriptors and QR actions were checked after completion.

This comparison measured the streaming Gallery implementation before its PNG
decoder was extracted into `image_decode`. The shared implementation was then
checked separately on V1 with known RGB565/ARGB8888 pixels and successful PPA
fits; see [Shared image decoding](../IMAGE-DECODE.md). The four-app integration
does not have a separate end-to-end hardware timing comparison.

| Fixture / orientation | Opens | Previous maximum UI pass | New maximum UI pass | New p99 |
|---|---:|---:|---:|---:|
| JPEG / portrait | 5 | 481.2 ms | 117.7 ms | 2.0 ms |
| JPEG / landscape | 3 | 468.8 ms | 230.4 ms | 1.7 ms |
| Transparent QR PNG / portrait | 3 | 326.4 ms | 117.5 ms | 1.6 ms |
| Large RGBA PNG / portrait | 3 | failed to display | 118.0 ms | 2.2 ms |

The large PNG previously failed with LodePNG allocation error 83 on this V1.
Its new fitted bitmap was present in both orientations. The slow-pass count
can rise because placeholders and completed images draw in separate passes;
the benefit measured here is the shorter largest interruption.

After four rapid large-PNG open/close cycles, settled Home had 21,517,688 bytes
of free PSRAM, versus 21,517,692 before the cycles. An immediate close still
showed the worker's in-flight allocation; the subsequent settled reading
confirmed its release. The old viewer retained about 918 KiB after closing.
Hardware pointer input also confirmed left/right navigation, QR disappearance
and rediscovery, and isolation of vertical drags. The probe and its three
generated card files were removed before the final firmware build.

These results establish V1/AMOLED behavior. Both TFT/AMOLED layouts and both
orientations are exercised in the simulator. Physical TFT timing, V2/AIR,
audio continuity and sustained frame rate were not measured in this run.

## Regression checks

`python3 test/host/run_gallery.py --shots /tmp/aether-gallery-shots` creates
isolated cards, store and NVS for both panels. It drives real pointer events,
workers and modals, including 5,000 images, live rotation, six-language fonts,
delete/cancel and rapid close/reopen. Independent PNG pixel vectors cover every
filter, split IDAT, palette alpha, one-bit row padding, 16-bit transparency and
damaged input. The host substitutes zlib for ROM DEFLATE. `test/ui/run.sh`
includes this check and retains a reviewed JPEG viewer pixel reference.

The same runner exercises the shared queue and the real Files, Music and Maps
consumers: native previews after rotation, folder/APIC art with straight alpha,
offline PNG tiles, bounded requests and cancellation on close. See
[Shared image decoding](../IMAGE-DECODE.md) for the common contract.
