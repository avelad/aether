# Tabs

Tabs move between the two to five sections of a screen.

![Three tabs, one with a count](img/tabs.png)

## Guidelines

- Each tab is a different kind of thing: devices, frames, keys. To narrow one list, use [filter and sort](filter-sort.md).
- An app always opens on its first tab.
- They share the width, use a smaller text where a language needs it, and scroll sideways when even that does not fit.
- In landscape, where height is short, put the tabs in the same row as the chips and give them `lv_obj_set_flex_grow(tabs, 1)`.

## API

[os_tabs.h](../../components/os_tabs/include/os_tabs.h)
