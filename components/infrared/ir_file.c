#include "infrared_engine.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ir_reader {
    FILE *file;
    char *line;
    size_t capacity;
    bool error;
};
static char *line_read(ir_reader_t *r)
{
    size_t n = 0;
    int c;
    while ((c = fgetc(r->file)) != EOF) {
        if (n + 1 >= r->capacity) {
            size_t cap = r->capacity ? r->capacity * 2 : 256;
            if (cap > IR_TIMINGS_MAX * 12 + 256) {
                r->error = true;
                return NULL;
            }
            char *p = realloc(r->line, cap);
            if (!p) {
                r->error = true;
                return NULL;
            }
            r->line = p;
            r->capacity = cap;
        }
        if (c == '\n') {
            break;
        }
        r->line[n++] = (char)c;
    }
    if (ferror(r->file)) {
        r->error = true;
    }
    if (!n && c == EOF) {
        return NULL;
    }
    if (!r->line) {
        r->line = malloc(256);
        r->capacity = 256;
        if (!r->line) {
            r->error = true;
            return NULL;
        }
    }
    while (n && isspace((unsigned char)r->line[n - 1])) {
        n--;
    }
    r->line[n] = 0;
    return r->line;
}
static bool name_valid(const char *s)
{
    if (!s || !*s || strlen(s) >= IR_NAME_MAX) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 32 || *p == 127) {
            return false;
        }
    }
    return true;
}
/* A signal's fields, in the order of their bits in the parser's `fields`. */
enum {
    F_TYPE,
    F_PROTOCOL,
    F_ADDRESS,
    F_COMMAND,
    F_FREQUENCY,
    F_DUTY_CYCLE,
    F_DATA
};
static const char *const FIELDS[] = {
    "type", "protocol", "address", "command", "frequency", "duty_cycle", "data"};

static char *value(char *line, const char *key)
{
    size_t n = strlen(key);
    if (strncmp(line, key, n) != 0 || line[n] != ':') {
        return NULL;
    }
    char *p = line + n + 1;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}
static bool decimal(const char *s, uint32_t *v)
{
    if (!s || !isdigit((unsigned char)*s)) {
        return false;
    }
    char *end;
    errno = 0;
    unsigned long n = strtoul(s, &end, 10);
    if (errno || *end || n > UINT32_MAX) {
        return false;
    }
    *v = (uint32_t)n;
    return true;
}
static bool hex32(const char *s, uint32_t *v)
{
    uint32_t result = 0;
    for (int i = 0; i < 4; i++) {
        if (strlen(s) < 2 || !isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1])) {
            return false;
        }
        char part[3] = {s[0], s[1], 0};
        result |= (uint32_t)strtoul(part, NULL, 16) << (8 * i);
        s += 2;
        if (i < 3) {
            if (!isspace((unsigned char)*s)) {
                return false;
            }
            while (isspace((unsigned char)*s)) {
                s++;
            }
        }
    }
    if (*s) {
        return false;
    }
    *v = result;
    return true;
}
ir_reader_t *ir_reader_open(const char *path)
{
    ir_reader_t *r = calloc(1, sizeof(*r));
    if (!r) {
        return NULL;
    }
    r->file = fopen(path, "r");
    if (!r->file) {
        free(r);
        return NULL;
    }
    char *s = line_read(r);
    if (!s || (strcmp(s, "Filetype: IR signals file") != 0 && strcmp(s, "Filetype: IR library file") != 0)) {
        ir_reader_close(r);
        return NULL;
    }
    s = line_read(r);
    if (!s || strcmp(s, "Version: 1") != 0) {
        ir_reader_close(r);
        return NULL;
    }
    return r;
}
void ir_reader_close(ir_reader_t *r)
{
    if (r) {
        if (r->file) {
            fclose(r->file);
        }
        free(r->line);
        free(r);
    }
}
/* "data:" — a whitespace-separated list of positive microsecond timings. */
static bool timings_parse(ir_signal_t *s, const char *v)
{
    if (s->timings) {
        return false;
    }
    s->timings = malloc(IR_TIMINGS_MAX * sizeof(*s->timings));
    if (!s->timings) {
        return false;
    }
    while (*v) {
        while (isspace((unsigned char)*v)) {
            v++;
        }
        if (!*v) {
            break;
        }
        if (!isdigit((unsigned char)*v) || s->count == IR_TIMINGS_MAX) {
            return false;
        }
        char *end;
        errno = 0;
        unsigned long n = strtoul(v, &end, 10);
        if (errno || n > 1000000 || n == 0 || (*end && !isspace((unsigned char)*end))) {
            return false;
        }
        s->timings[s->count++] = (uint32_t)n;
        v = end;
    }
    return true;
}
static bool field_parse(ir_signal_t *s, int key, char *v)
{
    switch (key) {
    case F_TYPE:
        s->raw = !strcmp(v, "raw");
        return s->raw || !strcmp(v, "parsed");
    case F_PROTOCOL:
        s->message.protocol = infrared_get_protocol_by_name(v);
        return infrared_is_protocol_valid(s->message.protocol);
    case F_ADDRESS:
        return hex32(v, &s->message.address);
    case F_COMMAND:
        return hex32(v, &s->message.command);
    case F_FREQUENCY:
        return decimal(v, &s->frequency);
    case F_DUTY_CYCLE: {
        char *end;
        errno = 0;
        s->duty_cycle = strtof(v, &end);
        return !errno && end != v && !*end;
    }
    case F_DATA:
        return timings_parse(s, v);
    default:
        return false;
    }
}
/* Which field this line is, and its value; its bit in `fields` is 1 << it. */
static int field_key(char *line, char **v)
{
    for (int k = 0; k < (int)(sizeof FIELDS / sizeof FIELDS[0]); k++) {
        *v = value(line, FIELDS[k]);
        if (*v) {
            return k;
        }
    }
    return -1;
}
int ir_reader_next(ir_reader_t *r, ir_signal_t *out)
{
    if (!r || !out || r->error) {
        return -1;
    }
    ir_signal_t s = {0};
    unsigned fields = 0;
    bool named = false;
    bool ok = true;
    while (ok) {
        long position = ftell(r->file);
        char *line = line_read(r);
        if (!line) {
            break;
        }
        if (!*line || *line == '#') {
            continue;
        }
        char *v = value(line, "name");
        if (v && named) {
            /* The next signal's name: leave it for the next call. */
            ok = !fseek(r->file, position, SEEK_SET);
            break;
        }
        if (v) {
            ok = name_valid(v);
            if (ok) {
                strcpy(s.name, v);
                named = true;
            }
            continue;
        }
        int key = named ? field_key(line, &v) : -1;
        const unsigned bit = key < 0 ? 0 : 1u << key;
        ok = key >= 0 && field_parse(&s, key, v) && !(fields & bit);
        fields |= bit;
    }
    if (!named && !r->error && ok) {
        return 0;
    }
    ok = ok && !r->error && fields == (s.raw ? 113u : 15u) && ir_signal_valid(&s);
    if (!ok) {
        ir_signal_clear(&s);
        r->error = true;
        return -1;
    }
    if (!s.raw) {
        s.frequency = infrared_get_protocol_frequency(s.message.protocol);
        s.duty_cycle = infrared_get_protocol_duty_cycle(s.message.protocol);
    }
    ir_signal_clear(out);
    *out = s;
    return 1;
}
static bool write_hex(FILE *f, const char *key, uint32_t n)
{
    return fprintf(f, "%s: %02lX %02lX %02lX %02lX\n", key, (unsigned long)(n & 255),
               (unsigned long)((n >> 8) & 255), (unsigned long)((n >> 16) & 255),
               (unsigned long)(n >> 24)) > 0;
}
bool ir_file_save(const char *path, const ir_signal_t *s, const char *name)
{
    if (!path || !ir_signal_valid(s) || !name_valid(name)) {
        return false;
    }
    char temp[224];
    if (snprintf(temp, sizeof(temp), "%s.tmp", path) >= (int)sizeof(temp)) {
        return false;
    }
    /* A signal gets a fresh filename; never silently replace an existing one. */
    FILE *existing = fopen(path, "r");
    if (existing) {
        fclose(existing);
        return false;
    }
    FILE *f = fopen(temp, "w");
    if (!f) {
        return false;
    }
    bool ok = fprintf(f, "Filetype: IR signals file\nVersion: 1\n#\nname: %s\ntype: %s\n", name,
                  s->raw ? "raw" : "parsed") > 0;
    if (s->raw) {
        ok = ok && fprintf(f, "frequency: %lu\nduty_cycle: %.6f\ndata:", (unsigned long)s->frequency,
                       (double)s->duty_cycle) > 0;
        for (size_t i = 0; ok && i < s->count; i++) {
            ok = fprintf(f, " %lu", (unsigned long)s->timings[i]) > 0;
        }
        ok = ok && fputc('\n', f) != EOF;
    } else {
        ok = ok && fprintf(f, "protocol: %s\n", ir_signal_protocol(s)) > 0 &&
             write_hex(f, "address", s->message.address) && write_hex(f, "command", s->message.command);
    }
    if (fclose(f)) {
        ok = false;
    }
    if (ok) {
        ok = rename(temp, path) == 0;
    }
    if (!ok) {
        remove(temp);
    }
    return ok;
}
