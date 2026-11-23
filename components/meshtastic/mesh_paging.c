#include "mesh_paging.h"
#include <string.h>

/* Reject malformed UTF-8 rather than splitting a character or giving a remote
 * control character meaning in the UI or the line-oriented history file. */
static bool valid_text(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        uint32_t cp = s[i++];
        if (cp < 0x80) {
            if ((cp < 0x20 && cp != '\n') || cp == 0x7f) {
                return false;
            }
            continue;
        }
        unsigned more;
        uint32_t min;
        if (cp >= 0xc2 && cp <= 0xdf) {
            more = 1;
            min = 0x80;
            cp &= 0x1f;
        } else if (cp >= 0xe0 && cp <= 0xef) {
            more = 2;
            min = 0x800;
            cp &= 0x0f;
        } else if (cp >= 0xf0 && cp <= 0xf4) {
            more = 3;
            min = 0x10000;
            cp &= 7;
        } else {
            return false;
        }
        if (n - i < more) {
            return false;
        }
        while (more--) {
            const uint8_t b = s[i++];
            if ((b & 0xc0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (b & 0x3f);
        }
        if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
            return false;
        }
    }
    return true;
}

size_t mesh_paging_encode(const mesh_paging_packet_t *p, uint8_t *out, size_t cap)
{
    if (!p || !out || !p->id || (p->kind != MESH_PAGING_PAGE && p->kind != MESH_PAGING_CONFIRM)) {
        return 0;
    }
    const size_t n = strnlen(p->text, sizeof p->text);
    if ((p->kind == MESH_PAGING_PAGE && (!n || n >= sizeof p->text)) ||
        (p->kind == MESH_PAGING_CONFIRM && n) || !valid_text((const uint8_t *)p->text, n) ||
        cap < MESH_PAGING_HEADER + n) {
        return 0;
    }
    memcpy(out, "AEPG", 4);
    out[4] = 1;
    out[5] = (uint8_t)p->kind;
    out[6] = out[7] = 0;
    for (unsigned i = 0; i < 4; i++) {
        out[8 + i] = (uint8_t)(p->id >> (8 * i));
    }
    memcpy(out + MESH_PAGING_HEADER, p->text, n);
    return MESH_PAGING_HEADER + n;
}

bool mesh_paging_decode(const uint8_t *buf, size_t len, mesh_paging_packet_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!buf || len < MESH_PAGING_HEADER || len >= MESH_PAGING_HEADER + MESH_PAGING_TEXT_MAX ||
        memcmp(buf, "AEPG", 4) != 0 || buf[4] != 1 || buf[6] || buf[7] ||
        (buf[5] != MESH_PAGING_PAGE && buf[5] != MESH_PAGING_CONFIRM)) {
        return false;
    }
    const size_t n = len - MESH_PAGING_HEADER;
    if ((buf[5] == MESH_PAGING_PAGE && !n) || (buf[5] == MESH_PAGING_CONFIRM && n) ||
        !valid_text(buf + MESH_PAGING_HEADER, n)) {
        return false;
    }
    uint32_t id = 0;
    for (unsigned i = 0; i < 4; i++) {
        id |= (uint32_t)buf[8 + i] << (8 * i);
    }
    if (!id) {
        return false;
    }
    out->kind = (mesh_paging_kind_t)buf[5];
    out->id = id;
    memcpy(out->text, buf + MESH_PAGING_HEADER, n);
    return true;
}
