/* fw_image: what a firmware file is, from its own bytes.
 *
 * The images here are assembled field by field from the layouts in ESP-IDF's
 * esp_app_format.h and esp_app_desc.h (offsets written out below, not taken
 * from fw_image.c), so a reader that drifts from the real format fails here
 * rather than agreeing with itself. When dist/ holds real builds they are read
 * too: that is the check that the hand-made layout is the one the toolchain
 * actually writes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fw_image.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = v & 0xff;
    p[1] = v >> 8;
}
static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (v >> (8 * i)) & 0xff;
    }
}

/* 416 bytes: esp_image_header_t (24) + segment header (8) + esp_app_desc_t
 * (256) + our descriptor (128). */
static void make(uint8_t *b, uint16_t chip, uint16_t min_rev, uint16_t max_rev, const char *project,
    const char *ver, int board, uint16_t cp_chip)
{
    memset(b, 0, 416);
    b[0] = 0xE9;                   /* magic */
    b[1] = 4;                      /* segment_count */
    put16(b + 12, chip);           /* chip_id */
    put16(b + 15, min_rev);        /* min_chip_rev_full */
    put16(b + 17, max_rev);        /* max_chip_rev_full */
    b[23] = 1;                     /* hash_appended */
    uint8_t *d = b + 32;
    put32(d, 0xABCD5432);          /* ESP_APP_DESC_MAGIC_WORD */
    strcpy((char *)d + 16, ver);   /* version[32] */
    strcpy((char *)d + 48, project);
    strcpy((char *)d + 80, "16:35:17");
    strcpy((char *)d + 96, "Sep 28 2026");
    memset(d + 144, 0xAB, 32);     /* app_elf_sha256 */
    if (board >= 0) {
        uint8_t *a = b + 288;
        put32(a, 0x48544541);      /* "AETH" */
        put16(a + 4, 1);
        a[6] = (uint8_t)board;
        put16(a + 8, cp_chip);
        strcpy((char *)a + 12, "a8d2e17");
        memset(a + 44, 0xCD, 32);
        put32(a + 76, 984976);
    }
}

static void synthetic(void)
{
    uint8_t b[416];
    fw_info_t in;
    const fw_host_t v1 = {FW_BOARD_V1, FW_CHIP_ESP32C6, 100};
    const fw_host_t v2 = {FW_BOARD_V2, FW_CHIP_ESP32C5, 300};

    /* A V1 system: parsed field by field, installable on V1 only. */
    make(b, FW_CHIP_ESP32P4, 100, 199, "aether", "3f1c9a2", FW_BOARD_V1, FW_CHIP_ESP32C6);
    CHECK(fw_image_parse(b, sizeof b, &in));
    CHECK(in.kind == FW_KIND_SYSTEM);
    CHECK(in.min_rev == 100 && in.max_rev == 199);
    CHECK(strcmp(in.version, "3f1c9a2") == 0);
    CHECK(strcmp(in.date, "Sep 28 2026") == 0 && strcmp(in.time, "16:35:17") == 0);
    CHECK(in.elf_sha[0] == 0xAB && in.elf_sha[31] == 0xAB);
    CHECK(in.has_desc && in.desc.board == FW_BOARD_V1);
    CHECK(in.desc.coproc_chip == FW_CHIP_ESP32C6);
    CHECK(strcmp(in.desc.coproc_version, "a8d2e17") == 0);
    CHECK(in.desc.coproc_size == 984976 && in.desc.coproc_elf_sha[5] == 0xCD);
    CHECK(fw_image_compatible(&in, &v1));
    CHECK(!fw_image_compatible(&in, &v2));

    /* The right board on the wrong silicon: V1 images stop at v1.99. */
    const fw_host_t v1_rev3 = {FW_BOARD_V1, FW_CHIP_ESP32C6, 301};
    CHECK(!fw_image_compatible(&in, &v1_rev3));
    const fw_host_t v1_unknown = {FW_BOARD_V1, FW_CHIP_ESP32C6, -1};
    CHECK(fw_image_compatible(&in, &v1_unknown));

    /* A P4 image with no descriptor cannot say which board it is for. */
    make(b, FW_CHIP_ESP32P4, 0, 0, "aether", "old", -1, 0);
    CHECK(fw_image_parse(b, sizeof b, &in));
    CHECK(in.kind == FW_KIND_SYSTEM && !in.has_desc);
    CHECK(!fw_image_compatible(&in, &v1));
    /* ...nor can one read too short to reach it. */
    make(b, FW_CHIP_ESP32P4, 0, 0, "aether", "x", FW_BOARD_V1, FW_CHIP_ESP32C6);
    CHECK(fw_image_parse(b, 300, &in) && !in.has_desc);

    /* Somebody else's P4 firmware. */
    make(b, FW_CHIP_ESP32P4, 0, 0, "lilygo_factory", "1.0", FW_BOARD_V1, 0);
    CHECK(fw_image_parse(b, sizeof b, &in) && !fw_image_compatible(&in, &v1));

    /* A max_rev of 0 or 0xFFFF is "no upper bound", not "revision 0 only". */
    make(b, FW_CHIP_ESP32P4, 300, 0xFFFF, "aether", "x", FW_BOARD_V2, FW_CHIP_ESP32C5);
    CHECK(fw_image_parse(b, sizeof b, &in) && fw_image_compatible(&in, &v2));
    make(b, FW_CHIP_ESP32P4, 300, 0, "aether", "x", FW_BOARD_V2, FW_CHIP_ESP32C5);
    CHECK(fw_image_parse(b, sizeof b, &in) && fw_image_compatible(&in, &v2));

    /* Co-processors: chosen by chip, not by board. */
    make(b, FW_CHIP_ESP32C6, 0, 99, "aether_coproc", "a8d2e17", -1, 0);
    CHECK(fw_image_parse(b, sizeof b, &in) && in.kind == FW_KIND_COPROC);
    CHECK(fw_image_compatible(&in, &v1) && !fw_image_compatible(&in, &v2));
    make(b, FW_CHIP_ESP32C5, 0, 99, "aether_coproc", "a8d2e17", -1, 0);
    CHECK(fw_image_parse(b, sizeof b, &in));
    CHECK(!fw_image_compatible(&in, &v1) && fw_image_compatible(&in, &v2));
    /* esp-hosted is a C6 image too, and not ours to push. */
    make(b, FW_CHIP_ESP32C6, 0, 99, "network_adapter", "2.0", -1, 0);
    CHECK(fw_image_parse(b, sizeof b, &in) && !fw_image_compatible(&in, &v1));

    /* No appended hash: nothing can tell a truncated copy from a whole one. */
    make(b, FW_CHIP_ESP32C6, 0, 99, "aether_coproc", "a", -1, 0);
    b[23] = 0;
    CHECK(fw_image_parse(b, sizeof b, &in) && !fw_image_compatible(&in, &v1));
    CHECK(fw_image_hashed_len(&in, 1024) == 0);

    /* Other chips are ESP images, listed, never installable. */
    make(b, 0x0009 /* S3 */, 0, 0, "aether", "x", FW_BOARD_V1, 0);
    CHECK(fw_image_parse(b, sizeof b, &in) && in.kind == FW_KIND_OTHER);
    CHECK(!fw_image_compatible(&in, &v1));

    /* Not images: no magic, or a magic with no app descriptor behind it. */
    memset(b, 0, sizeof b);
    CHECK(!fw_image_parse(b, sizeof b, &in));
    b[0] = 0xE9;
    CHECK(!fw_image_parse(b, sizeof b, &in));
    CHECK(!fw_image_parse(b, 100, &in));
    CHECK(!fw_image_parse(NULL, 0, &in));
}

static void stamps(void)
{
    CHECK(fw_image_build_stamp("Sep 28 2026", "16:35:17") == 20260928163517LL);
    CHECK(fw_image_build_stamp("Sep  1 2026", "00:00:09") == 20260901000009LL);
    CHECK(fw_image_build_stamp("Jan 31 2027", "23:59:59") > fw_image_build_stamp("Dec 31 2026", "23:59:59"));
    CHECK(fw_image_build_stamp("Foo 01 2026", "00:00:00") == 0);
    CHECK(fw_image_build_stamp("Sep 28", "16:35:17") == 0);
    CHECK(fw_image_build_stamp("Sep 28 2026", "16-35-17") == 0);
    CHECK(fw_image_build_stamp(NULL, "00:00:00") == 0);
}

static void semver(void)
{
    fw_semver_t a, b;
    CHECK(fw_semver_parse("1.0.0", &a) && a.major == 1 && a.minor == 0 && a.patch == 0);
    CHECK(fw_semver_parse("1.0.0@ota_1", &b) && fw_semver_cmp(&a, &b) == 0);
    CHECK(fw_semver_parse("12.34.567", &a) && a.major == 12 && a.minor == 34 && a.patch == 567);
    /* What the co-processor said before it had a number. */
    CHECK(!fw_semver_parse("5990546-dirty", NULL));
    CHECK(!fw_semver_parse("5990546-dirty@ota_0", NULL));
    CHECK(!fw_semver_parse("v1.0.0", NULL));
    CHECK(!fw_semver_parse("1.0", NULL));
    CHECK(!fw_semver_parse("1.0.0-dirty", NULL));
    /* A development build (cmake/aether_version.cmake) is not a release. */
    CHECK(!fw_semver_parse("1.0.0+g1a2b3c4d", NULL));
    CHECK(!fw_semver_parse("1.0.0+g1a2b3c4d.0f9e8d@ota_0", NULL));
    CHECK(!fw_semver_parse("1..0", NULL));
    CHECK(!fw_semver_parse("", NULL));
    CHECK(!fw_semver_parse(NULL, NULL));
    CHECK(!fw_semver_parse("1.0.9999999999", NULL));
    /* Numeric, not lexical: 1.10.0 is after 1.9.0. */
    fw_semver_parse("1.9.0", &a);
    fw_semver_parse("1.10.0", &b);
    CHECK(fw_semver_cmp(&a, &b) < 0 && fw_semver_cmp(&b, &a) > 0);
    fw_semver_parse("2.0.0", &a);
    fw_semver_parse("1.99.99", &b);
    CHECK(fw_semver_cmp(&a, &b) > 0);
    fw_semver_parse("1.0.1", &a);
    fw_semver_parse("1.0.0", &b);
    CHECK(fw_semver_cmp(&a, &b) > 0);
}

static void hashed(void)
{
    fw_info_t in = {.hash_appended = true};
    CHECK(fw_image_hashed_len(&in, 4840576) == 4840576 - 32);
    CHECK(fw_image_hashed_len(&in, 4840577) == 0);   /* cut short */
    CHECK(fw_image_hashed_len(&in, 64) == 0);         /* too small to be one */
}

/* The real builds, when there are any. Skipped quietly on a fresh clone. */
static void real(const char *path, fw_kind_t kind, uint16_t chip, uint8_t board)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        printf("  (skip %s: not built)\n", path);
        return;
    }
    uint8_t b[FW_IMAGE_HEAD_BYTES];
    const size_t n = fread(b, 1, sizeof b, f);
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fclose(f);

    fw_info_t in;
    CHECK(fw_image_parse(b, n, &in));
    CHECK(in.kind == kind && in.chip == chip && in.hash_appended);
    CHECK(fw_image_hashed_len(&in, (size_t)size) == (size_t)size - 32);
    CHECK(fw_image_build_stamp(in.date, in.time) > 20250101000000LL);
    /* A system built before the descriptor existed has none; one built after
     * must name its board. */
    if (kind == FW_KIND_SYSTEM && in.has_desc) {
        CHECK(in.desc.board == board);
        CHECK(in.desc.coproc_chip == (board == FW_BOARD_V1 ? FW_CHIP_ESP32C6 : FW_CHIP_ESP32C5));
        CHECK(in.desc.coproc_version[0] != '\0' && in.desc.coproc_size > 0);
    }
    printf("  %s: %s %s%s\n", path, in.project, in.version, in.has_desc ? " +desc" : "");
}

int main(void)
{
    synthetic();
    stamps();
    semver();
    hashed();
    real("dist/t_display_p4/aether.bin", FW_KIND_SYSTEM, FW_CHIP_ESP32P4, FW_BOARD_V1);
    real("dist/t_display_p4_v2/aether.bin", FW_KIND_SYSTEM, FW_CHIP_ESP32P4, FW_BOARD_V2);
    real("dist/t_display_p4_air/aether.bin", FW_KIND_SYSTEM, FW_CHIP_ESP32P4, FW_BOARD_AIR);
    real("dist/coproc_c6/aether_coproc.bin", FW_KIND_COPROC, FW_CHIP_ESP32C6, 0);
    real("dist/coproc_c5/aether_coproc.bin", FW_KIND_COPROC, FW_CHIP_ESP32C5, 0);
    if (fails) {
        printf("fw_image: %d failures\n", fails);
        return 1;
    }
    printf("fw_image: ok\n");
    return 0;
}
