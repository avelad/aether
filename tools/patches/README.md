# Patches carried on vendored submodules

`libraries/*` are git submodules. Anything changed inside one lives only in that
working tree: it is **not** tracked by this repository, and `git submodule
update` throws it away without a word. So every such change is also kept here as
a patch, and this file is the list.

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

Run it from the repository root. Each patch is idempotent only in the sense
that `git apply` refuses to apply one twice — check `git -C libraries/<name>
diff` if you are unsure what is already in place.

| Patch | Submodule | What it is |
|---|---|---|
| `lilygo_device_driver-air-spiffs-include.patch` | `lilygo_device_driver` | **Upstream bug, one line.** At 2.3.0 `t_display_p4_air/driver.cpp` uses `SpiffsConfig` and `InitSpiffs()` without including `chip/esp32p4/spiffs.h` — the header the 2.3.0 reorganisation moved them into. The T-Display-P4 driver includes it; the AIR one was not recompiled after the move, so **the AIR target does not build at 2.3.0 as published**. Still needed at `b1e4cea` (2026-09-28). Drop this patch when upstream fixes it. |
| `esp-video-components-stop-without-sensor.patch` | `esp-video-components` | **Upstream bug, crash.** `common_video_stop()` returned as soon as the sensor failed to acknowledge its stream-off over SCCB -- *before* stopping, disabling and deleting the CSI controller. `VIDIOC_STREAMOFF` failed, `REQBUFS(0)` was refused ("stream is started"), and the CSI DMA kept running with its interrupt on buffers the caller then let go: the next open died in that interrupt (`assert failed: csi_dma_trans_done_callback`, a load fault at null+3 in `esp_video_device_common_on_get_new_trans`, or an interrupt watchdog in `dw_gdma`). Measured on V1 (2026-10-02), from a spontaneous SCCB wedge and again by failing that one ioctl on purpose. The patch logs the sensor's failure and stops the controller anyway. Drop it when upstream does the same. |
| `cpp_bus_driver-i2s-ring-note.patch` | `cpp_bus_driver` | **Comment only, no code.** Records why `HardwareI2s::Init()` leaves the DMA ring at `I2S_CHANNEL_DEFAULT_CONFIG` instead of the 8 × 480 it once had: `app_music` moved the jitter budget to a 256 KB PSRAM ring, and the enlarged hardware ring was costing 19 KB of *internal* RAM that the camera's capture task then could not find. The next person to "fix" a stall by growing this number needs to read that first. |

## Why a comment is worth a patch file

Because it is the only place the measurement is written down, and the file it
sits in is the file somebody would edit. It has already survived one upstream
move — 2.3.0 relocated `src/bus/i2s/hardware_i2s.cpp` to
`src/platform/esp_idf/hardware_i2s.cpp` — and it was found again only because
the bump refused to check out over a dirty tree. That warning is not guaranteed.

## Dropped

- `esp-video-components-ov2710-alt-addr.patch` (2026-10-01). It registered a
  second OV2710 detect at `0x30` on the reading that nothing answered at
  `0x36`. Measured on V1 under the OV2710 rail profile, the sensor reads PID
  `0x2710` at `0x36` and nothing is at `0x30` -- and the extra entry was worse
  than dead: every absent address esp_video tries leaves the I2C master
  misreporting the next read (see `sdkconfig.defaults.t_display_p4`).
