# Icons

The symbols are [Material Symbols](https://fonts.google.com/icons), outlined. Each
one is a text, so it goes wherever a label goes. Put `AETHER_SYM_` before the name.

```c
#include "aether_icons.h"

os_button_icon(row, OS_FACE_AETHER, AETHER_SYM_SEARCH, OS_C_BTN, search_cb, NULL);
os_label(row, AETHER_SYM_WARNING, &aether_icons_28, OS_C_WARN);
```

| Font | For |
| --- | --- |
| `aether_icons_20` | Beside a text of 20 px |
| `aether_icons_28` | List items and buttons |
| `aether_icons_40` | Home, and large tiles |

## Actions

![Symbols for actions](img/icons-actions.png)

## Objects

![Symbols for objects](img/icons-objects.png)

## Radio

![Symbols for radios and networks](img/icons-radio.png)

## State

![Symbols for states](img/icons-state.png)

## Guidelines

- One symbol, one meaning, in every app.
- A symbol alone is for what everybody knows. Put a word beside the rest.
- LVGL's `LV_SYMBOL_*` work in the text fonts, and in an icon button with `OS_FACE_LVGL`. Prefer the ones on this page.

## The icon of an app

A white drawing on transparency, up to 96 × 96 px, saved as `icon.png`. Aether puts
it on a tile of the app's colour. Draw it simple: on Home it is 45 px wide.
