#!/usr/bin/env python3
"""Point a generated font at the right lvgl.h, and keep the build machine out of it.

lv_font_conv emits an LV_LVGL_H_INCLUDE_SIMPLE conditional that resolves to
"lvgl/lvgl.h"; the managed component installs lvgl.h on the include path
directly, so that dance lands on the wrong path.

lv_font_conv also records its command line in the "Opts:" header, with the
absolute paths it was given. Those name the machine that generated the font
(a home directory, a temporary folder), so they are rewritten relative to the
repository, and a temporary folder becomes $TMPDIR.

gen-fonts.sh runs this on every face it builds, so the two patches cannot drift.
"""
import pathlib
import re
import sys

path = pathlib.Path(sys.argv[1])
src = path.read_text(encoding="utf-8")
OLD = ('#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include "lvgl.h"\n'
       '#else\n#include "lvgl/lvgl.h"\n#endif')
NEW = ('/* Patched after generation: the managed component installs lvgl.h on the include\n'
       ' * path directly, so the LV_LVGL_H_INCLUDE_SIMPLE dance resolves to the wrong\n'
       ' * path. Re-apply this if you regenerate — see tools/gen-fonts.sh. */\n'
       '#include "lvgl.h"')
if OLD in src:
    src = src.replace(OLD, NEW)
elif NEW not in src:
    sys.exit("include block not found — lv_font_conv output changed, update this patch")

ROOT = str(pathlib.Path(__file__).resolve().parent.parent) + "/"
src = src.replace(ROOT, "")
src = re.sub(r"(/private)?/var/folders/[^ ]*?/T/+", "$TMPDIR/", src)
path.write_text(src, encoding="utf-8")
