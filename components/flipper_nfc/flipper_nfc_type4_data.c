#include "flipper_nfc_type4.h"
#include "flipper_nfc_calypso.h"
#include "flipper_nfc_file_i.h"
#include "flipper_desfire.h"
#include "flipper_nfc_bac.h"
#include <furi.h>
#include <nfc/protocols/mf_desfire/mf_desfire_i.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_device_defs.h>
#include <nfc/protocols/iso14443_4b/iso14443_4b_i.h>
#include <nfc/protocols/iso14443_4b/iso14443_4b_device_defs.h>
#include <nfc/protocols/iso14443_3b/iso14443_3b_i.h>
#include <stdio.h>
#include <stdlib.h>
#include <mbedtls/platform_util.h>

#define CONTENT_FILE_MAX  4096u
#define CONTENT_TOTAL_MAX 12288u
#define NDEF_MAX          8192u
static bool stopped(const flipper_type4_io_t *io)
{
    return io->stop && *io->stop;
}
static uint32_t le(const uint8_t *p, unsigned n)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++) {
        v |= (uint32_t)p[i] << (8 * i);
    }
    return v;
}
static uint32_t be(const uint8_t *p, unsigned n)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}
static bool exchange(
    const flipper_type4_io_t *io, const uint8_t *tx, size_t size, uint8_t *rx, size_t cap, size_t *got)
{
    *got = 0;
    return !stopped(io) && io->exchange(io->context, tx, size, rx, cap, got) && *got <= cap;
}
/* Native DESFire responses put status first; AF is continuation, never an
 * invitation to append beyond the caller's buffer or loop without a bound. */
static bool desfire_version(const flipper_type4_io_t *io, uint8_t version[28])
{
    uint8_t cmd = 0x60;
    uint8_t rx[513];
    uint8_t more = 0xaf;
    size_t n = 0;
    size_t total = 0;
    for (unsigned frame = 0; frame < 28; frame++) {
        if (!exchange(io, &cmd, 1, rx, sizeof rx, &n) || n < 2 || (rx[0] != 0 && rx[0] != 0xaf) ||
            n - 1 > 28 - total) {
            return false;
        }
        memcpy(version + total, rx + 1, n - 1);
        total += n - 1;
        if (!rx[0]) {
            return total == 28 && version[0] == 4 && version[1] == 1;
        }
        cmd = more;
    }
    return false;
}

bool flipper_type4_is_desfire(const flipper_type4_io_t *io)
{
    uint8_t version[28];
    return io && io->exchange && desfire_version(io, version);
}
static bool protected_status(int status)
{
    return status == 0x9d || status == 0xae;
}
static bool key_settings(const uint8_t *b, size_t n, MfDesfireKeySettings *s)
{
    if (n != 2 || (b[1] & 15) > 14) {
        return false;
    }
    s->is_master_key_changeable = b[0] & 1;
    s->is_free_directory_list = b[0] & 2;
    s->is_free_create_delete = b[0] & 4;
    s->is_config_changeable = b[0] & 8;
    s->change_key_id = b[0] >> 4;
    s->max_keys = b[1] & 15;
    s->flags = b[1] >> 4;
    return true;
}
typedef struct {
    const flipper_type4_io_t *io;
    flipper_desfire_t crypto;
    uint8_t application[3];
    bool failed[NFC_DESFIRE_KEYS_MAX];
    uint8_t *empty;
    size_t empty_count;
} Desfire;
static int df_native(Desfire *s, const uint8_t *tx, size_t size, uint8_t *out, size_t cap, size_t *got)
{
    return flipper_desfire_read_command(&s->crypto, tx, size, 0, out, cap, got);
}
static int df_command(Desfire *s, uint8_t cmd, uint8_t *out, size_t cap, size_t *got)
{
    return df_native(s, &cmd, 1, out, cap, got);
}
static bool df_auth(Desfire *s, unsigned number)
{
    if (s->crypto.authenticated && s->crypto.key_number == number) {
        return true;
    }
    const nfc_content_request_t *r = s->io->request;
    if (!r) {
        return false;
    }
    for (unsigned i = 0; i < r->key_count && i < NFC_DESFIRE_KEYS_MAX; i++) {
        const nfc_desfire_key_t *key = &r->keys[i];
        if (key->number != number || memcmp(key->application, s->application, 3) != 0 || s->failed[i]) {
            continue;
        }
        if (flipper_desfire_authenticate(&s->crypto, key)) {
            return true;
        }
        s->failed[i] = true;
        return false; /* No automatic key guessing. */
    }
    return false;
}
static bool key_versions(Desfire *io, const MfDesfireKeySettings *s, SimpleArray *array)
{
    if (s->max_keys) {
        simple_array_init(array, s->max_keys);
    }
    for (unsigned i = 0; i < s->max_keys; i++) {
        uint8_t tx[] = {0x64, i};
        uint8_t rx[1];
        size_t n = 0;
        if (df_native(io, tx, sizeof tx, rx, sizeof rx, &n) || n != 1) {
            return false;
        }
        *(MfDesfireKeyVersion *)simple_array_get(array, i) = rx[0];
    }
    return true;
}
static bool settings(const uint8_t *b, size_t n, MfDesfireFileSettings *s)
{
    if (n < 4 || b[0] > 5) {
        return false;
    }
    memset(s, 0, sizeof *s);
    s->type = b[0];
    s->comm = b[1] & 3;
    s->access_rights[0] = le(b + 2, 2);
    s->access_rights_len = 1;
    size_t used = 4;
    if (s->type <= MfDesfireFileTypeBackup) {
        if (n < 7) {
            return false;
        }
        s->data.size = le(b + 4, 3);
        used = 7;
    } else if (s->type == MfDesfireFileTypeValue) {
        if (n < 17) {
            return false;
        }
        s->value.lo_limit = le(b + 4, 4);
        s->value.hi_limit = le(b + 8, 4);
        s->value.limited_credit_value = le(b + 12, 4);
        s->value.limited_credit_enabled = b[16] != 0;
        used = 17;
    } else if (s->type == MfDesfireFileTypeLinearRecord || s->type == MfDesfireFileTypeCyclicRecord) {
        if (n < 13) {
            return false;
        }
        s->record.size = le(b + 4, 3);
        s->record.max = le(b + 7, 3);
        s->record.cur = le(b + 10, 3);
        used = 13;
        if (s->record.cur > s->record.max) {
            return false;
        }
    } else {
        if (n < 6) {
            return false;
        }
        s->transaction_mac.key_option = b[4];
        s->transaction_mac.key_version = b[5];
        used = 6;
        if (b[1] & 0x20) {
            unsigned bytes = (b[4] & 2) ? 4 : 2;
            if (n < used + bytes) {
                return false;
            }
            s->transaction_mac.counter_limit = be(b + used, bytes);
            used += bytes;
        }
    }
    if (b[1] & 0x80) {
        if (n <= used) {
            return false;
        }
        unsigned extra = b[used++];
        if (extra > 13 || n != used + 2 * extra) {
            return false;
        }
        for (unsigned i = 0; i < extra; i++) {
            s->access_rights[s->access_rights_len++] = le(b + used + 2 * i, 2);
        }
        used += 2 * extra;
    }
    return n == used;
}
static bool public_read(const MfDesfireFileSettings *s)
{
    if (s->comm != MfDesfireFileCommunicationSettingsPlaintext) {
        return false;
    }
    for (unsigned i = 0; i < s->access_rights_len; i++) {
        if ((s->access_rights[i] >> 12) == 14 || ((s->access_rights[i] >> 4) & 15) == 14) {
            return true;
        }
    }
    return false;
}
/* The first access condition a supplied key opens, and its comm mode. */
static bool file_access(Desfire *io, const MfDesfireFileSettings *s, uint8_t *mode)
{
    *mode = 0;
    for (unsigned i = 0; i < s->access_rights_len; i++) {
        unsigned rw = s->access_rights[i] >> 12;
        unsigned read = (s->access_rights[i] >> 4) & 15;
        if ((read < 14 && df_auth(io, read)) || (rw < 14 && df_auth(io, rw))) {
            *mode = s->comm;
            return true;
        }
    }
    return public_read(s);
}
static bool file_bytes(const MfDesfireFileSettings *s, size_t total, uint32_t *size)
{
    if (s->type <= 1) {
        *size = s->data.size;
    } else if (s->type == 2) {
        *size = 4;
    } else {
        *size = s->record.size;
    }
    if (s->type == 3 || s->type == 4) {
        if (s->record.cur && *size > CONTENT_FILE_MAX / s->record.cur) {
            return false;
        }
        *size *= s->record.cur;
    }
    return *size <= CONTENT_FILE_MAX && *size <= CONTENT_TOTAL_MAX - total;
}
/* One read command: data files in 512-byte windows, a value, or all records. */
static int file_chunk(Desfire *io, uint8_t id, const MfDesfireFileSettings *s, uint8_t mode, uint8_t *out,
    size_t offset, size_t size, size_t *n)
{
    uint8_t op = 0xbb;
    uint32_t wire_offset = 0;
    uint32_t wire_size = s->record.cur;
    size_t take = size - offset;
    if (s->type <= 1) {
        op = 0xbd;
        if (take > 512) {
            take = 512;
        }
        wire_offset = (uint32_t)offset;
        wire_size = (uint32_t)take;
    } else if (s->type == 2) {
        op = 0x6c;
        wire_size = 0;
    }
    uint8_t tx[8] = {op, id};
    for (unsigned i = 0; i < 3; i++) {
        tx[2 + i] = wire_offset >> (8 * i);
        tx[5 + i] = wire_size >> (8 * i);
    }
    int result = flipper_desfire_read_command(
        &io->crypto, tx, s->type == 2 ? 2 : 8, mode, out + offset, size - offset, n);
    return result || *n != take ? -1 : 0;
}
static bool read_file(
    Desfire *io, uint8_t id, const MfDesfireFileSettings *s, MfDesfireFileData *file, size_t *total)
{
    if (s->type == MfDesfireFileTypeTransactionMac) {
        return false;
    }
    uint8_t mode;
    bool access = file_access(io, s, &mode);
    uint32_t size;
    if (!access || (mode != 0 && mode != 1 && mode != 3) || !file_bytes(s, *total, &size)) {
        return false;
    }
    if (!size) {
        if (!public_read(s) && io->empty && io->empty_count < 1024) {
            uint8_t *entry = io->empty + 4 * io->empty_count++;
            memcpy(entry, io->application, 3);
            entry[3] = id;
        }
        return true;
    }
    simple_array_init(file->data, size);
    uint8_t *bytes = simple_array_get_data(file->data);
    for (size_t offset = 0; offset < size;) {
        size_t n = 0;
        if (file_chunk(io, id, s, mode, bytes, offset, size, &n)) {
            simple_array_reset(file->data);
            return false;
        }
        offset += n;
    }
    *total += size;
    return true;
}
/* Explicit application credentials remain useful with a closed PICC
 * directory: select those AIDs directly, without guessing any others. */
static size_t supplied_aids(const Desfire *io, uint8_t *rx)
{
    const nfc_content_request_t *r = io->io->request;
    size_t n = 0;
    for (unsigned i = 0; r && i < r->key_count && i < NFC_DESFIRE_KEYS_MAX; i++) {
        const uint8_t *aid = r->keys[i].application;
        if (!(aid[0] | aid[1] | aid[2])) {
            continue;
        }
        bool duplicate = false;
        for (size_t at = 0; at < n; at += 3) {
            duplicate = duplicate || !memcmp(rx + at, aid, 3);
        }
        if (!duplicate) {
            memcpy(rx + n, aid, 3);
            n += 3;
        }
    }
    return n;
}
/* PICC level: free memory, master key settings and the application list. */
static bool read_picc(Desfire *io, MfDesfireData *data, bool *partial, uint8_t rx[512], size_t *n)
{
    /* A supplied PICC key may unlock directory enumeration. */
    (void)df_auth(io, 0);
    int status = df_command(io, 0x6e, rx, 512, n);
    if (!status && *n == 3) {
        data->free_memory.is_present = true;
        data->free_memory.bytes_free = le(rx, 3);
    }
    status = df_command(io, 0x45, rx, 512, n);
    if (protected_status(status)) {
        data->master_key_settings.is_free_directory_list = false;
        *partial = true;
    } else if (status || !key_settings(rx, *n, &data->master_key_settings) ||
               !key_versions(io, &data->master_key_settings, data->master_key_versions)) {
        return false;
    }
    status = df_command(io, 0x6a, rx, 512, n);
    if (protected_status(status)) {
        data->master_key_settings.is_free_directory_list = false;
        *partial = true;
        *n = supplied_aids(io, rx);
        return true;
    }
    return !status && !(*n % 3) && *n / 3 <= 32;
}
static bool read_app_files(
    Desfire *io, MfDesfireApplication *app, uint8_t rx[512], unsigned files, bool *partial, size_t *total)
{
    size_t n = 0;
    simple_array_init(app->file_ids, files);
    memcpy(simple_array_get_data(app->file_ids), rx, files);
    simple_array_init(app->file_settings, files);
    simple_array_init(app->file_data, files);
    for (unsigned f = 0; f < files; f++) {
        uint8_t id = *(const MfDesfireFileId *)simple_array_cget(app->file_ids, f);
        uint8_t tx[] = {0xf5, id};
        MfDesfireFileSettings *s = simple_array_get(app->file_settings, f);
        int status = df_native(io, tx, sizeof tx, rx, 512, &n);
        if (status || !settings(rx, n, s)) {
            return false;
        }
        if (!read_file(io, id, s, simple_array_get(app->file_data, f), total)) {
            *partial = true;
        }
        if (stopped(io->io)) {
            return false;
        }
    }
    return true;
}
static bool read_application(
    Desfire *io, MfDesfireData *data, unsigned a, uint8_t rx[512], bool *partial, size_t *total)
{
    size_t n = 0;
    uint8_t select[4] = {0x5a};
    memcpy(select + 1, simple_array_cget(data->application_ids, a), 3);
    if (df_native(io, select, sizeof select, rx, 512, &n)) {
        return false;
    }
    flipper_desfire_clear(&io->crypto);
    memcpy(io->application, select + 1, 3);
    (void)df_auth(io, 0);
    MfDesfireApplication *app = simple_array_get(data->applications, a);
    int status = df_command(io, 0x45, rx, 512, &n);
    if (protected_status(status)) {
        *partial = true;
        return true;
    }
    if (status || !key_settings(rx, n, &app->key_settings) ||
        !key_versions(io, &app->key_settings, app->key_versions)) {
        return false;
    }
    status = df_command(io, 0x6f, rx, 512, &n);
    if (protected_status(status)) {
        app->key_settings.is_free_directory_list = false;
        *partial = true;
        return true;
    }
    if (status || n > 32) {
        return false;
    }
    return !n || read_app_files(io, app, rx, (unsigned)n, partial, total);
}
static bool read_desfire_session(Desfire *io, MfDesfireData *data, bool *partial)
{
    uint8_t rx[512];
    size_t n = 0;
    size_t total = 0;
    if (!read_picc(io, data, partial, rx, &n)) {
        return false;
    }
    size_t apps = n / 3;
    if (apps) {
        simple_array_init(data->application_ids, apps);
        memcpy(simple_array_get_data(data->application_ids), rx, n);
        simple_array_init(data->applications, apps);
    }
    for (unsigned a = 0; a < apps; a++) {
        if (io->io->progress) {
            *io->io->progress = 10 + 80 * a / apps;
        }
        if (!read_application(io, data, a, rx, partial, &total)) {
            return false;
        }
    }
    return true;
}
static bool read_desfire(
    const flipper_type4_io_t *io, MfDesfireData *data, bool *partial, uint8_t **empty, size_t *empty_count)
{
    Desfire session = {.io = io,
        .crypto = {.exchange = io->exchange,
            .context = io->context,
            .stop = io->stop,
            .random = io->random,
            .random_context = io->random_context}};
    if (io->request && io->request->key_count) {
        session.empty = malloc(4096);
        if (!session.empty) {
            return false;
        }
    }
    bool ok = read_desfire_session(&session, data, partial);
    flipper_desfire_clear(&session.crypto);
    *empty = session.empty;
    *empty_count = session.empty_count;
    return ok;
}

static bool write_access(const MfDesfireFileSettings *file, unsigned key, bool writing, uint8_t *mode)
{
    bool free_access = false;
    for (unsigned i = 0; i < file->access_rights_len; i++) {
        unsigned rw = file->access_rights[i] >> 12;
        unsigned dedicated = (file->access_rights[i] >> (writing ? 0 : 4)) & 15;
        if (rw == key || dedicated == key) {
            *mode = file->comm;
            return true;
        }
        if (rw == 14 || dedicated == 14) {
            free_access = true;
        }
    }
    *mode = 0;
    return free_access;
}

bool flipper_type4_write_desfire(const flipper_type4_io_t *io)
{
    if (!io || !io->request) {
        return false;
    }
    const nfc_content_request_t *r = io->request;
    const nfc_desfire_key_t *key = &r->keys[0];
    const size_t length = r->write_length;
    const uint32_t offset = r->write_offset;
    if (r->key_count != 1 || key->cipher != NFC_DESFIRE_AES_EV2 || key->number > 13 ||
        !(key->application[0] | key->application[1] | key->application[2]) || r->write_file > 31 || !length ||
        length > NFC_DESFIRE_WRITE_MAX || offset > 0xffffff || !flipper_type4_is_desfire(io)) {
        return false;
    }

    flipper_desfire_t session = {.exchange = io->exchange,
        .context = io->context,
        .stop = io->stop,
        .random = io->random,
        .random_context = io->random_context};
    uint8_t select[4] = {0x5a};
    uint8_t buffer[NFC_DESFIRE_WRITE_MAX];
    size_t got = 0;
    bool ok = false;
    memcpy(select + 1, key->application, 3);
    const uint8_t query[] = {0xf5, r->write_file};
    MfDesfireFileSettings file;
    uint8_t read_mode;
    uint8_t write_mode;
    const uint8_t read[] = {0xbd, r->write_file, (uint8_t)offset, (uint8_t)(offset >> 8),
        (uint8_t)(offset >> 16), (uint8_t)length, 0, 0};
    if (flipper_desfire_read_command(&session, select, sizeof select, 0, buffer, sizeof buffer, &got) ||
        got || !flipper_desfire_authenticate(&session, key) ||
        flipper_desfire_read_command(&session, query, sizeof query, 0, buffer, sizeof buffer, &got) ||
        !settings(buffer, got, &file) ||
        (file.type != MfDesfireFileTypeStandard && file.type != MfDesfireFileTypeBackup) ||
        offset > file.data.size || length > file.data.size - offset ||
        !write_access(&file, key->number, false, &read_mode) ||
        !write_access(&file, key->number, true, &write_mode)) {
        goto done;
    }

    if (io->progress) {
        *io->progress = 40;
    }
    /* A pre-read checks that the intended key can verify this exact range.
     * Retries skip a write if the bytes were already committed to the card. */
    if (flipper_desfire_read_command(&session, read, sizeof read, read_mode, buffer, length, &got) ||
        got != length) {
        goto done;
    }
    if (memcmp(buffer, r->write_data, length) != 0) {
        bool backup = file.type == MfDesfireFileTypeBackup;
        int result =
            flipper_desfire_ev2_write(&session, r->write_file, offset, write_mode, r->write_data, length);
        if (!result && backup && !stopped(io)) {
            if (io->progress) {
                *io->progress = 65;
            }
            result = flipper_desfire_ev2_transaction(&session, true);
        }
        if (result || stopped(io)) {
            /* Never replay COMMIT after a lost response. Abort any still-pending
             * changes on the selected card when the link can be recovered.
             * When cancelled or removed, field teardown drops the transaction. */
            if (backup && !stopped(io) &&
                (session.authenticated || flipper_desfire_authenticate(&session, key))) {
                (void)flipper_desfire_ev2_transaction(&session, false);
            }
            goto done;
        }
        if (io->progress) {
            *io->progress = 75;
        }
        if (flipper_desfire_read_command(&session, read, sizeof read, read_mode, buffer, length, &got) ||
            got != length || memcmp(buffer, r->write_data, length) != 0) {
            goto done;
        }
    }
    if (io->progress) {
        *io->progress = 100;
    }
    ok = true;
done:
    flipper_desfire_clear(&session);
    mbedtls_platform_zeroize(buffer, sizeof buffer);
    return ok;
}
/* ISO 7816 response chaining and one corrected-Le retry. */
static uint16_t apdu_status(
    const flipper_type4_io_t *io, const uint8_t *cmd, size_t size, uint8_t *out, size_t cap, size_t *got)
{
    if (size < 4 || size > 261) {
        return 0;
    }
    *got = 0;
    uint8_t tx[261];
    uint8_t rx[514];
    memcpy(tx, cmd, size);
    size_t tx_size = size;
    size_t total = 0;
    bool corrected = false;
    for (unsigned round = 0; round < 32; round++) {
        size_t n = 0;
        if (!exchange(io, tx, tx_size, rx, sizeof rx, &n) || n < 2) {
            return 0;
        }
        uint8_t sw1 = rx[n - 2];
        uint8_t sw2 = rx[n - 1];
        bool has_le = tx_size == 5 || (tx_size >= 6 && tx[4] + 6u == tx_size);
        if (sw1 == 0x6c && !corrected && has_le) {
            tx[tx_size - 1] = sw2;
            corrected = true;
            continue;
        }
        if (n - 2 > cap - total) {
            return 0;
        }
        if (n > 2) {
            memcpy(out + total, rx, n - 2);
        }
        total += n - 2;
        if (sw1 != 0x61) {
            *got = total;
            return (uint16_t)sw1 << 8 | sw2;
        }
        const uint8_t get[] = {0, 0xc0, 0, 0, sw2};
        memcpy(tx, get, sizeof get);
        tx_size = sizeof get;
        corrected = false;
    }
    return 0;
}
static bool apdu(
    const flipper_type4_io_t *io, const uint8_t *cmd, size_t size, uint8_t *out, size_t cap, size_t *got)
{
    return apdu_status(io, cmd, size, out, cap, got) == 0x9000;
}
static bool binary(const flipper_type4_io_t *io, unsigned offset, uint8_t *out, size_t size, unsigned chunk)
{
    while (size) {
        unsigned take = size < chunk ? size : chunk;
        if (!take || take > 255 || offset > 0x7fff) {
            return false;
        }
        const uint8_t cmd[] = {0, 0xb0, offset >> 8, offset, take};
        size_t n = 0;
        if (!apdu(io, cmd, sizeof cmd, out, take, &n) || n != take) {
            return false;
        }
        out += take;
        size -= take;
        offset += take;
    }
    return true;
}
static bool read_ndef(const flipper_type4_io_t *io, uint8_t **bytes, size_t *size, uint8_t id[2])
{
    const uint8_t select_app[] = {0, 0xa4, 4, 0, 7, 0xd2, 0x76, 0, 0, 0x85, 1, 1, 0};
    const uint8_t select_cc[] = {0, 0xa4, 0, 0x0c, 2, 0xe1, 3};
    uint8_t rx[512];
    size_t n = 0;
    if (!apdu(io, select_app, sizeof select_app, rx, sizeof rx, &n) ||
        !apdu(io, select_cc, sizeof select_cc, rx, sizeof rx, &n)) {
        return false;
    }
    if (!binary(io, 0, rx, 7, 7)) {
        return false;
    }
    unsigned cc = be(rx, 2);
    unsigned chunk = be(rx + 3, 2);
    if (cc < 7 || cc > sizeof rx || (rx[2] >> 4) < 2 || (rx[2] >> 4) > 3 || !chunk) {
        return false;
    }
    if (chunk > 255) {
        chunk = 255;
    }
    if (cc > 7 && !binary(io, 7, rx + 7, cc - 7, chunk)) {
        return false;
    }
    unsigned max_size = 0;
    unsigned nlen = 2;
    bool found = false;
    for (unsigned p = 7; p < cc;) {
        unsigned type = rx[p++];
        if (type == 0) {
            continue;
        }
        if (type == 0xfe) {
            break;
        }
        if (p >= cc) {
            return false;
        }
        unsigned len = rx[p++];
        if (len > cc - p) {
            return false;
        }
        if ((type == 4 && len == 6) || (type == 6 && len == 8)) {
            nlen = type == 4 ? 2 : 4;
            if (rx[p + 2 + nlen] == 0) {
                memcpy(id, rx + p, 2);
                max_size = be(rx + p + 2, nlen);
                found = true;
                break;
            }
        }
        p += len;
    }
    if (!found || max_size < nlen) {
        return false;
    }
    const uint8_t select_file[] = {0, 0xa4, 0, 0x0c, 2, id[0], id[1]};
    if (!apdu(io, select_file, sizeof select_file, rx, sizeof rx, &n) || !binary(io, 0, rx, nlen, chunk)) {
        return false;
    }
    size_t length = be(rx, nlen);
    if (length > NDEF_MAX || length > max_size - nlen) {
        return false;
    }
    uint8_t *data = malloc(length ? length : 1);
    if (!data) {
        return false;
    }
    if (!binary(io, nlen, data, length, chunk)) {
        free(data);
        return false;
    }
    *bytes = data;
    *size = length;
    return true;
}
typedef struct {
    uint32_t size;
    bool known;
    uint8_t structure;
} IsoFile;
/* ISO 7816 FCI/FCP/FMD, also exercised against OpenSC's tag mapping. */
static bool file_info(const uint8_t *p, size_t n, IsoFile *file, unsigned depth)
{
    if (depth > 8) {
        return false;
    }
    while (n) {
        unsigned tag;
        const uint8_t *value;
        size_t length;
        if (!flipper_nfc_iso_tlv(&p, &n, &tag, &value, &length)) {
            return false;
        }
        if (tag == 0x80 || (tag == 0x81 && !file->known)) {
            if (!length || length > 4) {
                return false;
            }
            file->size = be(value, length);
            file->known = true;
        } else if (tag == 0x82) {
            if (!length) {
                return false;
            }
            file->structure = (value[0] & 0x38) == 0x38 ? 0xff : value[0] & 7;
        } else if (tag == 0x62 || tag == 0x64 || tag == 0x6f) {
            if (!file_info(value, length, file, depth + 1)) {
                return false;
            }
        }
    }
    return true;
}
/* VERIFY is a single explicit attempt with the card's encoded PIN.
 * Unlike read commands, it must never be retried on an APDU status. */
static bool verify_pin(const flipper_type4_io_t *io, const nfc_content_request_t *request)
{
    unsigned length = request->iso_pin_length;
    if (!length) {
        return true;
    }
    if (length > NFC_ISO_PIN_MAX) {
        return false;
    }
    uint8_t cmd[5 + NFC_ISO_PIN_MAX] = {0, 0x20, 0, request->iso_pin_ref, length};
    uint8_t reply[2];
    memcpy(cmd + 5, request->iso_pin, length);
    size_t received = 0;
    bool ok = exchange(io, cmd, 5 + length, reply, sizeof reply, &received) && received == 2 &&
              reply[0] == 0x90 && reply[1] == 0;
    mbedtls_platform_zeroize(cmd, sizeof cmd);
    return ok;
}

/* Select the requested EF (or the directory) and parse its FCI. */
static bool iso_select(const flipper_type4_io_t *io, uint8_t id[2], IsoFile *file, uint8_t rx[512], size_t *n)
{
    const nfc_content_request_t *r = io->request;
    uint16_t fid = r->iso_directory ? NFC_ISO_DIRECTORY_FID : r->iso_file;
    if (!r->iso_directory) {
        if (r->iso_aid_length < 5 || r->iso_aid_length > 16) {
            return false;
        }
        uint8_t select[22] = {0, 0xa4, 4, 0, r->iso_aid_length};
        memcpy(select + 5, r->iso_aid, r->iso_aid_length);
        if (!apdu(io, select, 6 + r->iso_aid_length, rx, 512, n)) {
            return false;
        }
    }
    id[0] = fid >> 8;
    id[1] = fid;
    const uint8_t ef[] = {0, 0xa4, r->iso_directory ? 2 : 0, r->iso_directory ? 4 : 0, 2, id[0], id[1], 0};
    uint16_t selected = apdu_status(io, ef, sizeof ef, rx, 512, n);
    if (r->iso_directory && selected == 0x6a82) {
        const uint8_t mf[] = {0, 0xa4, 0, 0x0c, 2, 0x3f, 0x00};
        if (apdu(io, mf, sizeof mf, rx, 512, n)) {
            selected = apdu_status(io, ef, sizeof ef, rx, 512, n);
        }
    }
    if (selected != 0x9000) {
        return false;
    }
    *file = (IsoFile){.structure = r->iso_directory ? 2 : 1};
    return file_info(rx, *n, file, 0) && file->structure != 0xff && file->structure != 7 &&
           (r->iso_directory || verify_pin(io, r));
}
/* READ BINARY or READ RECORD until the file ends, fills `limit`, or the card
 * says so. Returns false on a failure, *ended when the end was observed. */
static bool iso_contents(const flipper_type4_io_t *io, const IsoFile *file, uint8_t *data, size_t limit,
    size_t *at, bool *ended, uint8_t rx[512])
{
    const nfc_content_request_t *r = io->request;
    bool records = file->structure >= 2;
    size_t n = 0;
    *ended = file->known && !file->size;
    for (unsigned record = 1; !*ended && *at < limit && record <= 255; record++) {
        size_t take = limit - *at;
        if (take > 255) {
            take = 255;
        }
        uint8_t cmd[] = {0, records ? 0xb2 : 0xb0, records ? record : *at >> 8, records ? 4 : *at, take};
        if (records) {
            cmd[4] = 0;
        }
        uint16_t status = apdu_status(io, cmd, sizeof cmd, rx, 512, &n);
        if (status == 0x6282 || (records && status == 0x6a83 && (*at || r->iso_directory)) ||
            (!records && status == 0x6b00 && *at)) {
            *ended = true;
        } else if (status != 0x9000 || !n) {
            return false;
        }
        if (n > limit - *at) {
            return false;
        }
        memcpy(data + *at, rx, n);
        *at += n;
        if (file->known && *at > file->size) {
            return false;
        }
        if (file->known && *at == file->size) {
            *ended = true;
        }
    }
    return true;
}
static bool read_iso_file(
    const flipper_type4_io_t *io, uint8_t **bytes, size_t *size, uint8_t id[2], bool *partial)
{
    if (!io->request) {
        return false;
    }
    uint8_t rx[512];
    size_t n = 0;
    IsoFile file;
    if (!iso_select(io, id, &file, rx, &n)) {
        return false;
    }
    size_t limit = file.known && file.size < NDEF_MAX ? file.size : NDEF_MAX;
    uint8_t *data = malloc(limit ? limit : 1);
    if (!data) {
        return false;
    }
    size_t at = 0;
    bool ended;
    if (!iso_contents(io, &file, data, limit, &at, &ended, rx)) {
        free(data);
        return false;
    }
    if (!ended || (file.known && at < file.size)) {
        *partial = true;
    }
    *bytes = data;
    *size = at;
    return true;
}
static bool pack_iso_capture(const flipper_type4_io_t *io, const NfcDeviceBase *model, const void *identity,
    board_nfc_tag_t *tag, uint8_t *document, size_t cap, size_t *size, const uint8_t *bytes, size_t length,
    const uint8_t id[2], const uint8_t *aid, unsigned aid_length, bool partial, const uint8_t *records,
    size_t records_size)
{
    uint8_t *text = NULL;
    size_t text_size = 0;
    bool iso = aid != NULL;
    bool ok = flipper_nfc_file_pack(model, identity, &text, &text_size);
    if (ok) {
        size_t extra = (length + records_size) * 3 + 256;
        uint8_t *grown = realloc(text, text_size + extra);
        if (!grown) {
            ok = false;
        } else {
            text = grown;
            size_t at = text_size;
            at += (size_t)snprintf((char *)text + at, extra, "%s file ID: %02X %02X\n%s length: %u\n",
                iso ? "ISO" : "NDEF", id[0], id[1], iso ? "ISO" : "NDEF", (unsigned)length);
            if (aid_length) {
                at += (size_t)snprintf((char *)text + at, extra - (at - text_size), "ISO application AID:");
                for (unsigned i = 0; i < aid_length; i++) {
                    at += (size_t)snprintf((char *)text + at, 4, " %02X", aid[i]);
                }
                text[at++] = '\n';
            }
            if (length) {
                at += (size_t)snprintf(
                    (char *)text + at, extra - (at - text_size), "%s data:", iso ? "ISO" : "NDEF");
                for (size_t i = 0; i < length; i++) {
                    at += (size_t)snprintf((char *)text + at, 4, " %02X", bytes[i]);
                }
                text[at++] = '\n';
            }
            if (records_size) {
                at +=
                    (size_t)snprintf((char *)text + at, extra - (at - text_size), "Aether Calypso records:");
                for (size_t i = 0; i < records_size; i++) {
                    at += (size_t)snprintf((char *)text + at, 4, " %02X", records[i]);
                }
                text[at++] = '\n';
            }
            if (partial) {
                const char marker[] = "Aether incomplete: true\n";
                memcpy(text + at, marker, sizeof marker - 1);
                at += sizeof marker - 1;
            }
            text_size = at;
        }
    }
    if (ok) {
        ok = !stopped(io) && text_size <= cap &&
             flipper_nfc_file_decode(text, text_size, tag, document, cap, size);
    }
    free(text);
    return ok;
}

static bool pack_iso_content(const flipper_type4_io_t *io, const NfcDeviceBase *model, const void *identity,
    board_nfc_tag_t *tag, uint8_t *document, size_t cap, size_t *size, bool *found)
{
    uint8_t *bytes = NULL;
    uint8_t id[2];
    size_t length = 0;
    bool partial = false;
    bool iso = io->request && (io->request->iso_aid_length || io->request->iso_directory);
    bool read = iso ? read_iso_file(io, &bytes, &length, id, &partial) : read_ndef(io, &bytes, &length, id);
    if (found) {
        *found = read;
    }
    bool ok = read &&
              pack_iso_capture(io, model, identity, tag, document, cap, size, bytes, length, id,
                  iso ? io->request->iso_aid : NULL, iso ? io->request->iso_aid_length : 0, partial, NULL, 0);
    free(bytes);
    return ok;
}

static bool pack_passport_content(const flipper_type4_io_t *io, const NfcDeviceBase *model,
    const void *identity, board_nfc_tag_t *tag, uint8_t *document, size_t cap, size_t *size)
{
    uint8_t data[256];
    uint8_t id[] = {1, 0x1e};
    size_t length;
    return flipper_passport_directory(io, data, sizeof data, &length) &&
           pack_iso_capture(io, model, identity, tag, document, cap, size, data, length, id,
               flipper_passport_aid, sizeof flipper_passport_aid, false, NULL, 0);
}

/* These profiles use public fixed-size records. A rejected SELECT or READ
 * RECORD ends that file only. Transport failure ends the optional reads. */
static bool capture_calypso_records(
    const flipper_type4_io_t *io, uint16_t id, unsigned count, uint8_t *records, size_t *used, bool *partial)
{
    uint8_t data[256];
    size_t length;
    const uint8_t select[] = {0, 0xa4, 9, 0, 2, id >> 8, id, 0};
    uint16_t status = apdu_status(io, select, sizeof select, data, sizeof data, &length);
    if (status != 0x9000) {
        if (status != 0x6a82) {
            *partial = true;
        }
        return status != 0;
    }
    for (unsigned i = 1; i <= count; i++) {
        const uint8_t read[] = {0, 0xb2, i, 4, FLIPPER_CALYPSO_RECORD_BYTES};
        status = apdu_status(io, read, sizeof read, data, sizeof data, &length);
        if (status != 0x9000 || length != FLIPPER_CALYPSO_RECORD_BYTES) {
            if (status != 0x6a83) {
                *partial = true;
            }
            return status != 0;
        }
        uint8_t *slot = records + *used;
        slot[0] = id >> 8;
        slot[1] = id;
        slot[2] = i;
        memcpy(slot + 3, data, length);
        *used += FLIPPER_CALYPSO_RECORD_STRIDE;
    }
    return true;
}

/* Public Calypso records, after explicit selection by RID or full Navigo AID. */
static bool capture_calypso(const flipper_type4_io_t *io, const NfcDeviceBase *model, const void *identity,
    board_nfc_tag_t *tag, uint8_t *document, size_t cap, size_t *size)
{
    uint8_t select[] = {0, 0xa4, 4, 0, 5, 0xa0, 0, 0, 4, 4, 1, 0x25, 9, 1, 1};
    uint8_t data[256];
    size_t length = 0;
    uint16_t status = apdu_status(io, select, 10, data, sizeof data, &length);
    if (status != 0x9000) {
        if (status != 0x6a82 && status != 0x6a86) {
            return false;
        }
        select[4] = 10;
        if (!apdu(io, select, sizeof select, data, sizeof data, &length)) {
            return false;
        }
    }
    const uint8_t directory[] = {0, 0xa4, 9, 0, 2, 0x20, 0, 0};
    const uint8_t env[] = {0, 0xa4, 9, 0, 2, 0x20, 1, 0};
    status = apdu_status(io, directory, sizeof directory, data, sizeof data, &length);
    if (status != 0x9000 && status != 0x6a82) {
        return false;
    }
    if (!apdu(io, env, sizeof env, data, sizeof data, &length)) {
        return false;
    }
    const uint8_t record[] = {0, 0xb2, 1, 4, FLIPPER_CALYPSO_RECORD_BYTES};
    const uint8_t id[] = {0x20, 1};
    if (!apdu(io, record, sizeof record, data, sizeof data, &length) ||
        length != FLIPPER_CALYPSO_RECORD_BYTES) {
        return false;
    }
    flipper_calypso_profile_t profile = flipper_calypso_profile(data);
    uint8_t records[FLIPPER_CALYPSO_MAX_RECORDS * FLIPPER_CALYPSO_RECORD_STRIDE];
    size_t used = 0;
    bool partial = false;
    if (profile != FLIPPER_CALYPSO_UNKNOWN) {
        unsigned contracts = profile == FLIPPER_CALYPSO_RAV_KAV ? 1 : 4;
        uint16_t counter =
            profile == FLIPPER_CALYPSO_RAV_KAV ? FLIPPER_CALYPSO_BALANCE : FLIPPER_CALYPSO_COUNTERS;
        if (capture_calypso_records(io, FLIPPER_CALYPSO_CONTRACTS, contracts, records, &used, &partial) &&
            (profile == FLIPPER_CALYPSO_OPUS ||
                capture_calypso_records(io, counter, 1, records, &used, &partial))) {
            capture_calypso_records(io, FLIPPER_CALYPSO_EVENTS, 3, records, &used, &partial);
        }
    }
    return pack_iso_capture(io, model, identity, tag, document, cap, size, data, length, id, select + 5,
        select[4], partial, records, used);
}

/* Metroflip's T-money reader uses SELECT by name followed by GET BALANCE.
 * The response is a value from an APDU, separate from the ISO file view. */
static bool capture_tmoney(
    const flipper_type4_io_t *io, const Iso14443_4aData *iso, uint8_t **text, size_t *size)
{
    const uint8_t select[] = {0, 0xa4, 4, 0, 7, 0xd4, 0x10, 0, 0, 3, 0, 1};
    const uint8_t get_balance[] = {0x90, 0x4c, 0, 0, 4};
    uint8_t reply[256];
    size_t length;
    if (!apdu(io, select, sizeof select, reply, sizeof reply, &length) ||
        !apdu(io, get_balance, sizeof get_balance, reply, sizeof reply, &length) || length != 4) {
        return false;
    }
    if (!flipper_nfc_file_pack(&nfc_device_iso14443_4a, iso, text, size)) {
        return false;
    }
    const unsigned extra = 48;
    uint8_t *grown = realloc(*text, *size + extra);
    if (!grown) {
        free(*text);
        *text = NULL;
        return false;
    }
    *text = grown;
    *size += (size_t)snprintf(
        (char *)grown + *size, extra, "Aether T-money balance: %lu\n", (unsigned long)be(reply, 4));
    return true;
}

/* Append the lines a DESFire capture adds to Flipper's file: checked, and
 * which key-protected files were empty. */
static bool desfire_tail(uint8_t **text, size_t *text_size, const uint8_t *empty, size_t empty_count)
{
    uint8_t *grown = realloc(*text, *text_size + empty_count * 12 + 64);
    if (!grown) {
        return false;
    }
    *text = grown;
    size_t at = *text_size;
    const char checked[] = "Aether content checked: true\n";
    memcpy(grown + at, checked, sizeof checked - 1);
    at += sizeof checked - 1;
    if (empty_count) {
        const char label[] = "Aether empty files:";
        memcpy(grown + at, label, sizeof label - 1);
        at += sizeof label - 1;
        for (size_t i = 0; i < empty_count * 4; i++) {
            at += (size_t)snprintf((char *)grown + at, 4, " %02X", empty[i]);
        }
        grown[at++] = '\n';
    }
    *text_size = at;
    return true;
}
static bool capture_desfire(const flipper_type4_io_t *io, const void *iso_data, const uint8_t version[28],
    uint8_t **text, size_t *text_size, bool *partial)
{
    MfDesfireData *data = mf_desfire_alloc();
    iso14443_4a_copy(data->iso14443_4a_data, iso_data);
    memcpy(&data->version, version, 28);
    uint8_t *empty = NULL;
    size_t empty_count = 0;
    bool ok = read_desfire(io, data, partial, &empty, &empty_count) &&
              flipper_nfc_file_pack(&nfc_device_mf_desfire, data, text, text_size) &&
              desfire_tail(text, text_size, empty, empty_count);
    free(empty);
    mf_desfire_free(data);
    return ok;
}
/* A non-DESFire Type-4A card: T-money, a public ISO file, a T-mobilitat
 * identity, else Calypso. Sets *done when the result is already final. */
static bool capture_iso4a(const flipper_type4_io_t *io, const void *iso_data, board_nfc_tag_t *tag,
    uint8_t *document, size_t cap, size_t *size, uint8_t **text, size_t *text_size, bool *done)
{
    const Iso14443_4aData *iso = iso_data;
    const SimpleArray *history = iso->ats_data.t1_tk;
    unsigned count = simple_array_get_count(history);
    const uint8_t *bytes = count ? simple_array_cget_data(history) : NULL;
    *done = false;
    if (flipper_nfc_tmoney_ats(bytes, count) && capture_tmoney(io, iso, text, text_size)) {
        return true;
    }
    bool found = false;
    bool packed = pack_iso_content(io, &nfc_device_iso14443_4a, iso_data, tag, document, cap, size, &found);
    if (found) {
        *done = true;
        return packed;
    }
    /* Keep a confirmed T-mobilitat identity even without a public NDEF file. */
    if (!stopped(io) && flipper_nfc_tmobilitat_serial(bytes, count) &&
        flipper_nfc_file_pack(&nfc_device_iso14443_4a, iso_data, text, text_size)) {
        return true;
    }
    if (stopped(io)) {
        return false;
    }
    *done = true;
    return capture_calypso(io, &nfc_device_iso14443_4a, iso_data, tag, document, cap, size);
}
static bool mark_incomplete(uint8_t **text, size_t *text_size)
{
    const char marker[] = "Aether incomplete: true\n";
    uint8_t *grown = realloc(*text, *text_size + sizeof marker);
    if (!grown) {
        return false;
    }
    *text = grown;
    memcpy(grown + *text_size, marker, sizeof marker - 1);
    *text_size += sizeof marker - 1;
    return true;
}
bool flipper_type4_read(const flipper_type4_io_t *io, const void *iso_data, board_nfc_tag_t *tag,
    uint8_t *document, size_t cap, size_t *size)
{
    if (!io || !io->exchange || !iso_data || !tag || !document || !size) {
        return false;
    }
    if (io->request && (io->request->iso_bac_mrz[0] || io->request->iso_pace)) {
        return pack_passport_content(io, &nfc_device_iso14443_4a, iso_data, tag, document, cap, size);
    }
    if (io->request && (io->request->iso_aid_length || io->request->iso_directory)) {
        return pack_iso_content(io, &nfc_device_iso14443_4a, iso_data, tag, document, cap, size, NULL);
    }
    uint8_t version[28];
    uint8_t *text = NULL;
    size_t text_size = 0;
    bool ok = false;
    bool partial = false;
    if (desfire_version(io, version)) {
        ok = capture_desfire(io, iso_data, version, &text, &text_size, &partial);
    } else if (!stopped(io)) {
        bool done;
        ok = capture_iso4a(io, iso_data, tag, document, cap, size, &text, &text_size, &done);
        if (done) {
            free(text);
            return ok;
        }
    }
    if (ok && partial) {
        ok = mark_incomplete(&text, &text_size);
    }
    ok = ok && !stopped(io) && text_size <= cap &&
         flipper_nfc_file_decode(text, text_size, tag, document, cap, size);
    free(text);
    if (ok && io->progress) {
        *io->progress = 100;
    }
    return ok;
}
bool flipper_type4_read_b(const flipper_type4_io_t *io, const board_nfc_tag_t *identity, board_nfc_tag_t *tag,
    uint8_t *document, size_t cap, size_t *size)
{
    if (!io || !io->exchange || !identity || identity->kind != BOARD_NFC_B || identity->uid_len != 4) {
        return false;
    }
    Iso14443_4bData *model = iso14443_4b_alloc();
    Iso14443_3bData *base = model->iso14443_3b_data;
    memcpy(base->uid, identity->uid, 4);
    memcpy(base->app_data, identity->protocol_data, 4);
    memcpy(&base->protocol_info, identity->protocol_data + 4, 3);
    bool found = false;
    bool passport = io->request && (io->request->iso_bac_mrz[0] || io->request->iso_pace);
    bool ok = passport
                  ? pack_passport_content(io, &nfc_device_iso14443_4b, model, tag, document, cap, size)
                  : pack_iso_content(io, &nfc_device_iso14443_4b, model, tag, document, cap, size, &found);
    if (!passport && !found && !stopped(io) &&
        !(io->request && (io->request->iso_aid_length || io->request->iso_directory))) {
        ok = capture_calypso(io, &nfc_device_iso14443_4b, model, tag, document, cap, size);
    }
    iso14443_4b_free(model);
    if (ok && io->progress) {
        *io->progress = 100;
    }
    return ok;
}
