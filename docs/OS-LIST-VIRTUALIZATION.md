# Continuous scrolling lists in LVGL 9.6

## Feasibility

A continuously scrolling list with bounded UI memory is feasible. LVGL 9.6
does not provide a virtual list that maps data indices to recycled rows,
but it provides the scroll events, coordinates, and child operations needed to
build one. Its documentation includes an example that creates rows near the
viewport and removes distant ones.

The implementation lives in `os_list`: it keeps a window of nearby rows,
creates rows entering the window, and deletes rows leaving it. This bounds the
number of LVGL objects. Reusing the same row objects is a later optimization
that requires each app to update an existing row's labels, styles, and actions.

## Behavior before virtualization

- `os_list` starts with 60 rows, or 20 for Meshtastic nodes. Each press of
  “Show more” increments `shown`, cleans the list, then recreates **every** row
  from zero to `shown`. UI memory and update time therefore grow as the user
  opens more pages. `os_list_update()` also recreates every shown row.
- Files, Gallery, and Music first store directory metadata in dynamic arrays.
  Virtualizing their UI reduces widget memory, but does not bound these arrays.
  Files and Gallery reserve `OS_DIR_NAME_MAX = 256` bytes for each entry name,
  plus type, size, and alignment.
- `os_list_row_cb` creates a row and its children. It neither returns the row
  nor offers a way to bind a new index to an existing row. Many actions store
  the index in LVGL event user data. This interface supports a create/delete
  window; actual object reuse needs a new callback contract.
- Some rows have explicit heights (96 px in Files and Music, 112 px in Notes),
  while others depend on content. Several use `os_swipe`. Gallery creates its
  empty-state object inside the list after `os_list_set()`. Meshtastic nodes
  change with search, sorting, incoming data, and elapsed time.
- The firmware uses LVGL 9.6.0, ESP heap allocation, and PSRAM. The simulator
  can verify behavior, but hardware is needed for realistic memory and frame
  time measurements.

## LVGL APIs examined

| API or event | Use | Constraint |
| --- | --- | --- |
| `LV_EVENT_SCROLL`, `LV_EVENT_SCROLL_END` | Move the mounted window during and after a gesture | Waiting until the end can leave a blank area during a fast swipe. |
| `lv_obj_get_scroll_y/top/bottom()` | Read the position and distance to each end | Elastic scrolling can report temporary out-of-range values. |
| `lv_obj_scroll_to_y()`, `lv_obj_scroll_by()` | Preserve the item under the finger when content changes | Corrections can fire another scroll event; guard against reentry. |
| `lv_obj_update_layout()` | Settle and measure row coordinates | Avoid calling it after every row. |
| `lv_obj_move_to_index()`, `lv_obj_delete()` | Insert and remove mounted rows | Sufficient for a create/delete window. |
| `LV_OBJ_FLAG_IGNORE_LAYOUT`, `lv_obj_set_y()` | Place rows at logical positions without flex | The list must then manage positions and content extent. |
| `lv_async_call()` | Defer work from an event | Cancel pending calls before destruction. |
| `LV_EVENT_GET_SELF_SIZE` | Basis for a custom widget with virtual height | Unnecessary complexity for the first implementation. |
| `lv_list` | Deprecated list widget | Creates ordinary text and button children; it does not virtualize them. LVGL recommends a flex column for ordinary lists. |

The official [infinite scrolling example](https://github.com/lvgl/lvgl/blob/v9.6.0/docs/src/common-widget-features/scrolling.mdx)
loads items near the viewport, deletes distant ones, updates layout, and
compensates for changes at the top. It proves the mechanics, but does not map
an absolute index into a large, finite data set. The [scroll
API](https://github.com/lvgl/lvgl/blob/v9.6.0/include/lvgl/core/lv_obj_scroll.h)
and [event API](https://github.com/lvgl/lvgl/blob/v9.6.0/include/lvgl/core/lv_event.h)
confirm this scope.

## What LVGL 9.6 changes

The [9.6 changelog](https://github.com/lvgl/lvgl/blob/v9.6.0/docs/src/changelog/CHANGELOG.mdx)
and [migration guide](https://github.com/lvgl/lvgl/blob/v9.6.0/docs/src/changelog/migration-v9-6.mdx)
do not introduce virtual rows or a recycling list. They deprecate `lv_list`
and recommend an ordinary flex column for non-virtual lists. `os_list` already
uses `lv_obj` and manages its own mounted window, so no replacement is needed.

The new `lv_label_set_max_lines()` can help constrain text inside a fixed-height
row if a design allows wrapping. Existing list labels use a single dotted
line, so adopting it would not reduce widget count or improve scrolling.
Faster software rendering may reduce frame time, but must be measured on the
ESP32-P4; it does not change UI memory use. Fixes for scroll direction detection
and scrollbar arithmetic are useful robustness improvements in LVGL itself.
The scrollbar fix does not remove the coordinate limit, so `os_list` keeps its
overflow check and paging fallback. The press/scroll activation guard also
remains necessary: the new directional gesture events do not describe whether
a tap started while inertial scrolling was still moving.

## Design decisions

1. Track the total item count, mounted indices, and viewport. Mount enough
   rows to cover the viewport plus a buffer on each side. Object count must
   depend on viewport size, not total items.
2. Start with fixed-height rows and an 8 px gap. Preserve a logical content
   extent so the scrollbar represents the entire list. Check `total × row
   pitch` against LVGL's coordinate range.
3. Shift the mounted window as the user scrolls, while guarding against
   reentry. Keep a row receiving the active touch until it is released.
4. Keep `os_list_set()` as a new data set that starts at the top.
   `os_list_update()` should preserve an anchor and refresh mounted rows.
   Sorting or insertion needs a stable app-provided identity because the same
   index may then refer to a different item.
5. Keep virtualization opt-in per list so each row height is explicit. All
   current callers have been migrated; new callers must choose a fixed height
   and check their touch interactions before enabling it.

### Actual row-object reuse

A later interface could use `create(parent, type) -> lv_obj_t *` and
`bind(row, index, data)`. `os_list` would retain a small pool and rebind its
objects. Binding must replace event indices and reset swipe state, focus,
animations, translations, and row-specific styles. Different row shapes may
need separate pools or a uniform structure. This reduces allocation churn;
the create/delete window already bounds peak widget memory.

## Risks and validation

- **Variable heights:** `index × pitch` creates gaps or overlaps if a row
  grows. Migration requires a verified fixed height or measured heights and
  prefix sums. Test long names and all supported languages.
- **Touch and lifetime:** removing a pressed, focused, or swipe-open row can
  lose a click or leave an invalid reference. Keep the active row or close its
  interaction before removing it.
- **Changing data:** deletion, sorting, and insertion change what an index
  means. Preserve a stable anchor. Meshtastic should refresh only mounted rows
  when its data revision changes.
- **Total memory:** widget virtualization does not virtualize metadata,
  thumbnails, or decoded files. Measure LVGL objects, internal heap, PSRAM,
  and the largest free block separately.
- **Validation:** exercise 100, 1,000, and 5,000 synthetic entries; fling in
  both directions, open a detail and return, delete near either end, and
  change filters, sorting, and language. Peak UI object count and UI heap use
  should stay approximately constant. Confirm frame times and memory on
  hardware; the simulator cannot reproduce SD latency or ESP heap limits.

Automatically loading another page at the bottom would remove the button,
but retain accumulating widgets and repeated rebuilding. It would not meet
the bounded-memory goal.

## First implementation and verification

`os_list_set_virtual(list, row_height)` now enables an opt-in fixed-height
window. The list keeps a transparent child with the full logical height and
positions mounted rows at their absolute indices. Scroll and size events move
the window; eight extra rows on either side reduce churn. A row currently
receiving a touch is retained until it can be removed safely. If the logical
height exceeds LVGL's coordinate range, the list falls back to paging.

Every current `os_list` consumer now enables this mode: Alarms (108 px),
Contacts, Files, Gallery, the Music library and queue (96 px), Notes (112 px),
and Meshtastic nodes and conversations (144 px). Meshtastic cards use a fixed
height so changes in message text cannot overlap neighboring rows. None of
these lists shows a “Show more” button while its logical height fits LVGL's
coordinate range. `os_swipe` clears its weak references when a row is deleted
by scrolling.

`os_list_click_blocked()` is the shared activation guard. Row callbacks use it
before opening or deleting an item. The list records scroll events and whether
a press began during movement or the 120 ms settling interval. It also checks
the touch's displacement. A finger that stops a moving list therefore cannot
open or delete the item beneath it; a later tap can. The guard also works if a
list falls back to paging because its logical height exceeds the coordinate
range.

The simulator rendered a directory with 1,000 files at the top, after three
and twelve downward drags, and at the final entry after a direct jump to the
bottom. No blank rows were visible; tapping a row after scrolling opened the
correct file. The full screen contained 152 LVGL objects at the top, 215 after
three and twelve drags, and 152 at the end. These are screen-wide object counts,
not isolated `os_list` counts, but they show that the live widget tree did not
grow with the distance scrolled. The same scrolling path and a swipe-open row
followed by vertical scrolling passed under AddressSanitizer.

The permanent `--test-os-list` simulator check builds 5,000 synthetic rows,
jumps to indices 0, 500, 2,500, and 4,999, checks the mounted child bound and
row identity, then replaces the data set and verifies the reset. It is also
part of `test/ui/run.sh`.

The broad simulator smoke sweep opened and scrolled all 27 apps in both
orientations without crashing. It still exits with existing scroll and touch
audit failures outside `os_list`. A 160-entry fixture was checked in Files,
Gallery, and Music; their screenshots show spaced rows after a long drag.
Hardware heap use and frame times have not yet been measured. Metadata arrays
still grow with the item count, even though LVGL row objects do not.
