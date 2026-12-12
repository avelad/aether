# Flipper Zero reference files

Card files written by Flipper Zero's own firmware and documentation, not by
Aether, so that `test/store/cardfmt.test.mjs` checks the page's readers
against an independent source. Both projects are GPL-3.0.

From `flipperdevices/flipperzero-firmware` at
`b5c0f5945306c3852e3d9003c35bbc7d2a6b9242`:

| File | Source |
|---|---|
| `princeton.sub`, `princeton_raw.sub`, `came.sub` | `applications/debug/unit_tests/resources/unit_tests/subghz/` |
| `Ntag215.nfc`, `Ultralight_C.nfc` | `applications/debug/unit_tests/resources/unit_tests/nfc/` |
| `classic_4k_doc_excerpt.nfc` | the Mifare Classic example in `documentation/file_formats/NfcFileFormats.md`, up to its `...` |

The infrared reference files are the vendored universal libraries in
`libraries/flipper-infrared/assets/`.
