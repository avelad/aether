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
  `CONFIG_LILYGO_DEVICE_DRIVER_*` macros Aether uses. The shortest way to find
  out what a part is called on a board you do not have; the V2 layout in
  `docs/HARDWARE.md` §5d is checked against it.
- **The vendor's own application** — <https://github.com/Xinyuan-LilyGO/lilygobox-espidf>
  Runs on the same driver. Not a dependency; read as the reference for how the
  hardware is driven (`docs/HARDWARE.md` §5).

## Three boards, one on the desk

The driver describes T-Display-P4 **V1.0** and **V2.0** as two boards, and Aether
builds for both plus the **AIR**. V2 and the AIR have not been officially
released by LILYGO yet. The PDFs below are V1.0's; there is no V2 or AIR
schematic here, and what this repository knows about those boards comes from the
driver's `config.h` files, tabulated in `docs/HARDWARE.md` §5d and §5e.

## The schematics are copied here on purpose

| File | SHA-256 |
|---|---|
| `T-Display-P4_V1.0(H0410S001AMT001-V0)_202601061148.pdf` | `870052f17d316c69756dbf36aeb9e59666b25bdb08cdffd17bf14aea2d3c2dca` |
| `T-Display-P4_V1.0(H0405S002T002-V0)_202601061148.pdf` | `e3bfc63ab524e3fa13b5dc026390c243fdf4126571cd8fd74a81e4d11eb3fce9` |

Both from `project/` in the device repo, which LILYGO publishes under GPL-3.0
(its `LICENSE`), the license this repository carries them under.

**Copies, not links.** The files carry their revision and date in the filename,
so they do not churn: 5.2 MB paid once. They are the authoritative answer to the
questions `docs/HARDWARE.md` asks, and a copy cannot move. The checksums let the
copy be diffed against upstream at any time.

## Patches carried on these submodules

`libraries/*` are submodules, and changes made inside one are not tracked by
this repository. `tools/patches/` holds every such change as a patch file, with
a table saying what each is for, and `npm run build` applies them. Read it
before bumping a submodule: one patch keeps the camera from crashing when its
sensor stops answering.

## What the schematics have not answered yet

**V1's power-button GPIO**, which `os_power`'s long-press menu needs
(`docs/HARDWARE.md` §5c, and `os_power_button.c`). The code is written so that
only one constant changes when somebody reads it off the sheet. The driver
states GPIO 11 for V2 and the AIR; V2 moves V1's I²C pins, 3V3 enable and touch
interrupt, so that answer cannot be borrowed for V1.
