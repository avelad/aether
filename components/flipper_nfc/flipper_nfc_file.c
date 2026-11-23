#include "flipper_nfc_calypso.h"
#include "flipper_nfc_file_i.h"
#include <furi.h>
#include "nfc_memory.h"
#include "flipper_nfc_v_i.h"
#include <nfc/protocols/slix/slix_device_defs.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_device_defs.h>
#include <nfc/protocols/iso14443_3b/iso14443_3b_i.h>
#include <nfc/protocols/iso14443_3b/iso14443_3b_device_defs.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_device_defs.h>
#include <nfc/protocols/iso14443_4b/iso14443_4b_i.h>
#include <nfc/protocols/iso14443_4b/iso14443_4b_device_defs.h>
#include <nfc/protocols/iso15693_3/iso15693_3.h>
#include <nfc/protocols/iso15693_3/iso15693_3_device_defs.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <nfc/protocols/mf_desfire/mf_desfire.h>
#include <nfc/protocols/st25tb/st25tb.h>
#include <nfc/protocols/felica/felica.h>
#include "flipper_nfc_felica.h"
#include <flipper_format/flipper_format_i.h>
#include <toolbox/stream/stream.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

static const NfcDeviceBase *const models[] = {
    &nfc_device_iso14443_3a,
    &nfc_device_iso14443_3b,
    &nfc_device_iso14443_4a,
    &nfc_device_iso14443_4b,
    &nfc_device_iso15693_3,
    &nfc_device_slix,
    &nfc_device_felica,
    &nfc_device_st25tb,
    &nfc_device_mf_classic,
    &nfc_device_mf_ultralight,
    &nfc_device_mf_desfire,
};
bool flipper_nfc_st25tb_info(const uint8_t uid[8], uint8_t *type, uint16_t *blocks)
{
    switch (uid[2] >> 2) {
    case 0:
    case 3:
        *type = St25tbTypeX4k;
        break;
    case 4:
        *type = St25tbTypeX512;
        break;
    case 6:
        *type = St25tbType512Ac;
        break;
    case 7:
        *type = St25tbType04k;
        break;
    case 12:
        *type = St25tbType512At;
        break;
    case 15:
        *type = St25tbType02k;
        break;
    default:
        return false;
    }
    *blocks = st25tb_get_block_count(*type);
    return true;
}

bool flipper_nfc_st25tb_restore(const board_nfc_tag_t *tag, size_t length)
{
    uint8_t type;
    uint16_t blocks;
    return tag && tag->kind == BOARD_NFC_ST25TB && tag->type == BOARD_NFC_T_ST25TB && tag->uid_len == 8 &&
           tag->uid[0] == 0xe0 && tag->uid[1] == 0x02 && flipper_nfc_st25tb_info(tag->uid, &type, &blocks) &&
           type == tag->st25tb_type && tag->block_size == 4 && tag->blocks == blocks &&
           length == (size_t)blocks * 4;
}

bool flipper_nfc_st25tb_unlocked(uint8_t type, unsigned block, const uint8_t otp[4])
{
    if (type >= St25tbTypeNum || block < 7 || block >= st25tb_get_block_count(type)) {
        return false;
    }
    if (block >= 16) {
        return true;
    }
    /* ST sends each block least significant byte first. The 512AT/AC map
     * has individual lock bits; the other models share b24 for blocks 7–8. */
    unsigned bit = 16 + block;
    if (block == 7 && type != St25tbType512At && type != St25tbType512Ac) {
        bit = 24;
    }
    return (otp[bit / 8] & (1u << (bit % 8))) != 0;
}

bool flipper_nfc_iso_tlv(
    const uint8_t **data, size_t *size, unsigned *tag, const uint8_t **value, size_t *length)
{
    const uint8_t *p = *data;
    size_t n = *size;
    if (n < 2) {
        return false;
    }
    *tag = *p++;
    n--;
    if ((*tag & 31) == 31) {
        unsigned count = 0;
        uint8_t part;
        do {
            if (!n || count++ == 3) {
                return false;
            }
            part = *p++;
            n--;
            *tag = (*tag << 8) | part;
        } while (part & 0x80);
    }
    if (!n) {
        return false;
    }
    *length = *p++;
    n--;
    if (*length & 0x80) {
        unsigned count = *length & 0x7f;
        if (!count || count > 2 || count > n) {
            return false;
        }
        *length = 0;
        while (count--) {
            *length = *length * 256 + *p++;
            n--;
        }
    }
    if (*length > n) {
        return false;
    }
    *value = p;
    *data = p + *length;
    *size = n - *length;
    return true;
}

static bool iso_directory(
    const uint8_t *data, size_t size, uint16_t *count, flipper_nfc_iso_app_cb callback, void *context)
{
    *count = 0;
    while (size) {
        if (*data == 0xff || !*data) {
            data++;
            size--;
            continue;
        }
        unsigned tag;
        const uint8_t *value;
        size_t length;
        if (!flipper_nfc_iso_tlv(&data, &size, &tag, &value, &length)) {
            return false;
        }
        if (tag != 0x61) {
            continue;
        }
        const uint8_t *aid = NULL;
        const uint8_t *label = NULL;
        size_t aid_size = 0;
        size_t label_size = 0;
        while (length) {
            const uint8_t *field;
            size_t field_size;
            if (!flipper_nfc_iso_tlv(&value, &length, &tag, &field, &field_size)) {
                return false;
            }
            if (tag == 0x4f) {
                if (aid || !field_size || field_size > 16) {
                    return false;
                }
                aid = field;
                aid_size = field_size;
            } else if (tag == 0x50 && !label) {
                label = field;
                label_size = field_size;
            }
        }
        if (!aid) {
            return false;
        }
        (*count)++;
        if (callback) {
            callback(aid, aid_size, label, label_size, context);
        }
    }
    return true;
}

/* Reject oversized counts and malformed Classic byte tokens before entering
 * upstream loaders, which assume files produced by a trusted Flipper. */
static size_t value_tokens(const uint8_t *v, const uint8_t *end)
{
    size_t tokens = 0;
    for (const uint8_t *p = v; p < end;) {
        while (p < end && isspace(*p)) {
            p++;
        }
        if (p == end) {
            break;
        }
        tokens++;
        while (p < end && !isspace(*p)) {
            p++;
        }
    }
    return tokens;
}
/* FeliCa's public-block loader converts the first 48 characters into a
 * fixed 16-byte block. Require its native spaced spelling. */
static bool felica_data_valid(const uint8_t *v, const uint8_t *end)
{
    size_t remaining = (size_t)(end - v);
    for (size_t i = 0; i + 6 <= remaining; i++) {
        if (memcmp(v + i, "Data: ", 6) != 0) {
            continue;
        }
        const uint8_t *p = v + i + 6;
        for (unsigned byte = 0; byte < 16; byte++) {
            if (end - p < 3 || !isxdigit(p[0]) || !isxdigit(p[1]) || p[2] != ' ') {
                return false;
            }
            p += 3;
        }
        if (p == end || *p != '|') {
            return false;
        }
        p++;
        while (p < end && isspace(*p)) {
            p++;
        }
        if (p != end) {
            return false;
        }
    }
    return true;
}
static bool decimal_key(const char *key)
{
    static const char *const keys[] = {"Application Count", "Block Count", "Pages total", "Pages read",
        "Blocks total", "Blocks read", "System found", "Area found", "Service found", "Public blocks read"};
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (!strcmp(key, keys[i])) {
            return true;
        }
    }
    return false;
}
static bool decimal_valid(const char *key, const uint8_t *v, const uint8_t *end)
{
    unsigned long n = 0;
    if (v == end) {
        return false;
    }
    while (v < end && isdigit(*v)) {
        n = n * 10 + (*v++ - '0');
        if (n > 510) {
            return false;
        }
    }
    while (v < end && isspace(*v)) {
        v++;
    }
    if (v != end) {
        return false;
    }
    return !(!strcmp(key, "Application Count") && n > 32) && !(!strcmp(key, "Block Count") && n > 256) &&
           !(!strcmp(key, "Blocks total") && n > 28) && !(!strcmp(key, "System found") && n > 16);
}
static bool line_valid(const uint8_t *line, const uint8_t *end)
{
    const uint8_t *colon = memchr(line, ':', (size_t)(end - line));
    if (!colon || line[0] == '#') {
        return true;
    }
    size_t k = (size_t)(colon - line);
    if (k > 100) {
        return false;
    }
    char key[101];
    memcpy(key, line, k);
    key[k] = 0;
    const uint8_t *v = colon + 1;
    while (v < end && isspace(*v)) {
        v++;
    }
    size_t tokens = value_tokens(v, end);
    if (strstr(key, "Access Rights") && tokens > 28) {
        return false;
    }
    if (strstr(key, "File IDs") && (!tokens || tokens > 32)) {
        return false;
    }
    if (!strcmp(key, "T1...Tk") && tokens > 27) {
        return false;
    }
    if (!felica_data_valid(v, end)) {
        return false;
    }
    return !decimal_key(key) || decimal_valid(key, v, end);
}
static bool preflight(const uint8_t *text, size_t size)
{
    if (!text || !size || size > FLIPPER_NFC_FILE_MAX || memchr(text, 0, size)) {
        return false;
    }
    size_t pos = 0;
    while (pos < size) {
        size_t end = pos;
        while (end < size && text[end] != '\n') {
            end++;
        }
        if (!line_valid(text + pos, text + end)) {
            return false;
        }
        pos = end + 1;
    }
    return true;
}

static FlipperFormat *format_from(const uint8_t *text, size_t size)
{
    FlipperFormat *ff = flipper_format_string_alloc();
    Stream *stream = flipper_format_get_raw_stream(ff);
    if (stream_write(stream, text, size) != size || !flipper_format_rewind(ff)) {
        flipper_format_free(ff);
        return NULL;
    }
    return ff;
}

static bool copy_payload(uint8_t *out, size_t cap, size_t *length, const void *data, size_t size)
{
    if (size > cap || size > FLIPPER_NFC_PAYLOAD_MAX) {
        return false;
    }
    if (out && size) {
        memcpy(out, data, size);
    }
    *length = size;
    return true;
}

/* The native Classic loader indexes fixed-width tokens. Validate their spelling
 * and uniqueness before it can turn a malformed line into apparent known data. */
/* One "Block N: xx xx …" line: its number and 16 bytes, hex or "??". */
static bool classic_line(const uint8_t *text, size_t pos, size_t end, uint64_t seen[4])
{
    size_t at = pos + 6;
    unsigned block = 0;
    while (at < end && isdigit(text[at])) {
        block = block * 10 + text[at++] - '0';
        if (block >= 256) {
            return false;
        }
    }
    if (at >= end || text[at] != ':' || nfc_classic_valid(seen, block)) {
        return false;
    }
    at++;
    while (at < end && text[at] == ' ') {
        at++;
    }
    size_t last = end;
    while (last > at && (text[last - 1] == ' ' || text[last - 1] == '\r')) {
        last--;
    }
    if (last - at != 47) {
        return false;
    }
    for (unsigned byte = 0; byte < 16; byte++) {
        unsigned p = (unsigned)at + byte * 3;
        bool hidden = text[p] == '?' && text[p + 1] == '?';
        if (!hidden && !(isxdigit(text[p]) && isxdigit(text[p + 1]))) {
            return false;
        }
        if (byte < 15 && text[p + 2] != ' ') {
            return false;
        }
    }
    nfc_classic_mark(seen, block);
    return true;
}
static unsigned classic_type_blocks(FlipperFormat *ff)
{
    FuriString *type = furi_string_alloc();
    flipper_format_rewind(ff);
    unsigned blocks = 0;
    if (flipper_format_read_string(ff, "Mifare Classic type", type)) {
        if (furi_string_equal_str(type, "MINI")) {
            blocks = 20;
        } else if (furi_string_equal_str(type, "1K")) {
            blocks = 64;
        } else if (furi_string_equal_str(type, "4K")) {
            blocks = 256;
        }
    }
    furi_string_free(type);
    return blocks;
}
static bool classic_preflight(FlipperFormat *ff, const uint8_t *text, size_t size)
{
    uint32_t version = 0;
    flipper_format_rewind(ff);
    if (!flipper_format_read_uint32(ff, "Data format version", &version, 1) || version != 2) {
        return false;
    }
    uint64_t seen[4] = {0};
    unsigned count = 0;
    for (size_t pos = 0; pos < size;) {
        size_t end = pos;
        while (end < size && text[end] != '\n') {
            end++;
        }
        if (end - pos > 6 && !memcmp(text + pos, "Block ", 6) && isdigit(text[pos + 6])) {
            if (!classic_line(text, pos, end, seen)) {
                return false;
            }
            count++;
        }
        pos = end + 1;
    }
    unsigned blocks = classic_type_blocks(ff);
    if (count != blocks || !blocks) {
        return false;
    }
    for (unsigned b = 0; b < blocks; b++) {
        if (!nfc_classic_valid(seen, b)) {
            return false;
        }
    }
    return flipper_format_rewind(ff);
}

static void from_iso(board_nfc_tag_t *t, const Iso14443_3aData *iso)
{
    t->kind = BOARD_NFC_A;
    t->uid_len = iso->uid_len;
    memcpy(t->uid, iso->uid, sizeof t->uid);
    t->atqa = iso->atqa[0] | ((uint16_t)iso->atqa[1] << 8);
    t->sak = iso->sak;
}
static void to_iso(Iso14443_3aData *iso, const board_nfc_tag_t *t)
{
    memset(iso, 0, sizeof *iso);
    memcpy(iso->uid, t->uid, t->uid_len);
    iso->uid_len = t->uid_len;
    iso->atqa[0] = t->atqa;
    iso->atqa[1] = t->atqa >> 8;
    iso->sak = t->sak;
}
/* Metroflip's ATR detector and T-mobilitat parser describe this layout. */
uint32_t flipper_nfc_tmobilitat_serial(const uint8_t *history, size_t size)
{
    if (size < 6 || history[0] != 0x2a || history[1] != 0x26) {
        return 0;
    }
    const uint8_t *p = history + size - 4;
    uint32_t serial = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    return serial == UINT32_MAX ? 0 : serial;
}

bool flipper_nfc_tmoney_ats(const uint8_t *history, size_t size)
{
    return size >= 2 && history[0] == 0x04 && history[1] == 0x09;
}

static void from_ats(board_nfc_tag_t *t, const Iso14443_4aData *iso)
{
    from_iso(t, iso->iso14443_3a_data);
    const Iso14443_4aAtsData *a = &iso->ats_data;
    unsigned n = 0;
    t->ats[n++] = a->tl;
    if (a->tl > 1) {
        t->ats[n++] = a->t0;
        if (a->t0 & 0x10) {
            t->ats[n++] = a->ta_1;
        }
        if (a->t0 & 0x20) {
            t->ats[n++] = a->tb_1;
        }
        if (a->t0 & 0x40) {
            t->ats[n++] = a->tc_1;
        }
        size_t extra = simple_array_get_count(a->t1_tk);
        if (extra <= sizeof t->ats - n) {
            if (extra) {
                memcpy(t->ats + n, simple_array_cget_data(a->t1_tk), extra);
            }
            n += extra;
        }
    }
    t->ats_len = n;
}
bool flipper_nfc_file_structured(const board_nfc_tag_t *t)
{
    return t->type == BOARD_NFC_T_DESFIRE || t->type == BOARD_NFC_T_TYPE4;
}

typedef struct {
    FlipperFormat *ff;
    const NfcDeviceBase *model;
    void *data;
    uint8_t uid[10], uid_len, *ndef;
    uint32_t ndef_length;
    uint16_t ndef_id;
    bool has_ndef;
    uint8_t iso_aid[16], iso_aid_length;
    bool iso_file;
    uint16_t iso_applications;
    uint8_t *empty_files;
    size_t empty_count;
    bool content_checked;
    uint8_t *calypso;
    unsigned calypso_count, calypso_files;
} Native;
static void native_close(Native *n)
{
    free(n->calypso);
    free(n->empty_files);
    free(n->ndef);
    if (n->data) {
        n->model->free(n->data);
    }
    if (n->ff) {
        flipper_format_free(n->ff);
    }
}
static bool native_calypso(Native *n)
{
    uint32_t bytes;
    const uint8_t rid[] = {0xa0, 0, 0, 4, 4};
    if (!n->iso_file || n->ndef_id != FLIPPER_CALYPSO_ENV || n->ndef_length != FLIPPER_CALYPSO_RECORD_BYTES ||
        n->iso_aid_length < sizeof rid || memcmp(n->iso_aid, rid, sizeof rid) != 0) {
        return false;
    }
    flipper_calypso_profile_t profile = flipper_calypso_profile(n->ndef);
    if (profile == FLIPPER_CALYPSO_UNKNOWN) {
        return false;
    }
    flipper_format_rewind(n->ff);
    if (!flipper_format_get_value_count(n->ff, "Aether Calypso records", &bytes) || !bytes ||
        bytes % FLIPPER_CALYPSO_RECORD_STRIDE ||
        bytes > FLIPPER_CALYPSO_MAX_RECORDS * FLIPPER_CALYPSO_RECORD_STRIDE) {
        return false;
    }
    n->calypso = malloc(bytes);
    if (!n->calypso) {
        return false;
    }
    flipper_format_rewind(n->ff);
    if (!flipper_format_read_hex(n->ff, "Aether Calypso records", n->calypso, bytes)) {
        return false;
    }
    n->calypso_count = bytes / FLIPPER_CALYPSO_RECORD_STRIDE;
    unsigned seen[3] = {0};
    for (unsigned i = 0; i < n->calypso_count; i++) {
        const uint8_t *p = n->calypso + i * FLIPPER_CALYPSO_RECORD_STRIDE;
        unsigned file = (unsigned)p[0] << 8 | p[1];
        unsigned record = p[2];
        unsigned group;
        unsigned max;
        if (file == FLIPPER_CALYPSO_CONTRACTS) {
            group = 0;
            max = profile == FLIPPER_CALYPSO_RAV_KAV ? 1 : 4;
        } else if (file == FLIPPER_CALYPSO_EVENTS) {
            group = 1;
            max = 3;
        } else if ((file == FLIPPER_CALYPSO_BALANCE && profile == FLIPPER_CALYPSO_RAV_KAV) ||
                   (file == FLIPPER_CALYPSO_COUNTERS && profile == FLIPPER_CALYPSO_NAVIGO)) {
            group = 2;
            max = 1;
        } else {
            return false;
        }
        if (!record || record > max || (seen[group] & (1u << record))) {
            return false;
        }
        if (!seen[group]) {
            n->calypso_files++;
        }
        seen[group] |= 1u << record;
    }
    return true;
}

static bool known_empty(const Native *n, const uint8_t aid[3], uint8_t id, const MfDesfireFileSettings *s)
{
    bool empty = (s->type <= MfDesfireFileTypeBackup && !s->data.size) ||
                 ((s->type == MfDesfireFileTypeLinearRecord || s->type == MfDesfireFileTypeCyclicRecord) &&
                     !s->record.cur);
    if (!empty) {
        return false;
    }
    for (size_t i = 0; i < n->empty_count; i++) {
        if (!memcmp(n->empty_files + i * 4, aid, 3) && n->empty_files[i * 4 + 3] == id) {
            return true;
        }
    }
    return false;
}
static bool public_empty_file(const MfDesfireFileSettings *s)
{
    if (s->comm != MfDesfireFileCommunicationSettingsPlaintext) {
        return false;
    }
    bool free_read = false;
    for (unsigned i = 0; i < s->access_rights_len; i++) {
        if ((s->access_rights[i] >> 12) == 14 || ((s->access_rights[i] >> 4) & 15) == 14) {
            free_read = true;
        }
    }
    return free_read &&
           ((s->type <= MfDesfireFileTypeBackup && !s->data.size) ||
               ((s->type == MfDesfireFileTypeLinearRecord || s->type == MfDesfireFileTypeCyclicRecord) &&
                   !s->record.cur));
}
/* The upstream Lite loader can return success after a short block list.
 * Re-read each declared native record with an exact token count. */
static bool felica_records(FlipperFormat *ff, FelicaData *model)
{
    if (!flipper_format_rewind(ff)) {
        return false;
    }
    if (!flipper_format_key_exist(ff, "Blocks total")) {
        return model->blocks_total == 0;
    }
    uint32_t total = 0;
    uint32_t read = 0;
    if (!flipper_format_rewind(ff) || !flipper_format_read_uint32(ff, "Blocks total", &total, 1) ||
        total > NFC_F_BLOCKS || !flipper_format_read_uint32(ff, "Blocks read", &read, 1) || read > total) {
        return false;
    }
    memset(&model->data, 0, sizeof model->data);
    for (unsigned i = 0; i < NFC_F_BLOCKS; i++) {
        uint8_t *record = model->data.dump + i * NFC_F_RECORD_BYTES;
        record[0] = 0xff;
        if (i >= total) {
            continue;
        }
        char key[16];
        snprintf(key, sizeof key, "Block %u", i);
        uint32_t count = 0;
        if (!flipper_format_rewind(ff) || !flipper_format_get_value_count(ff, key, &count) ||
            count != NFC_F_RECORD_BYTES || !flipper_format_read_hex(ff, key, record, count)) {
            return false;
        }
    }
    model->blocks_total = total;
    return true;
}

/* Flipper saves numbered public blocks by system and service. The app uses
 * the contiguous prefix from block zero and preserves it in the native format. */
static size_t felica_transit_blocks(const FelicaData *data, board_nfc_tag_t *tag, uint8_t *dump)
{
    for (size_t i = 0; i < simple_array_get_count(data->systems); i++) {
        const FelicaSystem *system = simple_array_cget(data->systems, i);
        uint16_t service = flipper_felica_transit_service(system->system_code);
        if (!service) {
            continue;
        }
        unsigned limit = system->system_code == NFC_F_JAPAN_SYSTEM ? NFC_F_TRANSIT_BLOCKS : 1;
        const uint8_t *blocks[NFC_F_TRANSIT_BLOCKS] = {0};
        bool duplicate = false;
        for (size_t j = 0; j < simple_array_get_count(system->public_blocks); j++) {
            const FelicaPublicBlock *block = simple_array_cget(system->public_blocks, j);
            if (block->service_code != service || block->block_idx >= limit) {
                continue;
            }
            if (blocks[block->block_idx]) {
                duplicate = true;
                break;
            }
            blocks[block->block_idx] = block->block.data;
        }
        if (duplicate || !blocks[0]) {
            continue;
        }
        unsigned count = 0;
        while (count < limit && blocks[count]) {
            memcpy(dump + count * NFC_F_BLOCK_BYTES, blocks[count], NFC_F_BLOCK_BYTES);
            count++;
        }
        tag->felica_system = system->system_code;
        tag->blocks = count;
        tag->block_size = NFC_F_BLOCK_BYTES;
        return count * NFC_F_BLOCK_BYTES;
    }
    return 0;
}

/* Header, device type and UID, with each model's UID and geometry rules. */
static bool native_identity(Native *n, FuriString *s, uint32_t *version, const uint8_t *text, size_t size)
{
    FlipperFormat *ff = n->ff;
    uint32_t count = 0;
    if (!flipper_format_read_header(ff, s, version) || *version != 4 ||
        !furi_string_equal_str(s, "Flipper NFC device") ||
        !flipper_format_read_string(ff, "Device type", s)) {
        return false;
    }
    for (size_t i = 0; i < sizeof models / sizeof models[0]; i++) {
        if (furi_string_equal_str(s, models[i]->protocol_name)) {
            n->model = models[i];
        }
    }
    if (!n->model || !flipper_format_get_value_count(ff, "UID", &count) || count > 10 || !count) {
        return false;
    }
    n->uid_len = count;
    if (!flipper_format_read_hex(ff, "UID", n->uid, count)) {
        return false;
    }
    if (n->model == &nfc_device_mf_classic && !classic_preflight(ff, text, size)) {
        return false;
    }
    if (n->model != &nfc_device_iso15693_3 && n->model != &nfc_device_slix) {
        return true;
    }
    if (count != 8 || n->uid[0] != 0xe0) {
        return false;
    }
    uint8_t block_size = 0;
    flipper_format_rewind(ff);
    if (!flipper_format_key_exist(ff, "Block Size")) {
        return true;
    }
    flipper_format_rewind(ff);
    return flipper_format_read_hex(ff, "Block Size", &block_size, 1) && block_size && block_size <= 32;
}
static bool native_load(Native *n, uint32_t version)
{
    FlipperFormat *ff = n->ff;
    flipper_format_rewind(ff);
    n->data = n->model->alloc();
    if (!n->model->set_uid(n->data, n->uid, n->uid_len) || !n->model->load(n->data, ff, version)) {
        return false;
    }
    if (n->model != &nfc_device_felica) {
        return true;
    }
    FelicaData *f = n->data;
    if (n->uid_len != 8 || memcmp(f->idm.data, n->uid, 8) != 0) {
        return false;
    }
    return f->workflow_type != FelicaLite || felica_records(ff, f);
}
static bool native_iso_aid(Native *n)
{
    FlipperFormat *ff = n->ff;
    uint32_t count = 0;
    flipper_format_rewind(ff);
    if (!flipper_format_key_exist(ff, "ISO application AID")) {
        return n->ndef_id == NFC_ISO_DIRECTORY_FID;
    }
    flipper_format_rewind(ff);
    if (!flipper_format_get_value_count(ff, "ISO application AID", &count) || count < 5 || count > 16) {
        return false;
    }
    n->iso_aid_length = count;
    flipper_format_rewind(ff);
    return flipper_format_read_hex(ff, "ISO application AID", n->iso_aid, count);
}
static bool native_file_data(Native *n)
{
    FlipperFormat *ff = n->ff;
    const char *key = n->iso_file ? "ISO data" : "NDEF data";
    uint32_t count = 0;
    flipper_format_rewind(ff);
    if (!flipper_format_get_value_count(ff, key, &count) || count != n->ndef_length) {
        return false;
    }
    n->ndef = malloc(count);
    if (!n->ndef) {
        return false;
    }
    flipper_format_rewind(ff);
    return flipper_format_read_hex(ff, key, n->ndef, count);
}
/* A Type-4 dump carries at most one file: its NDEF file or one ISO file. */
static bool native_type4(Native *n)
{
    FlipperFormat *ff = n->ff;
    if (n->model != &nfc_device_iso14443_4a && n->model != &nfc_device_iso14443_4b) {
        return true;
    }
    flipper_format_rewind(ff);
    bool has_ndef = flipper_format_key_exist(ff, "NDEF length");
    flipper_format_rewind(ff);
    bool has_iso = flipper_format_key_exist(ff, "ISO length");
    if (has_ndef && has_iso) {
        return false;
    }
    if (!has_ndef && !has_iso) {
        return true;
    }
    n->iso_file = has_iso;
    flipper_format_rewind(ff);
    if (!flipper_format_read_uint32(ff, n->iso_file ? "ISO length" : "NDEF length", &n->ndef_length, 1) ||
        n->ndef_length > 8192) {
        return false;
    }
    uint8_t id[2];
    flipper_format_rewind(ff);
    if (!flipper_format_read_hex(ff, n->iso_file ? "ISO file ID" : "NDEF file ID", id, 2)) {
        return false;
    }
    n->ndef_id = ((uint16_t)id[0] << 8) | id[1];
    if (n->iso_file && !native_iso_aid(n)) {
        return false;
    }
    if (n->ndef_length && !native_file_data(n)) {
        return false;
    }
    if (n->iso_file && !n->iso_aid_length &&
        !iso_directory(n->ndef, n->ndef_length, &n->iso_applications, NULL, NULL)) {
        return false;
    }
    n->has_ndef = true;
    flipper_format_rewind(ff);
    return !flipper_format_key_exist(ff, "Aether Calypso records") || native_calypso(n);
}
static bool native_desfire(Native *n, FuriString *s)
{
    FlipperFormat *ff = n->ff;
    uint32_t count = 0;
    if (n->model != &nfc_device_mf_desfire) {
        return true;
    }
    flipper_format_rewind(ff);
    if (flipper_format_key_exist(ff, "Aether empty files")) {
        flipper_format_rewind(ff);
        if (!flipper_format_get_value_count(ff, "Aether empty files", &count) || count > 4096 || count % 4) {
            return false;
        }
        n->empty_files = malloc(count ? count : 1);
        if (!n->empty_files) {
            return false;
        }
        n->empty_count = count / 4;
        flipper_format_rewind(ff);
        if (!flipper_format_read_hex(ff, "Aether empty files", n->empty_files, count)) {
            return false;
        }
    }
    flipper_format_rewind(ff);
    if (!flipper_format_key_exist(ff, "Aether content checked")) {
        return true;
    }
    flipper_format_rewind(ff);
    if (!flipper_format_read_string(ff, "Aether content checked", s) ||
        (!furi_string_equal_str(s, "true") && !furi_string_equal_str(s, "false"))) {
        return false;
    }
    n->content_checked = furi_string_equal_str(s, "true");
    return true;
}
static bool native_open(const uint8_t *text, size_t size, Native *n)
{
    memset(n, 0, sizeof *n);
    if (!preflight(text, size)) {
        return false;
    }
    n->ff = format_from(text, size);
    if (!n->ff) {
        return false;
    }
    FuriString *s = furi_string_alloc();
    uint32_t version = 0;
    bool ok = native_identity(n, s, &version, text, size) && native_load(n, version) && native_type4(n) &&
              native_desfire(n, s);
    furi_string_free(s);
    if (!ok) {
        native_close(n);
        memset(n, 0, sizeof *n);
    }
    return ok;
}
MfDesfireData *flipper_nfc_file_desfire(const uint8_t *text, size_t size)
{
    Native source;
    if (!native_open(text, size, &source)) {
        return NULL;
    }
    MfDesfireData *data = NULL;
    if (source.model == &nfc_device_mf_desfire) {
        data = source.data;
        source.data = NULL;
    }
    native_close(&source);
    return data;
}

static void decode_classic(MfClassicData *m, board_nfc_tag_t *t, const void **payload, size_t *n)
{
    from_iso(t, m->iso14443_3a_data);
    t->type = BOARD_NFC_T_CLASSIC;
    t->blocks = mf_classic_get_total_block_num(m->type);
    t->block_size = 16;
    t->key_a_mask = m->key_a_mask;
    t->key_b_mask = m->key_b_mask;
    for (unsigned b = 0; b < t->blocks; b++) {
        if (mf_classic_is_block_read(m, b)) {
            nfc_classic_mark(t->valid_blocks, b);
        }
    }
    *payload = m->block;
    *n = t->blocks * 16u;
}

static bool decode_ultralight(MfUltralightData *m, board_nfc_tag_t *t, const void **payload, size_t *n)
{
    from_iso(t, m->iso14443_3a_data);
    t->type = BOARD_NFC_T_ULTRALIGHT;
    t->ultralight_type = m->type;
    t->ultralight_identified = true;
    memcpy(t->version, &m->version, 8);
    memcpy(t->signature, m->signature.data, 32);
    for (unsigned i = 0; i < 3; i++) {
        t->counters[i] = m->counter[i].counter;
        t->tearing[i] = m->tearing_flag[i].data;
    }
    t->auth_attempts = m->auth_attempts;
    t->blocks = m->pages_total;
    t->block_size = t->blocks ? 4 : 0;
    if (m->pages_read > m->pages_total) {
        return false;
    }
    *payload = m->page;
    *n = m->pages_read * 4u;
    return true;
}

/* ISO 15693 and SLIX: system info, lock and security bits, which passwords were saved, and Aether's raw-memory fallback. */
static bool decode_v(FlipperFormat *ff, const NfcDeviceBase *model, void *data, board_nfc_tag_t *t,
    const void **payload, size_t *n)
{
    Iso15693_3Data *m = model == &nfc_device_slix ? ((SlixData *)data)->iso15693_3_data : data;
    t->kind = BOARD_NFC_V;
    t->type = BOARD_NFC_T_ISO15693;
    t->v_flags = m->system_info.flags;
    t->dsfid = m->system_info.dsfid;
    t->afi = m->system_info.afi;
    t->ic_ref = m->system_info.ic_ref;
    t->blocks = m->system_info.block_count;
    t->block_size = m->system_info.block_size;
    if (t->blocks > 256 || t->block_size > 32) {
        return false;
    }
    *n = simple_array_get_count(m->block_data);
    *payload = *n ? simple_array_cget_data(m->block_data) : NULL;
    t->v_lock_dsfid = m->settings.lock_bits.dsfid;
    t->v_lock_afi = m->settings.lock_bits.afi;
    flipper_format_rewind(ff);
    t->v_security_count =
        flipper_format_key_exist(ff, "Security Status") ? simple_array_get_count(m->block_security) : 0;
    if (t->v_security_count > 256) {
        return false;
    }
    if (t->v_security_count) {
        memcpy(t->v_security, simple_array_cget_data(m->block_security), t->v_security_count);
    }
    if (model == &nfc_device_slix) {
        flipper_nfc_v_from_slix(t, data);
        const char *const names[] = {
            "Password Read", "Password Write", "Password Privacy", "Password Destroy", "Password EAS"};
        for (unsigned i = 0; i < 5; i++) {
            flipper_format_rewind(ff);
            if (flipper_format_key_exist(ff, names[i])) {
                t->slix_password_mask |= 1u << i;
            }
        }
        flipper_format_rewind(ff);
        t->slix_system_info = flipper_format_key_exist(ff, "Protection Pointer");
        flipper_format_rewind(ff);
        t->slix_signature = flipper_format_key_exist(ff, "Signature");
    }
    flipper_format_rewind(ff);
    if (flipper_format_key_exist(ff, "Aether block count")) {
        uint32_t count = 0;
        uint32_t blocks = 0;
        uint32_t block_size = 0;
        if (*n) {
            return false;
        }
        flipper_format_rewind(ff);
        bool raw = flipper_format_key_exist(ff, "Aether raw memory");
        flipper_format_rewind(ff);
        if (raw &&
            (!flipper_format_get_value_count(ff, "Aether raw memory", &count) || !count || count > 8192)) {
            return false;
        }
        flipper_format_rewind(ff);
        if (!flipper_format_read_uint32(ff, "Aether block count", &blocks, 1) || blocks > 256) {
            return false;
        }
        if (!flipper_format_read_uint32(ff, "Aether block size", &block_size, 1) || block_size > 32) {
            return false;
        }
        if ((!blocks != !block_size) || (blocks && (count > blocks * block_size || count % block_size))) {
            return false;
        }
        if (count) {
            simple_array_init(m->block_data, count);
            *payload = simple_array_cget_data(m->block_data);
            flipper_format_rewind(ff);
            if (!flipper_format_read_hex(
                    ff, "Aether raw memory", simple_array_get_data(m->block_data), count)) {
                return false;
            }
        }
        *n = count;
        t->blocks = blocks;
        t->block_size = block_size;
    }
    return true;
}

/* FeliCa Lite-S memory, or the blocks of a standard card's transit services. */
static bool decode_felica(FlipperFormat *ff, FelicaData *m, board_nfc_tag_t *t, uint8_t *felica_dump,
    const void **payload, size_t *n)
{
    t->kind = BOARD_NFC_F;
    memcpy(t->protocol_data, m->pmm.data, 8);
    if (flipper_felica_lite_s(t) && m->blocks_total) {
        t->blocks = NFC_F_BLOCKS;
        t->block_size = NFC_F_BLOCK_BYTES;
        t->felica_blocks_read = flipper_felica_count(m->data.dump);
        if (!flipper_format_rewind(ff)) {
            return false;
        }
        if (flipper_format_key_exist(ff, "Aether FeliCa key known") &&
            (!flipper_format_rewind(ff) ||
                !flipper_format_read_bool(ff, "Aether FeliCa key known", &t->felica_key_known, 1))) {
            return false;
        }
        *payload = m->data.dump;
        *n = NFC_F_DUMP_BYTES;
    } else if (m->workflow_type == FelicaStandard) {
        *n = felica_transit_blocks(m, t, felica_dump);
        *payload = felica_dump;
    }
    return true;
}

/* DESFire: what was read, and whether anything stayed behind a key. */
static void decode_desfire(const Native *source, MfDesfireData *m, board_nfc_tag_t *t)
{
    from_ats(t, m->iso14443_4a_data);
    t->type = BOARD_NFC_T_DESFIRE;
    t->applications = simple_array_get_count(m->application_ids);
    t->protected_content = !source->content_checked && !m->master_key_settings.is_free_directory_list;
    for (unsigned i = 0; i < t->applications; i++) {
        const MfDesfireApplication *app = simple_array_cget(m->applications, i);
        t->files += simple_array_get_count(app->file_ids);
        if (!source->content_checked && !app->key_settings.is_free_directory_list) {
            t->protected_content = true;
        }
        for (unsigned j = 0; j < simple_array_get_count(app->file_data); j++) {
            const MfDesfireFileData *file = simple_array_cget(app->file_data, j);
            const MfDesfireFileSettings *settings = simple_array_cget(app->file_settings, j);
            t->content_bytes += simple_array_get_count(file->data);
            const uint8_t *aid = simple_array_cget(m->application_ids, i);
            uint8_t id = *(const uint8_t *)simple_array_cget(app->file_ids, j);
            if (simple_array_get_count(file->data) || public_empty_file(settings) ||
                known_empty(source, aid, id, settings)) {
                t->files_read++;
            } else {
                t->protected_content = true;
            }
        }
    }
}

/* ISO 14443-4A/B: the card behind it, and the NDEF and ISO files captured from it. */
static void decode_type4(
    const Native *source, FlipperFormat *ff, const NfcDeviceBase *model, void *data, board_nfc_tag_t *t)
{
    if (model == &nfc_device_iso14443_4b) {
        const Iso14443_3bData *b = ((const Iso14443_4bData *)data)->iso14443_3b_data;
        t->kind = BOARD_NFC_B;
        memcpy(t->protocol_data, b->app_data, 4);
        memcpy(t->protocol_data + 4, &b->protocol_info, 3);
    } else {
        from_ats(t, data);
    }
    t->type = BOARD_NFC_T_TYPE4;
    if (model == &nfc_device_iso14443_4a && !source->has_ndef) {
        bool desfire_identity = false;
        flipper_format_rewind(ff);
        if (flipper_format_read_bool(ff, "Aether DESFire identity", &desfire_identity, 1) &&
            desfire_identity) {
            t->type = BOARD_NFC_T_DESFIRE;
            t->protected_content = true;
        }
    }
    if (source->has_ndef) {
        t->ndef_captured = !source->iso_file;
        t->applications = source->iso_file && !source->iso_aid_length ? source->iso_applications : 1;
        t->files = t->files_read = 1 + source->calypso_files;
        t->content_bytes = source->ndef_length + source->calypso_count * FLIPPER_CALYPSO_RECORD_BYTES;
    }
}

/* Aether's additions to an ISO 15693 file: block security, saved passwords and SLIX metadata. */
static bool decode_v_extras(FlipperFormat *ff, board_nfc_tag_t *t)
{
    uint32_t value;
    flipper_format_rewind(ff);
    if (flipper_format_key_exist(ff, "Aether security count")) {
        flipper_format_rewind(ff);
        if (!flipper_format_read_uint32(ff, "Aether security count", &value, 1) || value > t->blocks ||
            value > 256) {
            return false;
        }
        t->v_security_count = value;
        flipper_format_rewind(ff);
        if (flipper_format_key_exist(ff, "Aether block security")) {
            flipper_format_rewind(ff);
            uint32_t count = 0;
            if (!value || !flipper_format_get_value_count(ff, "Aether block security", &count) ||
                count != value ||
                !flipper_format_read_hex(ff, "Aether block security", t->v_security, value)) {
                return false;
            }
        }
    }
    flipper_format_rewind(ff);
    if (flipper_format_key_exist(ff, "Aether password mask")) {
        flipper_format_rewind(ff);
        if (!flipper_format_read_uint32(ff, "Aether password mask", &value, 1) || value > 31) {
            return false;
        }
        t->slix_password_mask = value;
    }
    flipper_format_rewind(ff);
    if (flipper_format_key_exist(ff, "Aether SLIX metadata")) {
        flipper_format_rewind(ff);
        if (!flipper_format_read_uint32(ff, "Aether SLIX metadata", &value, 1) || value > 3) {
            return false;
        }
        t->slix_system_info = value & 1;
        t->slix_signature = value & 2;
    }
    return true;
}

bool flipper_nfc_file_decode(
    const uint8_t *text, size_t size, board_nfc_tag_t *tag, uint8_t *out, size_t cap, size_t *length)
{
    Native source;
    if (!tag || !length || !native_open(text, size, &source)) {
        return false;
    }
    FlipperFormat *ff = source.ff;
    const NfcDeviceBase *model = source.model;
    void *data = source.data;
    bool ok = false;
    board_nfc_tag_t t = {0};
    size_t n = 0;
    t.uid_len = source.uid_len;
    memcpy(t.uid, source.uid, t.uid_len);
    uint8_t felica_dump[NFC_F_TRANSIT_BLOCKS * NFC_F_BLOCK_BYTES];
    do {
        const void *payload = NULL;
        if (model == &nfc_device_mf_classic) {
            decode_classic(data, &t, &payload, &n);
        } else if (model == &nfc_device_mf_ultralight) {
            if (!decode_ultralight(data, &t, &payload, &n)) {
                break;
            }
        } else if (model == &nfc_device_iso15693_3 || model == &nfc_device_slix) {
            if (!decode_v(ff, model, data, &t, &payload, &n)) {
                break;
            }
        } else if (model == &nfc_device_st25tb) {
            St25tbData *m = data;
            t.kind = BOARD_NFC_ST25TB;
            t.type = BOARD_NFC_T_ST25TB;
            t.st25tb_type = m->type;
            t.blocks = st25tb_get_block_count(m->type);
            t.block_size = 4;
            t.system_otp = m->system_otp_block;
            t.system_otp_read = true;
            payload = m->blocks;
            n = t.blocks * 4u;
        } else if (model == &nfc_device_iso14443_3a) {
            from_iso(&t, data);
        } else if (model == &nfc_device_iso14443_3b) {
            Iso14443_3bData *m = data;
            t.kind = BOARD_NFC_B;
            memcpy(t.protocol_data, m->app_data, 4);
            memcpy(t.protocol_data + 4, &m->protocol_info, 3);
        } else if (model == &nfc_device_felica) {
            if (!decode_felica(ff, data, &t, felica_dump, &payload, &n)) {
                break;
            }
        } else {
            if (model == &nfc_device_mf_desfire) {
                decode_desfire(&source, data, &t);
            } else {
                decode_type4(&source, ff, model, data, &t);
            }
            payload = text;
            n = size;
        }
        if (t.kind == BOARD_NFC_V) {
            if (!decode_v_extras(ff, &t)) {
                break;
            }
        }
        if (!copy_payload(out, cap, &n, payload, n)) {
            break;
        }
        if (flipper_nfc_file_structured(&t)) {
            bool incomplete = false;
            flipper_format_rewind(ff);
            if (flipper_format_read_bool(ff, "Aether incomplete", &incomplete, 1) && incomplete) {
                t.protected_content = true;
            }
        }
        *tag = t;
        *length = n;
        ok = true;
    } while (false);
    native_close(&source);
    return ok;
}

static bool pack_model(const NfcDeviceBase *model, const void *data, bool felica_key, bool desfire_identity,
    uint8_t **text, size_t *size);

/* A structured payload already is the file: check it names this tag, copy it. */
static bool encode_structured(
    const board_nfc_tag_t *t, const uint8_t *payload, size_t length, uint8_t **text, size_t *size)
{
    board_nfc_tag_t check;
    size_t n;
    if (!flipper_nfc_file_decode(payload, length, &check, NULL, FLIPPER_NFC_PAYLOAD_MAX, &n) ||
        check.type != t->type || check.uid_len != t->uid_len || memcmp(check.uid, t->uid, t->uid_len) != 0) {
        return false;
    }
    *text = malloc(length);
    if (!*text) {
        return false;
    }
    memcpy(*text, payload, length);
    *size = length;
    return true;
}
static const NfcDeviceBase *encode_model(const board_nfc_tag_t *t)
{
    uint8_t ul_type;
    if (t->type == BOARD_NFC_T_TYPE4 || t->type == BOARD_NFC_T_DESFIRE) {
        return t->kind == BOARD_NFC_B ? &nfc_device_iso14443_4b : &nfc_device_iso14443_4a;
    }
    if (t->type == BOARD_NFC_T_ULTRALIGHT && t->uid_len == 7 &&
        nfc_ul_model(t->ultralight_identified, t->ultralight_type, t->version, &ul_type)) {
        return &nfc_device_mf_ultralight;
    }
    if (t->type == BOARD_NFC_T_CLASSIC && (t->blocks || t->sak == 8 || t->sak == 9 || t->sak == 0x18)) {
        return &nfc_device_mf_classic;
    }
    switch (t->kind) {
    case BOARD_NFC_B:
        return &nfc_device_iso14443_3b;
    case BOARD_NFC_F:
        return &nfc_device_felica;
    case BOARD_NFC_V:
        return t->slix_identified ? &nfc_device_slix : &nfc_device_iso15693_3;
    case BOARD_NFC_ST25TB:
        return &nfc_device_st25tb;
    default:
        return &nfc_device_iso14443_3a;
    }
}
static unsigned classic_blocks(const board_nfc_tag_t *t)
{
    if (t->blocks) {
        return t->blocks;
    }
    if (t->sak == 9) {
        return 20;
    }
    return t->sak == 0x18 ? 256 : 64;
}
static bool encode_classic(MfClassicData *m, const board_nfc_tag_t *t, const uint8_t *payload, size_t length)
{
    unsigned blocks = classic_blocks(t);
    if (!nfc_classic_sectors(blocks) || (length && length != blocks * 16u)) {
        return false;
    }
    if (blocks == 20) {
        m->type = MfClassicTypeMini;
    } else if (blocks == 64) {
        m->type = MfClassicType1k;
    } else {
        m->type = MfClassicType4k;
    }
    to_iso(m->iso14443_3a_data, t);
    if (length) {
        memcpy(m->block, payload, length);
    }
    m->key_a_mask = t->key_a_mask;
    m->key_b_mask = t->key_b_mask;
    for (unsigned b = 0; b < t->blocks; b++) {
        if (nfc_classic_valid(t->valid_blocks, b)) {
            m->block_read_mask[b / 32] |= UINT32_C(1) << (b % 32);
        }
    }
    return true;
}
static bool encode_ultralight(
    MfUltralightData *m, const board_nfc_tag_t *t, const uint8_t *payload, size_t length)
{
    to_iso(m->iso14443_3a_data, t);
    if (length % 4 || length > sizeof m->page || t->blocks > MF_ULTRALIGHT_MAX_PAGE_NUM) {
        return false;
    }
    nfc_t2t_geometry_t g;
    m->type = t->ultralight_type;
    if (nfc_t2t_geometry(t->version, &g)) {
        if (g.pages == 45) {
            m->type = MfUltralightTypeNTAG213;
        } else if (g.pages == 135) {
            m->type = MfUltralightTypeNTAG215;
        } else {
            m->type = MfUltralightTypeNTAG216;
        }
    }
    if (m->type >= MfUltralightTypeNum) {
        return false;
    }
    memcpy(&m->version, t->version, 8);
    memcpy(m->signature.data, t->signature, 32);
    for (unsigned i = 0; i < 3; i++) {
        m->counter[i].counter = t->counters[i];
        m->tearing_flag[i].data = t->tearing[i];
    }
    m->auth_attempts = t->auth_attempts;
    m->pages_total = t->blocks ? t->blocks : length / 4;
    m->pages_read = length / 4;
    if (length) {
        memcpy(m->page, payload, length);
    }
    return true;
}
static bool encode_v(
    const NfcDeviceBase *model, void *data, const board_nfc_tag_t *t, const uint8_t *payload, size_t length)
{
    if (length > 8192 || t->blocks > 256 || t->block_size > 32 || t->v_security_count > t->blocks) {
        return false;
    }
    bool slix = model == &nfc_device_slix;
    Iso15693_3Data *m = slix ? ((SlixData *)data)->iso15693_3_data : data;
    flipper_nfc_v_to_iso(m, t, payload, length);
    if (!slix) {
        return true;
    }
    if (slix_get_type(data) != t->slix_type) {
        return false;
    }
    flipper_nfc_v_to_slix(data, t);
    return true;
}
static bool encode_st25tb(St25tbData *m, const board_nfc_tag_t *t, const uint8_t *payload, size_t length)
{
    if (t->st25tb_type >= St25tbTypeNum) {
        return false;
    }
    m->type = t->st25tb_type;
    if (length != st25tb_get_block_count(m->type) * 4u || !t->system_otp_read) {
        return false;
    }
    memcpy(m->blocks, payload, length);
    m->system_otp_block = t->system_otp;
    return true;
}
static bool encode_felica(FelicaData *m, const board_nfc_tag_t *t, const uint8_t *payload, size_t length)
{
    memcpy(m->pmm.data, t->protocol_data, 8);
    felica_get_workflow_type(m);
    if (!t->felica_system) {
        if (!length) {
            return true;
        }
        if (!flipper_felica_lite_s(t) || length != NFC_F_DUMP_BYTES) {
            return false;
        }
        memcpy(m->data.dump, payload, length);
        m->blocks_total = NFC_F_BLOCKS;
        m->blocks_read = flipper_felica_count(payload);
        return true;
    }
    uint16_t service = flipper_felica_transit_service(t->felica_system);
    unsigned limit = t->felica_system == NFC_F_JAPAN_SYSTEM ? NFC_F_TRANSIT_BLOCKS : 1;
    if (m->workflow_type != FelicaStandard || !service || !t->blocks || t->blocks > limit ||
        length != t->blocks * NFC_F_BLOCK_BYTES) {
        return false;
    }
    simple_array_init(m->systems, 1);
    FelicaSystem *system = simple_array_get(m->systems, 0);
    system->system_code = t->felica_system;
    simple_array_init(system->services, 1);
    *(FelicaService *)simple_array_get(system->services, 0) =
        (FelicaService){.code = service, .attr = service & 0x3f};
    simple_array_init(system->public_blocks, t->blocks);
    for (unsigned i = 0; i < t->blocks; i++) {
        FelicaPublicBlock *block = simple_array_get(system->public_blocks, i);
        block->service_code = service;
        block->block_idx = i;
        memcpy(block->block.data, payload + i * NFC_F_BLOCK_BYTES, NFC_F_BLOCK_BYTES);
    }
    return true;
}
static void encode_3b(Iso14443_3bData *b, const board_nfc_tag_t *t)
{
    memcpy(b->app_data, t->protocol_data, 4);
    memcpy(&b->protocol_info, t->protocol_data + 4, 3);
}
static bool encode_fill(
    const NfcDeviceBase *model, void *data, const board_nfc_tag_t *t, const uint8_t *payload, size_t length)
{
    if (model == &nfc_device_mf_classic) {
        return encode_classic(data, t, payload, length);
    }
    if (model == &nfc_device_mf_ultralight) {
        return encode_ultralight(data, t, payload, length);
    }
    if (model == &nfc_device_iso15693_3 || model == &nfc_device_slix) {
        return encode_v(model, data, t, payload, length);
    }
    if (model == &nfc_device_st25tb) {
        return encode_st25tb(data, t, payload, length);
    }
    if (model == &nfc_device_felica) {
        return encode_felica(data, t, payload, length);
    }
    if (model == &nfc_device_iso14443_3b) {
        encode_3b(data, t);
    } else if (model == &nfc_device_iso14443_4a) {
        Iso14443_4aData *m = data;
        iso14443_4a_reset(m);
        to_iso(m->iso14443_3a_data, t);
    } else if (model == &nfc_device_iso14443_4b) {
        encode_3b(((Iso14443_4bData *)data)->iso14443_3b_data, t);
    } else {
        to_iso(data, t);
    }
    return true;
}
static bool v_extras_write(FlipperFormat *ff, const board_nfc_tag_t *t, const uint8_t *payload, size_t length)
{
    uint32_t blocks = t->blocks;
    uint32_t block_size = t->block_size;
    uint32_t security = t->v_security_count;
    uint32_t mask = t->slix_password_mask;
    uint32_t metadata = (t->slix_system_info ? 1u : 0u) | (t->slix_signature ? 2u : 0u);
    if (!ff || !stream_seek(flipper_format_get_raw_stream(ff), 0, StreamOffsetFromEnd) ||
        !flipper_format_write_uint32(ff, "Aether security count", &security, 1) ||
        !flipper_format_write_uint32(ff, "Aether password mask", &mask, 1) ||
        !flipper_format_write_uint32(ff, "Aether SLIX metadata", &metadata, 1)) {
        return false;
    }
    if (t->blocks && length == t->blocks * t->block_size) {
        return true;
    }
    return flipper_format_write_uint32(ff, "Aether block count", &blocks, 1) &&
           flipper_format_write_uint32(ff, "Aether block size", &block_size, 1) &&
           (!length || flipper_format_write_hex(ff, "Aether raw memory", payload, length)) &&
           (!security || flipper_format_write_hex(ff, "Aether block security", t->v_security, security));
}
/* Re-emit a packed ISO 15693 file with Aether's raw-memory extras appended. */
static bool v_extras(
    const board_nfc_tag_t *t, const uint8_t *payload, size_t length, uint8_t **text, size_t *size)
{
    FlipperFormat *ff = format_from(*text, *size);
    free(*text);
    *text = NULL;
    bool ok = false;
    if (v_extras_write(ff, t, payload, length)) {
        Stream *stream = flipper_format_get_raw_stream(ff);
        size_t n = stream_size(stream);
        *text = malloc(n);
        if (*text && stream_rewind(stream) && stream_read(stream, *text, n) == n) {
            *size = n;
            ok = true;
        }
        if (!ok) {
            free(*text);
            *text = NULL;
        }
    }
    if (ff) {
        flipper_format_free(ff);
    }
    return ok;
}
bool flipper_nfc_file_encode(
    const board_nfc_tag_t *t, const uint8_t *payload, size_t length, uint8_t **text, size_t *size)
{
    if (!t || !text || !size || !t->uid_len || t->uid_len > 10 || (length && !payload)) {
        return false;
    }
    if (flipper_nfc_file_structured(t) && length) {
        return encode_structured(t, payload, length, text, size);
    }
    const NfcDeviceBase *model = encode_model(t);
    void *data = model->alloc();
    bool ok = model->set_uid(data, t->uid, t->uid_len) && encode_fill(model, data, t, payload, length) &&
              pack_model(model, data, model == &nfc_device_felica && length && t->felica_key_known,
                  t->type == BOARD_NFC_T_DESFIRE, text, size);
    if (ok && t->kind == BOARD_NFC_V) {
        ok = v_extras(t, payload, length, text, size);
    }
    model->free(data);
    return ok;
}

static bool pack_model(const NfcDeviceBase *model, const void *data, bool felica_key, bool desfire_identity,
    uint8_t **text, size_t *size)
{
    FlipperFormat *ff = flipper_format_string_alloc();
    bool ok = false;
    size_t uid_len = 0;
    const uint8_t *uid = model->get_uid(data, &uid_len);
    do {
        if (!flipper_format_write_header_cstr(ff, "Flipper NFC device", 4) ||
            !flipper_format_write_string_cstr(ff, "Device type", model->protocol_name) ||
            !flipper_format_write_hex(ff, "UID", uid, uid_len) || !model->save(data, ff)) {
            break;
        }
        if (felica_key && !flipper_format_write_bool(ff, "Aether FeliCa key known", &felica_key, 1)) {
            break;
        }
        if (desfire_identity &&
            !flipper_format_write_bool(ff, "Aether DESFire identity", &desfire_identity, 1)) {
            break;
        }
        Stream *stream = flipper_format_get_raw_stream(ff);
        size_t n = stream_size(stream);
        if (!n || n > FLIPPER_NFC_FILE_MAX) {
            break;
        }
        uint8_t *buffer = malloc(n);
        if (!buffer) {
            break;
        }
        stream_rewind(stream);
        if (stream_read(stream, buffer, n) != n) {
            free(buffer);
            break;
        }
        *text = buffer;
        *size = n;
        ok = true;
    } while (false);
    flipper_format_free(ff);
    return ok;
}

bool flipper_nfc_file_pack(const NfcDeviceBase *model, const void *data, uint8_t **text, size_t *size)
{
    return pack_model(model, data, false, false, text, size);
}

static uint32_t file_size(const MfDesfireFileSettings *s)
{
    if (s->type <= 1) {
        return s->data.size;
    }
    if (s->type == 2) {
        return 4;
    }
    if (s->type == 3 || s->type == 4) {
        uint64_t size = (uint64_t)s->record.size * s->record.cur;
        return size > UINT32_MAX ? UINT32_MAX : (uint32_t)size;
    }
    return 0;
}
/* Type-4 pages: the NDEF or ISO file in 64-byte parts, then each Calypso record. */
static unsigned type4_content(const Native *n, unsigned page, flipper_nfc_content_t *content, bool *found)
{
    unsigned total = n->ndef_length ? (n->ndef_length + 63) / 64 : 1;
    if (page < total) {
        content->ndef = !n->iso_file;
        content->iso7816 = n->iso_file;
        content->readable = true;
        content->file = n->ndef_id;
        content->iso_aid_length = n->iso_aid_length;
        memcpy(content->iso_aid, n->iso_aid, n->iso_aid_length);
        content->declared = content->captured = n->ndef_length;
        content->offset = page * 64;
        content->length = n->ndef_length - content->offset;
        if (content->length > 64) {
            content->length = 64;
        }
        if (content->length) {
            memcpy(content->data, n->ndef + content->offset, content->length);
        }
        if (n->calypso_count) {
            content->record = 1;
        }
        *found = true;
    } else if (page - total < n->calypso_count) {
        const uint8_t *p = n->calypso + (page - total) * FLIPPER_CALYPSO_RECORD_STRIDE;
        content->iso7816 = content->readable = true;
        content->file = (unsigned)p[0] << 8 | p[1];
        content->record = p[2];
        content->iso_aid_length = n->iso_aid_length;
        memcpy(content->iso_aid, n->iso_aid, n->iso_aid_length);
        content->declared = content->captured = content->length = FLIPPER_CALYPSO_RECORD_BYTES;
        memcpy(content->data, p + 3, content->length);
        *found = true;
    }
    return total + n->calypso_count;
}
static void desfire_part(
    const Native *n, unsigned a, unsigned f, unsigned part, flipper_nfc_content_t *content)
{
    const MfDesfireData *data = n->data;
    const MfDesfireApplication *app = simple_array_cget(data->applications, a);
    const MfDesfireFileSettings *settings = simple_array_cget(app->file_settings, f);
    const MfDesfireFileData *file = simple_array_cget(app->file_data, f);
    unsigned count = simple_array_get_count(file->data);
    memcpy(content->application, simple_array_cget(data->application_ids, a), 3);
    content->file = *(const uint8_t *)simple_array_cget(app->file_ids, f);
    content->standard = settings->type == MfDesfireFileTypeStandard;
    content->backup = settings->type == MfDesfireFileTypeBackup;
    content->declared = file_size(settings);
    content->captured = count;
    content->offset = part * 64;
    content->readable =
        count || public_empty_file(settings) || known_empty(n, content->application, content->file, settings);
    content->length = count - content->offset;
    if (content->length > 64) {
        content->length = 64;
    }
    if (content->length) {
        memcpy(content->data, (const uint8_t *)simple_array_cget_data(file->data) + content->offset,
            content->length);
    }
}
/* DESFire pages: every file of every application, in 64-byte parts. */
static unsigned desfire_content(const Native *n, unsigned page, flipper_nfc_content_t *content, bool *found)
{
    const MfDesfireData *data = n->data;
    unsigned total = 0;
    for (unsigned a = 0; a < simple_array_get_count(data->applications); a++) {
        const MfDesfireApplication *app = simple_array_cget(data->applications, a);
        for (unsigned f = 0; f < simple_array_get_count(app->file_ids); f++) {
            const MfDesfireFileData *file = simple_array_cget(app->file_data, f);
            unsigned count = simple_array_get_count(file->data);
            unsigned parts = count ? (count + 63) / 64 : 1;
            if (page >= total && page - total < parts) {
                desfire_part(n, a, f, page - total, content);
                *found = true;
            }
            total += parts;
        }
    }
    return total;
}
static bool native_content(
    const Native *source, unsigned page, flipper_nfc_content_t *content, unsigned *pages)
{
    bool found = false;
    memset(content, 0, sizeof *content);
    *pages = 0;
    if ((source->model == &nfc_device_iso14443_4a || source->model == &nfc_device_iso14443_4b) &&
        source->has_ndef) {
        *pages = type4_content(source, page, content, &found);
    } else if (source->model == &nfc_device_mf_desfire) {
        *pages = desfire_content(source, page, content, &found);
    }
    return found;
}
bool flipper_nfc_file_content(
    const uint8_t *text, size_t size, unsigned page, flipper_nfc_content_t *content, unsigned *pages)
{
    if (!content || !pages) {
        return false;
    }
    Native n;
    if (!native_open(text, size, &n)) {
        return false;
    }
    bool ok = native_content(&n, page, content, pages);
    native_close(&n);
    return ok;
}
bool flipper_nfc_file_tmoney_balance(const uint8_t *text, size_t size, uint32_t *balance)
{
    Native n;
    if (!balance || !native_open(text, size, &n)) {
        return false;
    }
    uint32_t count = 0;
    bool ok = n.model == &nfc_device_iso14443_4a && flipper_format_rewind(n.ff) &&
              flipper_format_get_value_count(n.ff, "Aether T-money balance", &count) && count == 1 &&
              flipper_format_rewind(n.ff) &&
              flipper_format_read_uint32(n.ff, "Aether T-money balance", balance, 1);
    native_close(&n);
    return ok;
}
bool flipper_nfc_file_iso_directory(
    const uint8_t *text, size_t size, flipper_nfc_iso_app_cb callback, void *context)
{
    Native n;
    if (!callback || !native_open(text, size, &n)) {
        return false;
    }
    uint16_t count;
    bool found =
        n.iso_file && !n.iso_aid_length && iso_directory(n.ndef, n.ndef_length, &count, callback, context);
    native_close(&n);
    return found;
}

static bool lds_version(char *out, const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (data[i] < '0' || data[i] > '9') {
            return false;
        }
    }
    memcpy(out, data, length);
    return true;
}

static bool lds_fields(const uint8_t *p, size_t size, flipper_nfc_lds_t *info)
{
    static const uint8_t tags[] = {
        0x61, 0x75, 0x63, 0x76, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f, 0x70};
    unsigned tag;
    const uint8_t *data;
    size_t length;
    if (!flipper_nfc_iso_tlv(&p, &size, &tag, &data, &length) || tag != 0x60 || size) {
        return false;
    }
    p = data;
    size = length;
    flipper_nfc_lds_t result = {0};
    while (size) {
        if (!flipper_nfc_iso_tlv(&p, &size, &tag, &data, &length)) {
            return false;
        }
        if (tag == 0x5f01) {
            if (result.lds[0] || length != 4 || !lds_version(result.lds, data, length)) {
                return false;
            }
        } else if (tag == 0x5f36) {
            if (result.unicode[0] || length != 6 || !lds_version(result.unicode, data, length)) {
                return false;
            }
        } else if (tag == 0x5c) {
            if (result.data_groups || !length || length > sizeof tags) {
                return false;
            }
            for (size_t i = 0; i < length; i++) {
                const uint8_t *group = memchr(tags, data[i], sizeof tags);
                if (!group || (result.data_groups & (1u << (group - tags)))) {
                    return false;
                }
                result.data_groups |= 1u << (group - tags);
            }
        }
    }
    if (!result.lds[0] || !result.unicode[0] || !result.data_groups) {
        return false;
    }
    *info = result;
    return true;
}

bool flipper_nfc_file_lds(const uint8_t *text, size_t size, flipper_nfc_lds_t *info)
{
    static const uint8_t aid[] = {0xa0, 0, 0, 2, 0x47, 0x10, 1};
    Native n;
    if (!info || !native_open(text, size, &n)) {
        return false;
    }
    bool ok = n.iso_file && n.ndef_id == 0x011e && n.iso_aid_length == sizeof aid &&
              !memcmp(n.iso_aid, aid, sizeof aid) && lds_fields(n.ndef, n.ndef_length, info);
    native_close(&n);
    return ok;
}

bool flipper_nfc_file_has_application(const uint8_t *text, size_t size, const uint8_t aid[3])
{
    Native n;
    if (!aid || !native_open(text, size, &n)) {
        return false;
    }
    MfDesfireApplicationId id;
    memcpy(id.data, aid, 3);
    bool found = n.model == &nfc_device_mf_desfire && mf_desfire_get_application(n.data, &id) != NULL;
    native_close(&n);
    return found;
}
uint8_t *flipper_nfc_file_ndef(const uint8_t *text, size_t size, size_t *length)
{
    Native n;
    if (!length || !native_open(text, size, &n)) {
        return NULL;
    }
    uint8_t *payload = NULL;
    if (n.has_ndef && !n.iso_file) {
        *length = n.ndef_length;
        payload = n.ndef_length ? n.ndef : malloc(1);
        n.ndef = NULL;
    }
    native_close(&n);
    return payload;
}
bool flipper_nfc_file_content_each(
    const uint8_t *text, size_t size, flipper_nfc_content_cb callback, void *context)
{
    if (!callback) {
        return false;
    }
    Native n;
    if (!native_open(text, size, &n)) {
        return false;
    }
    flipper_nfc_content_t content;
    unsigned pages = 0;
    bool ok = true;
    (void)native_content(&n, 0, &content, &pages);
    for (unsigned page = 0; page < pages; page++) {
        unsigned total;
        if (!native_content(&n, page, &content, &total) || !callback(&content, context)) {
            ok = false;
            break;
        }
    }
    native_close(&n);
    return ok;
}
