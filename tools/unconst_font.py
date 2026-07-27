#!/usr/bin/env python3
"""Make a generated font descriptor non-const.

os_ui assigns `.fallback` on our faces at boot: aether_font_16 gets Montserrat
for the LVGL symbol glyphs, and aether_display_48 gets aether_font_16, so a big
readout that grows an unexpected character degrades to small-but-legible instead
of an empty box. lv_font_conv emits `const` for LVGL >= 8, which will not
compile against that.

The font name comes from the filename, so this works for any face rather than
only the one it was first written for. Run from tools/gen-fonts.sh right after
generating.
"""
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
name = path.stem
src = path.read_text(encoding="utf-8")
OLD = f"""#if LVGL_VERSION_MAJOR >= 8
const lv_font_t {name} = {{
#else
lv_font_t {name} = {{
#endif"""
NEW = f"""/* Patched after generation: deliberately NOT const -- os_ui sets .fallback at
 * boot. Re-applied by tools/unconst_font.py whenever this is regenerated. */
lv_font_t {name} = {{"""
if OLD not in src:
    sys.exit(f"const declaration for {name} not found -- lv_font_conv output changed")
path.write_text(src.replace(OLD, NEW), encoding="utf-8")
print("  patched: descriptor is non-const")
