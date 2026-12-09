# Patches carried on vendored submodules

`libraries/*` are git submodules. A change made inside one lives only in that
working tree: it is **not** tracked by this repository, and `git submodule
update` discards it. Every such change is therefore kept here as a patch, and
this file is the list.

`npm run build` applies them before it builds (`tools/buildsys/patches.mjs`),
so a fresh clone, CI and every release build compile the patched trees. To
apply them without building, from the repository root:

```bash
node tools/buildsys/patches.mjs
```

A patch names its submodule by prefix, `<submodule>-<what>.patch`. One that is
already in place (it applies in reverse) is left alone; one that applies
neither way stops the build, which after a submodule bump is the cue to re-make
it against the new tree. `git -C libraries/<name> diff` shows what is in place.

| Patch | Submodule | What it is |
|---|---|---|
| `esp-video-components-stop-without-sensor.patch` | `esp-video-components` | **Upstream bug, crash.** `common_video_stop()` returns as soon as the sensor fails to acknowledge its stream-off over SCCB, *before* stopping, disabling and deleting the CSI controller. `VIDIOC_STREAMOFF` fails, `REQBUFS(0)` is refused ("stream is started"), and the CSI DMA keeps running with its interrupt on buffers the caller releases: the next open dies in that interrupt (`assert failed: csi_dma_trans_done_callback`, a load fault at null+3 in `esp_video_device_common_on_get_new_trans`, or an interrupt watchdog in `dw_gdma`). Reproduced on V1 from a spontaneous SCCB wedge and by failing that one ioctl on purpose. The patch logs the sensor's failure and stops the controller anyway. Remove it when upstream does the same. |
| `cpp_bus_driver-i2s-ring-note.patch` | `cpp_bus_driver` | **Comment only, no code.** Records why `HardwareI2s::Init()` keeps the DMA ring at `I2S_CHANNEL_DEFAULT_CONFIG`: `app_music` absorbs jitter in a 256 KB PSRAM ring, and an 8 × 480 hardware ring costs 19 KB of *internal* RAM that the camera's capture task needs. Anyone growing that number to fix a stall needs to read it first. |

## Why a comment is worth a patch file

It is the only place the measurement is written down, and the file it sits in is
the file somebody would edit. A submodule bump that moves the file
(`src/platform/esp_idf/hardware_i2s.cpp`) refuses to check out over the dirty
tree, which is the cue to re-apply the patch at the new path.
