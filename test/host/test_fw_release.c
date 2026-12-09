/* fw_release: update.txt, the manifest every release carries.
 *
 * The manifest below is written out by hand from the format fw_release.h
 * documents, not produced by the reader's own counterpart. When a release
 * directory is named (AETHER_RELEASE_DIR, e.g. the --out of
 * tools/buildsys/release-assets.mjs) its update.txt is read too, and every
 * board's entry is checked against the file it names: its size and its
 * SHA-256, computed here by the system's own tool. That is the check that the
 * publisher writes what this reader reads. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fw_image.h"
#include "fw_release.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static const char MANIFEST[] =
    "# Aether release manifest\r\n"
    "format=1\n"
    "tag=aether-v1.2.0\n"
    "version=1.2.0\n"
    "coproc=1.1.0\n"
    "\n"
    "v1.file=aether-v1-1.2.0.bin\n"
    "v1.version=1.2.0\n"
    "v1.size=5728928\n"
    "v1.sha256=79EF9F5C89031A6F7697CC39C244E1BE00B8289CC57805D9308A0B499F4AD43B\n"
    "v1.coproc=1.1.0\n"
    "v1.signature=added-by-a-later-publisher\n"
    "c6.file=aether-coproc-c6-1.1.0.bin\n"
    "c6.version=1.1.0\n"
    "c6.size=987008\n"
    "c6.sha256=747edae1dca09a8c59cb8639b631d724f59fb488a9446500bd5580f9166bd837\n"
    "air.file=aether-air-1.2.0.bin\n"
    "air.version=1.2.0\n"
    "air.size=6414736\n"
    "air.sha256=6c86f19d186d11ccde2cf0c192c7b729923ff1104f1e560ad513c5ea4f873fa7\n"
    "air.coproc=1.1.0";   /* no newline at the end */

static void known(void)
{
    fw_release_t r;
    CHECK(fw_release_parse(MANIFEST, strlen(MANIFEST), "v1", &r) == FW_RELEASE_OK);
    CHECK(!strcmp(r.tag, "aether-v1.2.0"));
    CHECK(!strcmp(r.file, "aether-v1-1.2.0.bin"));
    CHECK(!strcmp(r.version, "1.2.0"));
    CHECK(!strcmp(r.coproc, "1.1.0"));
    CHECK(r.size == 5728928);
    CHECK(r.sha256[0] == 0x79 && r.sha256[1] == 0xef && r.sha256[31] == 0x3b);

    CHECK(fw_release_parse(MANIFEST, strlen(MANIFEST), "c6", &r) == FW_RELEASE_OK);
    CHECK(!strcmp(r.version, "1.1.0") && r.size == 987008 && r.coproc[0] == '\0');
    CHECK(r.sha256[0] == 0x74 && r.sha256[31] == 0x37);

    /* The last line has no newline, and is still read. */
    CHECK(fw_release_parse(MANIFEST, strlen(MANIFEST), "air", &r) == FW_RELEASE_OK);
    CHECK(!strcmp(r.coproc, "1.1.0"));

    /* "v2" is not "v1"; nor is a prefix of a key a key. */
    CHECK(fw_release_parse(MANIFEST, strlen(MANIFEST), "v2", &r) == FW_RELEASE_E_MISSING);
    CHECK(fw_release_parse(MANIFEST, strlen(MANIFEST), "v", &r) == FW_RELEASE_E_MISSING);
    CHECK(fw_release_parse(MANIFEST, strlen(MANIFEST), "ai", &r) == FW_RELEASE_E_MISSING);

    /* Only `len` bytes are read: cut before air's entry, it is not there. */
    const char *cut = strstr(MANIFEST, "air.file");
    CHECK(fw_release_parse(MANIFEST, (size_t)(cut - MANIFEST), "air", &r) == FW_RELEASE_E_MISSING);

    CHECK(!strcmp(fw_release_board_key(FW_BOARD_V1), "v1"));
    CHECK(!strcmp(fw_release_board_key(FW_BOARD_AIR), "air"));
    CHECK(fw_release_board_key(FW_BOARD_UNKNOWN) == NULL);
}

static fw_release_err_t one(const char *text)
{
    fw_release_t r;
    return fw_release_parse(text, strlen(text), "v1", &r);
}

#define ENTRY                                       \
    "v1.file=a.bin\nv1.version=1.0.0\nv1.size=10\n" \
    "v1.sha256=0000000000000000000000000000000000000000000000000000000000000000\n"

static void refused(void)
{
    CHECK(one("format=1\n" ENTRY) == FW_RELEASE_OK);
    CHECK(one(ENTRY) == FW_RELEASE_E_FORMAT);                       /* no format */
    CHECK(one("format=2\n" ENTRY) == FW_RELEASE_E_NEWER);
    CHECK(one("format=x\n" ENTRY) == FW_RELEASE_E_FORMAT);
    CHECK(one("<!DOCTYPE html>\n<html>") == FW_RELEASE_E_FORMAT);   /* an error page */
    CHECK(one("") == FW_RELEASE_E_FORMAT);
    /* An entry missing a field is broken, not absent. */
    CHECK(one("format=1\nv1.file=a.bin\nv1.version=1.0.0\nv1.size=10\n") == FW_RELEASE_E_FORMAT);
    /* A short hash, a hash that is not hex, a size that is not a number. */
    CHECK(one("format=1\nv1.file=a.bin\nv1.version=1\nv1.size=10\nv1.sha256=00\n") == FW_RELEASE_E_FORMAT);
    CHECK(one("format=1\nv1.file=a.bin\nv1.version=1\nv1.size=10\n"
              "v1.sha256=g000000000000000000000000000000000000000000000000000000000000000\n") ==
          FW_RELEASE_E_FORMAT);
    CHECK(one("format=1\nv1.file=a.bin\nv1.version=1\nv1.size=-1\n"
              "v1.sha256=0000000000000000000000000000000000000000000000000000000000000000\n") ==
          FW_RELEASE_E_FORMAT);
    /* The file name goes into a URL and a path: nothing that leaves either. */
    CHECK(one("format=1\nv1.file=../a.bin\nv1.version=1\nv1.size=10\n"
              "v1.sha256=0000000000000000000000000000000000000000000000000000000000000000\n") ==
          FW_RELEASE_E_FORMAT);
    CHECK(one("format=1\nv1.file=a.bin?x=1\nv1.version=1\nv1.size=10\n"
              "v1.sha256=0000000000000000000000000000000000000000000000000000000000000000\n") ==
          FW_RELEASE_E_FORMAT);
    /* Too long for its field rather than silently cut. */
    CHECK(one("format=1\nv1.file=a.bin\nv1.version=1.0.0+g0123456789abcdef0123456789abcdef\n"
              "v1.size=10\nv1.sha256=0000000000000000000000000000000000000000000000000000000000000000\n") ==
          FW_RELEASE_E_FORMAT);
    CHECK(one("format=1\nno equals sign\n" ENTRY) == FW_RELEASE_E_FORMAT);
}

/* A publisher's real output, checked against the files it describes. */
static void published(const char *dir)
{
    char path[512];
    snprintf(path, sizeof path, "%s/update.txt", dir);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("  %s: not there, skipped\n", path);
        return;
    }
    static char text[16384];
    const size_t n = fread(text, 1, sizeof text, f);
    fclose(f);

    static const char *const keys[] = {"v1", "v2", "air", "c6", "c5"};
    for (size_t k = 0; k < sizeof keys / sizeof *keys; k++) {
        fw_release_t r;
        const fw_release_err_t e = fw_release_parse(text, n, keys[k], &r);
        CHECK(e == FW_RELEASE_OK);
        if (e != FW_RELEASE_OK) {
            continue;
        }
        CHECK(r.tag[0] != '\0');
        snprintf(path, sizeof path, "%s/%s", dir, r.file);
        FILE *img = fopen(path, "rb");
        CHECK(img != NULL);
        if (!img) {
            continue;
        }
        fseek(img, 0, SEEK_END);
        CHECK((uint32_t)ftell(img) == r.size);
        fclose(img);

        /* The path twice and the command around it: never truncated. */
        char cmd[2 * sizeof path + 64], line[128] = {0}, want[65];
        snprintf(cmd, sizeof cmd, "shasum -a 256 '%s' 2>/dev/null || sha256sum '%s'", path, path);
        FILE *p = popen(cmd, "r");
        if (p) {
            if (!fgets(line, sizeof line, p)) {
                line[0] = '\0';
            }
            pclose(p);
        }
        for (int i = 0; i < 32; i++) {
            snprintf(want + 2 * i, 3, "%02x", r.sha256[i]);
        }
        CHECK(strncmp(line, want, 64) == 0);
        printf("  %s: %s %s, %u bytes\n", keys[k], r.file, r.version, r.size);
    }
}

int main(void)
{
    known();
    refused();
    const char *dir = getenv("AETHER_RELEASE_DIR");
    if (dir && *dir) {
        published(dir);
    }
    if (fails) {
        printf("fw_release: %d failures\n", fails);
        return 1;
    }
    printf("fw_release: ok\n");
    return 0;
}
