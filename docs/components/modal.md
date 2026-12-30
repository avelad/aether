# Modal

A modal opens over the screen to ask or show something, and the screen waits
behind it.

![A sheet with two options](img/modal_sheet.png)

| Kind | For |
| --- | --- |
| `OS_MODAL_SHEET` | Options and choices, against the bottom |
| `OS_MODAL_CENTRE` | A question or a short form, in the middle |

## Guidelines

- It returns the card: fill it as any column.
- Tapping outside closes it, and so does closing the app. Ask `os_modal_is_open()` instead of keeping a flag.
- One at a time: opening a second one closes the first.
- To ask before deleting, use a [confirmation](confirmation.md). To filter or sort, [`os_choice_open()`](filter-sort.md).
- What needs more than a few lines is a screen of its own.

## Examples

### A short form

![A form in the middle](img/modal_centre.png)

## API

[os_modal.h](../../components/os_modal/include/os_modal.h)
