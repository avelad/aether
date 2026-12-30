# Notice

A notice tells the person something while they go on. It stays on the screen and
asks nothing.

![The four kinds](img/notice.png)

## Guidelines

- One sentence: what happens, and what to do if there is something to do.
- Use `OS_NOTICE_BAD` for what failed, not for what is only weak or old.
- For something that needs an answer, use a [modal](modal.md).
- For something that must still be there when the person has left the app, send a [notification](../sdk/sound-notifications.md).

## When the Wi-Fi has the radio

An app that needs the radio the Wi-Fi is using shows `os_wifi_busy_page()` instead
of its list, or `os_wifi_busy_notice()` over a list that already has something. The
button turns the Wi-Fi off, and the system turns it on again when the app closes.

## API

[os_notice.h](../../components/os_notice/include/os_notice.h)
