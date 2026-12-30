# Layout

Rows, columns and boxes to put the rest in. They start with no fill, border or
margins, and let taps through to what holds them.

![Two rows in a column](img/layout.png)

| For | Use |
| --- | --- |
| Things one under another | `os_column(parent, gap)` |
| Things side by side | `os_row(parent, gap)` |
| Rows that wrap | `os_flex(parent, flow, gap)` |
| The part of a page that scrolls | `os_scroller(parent, gap)` |
| A place of a size you set | `os_box(parent)` |
| The same with a colour | `os_box_fill(parent, colour, radius)` |

## Guidelines

- Leave `OS_MARGIN` (32 px) at both sides of the screen, and `OS_TOUCH_GAP` (16 px) between two things that are tapped. The other [distances](../design/layout.md) are few on purpose.
- A box that answers a tap or a swipe says so with `lv_obj_set_clickable(box, true)`.
- Do not paint the ground of a screen: the system does, and it differs with the panel.
- `os_wide()` says whether the screen is held sideways.

## A whole screen

```c
static void on_create(lv_obj_t *root)
{
    lv_obj_t *page = os_column(root, OS_TOUCH_GAP);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_hor(page, OS_MARGIN, LV_PART_MAIN);

    lv_obj_t *tabs = os_tabs(page, C_ACCENT);
    os_tab(tabs, T(T_DEVICES), true, tab_cb, (void *)0);
    os_tab(tabs, T(T_KEYS), false, tab_cb, (void *)1);

    s_list = os_scroller(page, 0);   /* takes the height that is left */
}
```

## API

[os_box.h](../../components/os_box/include/os_box.h): `os_box`, `os_box_fill`, `os_flex`, `os_fill_width`, `os_scroller`, `os_scroll_to`, `os_wide`
