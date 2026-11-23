#include "nfc_ndef.h"
#include "nfc_memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>

static const char *const uri_prefix[] = {
    "",
    "http://www.",
    "https://www.",
    "http://",
    "https://",
    "tel:",
    "mailto:",
    "ftp://anonymous:anonymous@",
    "ftp://ftp.",
    "ftps://",
    "sftp://",
    "smb://",
    "nfs://",
    "ftp://",
    "dav://",
    "news:",
    "telnet://",
    "imap:",
    "rtsp://",
    "urn:",
    "pop:",
    "sip:",
    "sips:",
    "tftp:",
    "btspp://",
    "btl2cap://",
    "btgoep://",
    "tcpobex://",
    "irdaobex://",
    "file://",
    "urn:epc:id:",
    "urn:epc:tag:",
    "urn:epc:pat:",
    "urn:epc:raw:",
    "urn:epc:",
    "urn:nfc:",
};

/* A Type-2 data area is at most 255 units of eight bytes. Lock and
 * Memory Control TLVs describe physical bytes to skip in the logical stream. */
typedef struct {
    const uint8_t *data;
    size_t at, end;
    uint8_t *skip;
} tlv_cursor_t;

static int tlv_byte(tlv_cursor_t *cursor)
{
    while (cursor->at < cursor->end) {
        size_t at = cursor->at++;
        size_t relative = at >= 16 ? at - 16 : 0;
        if (!cursor->skip || !(cursor->skip[relative / 8] & (1u << (relative % 8)))) {
            return cursor->data[at];
        }
    }
    return -1;
}

static bool tlv_skip_area(tlv_cursor_t *cursor, int type)
{
    int location = tlv_byte(cursor);
    int count = tlv_byte(cursor);
    int layout = tlv_byte(cursor);
    if (location < 0 || count < 0 || layout < 0 || !(layout & 15)) {
        return false;
    }
    size_t at = (size_t)(location >> 4) * (1u << (layout & 15)) + (location & 15);
    size_t bytes = count ? count : 256;
    if (type == 1) {
        bytes = (bytes + 7) / 8;
    }
    if (at < cursor->at) {
        return false;
    }
    while (bytes-- && at < cursor->end) {
        size_t relative = at++ - 16;
        cursor->skip[relative / 8] |= 1u << (relative % 8);
    }
    return true;
}

/* A message whose bytes may straddle the lock and reserved areas: gathered first, then walked. */
static bool tlv_message(tlv_cursor_t *cursor, int size, nfc_ndef_record_cb visit, void *context)
{
    uint8_t *message = malloc(size);
    if (!message) {
        return false;
    }
    int i = 0;
    int byte;
    while (i < size && (byte = tlv_byte(cursor)) >= 0) {
        message[i++] = byte;
    }
    if (i == size) {
        nfc_ndef_each(message, size, visit, context);
    }
    free(message);
    return i == size;
}

static void tlv_messages(tlv_cursor_t cursor, nfc_ndef_record_cb visit, void *context)
{
    int type;
    while ((type = tlv_byte(&cursor)) >= 0 && type != 0xfe) {
        if (type == 0) {
            continue;
        }
        int size = tlv_byte(&cursor);
        if (size == 255) {
            int high = tlv_byte(&cursor);
            int low = tlv_byte(&cursor);
            if (high < 0 || low < 0) {
                return;
            }
            size = high * 256 + low;
        }
        if (size < 0 || (size_t)size > cursor.end - cursor.at) {
            return;
        }
        if (cursor.skip && (type == 1 || type == 2)) {
            if (size != 3 || !tlv_skip_area(&cursor, type)) {
                return;
            }
        } else if (type == 3 && size) {
            if (!cursor.skip) {
                nfc_ndef_each(cursor.data + cursor.at, size, visit, context);
                cursor.at += size;
                continue;
            }
            if (!tlv_message(&cursor, size, visit, context)) {
                return;
            }
        } else {
            while (size--) {
                if (tlv_byte(&cursor) < 0) {
                    return;
                }
            }
        }
    }
}

static bool classic_blocks(const board_nfc_tag_t *tag, unsigned first, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        if (!nfc_classic_valid(tag->valid_blocks, first + i)) {
            return false;
        }
    }
    return true;
}

static bool mad_crc(const uint8_t *p, unsigned size)
{
    uint8_t crc = 0xe3;
    for (unsigned i = 1; i < size; i++) {
        crc ^= p[i];
        for (unsigned b = 0; b < 8; b++) {
            crc = (crc << 1) ^ ((crc & 0x80) ? 0x1d : 0);
        }
    }
    return crc == p[0];
}

/* NXP AN10787 and AN1305: MAD sector directory, NFC AID 03E1, and
 * linear data made from the referenced sectors without their trailers. */
static void classic_messages(
    const board_nfc_tag_t *tag, const uint8_t *data, size_t length, nfc_ndef_record_cb visit, void *context)
{
    if (length != 16u * tag->blocks || (tag->blocks != 20 && tag->blocks != 64 && tag->blocks != 256) ||
        !classic_blocks(tag, 1, 3) || !(data[57] & 0x80) || !mad_crc(data + 16, 32)) {
        return;
    }
    unsigned version = data[57] & 3;
    if (version != 1 && version != 2) {
        return;
    }
    bool mad2 = version == 2 && tag->blocks == 256 && classic_blocks(tag, 64, 3) && mad_crc(data + 1024, 48);
    unsigned sectors;
    if (tag->blocks == 20) {
        sectors = 5;
    } else if (mad2) {
        sectors = 40;
    } else {
        sectors = 16;
    }
    uint8_t *linear = NULL;
    size_t size = 0;
    for (unsigned sector = 1; sector < sectors; sector++) {
        if (sector == 16) {
            continue;
        }
        const uint8_t *aid = sector < 16 ? data + 16 + 2 * sector : data + 1024 + 2 * (sector - 16);
        if (aid[0] != 0x03 || aid[1] != 0xe1) {
            continue;
        }
        unsigned first = sector < 32 ? sector * 4 : 128 + (sector - 32) * 16;
        unsigned blocks = sector < 32 ? 3 : 15;
        for (unsigned i = 0; i < blocks; i++) {
            if (!classic_blocks(tag, first + i, 1)) {
                goto present;
            }
            if (!linear) {
                linear = malloc(length);
            }
            if (!linear) {
                return;
            }
            memcpy(linear + size, data + (first + i) * 16u, 16);
            size += 16;
        }
    }
present:
    if (size) {
        tlv_messages((tlv_cursor_t){.data = linear, .end = size}, visit, context);
    }
    free(linear);
}

void nfc_ndef_memory(
    const board_nfc_tag_t *tag, const uint8_t *data, size_t length, nfc_ndef_record_cb visit, void *context)
{
    if (!tag || !data || !visit) {
        return;
    }
    if (tag->type == BOARD_NFC_T_CLASSIC) {
        classic_messages(tag, data, length, visit, context);
    } else if (tag->type == BOARD_NFC_T_ULTRALIGHT && length >= 16 && data[12] == 0xe1 &&
               data[13] >> 4 == 1 && !(data[15] >> 4)) {
        size_t end = 16 + (size_t)data[14] * 8;
        uint8_t skip[255] = {0};
        tlv_messages((tlv_cursor_t){.data = data, .at = 16, .end = end < length ? end : length, .skip = skip},
            visit, context);
    } else if (tag->type == BOARD_NFC_T_ISO15693 && length >= 4 && (data[0] == 0xe1 || data[0] == 0xe2) &&
               (data[1] & 0xcc) == 0x40) {
        unsigned header = data[2] ? 4 : 8;
        if (length < header || (header == 8 && data[0] != 0xe2)) {
            return;
        }
        size_t units = header == 4 ? data[2] : ((unsigned)data[6] << 8) | data[7];
        size_t end = header + units * 8;
        tlv_messages(
            (tlv_cursor_t){.data = data, .at = header, .end = end < length ? end : length}, visit, context);
    }
}

static uint32_t read_utf8(const uint8_t **data, size_t *size)
{
    uint32_t first = *(*data)++;
    --*size;
    if (first < 0x80) {
        return first;
    }
    unsigned count;
    if (first >= 0xf0) {
        count = 3;
    } else if (first >= 0xe0) {
        count = 2;
    } else {
        count = 1;
    }
    if (first < 0xc2 || first > 0xf4 || *size < count) {
        return 0xfffd;
    }
    uint32_t value = first & (0x7f >> (count + 1));
    for (unsigned i = 0; i < count; i++) {
        uint8_t next = (*data)[i];
        if ((next & 0xc0) != 0x80) {
            return 0xfffd;
        }
        value = (value << 6) | (next & 0x3f);
    }
    *data += count;
    *size -= count;
    if ((count == 2 && value < 0x800) || (count == 3 && value < 0x10000) || value > 0x10ffff ||
        (value >= 0xd800 && value <= 0xdfff)) {
        return 0xfffd;
    }
    return value;
}

static uint16_t read_unit(const uint8_t *p, bool little)
{
    return little ? ((uint16_t)p[1] << 8) | p[0] : ((uint16_t)p[0] << 8) | p[1];
}

static uint32_t read_utf16(const uint8_t **data, size_t *size, bool little)
{
    if (*size < 2) {
        *size = 0;
        return 0xfffd;
    }
    uint32_t first = read_unit(*data, little);
    *data += 2;
    *size -= 2;
    if (first < 0xd800 || first > 0xdfff) {
        return first;
    }
    if (first >= 0xdc00 || *size < 2) {
        return 0xfffd;
    }
    uint32_t next = read_unit(*data, little);
    if (next < 0xdc00 || next > 0xdfff) {
        return 0xfffd;
    }
    *data += 2;
    *size -= 2;
    return 0x10000 + ((first - 0xd800) << 10) + (next - 0xdc00);
}

static size_t write_utf8(char *p, uint32_t value)
{
    if (value < 0x80) {
        p[0] = (char)value;
        return 1;
    }
    unsigned count;
    if (value < 0x800) {
        count = 2;
    } else if (value < 0x10000) {
        count = 3;
    } else {
        count = 4;
    }
    for (unsigned i = count - 1; i > 0; i--) {
        p[i] = (char)(0x80 | (value & 0x3f));
        value >>= 6;
    }
    p[0] = (char)((0xff << (8 - count)) | value);
    return count;
}

static void present(const uint8_t *p, size_t size, nfc_ndef_kind_t kind, const char *prefix, bool utf16,
    nfc_ndef_record_cb visit, void *context)
{
    char value[512];
    bool uri = kind == NFC_NDEF_URI;
    size_t used = strlen(prefix);
    memcpy(value, prefix, used);
    bool little = false;
    if (utf16 && size >= 2) {
        uint16_t bom = read_unit(p, false);
        if (bom == 0xfeff || bom == 0xfffe) {
            little = bom == 0xfffe;
            p += 2;
            size -= 2;
        }
    }
    while (size && sizeof value - used >= 8) {
        uint32_t cp = utf16 ? read_utf16(&p, &size, little) : read_utf8(&p, &size);
        if (cp == '\r' && !uri) {
            if (size && ((!utf16 && *p == '\n') || (utf16 && size >= 2 && read_unit(p, little) == '\n'))) {
                continue;
            }
            cp = '\n';
        }
        if ((cp < 0x20 && (uri || cp != '\n')) || (cp >= 0x7f && cp <= 0x9f)) {
            cp = 0xfffd;
        }
        used += write_utf8(value + used, cp);
    }
    if (size) {
        memcpy(value + used, "...", 3);
        used += 3;
    }
    value[used] = 0;
    if (used) {
        visit(kind, value, context);
    }
}

static bool media_type(const uint8_t *type, unsigned length, const char *name)
{
    return length == strlen(name) && !strncasecmp((const char *)type, name, length);
}

/* Read selected unfolded UTF-8 properties and skip embedded content. */
/* Takes one line off the front of data, with its CR/LF; returns the line's length. */
static size_t line_take(const uint8_t **data, size_t *size)
{
    const uint8_t *line = *data;
    while (*size && **data != '\r' && **data != '\n') {
        (*data)++;
        (*size)--;
    }
    size_t length = *data - line;
    if (*size && **data == '\r') {
        (*data)++;
        (*size)--;
    }
    if (*size && **data == '\n') {
        (*data)++;
        (*size)--;
    }
    return length;
}

/* A content line's property name: after any group prefix, before its parameters. */
static const uint8_t *property_name(const uint8_t *line, const uint8_t *colon, size_t *name_length)
{
    const uint8_t *name = line;
    *name_length = 0;
    if (!colon) {
        return name;
    }
    for (const uint8_t *p = line; p < colon && *p != ';'; p++) {
        if (*p == '.') {
            name = p + 1;
        }
    }
    while (name + *name_length < colon && name[*name_length] != ';') {
        (*name_length)++;
    }
    return name;
}

typedef struct {
    char text[512];
    size_t used;
} text_out_t;

/* Appends a value with its escapes undone, following its folded continuation
 * lines; those are consumed from data even when the value is not shown. */
static void value_append(text_out_t *out, const uint8_t *part, const uint8_t *end, const uint8_t **data,
    size_t *size, bool show, bool split)
{
    for (;;) {
        while (show && part < end && out->used < sizeof out->text - 1) {
            uint8_t c = *part++;
            if (c == '\\' && part < end) {
                c = *part++;
                if (c == 'n' || c == 'N') {
                    c = ' ';
                }
            } else if (c == ';' && split) {
                c = ' ';
            }
            out->text[out->used++] = c;
        }
        if (!*size || (**data != ' ' && **data != '\t')) {
            return;
        }
        (*data)++;
        (*size)--;
        part = *data;
        end = part + line_take(data, size);
    }
}

static void text_object(
    const uint8_t *data, size_t size, bool calendar, nfc_ndef_record_cb visit, void *context)
{
    static const char *const contact[] = {"FN", "N", "ORG", "TEL", "EMAIL", "ADR", "URL"};
    static const char *const event[] = {"SUMMARY", "DTSTART", "DTEND", "LOCATION", "DESCRIPTION"};
    const char *const *properties = calendar ? event : contact;
    unsigned count = calendar ? sizeof event / sizeof *event : sizeof contact / sizeof *contact;
    const char *begin = calendar ? "BEGIN:VEVENT" : "BEGIN:VCARD";
    const char *end_marker = calendar ? "END:VEVENT" : "END:VCARD";
    text_out_t out;
    out.used = 0;
    bool began = false;
    bool ended = false;
    bool have_name = false;
    unsigned nested = 0;
    while (size && !ended) {
        const uint8_t *line = data;
        size_t length = line_take(&data, &size);
        const uint8_t *colon = memchr(line, ':', length);
        if (!began) {
            began = media_type(line, length, begin);
            if (!began && !calendar) {
                return;
            }
            continue;
        }
        if (calendar && length >= 6 && !strncasecmp((const char *)line, "BEGIN:", 6)) {
            nested++;
            continue;
        }
        if (nested) {
            if (length >= 4 && !strncasecmp((const char *)line, "END:", 4)) {
                nested--;
            }
            continue;
        }
        if (media_type(line, length, end_marker)) {
            ended = true;
            break;
        }
        size_t name_length;
        const uint8_t *name = property_name(line, colon, &name_length);
        unsigned property = 0;
        while (property < count && !media_type(name, name_length, properties[property])) {
            property++;
        }
        bool show = colon && property < count && (calendar || property != 1 || !have_name);
        bool split = !calendar && (property == 1 || property == 2 || property == 5);
        size_t start = out.used;
        value_append(&out, colon ? colon + 1 : line, line + length, &data, &size, show, split);
        if (out.used > start) {
            have_name |= property < 2;
            if (out.used < sizeof out.text) {
                out.text[out.used++] = '\n';
            }
        }
    }
    if (ended && out.used) {
        present((const uint8_t *)out.text, out.used - 1, calendar ? NFC_NDEF_CALENDAR : NFC_NDEF_CONTACT, "",
            false, visit, context);
    }
}

typedef struct {
    const uint8_t *data;
    size_t size;
} media_span_t;

static bool wsc_attribute(media_span_t *span, unsigned *type, media_span_t *value)
{
    const uint8_t *p = span->data;
    if (span->size < 4) {
        return false;
    }
    *type = (unsigned)p[0] << 8 | p[1];
    unsigned size = (unsigned)p[2] << 8 | p[3];
    if (size > span->size - 4) {
        return false;
    }
    *value = (media_span_t){p + 4, size};
    span->data += 4 + size;
    span->size -= 4 + size;
    return true;
}

static bool wifi_credential(media_span_t credential, nfc_ndef_record_cb visit, void *context)
{
    media_span_t ssid = {0};
    media_span_t key = {0};
    media_span_t value;
    unsigned type;
    unsigned auth = 0;
    while (credential.size) {
        if (!wsc_attribute(&credential, &type, &value)) {
            return false;
        }
        if (type == 0x1045 && value.size && value.size <= 32) {
            ssid = value;
        } else if (type == 0x1027 && value.size <= 64) {
            key = value;
        } else if (type == 0x1003 && value.size == 2) {
            auth = (unsigned)value.data[0] << 8 | value.data[1];
        }
    }
    if (!visit || !ssid.size) {
        return true;
    }
    const char *security = NULL;
    switch (auth) {
    case 1:
        security = "OPEN";
        break;
    case 2:
        security = "WPA-Personal";
        break;
    case 4:
        security = "Shared key";
        break;
    case 8:
        security = "WPA-Enterprise";
        break;
    case 0x10:
        security = "WPA2-Enterprise";
        break;
    case 0x20:
        security = "WPA2-Personal";
        break;
    case 0x22:
        security = "WPA/WPA2-Personal";
        break;
    default:
        break;
    }
    uint8_t out[160];
    size_t used = 0;
    memcpy(out + used, "SSID: ", 6);
    used += 6;
    memcpy(out + used, ssid.data, ssid.size);
    used += ssid.size;
    if (security) {
        out[used++] = '\n';
        size_t n = strlen(security);
        memcpy(out + used, security, n);
        used += n;
    }
    if (key.size) {
        memcpy(out + used, "\nKey: ", 6);
        used += 6;
        memcpy(out + used, key.data, key.size);
        used += key.size;
    }
    present(out, used, NFC_NDEF_WIFI, "", false, visit, context);
    return true;
}

static void wifi(media_span_t span, nfc_ndef_record_cb visit, void *context)
{
    /* Validate the entire WSC container before presenting credentials. */
    for (unsigned pass = 0; pass < 2; pass++) {
        media_span_t rest = span;
        media_span_t value;
        unsigned type;
        while (rest.size) {
            if (!wsc_attribute(&rest, &type, &value)) {
                return;
            }
            if (type == 0x100e && !wifi_credential(value, pass ? visit : NULL, context)) {
                return;
            }
        }
    }
}

static void bluetooth(const uint8_t *data, size_t size, bool le, nfc_ndef_record_cb visit, void *context)
{
    const uint8_t *address = NULL;
    media_span_t name = {0};
    if (!le) {
        if (size < 8 || ((unsigned)data[1] << 8 | data[0]) != size) {
            return;
        }
        address = data + 2;
        data += 8;
        size -= 8;
    }
    while (size) {
        unsigned length = *data++;
        size--;
        if (!length) {
            break;
        }
        if (length > size) {
            return;
        }
        if (*data == 0x09 || (*data == 0x08 && !name.data)) {
            name = (media_span_t){data + 1, length - 1};
        }
        if (le && *data == 0x1b && length == 8 && data[7] <= 1) {
            address = data + 1;
        }
        data += length;
        size -= length;
    }
    if (!address) {
        return;
    }
    char mac[18];
    snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", address[5], address[4], address[3], address[2],
        address[1], address[0]);
    if (!name.size) {
        visit(NFC_NDEF_BLUETOOTH, mac, context);
        return;
    }
    char prefix[20];
    snprintf(prefix, sizeof prefix, "%s\n", mac);
    present(name.data, name.size, NFC_NDEF_BLUETOOTH, prefix, false, visit, context);
}

static void uri_list(const uint8_t *data, size_t size, nfc_ndef_record_cb visit, void *context)
{
    while (size) {
        size_t length = 0;
        while (length < size && data[length] != '\r' && data[length] != '\n') {
            length++;
        }
        if (length && data[0] != '#' && memchr(data, ':', length)) {
            present(data, length, NFC_NDEF_URI, "", false, visit, context);
        }
        size_t consumed = length + (length < size);
        data += consumed;
        size -= consumed;
    }
}

enum {
    NDEF_TOP,
    NDEF_POSTER,
    NDEF_HANDOVER
};

static void alternative_carrier(const uint8_t *data, size_t size, nfc_ndef_record_cb visit, void *context)
{
    if (size < 4 || data[0] > 3 || !data[1] || data[1] > size - 3) {
        return;
    }
    unsigned reference_size = data[1];
    const uint8_t *reference = data + 2;
    data += 2 + reference_size;
    size -= 2 + reference_size;
    unsigned auxiliary = *data++;
    size--;
    while (auxiliary--) {
        if (!size || !*data || *data >= size) {
            return;
        }
        unsigned bytes = 1u + *data;
        size -= bytes;
        data += bytes;
    }
    if (!size) {
        present(reference, reference_size, NFC_NDEF_HANDOVER, "ID ", false, visit, context);
    }
}

/* Each physical record contributes to at most one logical payload. */
static bool walk(const uint8_t *p, size_t size, uint8_t *scratch, size_t *need, nfc_ndef_record_cb visit,
    void *context, unsigned depth);

/* A MIME-typed record, by its media type. */
static void media_record(const uint8_t *type, unsigned type_size, const uint8_t *payload, size_t size,
    nfc_ndef_record_cb visit, void *context)
{
    if (media_type(type, type_size, "text/vcard") || media_type(type, type_size, "text/x-vcard")) {
        text_object(payload, size, false, visit, context);
    } else if (media_type(type, type_size, "text/calendar")) {
        text_object(payload, size, true, visit, context);
    } else if (media_type(type, type_size, "text/uri-list")) {
        uri_list(payload, size, visit, context);
    } else if (media_type(type, type_size, "application/vnd.wfa.wsc")) {
        wifi((media_span_t){payload, size}, visit, context);
    } else if (media_type(type, type_size, "application/vnd.bluetooth.ep.oob")) {
        bluetooth(payload, size, false, visit, context);
    } else if (media_type(type, type_size, "application/vnd.bluetooth.le.oob")) {
        bluetooth(payload, size, true, visit, context);
    } else if (media_type(type, type_size, "text/plain") || media_type(type, type_size, "application/json")) {
        present(payload, size, NFC_NDEF_TEXT, "", false, visit, context);
    }
}

/* A smart poster or handover record: a message inside the record. */
static void nested_message(
    const uint8_t *type, const uint8_t *payload, size_t size, nfc_ndef_record_cb visit, void *context)
{
    unsigned nested_type = NDEF_POSTER;
    uint8_t version = 0;
    if (!memcmp(type, "Hs", 2) || !memcmp(type, "Hr", 2)) {
        if (size < 2 || payload[0] >> 4 != 1) {
            return;
        }
        version = *payload++;
        size--;
        nested_type = NDEF_HANDOVER;
    } else if (memcmp(type, "Sp", 2) != 0) {
        return;
    }
    size_t nested = 0;
    if (!walk(payload, size, NULL, &nested, NULL, NULL, nested_type)) {
        return;
    }
    uint8_t *buffer = nested ? malloc(nested) : NULL;
    if (nested && !buffer) {
        return;
    }
    if (version) {
        char label[10];
        snprintf(label, sizeof label, "%c%c %u.%u", type[0], type[1], version >> 4, version & 15);
        visit(NFC_NDEF_HANDOVER, label, context);
    }
    walk(payload, size, buffer, &nested, visit, context, nested_type);
    free(buffer);
}

static void logical_record(uint8_t tnf, const uint8_t *type, unsigned type_size, const uint8_t *payload,
    size_t size, nfc_ndef_record_cb visit, void *context, unsigned depth)
{
    if (tnf == 1 && type_size == 1 && type[0] == 'T' && size) {
        unsigned skip = 1 + (payload[0] & 0x3f);
        if (!(payload[0] & 0x40) && skip <= size) {
            present(payload + skip, size - skip, NFC_NDEF_TEXT, "", payload[0] & 0x80, visit, context);
        }
    } else if (tnf == 1 && type_size == 1 && type[0] == 'U' && size &&
               payload[0] < sizeof uri_prefix / sizeof uri_prefix[0]) {
        present(payload + 1, size - 1, NFC_NDEF_URI, uri_prefix[payload[0]], false, visit, context);
    } else if (tnf == 3 && type_size) {
        present(type, type_size, NFC_NDEF_URI, "", false, visit, context);
    } else if (tnf == 2 && size) {
        media_record(type, type_size, payload, size, visit, context);
    } else if (tnf == 4 && type_size == 15 && !memcmp(type, "android.com:pkg", 15) && size) {
        present(payload, size, NFC_NDEF_ANDROID, "", false, visit, context);
    } else if (depth == NDEF_POSTER && tnf == 1 && type_size == 1 && type[0] == 't' && size) {
        present(payload, size, NFC_NDEF_TARGET, "", false, visit, context);
    } else if (depth == NDEF_POSTER && tnf == 1 && type_size == 1 && type[0] == 's' && size == 4) {
        unsigned bytes =
            (unsigned)payload[0] << 24 | (unsigned)payload[1] << 16 | (unsigned)payload[2] << 8 | payload[3];
        char value[24];
        snprintf(value, sizeof value, "%u B", bytes);
        visit(NFC_NDEF_TARGET, value, context);
    } else if (depth == NDEF_HANDOVER && tnf == 1 && type_size == 2 && !memcmp(type, "ac", 2)) {
        alternative_carrier(payload, size, visit, context);
    } else if (depth == NDEF_TOP && tnf == 1 && type_size == 2) {
        nested_message(type, payload, size, visit, context);
    }
}

static uint32_t be_size(const uint8_t *p, unsigned length_size)
{
    uint32_t payload_size = 0;
    for (unsigned i = 0; i < length_size; i++) {
        payload_size = (payload_size << 8) | p[i];
    }
    return payload_size;
}

/* A chunk's payload, appended to the record being reassembled. */
static void chunk_append(
    uint8_t *scratch, size_t *assembled, size_t *need, const uint8_t *payload, uint32_t payload_size)
{
    if (scratch && payload_size) {
        memcpy(scratch + *assembled, payload, payload_size);
    }
    *assembled += payload_size;
    if (*assembled > *need) {
        *need = *assembled;
    }
}

static bool walk(const uint8_t *p, size_t size, uint8_t *scratch, size_t *need, nfc_ndef_record_cb visit,
    void *context, unsigned depth)
{
    bool first = true, chunk = false;
    size_t assembled = 0;
    uint8_t initial_tnf = 0;
    uint8_t initial_type_size = 0;
    const uint8_t *initial_type = NULL;
    while (size >= 3) {
        uint8_t flags = p[0];
        uint8_t type_size = p[1];
        uint8_t tnf = flags & 7;
        bool end = flags & 0x40, more = flags & 0x20, id = flags & 8;
        unsigned length_size = flags & 0x10 ? 1 : 4;
        size_t header = 2 + length_size + id;
        if (first != (bool)(flags & 0x80) || size < header || (end && more) || tnf == 7 ||
            chunk != (tnf == 6) || (chunk && (id || type_size))) {
            return false;
        }
        uint32_t payload_size = be_size(p + 2, length_size);
        unsigned id_size = id ? p[header - 1] : 0;
        size_t body = header + type_size + id_size;
        if (body > size || payload_size > size - body ||
            (!tnf && (more || type_size || id_size || payload_size)) || (tnf == 5 && type_size)) {
            return false;
        }
        const uint8_t *type = p + header;
        const uint8_t *payload = p + body;
        if (!chunk && more) {
            initial_tnf = tnf;
            initial_type = type;
            initial_type_size = type_size;
            assembled = 0;
        }
        if (more || chunk) {
            chunk_append(scratch, &assembled, need, payload, payload_size);
        }
        if (visit && !more) {
            if (chunk) {
                logical_record(
                    initial_tnf, initial_type, initial_type_size, scratch, assembled, visit, context, depth);
            } else {
                logical_record(tnf, type, type_size, payload, payload_size, visit, context, depth);
            }
        }
        size -= body + payload_size;
        p += body + payload_size;
        if (end) {
            return !size;
        }
        first = false;
        chunk = more;
    }
    return false;
}

bool nfc_ndef_each(const uint8_t *message, size_t length, nfc_ndef_record_cb visit, void *context)
{
    size_t need = 0;
    if (!message || !visit || length > 8192 || !walk(message, length, NULL, &need, NULL, NULL, 0)) {
        return false;
    }
    uint8_t *scratch = need ? malloc(need) : NULL;
    if (need && !scratch) {
        return false;
    }
    bool valid = walk(message, length, scratch, &need, visit, context, 0);
    free(scratch);
    return valid;
}
