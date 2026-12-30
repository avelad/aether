# Switch

A switch turns something on or off, and it takes effect at once.

![Switches in a card](img/switch.png)

## Guidelines

- Name what is on when the switch is on: *Alerts*, not *Disable alerts*.
- The whole row is tapped, not only the switch.
- A change that needs a *Save* button is not a switch.
- To choose between two values that are not on and off, use [chips](chip.md).

## Reading it

`changed` gets `LV_EVENT_VALUE_CHANGED` from the switch:

```c
static void alerts_cb(lv_event_t *e)
{
    s_alerts = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
}
```

## API

[os_switch.h](../../components/os_switch/include/os_switch.h)
