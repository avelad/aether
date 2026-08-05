/*
 * dirfmt — the content-line format vCard and iCalendar both are.
 *
 * They are not two formats that happen to look alike: RFC 2425 defines the
 * "MIME directory" line format, RFC 6350 (vCard) and RFC 5545 (iCalendar) both
 * build on it, and the parts below are word for word the same in each.
 *
 *   BEGIN:VCARD                     BEGIN:VCALENDAR
 *   TEL;TYPE=CELL:+34600112233      DTSTART;TZID=Europe/Madrid:20260805T093000
 *   NOTE:first line\nsecond         DESCRIPTION:first line\nsecond
 *
 * Folding, the `NAME;PARAM=V:value` split, the group prefix, and the value
 * escapes are identical. Only the property NAMES differ, and those belong to
 * the caller.
 *
 * Extracted rather than copied because a folding bug fixed in one would
 * otherwise have to be found again in the other -- and the folding rules are
 * exactly where the sharp edges are. vCard's test suite covers every one of
 * them, which is what makes the extraction safe to make.
 *
 * The QUOTED-PRINTABLE soft break is here too. Strictly it is a vCard 2.1
 * thing and iCalendar never uses it, but it lives in the line reader because
 * that is the layer that has to decide whether the next physical line is a
 * continuation -- and a reader that gets that wrong for one format would get
 * it wrong for both.
 */
#ifndef DIRFMT_H
#define DIRFMT_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *p, *end;
} dirfmt_reader_t;

static inline void dirfmt_reader_init(dirfmt_reader_t *r, const char *text,
                                      size_t len)
{
    r->p = text;
    r->end = text + len;
}

/* One whole logical line into `buf`, with folding and QUOTED-PRINTABLE soft
 * breaks already resolved. Returns false at the end of the input.
 *
 * `trunc`, when given, is set if the line did not fit -- never silently cut. */
bool dirfmt_line(dirfmt_reader_t *r, char *buf, size_t max, bool *trunc);

/* Split `[group.]NAME[;PARAM=V[;...]]:value` IN PLACE. `line` is modified.
 *
 * The group prefix is dropped: iOS writes `item1.TEL` and puts the human label
 * in a matching `item1.X-ABLabel`, and a group prefix must not stop a TEL being
 * a TEL. `params` points at the parameter text (empty string when there are
 * none), `value` at everything past the first colon.
 *
 * Returns false when there is no colon, which is not a line. */
bool dirfmt_split(char *line, char **name, char **params, char **value);

/* Case-insensitive whole-string compare, for property names. */
bool dirfmt_ieq(const char *a, const char *b);

/* Case-insensitive substring test, for parameter text. */
bool dirfmt_ihas(const char *hay, const char *needle);

/* Decode a value in place, per its parameters. Both shrink, never grow. */
void dirfmt_decode_qp(char *s);
void dirfmt_decode_b64(char *s);

/* Undo the value escapes: \n is a newline, \, \; \\ are themselves. In place. */
void dirfmt_unescape(char *s);

/* The `idx`th component of a value split on UNescaped semicolons -- the
 * structure inside N, ADR and ORG. Unescaped on the way out. */
void dirfmt_component(const char *value, int idx, char *out, size_t max);

/* Append `s` to `out` with the escapes a value needs, so a semicolon inside a
 * component does not read as a separator. Returns false if it did not fit. */
bool dirfmt_escape(const char *s, char *out, size_t max);

#ifdef __cplusplus
}
#endif

#endif
