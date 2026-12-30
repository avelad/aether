# Button

A button runs an action from the screen it is on. There are four kinds, and the
kind tells the person how much the action matters.

![Button kinds](img/button.png)

| Kind | Use it for |
| --- | --- |
| Main | What the screen is for, in the app's accent. One per screen. |
| Normal | Everything else that can be done from here. |
| Quiet | The way out nobody needs to look for: *Not now*. |
| Danger | What cannot be undone. |

## Guidelines

- Name it with a verb: *Save*, *Search*, *Try again*. [`os_word()`](../design/words.md) has the common ones in six languages.
- In a pair, the button that accepts is on the right.
- A button is as wide as its parent, or shares the width of a row. A long text takes a second line.
- When a button is off, say on the screen what is missing.
- Ask with a [confirmation](confirmation.md) before deleting something for good.

## Examples

### Two buttons in a row

![A row of buttons](img/button_row.png)

### With a symbol

![A button with a symbol](img/button_symbol.png)

### Off until something is chosen

![A disabled button](img/button_disabled.png)

## API

[os_button.h](../../components/os_button/include/os_button.h): `os_button`, `os_buttons`, `os_button_set_text`, `os_button_set_icon`, `os_button_set_fill`, `os_button_fit`, `os_button_bare`
