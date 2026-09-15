# The board's own documentation

Everything LILYGO publishes about this device:

- **Device repo** — <https://github.com/Xinyuan-LilyGO/T-Display-P4>
  Schematics, mechanical drawings, and the vendor's own examples.
- **Driver** — <https://github.com/Xinyuan-LilyGO/lilygo_device_driver>
  Vendored as a submodule at `libraries/lilygo_device_driver`.
- **Bus layer** — <https://github.com/Llgok/cpp_bus_driver>
  Vendored at `libraries/cpp_bus_driver`.
- **Driver examples** — <https://github.com/Xinyuan-LilyGO/lilygo_device_driver_example>
  One small program per peripheral, each split by board with the same
  `CONFIG_LILYGO_DEVICE_DRIVER_*` macros we use. The shortest way to find out
  what a part is called on a board you do not have: it is where the V2 layout
  in `docs/BOARD-BRINGUP.md` §5d was checked.
- **The vendor's own application** — <https://github.com/Xinyuan-LilyGO/lilygobox-espidf>
  Runs on the same driver. Not a dependency; read as evidence. Two bugs in this
  repo were found by reading it — see `docs/BOARD-BRINGUP.md` §5.

## Three boards now, and only one of them is on a desk

`lilygo_device_driver` 2.3.0 split T-Display-P4 into **V1.0** and **V2.0**, and
Aether builds for both plus the **AIR**. The PDFs below are V1.0's. There is no
V2 schematic here and no V2 board; what this repository knows about that
revision comes from the driver's `device/t_display_p4/v2/config.h` and is
tabulated in `docs/BOARD-BRINGUP.md` §5d.

## The schematics are copied here on purpose

| File | SHA-256 |
|---|---|
| `T-Display-P4_V1.0(H0410S001AMT001-V0)_202601061148.pdf` | `870052f17d316c69756dbf36aeb9e59666b25bdb08cdffd17bf14aea2d3c2dca` |
| `T-Display-P4_V1.0(H0405S002T002-V0)_202601061148.pdf` | `e3bfc63ab524e3fa13b5dc026390c243fdf4126571cd8fd74a81e4d11eb3fce9` |

Both from `project/` in the device repo, at `main` on 2026-08-15.

**Why copies and not links**, since 5.2 MB of binary in a 52 MB repo is not
free: these files have their revision and their date in the filename, so they
will not churn — the cost is paid exactly once and never again. And they are the
only authoritative answer to questions that block design decisions in
`docs/BOARD-BRINGUP.md`. A link that has moved during bring-up is worse than
five megabytes.

The checksums above are what makes the copy honest: it can be diffed against
upstream at any time.

## Patches carried on these submodules

`libraries/*` are submodules, and changes made inside one are not tracked by
this repository. `tools/patches/` holds every such change as a patch file, with
a table saying what each is for. Read it before bumping a submodule — one of
them is the reason the camera is detected at all, and at 2.3.0 another is the
reason the AIR target compiles.

## What is still unanswered, and where to look

`docs/BOARD-BRINGUP.md` §1 asks whether the SKY13453 antenna switch forces LoRa
and the co-processor to share a path. **These PDFs should answer it and this
repo does not yet claim they do.** A text search finds the switch's control
signal (`VCTL`) but the net labels in these drawings are placed graphically, so
the answer needs a person reading the RF page at zoom rather than a grep — and
guessing from a low-resolution render is exactly how a wrong answer gets written
down as a fact.

The same goes for the power button's GPIO, which `os_power`'s long-press menu
needs (`docs/BOARD-BRINGUP.md`, and `os_power_button.c`). The code is written so
that only one constant changes when somebody reads it off the sheet.

The 2.3.0 driver states that pin for **V2** — GPIO 11 — and still says nothing
about V1, which is the board these PDFs describe. V2 moved the I²C pins, the
3V3 enable and the touch interrupt, so its answer cannot be borrowed. The
question above is still V1's question.
