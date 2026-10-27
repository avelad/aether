# Patches carried on vendored submodules

`libraries/*` are git submodules. A change made inside one lives only in that
working tree: it is **not** tracked by this repository, and `git submodule
update` discards it. Every such change is therefore kept here as a patch, and
this file is the list.

Apply them all after a fresh clone or a submodule bump:

```bash
# The ABSOLUTE path matters: `git -C <dir> apply` resolves the patch path
# relative to <dir>, not to where you are standing.
for p in "$PWD"/tools/patches/*.patch; do
  case "$(basename "$p")" in
    cpp_bus_driver-*)        git -C libraries/cpp_bus_driver apply "$p" ;;
    lilygo_device_driver-*)  git -C libraries/lilygo_device_driver apply "$p" ;;
    esp-video-components-*)  git -C libraries/esp-video-components apply "$p" ;;
  esac
done
```

Run it from the repository root. `git apply` refuses to apply a patch twice;
`git -C libraries/<name> diff` shows what is already in place.

| Patch | Submodule | What it is |
|---|---|---|
| `lilygo_device_driver-air-spiffs-include.patch` | `lilygo_device_driver` | **Upstream bug, one line.** `t_display_p4_air/driver.cpp` uses `SpiffsConfig` and `InitSpiffs()` without including `chip/esp32p4/spiffs.h`, the header that declares them, so the AIR target does not build from the published driver (`b1e4cea`). The T-Display-P4 driver includes it. Remove the patch when upstream adds the include. |
| `esp-video-components-stop-without-sensor.patch` | `esp-video-components` | **Upstream bug, crash.** `common_video_stop()` returns as soon as the sensor fails to acknowledge its stream-off over SCCB, *before* stopping, disabling and deleting the CSI controller. `VIDIOC_STREAMOFF` fails, `REQBUFS(0)` is refused ("stream is started"), and the CSI DMA keeps running with its interrupt on buffers the caller releases: the next open dies in that interrupt (`assert failed: csi_dma_trans_done_callback`, a load fault at null+3 in `esp_video_device_common_on_get_new_trans`, or an interrupt watchdog in `dw_gdma`). Reproduced on V1 (2026-10-02) from a spontaneous SCCB wedge and by failing that one ioctl on purpose. The patch logs the sensor's failure and stops the controller anyway. Remove it when upstream does the same. |
| `cpp_bus_driver-i2s-ring-note.patch` | `cpp_bus_driver` | **Comment only, no code.** Records why `HardwareI2s::Init()` keeps the DMA ring at `I2S_CHANNEL_DEFAULT_CONFIG`: `app_music` absorbs jitter in a 256 KB PSRAM ring, and an 8 × 480 hardware ring costs 19 KB of *internal* RAM that the camera's capture task needs. Anyone growing that number to fix a stall needs to read it first. |

## Why a comment is worth a patch file

It is the only place the measurement is written down, and the file it sits in is
the file somebody would edit. A submodule bump that moves the file
(`src/platform/esp_idf/hardware_i2s.cpp`) refuses to check out over the dirty
tree, which is the cue to re-apply the patch at the new path.
