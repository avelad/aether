# Filter and sort

Two chips over a list, filter first. While the list is as it comes, they say
*Filter* and *Sort*; when it is not, the chip is lit and names the choice, so a
list that hides rows says so.

![Filter in use, sort at rest](img/filter.png)

Each one opens a sheet with its questions.

![The sheet of a filter](img/choice.png)

## Guidelines

- Put *Filter* over what hides rows, and [chips](chip.md) or [tabs](tabs.md) for what a person goes back and forth between.
- An answer names what one gets: *Signal*, not *Sort by signal*.
- One question with one answer closes the sheet on the tap. Several questions, or answers that add up (`.several`), keep it open until *Close*.
- Remember the order between openings, and never the filter: a list still filtered from another day looks broken.

## Examples

### A list that the filter left empty

![The way out of a filter](img/filter_empty.png)

### Remembering the order

An app from the card keeps it with its [own settings](../sdk/storage.md); a
built-in one uses `os_sort.h`.

```c
static void sorted(int group, int index, void *user_data)
{
    s_by = index;
    os_appdata_write("order", &s_by, sizeof s_by);
    show_list();
}
```

## API

[os_chips.h](../../components/os_chips/include/os_chips.h): `os_chip_filter`, `os_chip_filter_clear`, `os_choice_kind_t`, `os_choice_group_t`, `os_choice_cb_t`, `os_choice_open`
