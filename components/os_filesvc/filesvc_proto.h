/*
 * The microSD file service's wire format (docs/FILE-SERVICE.md), with nothing
 * in it that needs the device: framing, its checksum and the path rule.
 *
 * A frame is 0x00, COBS(body), 0x00. The body is "AF", a type, a sequence
 * number, the payload and the CRC-32 (IEEE, little-endian) of everything
 * before it. COBS leaves no zero inside, so a zero always ends a frame, a
 * reader that starts mid-stream finds the next one, and the log text that
 * shares the line (which has no zeros) is never mistaken for one.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FILESVC_PROTO     1
#define FILESVC_DATA_MAX  4096u                          /* bytes of a file per READ or PUT_DATA */
#define FILESVC_BODY_MAX  (FILESVC_DATA_MAX + 512u)      /* magic, type, seq, payload, CRC */
#define FILESVC_WIRE_MAX  (FILESVC_BODY_MAX + FILESVC_BODY_MAX / 254u + 3u)
#define FILESVC_PATH_MAX  200u                           /* bytes, relative to the card */

/* Requests; a response carries the request's type with 0x80 set. */
enum {
    FILESVC_HELLO = 0x01,
    FILESVC_ACCESS = 0x02,
    FILESVC_LIST = 0x10,
    FILESVC_STAT = 0x11,
    FILESVC_READ = 0x12,
    FILESVC_PUT_BEGIN = 0x13,
    FILESVC_PUT_DATA = 0x14,
    FILESVC_PUT_END = 0x15,
    FILESVC_DELETE = 0x16,
    FILESVC_MKDIR = 0x17,
    FILESVC_RENAME = 0x18,
    FILESVC_HASH = 0x19,
    FILESVC_BAUD = 0x1A, /* u32 rate, u8 flags (FILESVC_BAUD_NEXT_START) */
    FILESVC_INSTALL_BEGIN = 0x20, /* u32 size, the image's first FW_IMAGE_HEAD_BYTES */
    FILESVC_INSTALL_DATA = 0x21,  /* u32 offset, bytes */
    FILESVC_INSTALL_END = 0x22,   /* before the last byte: cancels */
    FILESVC_NOTICE = 0x23,        /* the ROM loader is about to take the chip */
    FILESVC_RESPONSE = 0x80,
};

/* The first payload byte of every response. */
enum {
    FILESVC_OK = 0,
    FILESVC_E_ACCESS = 1,   /* access was not granted on the device */
    FILESVC_E_NOTFOUND = 2,
    FILESVC_E_EXISTS = 3,
    FILESVC_E_IO = 4,
    FILESVC_E_REQUEST = 5,  /* malformed, or a path outside the rule */
    FILESVC_E_NOCARD = 6,
    FILESVC_E_HASH = 7,     /* PUT_END: the bytes are not the ones announced */
    FILESVC_E_NOTEMPTY = 8,
    FILESVC_E_STATE = 9,    /* PUT_DATA or PUT_END out of order */
    FILESVC_E_LOCKED = 10,  /* the device is locked */
    FILESVC_E_DENIED = 11,  /* the person said no, or did not answer */
    FILESVC_E_UNKNOWN = 12, /* a request type this firmware does not have */
    FILESVC_E_IMAGE = 13,   /* INSTALL: not a system image for this device, or damaged */
    FILESVC_E_SPACE = 14,   /* INSTALL_BEGIN: larger than the slot */
    FILESVC_E_POWER = 15,   /* INSTALL_BEGIN: on battery, below the minimum */
    FILESVC_E_BUSY = 16,    /* INSTALL_BEGIN, NOTICE: another install is running */
};

/* BAUD's flag: also listen at that rate from the next start, once. A WebSerial
 * page changes speed by closing and reopening the port, and on V1's bridge
 * opening the port resets the board. */
#define FILESVC_BAUD_NEXT_START 0x01u
#define FILESVC_BAUD_BASE       115200u /* where every link starts and falls back to */

/* HELLO's access byte. */
enum { FILESVC_ACCESS_NONE = 0, FILESVC_ACCESS_ASKING = 1, FILESVC_ACCESS_GRANTED = 2 };

uint32_t filesvc_crc32(const uint8_t *p, size_t n);

/* COBS (Cheshire and Baker, 1999). encode writes at most n + n / 254 + 1
 * bytes and returns how many; decode returns the decoded length, or -1 for a
 * malformed input or one that does not fit in `cap`. */
size_t filesvc_cobs_encode(const uint8_t *in, size_t n, uint8_t *out);
int filesvc_cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

/* A whole frame on the wire, delimiters included, for a body of `type`, `seq`
 * and `payload`. Returns its length, or 0 when the payload is too long. `out`
 * holds FILESVC_WIRE_MAX bytes. */
size_t filesvc_frame(uint8_t type, uint8_t seq, const uint8_t *payload, size_t n, uint8_t *out);

/* Collects bytes into frames. Feed every received byte; when it returns true,
 * type, seq, payload and its length describe a complete, checked frame
 * (payload points into the reader). Anything else on the line is skipped. */
typedef struct {
    uint8_t raw[FILESVC_WIRE_MAX];
    size_t raw_len;
    bool overflow;
    uint8_t body[FILESVC_BODY_MAX];
    uint8_t type, seq;
    const uint8_t *payload;
    size_t payload_len;
} filesvc_reader_t;

void filesvc_reader_init(filesvc_reader_t *r);
bool filesvc_reader_feed(filesvc_reader_t *r, uint8_t byte);

/* The path rule: relative to the card's root, '/'-separated, no empty, "."
 * or ".." component, nothing FAT refuses (\ : * ? " < > | and control
 * characters), at most FILESVC_PATH_MAX bytes. "" is the root itself, which
 * only LIST and STAT accept (`allow_root`). */
bool filesvc_path_ok(const char *path, bool allow_root);

#ifdef __cplusplus
}
#endif
