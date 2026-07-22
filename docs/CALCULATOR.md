# Calculator — functionality analysis

**Status: implemented.** Modelled on the four iOS screenshots supplied by the user: basic
and scientific, each in portrait and landscape, with a session-only history. Two things
changed between this analysis and the code, both recorded below rather than quietly
swapped: the parser style, and how the display behaves.

---

## 1. Scope

Four layouts, matching the reference exactly:

| Mode | Portrait | Landscape |
|---|---|---|
| Basic | 4 cols × 5 rows | 5 cols × 4 rows |
| Scientific | 6 cols (functions) + 4 cols (keypad), 10 rows | 10 cols × 5 rows |

Landscape is not a reflow of portrait — the reference **rearranges the keys**: in landscape
basic, `⌫ AC %` move into the fourth column and `=` moves down beside `+`. Four key maps,
not two.

Chrome: history button (clock) top-left, mode toggle (calculator) top-right, right-aligned
display, `Rad`/`Deg`/`Grad` indicator in scientific.

**History is session-only** — held in RAM, cleared when the app closes. Nothing is written
to NVS or the card. Tapping an entry inserts its *result* into the current entry, which is
the only reason to look at it.

Not SD-gated, not GPS-gated: it stores nothing and needs no radio.

---

## 2. The engine

A **recursive-descent parser**, not the accumulate-as-you-go state machine a naive
calculator uses. (The analysis first said shunting-yard; with named functions and a
right-associative `^` the recursive grammar is shorter and far easier to test, so it was
changed.) Parentheses force a real parser anyway, and it gives `×`/`÷` precedence over
`+`/`−` for free — which the reference also does.

This is worth noting: the evaluator is **pure C with no LVGL and no hardware**, so it drops
straight into `test/host/` beside the GNSS parser. Today that is the only off-device test
in the repo. An expression evaluator is the single most testable thing in this codebase —
precedence, associativity, unary minus, division by zero, overflow, malformed input — and
it should ship with those tests, not after them.

**`double`, not `float`.** The P4's FPU is single-precision, so `double` is soft-float. For
a handful of operations per keypress that is irrelevant, and it buys 15–16 significant
digits against `float`'s 7 — the difference between a calculator you can trust and one that
shows `0.30000001`.

Rounding for display is a separate problem from computing: results are formatted to a
significant-digit budget and trailing zeros stripped, so `0.1 + 0.2` reads `0.3`.

---

## 3. Fonts — solved without deepening the licence problem

The scientific keypad needs glyphs the UI font does not have. Verified against its actual
range (`0x20-0x7F, 0xA0-0xFF, 0x152, 0x153, 0x2022, 0x2026`):

| Present | Missing |
|---|---|
| `²` `³` `¹` `×` `÷` `±` (all Latin-1) | `√` `π` `ʸ` `ⁿ` `₀` `₁` `−` (true minus) |

The obvious move — regenerate `aether_font_16` with a wider range — is the wrong one: that
font derives from **Arial Unicode MS**, the proprietary face documented in
`components/assets/NOTICE`. Regenerating it would deepen a known licensing defect to build
a calculator.

Instead: a **dedicated keypad face from DejaVu Sans**, which is already in the tree
(`managed_components/lvgl__lvgl/scripts/built_in_font/DejaVuSans.ttf`) with its licence
alongside it, and is free/GPL-compatible. Verified by generating a test font — DejaVu
covers **all ten** glyphs. No download, no new dependency, and the contaminated font is
never touched.

The keypad face carries ASCII plus the maths glyphs, because labels like `log₁₀` mix both
and a label draws in one font.

---

## 4. Layout arithmetic

Portrait 540 wide, 1092 of content; landscape 1168 wide, 464 of content.

| Layout | Key width | Key height |
|---|---|---|
| Basic portrait, 4 cols | 125 px | ~125 px (round, as the reference) |
| Scientific portrait, 6 cols | 81 px | ~60 px functions / ~90 px keypad |
| Basic landscape, 5 cols | 224 px | 89 px |
| Scientific landscape, 10 cols | 112 px | 70 px |

Everything fits. The tightest is scientific landscape at 112×70 px per key — comfortable
for `sin`, snug for `log₁₀`, which is why the keypad face and its size need checking on
glass rather than in arithmetic.

Keys are **individual buttons in flex rows**, not an `lv_buttonmatrix`. The analysis
assumed the latter, since it already backs the on-screen keyboard — but the reference uses
three key colours, and per-key styling on a buttonmatrix in LVGL 9 means intercepting draw
tasks. Fifty plain buttons cost nothing next to Gallery's rows.

---

## 5. Decisions taken without asking

- **Decimal separator follows the language** — comma for ES/FR/DE/IT/PT, period for EN. The
  reference screenshots show a comma because the phone is in Spanish. This changes a key
  label, so it belongs to `os_i18n`, not to a constant.
- **Mode is remembered** in NVS (basic vs scientific, and Deg/Rad/Grad). Losing the
  scientific keypad on every open would be irritating; it is two integers.
- **Haptics** on every key, through `os_haptic`, exactly as the on-screen keyboard does.

---

## 6. Placement

The Calculator has no phase. Proposed as **B3**, alongside the Calendar/Notes blocker and
ahead of Phase 5 — it shares their character: self-contained, no radio, no new hardware.

---

## 7. Decided during the build

**`2nd` is in**, as the reference has it: it swaps the six trigonometric and hyperbolic
functions for their inverses. iOS also reshuffles a couple of others; those were left
alone rather than invented.

**The display shows the expression, not just a number** — this is a deliberate departure
from the reference. iOS can show a bare number because its basic mode executes as you
type; once there are parentheses and functions, a user building `sin(30)+2` who can only
see `30` is flying blind. The result replaces the expression when `=` is pressed. If the
number-only behaviour is wanted instead, it is a change in one function.

**What has not been verified:** none of this has run on hardware. The engine is covered by
60-odd host assertions, but every claim about layout, glyph legibility at 18 px, and
whether rotation actually rebuilds the keypad is arithmetic and reading — not observation.
