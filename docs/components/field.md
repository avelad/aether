# Field

A field takes a text, a number or a password, with its name over it.

![Two fields](img/field.png)

The kind sets the keyboard, the capitals and whether the text is hidden:

| Kind | For |
| --- | --- |
| `OS_FIELD_NAME` | Names, messages, descriptions: sentence capitals |
| `OS_FIELD_TEXT` | What is taken literally: an address, a file, a user, a key |
| `OS_FIELD_NUMBER` | The numeric keypad |
| `OS_FIELD_SECRET` | Hidden, with an eye that shows it |
| `OS_FIELD_PIN` | Digits, hidden with no eye |
| `OS_FIELD_LONG` | Prose on several lines |

## Guidelines

- Say what is wrong under the field, and what would be right: *Between 1 and 65535*.
- Put the unit in the field with `os_field_unit()`, not in its name.
- To look for something in a list, use [search](search.md).
- [Forms](../design/forms.md) covers the order of the fields, saving and leaving.

## Reading it

```c
lv_obj_t *name = os_field(form, T(T_NAME), OS_FIELD_NAME, "", 24, C_ACCENT);
lv_obj_add_event_cb(name, saved_cb, LV_EVENT_READY, NULL);   /* Enter */

const char *text = lv_textarea_get_text(name);
```

`OS_FIELD_LONG` has no Enter: call `os_input_hide()` when the person is done.
Deleting a field, or closing the app, releases it.

## Examples

### What is wrong with it

![A field with an error](img/field_error.png)

### A password

![A password](img/field_secret.png)

## API

[os_field.h](../../components/os_field/include/os_field.h): `os_field_kind_t`, `os_field`, `os_field_unit`, `os_field_error`
