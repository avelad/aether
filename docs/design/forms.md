# Forms

![Two fields](../components/img/field.png)

## Which control

| To ask for | Use |
| --- | --- |
| A name, a number, a password | [Field](../components/field.md) |
| Yes or no, at once | [Switch](../components/switch.md) |
| One of two to four | [Chips](../components/chip.md) |
| One of five or more | [Dropdown](../components/dropdown.md) |
| A quantity by feel | [Slider](../components/slider.md) |

## Guidelines

- Ask for the least. Fill in what can be known, and say which fields may be left empty.
- One column, in the order a person would say it.
- Put the form in an `os_scroller()`: the keyboard takes half the screen, and the field being edited moves into view.
- Do not open the keyboard by yourself, unless the screen is only for typing.
- Check when the person saves. Say what is wrong under the field, and what would be right.

## Saving and leaving

Settings with switches and dropdowns apply at once and have no *Save*. A form with
fields has *Cancel* and *Save*, in that order.

*Back* on a form with changes asks before losing them, and asks nothing when there
are none:

```c
static bool form_back(void)
{
    return os_view_ask(changed());
}

static const os_view_t FORM = {.on_create = form_create, .on_back = form_back};

static void save_cb(lv_event_t *e)
{
    (void)e;
    if (save()) {
        os_view_close();
    }
}
```
