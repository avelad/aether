#include "discovery_wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static uint16_t u16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}
/* DNS labels can contain dots in instance names. This reader is only used for
 * protocol owner/type names, where embedded dots and non-ASCII are rejected. */
static bool dns_name(const uint8_t *p, size_t n, size_t *cursor, char *out, size_t cap)
{
    size_t pos = *cursor;
    size_t end = 0;
    size_t used = 0;
    bool jumped = false;
    for (unsigned steps = 0; pos < n && steps < 128; ++steps) {
        unsigned c = p[pos++];
        if ((c & 0xc0) == 0xc0) {
            if (pos == n) {
                return false;
            }
            size_t offset = ((c & 63) << 8) | p[pos++];
            if (offset < 12 || offset >= pos - 2) {
                return false;
            }
            if (!jumped) {
                end = pos;
            }
            jumped = true;
            pos = offset;
            continue;
        }
        if (c & 0xc0) {
            return false;
        }
        if (!c) {
            if (used >= cap) {
                return false;
            }
            out[used] = 0;
            *cursor = jumped ? end : pos;
            return true;
        }
        if (c > n - pos || used + c + (used != 0) >= cap) {
            return false;
        }
        if (used) {
            out[used++] = '.';
        }
        while (c--) {
            unsigned ch = p[pos++];
            if (ch <= 32 || ch >= 127 || ch == '.') {
                return false;
            }
            out[used++] = (char)ch;
        }
    }
    return false;
}

static const char wildcard[] = "CKAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
size_t netdisc_nbstat_query(uint16_t id, uint8_t *out, size_t cap)
{
    if (cap < 50) {
        return 0;
    }
    memset(out, 0, 50);
    out[0] = id >> 8;
    out[1] = id;
    out[5] = 1;
    out[12] = 32;
    memcpy(out + 13, wildcard, 32);
    out[47] = 0x21;
    out[49] = 1;
    return 50;
}

/* One NBSTAT name entry: its rank as a host name (0 when it is not one) and
 * the name, trimmed, in name[16]. */
static unsigned nb_entry(const uint8_t *entry, size_t cap, char name[16])
{
    uint16_t flags = u16(entry + 16);
    /* Microsoft's unique workstation (00) or file-server (20). Ignore groups,
     * conflicts and names being deregistered. */
    if ((flags & 0x9800) || !(flags & 0x0400)) {
        return 0;
    }
    unsigned rank;
    if (entry[15] == 0) {
        rank = 2;
    } else if (entry[15] == 0x20) {
        rank = 1;
    } else {
        return 0;
    }
    size_t used = 15;
    while (used && entry[used - 1] == ' ') {
        --used;
    }
    if (!used || used >= cap) {
        return 0;
    }
    for (size_t k = 0; k < used; ++k) {
        if (entry[k] < 32 || entry[k] >= 127) {
            return 0;
        }
    }
    memcpy(name, entry, used);
    name[used] = 0;
    return rank;
}
/* The best host name in an NBSTAT record's data, into out. */
static bool nb_names(const uint8_t *data, unsigned len, char *out, size_t cap)
{
    if (len < 47 || 1u + 18u * data[0] + 46u > len) {
        return false;
    }
    unsigned best = 0;
    char candidate[16] = "";
    for (unsigned i = 0; i < data[0]; ++i) {
        char name[16];
        const unsigned rank = nb_entry(data + 1 + 18 * i, cap, name);
        if (rank > best) {
            memcpy(candidate, name, strlen(name) + 1);
            best = rank;
        }
    }
    if (!best) {
        return false;
    }
    memcpy(out, candidate, strlen(candidate) + 1);
    return true;
}
bool netdisc_nbstat_answer(const uint8_t *p, size_t n, uint16_t id, char *out, size_t cap)
{
    if (!cap) {
        return false;
    }
    out[0] = 0;
    if (n < 12 || u16(p) != id || (u16(p + 2) & 0xfa0f) != 0x8000 || u16(p + 4) > 1) {
        return false;
    }
    size_t pos = 12;
    char owner[256];
    if (u16(p + 4)) {
        if (!dns_name(p, n, &pos, owner, sizeof owner) || strcasecmp(owner, wildcard) != 0 || n - pos < 4 ||
            u16(p + pos) != 0x21 || u16(p + pos + 2) != 1) {
            return false;
        }
        pos += 4;
    }
    for (unsigned r = 0; r < u16(p + 6); ++r) {
        if (!dns_name(p, n, &pos, owner, sizeof owner) || n - pos < 10) {
            return false;
        }
        unsigned type = u16(p + pos);
        unsigned cls = u16(p + pos + 2);
        unsigned len = u16(p + pos + 8);
        pos += 10;
        if (len > n - pos) {
            return false;
        }
        if (type == 0x21 && cls == 1 && !strcasecmp(owner, wildcard)) {
            return nb_names(p + pos, len, out, cap);
        }
        pos += len;
    }
    return false;
}

static const uint8_t type_qname[] = {9, '_', 's', 'e', 'r', 'v', 'i', 'c', 'e', 's', 7, '_', 'd', 'n', 's',
    '-', 's', 'd', 4, '_', 'u', 'd', 'p', 5, 'l', 'o', 'c', 'a', 'l', 0};
size_t netdisc_types_query(uint16_t id, uint8_t *out, size_t cap)
{
    size_t n = 12 + sizeof type_qname + 4;
    if (cap < n) {
        return 0;
    }
    memset(out, 0, n);
    out[0] = id >> 8;
    out[1] = id;
    out[5] = 1;
    memcpy(out + 12, type_qname, sizeof type_qname);
    out[n - 3] = 12;
    out[n - 1] = 1;
    return n;
}

/* A "_service._tcp.local" target as a service type, lower-cased, unless it
 * is already listed. Returns the new count. */
static unsigned type_add(netdisc_type_t *types, unsigned count, char *target)
{
    char *dot = strchr(target, '.');
    if (!dot || target[0] != '_' || (size_t)(dot - target) >= sizeof types[0].service ||
        (strcasecmp(dot, "._tcp.local") != 0 && strcasecmp(dot, "._udp.local") != 0)) {
        return count;
    }
    *dot = 0;
    for (char *s = target; *s; ++s) {
        if (*s >= 'A' && *s <= 'Z') {
            *s += 'a' - 'A';
        }
    }
    const char *proto = !strcasecmp(dot + 1, "_tcp.local") ? "_tcp" : "_udp";
    for (unsigned i = 0; i < count; ++i) {
        if (!strcmp(types[i].service, target) && !strcmp(types[i].proto, proto)) {
            return count;
        }
    }
    memcpy(types[count].service, target, strlen(target) + 1);
    strcpy(types[count++].proto, proto);
    return count;
}
unsigned netdisc_types_answer(
    const uint8_t *p, size_t size, uint16_t id, netdisc_type_t *types, unsigned count, unsigned cap)
{
    if (count > cap || size < 12 || u16(p) != id || (u16(p + 2) & 0xfa0f) != 0x8000) {
        return count;
    }
    size_t pos = 12;
    char owner[256];
    char target[256];
    for (unsigned q = 0; q < u16(p + 4); ++q) {
        if (!dns_name(p, size, &pos, owner, sizeof owner) || size - pos < 4) {
            return count;
        }
        pos += 4;
    }
    unsigned records = (unsigned)u16(p + 6) + u16(p + 8) + u16(p + 10);
    for (unsigned r = 0; r < records && count < cap; ++r) {
        if (!dns_name(p, size, &pos, owner, sizeof owner) || size - pos < 10) {
            break;
        }
        unsigned type = u16(p + pos);
        unsigned cls = u16(p + pos + 2) & 0x7fff;
        unsigned len = u16(p + pos + 8);
        bool live = p[pos + 4] || p[pos + 5] || p[pos + 6] || p[pos + 7];
        pos += 10;
        if (len > size - pos) {
            break;
        }
        size_t end = pos;
        if (live && type == 12 && cls == 1 && !strcasecmp(owner, "_services._dns-sd._udp.local") &&
            dns_name(p, size, &end, target, sizeof target) && end == pos + len) {
            count = type_add(types, count, target);
        }
        pos += len;
    }
    return count;
}

static bool field_copy(const char *s, size_t n, char *out, size_t cap)
{
    while (n && (*s == ' ' || *s == '\t')) {
        ++s;
        --n;
    }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) {
        --n;
    }
    if (!n || n >= cap) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        if ((unsigned char)s[i] < 32) {
            return false;
        }
    }
    memcpy(out, s, n);
    out[n] = 0;
    return true;
}

bool netdisc_ssdp_answer(const char *p, size_t n, netdisc_ssdp_t *out)
{
    memset(out, 0, sizeof *out);
    if (n < 16 || n > 2048 || memchr(p, 0, n) || memcmp(p, "HTTP/1.1 200", 12) != 0 || p[12] != ' ') {
        return false;
    }
    const char *end = p + n;
    const char *line = memchr(p, '\n', n);
    if (!line) {
        return false;
    }
    ++line;
    bool terminated = false;
    while (line < end) {
        const char *next = memchr(line, '\n', (size_t)(end - line));
        if (!next) {
            return false;
        }
        if (next == line || (next == line + 1 && *line == '\r')) {
            terminated = true;
            break;
        }
        const char *colon = memchr(line, ':', (size_t)(next - line));
        if (!colon) {
            return false;
        }
        char *value = NULL;
        size_t cap = 0;
        size_t key = (size_t)(colon - line);
        if (key == 8 && !strncasecmp(line, "location", key)) {
            value = out->location;
            cap = sizeof out->location;
        }
        if (key == 3 && !strncasecmp(line, "usn", key)) {
            value = out->usn;
            cap = sizeof out->usn;
        }
        if (key == 2 && !strncasecmp(line, "st", key)) {
            value = out->type;
            cap = sizeof out->type;
        }
        if (value && (value[0] || !field_copy(colon + 1, (size_t)(next - colon - 1), value, cap))) {
            return false;
        }
        line = next + 1;
    }
    return terminated && out->location[0] && out->usn[0] && out->type[0];
}

bool netdisc_description_url(const char *url, const char *peer, uint16_t *port)
{
    if (strncmp(url, "http://", 7) != 0) {
        return false;
    }
    const char *host = url + 7;
    const char *p = host;
    while ((*p >= '0' && *p <= '9') || *p == '.') {
        ++p;
    }
    if ((size_t)(p - host) != strlen(peer) || strncmp(host, peer, (size_t)(p - host)) != 0) {
        return false;
    }
    unsigned value = 80;
    if (*p == ':') {
        ++p;
        value = 0;
        unsigned digits = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (unsigned)(*p++ - '0');
            if (++digits > 5 || value > 65535) {
                return false;
            }
        }
        if (!digits || !value) {
            return false;
        }
    }
    if (*p != '/') {
        return false;
    }
    for (const char *s = p; *s; ++s) {
        if ((unsigned char)*s <= 32 || *s == '#' || *s == '\\') {
            return false;
        }
    }
    *port = (uint16_t)value;
    return true;
}

/* Extract direct children of the root device, not an embedded device. This
 * bounded tokenizer does not resolve DTDs or external entities. Unknown XML
 * constructs reject the description, leaving the SSDP announcement usable. */
/* One character of text: controls other than tab and line breaks refuse the
 * document, white space becomes a plain space. */
static bool xml_append(char *out, size_t cap, size_t *used, unsigned c)
{
    if ((c < 32 && c != '\n' && c != '\r' && c != '\t') || *used + 1 >= cap) {
        return false;
    }
    out[(*used)++] = c <= 32 ? ' ' : (char)c;
    return true;
}
/* A comment, or a CDATA section whose text is kept, at s[*i]; *i is left on
 * its last character. Any other markup inside text refuses the document. */
static bool xml_markup(const char *s, size_t n, size_t *i, char *out, size_t cap, size_t *used)
{
    bool comment = n - *i >= 4 && !memcmp(s + *i, "<!--", 4);
    bool cdata = n - *i >= 9 && !memcmp(s + *i, "<![CDATA[", 9);
    if (!comment && !cdata) {
        return false;
    }
    size_t k = *i + (comment ? 4 : 9);
    size_t first = k;
    const char *terminator = comment ? "-->" : "]]>";
    while (k + 3 <= n && memcmp(s + k, terminator, 3) != 0) {
        ++k;
    }
    if (k + 3 > n) {
        return false;
    }
    for (size_t b = first; cdata && b < k; ++b) {
        if (!xml_append(out, cap, used, (unsigned char)s[b])) {
            return false;
        }
    }
    *i = k + 2;
    return true;
}
/* The code point of "&#...;" or "&#x...;", digits from s[k] to s[end]. */
static bool xml_charref(const char *s, size_t k, size_t end, unsigned *out)
{
    unsigned value = 0;
    unsigned base = 10;
    if (s[k] == 'x' || s[k] == 'X') {
        base = 16;
        ++k;
    }
    if (k == end) {
        return false;
    }
    for (; k < end; ++k) {
        unsigned digit = (unsigned char)s[k];
        if (digit >= '0' && digit <= '9') {
            digit -= '0';
        } else if (base == 16 && digit >= 'a' && digit <= 'f') {
            digit -= 'a' - 10;
        } else if (base == 16 && digit >= 'A' && digit <= 'F') {
            digit -= 'A' - 10;
        } else {
            return false;
        }
        if (digit >= base || value > 0x10ffff / base) {
            return false;
        }
        value = value * base + digit;
    }
    if (!value || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff) ||
        (value < 32 && value != 9 && value != 10 && value != 13)) {
        return false;
    }
    *out = value;
    return true;
}
/* A code point of 128 or more, as UTF-8. */
static bool utf8_put(unsigned value, char *out, size_t cap, size_t *used)
{
    static const unsigned char lead[5] = {0, 0, 0xc0, 0xe0, 0xf0};
    static const unsigned char mask[5] = {0, 0, 31, 15, 7};
    unsigned bytes;
    if (value < 0x800) {
        bytes = 2;
    } else if (value < 0x10000) {
        bytes = 3;
    } else {
        bytes = 4;
    }
    if (*used + bytes >= cap) {
        return false;
    }
    for (unsigned b = 0; b < bytes; ++b) {
        unsigned shift = 6 * (bytes - b - 1);
        unsigned byte = (value >> shift) & (b ? 63u : mask[bytes]);
        out[(*used)++] = (char)(byte | (b ? 0x80u : lead[bytes]));
    }
    return true;
}
/* The entity at s[*i], appended; *i is left on its ';'. */
static bool xml_entity(const char *s, size_t n, size_t *i, char *out, size_t cap, size_t *used)
{
    const char *semi = memchr(s + *i, ';', n - *i);
    if (!semi) {
        return false;
    }
    const size_t len = (size_t)(semi - s - *i + 1);
    const char *e = s + *i;
    unsigned c;
    if (len == 5 && !memcmp(e, "&amp;", 5)) {
        c = '&';
    } else if (len == 4 && !memcmp(e, "&lt;", 4)) {
        c = '<';
    } else if (len == 4 && !memcmp(e, "&gt;", 4)) {
        c = '>';
    } else if (len == 6 && !memcmp(e, "&quot;", 6)) {
        c = '"';
    } else if (len == 6 && !memcmp(e, "&apos;", 6)) {
        c = '\'';
    } else if (len > 3 && e[1] == '#') {
        if (!xml_charref(s, *i + 2, (size_t)(semi - s), &c)) {
            return false;
        }
    } else {
        return false;
    }
    *i += len - 1;
    return c >= 128 ? utf8_put(c, out, cap, used) : xml_append(out, cap, used, c);
}
static bool xml_text(const char *s, size_t n, char *out, size_t cap)
{
    size_t used = 0;
    while (n && (unsigned char)*s <= 32) {
        ++s;
        --n;
    }
    while (n && (unsigned char)s[n - 1] <= 32) {
        --n;
    }
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = (unsigned char)s[i];
        bool ok;
        if (c == '<') {
            ok = xml_markup(s, n, &i, out, cap, &used);
        } else if (c == '&') {
            ok = xml_entity(s, n, &i, out, cap, &used);
        } else {
            ok = xml_append(out, cap, &used, c);
        }
        if (!ok) {
            return false;
        }
    }
    out[used] = 0;
    return true;
}

typedef struct {
    char stack[24][48];
    size_t text_begin[24];
    unsigned depth;
    unsigned device_depth;
    bool root_seen;
    bool root_device_seen;
    netdisc_device_t result;
} xml_walk_t;
static bool xml_blank(const char *p, size_t from, size_t to)
{
    for (size_t b = from; b < to; ++b) {
        if ((unsigned char)p[b] > 32) {
            return false;
        }
    }
    return true;
}
/* Past a section that ends in `terminator`, from p[k]; false if it never
 * ends. */
static bool xml_past(const char *p, size_t n, size_t k, const char *terminator, size_t *pos)
{
    while (k + 3 <= n && memcmp(p + k, terminator, 3) != 0) {
        ++k;
    }
    if (k + 3 > n) {
        return false;
    }
    *pos = k + 3;
    return true;
}
static const char *xml_local(const char *name)
{
    const char *local = strrchr(name, ':');
    return local ? local + 1 : name;
}
/* The closing tag of an element: one of the root device's fields is kept. */
static bool xml_close(xml_walk_t *w, const char *p, const char *name, size_t begin)
{
    if (!w->depth || strcmp(w->stack[w->depth - 1], name) != 0) {
        return false;
    }
    if (w->device_depth && w->depth == w->device_depth + 1) {
        char *value = NULL;
        size_t cap = 0;
        const char *local = xml_local(name);
        if (!strcmp(local, "friendlyName")) {
            value = w->result.friendly;
            cap = sizeof w->result.friendly;
        }
        if (!strcmp(local, "manufacturer")) {
            value = w->result.manufacturer;
            cap = sizeof w->result.manufacturer;
        }
        if (!strcmp(local, "modelName")) {
            value = w->result.model;
            cap = sizeof w->result.model;
        }
        const size_t text = w->text_begin[w->depth - 1];
        if (value && !xml_text(p + text, begin - text, value, cap)) {
            return false;
        }
    }
    if (w->depth == w->device_depth) {
        w->device_depth = 0;
    }
    --w->depth;
    return true;
}
/* An opening tag: one <root>, and the first <device> inside it. */
static bool xml_open(xml_walk_t *w, const char *name, size_t text_begin)
{
    if (w->depth >= 24) {
        return false;
    }
    strcpy(w->stack[w->depth], name);
    w->text_begin[w->depth++] = text_begin;
    const char *local = xml_local(name);
    if (w->depth == 1) {
        if (w->root_seen || strcmp(local, "root") != 0) {
            return false;
        }
        w->root_seen = true;
    }
    if (!w->root_device_seen && w->depth == 2 && !strcmp(local, "device")) {
        w->device_depth = w->depth;
        w->root_device_seen = true;
    }
    return true;
}
/* The element tag at p[begin], up to its '>' at p[finish]. */
static bool xml_tag(xml_walk_t *w, const char *p, size_t begin, size_t finish)
{
    bool closing = p[begin + 1] == '/';
    bool empty = finish > begin && p[finish - 1] == '/';
    size_t k = begin + (closing ? 2 : 1);
    size_t name_begin = k;
    while (k < finish && p[k] != ' ' && p[k] != '\t' && p[k] != '\r' && p[k] != '\n' && p[k] != '/') {
        ++k;
    }
    size_t len = k - name_begin;
    if (!len || len >= sizeof w->stack[0]) {
        return false;
    }
    char name[48];
    memcpy(name, p + name_begin, len);
    name[len] = 0;
    if (closing) {
        return xml_close(w, p, name, begin);
    }
    return empty || xml_open(w, name, finish + 1);
}
/* One piece of markup at p[begin]; *pos moves past it. */
static bool xml_step(xml_walk_t *w, const char *p, size_t n, size_t begin, size_t *pos)
{
    const char *tag = p + begin;
    if (n - begin >= 9 && !memcmp(tag, "<![CDATA[", 9)) {
        return w->depth && xml_past(p, n, begin + 9, "]]>", pos);
    }
    if (n - begin >= 4 && !memcmp(tag, "<!--", 4)) {
        return xml_past(p, n, begin + 4, "-->", pos);
    }
    const char *close = memchr(tag, '>', n - begin);
    if (!close) {
        return false;
    }
    size_t finish = (size_t)(close - p);
    *pos = finish + 1;
    if (tag[1] == '?') {
        return true;
    }
    return tag[1] != '!' && xml_tag(w, p, begin, finish);
}
bool netdisc_device_xml(const char *p, size_t n, netdisc_device_t *out)
{
    memset(out, 0, sizeof *out);
    if (!n || n > NETDISC_XML_MAX || memchr(p, 0, n)) {
        return false;
    }
    xml_walk_t w;
    memset(&w, 0, sizeof w);
    size_t pos = n >= 3 && !memcmp(p, "\xef\xbb\xbf", 3) ? 3 : 0;
    while (pos < n) {
        const char *tag = memchr(p + pos, '<', n - pos);
        if (!tag) {
            break;
        }
        size_t begin = (size_t)(tag - p);
        if (!w.depth && !xml_blank(p, pos, begin)) {
            return false;
        }
        if (!xml_step(&w, p, n, begin, &pos)) {
            return false;
        }
    }
    if (!xml_blank(p, pos, n) || w.depth || !w.root_device_seen) {
        return false;
    }
    *out = w.result;
    return true;
}
