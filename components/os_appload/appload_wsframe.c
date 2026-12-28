/* appload_wsframe.h. */
#include "appload_wsframe.h"

#include <stdio.h>
#include <string.h>

#include "mbedtls/base64.h"
#include "mbedtls/sha1.h"

#include "appload_web.h"

enum { CODE_PROTOCOL = 1002, CODE_NOT_UTF8 = 1007, CODE_TOO_BIG = 1009, CODE_NO_MEMORY = 1011 };

bool ws_utf8(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        const uint8_t c = s[i++];
        if (c < 0x80) {
            continue;
        }
        size_t more = 1;
        uint32_t least = 0x80;
        uint32_t v = c & 0x1f;
        if ((c & 0xf0) == 0xe0) {
            more = 2;
            least = 0x800;
            v = c & 0x0f;
        } else if ((c & 0xf8) == 0xf0) {
            more = 3;
            least = 0x10000;
            v = c & 0x07;
        } else if ((c & 0xe0) != 0xc0) {
            return false;
        }
        if (n - i < more) {
            return false;
        }
        for (; more; more--, i++) {
            if ((s[i] & 0xc0) != 0x80) {
                return false;
            }
            v = v << 6 | (s[i] & 0x3f);
        }
        if (v < least || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) {
            return false;
        }
    }
    return true;
}

bool ws_code_ok(int code)
{
    return (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1014) || (code >= 3000 && code <= 4999);
}

bool ws_accept(const char *key, char out[29])
{
    char both[64];
    uint8_t sha[20];
    size_t n = 0;
    const int len = snprintf(both, sizeof both, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    return len > 0 && (size_t)len < sizeof both && mbedtls_sha1((const uint8_t *)both, (size_t)len, sha) == 0 &&
           mbedtls_base64_encode((uint8_t *)out, 29, &n, sha, sizeof sha) == 0;
}

size_t ws_frame(uint8_t *out, uint8_t op, const void *data, size_t len, const uint8_t *key)
{
    const uint8_t masked = key ? 0x80 : 0;
    size_t n = 0;
    out[n++] = 0x80 | op;
    if (len < 126) {
        out[n++] = masked | (uint8_t)len;
    } else {
        const int bytes = len > 0xffff ? 8 : 2;
        out[n++] = masked | (bytes == 8 ? 127 : 126);
        for (int i = bytes - 1; i >= 0; i--) {
            out[n++] = (uint8_t)((uint64_t)len >> (8 * i));
        }
    }
    if (!key) {
        if (len) {
            memcpy(out + n, data, len);
        }
        return n + len;
    }
    memcpy(out + n, key, 4);
    n += 4;
    for (size_t i = 0; i < len; i++) {
        out[n + i] = ((const uint8_t *)data)[i] ^ key[i & 3];
    }
    return n + len;
}

void ws_rx_free(ws_rx_t *rx)
{
    web_free(rx->msg);
    *rx = (ws_rx_t){.max = rx->max, .server = rx->server};
}

static ws_feed_t bad(ws_rx_t *rx, int code)
{
    rx->code = code;
    return WS_FEED_BAD;
}

/* How long the header is, once its second byte is known. */
static uint8_t head_len(const ws_rx_t *rx)
{
    if (rx->have < 2) {
        return 2;
    }
    const uint8_t len = rx->head[1] & 0x7f;
    const uint8_t key = rx->head[1] & 0x80 ? 4 : 0;
    if (len == 127) {
        return 10 + key;
    }
    return (len == 126 ? 4 : 2) + key;
}

/* The header is whole: what it says. 0, or the code to close with. */
static int head_read(ws_rx_t *rx)
{
    const uint8_t op = rx->head[0] & 0x0f;
    const bool control = op & 8;
    const bool masked = rx->head[1] & 0x80;
    uint64_t len = rx->head[1] & 0x7f;
    if (masked) {
        memcpy(rx->mask, rx->head + head_len(rx) - 4, 4);
        rx->mask_at = 0;
    }
    if (len >= 126) {
        const uint8_t n = len == 127 ? 10 : 4;
        len = 0;
        for (uint8_t i = 2; i < n; i++) {
            len = len << 8 | rx->head[i];
        }
        if (len < (n == 4 ? 126u : 0x10000u) || len >> 63) {
            return CODE_PROTOCOL; /* not the shortest way to say it */
        }
    }
    rx->fin = rx->head[0] & 0x80;
    /* No extension was agreed; a client masks and a server does not. */
    if ((rx->head[0] & 0x70) || masked != rx->server || op > (control ? WS_OP_PONG : WS_OP_BINARY)) {
        return CODE_PROTOCOL;
    }
    if (control) {
        if (!rx->fin || len > WS_CONTROL_MAX) {
            return CODE_PROTOCOL;
        }
        rx->op = op;
        rx->control_len = 0;
    } else {
        if ((op == WS_OP_MORE) != rx->open) {
            return CODE_PROTOCOL;
        }
        if (!rx->open) {
            rx->open = true;
            rx->text = op == WS_OP_TEXT;
            rx->len = 0;
        }
        rx->op = WS_OP_MORE;
        if (len > rx->max - rx->len) {
            return CODE_TOO_BIG;
        }
    }
    rx->left = len;
    return 0;
}

/* Room for the frame and a NUL. */
static bool make_room(ws_rx_t *rx)
{
    const size_t need = rx->len + (size_t)rx->left + 1;
    if (need <= rx->cap) {
        return true;
    }
    size_t cap = rx->cap * 2 > need ? rx->cap * 2 : need;
    cap = cap > rx->max + 1 ? rx->max + 1 : cap;
    char *bigger = web_alloc(cap);
    if (!bigger) {
        return false;
    }
    if (rx->msg) {
        memcpy(bigger, rx->msg, rx->len);
        web_free(rx->msg);
    }
    rx->msg = bigger;
    rx->cap = cap;
    return true;
}

static void copy(ws_rx_t *rx, uint8_t *to, const uint8_t *in, size_t n)
{
    if (!rx->server) {
        memcpy(to, in, n);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        to[i] = in[i] ^ rx->mask[rx->mask_at++ & 3];
    }
}

/* The frame's last byte is here. */
static ws_feed_t frame_end(ws_rx_t *rx)
{
    rx->body = false;
    rx->have = 0;
    if (rx->op != WS_OP_MORE) {
        return WS_FEED_CONTROL;
    }
    if (!rx->fin) {
        return WS_FEED_MORE;
    }
    rx->open = false;
    rx->cap = 0; /* the caller takes it */
    rx->msg[rx->len] = '\0';
    return rx->text && !ws_utf8((const uint8_t *)rx->msg, rx->len) ? bad(rx, CODE_NOT_UTF8) : WS_FEED_MESSAGE;
}

ws_feed_t ws_feed(ws_rx_t *rx, const uint8_t *in, size_t n, size_t *used)
{
    size_t at = 0;
    ws_feed_t got = WS_FEED_MORE;
    while (got == WS_FEED_MORE && at < n) {
        if (!rx->body) {
            rx->head[rx->have++] = in[at++];
            if (rx->have < head_len(rx)) {
                continue;
            }
            const int code = head_read(rx);
            if (code) {
                got = bad(rx, code);
                break;
            }
            rx->body = true;
            if (rx->op == WS_OP_MORE && !make_room(rx)) {
                got = bad(rx, CODE_NO_MEMORY);
                break;
            }
        }
        const size_t take = rx->left < n - at ? (size_t)rx->left : n - at;
        if (rx->op == WS_OP_MORE) {
            copy(rx, (uint8_t *)rx->msg + rx->len, in + at, take);
            rx->len += take;
        } else {
            copy(rx, rx->control + rx->control_len, in + at, take);
            rx->control_len += (uint8_t)take;
        }
        at += take;
        rx->left -= take;
        if (!rx->left) {
            got = frame_end(rx);
        }
    }
    *used = at;
    return got;
}
