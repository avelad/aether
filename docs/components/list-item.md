# List item

One row of a list: a symbol, a name, a dim line under it, and a reading at the
right.

![Three rows with their signal](img/item.png)

## Guidelines

- The name goes first and moves sideways when it does not fit. The line under it is cut, its parts joined with ` · `.
- Put the reading (signal, distance, age) in `os_item_side()`.
- Add the arrow only when the row leads to another screen.
- A row that can be deleted sets `.deleted`: swiped aside, it shows a red button.
- When the person comes back from the detail, call `os_scroll_to()` on the row they had opened.
- For a block of figures about one thing, use a [card](card.md).

## Examples

### The one in use, and a third line

![A chosen row and one with three lines](img/item_chosen.png)

## API

[os_item.h](../../components/os_item/include/os_item.h)
