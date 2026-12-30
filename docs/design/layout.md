# Layout

The system draws the status bar and the *Back* and *Home* buttons. The rest of the
screen is the app's.

![The screen upright and sideways](img/screen.svg)

| Screen | Upright | Sideways |
| --- | --- | --- |
| TFT | 540 × 1024 | 1072 × 492 |
| TFT with the camera hole (V1) | 540 × 984 | 1072 × 492 |
| AMOLED | 568 × 1088 | 1136 × 520 |

Never write these numbers in the code. Use percentages and
[columns that grow](../components/layout.md), and ask for the resolution when a
drawing needs it.

## Distances

![The five distances](img/spacing.svg)

Two pixels are one *dp*: a 48 dp target in Material Design is 96 px here.

## Both orientations

Every screen works upright and sideways: with the keyboard attached, the device is
used on its side.

- Sideways there is half the height. Put tabs and chips in one row, and buttons beside the content instead of under it.
- A page that may not fit goes in an `os_scroller()`.
- When the arrangement is different, not only narrower, build the screen again when it turns:

```c
static void on_resize(lv_event_t *e)
{
    (void)e;
    if (os_wide() != s_wide) {
        s_wide = os_wide();
        os_view_redraw(render);   /* render() clears the root and draws it again */
    }
}

lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
```

## The ground

Do not paint it. The system does: black on the AMOLED, where a black pixel is off,
and nearly black on the TFT.
