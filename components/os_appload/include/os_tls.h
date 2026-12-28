/*
 * os_tls — an encrypted connection, for an app from the card.
 *
 * TLS 1.2 over a socket: what is under https, wss, mqtts, imaps and the rest.
 * For the manifest's words, and for how waiting works, see os_net.h.
 *
 *     os_tls_t *c;
 *     if (os_tls_open("example.org", 443, NULL, &c) == OS_TLS_OK) {
 *         os_tls_write(c, request, n);
 *         int got = os_tls_read(c, buf, sizeof buf);    0: the server closed
 *         os_tls_close(c);
 *     }
 *
 * WHO IS ANSWERING. By default the server's certificate must come from a
 * public authority and carry `host`'s name. A machine at home seldom has one:
 * give `ca_pem` when it has its own authority, or `pin` when it has nobody's,
 * which accepts that one certificate and no other. os_tls_fingerprint() reads
 * the pin of a server so the person can compare it once; there is no way to
 * talk to a server without checking it.
 *
 * In a task of the app's, never on the LVGL task: the handshake is
 * about a second of arithmetic. That task needs a stack of OS_TLS_STACK bytes. One
 * task may read while another writes. Closing the app closes the connection.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_TLS_STACK 5120 /* bytes, for a task that opens a connection: TLS uses 2.7 KB of it */

typedef struct os_tls os_tls_t;

typedef enum {
    OS_TLS_OK = 0,
    OS_TLS_E_ARG,
    OS_TLS_E_TASK,       /* on the LVGL task */
    OS_TLS_E_CONNECT,    /* no connection, or refused by the manifest: see errno */
    OS_TLS_E_CERT,       /* somebody answered, but not who was asked for */
    OS_TLS_E_HANDSHAKE,  /* no common version or cipher, a cut, or no time left */
    OS_TLS_E_MEMORY,
} os_tls_err_t;

typedef struct {
    uint32_t size;           /* set to sizeof(os_tls_cfg_t) */
    int timeout_ms;          /* to connect and shake hands; 0 = 15 s */
    const char *server_name; /* the name to check and to ask for; NULL = `host` */
    const char *ca_pem;      /* the authorities to trust, instead of the public ones */
    const uint8_t *pin;      /* 32 bytes: the SHA-256 of the only certificate to accept */
    const char *cert_pem;    /* the app's own certificate and key, when the server */
    const char *key_pem;     /*   asks for one */
    const char *const *alpn; /* protocols to offer, NULL-terminated */
} os_tls_cfg_t;

/* Connects and shakes hands. `cfg` may be NULL; nothing in it is kept. */
os_tls_err_t os_tls_open(const char *host, uint16_t port, const os_tls_cfg_t *cfg, os_tls_t **out);

/* The same over a socket already connected, for a protocol that starts in the
 * clear (STARTTLS). The connection takes `fd`: do not close it, not even when
 * this fails. `host` is the name to check. */
os_tls_err_t os_tls_start(int fd, const char *host, const os_tls_cfg_t *cfg, os_tls_t **out);

/* As recv() and send() do: the count, 0 when the other end has closed, or -1
 * with errno. They wait as the socket does: O_NONBLOCK, SO_RCVTIMEO and
 * SO_SNDTIMEO on os_tls_fd() count. */
int os_tls_read(os_tls_t *c, void *buf, size_t n);
int os_tls_write(os_tls_t *c, const void *buf, size_t n);

/* The socket, for poll() and setsockopt(). Before poll(), ask pending(): bytes
 * already decrypted are not in the socket any more. */
int os_tls_fd(const os_tls_t *c);
size_t os_tls_pending(os_tls_t *c);

/* The protocol the server chose from `alpn`, or NULL. */
const char *os_tls_alpn(os_tls_t *c);

/* No other task may be using `c`. */
void os_tls_close(os_tls_t *c);

/* The SHA-256 of the certificate `host` shows, whoever signed it, to put
 * before the person and keep as `pin`. Nothing is sent to the server. */
os_tls_err_t os_tls_fingerprint(const char *host, uint16_t port, int timeout_ms, uint8_t out[32]);

#ifdef __cplusplus
}
#endif
