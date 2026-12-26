/*
 * codes — machine-readable symbols, ours rather than vendored.
 *
 * The name is `codes` and not `qr` on purpose. The intent is to grow into 1D
 * barcodes and possibly Data Matrix, and the parts that would be shared are
 * exactly the parts a QR-only dependency hides: adaptive binarisation and
 * GF(256) arithmetic are roughly 40% of a barcode reader, and payload parsing
 * does not depend on the symbology at all. Adding EAN-13 later should be one
 * file, not a project.
 *
 * This round is the ENCODER only. Reading is a separate piece of work an order
 * of magnitude larger, and it will use this one to generate its test corpus:
 * our own symbols, degraded on purpose, are a reproducible substitute for a
 * folder of photographs we would have no licence to ship.
 *
 * Nothing here talks to LVGL, the filesystem or the board. It turns text into a
 * grid of bits; drawing it is somebody else's job.
 */
#ifndef CODES_H
#define CODES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Error correction. More correction means a denser symbol for the same text:
 * L survives ~7% damage, H about 30%. M is the usual choice and what a phone
 * expects to see on a screen, where there is no coffee to spill on it. */
typedef enum {
    CODES_ECC_L = 0,
    CODES_ECC_M = 1,
    CODES_ECC_Q = 2,
    CODES_ECC_H = 3,
} codes_ecc_t;

/* The cap is a display decision, not a format one.
 *
 * QR goes to version 40 (177 modules), but on a 540 px screen that is 2.8 px
 * per module once the quiet zone is allowed for, and reading it with a phone
 * camera is a lottery. Version 20 is 97 modules, about 5 px each, which
 * anything reads -- and holds ~660 bytes at ECC M, more than a Wi-Fi network or
 * a location will ever need. Text that does not fit is told so rather than
 * drawn unreadably. */
#define CODES_MAX_VERSION 20
#define CODES_MAX_MODULES (17 + 4 * CODES_MAX_VERSION)   /* 97 */

/* A finished symbol: a square bit grid, one bit per module, row-major, packed
 * eight to a byte with the leftmost module in the high bit. No quiet zone --
 * that is margin, and margin belongs to whoever draws it. */
typedef struct {
    uint8_t bits[(CODES_MAX_MODULES * CODES_MAX_MODULES + 7) / 8];
    uint16_t size;        /* modules per side; 0 when nothing was encoded */
    uint8_t version;     /* 1..CODES_MAX_VERSION                        */
} codes_qr_t;

static inline bool codes_qr_get(const codes_qr_t *q, int x, int y)
{
    if (!q || x < 0 || y < 0 || x >= q->size || y >= q->size) {
        return false;
    }
    uint32_t i = (uint32_t)y * q->size + (uint32_t)x;
    return (q->bits[i >> 3] >> (7 - (i & 7))) & 1;
}

/* Encode UTF-8 text. Picks the smallest version that fits at `ecc`, chooses the
 * encoding mode per the content, and applies the mask the specification's
 * penalty rules select.
 *
 * Returns false when the text does not fit below CODES_MAX_VERSION, which is
 * the caller's cue to say so rather than to try again with less correction. */
bool codes_qr_encode(const char *text, codes_ecc_t ecc, codes_qr_t *out);

/* How many bytes of UTF-8 would fit at this level, for a caller that wants to
 * warn before the user finishes typing rather than after. */
size_t codes_qr_capacity(codes_ecc_t ecc);

/* --- reading --------------------------------------------------------------
 *
 * The other direction, and the expensive one. Detection is: find the three
 * corner patterns, work out the perspective they imply, sample the grid that
 * perspective maps to, then undo the mask and let Reed-Solomon repair whatever
 * the lens and the light did to it.
 *
 * Deliberately NOT supported: Micro QR, Kanji mode, QR model 1, and Structured
 * Append (one payload split across several symbols). Each is a different
 * format wearing the same clothes, and none is worth carrying until something
 * asks for it.
 */

/* Version 20 at the lightest correction holds ~858 bytes. A result is
 * therefore about a kilobyte, which is why callers pass their own array rather
 * than getting one back -- four of these is not a stack allocation. */
#define CODES_MAX_TEXT 1024

typedef struct {
    char text[CODES_MAX_TEXT];  /* NUL-terminated; UTF-8 for byte mode  */
    uint16_t len;                   /* bytes, which may include an embedded
                                     * NUL -- a QR can carry arbitrary data */
    uint8_t version;
    uint8_t ecc;                   /* codes_ecc_t                          */
    /* Where the symbol sat, clockwise from the top-left finder, in the
     * coordinates of the image passed in. For drawing a box round it. */
    int16_t cx[4], cy[4];
} codes_result_t;

/* Asked every few tens of milliseconds while a scan runs, on the scanning task:
 * true makes the scan give up and return what it has read so far.
 *
 * This is how a scan ends when nobody wants its answer any more, and it is the
 * only bound on how long one takes. An image with no code in it but plenty of
 * square clutter sends the reader through every candidate grid it can imagine,
 * which on the P4 is minutes. So a device's scan passes one, and it looks at
 * a clock as well as at whatever retires the caller. */
typedef bool (*codes_stop_fn)(void *ctx);

/* Scan 8-bit greyscale. `stride` is bytes per row.
 *
 * Returns how many symbols were decoded, up to `max`. Zero is the ordinary
 * answer for a picture with no code in it and is not an error.
 *
 * `stop` may be NULL: the scan then runs to its end, however long that is.
 *
 * The image is not modified. Working memory is allocated and freed internally;
 * on a device that means PSRAM: roughly w*h bytes, plus about 48 KB. Nothing
 * is shared between scans, so two may run at once.
 */
int codes_scan_gray(const uint8_t *gray, int w, int h, int stride, codes_result_t *out, int max,
    codes_stop_fn stop, void *stop_ctx);

/* The same, for the RGB565 the camera already holds. Converts to grey with the
 * usual luma weights and hands over. */
int codes_scan_rgb565(const void *pixels, int w, int h, int stride_bytes, codes_result_t *out, int max,
    codes_stop_fn stop, void *stop_ctx);

/* Called throughout a scan, just before `stop` is asked, so a long one does not
 * hold a core for all of it. The default does nothing; a platform that needs to
 * yield defines its own. */
void codes_yield(void);

/* --- payloads -------------------------------------------------------------
 *
 * The strings a scanner recognises. Separate from the encoder because they have
 * nothing to do with QR -- the same text goes into a barcode, an NFC tag or a
 * clipboard unchanged.
 *
 * Each writes into `out` and returns the length it wanted, so a caller can tell
 * "it fitted" from "it was cut off" the way snprintf does. */

/* WIFI:T:WPA;S:name;P:pass;H:true;;  -- the de-facto format every phone reads.
 * `security` is one of "WPA", "WEP" or "nopass". */
size_t codes_payload_wifi(
    char *out, size_t cap, const char *ssid, const char *password, const char *security, bool hidden);

/* geo:lat,lon -- RFC 5870. Six decimals is about 11 cm, which is past what any
 * consumer GNSS knows and well past what this one does. */
size_t codes_payload_geo(char *out, size_t cap, double lat, double lon);

/* MECARD:N:family,given;TEL:...;EMAIL:...;;
 *
 * MECARD rather than vCard for a symbol: it was designed to fit in one, while a
 * vCard 3.0 with a few fields passes the version-20 cap easily. Any field may
 * be NULL or empty and is then left out. */
size_t codes_payload_mecard(char *out, size_t cap, const char *family, const char *given, const char *tel,
    const char *email, const char *org);

#ifdef __cplusplus
}
#endif

#endif /* CODES_H */
