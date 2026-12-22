/* Streaming Flipper dictionaries, with the embedded system dictionary as the
 * fallback for the nested poller's standard asset path. */
#include "toolbox/keys_dict.h"
#include "flipper_nfc_dictionary.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef NFC_DICTIONARY_DIR
#define NFC_DICTIONARY_DIR "/sdcard/nfc"
#endif
#define CLASSIC_USER        NFC_DICTIONARY_DIR "/keys.txt"
#define ULTRALIGHT_USER     NFC_DICTIONARY_DIR "/" NFC_DICTIONARY_ULTRALIGHT_USER_FILE
#define DICTIONARY_FILE_MAX (512u * 1024u)

#ifndef AETHER_SIM
#define DICT_ASSET __attribute__((weak))
extern const uint8_t mfc_dict_start[] asm("_binary_mf_classic_dict_nfc_start") DICT_ASSET;
extern const uint8_t mfc_dict_end[] asm("_binary_mf_classic_dict_nfc_end") DICT_ASSET;
/* Strong references retain the embedded asset when its archive is linked.
 * A weak-only reference leaves the dictionary out of the firmware image. */
extern const uint8_t ulc_dict_start[] asm("_binary_mf_ultralight_c_dict_nfc_start");
extern const uint8_t ulc_dict_end[] asm("_binary_mf_ultralight_c_dict_nfc_end");
#endif
struct KeysDict {
    FILE *file;
    const uint8_t *start, *cursor, *end;
    size_t key_size, total;
    bool error, classic_user;
};
static pthread_mutex_t s_edit_lock = PTHREAD_MUTEX_INITIALIZER;

/* Zaragoza geometry-specific keys, followed by Metroflip's Renfe keys
 * that are absent from the embedded Flipper dictionary. */
static const uint8_t profile_keys[][NFC_DICTIONARY_CLASSIC] = {
    {0x04, 0x00, 0x0c, 0x0f, 0x09, 0x03},
    {0x0b, 0x02, 0x07, 0x0a, 0x04, 0x09},
    {0x4e, 0x30, 0x3d, 0x40, 0x2f, 0x20},
    {0x24, 0x33, 0x72, 0x40, 0x7c, 0x2e},
    {0xcb, 0x5e, 0xd0, 0xe5, 0x7b, 0x08},
    {0xae, 0x38, 0x1e, 0xa0, 0x81, 0x1b},
    {0x40, 0x45, 0x4e, 0xe6, 0x42, 0x29},
    {0x66, 0xa4, 0x93, 0x28, 0x16, 0xd3},
    {0xb5, 0x4d, 0x99, 0x61, 0x8a, 0xdc},
    {0x08, 0xd6, 0xa7, 0x76, 0x56, 0x40},
    {0x3e, 0x05, 0x57, 0x27, 0x39, 0x82},
    {0x37, 0xe0, 0xdb, 0x71, 0x7d, 0x08},
    {0x42, 0x1b, 0xfa, 0x44, 0x56, 0x57},
    {0x74, 0x77, 0x34, 0xcc, 0x8e, 0xd3},
};
enum {
    PROFILE_KEY_COUNT = sizeof profile_keys / sizeof profile_keys[0]
};
const uint8_t *flipper_nfc_dictionary_profile_key(bool classic_4k, unsigned index)
{
    if (index >= PROFILE_KEY_COUNT - 2) {
        return NULL;
    }
    return profile_keys[index + ((index >= 2 || classic_4k) ? 2 : 0)];
}
static unsigned system_path(const char *path)
{
    if (strstr(path, "/mf_classic_dict_nested.nfc")) {
        return 6;
    }
    return strstr(path, "/mf_ultralight_c_dict.nfc") ? 16 : 0;
}
static bool user_path(const char *path)
{
    return strstr(path, "/mf_classic_dict_user_nested.nfc") != NULL;
}
static int nibble(unsigned char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = tolower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
static bool parse(const char *line, uint8_t *key, size_t size, bool comment, bool classic_user)
{
    const unsigned char *p = (const unsigned char *)line;
    /* keys.txt also accepts the compact prefix consumed by the Classic reader. */
    if (classic_user && strlen(line) >= 2 * size) {
        size_t i = 0;
        for (; i < size; i++) {
            int hi = nibble(p[2 * i]);
            int lo = nibble(p[2 * i + 1]);
            if (hi < 0 || lo < 0) {
                break;
            }
            key[i] = (hi << 4) | lo;
        }
        if (i == size) {
            return true;
        }
    }
    while (isspace(*p)) {
        p++;
    }
    if (!*p || *p == '#') {
        return false;
    }
    for (size_t i = 0; i < size; i++) {
        while (isspace(*p)) {
            p++;
        }
        int hi = nibble(*p);
        if (hi < 0 || !p[1]) {
            return false;
        }
        int lo = nibble(p[1]);
        if (lo < 0) {
            return false;
        }
        key[i] = (hi << 4) | lo;
        p += 2;
    }
    while (isspace(*p)) {
        p++;
    }
    return !*p || (comment && *p == '#');
}
bool flipper_nfc_dictionary_parse(nfc_dictionary_t kind, const char *text, uint8_t *key)
{
    return (kind == NFC_DICTIONARY_CLASSIC || kind == NFC_DICTIONARY_ULTRALIGHT_C) && text && key &&
           parse(text, key, kind, false, false);
}
static FILE *personal_open(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f || errno != ENOENT) {
        return f;
    }
    char backup[sizeof ULTRALIGHT_USER + 4];
    snprintf(backup, sizeof backup, "%s.bak", path);
    f = fopen(backup, "rb");
    return !f && errno == ENOENT ? fopen(path, "rb") : f;
}
static bool embedded(KeysDict *d, size_t key_size)
{
#ifdef AETHER_SIM
    d->file = fopen(key_size == 6 ? AETHER_NFC_ASSET_DIR "/mf_classic_dict.nfc"
                                  : AETHER_NFC_ASSET_DIR "/mf_ultralight_c_dict.nfc",
        "rb");
    return d->file != NULL;
#else
    const uint8_t *start = key_size == 6 ? mfc_dict_start : ulc_dict_start;
    const uint8_t *end = key_size == 6 ? mfc_dict_end : ulc_dict_end;
    if (!start || (uintptr_t)end <= (uintptr_t)start) {
        return false;
    }
    d->start = d->cursor = start;
    d->end = end;
    return true;
#endif
}
/* Keep oversized lines byte-for-byte when editing. Only bounded text records
 * can be keys. Return 128 for a line copied directly to the output stream. */
static int file_line(FILE *in, char buffer[128], FILE *overflow, bool *newline)
{
    unsigned used = 0;
    bool long_line = false;
    int c;
    while ((c = fgetc(in)) != EOF) {
        buffer[used++] = (char)c;
        if (used == 128) {
            if (overflow && fwrite(buffer, 1, used, overflow) != used) {
                return -1;
            }
            used = 0;
            long_line = true;
        }
        if (c == '\n') {
            break;
        }
    }
    if (ferror(in)) {
        return -1;
    }
    *newline = c == '\n';
    if (long_line) {
        if (overflow && fwrite(buffer, 1, used, overflow) != used) {
            return -1;
        }
        return 128;
    }
    buffer[used] = 0;
    return (int)used;
}
static bool line(KeysDict *d, char out[128])
{
    if (d->file) {
        bool newline;
        int length = file_line(d->file, out, NULL, &newline);
        d->error = length < 0;
        if (length == 128 || (length > 0 && memchr(out, 0, (size_t)length))) {
            out[0] = 0;
        }
        return length > 0;
    }
    if (d->cursor >= d->end) {
        return false;
    }
    size_t n = 0;
    bool long_line = false;
    while (d->cursor < d->end && *d->cursor != '\n') {
        if (n < 127) {
            out[n++] = *d->cursor;
        } else {
            long_line = true;
        }
        d->cursor++;
    }
    if (d->cursor < d->end) {
        d->cursor++;
    }
    out[n] = 0;
    if (long_line) {
        out[0] = '#';
        out[1] = 0;
    }
    return true;
}
bool keys_dict_check_presence(const char *path)
{
    if (!path) {
        return false;
    }
    bool managed = !strcmp(path, CLASSIC_USER) || !strcmp(path, ULTRALIGHT_USER);
    FILE *f = managed ? personal_open(path) : fopen(path, "r");
    if (!f && user_path(path)) {
        f = personal_open(CLASSIC_USER);
    }
    if (f) {
        fclose(f);
        return true;
    }
    unsigned size = system_path(path);
    KeysDict asset = {0};
    bool found = size && embedded(&asset, size);
    if (asset.file) {
        fclose(asset.file);
    }
    return found;
}
KeysDict *keys_dict_alloc(const char *path, KeysDictMode mode, size_t key_size)
{
    if (!path || (key_size != 6 && key_size != 16)) {
        return NULL;
    }
    KeysDict *d = calloc(1, sizeof *d);
    if (!d) {
        return NULL;
    }
    d->key_size = key_size;
    bool managed = !strcmp(path, CLASSIC_USER) || !strcmp(path, ULTRALIGHT_USER);
    d->classic_user = !strcmp(path, CLASSIC_USER);
    d->file = managed && mode == KeysDictModeOpenExisting
                  ? personal_open(path)
                  : fopen(path, mode == KeysDictModeOpenAlways ? "a+" : "r");
    if (!d->file && user_path(path)) {
        d->file = mode == KeysDictModeOpenAlways ? fopen(CLASSIC_USER, "a+") : personal_open(CLASSIC_USER);
        d->classic_user = true;
    }
    if (!d->file && system_path(path) == key_size) {
        embedded(d, key_size);
    }
    if (!d->file && !d->start) {
        free(d);
        return NULL;
    }
    keys_dict_rewind(d);
    uint8_t key[16];
    while (keys_dict_get_next_key(d, key, key_size)) {
        d->total++;
    }
    memset(key, 0, sizeof key);
    if (d->error) {
        keys_dict_free(d);
        return NULL;
    }
    keys_dict_rewind(d);
    return d;
}
void keys_dict_free(KeysDict *instance)
{
    if (instance) {
        if (instance->file) {
            fclose(instance->file);
        }
        free(instance);
    }
}
void keys_dict_rewind(KeysDict *instance)
{
    if (!instance) {
        return;
    }
    if (instance->file) {
        /* rewind(), with its failure seen: a dictionary that cannot seek is unread. */
        clearerr(instance->file);
        if (fseek(instance->file, 0L, SEEK_SET) != 0) {
            instance->error = true;
        }
    } else {
        instance->cursor = instance->start;
    }
}
bool keys_dict_get_next_key(KeysDict *d, uint8_t *key, size_t size)
{
    if (!d || !key || size != d->key_size) {
        return false;
    }
    char buffer[128] = {0};
    while (line(d, buffer)) {
        if (parse(buffer, key, size, true, d->classic_user)) {
            return true;
        }
    }
    return false;
}
size_t keys_dict_get_total_keys(KeysDict *instance)
{
    return instance ? instance->total : 0;
}
bool keys_dict_error(const KeysDict *d)
{
    return d && d->error;
}

static const char *personal_path(nfc_dictionary_t kind)
{
    switch (kind) {
    case NFC_DICTIONARY_CLASSIC:
        return CLASSIC_USER;
    case NFC_DICTIONARY_ULTRALIGHT_C:
        return ULTRALIGHT_USER;
    default:
        return NULL;
    }
}

size_t flipper_nfc_dictionary_classic_keys(uint8_t *keys, size_t capacity)
{
    pthread_mutex_lock(&s_edit_lock);
    KeysDict dict = {
        .file = personal_open(CLASSIC_USER), .key_size = NFC_DICTIONARY_CLASSIC, .classic_user = true};
    size_t n = 0;
    if (dict.file) {
        while (n < capacity &&
               keys_dict_get_next_key(&dict, keys + n * NFC_DICTIONARY_CLASSIC, NFC_DICTIONARY_CLASSIC)) {
            n++;
        }
        fclose(dict.file);
    }
    pthread_mutex_unlock(&s_edit_lock);
    return n;
}

/* Counts the keys, then copies them after the profile keys a system Classic list starts with. */
static bool snapshot_keys(
    KeysDict *d, nfc_dictionary_t kind, bool system, size_t limit, uint8_t **keys, size_t *count)
{
    bool ok = true;
    uint8_t key[16];
    size_t prefix = system && kind == NFC_DICTIONARY_CLASSIC ? PROFILE_KEY_COUNT : 0;
    size_t n = prefix;
    while ((!limit || n < limit) && keys_dict_get_next_key(d, key, kind)) {
        n++;
    }
    if (limit && n > limit) {
        n = limit;
    }
    ok = !d->error && n <= DICTIONARY_FILE_MAX / kind;
    if (ok && keys && n) {
        *keys = malloc(n * kind);
        ok = *keys != NULL;
        if (ok) {
            keys_dict_rewind(d);
            for (size_t i = 0; i < n && ok; i++) {
                if (i < prefix) {
                    memcpy(*keys + i * kind, profile_keys[i], kind);
                } else {
                    ok = keys_dict_get_next_key(d, *keys + i * kind, kind);
                }
            }
        }
    }
    if (ok) {
        *count = n;
    }
    memset(key, 0, sizeof key);
    return ok;
}

bool flipper_nfc_dictionary_snapshot(
    nfc_dictionary_t kind, bool system, size_t limit, uint8_t **keys, size_t *count)
{
    const char *path = personal_path(kind);
    if (keys) {
        *keys = NULL;
    }
    *count = 0;
    if (!path) {
        return false;
    }
    pthread_mutex_lock(&s_edit_lock);
    KeysDict d = {.key_size = kind, .classic_user = !system && kind == NFC_DICTIONARY_CLASSIC};
    bool ok = system ? embedded(&d, kind) : (d.file = personal_open(path)) != NULL || errno == ENOENT;
    if (ok && (d.file || d.start)) {
        ok = snapshot_keys(&d, kind, system, limit, keys, count);
    }
    if (d.file && fclose(d.file)) {
        ok = false;
    }
    if (!ok) {
        if (keys) {
            free(*keys);
            *keys = NULL;
        }
        *count = 0;
    }
    pthread_mutex_unlock(&s_edit_lock);
    return ok;
}

/* A leftover backup or temporary file must still be a plain file. */
static bool side_files_valid(const char *backup, const char *temporary)
{
    struct stat st;
    if (!stat(backup, &st)) {
        if (!S_ISREG(st.st_mode) || st.st_size > DICTIONARY_FILE_MAX) {
            return false;
        }
    } else if (errno != ENOENT) {
        return false;
    }
    if (!stat(temporary, &st)) {
        if (!S_ISREG(st.st_mode)) {
            return false;
        }
    } else if (errno != ENOENT) {
        return false;
    }
    return true;
}

/* Copies the dictionary line by line, dropping the key when removing it; counts the valid keys. */
static bool copy_without(FILE *in, FILE *out, const uint8_t *key, nfc_dictionary_t kind, bool add,
    bool *found, bool *newline, size_t *count)
{
    bool ok = out != NULL;
    *count = 0;
    char record[128] = {0};
    int length = 0;
    bool record_newline;
    while (ok && in && (length = file_line(in, record, out, &record_newline)) > 0) {
        if (length == 128) {
            *newline = record_newline;
            continue;
        }
        uint8_t value[16];
        bool valid = !memchr(record, 0, (size_t)length) &&
                     parse(record, value, kind, true, kind == NFC_DICTIONARY_CLASSIC);
        if (valid) {
            (*count)++;
        }
        bool match = valid && !memcmp(value, key, kind);
        *found |= match;
        if (!add && match) {
            continue;
        }
        ok = fwrite(record, 1, (size_t)length, out) == (size_t)length;
        *newline = record_newline;
    }
    if (in) {
        if (length < 0 || !feof(in) || ferror(in)) {
            ok = false;
        }
        if (fclose(in)) {
            ok = false;
        }
    }
    return ok;
}

/* Appends the key when adding, then swaps the new file in, keeping a backup until it is in place. */
static bool commit_edit(FILE *out, const char *path, const char *backup, const char *temporary,
    const uint8_t *key, nfc_dictionary_t kind, bool add, bool newline, bool current)
{
    bool ok = true;
    if (add) {
        if (!newline && fputc('\n', out) == EOF) {
            ok = false;
        }
        for (size_t i = 0; i < (size_t)kind && ok; i++) {
            ok = fprintf(out, "%02X", key[i]) == 2;
        }
        if (ok) {
            ok = fputc('\n', out) != EOF;
        }
    }
    if (ok && (fflush(out) || fsync(fileno(out)))) {
        ok = false;
    }
    if (fclose(out)) {
        ok = false;
    }

    bool moved = false;
    if (ok && current) {
        if (remove(backup) && errno != ENOENT) {
            ok = false;
        }
        if (ok) {
            moved = rename(path, backup) == 0;
            ok = moved;
        }
    }
    if (ok && rename(temporary, path)) {
        ok = false;
        if (moved) {
            rename(backup, path);
        }
    }
    if (ok) {
        remove(backup);
    }
    return ok;
}

static nfc_dictionary_result_t edit_dictionary(
    nfc_dictionary_t kind, const char *path, const uint8_t *key, bool add, bool enforce_limit)
{
    struct stat st;
    int status = stat(path, &st);
    bool current = status == 0;
    if (current ? (!S_ISREG(st.st_mode) || st.st_size > DICTIONARY_FILE_MAX) : errno != ENOENT) {
        return NFC_DICTIONARY_IO;
    }
    char backup[sizeof ULTRALIGHT_USER + 4];
    char temporary[sizeof ULTRALIGHT_USER + 4];
    snprintf(backup, sizeof backup, "%s.bak", path);
    snprintf(temporary, sizeof temporary, "%s.tmp", path);
    if (!side_files_valid(backup, temporary)) {
        return NFC_DICTIONARY_IO;
    }
    FILE *in = personal_open(path);
    if (!in && (current || errno != ENOENT)) {
        return NFC_DICTIONARY_IO;
    }
    FILE *out = fopen(temporary, "wb");
    bool found = false;
    bool newline = true;
    size_t count = 0;
    bool ok = copy_without(in, out, key, kind, add, &found, &newline, &count);
    nfc_dictionary_result_t result = NFC_DICTIONARY_IO;
    if (ok) {
        if (add && found) {
            result = NFC_DICTIONARY_DUPLICATE;
        } else if (add && enforce_limit && kind == NFC_DICTIONARY_CLASSIC &&
                   count >= NFC_DICTIONARY_CLASSIC_LIMIT) {
            result = NFC_DICTIONARY_LIMIT;
        } else if (!add && !found) {
            result = NFC_DICTIONARY_OK;
        } else {
            result = commit_edit(out, path, backup, temporary, key, kind, add, newline, current)
                         ? NFC_DICTIONARY_OK
                         : NFC_DICTIONARY_IO;
            out = NULL;
        }
    }
    if (out) {
        fclose(out);
    }
    remove(temporary);
    return result;
}

static nfc_dictionary_result_t update(nfc_dictionary_t kind, const uint8_t *key, bool add, bool enforce_limit)
{
    const char *path = personal_path(kind);
    if (!path || !key) {
        return NFC_DICTIONARY_IO;
    }
    pthread_mutex_lock(&s_edit_lock);
    nfc_dictionary_result_t result = NFC_DICTIONARY_IO;
    if (!mkdir(NFC_DICTIONARY_DIR, 0777) || errno == EEXIST) {
        result = edit_dictionary(kind, path, key, add, enforce_limit);
    }
    pthread_mutex_unlock(&s_edit_lock);
    return result;
}
nfc_dictionary_result_t flipper_nfc_dictionary_update(nfc_dictionary_t kind, const uint8_t *key, bool add)
{
    return update(kind, key, add, true);
}
bool flipper_nfc_dictionary_store_recovered(const uint8_t key[NFC_DICTIONARY_CLASSIC])
{
    nfc_dictionary_result_t result = update(NFC_DICTIONARY_CLASSIC, key, true, false);
    return result == NFC_DICTIONARY_OK || result == NFC_DICTIONARY_DUPLICATE;
}
