# Empty state

An empty state says that a list has nothing in it, and why.

![An empty list](img/empty.png)

## Guidelines

- The title says what is missing. The line under it says why, or what to do.
- Leave the second line out when the button that adds the first one is on the same screen.
- Something still to come is not empty: use [loading](loading.md).
- Never say that there is nothing when nobody looked. [Loading, empty and error](../design/states.md) has the text for each cause.
- Create it inside the list, not beside it.

## Examples

### It could not be read

![An error with a way to try again](img/empty_retry.png)

## API

[os_empty.h](../../components/os_empty/include/os_empty.h)

[os_chips.h](../../components/os_chips/include/os_chips.h): `os_chip_retry`
