# Dropdown

A dropdown chooses one of five answers or more, in a form.

![A dropdown](img/dropdown.png)

## Guidelines

- For fewer answers, use [chips](chip.md): all of them are in view.
- The answers are lines of one text. Order them as the person expects: by size, by time, by name.
- `os_dropdown_fit()` makes it as wide as its longest answer, for the end of a line of settings.

## Reading it

```c
static void period_cb(lv_event_t *e)
{
    s_period = lv_dropdown_get_selected(lv_event_get_target(e));
}
```

## API

[os_dropdown.h](../../components/os_dropdown/include/os_dropdown.h)
