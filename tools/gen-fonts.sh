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
# The UI text font is generated here too, from the Roboto checked in beside it.
# It used to come from "/Library/Fonts/Arial Unicode.ttf", a proprietary Monotype
# face bundled with macOS: the bitmaps in this GPL-3.0 repo derived from a font
# nobody had licence to redistribute, and the build only reproduced on a Mac that
# happened to have that file. Both fixed.
#
# Roboto was chosen by measurement rather than taste: at 16 px it is 0.9%
# NARROWER than the Arial it replaces, so nothing that fitted before can
# overflow now. DejaVu -- the other candidate, already in the tree -- measured
# 11% wider, and 14% on the German compounds, which are our tightest strings.

set -euo pipefail

LVFC_VERSION="1.5.3"
FONT_URL="https://raw.githubusercontent.com/google/material-design-icons/master/variablefont/MaterialSymbolsOutlined%5BFILL%2CGRAD%2Copsz%2Cwght%5D.ttf"
CACHE="${TMPDIR:-/tmp}/aether-material-symbols.ttf"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_H="$ROOT/components/assets/include/aether_icons.h"

# Two sizes because LVGL fonts are fixed-size bitmaps, not scalable: 28 px fills
# the 66 px launcher tile, 20 px fits the 38 px notification badge. Rendering the
# 28 px face into the badge overflows it.
SIZES=(40 28 20)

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
    "contacts:e0ba:CONTACTS"   # address book — one codepoint, no alias to pick from
    "calculate:ea5f:CALC"
    "radar:f04e:REMOTEID"
    "connecting_airports:e7c9:ADSB"   # ADS-B: two aircraft; airplanemode_active is airplane mode
    "ssid_chart:eb66:SPECTRUM"   # 2.4 GHz scan. Verified present in the shipped
                                 # TTF before use, per APP-PATTERN "Adding a glyph".
    "radio:e03e:WALKIE"          # a handheld radio; Material Symbols has no walkie_talkie
    "chat:e0c9:MESH"
    "notifications:e7f5:BELL"   # fallback badge for a notification with no app icon
    "home:e9b2:HOME"            # the navigation bar's home key
    # The navigation bar's back key. It used to be LVGL's FontAwesome
    # LV_SYMBOL_LEFT, and mixing that set with this one is what put the two
    # nav keys 11 px out of line with each other: measured on a real frame,
    # the arrow sat on its key's centre and the house sat below it, because
    # FontAwesome draws arrows on the em and its house on the baseline. Both
    # keys now come from Material Symbols, which is the set the launcher
    # already proves centres correctly.
    "arrow_back_ios_new:e2ea:BACK"
    # The power menu. Codepoints read from the upstream .codepoints file, as the
    # comment above insists: power_settings_new is f8c7, not the e-something you
    # would expect from its neighbours.
    "power_settings_new:f8c7:POWER"
    "restart_alt:f053:RESTART"
    "history:e8b3:HISTORY"      # Calculator's session-history button
    "timer:e425:STOPWATCH"      # Stopwatch
    "hourglass_empty:e88b:TIMER" # Timer
    "tools_level:e77b:LEVEL"    # Digital level — a spirit level, bubble and all
    "bluetooth_searching:e60f:BLE"  # BLE analyser — the rune with signal arcs
    "wifi_find:eb31:WIFI"       # Wi-Fi analyser — wifi with a magnifier
    # Control-centre radio tiles. Deliberately NOT the two above: those are the
    # analyser apps (wifi+magnifier, bluetooth+arcs), these are the radios
    # themselves, and a tile that switches the radio off should not wear the
    # icon of the app that reads it.
    "wifi:e63e:WIFI_ON"                  # Wi-Fi radio — internet, not scanning
    "bluetooth:e1a7:BT_ON"               # Bluetooth radio
    "airplanemode_active:e53d:AIRPLANE"  # NOT e195; read from the .codepoints file
    # The rest of the control centre, so the whole panel is one icon family
    # rather than Material glyphs sitting beside LVGL's built-in symbols.
    "volume_up:e050:VOLUME"
    "vibration:f2cb:VIBRATE"
    "volume_off:e04f:SILENT"
    "screen_rotation:f2d5:ROTATE"
    "gps_fixed:e55c:GPS"
    "screenshot:f056:SCREENSHOT"
    # Settings' own section list, so it is one icon family the way a phone's is
    "brightness_6:e3ab:DISPLAY"
    "schedule:efd6:CLOCK"
    "battery_full:e1a5:BATTERY"
    # The status bar's power state. One glyph with a colour used to carry all
    # of it, and "charging" and "full on a cable" came out identical. Bars for
    # the level on battery, the bolt while current goes in, the plug when the
    # cable is in and nothing is charging. Read from the .codepoints file --
    # battery_1_bar is f09c, not the ebd-something its neighbour 0 suggests.
    "battery_0_bar:ebdc:BATT_0"
    "battery_1_bar:f09c:BATT_1"
    "battery_2_bar:f09d:BATT_2"
    "battery_3_bar:f09e:BATT_3"
    "battery_4_bar:f09f:BATT_4"
    "battery_5_bar:f0a0:BATT_5"
    "battery_6_bar:f0a1:BATT_6"
    "battery_charging_full:e1a3:BATT_CHG"
    "power:e63c:PLUG"
    "lock:e899:LOCK"
    "translate:e8e2:LANGUAGE"
    "sd_card:e623:SDCARD"
    "keyboard:e312:KEYBOARD"      # the expansion-board accessory, not the on-screen one
    "contactless:ea71:NFC"        # the NFC app — the four-arc contactless mark
    # Sub-GHz (CC1101), the other radio on the same accessory. e8bf read from
    # the .codepoints file, like the note on airplanemode above -- e8b1 is what
    # guessing gives, and it is a different glyph.
    "settings_input_antenna:e8bf:SUBGHZ"
    "settings_remote:e8c7:INFRARED"  # Infrared launcher icon; upstream codepoint verified
    "warning:f083:WARNING"
    "settings_ethernet:e8be:ETHERNET"
    "wallpaper:e1bc:WALLPAPER"
    "qr_code:ef6b:QR"
    "info:e88e:INFO"
    # The co-processor: a chip, because that is what the page is about -- its
    # firmware, not the radio it will one day be. Read from the .codepoints
    # file like the rest.
    "memory:e322:COPROC"
    # The Updates app, and the install curtain while the SYSTEM is written (the
    # chip above stays for the co-processor's). A phone with a down arrow:
    # system_update is f2cd in the .codepoints file -- the same codepoint as
    # install_mobile, which is an alias, not a second glyph.
    "system_update:f2cd:UPDATE"
    # Wi-Fi signal strength, five steps. Bars rather than a number alone: dBm is
    # a logarithmic scale most people cannot place, and "is this one any good?"
    # is the question the list is there to answer.
    "signal_wifi_0_bar:f0b0:WIFI_0"
    "network_wifi_1_bar:ebe4:WIFI_1"
    "network_wifi_2_bar:ebd6:WIFI_2"
    "network_wifi_3_bar:ebe1:WIFI_3"
    "signal_wifi_4_bar:f065:WIFI_4"
    # Message delivery, as a phone messenger draws it: a clock while it is in
    # flight, one tick when it left the antenna, two when somebody acknowledged
    # it, a cross when the mesh gave up. CLOCK above is reused for the first.
    # check is e668 and NOT e5ca, which is what the classic Material Icons set
    # used -- read from the .codepoints file, like the note on airplanemode.
    "check:e668:CHECK"
    "done_all:e877:CHECK_ALL"
    "close:e5cd:CLOSE"
    # Meshtastic: the section rail, the thread's compose bar and header, the
    # message sheet, the node actions and the channel security states. All
    # read from the .codepoints file and checked present in the shipped TTF
    # (location_on resolves to the glyph the font names "place").
    "send:e163:SEND"
    "star:f09a:STAR"
    "route:eacd:ROUTE"
    "tag:e9ef:TAG"
    "person:f0d3:PERSON"
    "search:ef7a:SEARCH"
    "sort:e164:SORT"
    "content_copy:e14d:COPY"
    "reply:e15e:REPLY"
    "refresh:e5d5:REFRESH"
    "add:e145:ADD"
    "lock_open:e898:LOCK_OPEN"
    "no_encryption:f03f:NO_ENCRYPTION"
    "encrypted:e593:ENCRYPTED"
    "delete:e92e:DELETE"
    "chevron_right:e5cc:CHEVRON"
    "chevron_left:e5cb:CHEVRON_LEFT"
    "location_on:f1db:PIN"
    "cell_tower:ebba:NODES"
    "key_off:eb84:KEY_OFF"
    "arrow_downward:e5db:DOWN"
)

# --- calculator keypad -----------------------------------------------------
#
# DejaVu Sans, which LVGL already vendors and which ships its licence alongside
# (managed_components/lvgl__lvgl/scripts/generators/built_in_font/font_license/DejaVuSans).
# It is free/GPL-compatible and covers every maths glyph the scientific keypad
# needs — verified, not assumed.
#
# The keypad keeps DejaVu even though the UI font is now open (Roboto), so the
# old "don't widen the proprietary font" reason is gone. The new reason was
# measured against Roboto's cmap: it covers 12 of the 16 keypad glyphs but LACKS
# the superscript LETTERS ʸ ˣ ᵈ (xʸ, eˣ, 2ⁿᵈ) and the ⌫ erase symbol. Most UI
# faces carry superscript digits but not superscript letters. Switching would
# force those keys to "x^y / e^x / 2nd", off the iOS reference; DejaVu has them,
# so the scientific keys look like maths. Do not "consolidate" this away.
DEJAVU="$ROOT/managed_components/lvgl__lvgl/scripts/generators/built_in_font/DejaVuSans.ttf"

# 28 px: the basic keypad. Digits, operators, AC, backspace — a small subset,
# because at this size every glyph is expensive.
KEYS_BIG_RANGE="0x25,0x28,0x29,0x2B-0x2F,0x30-0x39,0x3D,0x41,0x43,0xD7,0xF7,0x2212,0x232B"
# --- UI text ---------------------------------------------------------------
#
# Latin-1 (every accent our six languages need) plus the typographic
# punctuation that was missing -- the em dash was rendering as an empty box on
# the Home screen's warning banner, which is what started this.
ROBOTO="$ROOT/components/assets/fonts/Roboto.ttf"
TEXT_RANGE="0x20-0x7F,0xA0-0xFF,0x152,0x153,0x2010-0x2015,0x2018,0x2019,0x201C,0x201D,0x2020-0x2022,0x2026,0x2030,0x2032,0x2033,0x2039,0x203A,0x2070-0x209C,0x00B1,0x2212,0x221A,0x221E,0x2248,0x2260,0x2264,0x2265,0x00A4,0x20A0-0x20BF,0x0300-0x030F"
# Roboto lacks the reply arrow used by Meshtastic's quoted messages. Keep that
# one text glyph in the shared Aether face using LVGL's bundled DejaVu Sans.
TEXT_EXTRA_RANGE="0x21AA"

# 48 px: the big readouts — a compass heading, degrees off level, a clock.
#
# These used LVGL's Montserrat 48 purely because no face of ours existed at that
# size, and Montserrat carries no Latin-1 and no typographic punctuation: the
# "waiting" ellipsis drew as an empty box, which is what prompted this face.
#
# Full ASCII, and that is deliberate rather than lazy — it is what lets LVGL's
# Montserrat 48 be dropped entirely, which was 94.6 KB of flash against this
# face's ~33 KB.
#
# The set was measured, not guessed. Everything a 48 px label in this OS can
# ever contain:
#   - the Calculator's expression, whose tokens are ALL ASCII: the pretty key
#     faces (x, /, pi, root, superscripts) are labels drawn in aether_keys_*,
#     while what reaches the display is "sin(", "log(", "sqrt(", "pi", "E";
#   - calc_format / conv_format output: digits, sign, separator, "e" notation,
#     and the localized "Error" / "Erreur" / "Fehler" / "Errore" / "Erro";
#   - the clock, including "AM" / "PM" in 12-hour mode;
#   - the Compass cardinals and the degree sign;
#   - the ellipsis the Calculator uses when an expression outgrows the width.
# Nothing in that list is outside ASCII except the degree sign and the ellipsis.
DISPLAY_RANGE="0x20-0x7F,0xB0,0xD7,0xF7,0x2026,0x2212"

# The 37 LVGL built-in symbols this OS actually draws, baked into the UI face.
#
# They used to arrive through a runtime fallback to Montserrat 14, which meant
# carrying a whole second font -- 13.4 KB -- for a handful of FontAwesome
# glyphs. Taking them from the FontAwesome file LVGL already vendors removes
# both the fallback and the last reason to compile any Montserrat at all.
#
# Exactly the 37 in use, resolved from lv_symbol_def.h rather than transcribed.
# Add one here when a new LV_SYMBOL_* appears, or it draws as a box.
# 0xF074 SHUFFLE and 0xF079 LOOP arrived with Music's shuffle and repeat: the
# code referenced the LVGL macros happily and the buttons drew two empty
# rectangles, because a macro existing says nothing about the glyph being in
# the subset. Regenerating is safe -- the build was checked to be byte-for-byte
# reproducible before these were added.
# LV_SYMBOL_DUMMY (U+F8FF) is deliberately absent: it is a marker LVGL uses to
# force a label into symbol mode, and FontAwesome has no glyph there.
SYMBOL_RANGE="0xF001,0xF00B,0xF00C,0xF00D,0xF013,0xF015,0xF019,0xF021,0xF026,0xF028,0xF03E,0xF048,0xF04B,0xF04C,0xF04D,0xF051,0xF053,0xF054,0xF067,0xF068,0xF06E,0xF070,0xF071,0xF074,0xF077,0xF078,0xF079,0xF07B,0xF0F3,0xF11C,0xF124,0xF15B,0xF1EB,0xF240,0xF2ED,0xF55A,0xF7C2,0xF8A2"
FONTAWESOME="$ROOT/managed_components/lvgl__lvgl/scripts/generators/built_in_font/FontAwesome5-Solid+Brands+Regular.woff"

# 18 px: the scientific labels. Full ASCII (sin, cosh, Rand, log…) plus the
# superscripts, subscripts, root and pi. Labels like "log₁₀" mix both, and a
# label draws in exactly one font.
KEYS_SMALL_RANGE="0x20-0x7F,0xB2,0xB3,0xB9,0xD7,0xF7,0x2B8,0x2E3,0x1D48,0x207B,0x207F,0x2080,0x2081,0x2212,0x221A,0x3C0,0x232B"

[ "${1:-}" = "--help" ] && { sed -n '2,20p' "$0"; exit 0; }

if [ ! -f "$CACHE" ]; then
    echo "Fetching Material Symbols Outlined (Apache-2.0, ~10 MB)…"
    curl -sSL -o "$CACHE" "$FONT_URL"
fi

RANGE="$(for g in "${GLYPHS[@]}"; do cp="${g#*:}"; printf '0x%s,' "${cp%%:*}"; done | sed 's/,$//')"

# gen_font <ttf> <size> <range> <font-name>
gen_font() {
    local ttf="$1" size="$2" range="$3" name="$4"
    local out="$ROOT/components/assets/${name}.c"
    echo "Generating $(basename "$out") at ${size} px…"
    npx --yes "lv_font_conv@$LVFC_VERSION" \
        --font "$ttf" --size "$size" --bpp 4 --format lvgl \
        --range "$range" --no-compress --no-kerning \
        --lv-font-name "$name" -o "$out"

    # lv_font_conv emits an LV_LVGL_H_INCLUDE_SIMPLE conditional resolving to
    # "lvgl/lvgl.h"; the managed component puts lvgl.h on the include path.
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
}

for size in "${SIZES[@]}"; do
    gen_font "$CACHE" "$size" "$RANGE" "aether_icons_${size}"
done

if [ ! -f "$DEJAVU" ]; then
    echo "error: $DEJAVU is missing." >&2
    echo "managed_components/ is gitignored, so LVGL's bundled fonts only exist" >&2
    echo "after dependencies are resolved. Run 'idf.py reconfigure' first." >&2
    exit 1
fi
gen_font "$DEJAVU" 28 "$KEYS_BIG_RANGE"   aether_keys_28
gen_font "$DEJAVU" 18 "$KEYS_SMALL_RANGE" aether_keys_18

if [ ! -f "$ROBOTO" ]; then
    echo "error: $ROBOTO is missing." >&2
    exit 1
fi
# A UI face is built from TWO sources: Roboto for the text and FontAwesome for
# the symbols LVGL's own macros expand to. gen_font takes a single face, so this
# one is spelled out — and it is a function because there are now four sizes of
# it rather than one.
#
# EVERY UI SIZE CARRIES THE SYMBOLS, and that is not padding. A label at any of
# these sizes can contain LV_SYMBOL_*, and a face without them draws an empty
# rectangle — the exact failure that made SHUFFLE and LOOP ship as two blank
# buttons in Music. A size that cannot be used for a row with a chevron in it is
# a size nobody can use.
gen_ui_font() {
    local size="$1" name="$2"
    local out="$ROOT/components/assets/${name}.c"
    echo "Generating $(basename "$out") at ${size} px (Roboto + reply arrow + FontAwesome symbols)…"
    npx --yes "lv_font_conv@$LVFC_VERSION" \
        --font "$ROBOTO" --size "$size" --bpp 4 --format lvgl \
        --range "$TEXT_RANGE" \
        --font "$DEJAVU" --range "$TEXT_EXTRA_RANGE" \
        --font "$FONTAWESOME" --range "$SYMBOL_RANGE" \
        --no-compress --no-kerning --lv-font-name "$name" \
        -o "$out"
    python3 "$ROOT/tools/fix_font_include.py" "$out"
    python3 "$ROOT/tools/unconst_font.py" "$out"
}

# THE TYPE SCALE, from docs/UI-DESIGN.md §7.
#
# The device is 2x, so every Material number doubles and the 16 px this OS was
# written in is 8 sp — half of Android's smallest body style. The scale below is
# what a person can actually read in the hand:
#
#   20  caption   metadata, secondary values, page labels
#   26  body      anything read as prose            <- the new default
#   32  title     screen and section headings
#
# All three in Latin-1, which is the whole point: until now there was exactly
# ONE face in this OS that could render Spanish and it was 16 px, so no screen
# could adopt a larger size without "avión" turning into "avi□n". The display
# faces below stay ASCII — they draw numbers and cardinals, and that set was
# measured rather than assumed.
gen_ui_font 16 aether_font_16
gen_ui_font 20 aether_font_20
gen_ui_font 26 aether_font_26
gen_ui_font 32 aether_font_32

# 20 and 28 px: the mid-sized readouts that were still on Montserrat -- the
# Compass dial numbers, a GPS value, the Recorder clock, the setup wordmark.
# Un-const like the others: os_ui sets .fallback on each at boot, and writing
# through a const descriptor faults on real read-only memory.
#
# That claim was true of the code only for the 48 px face until now; the other
# two had no fallback and drew boxes for anything outside DISPLAY_RANGE. Fixed
# in os_ui, not here -- the point of these faces is that they stay small.
gen_font "$ROBOTO" 20 "$DISPLAY_RANGE" aether_display_20
python3 "$ROOT/tools/unconst_font.py" "$ROOT/components/assets/aether_display_20.c"
gen_font "$ROBOTO" 28 "$DISPLAY_RANGE" aether_display_28
python3 "$ROOT/tools/unconst_font.py" "$ROOT/components/assets/aether_display_28.c"

# Un-const too: os_ui gives it aether_font_16 as a fallback, so a readout that
# grows an unexpected character degrades to small-but-legible instead of a box.
gen_font "$ROBOTO" 48 "$DISPLAY_RANGE" aether_display_48
python3 "$ROOT/tools/unconst_font.py" "$ROOT/components/assets/aether_display_48.c"

gen_font "$ROBOTO" 64 "$DISPLAY_RANGE" aether_display_64
python3 "$ROOT/tools/unconst_font.py" "$ROOT/components/assets/aether_display_64.c"
gen_font "$ROBOTO" 88 "0x20,0x2C,0x2E,0x30-0x3A" aether_digits_88
python3 "$ROOT/tools/unconst_font.py" "$ROOT/components/assets/aether_digits_88.c"

# The version ladders lv_font_conv emits are resolved here rather than left in
# the tree: this project requires LVGL 9.6, so the 6/7/8 branches are dead code
# that still has to be read, and one of them declares a glyph cache LVGL 9 does
# not have. The pruner refuses anything it does not recognise.
echo "Resolving LVGL version conditionals…"
python3 "$ROOT/tools/lvgl9-font-prune.py" "$ROOT"/components/assets/aether_*.c

echo "Generating aether_keys.h…"
cat > "$ROOT/components/assets/include/aether_keys.h" <<'HDR'
/*
 * Calculator keypad faces, subset from DejaVu Sans — free/GPL-compatible, and
 * already vendored by LVGL together with its licence. Separate from the UI text
 * font because it carries maths glyphs — a root sign, subscripts — that are
 * keypad furniture and have no business in body text.
 *
 * 28 px carries only what the basic keypad shows; 18 px carries full ASCII plus
 * the maths glyphs, since labels like "log₁₀" mix both and a label draws in one
 * font.
 *
 * GENERATED by tools/gen-fonts.sh — do not edit by hand.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const lv_font_t aether_keys_28;
extern const lv_font_t aether_keys_18;

#ifdef __cplusplus
}
#endif
HDR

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
