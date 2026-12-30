# Internet

There are three ways, and none needs a task: the system does the work, and a timer
of the app reads the result.

| To | Use |
| --- | --- |
| Download a small text over `https://` | `os_http.h` |
| Make any other request | `os_request.h` |
| Keep a connection open | `os_ws.h`, a WebSocket |

The manifest names `internet`, in `requires` or in `uses`, and `lan` for an address
of the local network.

## A small text

```c
#include "os_http.h"

os_http_get("https://example.org/orbits.csv", 32 * 1024);   /* at most 32 KB */

static void tick(lv_timer_t *t)
{
    os_http_t r = {.size = sizeof r};
    if (os_http_result(&r)) {
        os_appdata_write("orbits", r.text, r.len);
        os_http_stop();
    } else if (r.state != OS_HTTP_BUSY) {
        show_error(r.state, r.status);
    }
}
```

One at a time, up to 256 KB. It is the whole text or an error, never half of it.
Check that it is what you expected before it replaces the copy you have: the login
page of a hotel's Wi-Fi is a good answer too.

## Any request

Every method, headers, a body, `http://`, files, and up to sixteen open at once:

```c
#include "os_request.h"

static const char *const HEADERS[] = {"Content-Type: application/json", NULL};

s_request = os_request_open(&(os_request_cfg_t){
    .size = sizeof(os_request_cfg_t),
    .url = "https://example.org/api/light",
    .method = "PUT",
    .headers = HEADERS,
    .body = json,
    .body_len = strlen(json),
    .max = 16 * 1024,
});

static void tick(lv_timer_t *t)
{
    os_request_info_t i = {.size = sizeof i};
    if (!s_request || os_request_info(s_request, &i) < OS_REQUEST_DONE) {
        return;
    }
    if (i.state == OS_REQUEST_DONE && i.status == 200) {
        show(os_request_body(s_request, NULL));
    }
    os_request_close(s_request);
    s_request = NULL;
}
```

- `OS_REQUEST_DONE` means that the whole answer came. A 404 is an answer: look at `status`.
- The body goes to memory (`max`, up to 4 MB), to a file (`save_path`), or piece by piece with `os_request_read()`.
- Put a value into a URL with `os_request_escape()`.
- A machine at home with a certificate of its own takes `tls`, as in [Sockets and TLS](sockets.md#an-encrypted-connection).
- Redirects are followed, and a key in your headers never goes to another server.

## A connection that stays open

```c
#include "os_ws.h"

s_ws = os_ws_open(&(os_ws_cfg_t){.size = sizeof(os_ws_cfg_t), .url = "wss://example.org/live"});
os_ws_send_text(s_ws, "{\"subscribe\": \"door\"}");

static void tick(lv_timer_t *t)
{
    os_ws_msg_t m = {.size = sizeof m};
    while (os_ws_next(s_ws, &m)) {
        show(m.data, m.len);
    }
}
```

It does not connect again by itself. When `os_ws_info()` says that it closed, wait a
second, then two, then four, up to a few minutes.

## Being a good guest

Every device with the app asks the server on its own. One that finds them too many
will block them all.

- Keep what you download, with its time, and ask again only when there may be something new.
- On 403 or 404, stop. On 429 or 503, wait at least 15 minutes, also after the app is closed and opened.
- Never put the person's position or name in a URL, unless they asked for exactly that.

## API

[os_http.h](../../components/os_appload/include/os_http.h)

[os_request.h](../../components/os_appload/include/os_request.h)

[os_ws.h](../../components/os_appload/include/os_ws.h)
