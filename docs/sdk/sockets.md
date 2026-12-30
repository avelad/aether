# Sockets and TLS

For any protocol that [HTTP, WebSocket](internet.md) and [MQTT](server.md) do not
cover.

## Without a task

`os_conn.h` is one TCP connection, in the clear or over TLS, that the system opens
and moves. The app reads and writes from a timer.

[os_conn.h](../../components/os_appload/include/os_conn.h)

## The C library's sockets

TCP and UDP, client and server, IPv4 and IPv6. Code written for them elsewhere
builds as it is, with `<sys/poll.h>` in place of `<poll.h>`. The calls go in a task
of the app's:

```c
static void ask(void *arg)
{
    struct addrinfo want = {.ai_socktype = SOCK_STREAM}, *to = NULL;
    if (getaddrinfo("192.168.1.20", "9100", &want, &to) == 0) {
        int s = socket(to->ai_family, to->ai_socktype, 0);
        if (s >= 0 && connect(s, to->ai_addr, to->ai_addrlen) == 0) {
            send(s, "hello", 5, 0);
        }
        if (s >= 0) {
            close(s);
        }
        freeaddrinfo(to);
    }
    vTaskDelete(NULL);
}
```

The manifest decides what they reach. A call it does not cover fails with `EACCES`:

| Name | Lets the app |
| --- | --- |
| `internet` | Reach public addresses |
| `lan` | Reach the local network, and receive UDP |
| `server` | Accept connections |

- On the task of the screen nothing waits: what would wait fails with `EWOULDBLOCK`.
- When the app closes, every call returns with `ECONNABORTED`. Leave the loop then.
- Up to 16 sockets at a time.

## An encrypted connection

```c
#include "os_tls.h"

os_tls_t *c;
if (os_tls_open("example.org", 443, NULL, &c) == OS_TLS_OK) {
    os_tls_write(c, request, len);
    int got = os_tls_read(c, buf, sizeof buf);   /* 0: the server closed */
    os_tls_close(c);
}
```

The certificate is always checked. For a machine at home that signs its own, give its
authority (`ca_pem`) or its fingerprint (`pin`). `os_tls_fingerprint()` reads it, so
that the person can compare it once.

The task needs a stack of `OS_TLS_STACK` bytes. Opening a connection takes about a
second.

## Is there a network?

`os_net_status()` says what kind of connection there is, and `os_net_ping_start()`
how far somebody is.

## API

[os_tls.h](../../components/os_appload/include/os_tls.h)

[os_net.h](../../components/os_appload/include/os_net.h)
