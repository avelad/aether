#include "discovery_wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static uint16_t u16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
/* DNS labels can contain dots in instance names. This reader is only used for
 * protocol owner/type names, where embedded dots and non-ASCII are rejected. */
static bool dns_name(const uint8_t *p, size_t n, size_t *cursor, char *out, size_t cap)
{
    size_t pos = *cursor, end = 0, used = 0;
    bool jumped = false;
    for (unsigned steps = 0; pos < n && steps < 128; ++steps) {
        unsigned c = p[pos++];
        if ((c & 0xc0) == 0xc0) {
            if (pos == n) return false;
            size_t offset = ((c & 63) << 8) | p[pos++];
            if (offset < 12 || offset >= pos - 2) return false;
            if (!jumped) end = pos;
            jumped = true; pos = offset; continue;
        }
        if (c & 0xc0) return false;
        if (!c) {
            if (used >= cap) return false;
            out[used] = 0; *cursor = jumped ? end : pos; return true;
        }
        if (c > n - pos || used + c + (used != 0) >= cap) return false;
        if (used) out[used++] = '.';
        while (c--) {
            unsigned ch = p[pos++];
            if (ch <= 32 || ch >= 127 || ch == '.') return false;
            out[used++] = (char)ch;
        }
    }
    return false;
}

static const char wildcard[] = "CKAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
size_t netdisc_nbstat_query(uint16_t id, uint8_t *out, size_t cap)
{
    if (cap < 50) return 0;
    memset(out, 0, 50); out[0] = id >> 8; out[1] = id; out[5] = 1;
    out[12] = 32; memcpy(out + 13, wildcard, 32);
    out[47] = 0x21; out[49] = 1;
    return 50;
}

bool netdisc_nbstat_answer(const uint8_t *p, size_t n, uint16_t id, char *out, size_t cap)
{
    if (!cap) return false;
    out[0] = 0;
    if (n < 12 || u16(p) != id || (u16(p + 2) & 0xfa0f) != 0x8000 || u16(p + 4) > 1) return false;
    size_t pos = 12;
    char owner[256];
    if (u16(p + 4)) {
        if (!dns_name(p, n, &pos, owner, sizeof owner) || strcasecmp(owner, wildcard) ||
            n - pos < 4 || u16(p + pos) != 0x21 || u16(p + pos + 2) != 1) return false;
        pos += 4;
    }
    for (unsigned r = 0; r < u16(p + 6); ++r) {
        if (!dns_name(p, n, &pos, owner, sizeof owner) || n - pos < 10) return false;
        unsigned type = u16(p + pos), cls = u16(p + pos + 2), len = u16(p + pos + 8);
        pos += 10;
        if (len > n - pos) return false;
        if (type == 0x21 && cls == 1 && !strcasecmp(owner, wildcard)) {
            if (len < 47 || 1u + 18u * p[pos] + 46u > len) return false;
            unsigned best = 0;
            char candidate[16] = "";
            for (unsigned i = 0; i < p[pos]; ++i) {
                const uint8_t *entry = p + pos + 1 + 18 * i;
                uint16_t flags = u16(entry + 16);
                /* Microsoft's unique workstation (00) or file-server (20).
                 * Ignore groups, conflicts and names being deregistered. */
                if ((flags & 0x9800) || !(flags & 0x0400)) continue;
                unsigned rank = entry[15] == 0 ? 2 : entry[15] == 0x20 ? 1 : 0;
                if (rank <= best) continue;
                size_t used = 15;
                while (used && entry[used - 1] == ' ') --used;
                if (!used || used >= cap) continue;
                bool printable = true;
                for (size_t k = 0; k < used; ++k)
                    if (entry[k] < 32 || entry[k] >= 127) printable = false;
                if (!printable) continue;
                memcpy(candidate, entry, used); candidate[used] = 0; best = rank;
            }
            if (!best) return false;
            memcpy(out, candidate, strlen(candidate) + 1); return true;
        }
        pos += len;
    }
    return false;
}

static const uint8_t type_qname[] = {9,'_','s','e','r','v','i','c','e','s',7,'_','d','n','s','-','s','d',4,'_','u','d','p',5,'l','o','c','a','l',0};
size_t netdisc_types_query(uint16_t id, uint8_t *out, size_t cap)
{
    size_t n = 12 + sizeof type_qname + 4;
    if (cap < n) return 0;
    memset(out, 0, n); out[0] = id >> 8; out[1] = id; out[5] = 1;
    memcpy(out + 12, type_qname, sizeof type_qname);
    out[n - 3] = 12; out[n - 1] = 1;
    return n;
}

unsigned netdisc_types_answer(const uint8_t *p, size_t n, uint16_t id,
                              netdisc_type_t *types, unsigned count, unsigned cap)
{
    if (count > cap || n < 12 || u16(p) != id || (u16(p + 2) & 0xfa0f) != 0x8000) return count;
    size_t pos = 12;
    char owner[256], target[256];
    for (unsigned q = 0; q < u16(p + 4); ++q) {
        if (!dns_name(p, n, &pos, owner, sizeof owner) || n - pos < 4) return count;
        pos += 4;
    }
    unsigned records = (unsigned)u16(p + 6) + u16(p + 8) + u16(p + 10);
    for (unsigned r = 0; r < records && count < cap; ++r) {
        if (!dns_name(p, n, &pos, owner, sizeof owner) || n - pos < 10) break;
        unsigned type = u16(p + pos), cls = u16(p + pos + 2) & 0x7fff, len = u16(p + pos + 8);
        bool live = p[pos + 4] || p[pos + 5] || p[pos + 6] || p[pos + 7];
        pos += 10;
        if (len > n - pos) break;
        size_t end = pos;
        if (live && type == 12 && cls == 1 && !strcasecmp(owner, "_services._dns-sd._udp.local") &&
            dns_name(p, n, &end, target, sizeof target) && end == pos + len) {
            char *dot = strchr(target, '.');
            if (dot && target[0] == '_' && (size_t)(dot - target) < sizeof types[0].service &&
                (!strcasecmp(dot, "._tcp.local") || !strcasecmp(dot, "._udp.local"))) {
                *dot = 0;
                for (char *s = target; *s; ++s) if (*s >= 'A' && *s <= 'Z') *s += 'a' - 'A';
                const char *proto = !strcasecmp(dot + 1, "_tcp.local") ? "_tcp" : "_udp";
                bool duplicate = false;
                for (unsigned i = 0; i < count; ++i)
                    if (!strcmp(types[i].service, target) && !strcmp(types[i].proto, proto)) duplicate = true;
                if (!duplicate) {
                    memcpy(types[count].service, target, strlen(target) + 1);
                    strcpy(types[count++].proto, proto);
                }
            }
        }
        pos += len;
    }
    return count;
}

static bool field_copy(const char *s, size_t n, char *out, size_t cap)
{
    while (n && (*s == ' ' || *s == '\t')) { ++s; --n; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) --n;
    if (!n || n >= cap) return false;
    for (size_t i = 0; i < n; ++i) if ((unsigned char)s[i] < 32) return false;
    memcpy(out, s, n); out[n] = 0; return true;
}

bool netdisc_ssdp_answer(const char *p, size_t n, netdisc_ssdp_t *out)
{
    memset(out, 0, sizeof *out);
    if (n < 16 || n > 2048 || memchr(p, 0, n) || memcmp(p, "HTTP/1.1 200", 12) || p[12] != ' ') return false;
    const char *end = p + n, *line = memchr(p, '\n', n);
    if (!line) return false;
    ++line;
    bool terminated = false;
    while (line < end) {
        const char *next = memchr(line, '\n', (size_t)(end - line));
        if (!next) return false;
        if (next == line || (next == line + 1 && *line == '\r')) { terminated = true; break; }
        const char *colon = memchr(line, ':', (size_t)(next - line));
        if (!colon) return false;
        char *value = NULL; size_t cap = 0, key = (size_t)(colon - line);
        if (key == 8 && !strncasecmp(line, "location", key)) { value = out->location; cap = sizeof out->location; }
        if (key == 3 && !strncasecmp(line, "usn", key)) { value = out->usn; cap = sizeof out->usn; }
        if (key == 2 && !strncasecmp(line, "st", key)) { value = out->type; cap = sizeof out->type; }
        if (value && (value[0] || !field_copy(colon + 1, (size_t)(next - colon - 1), value, cap))) return false;
        line = next + 1;
    }
    return terminated && out->location[0] && out->usn[0] && out->type[0];
}

bool netdisc_description_url(const char *url, const char *peer, uint16_t *port)
{
    if (strncmp(url, "http://", 7)) return false;
    const char *host = url + 7, *p = host;
    while ((*p >= '0' && *p <= '9') || *p == '.') ++p;
    if ((size_t)(p - host) != strlen(peer) || strncmp(host, peer, (size_t)(p - host))) return false;
    unsigned value = 80;
    if (*p == ':') {
        ++p; value = 0; unsigned digits = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (unsigned)(*p++ - '0');
            if (++digits > 5 || value > 65535) return false;
        }
        if (!digits || !value) return false;
    }
    if (*p != '/') return false;
    for (const char *s = p; *s; ++s) if ((unsigned char)*s <= 32 || *s == '#' || *s == '\\') return false;
    *port = (uint16_t)value; return true;
}

/* Extract direct children of the root device, not an embedded device. This
 * bounded tokenizer does not resolve DTDs or external entities. Unknown XML
 * constructs reject the description, leaving the SSDP announcement usable. */
static bool xml_text(const char *s, size_t n, char *out, size_t cap)
{
    size_t used = 0;
    while (n && (unsigned char)*s <= 32) { ++s; --n; }
    while (n && (unsigned char)s[n - 1] <= 32) --n;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '<') {
            bool comment = n - i >= 4 && !memcmp(s + i, "<!--", 4);
            bool cdata = n - i >= 9 && !memcmp(s + i, "<![CDATA[", 9);
            if (!comment && !cdata) return false;
            size_t k = i + (comment ? 4 : 9), first = k;
            const char *terminator = comment ? "-->" : "]]>";
            while (k + 3 <= n && memcmp(s + k, terminator, 3)) ++k;
            if (k + 3 > n) return false;
            if (cdata) {
                for (size_t b = first; b < k; ++b) {
                    unsigned ch = (unsigned char)s[b];
                    if (used + 1 >= cap || (ch < 32 && ch != 9 && ch != 10 && ch != 13)) return false;
                    out[used++] = ch <= 32 ? ' ' : (char)ch;
                }
            }
            i = k + 2; continue;
        }
        if (c == '&') {
            const char *semi = memchr(s + i, ';', n - i);
            if (!semi) return false;
            size_t len = (size_t)(semi - s - i + 1);
            if (len == 5 && !memcmp(s + i, "&amp;", 5)) c = '&';
            else if (len == 4 && !memcmp(s + i, "&lt;", 4)) c = '<';
            else if (len == 4 && !memcmp(s + i, "&gt;", 4)) c = '>';
            else if (len == 6 && !memcmp(s + i, "&quot;", 6)) c = '"';
            else if (len == 6 && !memcmp(s + i, "&apos;", 6)) c = '\'';
            else if (len > 3 && s[i + 1] == '#') {
                unsigned value = 0, base = 10;
                size_t k = i + 2;
                if (s[k] == 'x' || s[k] == 'X') { base = 16; ++k; }
                if (k == (size_t)(semi - s)) return false;
                for (; k < (size_t)(semi - s); ++k) {
                    unsigned digit = (unsigned char)s[k];
                    if (digit >= '0' && digit <= '9') digit -= '0';
                    else if (base == 16 && digit >= 'a' && digit <= 'f') digit -= 'a' - 10;
                    else if (base == 16 && digit >= 'A' && digit <= 'F') digit -= 'A' - 10;
                    else return false;
                    if (digit >= base || value > 0x10ffff / base) return false;
                    value = value * base + digit;
                }
                if (!value || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff) ||
                    (value < 32 && value != 9 && value != 10 && value != 13)) return false;
                if (value >= 128) {
                    unsigned bytes = value < 0x800 ? 2 : value < 0x10000 ? 3 : 4;
                    if (used + bytes >= cap) return false;
                    for (unsigned b = 0; b < bytes; ++b) {
                        unsigned shift = 6 * (bytes - b - 1);
                        unsigned byte = (value >> shift) & (b ? 63 : (bytes == 2 ? 31 : bytes == 3 ? 15 : 7));
                        out[used++] = (char)(byte | (b ? 0x80 : bytes == 2 ? 0xc0 : bytes == 3 ? 0xe0 : 0xf0));
                    }
                    i += len - 1; continue;
                }
                c = (unsigned char)value;
            } else return false;
            i += len - 1;
        }
        if (c < 32 && c != '\n' && c != '\r' && c != '\t') return false;
        if (used + 1 >= cap) return false;
        out[used++] = c <= 32 ? ' ' : (char)c;
    }
    out[used] = 0; return true;
}

bool netdisc_device_xml(const char *p, size_t n, netdisc_device_t *out)
{
    netdisc_device_t result = {0};
    memset(out, 0, sizeof *out);
    if (!n || n > NETDISC_XML_MAX || memchr(p, 0, n)) return false;
    char stack[24][48]; size_t text_begin[24]; unsigned depth = 0, device_depth = 0;
    bool root_device_seen = false;
    size_t pos = n >= 3 && !memcmp(p, "\xef\xbb\xbf", 3) ? 3 : 0;
    bool root_seen = false;
    while (pos < n) {
        const char *tag = memchr(p + pos, '<', n - pos);
        if (!tag) break;
        size_t begin = (size_t)(tag - p);
        if (!depth) for (size_t b = pos; b < begin; ++b) if ((unsigned char)p[b] > 32) return false;
        if (n - begin >= 9 && !memcmp(tag, "<![CDATA[", 9)) {
            if (!depth) return false;
            size_t k = begin + 9;
            while (k + 3 <= n && memcmp(p + k, "]]>", 3)) ++k;
            if (k + 3 > n) return false;
            pos = k + 3; continue;
        }
        if (n - begin >= 4 && !memcmp(tag, "<!--", 4)) {
            size_t k = begin + 4;
            while (k + 3 <= n && memcmp(p + k, "-->", 3)) ++k;
            if (k + 3 > n) return false;
            pos = k + 3; continue;
        }
        const char *close = memchr(tag, '>', n - begin);
        if (!close) return false;
        size_t finish = (size_t)(close - p);
        if (tag[1] == '?') { pos = finish + 1; continue; }
        if (tag[1] == '!') return false;
        bool closing = tag[1] == '/', empty = finish > begin && p[finish - 1] == '/';
        size_t k = begin + (closing ? 2 : 1), name_begin = k;
        while (k < finish && p[k] != ' ' && p[k] != '\t' && p[k] != '\r' && p[k] != '\n' && p[k] != '/') ++k;
        size_t len = k - name_begin;
        if (!len || len >= sizeof stack[0]) return false;
        char name[48]; memcpy(name, p + name_begin, len); name[len] = 0;
        if (closing) {
            if (!depth || strcmp(stack[depth - 1], name)) return false;
            if (device_depth && depth == device_depth + 1) {
                char *value = NULL; size_t cap = 0;
                const char *local = strrchr(name, ':'); local = local ? local + 1 : name;
                if (!strcmp(local, "friendlyName")) { value = result.friendly; cap = sizeof result.friendly; }
                if (!strcmp(local, "manufacturer")) { value = result.manufacturer; cap = sizeof result.manufacturer; }
                if (!strcmp(local, "modelName")) { value = result.model; cap = sizeof result.model; }
                if (value && !xml_text(p + text_begin[depth - 1], begin - text_begin[depth - 1], value, cap)) return false;
            }
            if (depth == device_depth) device_depth = 0;
            --depth;
        } else if (!empty) {
            if (depth >= 24) return false;
            strcpy(stack[depth], name); text_begin[depth++] = finish + 1;
            const char *local = strrchr(name, ':'); local = local ? local + 1 : name;
            if (depth == 1) {
                if (root_seen || strcmp(local, "root")) return false;
                root_seen = true;
            }
            if (!root_device_seen && depth == 2 && !strcmp(local, "device")) {
                device_depth = depth; root_device_seen = true;
            }
        }
        pos = finish + 1;
    }
    for (size_t b = pos; b < n; ++b) if ((unsigned char)p[b] > 32) return false;
    if (depth || !root_device_seen) return false;
    *out = result; return true;
}
