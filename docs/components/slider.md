# Slider

A slider sets a quantity by dragging, when the exact figure matters less than the
effect.

![A slider with its name](img/slider.png)

## Guidelines

- Name it, and show its value when the figure means something.
- For an exact number, use a [field](field.md).
- Do not add one for the volume. The person sets it in the control centre, and the API has no call for it.

## Reading it

`changed` gets `LV_EVENT_VALUE_CHANGED` all along the drag. Listen to
`LV_EVENT_RELEASED` for what is only worth doing at the end, such as saving.

```c
static void level_cb(lv_event_t *e)
{
    s_level = lv_slider_get_value(lv_event_get_target(e));
}
```

## API

[os_slider.h](../../components/os_slider/include/os_slider.h)
