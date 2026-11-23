#include "flipper_desfire_target.h"
#include "flipper_nfc_file_i.h"
#include "flipper_nfc_isodep.h"
#include <nfc/protocols/mf_desfire/mf_desfire_i.h>
#include <stdlib.h>
#include <mbedtls/platform_util.h>
#include <string.h>

enum {
    DF_OK = 0,
    DF_MORE = 0xaf,
    DF_LENGTH = 0x7e,
    DF_PERMISSION = 0x9d,
    DF_INTEGRITY = 0x1e,
    DF_AUTH = 0xae,
    DF_COMMAND = 0x1c,
    DF_APP_NOT_FOUND = 0xa0,
    DF_FILE_NOT_FOUND = 0xf0,
    DF_BOUNDARY = 0xbe
};

enum {
    DF_FILE_MAX = 4096,
    DF_FRAME_DATA = 48
};
enum {
    DF_AUTH_D40 = 0x0a,
    DF_AUTH_ISO = 0x1a,
    DF_AUTH_AES = 0xaa,
    DF_AUTH_EV2_FIRST = 0x71,
    DF_AUTH_EV2_NONFIRST = 0x77
};

typedef struct {
    nfc_desfire_key_t keys[NFC_DESFIRE_KEYS_MAX];
    size_t key_count;
    flipper_desfire_t session;
    uint8_t challenge[16], capabilities[6];
    uint8_t response[DF_FILE_MAX + 16 + 8 + 7];
    uint8_t pending;
    bool collecting;
} SecureTarget;

struct FlipperDesfireTarget {
    MfDesfireData *data;
    const MfDesfireApplication *app;
    const uint8_t *remaining;
    size_t remaining_size;
    uint8_t version_step;
    flipper_isodep_target_t link;
    SecureTarget *secure;
    uint8_t aid[3];
};

static uint32_t read_le24(const uint8_t *bytes)
{
    return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16;
}

static void append_le(uint8_t **cursor, uint32_t value, unsigned length)
{
    for (unsigned i = 0; i < length; i++) {
        *(*cursor)++ = (uint8_t)(value >> (i * 8));
    }
}

static bool read_access(const FlipperDesfireTarget *target, const MfDesfireFileSettings *file, uint8_t *mode)
{
    const flipper_desfire_t *session = target->secure ? &target->secure->session : NULL;
    bool free_access = false;
    for (unsigned i = 0; i < file->access_rights_len; i++) {
        unsigned rw = file->access_rights[i] >> 12;
        unsigned rd = (file->access_rights[i] >> 4) & 15;
        if (session && session->authenticated && (rw == session->key_number || rd == session->key_number)) {
            *mode = file->comm;
            return *mode == 0 || *mode == 1 || *mode == 3;
        }
        free_access |= rw == 14 || rd == 14;
    }
    *mode = 0;
    return free_access && !file->comm;
}

static bool directory_access(const FlipperDesfireTarget *target, const MfDesfireKeySettings *settings)
{
    return settings->is_free_directory_list ||
           (target->secure && target->secure->session.authenticated && !target->secure->session.key_number);
}

static void end_auth(FlipperDesfireTarget *target)
{
    SecureTarget *secure = target->secure;
    if (!secure) {
        return;
    }
    flipper_desfire_clear(&secure->session);
    mbedtls_platform_zeroize(secure->challenge, sizeof secure->challenge);
    mbedtls_platform_zeroize(secure->capabilities, sizeof secure->capabilities);
    mbedtls_platform_zeroize(secure->response, sizeof secure->response);
    secure->pending = 0;
    secure->collecting = false;
}

static bool authentication_command(uint8_t command)
{
    return command == DF_AUTH_D40 || command == DF_AUTH_ISO || command == DF_AUTH_AES ||
           command == DF_AUTH_EV2_FIRST || command == DF_AUTH_EV2_NONFIRST;
}

static const nfc_desfire_key_t *auth_key(const FlipperDesfireTarget *target, uint8_t number, uint8_t command)
{
    const SecureTarget *secure = target->secure;
    for (size_t i = 0; i < secure->key_count; i++) {
        const nfc_desfire_key_t *key = &secure->keys[i];
        if (number != key->number || memcmp(key->application, target->aid, 3) != 0) {
            continue;
        }
        switch (command) {
        case DF_AUTH_D40:
            return key->cipher <= NFC_DESFIRE_2K3DES ? key : NULL;
        case DF_AUTH_ISO:
            return key->cipher <= NFC_DESFIRE_3K3DES ? key : NULL;
        case DF_AUTH_AES:
            return key->cipher == NFC_DESFIRE_AES || key->cipher == NFC_DESFIRE_AES_EV2 ? key : NULL;
        default:
            return key->cipher == NFC_DESFIRE_AES_EV2 ? key : NULL;
        }
    }
    return NULL;
}

static uint8_t begin_auth(
    FlipperDesfireTarget *target, const uint8_t *cmd, size_t length, uint8_t *out, size_t *size)
{
    SecureTarget *secure = target->secure;
    if (!secure) {
        return DF_PERMISSION;
    }
    const bool first = cmd[0] == DF_AUTH_EV2_FIRST;
    const bool nonfirst = cmd[0] == DF_AUTH_EV2_NONFIRST;
    if (!nonfirst) {
        end_auth(target);
    }
    if (first ? (length < 3 || cmd[2] > 6 || length != 3u + cmd[2]) : length != 2) {
        end_auth(target);
        return DF_LENGTH;
    }
    const nfc_desfire_key_t *key = auth_key(target, cmd[1], cmd[0]);
    if (!key || (nonfirst && (!secure->session.authenticated || !secure->session.ev2))) {
        end_auth(target);
        return DF_AUTH;
    }
    nfc_desfire_key_t auth = *key;
    if (cmd[0] == DF_AUTH_AES) {
        auth.cipher = NFC_DESFIRE_AES;
    }
    size_t nonce_size = flipper_desfire_target_nonce_size(auth.cipher);
    if (first) {
        memcpy(secure->capabilities, cmd + 3, cmd[2]);
    }
    secure->session.random(secure->session.random_context, secure->challenge, nonce_size);
    bool ok = flipper_desfire_target_challenge(
        &secure->session, &auth, cmd[0] == DF_AUTH_D40, nonfirst, secure->challenge, out);
    mbedtls_platform_zeroize(&auth, sizeof auth);
    if (!ok) {
        end_auth(target);
        return DF_AUTH;
    }
    secure->pending = cmd[0];
    *size = nonce_size;
    return DF_MORE;
}

static uint8_t finish_auth(
    FlipperDesfireTarget *target, const uint8_t *cmd, size_t length, uint8_t *out, size_t *size)
{
    SecureTarget *secure = target->secure;
    size_t nonce_size = flipper_desfire_target_nonce_size(secure->session.cipher);
    if (length != 1 + 2 * nonce_size) {
        end_auth(target);
        return DF_LENGTH;
    }
    bool first = secure->pending == DF_AUTH_EV2_FIRST;
    uint8_t transaction[4];
    if (first) {
        secure->session.random(secure->session.random_context, transaction, sizeof transaction);
    }
    memcpy(out, cmd + 1, 2 * nonce_size);
    bool ok = flipper_desfire_target_accept(&secure->session, secure->challenge,
        first ? secure->capabilities : NULL, first ? transaction : NULL, out);
    secure->pending = 0;
    mbedtls_platform_zeroize(secure->challenge, sizeof secure->challenge);
    mbedtls_platform_zeroize(secure->capabilities, sizeof secure->capabilities);
    if (!ok) {
        mbedtls_platform_zeroize(out, 2 * nonce_size);
        return DF_AUTH;
    }
    *size = first ? 32 : nonce_size;
    return DF_OK;
}

static uint8_t next_data(FlipperDesfireTarget *target, uint8_t *out, size_t *size)
{
    size_t limit = target->secure && target->secure->collecting ? DF_FILE_MAX : DF_FRAME_DATA;
    if (target->version_step && target->remaining_size) {
        limit = 7;
        target->version_step--;
    }
    *size = target->remaining_size < limit ? target->remaining_size : limit;
    if (*size) {
        memcpy(out, target->remaining, *size);
        target->remaining += *size;
        target->remaining_size -= *size;
    }
    return target->remaining_size ? DF_MORE : DF_OK;
}

static uint8_t version_frame(FlipperDesfireTarget *target, uint8_t *out, size_t *size)
{
    const uint8_t *version = (const uint8_t *)&target->data->version;
    unsigned part = target->version_step++;
    *size = part < 2 ? 7 : 14;
    memcpy(out, version + part * 7, *size);
    if (part < 2) {
        return DF_MORE;
    }
    target->version_step = 0;
    return DF_OK;
}

static uint8_t key_settings(
    const FlipperDesfireTarget *target, const MfDesfireKeySettings *settings, uint8_t *out, size_t *size)
{
    if (!directory_access(target, settings)) {
        return DF_PERMISSION;
    }
    out[0] = (settings->change_key_id << 4) | (settings->is_config_changeable ? 8 : 0) |
             (settings->is_free_create_delete ? 4 : 0) | (settings->is_free_directory_list ? 2 : 0) |
             (settings->is_master_key_changeable ? 1 : 0);
    out[1] = (settings->flags << 4) | settings->max_keys;
    *size = 2;
    return DF_OK;
}

static uint8_t file_settings(const MfDesfireFileSettings *file, uint8_t *out, size_t *size)
{
    uint8_t *cursor = out;
    if (file->type > MfDesfireFileTypeCyclicRecord || !file->access_rights_len ||
        file->access_rights_len > 14) {
        return DF_COMMAND;
    }
    *cursor++ = file->type;
    *cursor++ = file->comm | (file->access_rights_len > 1 ? 0x80 : 0);
    append_le(&cursor, file->access_rights[0], 2);
    if (file->type <= MfDesfireFileTypeBackup) {
        append_le(&cursor, file->data.size, 3);
    } else if (file->type == MfDesfireFileTypeValue) {
        append_le(&cursor, file->value.lo_limit, 4);
        append_le(&cursor, file->value.hi_limit, 4);
        append_le(&cursor, file->value.limited_credit_value, 4);
        *cursor++ = file->value.limited_credit_enabled;
    } else {
        append_le(&cursor, file->record.size, 3);
        append_le(&cursor, file->record.max, 3);
        append_le(&cursor, file->record.cur, 3);
    }
    if (file->access_rights_len > 1) {
        *cursor++ = file->access_rights_len - 1;
        for (unsigned i = 1; i < file->access_rights_len; i++) {
            append_le(&cursor, file->access_rights[i], 2);
        }
    }
    *size = (size_t)(cursor - out);
    return DF_OK;
}

static unsigned file_index(const MfDesfireApplication *app, uint8_t id)
{
    unsigned count = simple_array_get_count(app->file_ids);
    for (unsigned i = 0; i < count && i < simple_array_get_count(app->file_settings); i++) {
        if (*(const uint8_t *)simple_array_cget(app->file_ids, i) == id) {
            return i;
        }
    }
    return count;
}

static uint8_t file_command(
    FlipperDesfireTarget *target, const uint8_t *cmd, size_t length, uint8_t *out, size_t *size)
{
    const MfDesfireApplication *app = target->app;
    if (!app) {
        return DF_APP_NOT_FOUND;
    }
    if (length != (cmd[0] == 0xf5 || cmd[0] == 0x6c ? 2 : 8)) {
        return DF_LENGTH;
    }
    unsigned index = file_index(app, cmd[1]);
    if (index == simple_array_get_count(app->file_ids)) {
        return DF_FILE_NOT_FOUND;
    }
    const MfDesfireFileSettings *file = simple_array_cget(app->file_settings, index);
    if (cmd[0] == 0xf5) {
        return directory_access(target, &app->key_settings) ? file_settings(file, out, size) : DF_PERMISSION;
    }
    uint8_t mode;
    if (!read_access(target, file, &mode) || index >= simple_array_get_count(app->file_data)) {
        return DF_PERMISSION;
    }
    const MfDesfireFileData *data = simple_array_cget(app->file_data, index);
    size_t captured = simple_array_get_count(data->data);
    size_t total;
    size_t offset;
    size_t take;
    if (cmd[0] == 0x6c) {
        if (file->type != MfDesfireFileTypeValue) {
            return DF_COMMAND;
        }
        total = take = 4;
        offset = 0;
    } else {
        size_t start = read_le24(cmd + 2);
        size_t requested = read_le24(cmd + 5);
        size_t count;
        size_t unit;
        if (cmd[0] == 0xbd || cmd[0] == 0xad) {
            if (file->type > MfDesfireFileTypeBackup) {
                return DF_COMMAND;
            }
            count = file->data.size;
            unit = 1;
        } else {
            if (file->type != MfDesfireFileTypeLinearRecord && file->type != MfDesfireFileTypeCyclicRecord) {
                return DF_COMMAND;
            }
            count = file->record.cur;
            unit = file->record.size;
        }
        if (!unit || count > DF_FILE_MAX / unit || start > count || requested > count - start) {
            return DF_BOUNDARY;
        }
        total = count * unit;
        offset = start * unit;
        take = (requested ? requested : count - start) * unit;
    }
    if (captured < total) {
        return DF_PERMISSION;
    }
    target->remaining = take ? (const uint8_t *)simple_array_cget_data(data->data) + offset : NULL;
    target->remaining_size = take;
    return next_data(target, out, size);
}

/* ADDITIONAL FRAME: the next step of an authentication, a long answer or the version. */
static uint8_t more_frame(
    FlipperDesfireTarget *target, const uint8_t *cmd, size_t length, uint8_t *out, size_t *size)
{
    if (target->secure && target->secure->pending) {
        return finish_auth(target, cmd, length, out, size);
    }
    if (length != 1) {
        return DF_LENGTH;
    }
    if (target->remaining_size) {
        return next_data(target, out, size);
    }
    return target->version_step ? version_frame(target, out, size) : DF_COMMAND;
}

/* SelectApplication: AID 000000 is the card level. */
static uint8_t select_app(FlipperDesfireTarget *target, const uint8_t *cmd, size_t length)
{
    const MfDesfireData *card = target->data;
    if (length != 4) {
        return DF_LENGTH;
    }
    end_auth(target);
    if (!(cmd[1] | cmd[2] | cmd[3])) {
        target->app = NULL;
        memset(target->aid, 0, 3);
        return DF_OK;
    }
    for (unsigned i = 0;
        i < simple_array_get_count(card->application_ids) && i < simple_array_get_count(card->applications);
        i++) {
        if (!memcmp(simple_array_cget(card->application_ids, i), cmd + 1, 3)) {
            target->app = simple_array_cget(card->applications, i);
            memcpy(target->aid, cmd + 1, 3);
            return DF_OK;
        }
    }
    return DF_APP_NOT_FOUND;
}

static uint8_t key_version(FlipperDesfireTarget *target, const MfDesfireKeySettings *settings,
    const uint8_t *cmd, size_t length, uint8_t *out, size_t *size)
{
    const MfDesfireData *card = target->data;
    const MfDesfireApplication *app = target->app;
    if (length != 2) {
        return DF_LENGTH;
    }
    if (!directory_access(target, settings)) {
        return DF_PERMISSION;
    }
    const SimpleArray *versions = app ? app->key_versions : card->master_key_versions;
    if (cmd[1] >= simple_array_get_count(versions)) {
        return DF_BOUNDARY;
    }
    out[0] = *(const uint8_t *)simple_array_cget(versions, cmd[1]);
    *size = 1;
    return DF_OK;
}

/* GetApplicationIDs at card level, GetFileIDs inside an application. */
static uint8_t id_list(FlipperDesfireTarget *target, const MfDesfireKeySettings *settings, const uint8_t *cmd,
    size_t length, uint8_t *out, size_t *size)
{
    const MfDesfireData *card = target->data;
    const MfDesfireApplication *app = target->app;
    if (length != 1) {
        return DF_LENGTH;
    }
    bool applications = cmd[0] == 0x6a;
    if (applications ? app != NULL : app == NULL) {
        return DF_COMMAND;
    }
    if (!directory_access(target, settings)) {
        return DF_PERMISSION;
    }
    const SimpleArray *ids = applications ? card->application_ids : app->file_ids;
    target->remaining_size = simple_array_get_count(ids) * (applications ? 3u : 1u);
    target->remaining = target->remaining_size ? simple_array_cget_data(ids) : NULL;
    return next_data(target, out, size);
}

static uint8_t native_command(
    FlipperDesfireTarget *target, const uint8_t *cmd, size_t length, uint8_t *out, size_t *size)
{
    *size = 0;
    if (!length) {
        return DF_LENGTH;
    }
    if (cmd[0] == DF_MORE) {
        return more_frame(target, cmd, length, out, size);
    }
    target->remaining = NULL;
    target->remaining_size = 0;
    target->version_step = 0;
    if (target->secure && target->secure->pending) {
        end_auth(target);
    }
    const MfDesfireData *card = target->data;
    const MfDesfireApplication *app = target->app;
    const MfDesfireKeySettings *settings = app ? &app->key_settings : &card->master_key_settings;
    switch (cmd[0]) {
    case 0x60:
        if (length != 1) {
            return DF_LENGTH;
        }
        if (target->secure && target->secure->collecting) {
            *size = 28;
            memcpy(out, &card->version, *size);
            return DF_OK;
        }
        return version_frame(target, out, size);
    case 0x5a:
        return select_app(target, cmd, length);
    case 0x6e:
        if (length != 1) {
            return DF_LENGTH;
        }
        if (!card->free_memory.is_present) {
            return DF_COMMAND;
        }
        append_le(&out, card->free_memory.bytes_free, 3);
        *size = 3;
        return DF_OK;
    case 0x45:
        return length == 1 ? key_settings(target, settings, out, size) : DF_LENGTH;
    case 0x64:
        return key_version(target, settings, cmd, length, out, size);
    case 0x6a:
    case 0x6f:
        return id_list(target, settings, cmd, length, out, size);
    case 0xf5:
    case 0xbd:
    case 0xad:
    case 0x6c:
    case 0xbb:
    case 0xab:
        return file_command(target, cmd, length, out, size);
    case DF_AUTH_D40:
    case DF_AUTH_ISO:
    case DF_AUTH_AES:
    case DF_AUTH_EV2_FIRST:
    case DF_AUTH_EV2_NONFIRST:
        return begin_auth(target, cmd, length, out, size);
    case 0x3d:
    case 0x8d:
        return DF_PERMISSION;
    default:
        return DF_COMMAND;
    }
}

FlipperDesfireTarget *flipper_desfire_target_alloc(
    const uint8_t *document, size_t length, const uint8_t *uid, size_t uid_len)
{
    if (!document || !uid) {
        return NULL;
    }
    MfDesfireData *data = flipper_nfc_file_desfire(document, length);
    if (!data) {
        return NULL;
    }
    const Iso14443_3aData *identity = data->iso14443_4a_data->iso14443_3a_data;
    FlipperDesfireTarget *target = NULL;
    if (identity->uid_len == uid_len && !memcmp(identity->uid, uid, uid_len) &&
        simple_array_get_count(data->applications)) {
        target = calloc(1, sizeof *target);
    }
    if (target) {
        target->data = data;
    } else {
        mf_desfire_free(data);
    }
    return target;
}

static bool valid_key(const FlipperDesfireTarget *target, const nfc_desfire_key_t *key)
{
    const MfDesfireKeySettings *settings = NULL;
    if (!(key->application[0] | key->application[1] | key->application[2])) {
        settings = &target->data->master_key_settings;
    } else {
        const SimpleArray *ids = target->data->application_ids;
        const SimpleArray *apps = target->data->applications;
        for (unsigned i = 0; i < simple_array_get_count(ids) && i < simple_array_get_count(apps); i++) {
            if (!memcmp(simple_array_cget(ids, i), key->application, 3)) {
                const MfDesfireApplication *app = simple_array_cget(apps, i);
                settings = &app->key_settings;
                break;
            }
        }
    }
    if (!settings || key->number >= settings->max_keys || key->number > 13 ||
        (unsigned)key->cipher > NFC_DESFIRE_AES_EV2) {
        return false;
    }
    unsigned flags;
    if (key->cipher >= NFC_DESFIRE_AES) {
        flags = 8;
    } else if (key->cipher == NFC_DESFIRE_3K3DES) {
        flags = 4;
    } else {
        flags = 0;
    }
    return (settings->flags & 0x0c) == flags;
}

bool flipper_desfire_target_set_keys(FlipperDesfireTarget *target, const nfc_desfire_key_t *keys,
    size_t count, flipper_desfire_random_t random, void *context)
{
    if (!target || !keys || !count || count > NFC_DESFIRE_KEYS_MAX || !random || target->secure) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!valid_key(target, &keys[i])) {
            return false;
        }
        for (size_t j = 0; j < i; j++) {
            if (keys[i].number == keys[j].number && !memcmp(keys[i].application, keys[j].application, 3)) {
                return false;
            }
        }
    }
    target->secure = calloc(1, sizeof *target->secure);
    if (!target->secure) {
        return false;
    }
    memcpy(target->secure->keys, keys, count * sizeof *keys);
    target->secure->key_count = count;
    target->secure->session.random = random;
    target->secure->session.random_context = context;
    return true;
}

void flipper_desfire_target_free(FlipperDesfireTarget *target)
{
    if (target) {
        if (target->secure) {
            mbedtls_platform_zeroize(target->secure, sizeof *target->secure);
            free(target->secure);
        }
        mf_desfire_free(target->data);
        free(target);
    }
}

static void desfire_reset(void *context)
{
    FlipperDesfireTarget *target = context;
    end_auth(target);
    target->app = NULL;
    memset(target->aid, 0, 3);
    target->remaining = NULL;
    target->remaining_size = 0;
    target->version_step = 0;
}

void flipper_desfire_target_reset(FlipperDesfireTarget *target)
{
    memset(&target->link, 0, sizeof target->link);
    desfire_reset(target);
}

static uint8_t secured_command(
    FlipperDesfireTarget *target, const uint8_t *cmd, size_t length, uint8_t *out, size_t *size)
{
    *size = 0;
    SecureTarget *secure = target->secure;
    if (!secure || !secure->session.authenticated || !length || cmd[0] == DF_MORE || cmd[0] == 0x5a ||
        authentication_command(cmd[0])) {
        return native_command(target, cmd, length, out, size);
    }
    target->remaining = NULL;
    target->remaining_size = 0;
    uint8_t mode = secure->session.ev2 ? 1 : 0;
    size_t header = 1;
    switch (cmd[0]) {
    case 0x64:
    case 0xf5:
        header = 2;
        break;
    case 0x60:
    case 0x45:
    case 0x6a:
    case 0x6e:
    case 0x6f:
        break;
    case 0xbd:
    case 0xad:
    case 0x6c:
    case 0xbb:
    case 0xab: {
        header = cmd[0] == 0x6c ? 2 : 8;
        if (length < header) {
            return DF_LENGTH;
        }
        if (!target->app) {
            return DF_APP_NOT_FOUND;
        }
        unsigned index = file_index(target->app, cmd[1]);
        if (index == simple_array_get_count(target->app->file_ids)) {
            return DF_FILE_NOT_FOUND;
        }
        const MfDesfireFileSettings *file = simple_array_cget(target->app->file_settings, index);
        if (!read_access(target, file, &mode)) {
            return DF_PERMISSION;
        }
        break;
    }
    default:
        return DF_PERMISSION;
    }
    flipper_desfire_t *session = &secure->session;
    if (session->ev2) {
        if (!flipper_desfire_ev2_check_command(session, cmd, length, header, mode)) {
            end_auth(target);
            return DF_INTEGRITY;
        }
        if (!mode) {
            return native_command(target, cmd, header, out, size);
        }
    } else {
        if (length != header) {
            return DF_LENGTH;
        }
        if (!session->d40) {
            uint8_t mac[16];
            if (!flipper_desfire_cmac(session, cmd, length, mac)) {
                end_auth(target);
                return DF_INTEGRITY;
            }
        } else if (!mode) {
            return native_command(target, cmd, header, out, size);
        }
    }

    const size_t prefix = 7;
    uint8_t *payload = secure->response + prefix;
    secure->collecting = true;
    size_t total = 0;
    uint8_t status = native_command(target, cmd, header, payload, &total);
    secure->collecting = false;
    bool protected =
        status == DF_OK && (session->ev2 ? flipper_desfire_ev2_protect_reply(session, mode, secure->response,
                                               sizeof secure->response, &total)
                                         : flipper_desfire_legacy_protect_reply(session, mode, payload,
                                               sizeof secure->response - prefix, &total));
    if (!protected) {
        end_auth(target);
        target->remaining = NULL;
        target->remaining_size = 0;
        return status == DF_OK ? DF_INTEGRITY : status;
    }
    target->remaining = payload;
    target->remaining_size = total;
    /* GetVersion uses two seven-byte continuations before the final chunk. */
    if (cmd[0] == 0x60) {
        target->version_step = 2;
    }
    return next_data(target, out, size);
}

static size_t application_response(void *context, const uint8_t *cmd, size_t length, uint8_t *reply)
{
    FlipperDesfireTarget *target = context;
    size_t size = 0;
    if (cmd[0] == 0x90) {
        uint8_t native[64];
        uint8_t status = DF_LENGTH;
        if (length >= 5 && !cmd[2] && !cmd[3] &&
            ((length == 5 && !cmd[4]) || (length >= 6 && length == cmd[4] + 6u && !cmd[length - 1]))) {
            native[0] = cmd[1];
            if (cmd[4]) {
                memcpy(native + 1, cmd + 5, cmd[4]);
            }
            status = secured_command(target, native, 1u + cmd[4], reply, &size);
        }
        reply[size++] = 0x91;
        reply[size++] = status;
    } else {
        uint8_t status = secured_command(target, cmd, length, reply + 1, &size);
        reply[0] = status;
        size++;
    }
    return size;
}

size_t flipper_desfire_target_frame(
    FlipperDesfireTarget *target, const uint8_t *rx, size_t length, uint8_t response[64])
{
    if (!target) {
        return 0;
    }
    size_t size = flipper_isodep_target_frame(
        &target->link, rx, length, response, application_response, desfire_reset, target);
    if (target->secure && length == 2 && rx[0] == 0xe0 && size == 2) {
        response[0] = 3;
        response[1] = 0x25;
        response[2] = 0x90; /* TB(1), FWI 9. */
        return 3;
    }
    return size;
}
