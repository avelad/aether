# Gallery

**Included with Aether**

**Needs:** microSD

The photos and pictures on the microSD.

![Gallery in portrait](../images/apps/gallery-portrait.png)
![Gallery in landscape](../images/apps/gallery-landscape.png)

## What it does

- Browses folders as a mosaic, by name or by date.
- Swipe from one picture to the next.
- Reads the QR codes in a picture.
- Shows a file's details, and deletes it after asking.

## Good to know

- JPEG and PNG only. No video, zoom, editing or albums.

## How it works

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
shared code-information flow; scanning never acts on a payload automatically.

## Work and memory ownership

One image worker on core 1, at priority 2, reads directories, deletes files,
decodes pictures and produces thumbnails. One separate QR worker scans a
bounded grayscale copy. Each has one active job; a new image replaces pending
photo/QR work rather than creating more tasks. Epochs reject results from an
older image or an app that has closed. The image worker finishes its
current job after close; a QR scan stops within a fraction of a second when its
photo leaves the screen, and after 30 s in any case. Both free their result and
exit. A fast reopen can reuse the same workers.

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
Files, Music and Maps. Gallery calls it from its own image worker; the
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
damaged or unavailable images show the load-error state. There is no
disk thumbnail cache, zoom, editing, EXIF rotation or video playback.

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
