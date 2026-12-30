# Label

Text on the screen, in one of the [sizes of the system](../design/typography.md).

![The four sizes](img/label.png)

## Guidelines

- `os_label()` is as wide as its text. `os_label_wrap()` is as wide as its parent, on the lines it needs.
- A name that may be long moves sideways with `os_label_scroll()`: a person, a network, a file.
- What is read whole elsewhere is cut with `os_label_cut()`: a preview, a line of details.
- Call either one once the label has its width.

## Examples

### On as many lines as it needs

![A text that wraps](img/label_wrap.png)

## API

[os_label.h](../../components/os_label/include/os_label.h)
