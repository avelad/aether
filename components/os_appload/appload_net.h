/* The running app's sockets (appload_net.c), and what os_tls and the ping of
 * os_net share with them. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <sys/types.h>

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "os_tls.h"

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
/* Whether that address is the local network's, or the device's own. */
bool appload_net_is_lan(const struct sockaddr_in *to);
/* Whether the manifest lets the app reach `to`; if not, errno is EACCES. */
bool appload_net_may_reach(const struct sockaddr *to, socklen_t len);

/* --- the same without ever waiting, for the task that serves os_request and
 * os_ws (appload_web.c). Inside enter(). */

typedef struct appload_dns appload_dns_t;
appload_dns_t *appload_net_ask(const char *host, uint16_t port); /* NULL: no memory */
/* False until there is an answer; then the addresses, or NULL when there are
 * none. They last until forget(). */
bool appload_net_answer(appload_dns_t *d, const struct addrinfo **out);
void appload_net_forget(appload_dns_t *d);
/* A held socket that is connecting, or -1 with errno. hang_up() ends it. */
int appload_net_dial(const struct addrinfo *to);
int appload_net_dialled(int fd); /* 0, or -1 with errno: EINPROGRESS for not yet */
void appload_net_hang_up(int fd);
/* A held socket that listens on `port` of every address, or -1 with errno;
 * *port is the one it got when 0 was asked for. */
int appload_net_door(uint16_t *port);
/* The next one who comes in by it, held, or -1 with errno: EWOULDBLOCK when
 * nobody waits, EBADF once the person has said no more. */
int appload_net_let_in(int door, struct sockaddr_in *from);
bool appload_net_knocks(int door); /* somebody waits */

/* TLS over such a socket, which stays the caller's. `cfg` is a whole one or NULL. */
os_tls_err_t appload_tls_new(int fd, const char *host, const os_tls_cfg_t *cfg, os_tls_t **out);
/* A step of the handshake. 0 when it is over, with *err; the poll() events it
 * waits for; or APPLOAD_TLS_AGAIN when it waits for nothing. */
#define APPLOAD_TLS_AGAIN ((short)-1)
short appload_tls_shake(os_tls_t *c, const char *host, const uint8_t *pin, os_tls_err_t *err);
/* One read or one write, as os_tls_read(): EWOULDBLOCK when it would wait. A
 * write that would is repeated with the same bytes. */
int appload_tls_try(os_tls_t *c, void *in, const void *out, size_t n);
void appload_tls_free(os_tls_t *c);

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
