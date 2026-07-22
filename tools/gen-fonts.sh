#!/usr/bin/env bash
#
# Regenerate the LVGL fonts under components/assets/.
#
# Until now the only record of how these were built was the "Opts:" line that
# lv_font_conv writes into the generated .c — enough to read, not enough to run,
# and it does not capture the post-generation patch. This script is the record.
#
# Usage:  tools/gen-fonts.sh            # icons only (the default)
#         tools/gen-fonts.sh --help
#
# Requires node + npm. lv_font_conv is fetched on demand via npx, pinned.
#
# ---------------------------------------------------------------------------
# THE TEXT FONT IS NOT REGENERATED HERE, ON PURPOSE.
#
# aether_font_16.c was built from "/Library/Fonts/Arial Unicode.ttf" — a
# proprietary Monotype face bundled with macOS. That means (a) the bitmaps
# embedded in a GPL-3.0 repo derive from a font we have no licence to
# redistribute, and (b) the build only reproduces on a Mac that has that file.
# Both want fixing by switching to an open face (Noto Sans, Roboto, DejaVu),
# which is a deliberate change with visual consequences — not something to do
# as a side effect of running this script. See ROADMAP B1.
# ---------------------------------------------------------------------------

set -euo pipefail

LVFC_VERSION="1.5.3"
FONT_URL="https://raw.githubusercontent.com/google/material-design-icons/master/variablefont/MaterialSymbolsOutlined%5BFILL%2CGRAD%2Copsz%2Cwght%5D.ttf"
CACHE="${TMPDIR:-/tmp}/aether-material-symbols.ttf"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_H="$ROOT/components/assets/include/aether_icons.h"

# Two sizes because LVGL fonts are fixed-size bitmaps, not scalable: 28 px fills
# the 66 px launcher tile, 20 px fits the 38 px notification badge. Rendering the
# 28 px face into the badge overflows it.
SIZES=(28 20)

# App icons. Material Symbols Outlined glyph name -> codepoint -> macro suffix.
# Codepoints come from the upstream .codepoints file; do not guess them, several
# are not what you would assume (photo is e693, not e410).
#
# Chosen deliberately so no two apps share a glyph — the old set had Files and
# Maps on the same symbol AND the same colour. See docs/ROADMAP.md B1.
GLYPHS=(
    "explore:e87a:COMPASS"
    "folder:e2c7:FILES"
    "music_note:e405:MUSIC"
    "photo:e693:GALLERY"
    "photo_camera:e412:CAMERA"
    "satellite_alt:eb3a:GPSINFO"
    "map:e55b:MAPS"
    "mic:e31d:RECORDER"
    "settings:e8b8:SETTINGS"
    "calendar_month:ebcc:CALENDAR"
    "notes:e26c:NOTES"
    "calculate:ea5f:CALC"
    "radar:f04e:REMOTEID"
    "chat:e0c9:MESH"
    "notifications:e7f5:BELL"   # fallback badge for a notification with no app icon
    "home:e9b2:HOME"            # the launcher's own descriptor; never drawn today
)

[ "${1:-}" = "--help" ] && { sed -n '2,20p' "$0"; exit 0; }

if [ ! -f "$CACHE" ]; then
    echo "Fetching Material Symbols Outlined (Apache-2.0, ~10 MB)…"
    curl -sSL -o "$CACHE" "$FONT_URL"
fi

RANGE="$(for g in "${GLYPHS[@]}"; do cp="${g#*:}"; printf '0x%s,' "${cp%%:*}"; done | sed 's/,$//')"

for size in "${SIZES[@]}"; do
    out="$ROOT/components/assets/aether_icons_${size}.c"
    echo "Generating $(basename "$out") — ${#GLYPHS[@]} glyphs at ${size} px…"
    npx --yes "lv_font_conv@$LVFC_VERSION" \
        --font "$CACHE" --size "$size" --bpp 4 --format lvgl \
        --range "$RANGE" --no-compress --no-kerning \
        --lv-font-name "aether_icons_${size}" -o "$out"

# lv_font_conv emits an LV_LVGL_H_INCLUDE_SIMPLE conditional that resolves to
# "lvgl/lvgl.h"; the managed component puts lvgl.h directly on the include path.
python3 - "$out" <<'PY'
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8").read()
old = '#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include "lvgl.h"\n#else\n#include "lvgl/lvgl.h"\n#endif'
new = ('/* Patched after generation: the managed component installs lvgl.h on the include\n'
       ' * path directly, so the LV_LVGL_H_INCLUDE_SIMPLE dance resolves to the wrong\n'
       ' * path. Re-apply this if you regenerate — see tools/gen-fonts.sh. */\n'
       '#include "lvgl.h"')
if old not in s:
    sys.exit("include block not found — lv_font_conv output changed, update this patch")
open(p, "w", encoding="utf-8").write(s.replace(old, new))
PY
done

echo "Generating $(basename "$OUT_H")…"
python3 - "$OUT_H" "${SIZES[*]}" "${GLYPHS[@]}" <<'PY'
import sys
out, sizes, entries = sys.argv[1], sys.argv[2].split(), sys.argv[3:]
externs = "\n".join("extern const lv_font_t aether_icons_%s;" % s for s in sizes)
rows = []
for e in entries:
    name, cp, macro = e.split(":")
    utf8 = "".join("\\x%02X" % b for b in chr(int(cp, 16)).encode("utf-8"))
    rows.append((macro, utf8, name, cp))
w = max(len(r[0]) for r in rows)
body = "\n".join('#define AETHER_SYM_%-*s "%s"  /* %s U+%s */'
                 % (w, m, u, n, c.upper()) for m, u, n, c in rows)
open(out, "w", encoding="utf-8").write(f"""\
/*
 * Aether app icons — a subset of Material Symbols Outlined (Apache-2.0, see
 * components/assets/LICENSE-material-symbols) baked into an LVGL font.
 *
 * LVGL's built-in symbols are far too few for our app count: the old set had
 * two apps on LV_SYMBOL_DIRECTORY with an identical colour, and three further
 * pairs sharing a glyph. Each app now gets its own.
 *
 * Two sizes: 28 px for the 66 px launcher tile, 20 px for the 38 px
 * notification badge. LVGL fonts are fixed-size bitmaps, so a size that is not
 * generated cannot be drawn.
 *
 * GENERATED by tools/gen-fonts.sh — do not edit by hand.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {{
#endif

{externs}

{body}

#ifdef __cplusplus
}}
#endif
""")
PY

echo "Done. Rebuild with: idf.py build"
