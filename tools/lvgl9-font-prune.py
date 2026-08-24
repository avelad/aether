#!/usr/bin/env python3
"""Resolve lv_font_conv's version conditionals for LVGL 9 and delete the rest.

lv_font_conv emits every generated font wrapped in #if ladders for LVGL 6, 7,
8 and 9. Aether requires 9.5, so those branches are dead code that still has
to be read by anyone opening the file -- and one of them declares a glyph
cache that LVGL 9 does not have.

WHITELIST, NOT A PREPROCESSOR. Only the five shapes lv_font_conv actually
emits are handled, and anything else mentioning a version macro is a hard
error rather than a guess. A font mangled quietly here would fail as missing
glyphs at runtime, which is a long way from the cause.

Run by tools/gen-fonts.sh after every generation.
"""
import re
import sys

KEEP_IF = [
    "LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8",
    "LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9",
    "!(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)",
    "LVGL_VERSION_MAJOR >= 8",
]
DROP_IF = ["LVGL_VERSION_MAJOR == 8"]


def prune(text, path):
    out, i = [], 0
    lines = text.split("\n")
    while i < len(lines):
        line = lines[i]
        m = re.match(r"\s*#if\s+(.*?)\s*$", line)
        if not m:
            if "LVGL_VERSION_" in line or "LV_VERSION_CHECK" in line:
                sys.exit("%s:%d: unhandled version macro: %s" % (path, i + 1, line.strip()))
            out.append(line)
            i += 1
            continue

        cond = m.group(1)
        if cond not in KEEP_IF and cond not in DROP_IF:
            if "LVGL_VERSION_" in cond or "LV_VERSION_CHECK" in cond:
                sys.exit("%s:%d: unhandled #if: %s" % (path, i + 1, cond))
            out.append(line)
            i += 1
            continue

        # collect the branches of this one conditional
        depth, j = 1, i + 1
        taken = []
        other = []
        cur = taken
        while j < len(lines):
            l = lines[j]
            if re.match(r"\s*#if", l):
                depth += 1
            elif re.match(r"\s*#endif", l):
                depth -= 1
                if depth == 0:
                    break
            elif depth == 1 and re.match(r"\s*#else", l):
                cur = other
                j += 1
                continue
            cur.append(l)
            j += 1
        if depth != 0:
            sys.exit("%s:%d: unterminated #if" % (path, i + 1))

        out.extend(taken if cond in KEEP_IF else other)
        i = j + 1
    return "\n".join(out)


for p in sys.argv[1:]:
    src = open(p).read()
    dst = prune(src, p)
    if dst != src:
        open(p, "w").write(dst)
        print("  pruned: %s" % p.split("/")[-1])
