/* os_appload's manifest.json reader. Expectations are written out by hand from
 * the format in docs/apps/EXTERNAL-APPS.md, not taken from the parser. */
#include <stdio.h>
#include <string.h>

#include "appload_private.h"

static int s_fail;

static void check(const char *what, int ok)
{
    printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    s_fail += !ok;
}

static int parses(const char *json, appload_manifest_t *m)
{
    char err[96];
    const int ok = appload_manifest_parse(json, m, err, sizeof err);
    if (!ok) {
        printf("       (%s)\n", err);
    }
    return ok;
}

int main(void)
{
    appload_manifest_t m;

    check("full manifest", parses("{\n"
                                  "  \"id\": \"walkie\", \"version\": \"1.4.0\", \"api\": \"1.2\",\n"
                                  "  \"name\": {\"en\": \"Walkie\", \"es\": \"Walkie \\u00e1\", \"xx\": \"?\"},\n"
                                  "  \"description\": \"Talk on PMR446.\",\n"
                                  "  \"color\": \"#8957E5\",\n"
                                  "  \"future\": {\"nested\": [1, 2.5, true, null, {\"a\": \"}\"}]},\n"
                                  "  \"requires\": [\"lr2021\", \"mic\"]\n"
                                  "}\n",
                                  &m));
    check("id", !strcmp(m.id, "walkie"));
    check("version", !strcmp(m.version, "1.4.0"));
    check("api 1.2 is 0x00010002", m.api == 0x00010002u);
    check("English name", !strcmp(m.name[OS_LANG_EN], "Walkie"));
    check("\\u00e1 is UTF-8 C3 A1", !strcmp(m.name[OS_LANG_ES], "Walkie \xc3\xa1"));
    check("no French name: empty", m.name[OS_LANG_FR][0] == '\0');
    check("one description string is English", !strcmp(m.desc[OS_LANG_EN], "Talk on PMR446."));
    check("color, either case", m.color == 0x8957e5u);
    check("uses nothing unless it says so", m.uses_count == 0);
    check("two requirements", m.requires_count == 2 && !strcmp(m.requires[0], "lr2021") &&
                                  !strcmp(m.requires[1], "mic"));

    check("an unknown key longer than any known one is skipped",
          parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":\"A\",\"a_very_long_key_nobody_knows_yet\":\"x\"}", &m));
    check("a surrogate pair is one 4-byte character",
          parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":\"\\ud83d\\ude00\"}", &m) &&
              !strcmp(m.name[OS_LANG_EN], "\xf0\x9f\x98\x80"));

    check("what it uses, known here or not",
          parses("{\"id\":\"a\",\"api\":\"1.5\",\"name\":\"A\",\"uses\":[\"gps\",\"later\"]}", &m) && m.uses_count == 2 &&
              !strcmp(m.uses[0], "gps") && !strcmp(m.uses[1], "later") && m.requires_count == 0);
    check("refused: uses that is not a list",
          !parses("{\"id\":\"a\",\"api\":\"1.5\",\"name\":\"A\",\"uses\":\"gps\"}", &m));

    check("refused: no api", !parses("{\"id\":\"a\",\"name\":\"A\"}", &m));
    check("refused: api with one number", !parses("{\"id\":\"a\",\"api\":\"1\",\"name\":\"A\"}", &m));
    check("refused: api with three numbers", !parses("{\"id\":\"a\",\"api\":\"1.0.1\",\"name\":\"A\"}", &m));
    check("refused: upper-case id", !parses("{\"id\":\"Walkie\",\"api\":\"1.0\",\"name\":\"A\"}", &m));
    check("refused: id with a path", !parses("{\"id\":\"../x\",\"api\":\"1.0\",\"name\":\"A\"}", &m));
    check("refused: no English name", !parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":{\"es\":\"A\"}}", &m));
    check("refused: short color", !parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":\"A\",\"color\":\"#12345\"}", &m));
    check("refused: a name too long",
          !parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":\"0123456789012345678901234567890123\"}", &m));
    check("refused: nine requirements",
          !parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":\"A\",\"requires\":"
                  "[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\",\"i\"]}",
                  &m));
    check("refused: text after the object", !parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":\"A\"} x", &m));
    check("refused: unterminated", !parses("{\"id\":\"a\",\"api\":\"1.0\",\"name\":\"A\"", &m));
    check("refused: an array", !parses("[]", &m));

    printf(s_fail ? "appload manifest: %d FAILED\n" : "appload manifest: all passed\n", s_fail);
    return s_fail != 0;
}
