#!/usr/bin/env python3
"""Point a generated font at the right lvgl.h.

lv_font_conv emits an LV_LVGL_H_INCLUDE_SIMPLE conditional that resolves to
"lvgl/lvgl.h"; the managed component installs lvgl.h on the include path
directly, so that dance lands on the wrong path.

gen-fonts.sh applies this inline for the faces it builds through its gen_font
helper. The UI face is built from two source fonts and so is spelled out
separately — this file is the same patch, factored out so the two cannot drift.
"""
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")
OLD = ('#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include "lvgl.h"\n'
       '#else\n#include "lvgl/lvgl.h"\n#endif')
NEW = ('/* Patched after generation: the managed component installs lvgl.h on the include\n'
       ' * path directly, so the LV_LVGL_H_INCLUDE_SIMPLE dance resolves to the wrong\n'
       ' * path. Re-apply this if you regenerate — see tools/gen-fonts.sh. */\n'
       '#include "lvgl.h"')
if OLD not in src:
    sys.exit("include block not found — lv_font_conv output changed, update this patch")
path.write_text(src.replace(OLD, NEW), encoding="utf-8")
