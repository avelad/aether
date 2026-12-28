/* The running app's sockets (appload_net.c), and what os_tls and the ping of
 * os_net share with them. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <sys/types.h>

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>

/* The stack's own functions, below the wrappers the app is given. */
#ifdef ESP_PLATFORM
#include "lwip/sockets.h"
#define NET(fn) lwip_##fn
#else
#define NET(fn) fn
#endif

/* A write to a connection the other end closed must not raise SIGPIPE on the
 * host; lwIP has no signals. */
#ifdef MSG_NOSIGNAL
#define NET_QUIET MSG_NOSIGNAL
#else
#define NET_QUIET 0
#endif

/* The app is opening: calls are accepted. On the LVGL task. */
void appload_net_begin(void);
/* The app is closing: from now on every call fails, and this returns once no
 * app task is inside one (true), or when one has not left in 3 s (false). */
bool appload_net_quiesce(void);
/* Whether a task is still inside a network call: it must not be deleted, the
 * stack holds pointers into its stack. Tells only after quiesce. */
bool appload_net_inside(const void *task);
/* Closes what the app left open, after its tasks are gone. The count. */
unsigned appload_net_end(void);

/* A call's first and last steps. enter() is false, with errno set, once the
 * app is closing. Every enter() that is true has its leave(). */
bool appload_net_enter(void);
void appload_net_leave(void);
bool appload_net_closing(void);
/* The LVGL task never waits for the network. */
bool appload_net_on_ui(void);

/* Inside enter(): the same as the app's calls, without the entry step. */
int appload_net_connect_to(const char *host, uint16_t port, int timeout_ms);
bool appload_net_hold(int fd); /* the app's own socket: keeps it until drop() */
void appload_net_drop(int fd);
void appload_net_close(int fd);
/* Waits for poll() events on a held socket, `deadline` in now_ms() time or 0
 * for ever. 0, or -1 with errno: EWOULDBLOCK when the time is up or the socket
 * does not wait, EBADF when the app closed it, ECONNABORTED when it closes. */
int appload_net_wait(int fd, short events, uint32_t deadline);
/* Whether a call on a held socket waits here and now, and until when. */
bool appload_net_waits(int fd);
uint32_t appload_net_limit(int fd, bool reading);
uint32_t appload_net_now(void);
/* Whether the manifest lets the app reach `to`; if not, errno is EACCES. */
/* Whether that address is the local network's, or the device's own. */
bool appload_net_is_lan(const struct sockaddr_in *to);
bool appload_net_may_reach(const struct sockaddr *to, socklen_t len);

/* --- appload_tls.c, appload_ping.c: the app opens; it has closed ------------- */

void appload_tls_begin(void);
/* `all_out`: what appload_net_quiesce() said. The count left open. */
unsigned appload_tls_end(bool all_out);

/* Whether the app takes connections, and how many are in. */
bool appload_net_serving(unsigned *guests);
/* The person's "stop": listeners close, guests are cut, and listen() fails
 * with EACCES until the app is opened again. */
void appload_net_stop_serving(void);

/* --- appload_serving.c: the status bar and the notice, on the LVGL task ----- */

void appload_serving_begin(void);
void appload_serving_end(void);
