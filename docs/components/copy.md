# Copy

Copying puts a value on the clipboard and says so.

![A value that was copied](img/copy.png)

## Guidelines

- Let the person hold what they may want elsewhere: an identifier, an address, coordinates. Every `os_pair()` of a [card](card.md) does it already.
- A text copied with a button goes through `os_copy()` too, so that no copy is silent.
- Do not use `os_copy_on_hold()` inside a row that opens something: it takes the row's taps.

## API

[os_copy.h](../../components/os_copy/include/os_copy.h)
