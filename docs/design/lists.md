# Lists and navigation

Most apps are a list and the detail of one row.

![A list](../components/img/item.png)

## The parts of a list screen

From top to bottom:

1. [Tabs](../components/tabs.md), when the app has several sections.
2. [Chips](../components/chip.md) to choose a source or a band, and [filter and sort](../components/filter-sort.md).
3. The rows, in an `os_scroller()`.

Leave out what the app does not need. A list of ten rows needs no search and no
filter.

## Opening one

A detail is a view over the list. *Back* returns to it.

```c
static const os_view_t DETAIL = {.on_create = detail_create};

static void open_cb(lv_event_t *e)
{
    s_open = (int)(intptr_t)lv_event_get_user_data(e);
    os_view_push(&DETAIL);
}
```

- The row has an arrow: `os_item_arrow()`.
- On the way back the list is where it was, with the row that was opened in view: `os_scroll_to(row)`.
- Sideways, when there is room, show the detail beside the list, and mark its row with `.chosen`. That row has no arrow.
- Without a card or a connection, *Back* still works.

## A list that changes by itself

Radios bring new rows all the time.

- Update the figures of the rows that are there. Do not build the list again while somebody is looking for something in it.
- Do not reorder it under a finger.
- When it holds a lot, let the person [filter and sort](../components/filter-sort.md) it.

## What an app remembers

An app always opens in the same way: on its first tab, with the whole list.

| Remember | Do not remember |
| --- | --- |
| The order of a list | The tab in view |
| Settings: a band, a channel, units | The filter and the search |
| What the person made: favourites, names | The place in the list, an open sheet, a pause |

A filter left on from another day hides things, and the list looks broken. An order
hides nothing.

An app opened from a notification or from Maps goes straight to what was tapped.

## Deleting

Every row that can be deleted is swiped aside, and shows a red button. It is also
deleted from its detail, with a [confirmation](../components/confirmation.md).
