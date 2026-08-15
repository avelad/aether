# The board's own documentation

Everything LILYGO publishes about this device:

- **Device repo** — <https://github.com/Xinyuan-LilyGO/T-Display-P4>
  Schematics, mechanical drawings, and the vendor's own examples.
- **Driver** — <https://github.com/Xinyuan-LilyGO/lilygo_device_driver>
  Vendored as a submodule at `libraries/lilygo_device_driver`.
- **Bus layer** — <https://github.com/Llgok/cpp_bus_driver>
  Vendored at `libraries/cpp_bus_driver`.
- **The vendor's own application** — <https://github.com/Xinyuan-LilyGO/lilygobox-espidf>
  Runs on the same driver. Not a dependency; read as evidence. Two bugs in this
  repo were found by reading it — see `docs/BOARD-BRINGUP.md` §5.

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
