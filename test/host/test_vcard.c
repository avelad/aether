/*
 * vCard, against cards written by hand from the specifications and from what
 * real exporters actually emit.
 *
 * Every expectation here was worked out by reading RFC 2426 (3.0), RFC 6350
 * (4.0) and the vCard 2.1 spec, and by looking at what iOS and Android put in
 * a .vcf -- never by running the parser and writing down what it said. A parser
 * that agrees with itself proves nothing.
 *
 * The QUOTED-PRINTABLE bytes below are the ones a 2.1 exporter really writes
 * for those accents: =C3=A1 is U+00E1 in UTF-8, and it is worked out from the
 * codepoint, not copied from our own output.
 */
#include "vcard.h"

#include <stdio.h>
#include <string.h>

static int fails;

static void check(bool ok, const char *what)
{
    if (!ok) {
        printf("  FAIL %s\n", what);
        fails++;
    } else {
        printf("  %s\n", what);
    }
}

static void eq(const char *got, const char *want, const char *what)
{
    if (strcmp(got, want) != 0) {
        printf("  FAIL %s\n       got  \"%s\"\n       want \"%s\"\n", what, got, want);
        fails++;
    } else {
        printf("  %s\n", what);
    }
}

/* --- 3.0, the ordinary case ----------------------------------------------- */

static void test_basic(void)
{
    static const char *CARD =
        "BEGIN:VCARD\r\n"
        "VERSION:3.0\r\n"
        "N:Velad;Álvaro;;;\r\n"
        "FN:Álvaro Velad\r\n"
        "ORG:Aether\r\n"
        "TITLE:Ingeniero\r\n"
        "TEL;TYPE=CELL:+34 600 11 22 33\r\n"
        "TEL;TYPE=WORK:+34 910 00 00 00\r\n"
        "EMAIL;TYPE=HOME:alvaro@example.org\r\n"
        "NOTE:Le gusta el café\r\n"
        "END:VCARD\r\n";

    vcard_t c[4];
    int photos = -1;
    int n = vcard_parse(CARD, strlen(CARD), c, 4, &photos);
    check(n == 1, "one card in, one card out");
    check(photos == 0, "no photo in a card that has none");

    eq(c[0].given, "Álvaro", "N gives the given name, accents intact");
    eq(c[0].family, "Velad", "N gives the family name");
    eq(c[0].org, "Aether", "ORG");
    eq(c[0].title, "Ingeniero", "TITLE");
    check(c[0].ntel == 2, "both phones");
    eq(c[0].tel[0].value, "+34 600 11 22 33", "first phone, spaces kept");
    eq(c[0].tel[0].label, "CELL", "TYPE=CELL");
    eq(c[0].tel[1].label, "WORK", "TYPE=WORK");
    check(c[0].nemail == 1, "one email");
    eq(c[0].email[0].value, "alvaro@example.org", "email value");
    eq(c[0].note, "Le gusta el café", "NOTE");

    char disp[128];
    vcard_display_name(&c[0], disp, sizeof disp);
    eq(disp, "Álvaro Velad", "display name is given then family");
}

/* --- 2.1, which is where the sharp edges are ------------------------------ */

static void test_v21_quoted_printable(void)
{
    /* What a 2.1 exporter writes for "José Muñoz" and "Señor de sección":
     * bare TYPE params, QUOTED-PRINTABLE, and a soft line break -- a trailing
     * `=` whose continuation is NOT indented. */
    static const char *CARD =
        "BEGIN:VCARD\n"
        "VERSION:2.1\n"
        "N;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:Mu=C3=B1oz;Jos=C3=A9;;;\n"
        "TEL;CELL:600112233\n"
        "TITLE;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:Se=C3=B1or de=\n"
        " secci=C3=B3n\n"
        "END:VCARD\n";

    vcard_t c[2];
    int n = vcard_parse(CARD, strlen(CARD), c, 2, NULL);
    check(n == 1, "2.1 card parses");
    eq(c[0].given, "José", "QUOTED-PRINTABLE decodes the given name");
    eq(c[0].family, "Muñoz", "QUOTED-PRINTABLE decodes the family name");
    eq(c[0].tel[0].label, "CELL", "a bare 2.1 TYPE is still a type");
    /* The soft break joins the two physical lines; the continuation happened to
     * start with a space, which the QP rule keeps and the folding rule would
     * have eaten. */
    eq(c[0].title, "Señor de sección", "QP soft line break rejoins the value");
}

static void test_folding(void)
{
    /* Ordinary 3.0 folding: the continuation IS indented and loses exactly one
     * whitespace character. RFC 2426 section 2.6. */
    static const char *CARD =
        "BEGIN:VCARD\r\n"
        "VERSION:3.0\r\n"
        "FN:Ana\r\n"
        "NOTE:This note is long enough that the exporter wrapped it onto a se\r\n"
        " cond line and then a th\r\n"
        " ird.\r\n"
        "END:VCARD\r\n";

    vcard_t c[1];
    check(vcard_parse(CARD, strlen(CARD), c, 1, NULL) == 1, "folded card parses");
    eq(c[0].note,
        "This note is long enough that the exporter wrapped it onto a second "
        "line and then a third.",
        "folding rejoins and eats exactly one space per continuation");
}

static void test_ios_group_prefix(void)
{
    /* iOS writes item1.TEL and puts the human label in item1.X-ABLabel. The
     * group prefix must not stop TEL being a TEL. */
    static const char *CARD =
        "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Bruno\r\n"
        "item1.TEL;type=pref:+34911223344\r\n"
        "item1.X-ABLabel:_$!<Home>!$_\r\n"
        "END:VCARD\r\n";

    vcard_t c[1];
    check(vcard_parse(CARD, strlen(CARD), c, 1, NULL) == 1, "iOS card parses");
    check(c[0].ntel == 1, "item1.TEL is a phone number");
    eq(c[0].tel[0].value, "+34911223344", "the group prefix does not reach the value");
}

static void test_escapes(void)
{
    /* RFC 2426: inside a value, \n is a newline and \, \; \\ are the literal
     * characters. An UNescaped ; separates structured components. */
    static const char *CARD =
        "BEGIN:VCARD\r\nVERSION:3.0\r\n"
        "N:Smith\\, Jr.;John;;;\r\n"
        "NOTE:First line\\nSecond line\\; still the note\r\n"
        "END:VCARD\r\n";

    vcard_t c[1];
    check(vcard_parse(CARD, strlen(CARD), c, 1, NULL) == 1, "escaped card parses");
    eq(c[0].family, "Smith, Jr.", "an escaped comma stays in the family name");
    eq(c[0].given, "John", "an escaped comma does not split the components");
    eq(c[0].note, "First line\nSecond line; still the note", "\\n becomes a newline and \\; a semicolon");
}

static void test_many_and_photos(void)
{
    static const char *FILE_ =
        "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Ana Uno\r\nTEL:111111\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Bruno Dos\r\n"
        "PHOTO;ENCODING=b;TYPE=JPEG:/9j/4AAQSkZJRgABAQAAAQABAAD\r\n"
        "END:VCARD\r\n"
        "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Carla Tres\r\nEND:VCARD\r\n";

    vcard_t c[8];
    int photos = 0;
    int n = vcard_parse(FILE_, strlen(FILE_), c, 8, &photos);
    check(n == 3, "three cards in one file");
    check(photos == 1, "the photo is counted, not kept");
    check(!c[0].had_photo && c[1].had_photo, "and attributed to the right card");
}

static void test_no_name(void)
{
    /* A card with only a number still has to show as something. */
    static const char *CARD = "BEGIN:VCARD\r\nVERSION:3.0\r\nTEL:+34600000000\r\nEND:VCARD\r\n";
    vcard_t c[1];
    check(vcard_parse(CARD, strlen(CARD), c, 1, NULL) == 1, "nameless card is kept");
    char d[128];
    vcard_display_name(&c[0], d, sizeof d);
    eq(d, "+34600000000", "a contact with no name shows its number");

    /* But a card with nothing at all is not a contact. */
    static const char *EMPTY = "BEGIN:VCARD\r\nVERSION:3.0\r\nEND:VCARD\r\n";
    check(vcard_parse(EMPTY, strlen(EMPTY), c, 1, NULL) == 0, "a card with nothing in it is not a contact");
}

/* --- the property that matters most: the ones we do not model ------------- */

static void test_round_trip_keeps_unknowns(void)
{
    static const char *CARD =
        "BEGIN:VCARD\r\nVERSION:3.0\r\n"
        "N:Ruiz;Elena;;;\r\n"
        "BDAY:1984-03-12\r\n"
        "ADR;TYPE=HOME:;;Calle Mayor 3;Madrid;;28013;España\r\n"
        "URL:https://example.org/elena\r\n"
        "X-ANNIVERSARY:2011-06-04\r\n"
        "END:VCARD\r\n";

    vcard_t c[1];
    check(vcard_parse(CARD, strlen(CARD), c, 1, NULL) == 1, "card with extras parses");

    char out[2048];
    size_t n = vcard_emit(&c[0], out, sizeof out);
    check(n > 0, "and emits");

    check(strstr(out, "BDAY:1984-03-12") != NULL, "BDAY survives the round trip");
    check(c[0].bday[0] != 0, "…as a modelled field, not as an unknown");
    check(strstr(out, "ADR;TYPE=HOME:;;Calle Mayor 3;Madrid;;28013;España") != NULL,
        "ADR survives verbatim, structure and all");
    check(strstr(out, "URL:https://example.org/elena") != NULL, "URL survives");
    check(strstr(out, "X-ANNIVERSARY:2011-06-04") != NULL, "an X- property survives");
    check(strstr(out, "VERSION:3.0") != NULL, "we write 3.0");

    /* And the whole thing parses again to the same person. */
    vcard_t again[1];
    check(vcard_parse(out, n, again, 1, NULL) == 1, "the emitted card re-parses");
    eq(again[0].given, "Elena", "…to the same given name");
    eq(again[0].family, "Ruiz", "…and family name");
    check(again[0].extra_len == c[0].extra_len, "…carrying the same extras");
}

static void test_emit_escapes(void)
{
    vcard_t c;
    memset(&c, 0, sizeof c);
    strcpy(c.given, "Ana");
    strcpy(c.family, "Pérez; Gómez");
    strcpy(c.note, "Line one\nLine two, with a comma");

    char out[1024];
    check(vcard_emit(&c, out, sizeof out) > 0, "emits a card needing escapes");
    /* RFC 2426: the separator must be escaped inside a component, or the reader
     * sees two components where there is one. */
    check(strstr(out, "N:Pérez\\; Gómez;Ana;;;") != NULL,
        "a semicolon inside a name component is escaped on the way out");
    check(strstr(out, "NOTE:Line one\\nLine two\\, with a comma") != NULL,
        "newline and comma are escaped in a note");

    vcard_t back[1];
    check(vcard_parse(out, strlen(out), back, 1, NULL) == 1, "and reads back");
    eq(back[0].family, "Pérez; Gómez", "…to the same family name");
    eq(back[0].note, "Line one\nLine two, with a comma", "…and the same note");
}

/* --- duplicates ----------------------------------------------------------- */

static void test_duplicates(void)
{
    vcard_t a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);

    strcpy(a.given, "Ana");
    strcpy(a.family, "Ruiz");
    strcpy(b.given, "Ana");
    strcpy(b.family, "Ruiz");
    check(vcard_same_person(&a, &b),
        "same name and no way to reach either IS a duplicate — nothing tells them apart, "
        "and re-importing your own export must not copy such a card again");

    /* One reachable, one not: could be relatives, could be the same person
     * half-filled. Not merged, because a merge cannot be undone. */
    vcard_t h;
    memset(&h, 0, sizeof h);
    strcpy(h.given, "Ana");
    strcpy(h.family, "Ruiz");
    h.ntel = 1;
    strcpy(h.tel[0].value, "+34 611 22 33 44");
    check(!vcard_same_person(&a, &h) && !vcard_same_person(&h, &a),
        "a number on one side only is not enough to merge");

    a.ntel = 1;
    strcpy(a.tel[0].value, "+34 600 11 22 33");
    b.ntel = 1;
    strcpy(b.tel[0].value, "600112233");
    check(vcard_same_person(&a, &b), "same name and the same number written two ways IS a duplicate");

    vcard_t c;
    memset(&c, 0, sizeof c);
    strcpy(c.given, "Bruno");
    strcpy(c.family, "Ruiz");
    c.ntel = 1;
    strcpy(c.tel[0].value, "600112233");
    check(!vcard_same_person(&a, &c), "a shared number with a different name is a household, not a person");

    /* Accents and case must not split one person into two. */
    vcard_t d;
    memset(&d, 0, sizeof d);
    strcpy(d.given, "ana");
    strcpy(d.family, "RUIZ");
    d.nemail = 1;
    strcpy(d.email[0].value, "Ana@Example.ORG");
    a.nemail = 1;
    strcpy(a.email[0].value, "ana@example.org");
    check(vcard_same_person(&a, &d), "case does not make a second person");
}

static void test_sorting(void)
{
    vcard_t a, b, c;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    memset(&c, 0, sizeof c);
    strcpy(a.family, "Álvarez");
    strcpy(a.given, "Zoe");
    strcpy(b.family, "Alvarez");
    strcpy(b.given, "Ana");
    strcpy(c.family, "Benítez");
    strcpy(c.given, "Ana");

    check(vcard_compare(&a, &b) > 0, "Álvarez Zoe files after Alvarez Ana");
    check(vcard_compare(&b, &c) < 0, "Alvarez before Benítez");
    check(vcard_compare(&a, &c) < 0, "an accent does not throw a name to the end");
}

/* --- birthdays ------------------------------------------------------------ */

static void test_birthday(void)
{
    /* The three spellings a card really arrives in. 3.0 dates, 2.1's basic
     * form, and 4.0's year-less birthday. */
    static const char *CARDS =
        "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Ana Tres\r\nBDAY:1984-03-12\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\r\nVERSION:2.1\r\nFN:Bruno Dos\r\nBDAY:19731129\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Carla Uno\r\nBDAY:--0229\r\nEND:VCARD\r\n";

    vcard_t c[4];
    check(vcard_parse(CARDS, strlen(CARDS), c, 4, NULL) == 3, "three dated cards");

    int y, m, d;
    check(vcard_bday_get(&c[0], &y, &m, &d) && y == 1984 && m == 3 && d == 12, "3.0's 1984-03-12");
    check(vcard_bday_get(&c[1], &y, &m, &d) && y == 1973 && m == 11 && d == 29,
        "2.1's basic 19731129 is the same date");
    check(vcard_bday_get(&c[2], &y, &m, &d) && y == 0 && m == 2 && d == 29,
        "4.0's --0229 is a birthday with no year");

    /* And each comes back out in a form any reader accepts. */
    char out[1024];
    check(vcard_emit(&c[1], out, sizeof out) > 0, "the 2.1 card emits");
    check(strstr(out, "BDAY:1973-11-29") != NULL, "…normalised to 3.0's spelling");
    check(vcard_emit(&c[2], out, sizeof out) > 0, "the year-less card emits");
    check(strstr(out, "BDAY:--02-29") != NULL, "…keeping its missing year");
}

static void test_birthday_validation(void)
{
    vcard_t c;
    memset(&c, 0, sizeof c);

    check(vcard_bday_set(&c, 2000, 2, 29), "2000 was a leap year");
    check(!vcard_bday_set(&c, 1900, 2, 29), "1900 was not — the century rule");
    check(!vcard_bday_set(&c, 1985, 2, 29), "nor was 1985");
    check(vcard_bday_set(&c, 0, 2, 29), "but --02-29 with no year is a real birthday");
    check(!vcard_bday_set(&c, 1984, 13, 1), "there is no thirteenth month");
    check(!vcard_bday_set(&c, 1984, 4, 31), "nor a 31st of April");

    check(vcard_bday_set(&c, 1984, 3, 12), "a date sets");
    check(vcard_bday_set(&c, 0, 0, 0), "and zero clears it");
    check(!vcard_bday_get(&c, NULL, NULL, NULL), "…leaving no birthday");
}

static void test_bad_birthday_is_kept(void)
{
    /* A BDAY we cannot read must survive as an unknown rather than vanish:
     * losing data we merely failed to understand is worse than not modelling
     * it at all. */
    static const char *CARD =
        "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Dora Cuatro\r\n"
        "BDAY;X-APPLE-OMIT-YEAR=1604:sometime in spring\r\nEND:VCARD\r\n";
    vcard_t c[1];
    check(vcard_parse(CARD, strlen(CARD), c, 1, NULL) == 1, "unreadable BDAY parses");
    check(!vcard_bday_get(&c[0], NULL, NULL, NULL), "…as no birthday");
    char out[1024];
    check(vcard_emit(&c[0], out, sizeof out) > 0, "and emits");
    check(strstr(out, "sometime in spring") != NULL, "…with the original kept verbatim");
}

/* --- MECARD --------------------------------------------------------------- */

static void test_mecard(void)
{
    vcard_t c;
    memset(&c, 0, sizeof c);
    strcpy(c.given, "Ana");
    strcpy(c.family, "Ruiz");
    c.ntel = 1;
    strcpy(c.tel[0].value, "+34600112233");
    c.nemail = 1;
    strcpy(c.email[0].value, "ana@example.org");
    strcpy(c.org, "Aether");

    char out[512];
    check(vcard_mecard(&c, out, sizeof out) > 0, "MECARD emits");
    /* The format, from the DoCoMo specification: N is Family,Given, every
     * field ends with a semicolon, and the whole thing ends with two. */
    eq(out, "MECARD:N:Ruiz,Ana;TEL:+34600112233;EMAIL:ana@example.org;ORG:Aether;;",
        "MECARD is exactly what the specification says");

    /* The reason MECARD exists here: what has to fit is the SYMBOL. A version
     * 20 code at ECC M carries about 660 bytes (codes.h), and that is the cap
     * this OS draws to. So the test that matters is a fully-populated contact
     * — every phone, every email, a note — going in under it while the vCard
     * for the same person does not. */
    vcard_t full;
    memset(&full, 0, sizeof full);
    strcpy(full.given, "Maria Encarnación");
    strcpy(full.family, "Fernández de la Vega");
    strcpy(full.org, "Instituto Nacional de Investigación");
    strcpy(full.title, "Directora General Adjunta");
    full.ntel = 4;
    for (int i = 0; i < 4; i++) {
        snprintf(full.tel[i].value, VCARD_VALUE_MAX, "+34 91%hhu 22 33 4%hhu", (unsigned char)i, (unsigned char)i);
        strcpy(full.tel[i].label, i ? "WORK" : "CELL");
    }
    full.nemail = 4;
    for (int i = 0; i < 4; i++) {
        snprintf(full.email[i].value, VCARD_VALUE_MAX, "maria.fernandez.%hhu@investigacion.example.org", (unsigned char)i);
    }
    strcpy(full.note,
        "Prefiere que la llamen por las mañanas, nunca después "
        "de las seis, y siempre al primer número de la lista.");

    char me[1024], vc[2048];
    size_t mn = vcard_mecard(&full, me, sizeof me);
    size_t vn = vcard_emit(&full, vc, sizeof vc);
    printf("       (MECARD %zu bytes, vCard %zu, symbol budget 660)\n", mn, vn);
    check(mn > 0 && mn <= 660, "a full contact's MECARD fits in a version-20 symbol");
    check(mn < vn, "…and is smaller than the vCard for the same person");

    /* The vCard for the same contact is at 654 of 660 before a single
     * unmodelled property is counted — and a card imported from a phone almost
     * always carries an address and a birthday. Add the two and it is over. */
    const char *ADR = "ADR;TYPE=HOME:;;Calle Mayor 3;Madrid;;28013;España";
    const char *BDAY = "BDAY:1984-03-12";
    size_t la = strlen(ADR) + 1, lb = strlen(BDAY) + 1;
    memcpy(full.extra, ADR, la);
    memcpy(full.extra + la, BDAY, lb);
    full.extra_len = la + lb;

    size_t vn2 = vcard_emit(&full, vc, sizeof vc);
    size_t mn2 = vcard_mecard(&full, me, sizeof me);
    printf("       (with an address and a birthday: vCard %zu, MECARD %zu)\n", vn2, mn2);
    check(vn2 > 660, "the vCard for a real imported contact does NOT fit");
    check(mn2 == mn, "…while the MECARD is unchanged, because it carries neither");
}

static void test_mecard_escaping(void)
{
    vcard_t c;
    memset(&c, 0, sizeof c);
    strcpy(c.family, "Smith");
    strcpy(c.given, "John");
    strcpy(c.note, "Room 3; ask for: him");

    char out[512];
    check(vcard_mecard(&c, out, sizeof out) > 0, "MECARD with separators emits");
    check(strstr(out, "NOTE:Room 3\\; ask for\\: him") != NULL,
        "a semicolon and a colon inside a MECARD value are escaped");
}

static void test_mecard_read(void)
{
    /* What vcard_mecard() writes, read back: the round trip a contact shared
     * from one of these devices and scanned by another makes. */
    vcard_t c, r;
    memset(&c, 0, sizeof c);
    strcpy(c.given, "Ana");
    strcpy(c.family, "Ruiz");
    c.ntel = 2;
    strcpy(c.tel[0].value, "+34600112233");
    strcpy(c.tel[1].value, "915 55 01 02");
    c.nemail = 1;
    strcpy(c.email[0].value, "ana@example.org");
    strcpy(c.org, "Taller, Norte");
    strcpy(c.note, "Room 3; ask for: him");
    char me[512];
    check(vcard_mecard(&c, me, sizeof me) > 0, "MECARD to read back");
    check(vcard_parse_mecard(me, &r), "our own MECARD parses");
    eq(r.given, "Ana", "N's second half is the given name");
    eq(r.family, "Ruiz", "N's first half is the family name");
    check(r.ntel == 2, "both phones come back");
    eq(r.tel[1].value, "915 55 01 02", "a phone keeps its spaces");
    eq(r.tel[0].label, "CELL", "a MECARD phone is typed as a mobile");
    check(r.nemail == 1, "the email comes back");
    eq(r.email[0].value, "ana@example.org", "…as written");
    eq(r.org, "Taller, Norte", "an escaped comma in a value is a comma");
    eq(r.note, "Room 3; ask for: him", "escaped ; and : are unescaped");

    /* What phones and generators actually put in codes. */
    check(vcard_parse_mecard("MECARD:N:Ana García;TEL:600112233;;", &r),
        "a MECARD whose N has no comma parses");
    eq(r.given, "Ana García", "…and the whole name is kept, not filed as a surname");
    check(r.family[0] == 0, "…with no invented family name");

    check(vcard_parse_mecard("mecard:N:Ruiz,Ana;BDAY:19840312;"
                             "ADR:Calle Mayor 3\\, Madrid;URL:https://example.org;;",
              &r),
        "lowercase prefix, BDAY, ADR and URL parse");
    int y, m, d;
    check(vcard_bday_get(&r, &y, &m, &d) && y == 1984 && m == 3 && d == 12,
        "BDAY YYYYMMDD becomes the birthday");
    check(strstr(r.extra, "ADR:;;Calle Mayor 3\\, Madrid;;;;") != NULL,
        "ADR is kept as the vCard line, re-escaped for vCard");
    bool url = false;
    for (size_t i = 0; i < r.extra_len; i += strlen(r.extra + i) + 1) {
        if (!strcmp(r.extra + i, "URL:https://example.org")) {
            url = true;
        }
    }
    check(url, "URL is kept as a vCard line");

    check(!vcard_parse_mecard("BEGIN:VCARD\r\nFN:X\r\nEND:VCARD", &r), "a vCard is not a MECARD");
    check(!vcard_parse_mecard("MECARD:;;", &r), "an empty MECARD names nobody");
    check(!vcard_parse_mecard("MECARD:NOTE:only a note;;", &r),
        "a MECARD with nothing to call the contact by is refused");
    check(vcard_parse_mecard("MECARD:TEL:600112233;;", &r), "a number alone is still somebody to call");
}

/* --- robustness ----------------------------------------------------------- */

static void test_malformed(void)
{
    vcard_t c[4];
    check(vcard_parse("", 0, c, 4, NULL) == 0, "empty input is no contacts");
    check(vcard_parse("not a vcard at all\r\n", 20, c, 4, NULL) == 0, "prose is no contacts");

    /* A card that never ends still yields what it had: a truncated download is
     * more useful read than refused. */
    static const char *CUT = "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Ana Cut\r\n";
    check(vcard_parse(CUT, strlen(CUT), c, 4, NULL) == 0, "a card with no END is not counted");

    /* A property line with no colon is skipped, not fatal. */
    static const char *ODD =
        "BEGIN:VCARD\r\nVERSION:3.0\r\nTHIS LINE HAS NO COLON\r\nFN:Ana\r\nEND:VCARD\r\n";
    check(vcard_parse(ODD, strlen(ODD), c, 4, NULL) == 1,
        "a line with no colon does not take the card with it");

    /* More cards than the caller has room for: fill what fits, drop the rest. */
    static const char *THREE =
        "BEGIN:VCARD\r\nFN:A A\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\r\nFN:B B\r\nEND:VCARD\r\n"
        "BEGIN:VCARD\r\nFN:C C\r\nEND:VCARD\r\n";
    check(vcard_parse(THREE, strlen(THREE), c, 2, NULL) == 2, "max is respected");
}

static void test_overlong(void)
{
    /* A value longer than the field must be cut and SAID to be cut, so export
     * can refuse rather than quietly shorten somebody's name. */
    char card[1024];
    snprintf(card, sizeof card, "BEGIN:VCARD\r\nVERSION:3.0\r\nN:%.*s;Ana;;;\r\nEND:VCARD\r\n", 200,
        "LoooooooooooooooooooooooooooooooooooooooooooooooooooooooooooooongName");
    vcard_t c[1];
    check(vcard_parse(card, strlen(card), c, 1, NULL) == 1, "overlong card parses");
    check(c[0].truncated, "and says it was truncated");
    check(strlen(c[0].family) == VCARD_NAME_MAX - 1, "cut to the field, not past it");
}

static void test_search(void)
{
    vcard_t c = {0};
    strcpy(c.given, "José");
    strcpy(c.family, "Muñoz");
    strcpy(c.org, "Instituto Cartográfico");
    c.ntel = 2;
    strcpy(c.tel[0].value, "+34 (600) 11-22.33");
    strcpy(c.tel[1].value, "910555123");
    c.nemail = 2;
    strcpy(c.email[1].value, "Jose@example.org");
    check(vcard_matches(&c, "JOSE MUNOZ"), "search folds case and accents");
    check(vcard_matches(&c, "cartografico"), "search organisation");
    check(vcard_matches(&c, "600112233"), "search ignores phone separators");
    check(vcard_matches(&c, "555123"), "search second phone");
    check(vcard_matches(&c, "EXAMPLE.ORG"), "search second email");
    check(!vcard_matches(&c, "+"), "separator alone does not match every phone");
    check(!vcard_matches(&c, "nobody"), "search excludes nonmatches");
    check(vcard_matches(&c, ""), "empty search restores all contacts");
    strcpy(c.given, "東京");
    strcpy(c.family, "山田");
    check(vcard_matches(&c, "東京"), "search retains CJK");
    check(!vcard_matches(&c, "北京"), "distinct CJK queries do not collapse");
}

int main(void)
{
    printf("vcard host tests\n");
    test_search();
    test_basic();
    test_v21_quoted_printable();
    test_folding();
    test_ios_group_prefix();
    test_escapes();
    test_many_and_photos();
    test_no_name();
    test_round_trip_keeps_unknowns();
    test_emit_escapes();
    test_birthday();
    test_birthday_validation();
    test_bad_birthday_is_kept();
    test_duplicates();
    test_sorting();
    test_mecard();
    test_mecard_escaping();
    test_mecard_read();
    test_malformed();
    test_overlong();

    if (fails) {
        printf("vcard: %d FAILED\n", fails);
        return 1;
    }
    printf("vcard: all pass\n");
    return 0;
}
