#!/usr/bin/env python3
"""Check every per-app string table for the ways they go wrong silently.

Each app carries its own `static const char *const STR[OS_LANG_COUNT][N]`
(docs/APP-PATTERN.md §2). There are 22 of them and they are edited by hand, in
six languages, which invites three failures that a compiler will not catch:

  1. A STRING DROPPED FROM THE MIDDLE OF A ROW.  Everything after it shifts up
     by one, so that language shows the wrong text for every later id and the
     last one falls back to English.  This is the one that actually happened,
     twice, while the scanner apps were being written.

     (A row that is merely SHORT at the end is harmless — the trailing entries
     are NULL and T() falls back to English.  A row with one too many is a
     compile error.  Only the middle case is silent, and only a count check
     against the enum finds it.)

  2. A FORMAT SPECIFIER THAT DIFFERS BETWEEN LANGUAGES.  "%d devices" against
     "%s aparatos" is undefined behaviour the moment someone switches language:
     printf reads a pointer where an int was passed.  Nothing warns, because
     the format string is not a literal at the call site.

  3. A ROW UNDER THE WRONG LANGUAGE.  Designated initialisers ([OS_LANG_ES] =)
     are what prevent this, so their absence is itself the defect.

This is a source lint rather than a behaviour test, which is why it is a script
and not another C binary beside test_scan_metrics and friends.
"""

import re
import sys
from pathlib import Path

LANGS = ["EN", "ES", "FR", "DE", "IT", "PT"]

ROOT = Path(__file__).resolve().parents[2]

problems = []


def note(path, msg):
    problems.append(f"{path.relative_to(ROOT)}: {msg}")


def strip_comments(src: str) -> str:
    """Remove C comments without touching the insides of string literals.

    Doing this with a regex mangles any table containing "//" or "/*" in a
    translation, so it is a small state machine instead.
    """
    out = []
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        if c == '"':
            out.append(c)
            i += 1
            while i < n:
                out.append(src[i])
                if src[i] == "\\":
                    if i + 1 < n:
                        out.append(src[i + 1])
                        i += 2
                        continue
                elif src[i] == '"':
                    i += 1
                    break
                i += 1
            continue
        if c == "'":                      # character literal
            out.append(c)
            i += 1
            while i < n:
                out.append(src[i])
                if src[i] == "\\" and i + 1 < n:
                    out.append(src[i + 1])
                    i += 2
                    continue
                if src[i] == "'":
                    i += 1
                    break
                i += 1
            continue
        if src.startswith("//", i):
            i = src.find("\n", i)
            if i < 0:
                break
            continue
        if src.startswith("/*", i):
            end = src.find("*/", i + 2)
            i = n if end < 0 else end + 2
            out.append(" ")
            continue
        out.append(c)
        i += 1
    return "".join(out)


def split_strings(block: str):
    """Every string literal in `block`, with adjacent literals joined.

    C concatenates "abc" "def" into one string, and a table that wraps a long
    translation across two lines relies on it. Counting them separately would
    report a phantom extra entry.
    """
    strings = []
    i, n = 0, len(block)
    while i < n:
        if block[i] != '"':
            i += 1
            continue
        piece = []
        while i < n and block[i] == '"':
            i += 1
            while i < n and block[i] != '"':
                if block[i] == "\\" and i + 1 < n:
                    piece.append(block[i:i + 2])
                    i += 2
                    continue
                piece.append(block[i])
                i += 1
            i += 1                                  # closing quote
            j = i
            while j < n and block[j] in " \t\r\n":  # adjacent literal?
                j += 1
            if j < n and block[j] == '"':
                i = j
                continue
            break
        strings.append("".join(piece))
    return strings


def enum_members(src: str, last: str):
    """The member names of the enum whose final member is `last`, in order."""
    for m in re.finditer(r"\benum\b[^{;]*\{", src):
        o = m.end() - 1
        e = matching_brace(src, o)
        if e < 0:
            continue
        names = [x.split("=")[0].strip()
                 for x in re.split(r"[,\n]", src[o + 1:e]) if x.strip()]
        if names and names[-1] == last:
            return names[:-1]
    return None


def designated_strings(block: str, ids):
    """{index: string} for one language row.

    The tables carry a designated initialiser per string — `[T_NAME] = "..."` —
    so the index comes from the NAME, never from the position. That is the whole
    point: a string inserted in the wrong place used to shift every later id
    while keeping the count correct, which no check could see.

    Falls back to positional for the tables that have no enum at all (os_time's
    months and weekdays, where the position IS the meaning).
    """
    out, pos = {}, 0
    for m in re.finditer(r'(?:\[\s*([A-Za-z_]\w*)\s*\]\s*=\s*)?("(?:[^"\\]|\\.)*"'
                         r'(?:\s*"(?:[^"\\]|\\.)*")*)', block):
        name, lit = m.group(1), m.group(2)
        idx = ids.index(name) if (ids and name in ids) else pos
        out[idx] = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', lit))
        pos = idx + 1
    return out


def matching_brace(src: str, open_idx: int) -> int:
    depth = 0
    i, n = open_idx, len(src)
    while i < n:
        if src[i] == '"':
            i += 1
            while i < n and src[i] != '"':
                i += 2 if src[i] == "\\" else 1
        elif src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def enum_size(src: str, name: str):
    """How many ids an enum has, given the terminator it ends with."""
    if name.isdigit():
        return int(name)
    for m in re.finditer(r"\benum\b[^{;]*\{", src):
        end = matching_brace(src, src.index("{", m.start()))
        if end < 0:
            continue
        body = src[src.index("{", m.start()) + 1:end]
        ids = []
        for item in body.split(","):
            item = item.split("=")[0].strip()
            if re.fullmatch(r"[A-Za-z_]\w*", item):
                ids.append(item)
        if name in ids:
            return ids.index(name)          # ids before the terminator
    return None


SPEC = re.compile(r"%[-+ #0]*[0-9]*(?:\.[0-9]+)*(?:hh|h|ll|l|z|j|t|L)?[diouxXeEfgGaAcspn%]")


def specifiers(s: str):
    return [m.group(0) for m in SPEC.finditer(s) if m.group(0) != "%%"]


def check_file(path: Path) -> int:
    """Check EVERY table in the file. Returns how many it found.

    It used to re.search() for one and stop, so a file with two tables had its
    second one unchecked — app_settings.c has exactly that (STR for the section
    list, DSTR for the detail screens, 40-odd strings), and a broken DSTR row
    sailed through a green run. The count in the summary was really a count of
    FILES, which is why nothing looked wrong.
    """
    raw = path.read_text(encoding="utf-8")
    src = strip_comments(raw)

    # Any per-language table, whatever it is called and however its width is
    # written. Matching only names ending in STR missed os_time's MONTHS,
    # MONTHS_FULL, DAYS_FULL and DAYS_SHORT — four tables where a dropped
    # entry shifts every later month or weekday in that language, which is the
    # exact failure this script exists to catch.
    decls = list(re.finditer(
        r"\b([A-Za-z_]\w*)\s*\[\s*OS_LANG_COUNT\s*\]\s*\[\s*([A-Za-z_0-9]+)\s*\]\s*=",
        src))
    for d in decls:
        check_table(path, src, d.group(1), d.group(2), d.end())
    return len(decls)


def check_table(path: Path, src: str, name: str, dim_name: str, after: int):
    def note_t(msg):
        note(path, f"{name}: {msg}")

    # The width is either an enum's last member or a plain number. The enum may
    # live in another component's header (app_calculator's converter categories
    # come from conv_engine.h), so fall back to the headers rather than skip a
    # table because its dimension is declared elsewhere.
    ids = None
    if dim_name.isdigit():
        size = int(dim_name)
    else:
        size, ids = enum_size(src, dim_name), enum_members(src, dim_name)
        if size is None:
            # include/ first, then the component root: a table's ids may live
            # in a header that is deliberately NOT public (app_settings keeps
            # its detail-screen ids in settings_internal.h).
            for h in list(ROOT.glob("components/*/include/*.h")) + \
                     list(ROOT.glob("components/*/*.h")):
                hs = strip_comments(h.read_text(encoding="utf-8"))
                size, ids = enum_size(hs, dim_name), enum_members(hs, dim_name)
                if size is not None:
                    break
    if size is None:
        note_t(f"cannot resolve the table's dimension '{dim_name}'")
        return

    open_idx = src.index("{", after)
    end_idx = matching_brace(src, open_idx)
    if end_idx < 0:
        note_t("braces do not balance")
        return
    table = src[open_idx + 1:end_idx]

    rows = {}
    for m in re.finditer(r"\[\s*OS_LANG_(\w+)\s*\]\s*=\s*\{", table):
        lang = m.group(1)
        o = table.index("{", m.end() - 1)
        e = matching_brace(table, o)
        if e < 0:
            note_t(f"{lang}: unbalanced braces")
            continue
        rows[lang] = designated_strings(table[o + 1:e], ids)

    # 3. every language present, and by name
    for lang in LANGS:
        if lang not in rows:
            note_t(f"no [OS_LANG_{lang}] row — a positional row can land "
                   f"under the wrong language")
    if not rows:
        return

    # 1. every id present in every language, by name
    for lang in LANGS:
        if lang not in rows: continue
        if ids is not None:
            missing = [ids[i] for i in range(len(ids)) if i not in rows[lang]]
            if missing:
                shown = ", ".join(missing[:6]) + ("…" if len(missing) > 6 else "")
                note_t(f"{lang} is missing {len(missing)} string(s): {shown}")
        elif len(rows[lang]) != size:
            note_t(f"{lang} has {len(rows[lang])} strings, the enum has {size}")

    # 2. format specifiers must agree with English, id by id
    if "EN" in rows:
        base = rows["EN"]
        for lang in LANGS:
            if lang == "EN" or lang not in rows:
                continue
            for i, s in sorted(rows[lang].items()):
                if i not in base:
                    continue
                want, got = specifiers(base[i]), specifiers(s)
                if want != got:
                    note_t(f"{lang}[{i}]: format specifiers {got} do not match "
                           f"English {want} — printf would read the wrong type")

    # a stray empty string is almost always a dropped translation
    for lang, strs in rows.items():
        for i, s in sorted(strs.items()):
            if s == "":
                note_t(f"{lang}[{i}] is empty")


def main():
    files = sorted(ROOT.glob("components/*/*.c"))
    checked = 0      # tables, not files — a file may carry more than one
    for f in files:
        if "OS_LANG_COUNT][" in f.read_text(encoding="utf-8").replace(" ", ""):
            checked += check_file(f)

    if checked == 0:
        print("i18n: no string tables found — the check is looking in the wrong place")
        return 1

    if problems:
        print(f"i18n: {len(problems)} problem(s) in {checked} tables")
        for p in problems:
            print(f"  {p}")
        return 1

    print(f"i18n: {checked} tables, {len(LANGS)} languages each, all consistent")
    return 0


if __name__ == "__main__":
    sys.exit(main())
