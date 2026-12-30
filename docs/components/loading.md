# Loading

A ring says that something is on its way. It turns while nobody knows how long is
left, and fills with the percentage when somebody does.

![A download with its percentage](img/loading.png)

![A page that waits](img/loading_page.png)

| Where | Use |
| --- | --- |
| Instead of a list | `os_loading_page()` |
| In a part of the screen | `os_loading_row()` |
| Beside a line of text | `os_loading()` with `OS_LOADING_SMALL` |

## Guidelines

- Show a percentage only when it is measured. `OS_LOADING_UNKNOWN` turns the ring.
- A screen that listens for as long as it is open shows the ring only while its list is empty.
- Say how long the first one takes when it is more than a few seconds.
- A bar is a quantity (a battery, a level), never a wait.
- The ring appears after 0.3 s, so what is quick does not flash.

## The line of a download

```c
static os_fmt_rate_t s_rate;   /* zeroed when it starts */

const uint32_t speed = os_fmt_rate(&s_rate, done, esp_timer_get_time());
os_fmt_transfer(text, sizeof text, done, total, speed);
os_loading_update(s_wait, (int)(done * 100 / total), NULL, text);
```

## API

[os_loading.h](../../components/os_loading/include/os_loading.h)
