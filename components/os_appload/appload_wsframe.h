/* WebSocket frames (RFC 6455 §5), from and to bytes: no sockets and no tasks,
 * so test/host/test_appload_web.c runs it on the RFC's own examples. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { WS_OP_MORE = 0, WS_OP_TEXT = 1, WS_OP_BINARY = 2, WS_OP_CLOSE = 8, WS_OP_PING = 9, WS_OP_PONG = 10 };

#define WS_HEAD_MAX    14
#define WS_CONTROL_MAX 125

typedef enum {
    WS_FEED_MORE = 0, /* all of it was used, and nothing is whole yet */
    WS_FEED_MESSAGE,  /* msg, len, text: the caller takes msg */
    WS_FEED_CONTROL,  /* op, control, control_len */
    WS_FEED_BAD,      /* `code` is what to close with */
} ws_feed_t;

typedef struct {
    size_t max;  /* the longest message */
    bool server; /* what comes is a client's: it must be masked */
    /* What came out. */
    char *msg; /* web_alloc()ed, with a NUL after it */
    size_t len;
    bool text;
    uint8_t op;
    uint8_t control[WS_CONTROL_MAX];
    uint8_t control_len;
    int code;
    /* The frame that is coming. */
    uint8_t head[14];
    uint8_t mask[4];
    uint8_t mask_at;
    uint8_t have;
    bool body;
    bool fin;
    uint64_t left;
    size_t cap;
    bool open; /* a message has begun */
} ws_rx_t;

/* Takes bytes that the other end sent, until something is whole; *used says how
 * many. */
ws_feed_t ws_feed(ws_rx_t *rx, const uint8_t *in, size_t n, size_t *used);
void ws_rx_free(ws_rx_t *rx);

/* One whole frame, masked with `key` as a client must, or not with NULL as a
 * server must: WS_HEAD_MAX + len bytes at most. Its length. */
size_t ws_frame(uint8_t *out, uint8_t op, const void *data, size_t len, const uint8_t *key);

bool ws_utf8(const uint8_t *s, size_t n);
/* Whether a close frame may carry that code. */
bool ws_code_ok(int code);
/* What the server must answer to a Sec-WebSocket-Key: base64, with its NUL. */
bool ws_accept(const char *key, char out[29]);
