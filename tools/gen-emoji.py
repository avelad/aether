#!/usr/bin/env python3
#
# Generate components/assets/aether_emoji.{c,h} — the colour emoji set, as LVGL
# images rather than as a font.
#
# Usage:  tools/gen-emoji.py            # fetches Noto Color Emoji on demand
#         tools/gen-emoji.py --help
#
# Requires python3 with Pillow and fontTools.
#
# WHY IMAGES AND NOT A FONT
#
# Every other face in this OS comes from tools/gen-fonts.sh via lv_font_conv,
# and an emoji font would have been one more range entry there. It was tried
# first, with the monochrome Noto Emoji, and the result was measured rather than
# guessed: at 16 px the boxed-letter glyphs (OK, SOS) read fine, but 😀 😂 🙂 😉 😅
# collapse into five near-identical circles, ❤ comes out as a hatched outline,
# and the skin-tone modifiers render as cross-hatched squares. LVGL fonts store
# 4-bit ALPHA per pixel with the colour supplied at draw time by the label, so
# there is nowhere for a second colour to live. Hence images.
#
# LVGL has the seam for this already: lv_imgfont maps a codepoint to an image
# and hands back an lv_font_t*, which drops straight into the .fallback chain.
# Checked in the source rather than assumed: lv_draw_sw_letter.c passes the
# label's text colour as img_dsc.recolor, but lv_draw_image_dsc_init memzeroes
# the descriptor and NOTHING sets recolor_opa, so it stays LV_OPA_TRANSP and the
# image keeps its own colours. If a future LVGL starts setting recolor_opa, every
# emoji in the OS turns into a silhouette — that is the line to watch.
#
# SOURCE FONT
#
# Noto Color Emoji, SIL OFL 1.1 (see components/assets/LICENSE-noto-emoji), in
# its CBDT bitmap form. NOT the COLRv1 build from google/fonts: Pillow's
# FreeType renders it to an empty bitmap, which was verified before choosing.
# CBDT carries one strike, 109 px, and FreeType refuses every other size —
# "invalid pixel size" — so each glyph is taken at 109 and resampled down.
#
# The bitmap is read out of the CBDT table by glyph name (fontTools) rather
# than drawn with Pillow, because a keycap or a flag is a GSUB ligature and
# Pillow has no raqm here to apply one: asking it for "1" U+FE0F U+20E3 draws
# a digit and a stray keycap side by side. The ligature glyph is found by
# walking the font's own GSUB tables.
#
# The font is pinned to the v2.047 TAG. Upstream deleted fonts/ from main, so
# the old URL is a 404; the last tag that still carries the CBDT file is this
# one (Unicode 16, the newest that ships it).
#
# OUTPUT FORMAT
#
# LV_COLOR_FORMAT_RGB565A8, whose layout was read out of LVGL rather than
# assumed (lv_draw_buf.c _calculate_draw_buf_size, lv_image_decoder.c
# img_width_to_stride): the RGB565 plane first at stride w*2, then a separate A8
# plane at stride w. Not interleaved.

import argparse
import os
import struct
import sys
import urllib.request

# --------------------------------------------------------------------------
# The set. One list, and it drives BOTH the image data and the keyboard
# palette, so the picker can never offer a glyph the build does not carry.
#
# Chosen for what a mesh conversation needs rather than for what is popular on
# a phone: an answer, a problem, a place, the weather, and the kit you are
# carrying. Order within a group is the order the keyboard shows them.
#
# The original groups each held 45 entries. Consumers now paginate the shared
# catalogue themselves and pad the last row with hidden buttons, so additions
# need no unused filler glyphs or picker layout changes.
# --------------------------------------------------------------------------
GROUPS = [
    ("answers", [
        (0x1F44D, "THUMBS_UP"), (0x1F44E, "THUMBS_DOWN"), (0x2705, "CHECK"),
        (0x274C, "CROSS"), (0x2753, "QUESTION"), (0x2757, "EXCLAMATION"),
        (0x1F197, "OK"), (0x1F64F, "PLEASE"), (0x1F44B, "WAVE"),
    ]),
    ("trouble", [
        (0x26A0, "WARNING"), (0x1F198, "SOS"), (0x1F525, "FIRE"),
        (0x1F691, "AMBULANCE"),
    ]),
    ("faces", [
        (0x1F600, "GRIN"), (0x1F602, "TEARS"), (0x1F642, "SMILE"),
        (0x1F609, "WINK"), (0x1F605, "SWEAT"), (0x1F60E, "COOL"),
        (0x1F914, "THINKING"), (0x1F622, "CRY"), (0x2764, "HEART"),
        (0x1F389, "PARTY"),
    ]),
    ("where", [
        (0x1F4CD, "PIN"), (0x1F5FA, "MAP"), (0x1F9ED, "COMPASS"),
        (0x1F6B6, "WALKING"), (0x1F697, "CAR"), (0x1F3CD, "MOTORCYCLE"),
        (0x1F6B2, "BICYCLE"), (0x1F3D4, "MOUNTAIN"), (0x1F332, "TREE"),
        (0x1F3E0, "HOME"),
    ]),
    ("weather", [
        (0x2600, "SUN"), (0x1F327, "RAIN"), (0x26C8, "STORM"),
        (0x2744, "SNOW"), (0x1F319, "MOON"), (0x23F0, "ALARM"),
    ]),
    ("kit", [
        (0x1F50B, "BATTERY"), (0x1F4E1, "ANTENNA"), (0x1F526, "TORCH"),
        (0x1F392, "BACKPACK"), (0x2615, "COFFEE"), (0x1F37A, "BEER"),
    ]),
]

# --------------------------------------------------------------------------
# PAGE TWO. The first page is what a mesh conversation needs; this is what a
# person needs. Split rather than merged because ninety glyphs on one screen is
# a search, not a choice — the keyboard shows one page at a time and steps
# between them.
#
# Four of these are here on evidence rather than taste. A real Spanish mesh,
# seen through a T-Deck Plus with 107 nodes in its list, has node names like
# "AGILA 🚐", "Owl 🦉 Trafic 🚐", "MU_JJP1🏔️🌍☀️" and "Gardoqui Solar ☀️✏️".
# The van, the owl, the globe and the pencil were all in use and none of them
# were in the set. 🚐 in particular reads as a convention for a mobile node.
# --------------------------------------------------------------------------
GROUPS2 = [
    ("hands", [
        (0x1F91D, "HANDSHAKE"), (0x270B, "HAND"), (0x1F44C, "OK_HAND"),
        (0x270C, "VICTORY"), (0x1F91E, "CROSSED"), (0x1F4AA, "MUSCLE"),
        (0x1F64C, "RAISED"), (0x1F44F, "CLAP"), (0x1F91A, "WAVE_BACK"),
    ]),
    ("faces2", [
        (0x1F60A, "BLUSH"), (0x1F60D, "HEARTEYES"), (0x1F923, "ROFL"),
        (0x1F62D, "SOBBING"), (0x1F631, "SCREAM"), (0x1F634, "SLEEPING"),
        (0x1F922, "NAUSEA"), (0x1F976, "COLD"), (0x1F975, "HOT"),
    ]),
    ("nature", [
        (0x1F989, "OWL"), (0x1F415, "DOG"), (0x1F408, "CAT"),
        (0x1F426, "BIRD"), (0x1F41D, "BEE"), (0x1F30A, "WAVE_SEA"),
        (0x1F335, "CACTUS"), (0x1F344, "MUSHROOM"), (0x1F33B, "SUNFLOWER"),
    ]),
    ("travel", [
        (0x1F690, "MINIBUS"), (0x1F699, "SUV"), (0x1F69A, "LORRY"),
        (0x1F68C, "BUS"), (0x1F682, "TRAIN"), (0x2708, "PLANE"),
        (0x1F681, "HELICOPTER"), (0x26F5, "SAILBOAT"), (0x1F6F4, "SCOOTER"),
    ]),
    ("things", [
        (0x1F30D, "GLOBE"), (0x270F, "PENCIL"), (0x1F4F7, "CAMERA"),
        (0x1F527, "SPANNER"), (0x1F511, "KEY"), (0x1F4A7, "DROPLET"),
        (0x1F35E, "BREAD"), (0x1F9C0, "CHEESE"), (0x26A1, "BOLT"),
    ]),
]

# --------------------------------------------------------------------------
# PAGE THREE. What a mesh looks like from the receiving end, taken from a real
# node list (742 nodes, Spanish mesh), 39 reactions and the message history of
# a T-Display, counted by how many times each glyph appeared and NOT by what is
# popular on a phone. 194 of the 237 nodes with an emoji in their name used at
# least one this set did not carry.
#
#  * A spec is one codepoint, or a TUPLE for a sequence: a keycap is
#    digit + U+FE0F + U+20E3 and a flag is two regional indicators.
#  * The digits are here because 28 of the 39 reactions were keycaps: nodes
#    answer a message with the hop count they heard it at (1-6 seen, the
#    protocol maximum is 7). Ordered like a phone keypad, 0 last.
#  * Everything with four or more uses is in; the rest fills the page in order
#    of use. Where two glyphs tied at one use, the one somebody TYPED in a
#    message (😁 🐇) went in ahead of the one that only sat in a node name.
#  * 🗼 is the top glyph by a long way: it marks a node on a tower/repeater.
#    🌞 is what people use for "solar", not the ☀ the first page carries.
# --------------------------------------------------------------------------
def KEYCAP(d):
    return ((ord(str(d)), 0xFE0F, 0x20E3), "KEYCAP_%d" % d)


def FLAG(a, b):
    return ((0x1F1E6 + ord(a) - 65, 0x1F1E6 + ord(b) - 65), "FLAG_" + a + b)


GROUPS3 = [
    ("keypad", [KEYCAP(d) for d in (1, 2, 3, 4, 5, 6, 7, 8, 9, 0)]),
    ("nodes", [
        (0x1F5FC, "TOWER"), (0x1F31E, "SUN_FACE"), (0x1F50C, "PLUG"),
        (0x1F4DF, "PAGER"), (0x1F6F0, "SATELLITE"), (0x1F310, "GLOBE_GRID"),
        (0x26F0, "PEAK"), (0x1F6A7, "CONSTRUCTION"), (0x1F3E2, "OFFICE"),
        (0x1F3E1, "HOUSE_GARDEN"), (0x1F6D6, "HUT"),
    ]),
    ("flags", [FLAG("E", "S")]),
    ("fun", [
        (0x1F973, "PARTYING"), (0x1F601, "BEAMING"), (0x1F479, "OGRE"),
        (0x1F47D, "ALIEN"), (0x1F9CC, "TROLL"), (0x1F6F8, "UFO"),
    ]),
    ("animals", [
        (0x1F985, "EAGLE"), (0x1F431, "CAT_FACE"), (0x1F99C, "PARROT"),
        (0x1F98B, "BUTTERFLY"), (0x1F981, "LION"), (0x1F43A, "WOLF"),
        (0x1F40B, "WHALE"), (0x1F407, "RABBIT"),
    ]),
    ("odds", [
        (0x1F506, "BRIGHT"), (0x1F69C, "TRACTOR"), (0x26F1, "PARASOL"),
        (0x1F5FD, "LIBERTY"), (0x1F954, "POTATO"), (0x1F34D, "PINEAPPLE"),
        (0x1F578, "WEB"), (0x1F680, "ROCKET"), (0x1F5F3, "BALLOT"),
    ]),
    # A later Madrid dump (1,114 nodes, 205 texts, 95 reactions) had seven
    # missing emoji with at least three appearances: 51, 26, 14, 8, 8, 5, 3.
    # The first five recur in link-test replies; the phone is in node names
    # and the splayed hand is a reaction distinct from the existing ✋.
    ("traffic", [
        (0x1F916, "ROBOT"), (0x1F3D3, "PING_PONG"), (0x1F4F6, "SIGNAL"),
        (0x1F550, "ONE_OCLOCK"), (0x1F99F, "MOSQUITO"),
        (0x1F4F1, "PHONE"), (0x1F590, "SPLAYED_HAND"),
    ]),
]

# Drawn when RECEIVED, never offered: (sequence, name, the entry whose image it
# reuses). Noto draws 🇪🇦 (Ceuta and Melilla) with the Spanish flag, so a slot
# for it would be a second key with the same picture; three nodes in the sample
# carry it in their names.
ALIASES = [
    (FLAG("E", "A")[0], "FLAG_EA", "FLAG_ES"),
]

# The keyboard's own key, deliberately NOT in the palette above: handle_key()
# tells "switch to the emoji page" from "type this emoji" by comparing the key
# label, so the two sets must not overlap.
KB_KEY = (0x263A, "KEYBOARD_KEY")

# Emoji_Presentation=No: a phone draws these as a black-and-white symbol unless
# U+FE0F follows, and nodes in the wild carry it ("⛰️"). The picker types them
# with it, so what we send is what a phone shows as the emoji. These entries
# include the splayed hand from the later traffic sample; older groups still
# retain their original bare-codepoint forms.
TEXT_DEFAULT = {0x26F0, 0x1F6F0, 0x26F1, 0x1F5F3, 0x1F590}

# Rendered as a 1x1 transparent pixel instead of being left out.
#
# U+FE0F VARIATION SELECTOR-16 follows several emoji in this very set — ❤ is
# U+2764 U+FE0F, ⚠ is U+26A0 U+FE0F — and LVGL does NOT skip it. lv_text_is_marker
# covers U+200B-200F (so the ZWJ in 👨‍👩‍👧 is already dropped) and U+FEFF, but not
# U+FE0F, so a heart would draw as a heart followed by an empty box.
#
# The skin-tone modifiers are the same problem from the other direction: 👍🏽 is
# U+1F44D U+1F3FD, and Android users send it constantly. Swallowing the modifier
# degrades it to a plain 👍, which is what Unicode says a modifier means when you
# cannot apply it.
INVISIBLE = [
    (0xFE0F, "VS16"),
    (0x1F3FB, "TONE1"), (0x1F3FC, "TONE2"), (0x1F3FD, "TONE3"),
    (0x1F3FE, "TONE4"), (0x1F3FF, "TONE5"),
    # U+20E3 COMBINING ENCLOSING KEYCAP: the keycap image is drawn at the
    # digit, so the two that follow it draw nothing.
    (0x20E3, "KEYCAP_MARK"),
    # The gender signs in a ZWJ sequence (🚶‍♂️ = 🚶 ZWJ ♂ VS16). LVGL already
    # drops the ZWJ; without this the sign draws as a box after the person.
    # Swallowed, the sequence degrades to the plain person, as Unicode says a
    # sequence you cannot compose should.
    (0x2640, "FEMALE_SIGN"), (0x2642, "MALE_SIGN"),
]

# The SECOND indicator of each flag we carry. The flag image is drawn at the
# first one (the font is asked with the next codepoint in hand), so the second
# must occupy no space. Any other pair keeps its box, as it did before: a flag
# we do not carry is honest about being one.
for _spec, _name in ([e for _, g in GROUPS3 for e in g] +
                     [(a[0], a[1]) for a in ALIASES]):
    if isinstance(_spec, tuple) and _spec[-1] != 0x20E3:
        if (_spec[1], "RI_" + _name) not in INVISIBLE:
            INVISIBLE.append((_spec[1], "RI_" + _name))

# Two sizes, for the same reason aether_icons has two: LVGL images are fixed
# bitmaps, so a size that is not generated cannot be drawn. 18 px sits on a line
# of the 21 px UI font; 28 px is the keyboard picker, where an 18 px glyph on an
# 84 px key looks like a mistake.
SIZES = [18, 28]

# CBDT carries exactly one strike and FreeType will not scale it.
STRIKE = 109

FONT_URL = ("https://github.com/googlefonts/noto-emoji/raw/v2.047/fonts/"
            "NotoColorEmoji.ttf")
LICENSE_URL = ("https://github.com/googlefonts/noto-emoji/raw/v2.047/fonts/"
               "LICENSE")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE = os.path.join(os.environ.get("TMPDIR", "/tmp"), "aether-noto-color-emoji.ttf")


def fetch(url, path, what):
    if os.path.exists(path):
        return
    print("Fetching %s…" % what)
    urllib.request.urlretrieve(url, path)


class Noto:
    """The CBDT strike, addressed by codepoint or by sequence."""

    def __init__(self, path):
        from fontTools.ttLib import TTFont

        self.tt = TTFont(path)
        self.cmap = self.tt.getBestCmap()
        self.strike = self.tt["CBDT"].strikeData[0]
        # A sequence is a GSUB ligature: (first, *rest) glyph names -> one glyph.
        self.ligatures = {}
        for lookup in self.tt["GSUB"].table.LookupList.Lookup:
            for st in lookup.SubTable:
                st = getattr(st, "ExtSubTable", st)
                for first, group in getattr(st, "ligatures", {}).items():
                    for lg in group:
                        self.ligatures[(first,) + tuple(lg.Component)] = lg.LigGlyph

    def glyph_name(self, spec):
        if isinstance(spec, int):
            return self.cmap.get(spec)
        # U+FE0F is not always in the cmap; try the sequence with and without.
        full = tuple(self.cmap[c] for c in spec if c in self.cmap)
        if full in self.ligatures:
            return self.ligatures[full]
        bare = tuple(self.cmap[c] for c in spec if c in self.cmap and c != 0xFE0F)
        return self.ligatures.get(bare)

    def image(self, spec):
        """The glyph's own 109 px RGBA bitmap."""
        import io

        from PIL import Image

        name = self.glyph_name(spec)
        if name is None or name not in self.strike:
            sys.exit("%s is not in Noto Color Emoji" % (spec_str(spec),))
        return Image.open(io.BytesIO(self.strike[name].imageData)).convert("RGBA")


def render(noto, spec, size):
    """Rasterise one glyph to a size x size RGBA image."""
    from PIL import Image

    big = noto.image(spec)
    box = big.getbbox()
    if box is None:
        sys.exit("%s rendered empty" % (spec_str(spec),))

    # Square the crop about its own centre so nothing is squashed, then resample
    # once. Emoji are drawn on a square canvas upstream; cropping to the ink and
    # re-squaring keeps the optical size even across glyphs whose ink is
    # narrower than the em (an exclamation mark against a bus).
    x0, y0, x1, y1 = box
    side = max(x1 - x0, y1 - y0)
    cx, cy = (x0 + x1) // 2, (y0 + y1) // 2
    half = side // 2 + 1
    sq = big.crop((cx - half, cy - half, cx + half, cy + half))
    return sq.resize((size, size), Image.LANCZOS)


def cps_of(spec):
    return spec if isinstance(spec, tuple) else (spec,)


def spec_str(spec):
    return " ".join("U+%04X" % c for c in cps_of(spec))


def utf8_c(spec):
    """A spec as a C string literal body, every byte escaped."""
    return "".join("\\x%02X" % b
                   for c in cps_of(spec) for b in chr(c).encode())


def to_rgb565a8(img):
    """RGB565 plane (stride w*2, little endian) followed by the A8 plane."""
    w, h = img.size
    px = img.load()
    colour = bytearray()
    alpha = bytearray()
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            # Un-premultiply nothing: Pillow gives straight alpha. A fully
            # transparent pixel keeps whatever colour it had, which would bleed
            # under bilinear scaling, so force it black.
            if a == 0:
                r = g = b = 0
            colour += struct.pack("<H", ((r & 0xF8) << 8) |
                                        ((g & 0xFC) << 3) | (b >> 3))
            alpha.append(a)
    return bytes(colour) + bytes(alpha)


def c_bytes(data, indent="    "):
    out = []
    for i in range(0, len(data), 16):
        out.append(indent + ", ".join("0x%02X" % b for b in data[i:i + 16]) + ",")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.parse_args()

    try:
        from PIL import Image
        import fontTools  # noqa: F401
    except ImportError:
        sys.exit("Pillow and fontTools are required:  "
                 "python3 -m pip install Pillow fonttools")

    fetch(FONT_URL, CACHE, "Noto Color Emoji (OFL 1.1, ~10 MB)")
    lic = os.path.join(ROOT, "components/assets/LICENSE-noto-emoji")
    fetch(LICENSE_URL, lic, "the Noto Color Emoji licence")

    font = Noto(CACHE)

    page1 = [e for _, group in GROUPS for e in group]
    page2 = [e for _, group in GROUPS2 for e in group]
    page3 = [e for _, group in GROUPS3 for e in group]
    visible = page1 + page2 + page3 + [KB_KEY]
    all_entries = visible + INVISIBLE

    # Fail here, not on a keyboard: a repeated glyph is a wasted slot.
    # Source groups need not fill rows; consumers pad their final page.
    seen = set()
    for page in (page1, page2, page3):
        for spec, gname in page:
            if spec in seen:
                sys.exit("%s (%s) appears twice in the palette" %
                         (gname, spec_str(spec)))
            seen.add(spec)

    singles = [e for e in visible if isinstance(e[0], int)]
    seqs = [e for e in visible if isinstance(e[0], tuple)]

    src = []
    src.append('''/*
 * Aether colour emoji — Noto Color Emoji (SIL OFL 1.1, see
 * components/assets/LICENSE-noto-emoji) as LVGL RGB565A8 images.
 *
 * Images, not a font: LVGL font glyphs are alpha bitmaps that take the label's
 * colour, so a font cannot carry a second colour. components/emoji binds these
 * to codepoints through lv_imgfont.
 *
 * GENERATED by tools/gen-emoji.py — do not edit by hand.
 */
#include "aether_emoji.h"
''')

    # One shared pixel for everything that must occupy no visible space.
    blank = to_rgb565a8(Image.new("RGBA", (1, 1), (0, 0, 0, 0)))
    src.append("/* U+FE0F and the skin-tone modifiers: present so they resolve "
               "to something\n * invisible rather than falling through the "
               "fallback chain to a box. */")
    src.append("static const uint8_t blank_map[] = {\n%s\n};\n" % c_bytes(blank))
    src.append("""static const lv_image_dsc_t blank_img = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
                .w = 1, .h = 1, .stride = 2 },
    .data_size = sizeof(blank_map), .data = blank_map,
};
""")

    total = 0
    for size in SIZES:
        for cp, name in visible:
            data = to_rgb565a8(render(font, cp, size))
            total += len(data)
            sym = "e%d_%s" % (size, name.lower())
            src.append("static const uint8_t %s_map[] = {\n%s\n};" % (sym, c_bytes(data)))
            src.append("""static const lv_image_dsc_t %s = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,
                .w = %d, .h = %d, .stride = %d },
    .data_size = sizeof(%s_map), .data = %s_map,
};
""" % (sym, size, size, size * 2, sym, sym))
        print("  %d px done" % size)

    # Sorted by codepoint so the lookup can bisect.
    rows = sorted(singles + INVISIBLE, key=lambda e: e[0])
    src.append("/* Sorted by codepoint — emoji_image() bisects this. */")
    src.append("const aether_emoji_entry_t aether_emoji_table[] = {")
    for cp, name in rows:
        if (cp, name) in INVISIBLE:
            src.append("    { 0x%05X, &blank_img, &blank_img },  /* %s */" % (cp, name))
        else:
            src.append("    { 0x%05X, &e%d_%s, &e%d_%s }," %
                       (cp, SIZES[0], name.lower(), SIZES[1], name.lower()))
    src.append("};")
    src.append("const uint16_t aether_emoji_table_len = "
               "(uint16_t)(sizeof aether_emoji_table / sizeof *aether_emoji_table);\n")

    # Sequences: keyed by the first two codepoints. A keycap is keyed by its
    # U+20E3 (the lookup treats U+FE0F as the same thing); a flag by its pair.
    src.append("/* Sequences, keyed (first, second). Few enough to walk. */")
    src.append("const aether_emoji_seq_t aether_emoji_seq_table[] = {")
    for spec, name in sorted(seqs, key=lambda e: (e[0][0], e[0][-1])):
        second = 0x20E3 if spec[-1] == 0x20E3 else spec[1]
        src.append("    { 0x%05X, 0x%05X, &e%d_%s, &e%d_%s },  /* %s */" %
                   (spec[0], second, SIZES[0], name.lower(), SIZES[1],
                    name.lower(), name))
    for spec, name, target in ALIASES:
        src.append("    { 0x%05X, 0x%05X, &e%d_%s, &e%d_%s },  /* %s, drawn as %s */" %
                   (spec[0], spec[1], SIZES[0], target.lower(), SIZES[1],
                    target.lower(), name, target))
    src.append("};")
    src.append("const uint16_t aether_emoji_seq_table_len = "
               "(uint16_t)(sizeof aether_emoji_seq_table / "
               "sizeof *aether_emoji_seq_table);\n")

    # The picker's order: groups in the order declared above, which is also the
    # order the header documents. The keyboard key is NOT here.
    for which, groups in (("", GROUPS), ("2", GROUPS2), ("3", GROUPS3)):
        src.append("/* Source group %s — grouped by purpose, not by codepoint. */"
                   % (which or "1"))
        src.append("const char *const aether_emoji_palette%s[] = {" % which)
        for gname, group in groups:
            src.append("    /* %s */" % gname)
            line = "    "
            for spec, _ in group:
                typed = (spec, 0xFE0F) if spec in TEXT_DEFAULT else spec
                line += '"%s", ' % utf8_c(typed)
            src.append(line.rstrip())
        src.append("};")
        src.append("const uint16_t aether_emoji_palette%s_len = "
                   "(uint16_t)(sizeof aether_emoji_palette%s / "
                   "sizeof *aether_emoji_palette%s);" % (which, which, which))

    # One complete selectable catalogue. Consumers paginate this list themselves,
    # so growing any source group never requires editing a picker screen.
    src.append("/* Complete selectable catalogue; excludes controls and invisible glyphs. */")
    src.append("const char *const aether_emoji_catalog[] = {")
    for spec, _ in visible:
        typed = (spec, 0xFE0F) if spec in TEXT_DEFAULT else spec
        src.append('    "%s",' % utf8_c(typed))
    src.append("};")
    src.append("const uint16_t aether_emoji_catalog_len = "
               "(uint16_t)(sizeof aether_emoji_catalog / sizeof *aether_emoji_catalog);\n")

    out_c = os.path.join(ROOT, "components/assets/aether_emoji.c")
    with open(out_c, "w", encoding="utf-8") as f:
        f.write("\n".join(src).rstrip() + "\n")

    utf8 = lambda cp: "".join("\\x%02X" % b for b in chr(cp).encode())
    hdr = ['''/*
 * Aether colour emoji — Noto Color Emoji (SIL OFL 1.1) as LVGL images, bound to
 * codepoints by components/emoji through lv_imgfont.
 *
 * Two sizes because LVGL images are fixed bitmaps: %d px for a line of the
 * %d px UI font, %d px for the keyboard picker.
 *
 * GENERATED by tools/gen-emoji.py — do not edit by hand. To change the set,
 * edit GROUPS in that script: it emits both the images and the keyboard
 * palette, so the picker cannot offer a glyph the build does not carry.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AETHER_EMOJI_SIZE_TEXT %d
#define AETHER_EMOJI_SIZE_KEY  %d

typedef struct {
    uint32_t              cp;    /* Unicode codepoint, not UTF-8 */
    const lv_image_dsc_t *text;  /* AETHER_EMOJI_SIZE_TEXT square */
    const lv_image_dsc_t *key;   /* AETHER_EMOJI_SIZE_KEY square  */
} aether_emoji_entry_t;

extern const aether_emoji_entry_t aether_emoji_table[];
extern const uint16_t             aether_emoji_table_len;

/* A glyph that is TWO or three codepoints on the wire: a keycap
 * (digit U+FE0F U+20E3) or a flag (two regional indicators). Keyed by the first
 * codepoint and the one after it, because that is all lv_imgfont hands the
 * callback; a keycap is keyed by U+20E3 and matches a following U+FE0F too. */
typedef struct {
    uint32_t              first;
    uint32_t              second;
    const lv_image_dsc_t *text;
    const lv_image_dsc_t *key;
} aether_emoji_seq_t;

extern const aether_emoji_seq_t aether_emoji_seq_table[];
extern const uint16_t           aether_emoji_seq_table_len;

/* The three source groups, as UTF-8 strings: mesh conversation, people, and
 * observed mesh traffic. Picker consumers paginate the complete catalogue
 * below; these groups need not match screen pages. */
extern const char *const aether_emoji_palette[];
extern const uint16_t    aether_emoji_palette_len;
extern const char *const aether_emoji_palette2[];
extern const uint16_t    aether_emoji_palette2_len;
extern const char *const aether_emoji_palette3[];
extern const uint16_t    aether_emoji_palette3_len;

/* All selectable emoji, in picker order. Page count is a consumer detail. */
extern const char *const aether_emoji_catalog[];
extern const uint16_t    aether_emoji_catalog_len;

/* Opens the picker on letter maps; types the face on the emoji map. */
#define AETHER_EMOJI_KEY "%s"
''' % (SIZES[0], 16, SIZES[1], SIZES[0], SIZES[1], utf8(KB_KEY[0]))]
    hdr.append("\n/* The set, for reference. */")
    for gname, group in GROUPS + GROUPS2 + GROUPS3:
        names = " ".join("".join(chr(c) for c in cps_of(spec))
                         for spec, _ in group)
        hdr.append("/* %-8s %s */" % (gname + ":", names))
    hdr.append('''
#ifdef __cplusplus
}
#endif
''')
    with open(os.path.join(ROOT, "components/assets/include/aether_emoji.h"),
              "w", encoding="utf-8") as f:
        f.write("\n".join(hdr))

    print("Wrote %d emoji at %s px — %.1f KB of pixels."
          % (len(visible), "/".join(str(s) for s in SIZES), total / 1024.0))


if __name__ == "__main__":
    main()
