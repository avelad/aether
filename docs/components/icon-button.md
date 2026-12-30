# Icon button

A round button with a symbol and no words, for an action everybody recognises:
add, search, copy, close.

![Icon buttons](img/button_icon.png)

## Guidelines

- Use one only when the symbol needs no explanation. Otherwise use a [button](button.md) with words.
- The screen's main action takes the accent; the rest take `OS_C_BTN`.
- The small one is drawn at 64 px and tapped at 88, for a header or a crowded row. Leave 24 px between two of them.
- The symbols are in [Icons](../design/icons.md).

## Examples

### Small, at the end of a row

![A small icon button](img/button_icon_small.png)

## API

[os_button.h](../../components/os_button/include/os_button.h): `os_face_t`, `os_button_icon`
