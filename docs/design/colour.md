# Colour

An app brings **one colour**, its accent: the one of its icon on Home. Everything
else comes from the palette in `os_palette.h`.

```c
#define C_ACCENT 0x2dd4bf

os_button_main(page, T(T_SCAN), C_ACCENT, scan_cb, NULL);
os_label(page, T(T_LAST_HEARD), &aether_font_20, OS_C_DIM);
```

The accent goes on the tab in view, the chips that are on and the main button. A
glance at the screen then says which app it is and what can be done.

## Surfaces and text

![Surfaces and greys](img/neutrals.svg)

Do not use `OS_C_FAINT` for anything a person needs to read.

## States

![Colours of the states](img/states.svg)

| Colour | Means | Does not mean |
| --- | --- | --- |
| Green | Works, connected, strong | Selected |
| Amber | Needs attention | Busy |
| Red | Failed, or cannot be undone | Weak, old, empty |
| Grey | Weak, off, unknown | |

Never say something with colour alone: put a word, a figure or a symbol beside it.

## Colours that are data

The bands of a resistor, the channels of a plot or the planets of a map are data.
They stay in the app, with a name:

```c
#define C_SKY 0x0d1b3a
```

For text over any fill, `os_palette_on(fill)` answers with dark or white, whichever
reads better.
