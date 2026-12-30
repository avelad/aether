# Confirmation

A confirmation asks before something is lost for good: what will happen, to what,
and what goes with it.

![A question before deleting](img/confirm.png)

| Verb | When |
| --- | --- |
| `OS_CONFIRM_DELETE` | It is gone from the device |
| `OS_CONFIRM_REMOVE` | It leaves this list, and what it stands for stays |
| `OS_CONFIRM_FORGET` | A network, a paired device, a profile |
| `OS_CONFIRM_CLEAR` | The contents go and the thing stays |
| `OS_CONFIRM_FORMAT` | A card: everything on it goes |

## Guidelines

- Ask only about what a tap cannot bring back. Taking a favourite off a list needs no question.
- A row swiped aside deletes with its red button and asks nothing: the swipe was the first step. A folder still asks, because it takes with it what it does not show.
- Leave `.detail` out to say *This cannot be undone*.
- If it then fails, say so with `os_confirm_failed()`.

## Leaving an editor

Going back asks *Discard the changes?*, and only when something changed:

```c
static bool editor_back(void)
{
    return os_view_ask(changed());   /* the view's on_back */
}
```

A form that has just saved ends with `os_view_close()`, which asks nothing.

## API

[os_confirm.h](../../components/os_confirm/include/os_confirm.h)
