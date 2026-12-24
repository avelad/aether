/* store_catalog: catalog.txt as tools/web/catalog.mjs writes it, read back
 * against values written out by hand. */
#include <stdio.h>
#include <string.h>

#include "store_catalog.h"

static int fails;

#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                                \
        }                                                           \
    } while (0)

static store_cat_app_t apps[8];

static store_cat_err_t parse(const char *text, store_cat_t *cat)
{
    memset(cat, 0, sizeof *cat);
    cat->apps = apps;
    cat->cap = (int)(sizeof apps / sizeof apps[0]);
    return store_cat_parse(text, strlen(text), cat);
}

static const char GOOD[] =
    "format=1\n"
    "categories=games,utilities,radio\n"
    "# a comment, and a blank line\n"
    "\n"
    "walkie.version=1.1.0\n"
    "walkie.api=1.0\n"
    "walkie.name.en=Walkie Talkie\n"
    "walkie.desc.en=Talk to PMR446 walkie-talkies.\n"
    "walkie.desc.es=Habla con walkie-talkies PMR446.\n"
    "walkie.desc.xx=a language nobody reads\n"
    "walkie.color=#31d35a\n"
    "walkie.category=radio\n"
    "walkie.requires=lr2021,audio\n"
    "walkie.uses=gps,internet\n"
    "walkie.file=apps/walkie.aeapp\n"
    "walkie.size=104130\n"
    "walkie.sha256=36b9e8075348724b768968b03bab6f453ba4d0fe7d28ce1f1e48691c74dfdfac\n"
    "walkie.icon=apps/walkie.png\n"
    "walkie.icon_size=1772\n"
    "walkie.icon_sha256=e4730e929c96e563e4a465bec07cc21062b3333b6e7b591c3c9a886be9413ec2\n"
    "walkie.future=a key from a later publisher\r\n"
    "snake.version=0.1.0\n"
    "snake.api=1.2\n"
    "snake.name=Snake\n"
    "snake.file=apps/snake.aeapp\n"
    "snake.size=444\n"
    "snake.sha256=b21bd70089e6163a8a416625a574677923d90fc29c9c82b76211e92ae6d84158\n"
    "snake.icon=apps/snake.png\n"
    /* no file or size: not installable */
    "ghost.version=1.0.0\n"
    "ghost.api=1.0\n"
    "ghost.sha256=b21bd70089e6163a8a416625a574677923d90fc29c9c82b76211e92ae6d84158\n"
    /* a SHA-256 that does not read */
    "bent.version=1.0.0\n"
    "bent.api=1.0\n"
    "bent.file=apps/bent.aeapp\n"
    "bent.size=10\n"
    "bent.sha256=xyz\n"
    /* an id outside [a-z0-9_-] */
    "Bad.version=1.0.0\n";

static void test_good(void)
{
    store_cat_t cat;
    CHECK(parse(GOOD, &cat) == STORE_CAT_OK);
    CHECK(cat.shelf_count == 3);
    CHECK(strcmp(cat.shelves[0], "games") == 0 && strcmp(cat.shelves[2], "radio") == 0);
    CHECK(cat.count == 2);

    const store_cat_app_t *w = &cat.apps[0];
    CHECK(strcmp(w->id, "walkie") == 0);
    CHECK(strcmp(w->version, "1.1.0") == 0);
    CHECK(w->api == 0x00010000);
    CHECK(strcmp(store_cat_name(w, 0), "Walkie Talkie") == 0);
    CHECK(strcmp(store_cat_name(w, 1), "Walkie Talkie") == 0); /* no Spanish name: English */
    CHECK(strcmp(store_cat_desc(w, 1), "Habla con walkie-talkies PMR446.") == 0);
    CHECK(strcmp(store_cat_desc(w, 3), "Talk to PMR446 walkie-talkies.") == 0);
    CHECK(w->color == 0x31d35a);
    CHECK(strcmp(w->category, "radio") == 0);
    CHECK(w->requires_count == 2);
    CHECK(strcmp(w->requires[0], "lr2021") == 0 && strcmp(w->requires[1], "audio") == 0);
    CHECK(w->uses_count == 2);
    CHECK(strcmp(w->uses[0], "gps") == 0 && strcmp(w->uses[1], "internet") == 0);
    CHECK(strcmp(w->file, "apps/walkie.aeapp") == 0);
    CHECK(w->size == 104130);
    CHECK(w->sha256[0] == 0x36 && w->sha256[1] == 0xb9 && w->sha256[31] == 0xac);
    CHECK(strcmp(w->icon, "apps/walkie.png") == 0);
    CHECK(w->icon_size == 1772);
    CHECK(w->icon_sha256[0] == 0xe4 && w->icon_sha256[31] == 0xc2);

    const store_cat_app_t *s = &cat.apps[1];
    CHECK(strcmp(s->id, "snake") == 0);
    CHECK(s->api == 0x00010002);
    CHECK(strcmp(store_cat_name(s, 4), "Snake") == 0); /* the plain name is English */
    CHECK(strcmp(store_cat_desc(s, 0), "") == 0);
    CHECK(s->color == 0);
    CHECK(s->requires_count == 0);
    CHECK(s->icon[0] == '\0'); /* an icon without its size and hash is no icon */
}

static void test_refused(void)
{
    store_cat_t cat;
    CHECK(parse("", &cat) == STORE_CAT_E_FORMAT);
    CHECK(parse("<html>\n", &cat) == STORE_CAT_E_FORMAT);
    CHECK(parse("walkie.version=1.0.0\nformat=1\n", &cat) == STORE_CAT_E_FORMAT);
    CHECK(parse("format=2\nwalkie.version=1.0.0\n", &cat) == STORE_CAT_E_NEWER);
    CHECK(parse("format=1\n", &cat) == STORE_CAT_OK && cat.count == 0);
}

static void test_cap(void)
{
    char text[4096] = "format=1\n";
    for (int i = 0; i < 10; i++) {
        char line[256];
        snprintf(line, sizeof line,
            "a%d.version=1.0.0\na%d.api=1.0\na%d.file=apps/a%d.aeapp\na%d.size=1\n"
            "a%d.sha256=0000000000000000000000000000000000000000000000000000000000000000\n",
            i, i, i, i, i, i);
        strcat(text, line);
    }
    store_cat_t cat;
    CHECK(parse(text, &cat) == STORE_CAT_OK);
    CHECK(cat.count == 8);
    CHECK(strcmp(cat.apps[7].id, "a7") == 0);
}

/* Long values: cut at a character, never in the middle of one. */
static void test_long(void)
{
    char text[1024] = "format=1\nx.version=1.0.0\nx.api=1.0\nx.file=f\nx.size=1\n"
                      "x.sha256=0000000000000000000000000000000000000000000000000000000000000000\nx.name=";
    /* 30 ASCII then "ñ" (2 bytes) crosses the 31-byte limit at its second byte. */
    strcat(text, "abcdefghijklmnopqrstuvwxyzabcd\xc3\xb1rest\n");
    store_cat_t cat;
    CHECK(parse(text, &cat) == STORE_CAT_OK);
    CHECK(cat.count == 1);
    CHECK(strcmp(cat.apps[0].name[0], "abcdefghijklmnopqrstuvwxyzabcd") == 0);
}

/* Expected values follow aeapp.js compareVersions: the first three numbers,
 * a part that is not a number counting as 0. */
static void test_versions(void)
{
    CHECK(store_cat_version_cmp("1.0.0", "1.0.0") == 0);
    CHECK(store_cat_version_cmp("1.0.0", "1.1.0") < 0);
    CHECK(store_cat_version_cmp("1.10.0", "1.9.9") > 0);
    CHECK(store_cat_version_cmp("2", "1.9.9") > 0);
    CHECK(store_cat_version_cmp("1.2", "1.2.0") == 0);
    CHECK(store_cat_version_cmp("1.0.0+gabc", "1.0.0") == 0);
    CHECK(store_cat_version_cmp("1.0.0-rc1", "1.0.0") == 0);
    CHECK(store_cat_version_cmp("1.0.0.9", "1.0.0") == 0);
    CHECK(store_cat_version_cmp("x.1", "0.1") == 0);
}

int main(void)
{
    test_good();
    test_refused();
    test_cap();
    test_long();
    test_versions();
    if (fails) {
        fprintf(stderr, "store_catalog: %d failed\n", fails);
        return 1;
    }
    puts("store_catalog: ok");
    return 0;
}
