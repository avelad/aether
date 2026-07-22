/* Host test for the UTF-8 index helpers: no hardware, no ESP-IDF, no LVGL.
 *
 * This is the class of bug that only shows up for users who type accents — so
 * every case below mixes them in deliberately. Build+run with test/host/run.sh. */
#include <stdio.h>
#include <string.h>

#include "os_text.h"

static int fails;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("  FAIL: %s\n", msg); fails++; } \
} while (0)

static void eqs(const char *got, const char *want, const char *msg)
{
    if (strcmp(got, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, got, want);
        fails++;
    }
}

/* "añb" is 4 bytes for 3 characters: ñ is two. */
static const char *MIXED = "a\xC3\xB1" "b";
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
    eqs(s, "\xC3\xB1" "b", "removing the first character");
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
    eqs(cut, "le\xC3\xB1" "a", "cut lifts the accented word intact");
    os_text_remove(note, from, to);
    eqs(note, "Comprar  y açúcar", "…and leaves the rest undamaged");
}

int main(void)
{
    test_count();
    test_offset();
    test_slice();
    test_remove();

    if (fails) { printf("\n%d os_text test(s) failed.\n", fails); return 1; }
    printf("\nAll os_text tests passed.\n");
    return 0;
}
