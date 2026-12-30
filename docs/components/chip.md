# Chip

A chip is a small choice whose answers are worth seeing at once: a band, a
source, a unit.

![A choice of three bands](img/chips.png)

## Guidelines

- Two to five answers. For more, use a [dropdown](dropdown.md) in a form, or a chip that opens a sheet.
- A chip changes *which* things the screen shows. To change *what kind* of thing, use [tabs](tabs.md).
- To hide or order the rows of a list, use [filter and sort](filter-sort.md).
- `os_chips()` leaves the room between chips that a finger needs, and wraps them.

## Examples

### With a symbol, and one that is not possible now

![A chip with a symbol and a disabled one](img/chips_more.png)

## API

[os_chips.h](../../components/os_chips/include/os_chips.h): `os_chips`, `os_chip`, `os_chip_set`, `os_chip_icon`, `os_chip_disable`, `os_chip_tight`
