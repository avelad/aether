# Loading, empty and error

A list with nothing in it has a reason. Find out which one it is, and say it.

![Empty because nothing came yet](../components/img/empty.png)

Ask in this order, and show the first that is true:

| Reason | Show |
| --- | --- |
| What it needs is off or missing | *Bluetooth is off*, what to do, and a button that does it |
| Something else is using it | *Joining a network*, with the [ring](../components/loading.md) and when it will be free |
| It is working on it | *Searching for networks*, with the ring and how long the first one takes |
| It failed | *Could not read this folder*, and *Try again* |
| A filter hides everything | *No sensor passes the filter*, and *Clear filters* |
| There is nothing | *No notes yet* |

```c
if (!radio) {
    os_empty(list, T(T_NO_RADIO), T(T_NO_RADIO_WHY));
} else if (failed) {
    os_chip_retry(os_empty(list, T(T_FAILED), NULL), C_ACCENT, retry_cb, NULL);
} else if (count == 0) {
    os_loading_page(list, T(T_LISTENING), T(T_FIRST_TAKES), C_ACCENT);
}
```

## Waiting

- Up to 0.3 s, show nothing. The ring waits by itself.
- With a known size, show the percentage, what has arrived and the time left.
- Keep what was already on the screen while it is brought up to date.
- An app that listens or measures while nobody touches it [keeps the screen on](../sdk/structure.md#keep-the-screen-on).

## Errors

- Say what happened and what to do: *The download arrived damaged. Try again.*
- No codes and no names of functions. Those go to the console, with `ESP_LOGE()`.
- Show it where it happened. A [notice](../components/notice.md) stays; a [modal](../components/modal.md) is for what needs an answer.
