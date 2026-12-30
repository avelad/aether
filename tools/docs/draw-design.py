#!/usr/bin/env python3
"""The drawings of docs/design/, from the numbers and the icons of the source.

    python3 tools/docs/draw-design.py

Reads os_palette.h, os_metrics.h, aether_icons.h and the icon font, and writes
docs/design/img/. Run it after changing one of them, or adding an icon. Needs
Pillow."""
import re
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "docs/design/img"
COMP = ROOT / "components"
FONT = "font-family='Roboto,Helvetica,Arial,sans-serif'"


def header(name):
    return next(COMP.glob(f"*/include/{name}")).read_text()


PALETTE = {m[1]: "#" + m[2] for m in re.finditer(r"#define (OS_C_\w+)\s+0x([0-9a-f]{6})", header("os_palette.h"))}
METRICS = {m[1]: int(m[2]) for m in re.finditer(r"#define (OS_\w+)\s+(\d+)\b", header("os_metrics.h"))}
BG, CARD, TEXT, DIM, LINE, LINK, BTN = (PALETTE[f"OS_C_{n}"] for n in ("WELL", "CARD", "TEXT", "DIM", "LINE", "LINK", "BTN"))
MARK = "#2dd4bf"


def text(x, y, s, size=15, fill=TEXT, anchor="start", extra=""):
    return f"<text x='{x}' y='{y}' font-size='{size}' fill='{fill}' text-anchor='{anchor}' {FONT} {extra}>{s}</text>"


def rect(x, y, w, h, fill, r=0, extra=""):
    return f"<rect x='{x}' y='{y}' width='{w}' height='{h}' rx='{r}' fill='{fill}' {extra}/>"


def across(x1, x2, y, s, above=True):
    """A dimension line."""
    out = f"<path d='M{x1} {y}H{x2}M{x1} {y - 5}v10M{x2} {y - 5}v10' stroke='{MARK}' stroke-width='1.5' fill='none'/>"
    return out + text((x1 + x2) / 2, y - 8 if above else y + 18, s, 13, MARK, "middle")


def save(name, w, h, body, title):
    (OUT / name).write_text(
        f"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 {w} {h}' width='{w}' height='{h}' role='img'>"
        f"<title>{title}</title>{rect(0, 0, w, h, BG, 12)}{''.join(body)}</svg>\n")


def screen():
    # A quarter of the TFT's pixels.
    b = []
    x, y, w, h = 60, 40, 135, 292
    b += [rect(x, y, w, h, "#000", 12, f"stroke='{LINE}'"), rect(x, y, w, 12, CARD, 6), rect(x, y + h - 24, w, 24, CARD, 6)]
    b += [rect(x + 8, y + 12, w - 16, h - 36, MARK, 0, "opacity='.16'")]
    b += [text(x + w / 2, y + 140, "Your app", 15, TEXT, "middle"), text(x + w / 2, y + 160, "540 × 1024", 13, DIM, "middle")]
    b += [text(x + w + 14, y + 11, "Status bar, 48 px", 13, DIM), text(x + w + 14, y + h - 8, "Back and Home, 96 px", 13, DIM)]
    b += [across(x, x + 8, y + 200, "", True), text(x + w + 14, y + 204, "Margin, 32 px", 13, MARK)]
    b += [f"<path d='M{x + w} {y + 200}h10' stroke='{MARK}'/>"]
    x, y, w, h = 400, 110, 292, 135
    b += [rect(x, y, w, h, "#000", 12, f"stroke='{LINE}'"), rect(x, y, w - 24, 12, CARD, 6), rect(x + w - 24, y, 24, h, CARD, 6)]
    b += [rect(x + 8, y + 12, w - 40, h - 12, MARK, 0, "opacity='.16'")]
    b += [text(x + (w - 24) / 2, y + 68, "Your app", 15, TEXT, "middle"), text(x + (w - 24) / 2, y + 88, "1072 × 492", 13, DIM, "middle")]
    b += [text(x, y - 12, "Status bar, 48 px", 13, DIM), text(x + w, y + h + 22, "Back and Home, 96 px", 13, DIM, "end")]
    save("screen.svg", 740, 372, b, "The screen upright and sideways, with its bars and margins")


def touch():
    floor, row, comfy, gap, chip = (METRICS[k] for k in ("OS_TOUCH_FLOOR", "OS_ROW_MIN", "OS_TOUCH_COMFY", "OS_TOUCH_GAP", "OS_CHIP_H"))
    b, y = [], 60
    for x, h, name, use in ((40, floor, "Smallest", "anything tapped"), (180, row, "Usual", "rows, buttons"), (320, comfy, "Comfortable", "used on the move")):
        b += [rect(x, y, 112, h, BTN, 14), text(x + 56, y + h / 2 + 6, f"{h} px", 17, TEXT, "middle")]
        b += [text(x + 56, 206, name, 15, TEXT, "middle"), text(x + 56, 226, use, 13, DIM, "middle")]
    x = 490
    b += [rect(x, y, 100, floor, "none", 8, f"stroke='{MARK}' stroke-dasharray='5 4'"), rect(x + 12, y + 12, 76, chip, BTN, 32)]
    b += [rect(x + 100, y, 100, floor, "none", 8, f"stroke='{MARK}' stroke-dasharray='5 4'"), rect(x + 112, y + 12, 76, chip, BTN, 32)]
    b += [text(x + 50, y + 49, f"{chip} px", 15, TEXT, "middle"), text(x + 150, y + 49, f"{chip} px", 15, TEXT, "middle")]
    b += [across(x + 88, x + 112, y - 12, "24 px")]
    b += [text(x + 100, 206, "Chips", 15, TEXT, "middle"), text(x + 100, 226, f"drawn at {chip}, tapped at {floor}", 13, DIM, "middle")]
    save("touch.svg", 740, 252, b, "The sizes of what is tapped")


def spacing():
    b = []
    for i, (px, use) in enumerate(((8, "inside a control"), (16, "between related rows"), (24, "between controls of a form"), (32, "the margins of the screen"), (48, "between sections"))):
        y = 28 + i * 44
        b += [rect(40, y, px * 2, 28, MARK, 3), text(156, y + 20, f"{px} px", 16), text(230, y + 20, use, 15, DIM)]
    save("spacing.svg", 740, 256, b, "The five distances")


def on(fill):
    r, g, b = (int(fill[i:i + 2], 16) / 255 for i in (1, 3, 5))
    return "#04141c" if 0.2126 * r ** 2.2 + 0.7152 * g ** 2.2 + 0.0722 * b ** 2.2 > 0.18 else "#ffffff"


def swatches(name, title, items):
    b, cols, w, h = [], 4, 165, 84
    for i, (key, use) in enumerate(items):
        x, y, c = 16 + i % cols * (w + 16), 16 + i // cols * (h + 58), PALETTE[key]
        b += [rect(x, y, w, h, c, 10, f"stroke='{LINE}'"), text(x + 12, y + h - 12, c[1:], 13, on(c))]
        b += [text(x, y + h + 20, key, 14), text(x, y + h + 38, use, 12.5, DIM)]
    rows = (len(items) + cols - 1) // cols
    save(name, 740, 16 + rows * (h + 58) + 4, b, title)


ICONS = {
    "Actions": "ADD CLOSE CHECK CHECK_ALL DELETE COPY SEND REPLY SEARCH SORT REFRESH RESTART HISTORY DOWN CHEVRON CHEVRON_LEFT BACK HOME UPDATE",
    "Objects": "PERSON CONTACTS PIN FLAG TAG STAR ROUTE CAR BOAT CLOUD FILES SDCARD GALLERY WALLPAPER CAMERA MUSIC RECORDER NOTES CALENDAR CLOCK STOPWATCH TIMER BELL CALC COMPASS LEVEL MAPS KEYBOARD COPROC QR",
    "Radio": "WIFI WIFI_ON WIFI_0 WIFI_1 WIFI_2 WIFI_3 WIFI_4 BLE BT_ON GPS GPSINFO MESH NODES ADSB REMOTEID SPECTRUM SUBGHZ NFC INFRARED ETHERNET AIRPLANE",
    "State": "INFO WARNING LOCK LOCK_OPEN ENCRYPTED NO_ENCRYPTION KEY_OFF VOLUME VIBRATE SILENT ROTATE DISPLAY LANGUAGE SCREENSHOT SETTINGS STORE POWER PLUG BATTERY BATT_0 BATT_1 BATT_2 BATT_3 BATT_4 BATT_5 BATT_6 BATT_CHG",
}


def glyphs():
    """Each code point's drawing, from the LVGL font the firmware is built with."""
    src = (COMP / "assets/aether_icons_40.c").read_text()

    def body(name):
        return re.search(name + r"\[\]\s*=\s*\{(.*?)\n\};", src, re.S)[1]

    data = [int(v, 16) for v in re.findall(r"0x[0-9a-f]+", re.sub(r"/\*.*?\*/", "", body("glyph_bitmap"), flags=re.S))]
    dsc = [[int(v) for v in re.findall(r"= (-?\d+)", line)] for line in body("glyph_dsc").splitlines() if ".bitmap_index" in line]
    start = int(re.search(r"range_start = (\d+)", src)[1])
    out = {}
    for i, off in enumerate(re.findall(r"0x[0-9a-f]+", body("unicode_list_0"))):
        at, _, w, h, ox, oy = dsc[i + 1]
        im = Image.new("L", (40, 40))
        for p in range(w * h):
            byte = data[at + p // 2]
            im.putpixel((ox + p % w, 40 - oy - h + p // w), 17 * (byte & 15 if p % 2 else byte >> 4))
        out[start + int(off, 16)] = im
    return out


def icons():
    code = {m[1]: int(m[2], 16) for m in re.finditer(r"#define AETHER_SYM_(\w+)\s.*U\+([0-9A-F]+)", header("aether_icons.h"))}
    listed = [n for names in ICONS.values() for n in names.split()]
    if sorted(listed) != sorted(code):
        raise SystemExit(f"draw-design.py: ICONS and aether_icons.h differ: {sorted(set(listed) ^ set(code))}")
    draw, font = glyphs(), ImageFont.truetype(str(COMP / "assets/fonts/Roboto.ttf"), 21)
    cols, w, h = 6, 236, 120
    for group, names in ICONS.items():
        names = names.split()
        im = Image.new("RGB", (cols * w, (len(names) + cols - 1) // cols * h + 16), BG)
        pen = ImageDraw.Draw(im)
        for i, n in enumerate(names):
            x, y = i % cols * w, i // cols * h + 16
            im.paste(Image.new("RGB", (40, 40), TEXT), (x + w // 2 - 20, y + 10), draw[code[n]])
            pen.text((x + w // 2, y + 76), n, font=font, fill=DIM, anchor="mm")
        im.quantize(colors=32).save(OUT / f"icons-{group.lower()}.png", optimize=True)


OUT.mkdir(parents=True, exist_ok=True)
screen()
touch()
spacing()
swatches("neutrals.svg", "The surfaces and the greys", [("OS_C_BG", "the screen"), ("OS_C_WELL", "a hollow in a card"), ("OS_C_CARD", "a card, a field"),
    ("OS_C_SHEET", "over the screen"), ("OS_C_BTN", "a button, a chip"), ("OS_C_LINE", "a border, a line"), ("OS_C_OFF", "an unlit part"),
    ("OS_C_FAINT", "disabled, a placeholder"), ("OS_C_DIM", "secondary text"), ("OS_C_TEXT", "what is read first"), ("OS_C_WHITE", "text on a dark fill"), ("OS_C_DARK", "text on a light fill")])
swatches("states.svg", "The colours of the states", [("OS_C_GOOD", "works, connected"), ("OS_C_WARN", "needs attention"), ("OS_C_BAD", "failed"), ("OS_C_LINK", "text that is tapped"),
    ("OS_C_GOOD_FILL", "a button that starts"), ("OS_C_BAD_FILL", "a button that deletes"), ("OS_C_BLUE", "the system's accent"), ("OS_C_BLUE_DIM", "a chosen row"),
    ("OS_C_GOOD_DIM", "ground of a good notice"), ("OS_C_WARN_DIM", "ground of a warning"), ("OS_C_BAD_DIM", "ground of a failure")])
icons()
print(f"-> {OUT}")
