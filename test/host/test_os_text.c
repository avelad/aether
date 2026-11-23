/* Host test for the UTF-8 index helpers: no hardware, no ESP-IDF, no LVGL.
 *
 * This is the class of bug that only shows up for users who type accents — so
 * every case below mixes them in deliberately. Build+run with test/host/run.sh. */
#include <stdio.h>
#include <string.h>

#include "os_text.h"

static int fails;
#define CHECK(cond, msg)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)

static void eqs(const char *got, const char *want, const char *msg)
{
    if (strcmp(got, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, got, want);
        fails++;
    }
}

/* "añb" is 4 bytes for 3 characters: ñ is two. */
static const char *MIXED =
    "a\xC3\xB1"
    "b";
/* "áé" — two characters, four bytes, nothing ASCII at all. */
static const char *ACCENTS = "\xC3\xA1\xC3\xA9";

static void test_count(void)
{
    printf("character counting\n");
    CHECK(os_text_char_count("") == 0, "empty string");
    CHECK(os_text_char_count(NULL) == 0, "NULL behaves like empty");
    CHECK(os_text_char_count("abc") == 3, "plain ASCII");
    CHECK(os_text_char_count(MIXED) == 3, "a-enye-b is three characters, not four");
    CHECK(strlen(MIXED) == 4, "…but four bytes, which is the whole problem");
    CHECK(os_text_char_count(ACCENTS) == 2, "two accented characters");
    CHECK(os_text_char_count("€") == 1, "a three-byte character still counts as one");
}

static void test_offset(void)
{
    printf("character index to byte offset\n");
    CHECK(os_text_byte_offset("abc", 0) == 0, "first character is at byte 0");
    CHECK(os_text_byte_offset("abc", 2) == 2, "ASCII index equals byte offset");
    CHECK(os_text_byte_offset(MIXED, 1) == 1, "the enye starts at byte 1");
    CHECK(os_text_byte_offset(MIXED, 2) == 3, "the b starts at byte 3, not byte 2");
    CHECK(os_text_byte_offset(MIXED, 3) == 4, "one past the end is strlen");
    CHECK(os_text_byte_offset(MIXED, 99) == 4, "far past the end clamps to strlen");
    CHECK(os_text_byte_offset("", 5) == 0, "empty string clamps to 0");
    CHECK(os_text_byte_offset(NULL, 3) == 0, "NULL clamps to 0");
    CHECK(os_text_byte_offset(ACCENTS, 1) == 2, "second accented character starts at byte 2");
}

static void test_slice(void)
{
    printf("slicing a range\n");
    char buf[32];

    os_text_slice("hello", 1, 4, buf, sizeof buf);
    eqs(buf, "ell", "plain ASCII range");

    os_text_slice(MIXED, 1, 2, buf, sizeof buf);
    eqs(buf, "\xC3\xB1", "slicing out just the enye keeps both its bytes");

    os_text_slice(MIXED, 0, 3, buf, sizeof buf);
    eqs(buf, MIXED, "the whole string");

    os_text_slice(MIXED, 2, 1, buf, sizeof buf);
    eqs(buf, "", "an inverted range yields nothing");

    os_text_slice(MIXED, 1, 1, buf, sizeof buf);
    eqs(buf, "", "an empty range yields nothing");

    os_text_slice(MIXED, 0, 99, buf, sizeof buf);
    eqs(buf, MIXED, "an over-long range clamps to the end");

    os_text_slice(NULL, 0, 3, buf, sizeof buf);
    eqs(buf, "", "NULL input yields nothing");

    /* The nasty one: a buffer that ends mid-character must back off rather
     * than emit half an encoding. */
    char small[3];
    os_text_slice(ACCENTS, 0, 2, small, sizeof small);
    eqs(small, "\xC3\xA1", "a short buffer truncates on a character boundary");
    CHECK(strlen(small) == 2, "…and fits exactly, with no stray byte");

    char tiny[2];
    os_text_slice(ACCENTS, 0, 2, tiny, sizeof tiny);
    eqs(tiny, "", "a buffer too small for one character yields nothing, not half");

    CHECK(os_text_slice(MIXED, 0, 3, NULL, 10) == 0, "NULL output is refused");
    CHECK(os_text_slice(MIXED, 0, 3, buf, 0) == 0, "zero-length buffer is refused");
}

static void test_remove(void)
{
    printf("removing a range in place\n");
    char s[32];

    strcpy(s, "hello");
    os_text_remove(s, 1, 4);
    eqs(s, "ho", "plain ASCII removal");

    strcpy(s, MIXED);
    os_text_remove(s, 1, 2);
    eqs(s, "ab", "removing the enye takes both its bytes");
    CHECK(strlen(s) == 2, "…and the length drops by two");

    strcpy(s, MIXED);
    size_t n = os_text_remove(s, 0, 1);
    eqs(s,
        "\xC3\xB1"
        "b",
        "removing the first character");
    CHECK(n == 3, "returned length counts bytes, not characters");

    strcpy(s, MIXED);
    os_text_remove(s, 2, 3);
    eqs(s, "a\xC3\xB1", "removing the last character");

    strcpy(s, MIXED);
    os_text_remove(s, 0, 99);
    eqs(s, "", "removing everything leaves an empty string");

    strcpy(s, MIXED);
    os_text_remove(s, 2, 1);
    eqs(s, MIXED, "an inverted range changes nothing");

    strcpy(s, MIXED);
    os_text_remove(s, 1, 1);
    eqs(s, MIXED, "an empty range changes nothing");

    CHECK(os_text_remove(NULL, 0, 1) == 0, "NULL is refused");

    /* A full round trip of the operation the editor actually performs on Cut. */
    char note[64];
    strcpy(note, "Comprar leña y açúcar");
    char cut[32];
    uint32_t from = 8, to = 12;                 /* "leña" */
    os_text_slice(note, from, to, cut, sizeof cut);
    eqs(cut,
        "le\xC3\xB1"
        "a",
        "cut lifts the accented word intact");
    os_text_remove(note, from, to);
    eqs(note, "Comprar  y açúcar", "…and leaves the rest undamaged");
}

static void seq_(const char *got, const char *want, const char *msg)
{
    CHECK(strcmp(got, want) == 0, msg);
    if (strcmp(got, want) != 0) {
        printf("      got \"%s\" want \"%s\"\n", got, want);
    }
}

static void test_label(void)
{
    char out[128];

    /* The name from the card that started this: macOS wrote "Pócimas"
     * decomposed, and the lone accent drew as a box in every browser. */
    os_text_label(
        "Hechizos, Po"
        "\xCC\x81"
        "cimas Y Brujeri"
        "\xCC\x81"
        "a",
        out, sizeof out);
    seq_(out,
        "Hechizos, P\xC3\xB3"
        "cimas Y Brujer\xC3\xAD"
        "a",
        "a decomposed folder name composes");

    os_text_label(
        "Maldicio"
        "\xCC\x81"
        "n",
        out, sizeof out);
    seq_(out,
        "Maldici\xC3\xB3"
        "n",
        "and so does the one beside it");

    /* Already composed, and plain ASCII: both must survive untouched. */
    os_text_label(
        "Canci\xC3\xB3"
        "n",
        out, sizeof out);
    seq_(out,
        "Canci\xC3\xB3"
        "n",
        "an already-composed name is left alone");
    os_text_label("Braveheart", out, sizeof out);
    seq_(out, "Braveheart", "ASCII passes through");
    os_text_label("", out, sizeof out);
    seq_(out, "", "so does nothing at all");

    /* Every mark the six languages need. */
    os_text_label(
        "n"
        "\xCC\x83"
        " u"
        "\xCC\x88"
        " c"
        "\xCC\xA7"
        " e"
        "\xCC\x80"
        " a"
        "\xCC\x82"
        " a"
        "\xCC\x8A",
        out, sizeof out);
    seq_(out, "\xC3\xB1 \xC3\xBC \xC3\xA7 \xC3\xA8 \xC3\xA2 \xC3\xA5",
        "tilde, diaeresis, cedilla, grave, circumflex and ring");

    /* A mark with no base before it is not a composition, and must not be
     * eaten: it is still what the filesystem holds. */
    os_text_label(
        "\xCC\x81"
        "x",
        out, sizeof out);
    seq_(out,
        "\xCC\x81"
        "x",
        "a leading mark is passed through, not swallowed");

    /* A base whose mark has no precomposed form keeps both. */
    os_text_label(
        "q"
        "\xCC\x81",
        out, sizeof out);
    seq_(out,
        "q"
        "\xCC\x81",
        "a pair with no composed form is left as it was");

    /* The card that reported this: the accent was already DEL by the time the
     * device saw it, so the letter is unrecoverable and the box must go. */
    os_text_label(
        "Hechizos, Po\x7F"
        "cimas Y Brujeri\x7F"
        "a",
        out, sizeof out);
    seq_(out, "Hechizos, Pocimas Y Brujeria", "a control character is dropped, not drawn");

    os_text_label(
        "a\x01"
        "b\x1F"
        "c",
        out, sizeof out);
    seq_(out, "abc", "and so is any other one");

    /* A tab is a control character too, and a name holding one is a name with
     * a tab in it -- there is nothing to draw either way. */
    os_text_label("a\tb", out, sizeof out);
    seq_(out, "ab", "including a tab");

    /* Truncation must not split a character in half. */
    char small[8];
    os_text_label(
        "Maldicio"
        "\xCC\x81"
        "n",
        small, sizeof small);
    CHECK(strlen(small) <= 7, "a short buffer truncates");
    CHECK((small[strlen(small) - 1] & 0xC0) != 0x80, "and never ends mid-character");
}

static void test_sentence_case(void)
{
    /* Expected typing positions, specified independently of the helper. */
    const struct {
        const char *text;
        uint32_t cursor;
        bool upper;
    } cases[] = {
        {"", 0, true},
        {NULL, 0, true},
        {"  ¿", 3, true},
        {"Hola. ", 6, true},
        {"¿Qué? ¡", 7, true},
        {"Bien!\t", 6, true},
        {"«Hola.» ", 8, true},
        {"Hola\n  ", 7, true},
        {"Hola\r\n", 6, true},
        {"Hola\xE2\x80\xA8", 5, true},
        {"Hola.\xC2\xA0", 6, true},
        {"hola mundo", 0, true},
        {"Hola. mundo", 6, true},
        {"Hola. mundo", 8, false},
        {"Hola ", 5, false},
        {"Árbol ", 6, false},
        {"3.", 2, false},
        {"3.14", 2, false},
        {"hola.com", 5, false},
        {"Hola, ", 6, false},
        {"Hola: ", 6, false},
        {"Hola; ", 6, false},
        {"Hola... ", 8, true},
        {"Hola", 999, false},
        {"🙂 ", 2, false},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        if (os_text_sentence_start(cases[i].text, cases[i].cursor) != cases[i].upper) {
            printf("  FAIL: sentence case vector %zu\n", i);
            fails++;
        }
    }
    const char *lower[] = {"a", "z", "á", "é", "í", "ó", "ú", "ñ", "ü", "ç", "à", "ã", "ö", "œ", "ß", "A"};
    const char *upper[] = {"A", "Z", "Á", "É", "Í", "Ó", "Ú", "Ñ", "Ü", "Ç", "À", "Ã", "Ö", "Œ", "ß", "A"};
    for (size_t i = 0; i < sizeof lower / sizeof lower[0]; i++) {
        char out[5];
        CHECK(os_text_upper_letter(lower[i], out), "keyboard letter is supported");
        eqs(out, upper[i], "typed letter has the expected uppercase form");
    }
    char out[5];
    const char *literal[] = {"", "hola", "🙂", ".", " ", "1", "×", "÷"};
    for (size_t i = 0; i < sizeof literal / sizeof literal[0]; i++) {
        CHECK(!os_text_upper_letter(literal[i], out), "non-letter input is unchanged");
    }
}

int main(void)
{
    test_count();
    test_offset();
    test_slice();
    test_remove();

    test_label();
    test_sentence_case();

    if (fails) {
        printf("\n%d os_text test(s) failed.\n", fails);
        return 1;
    }
    printf("\nAll os_text tests passed.\n");
    return 0;
}
