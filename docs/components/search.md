# Search

Search narrows a list as the person types.

![A search with something in it](img/search.png)

## Guidelines

- Say what is searched: *Search sensors*.
- Leave it out while the list is empty: there is nothing to look for.
- Match without accents or capitals, and in every line the row shows.
- When nothing matches, show an [empty state](empty-state.md) that says so.

## Reading it

`changed` gets every letter, and the cross that clears it:

```c
static void search_cb(lv_event_t *e)
{
    show_matching(lv_textarea_get_text(lv_event_get_target(e)));
}
```

## API

[os_field.h](../../components/os_field/include/os_field.h): `os_search`
