# Card

A card groups the figures or the settings of one thing.

![A card with three figures](img/card.png)

## Guidelines

- `os_pair()` is a line of a card: what it is, dim, and its value at the right. Holding it copies the value.
- Colour a value only when it needs attention: `OS_C_WARN`, `OS_C_BAD`.
- `os_card_rows()` is a card whose rows reach its edges, each with its own margins: for rows that answer a tap.
- `os_card_ground()` gives the colour and the corners of a card to an object that is something else already: a list, a panel over a map.
- A card has no border, and no colour of its own: `npm run lint:ui` refuses one made by hand. A warning is an [`os_notice()`](notice.md).
- A row of a list is a [list item](list-item.md), not a card.

## API

[os_box.h](../../components/os_box/include/os_box.h): `os_card`, `os_card_rows`, `os_card_ground`, `os_pair`
