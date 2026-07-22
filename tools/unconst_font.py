#!/usr/bin/env python3
"""Make the UI text font descriptor non-const.

os_ui assigns aether_font_16.fallback at boot so the shell's LVGL symbols still
draw; lv_font_conv emits `const` for LVGL >= 8, which will not compile against
that. Run from tools/gen-fonts.sh right after generating it.
"""
import sys

path = sys.argv[1]
src = open(path, encoding="utf-8").read()
OLD = """#if LVGL_VERSION_MAJOR >= 8
const lv_font_t aether_font_16 = {
#else
lv_font_t aether_font_16 = {
#endif"""
NEW = """/* Patched after generation: deliberately NOT const -- os_ui sets .fallback at
 * boot. Re-applied by tools/unconst_font.py whenever this is regenerated. */
lv_font_t aether_font_16 = {"""
if OLD not in src:
    sys.exit("const declaration not found -- lv_font_conv output changed")
open(path, "w", encoding="utf-8").write(src.replace(OLD, NEW))
print("  patched: descriptor is non-const")
