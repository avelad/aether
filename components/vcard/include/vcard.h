/*
 * vcard — the address-book format, ours rather than vendored.
 *
 * The stored file IS a .vcf. Not a private format with an importer bolted on:
 * import appends, export copies, and properties this build does not model
 * survive a round trip because they are never discarded in the first place.
 * Somebody's BDAY, ADR or X-ANNIVERSARY comes back out exactly as it went in.
 *
 * Reads 2.1, 3.0 and 4.0, because a card comes from whatever exported it and
 * the version line is the least of the differences. Writes 3.0 in UTF-8, which
 * both iOS and Android accept.
 *
 * Nothing here talks to LVGL, the filesystem or the board: text in, structs
 * out. The app owns the screens and the storage.
 */
#ifndef VCARD_H
#define VCARD_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sized for a handheld, not for a mail server. 200 contacts at these limits is
 * about 360 KB, which is PSRAM on the device and nothing at all on the host. */
#define VCARD_NAME_MAX   48
#define VCARD_VALUE_MAX  48
#define VCARD_LABEL_MAX  16
#define VCARD_NOTE_MAX  192
#define VCARD_TEL_MAX     4
#define VCARD_EMAIL_MAX   4
/* Whatever we do not model, verbatim. Overflow is not silent: `truncated` says
 * the card carried more than fitted, so export can refuse rather than lie. */
#define VCARD_EXTRA_MAX 512

typedef struct {
    char label[VCARD_LABEL_MAX];   /* the raw TYPE — CELL, HOME, WORK … */
    char value[VCARD_VALUE_MAX];
} vcard_field_t;

typedef struct {
    char given[VCARD_NAME_MAX];
    char family[VCARD_NAME_MAX];
    char org[VCARD_NAME_MAX];
    char title[VCARD_NAME_MAX];

    vcard_field_t tel[VCARD_TEL_MAX];
    int           ntel;
    vcard_field_t email[VCARD_EMAIL_MAX];
    int           nemail;

    char note[VCARD_NOTE_MAX];

    /* Birthday, normalised to "YYYY-MM-DD" — or "--MM-DD" when the card gives a
     * day and month with no year, which vCard 4.0 allows and which is how most
     * people actually record one. Empty when there is none. */
    char bday[12];

    /* Unmodelled properties, as complete logical lines, each NUL-terminated,
     * one after another. Re-emitted untouched. */
    char   extra[VCARD_EXTRA_MAX];
    size_t extra_len;

    bool had_photo;    /* dropped on purpose; counted so the summary can say */
    bool truncated;    /* something did not fit and was cut */
} vcard_t;

/* Parse every card in `text`. Returns how many were filled in, up to `max`.
 *
 * `photos`, when given, counts the cards that carried a PHOTO — they are always
 * discarded (200 contacts of photos would want 40 MB against an 832 KiB
 * partition) and the import summary says how many, so it is not a silent loss.
 */
int vcard_parse(const char *text, size_t len, vcard_t *out, int max, int *photos);

/* One card as vCard 3.0, NUL-terminated. Returns the length written, or 0 if it
 * did not fit. */
size_t vcard_emit(const vcard_t *c, char *out, size_t max);

/* Every card, back to back — the whole file. Same return rule. */
size_t vcard_emit_all(const vcard_t *v, int n, char *out, size_t max);

/* MECARD, for putting a contact in a symbol. Deliberately not vCard: MECARD was
 * designed to fit in one, and a 3.0 card with a few fields runs past the
 * version-20 cap on its own. */
size_t vcard_mecard(const vcard_t *c, char *out, size_t max);

/* The other direction: one MECARD, as a phone or this device's own Share put it
 * in a code. N is Family,Given; a name with no comma is taken whole. TEL is
 * typed CELL, since MECARD carries no type; BDAY becomes the birthday; ADR, URL
 * and NICKNAME are kept as the vCard lines they would have been. False when the
 * text is not a MECARD or leaves nothing to call the contact by. */
bool vcard_parse_mecard(const char *text, vcard_t *out);

/* "Given Family", or whichever half exists, or the organisation, or the first
 * phone or email — a contact always has to show as something. */
void vcard_display_name(const vcard_t *c, char *out, size_t max);

/* The same person? Same display name AND a shared phone or email. Name alone
 * merges relatives, and a shared number alone merges a household. */
bool vcard_same_person(const vcard_t *a, const vcard_t *b);

/* Substring search by display name, organisation, all phones and emails.
 * Latin-1 accents/case are folded; phone separators are ignored. */
bool vcard_matches(const vcard_t *c, const char *query);

/* Sort key comparison: family name, then given, case-insensitively and
 * accent-blind enough that Álvarez files under A. */
int vcard_compare(const vcard_t *a, const vcard_t *b);

/* Split a stored birthday into its parts. `year` comes back 0 for a birthday
 * recorded without one. Returns false when there is no birthday, in which case
 * the outputs are zeroed. */
bool vcard_bday_get(const vcard_t *c, int *year, int *month, int *day);

/* Store one. `year` 0 records a day and month with no year; month or day 0
 * clears the birthday altogether. Rejects impossible dates rather than storing
 * something no reader will accept. */
bool vcard_bday_set(vcard_t *c, int year, int month, int day);

/* The vCard TYPE values this build offers for a phone or an email, as a
 * NULL-terminated list. The app shows them translated and stores what is here,
 * so the file stays a file anyone else can read. */
extern const char *const VCARD_TEL_TYPES[];
extern const char *const VCARD_EMAIL_TYPES[];

#ifdef __cplusplus
}
#endif

#endif
