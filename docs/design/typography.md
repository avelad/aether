# Typography

Four sizes of one typeface, Roboto, with every character of the six languages.

![The sizes of the system](../components/img/label.png)

| Font | Size | For |
| --- | --- | --- |
| `aether_font_20` | 20 px | Details, units, the line under a name |
| `aether_font_26` | 26 px | What is read: names, texts, buttons |
| `aether_font_32` | 32 px | Titles |
| `aether_display_48`, `aether_display_64` | 48 and 64 px | A big reading: a clock, a temperature, a bearing |

## Guidelines

- Start at 26. Go down to 20 only for what goes with something else.
- The display sizes are for figures. They have no accents, so never write words with them.
- Do not write long texts in capitals.
- German needs up to 40 % more width than English. Let texts wrap, and names [move sideways](../components/label.md).
- LVGL's own Montserrat fonts have no accents. Do not use them.

## Checking it

This opens every app in the six languages and looks for characters that cannot be
drawn and texts that do not fit:

```bash
./sim/build/aether_sim --audit-fonts
```
