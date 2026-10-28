/*
 * fw_image — what a firmware file is, read from the file itself.
 *
 * The Updates app lists whatever .bin files are on the card and has to say, for
 * each one, whether it is this device's system, this device's co-processor, or
 * something it must not install. A FILE NAME CANNOT ANSWER THAT: it is typed by
 * whoever copied it, and "aether.bin" is what all three P4 builds are called.
 * The image can. Its first 416 bytes carry everything needed:
 *
 *   offset   0  esp_image_header_t   magic 0xE9, the chip, the chip revisions
 *                                    it runs on, whether a SHA-256 is appended
 *   offset  24  first segment header
 *   offset  32  esp_app_desc_t       version, project name, build date, ELF hash
 *   offset 288  aether_fw_desc_t     ours: which board, and the co-processor
 *                                    image this system carries inside itself
 *
 * The last one is ESP-IDF's "custom app descriptor" (.rodata_custom_desc,
 * placed immediately after esp_app_desc_t). Without it the three P4 builds are
 * indistinguishable -- same chip, same project name -- and they are NOT
 * interchangeable: V1 is built for P4 silicon v1.x, V2 for v3.x, and the pins
 * differ.
 *
 * PURE C. No ESP-IDF, no file system: the caller reads the bytes, this decides.
 * That is what lets test/host/test_fw_image.c pin every rule below on a laptop.
 * Layouts are read byte by byte, little-endian, never by casting a buffer --
 * the host and the device must reach the same answer from the same bytes.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* esp_chip_id_t values, from esp_app_format.h. Only the three we ship for. */
#define FW_CHIP_ESP32C6 0x000D
#define FW_CHIP_ESP32P4 0x0012
#define FW_CHIP_ESP32C5 0x0017
#define FW_CHIP_NONE    0xFFFF

/* Which board a system image was built for. 0 is "no descriptor". */
typedef enum {
    FW_BOARD_UNKNOWN = 0,
    FW_BOARD_V1      = 1,   /* T-Display-P4 V1.0, ESP32-C6 co-processor */
    FW_BOARD_V2      = 2,   /* T-Display-P4 V2.0, ESP32-C5              */
    FW_BOARD_AIR     = 3,   /* T-Display-P4 AIR,  ESP32-C5              */
} fw_board_t;

#define AETHER_FW_DESC_MAGIC  0x48544541u   /* "AETH", little-endian */
#define AETHER_FW_DESC_FORMAT 1

/* The descriptor every Aether system image carries, 128 bytes. Grow it only by
 * spending `reserved` and bumping `format`: an image already on somebody's card
 * was written with this layout. */
typedef struct {
    uint32_t magic;               /* AETHER_FW_DESC_MAGIC                        */
    uint16_t format;              /* AETHER_FW_DESC_FORMAT                       */
    uint8_t  board;               /* fw_board_t                                  */
    uint8_t  reserved0;
    uint16_t coproc_chip;         /* chip of the image it carries, FW_CHIP_NONE  */
    uint16_t reserved1;
    char     coproc_version[32];  /* that image's esp_app_desc_t.version         */
    uint8_t  coproc_elf_sha[32];  /* ...and its app_elf_sha256                   */
    uint32_t coproc_size;         /* bytes                                       */
    uint8_t  reserved[48];
} aether_fw_desc_t;

_Static_assert(sizeof(aether_fw_desc_t) == 128, "aether_fw_desc_t is on-disk: 128 bytes");

#define FW_IMAGE_DESC_OFFSET 32                     /* esp_app_desc_t        */
#define FW_IMAGE_OURS_OFFSET (32 + 256)             /* aether_fw_desc_t      */
/* Read at least this much of a file before calling fw_image_parse(). */
#define FW_IMAGE_HEAD_BYTES  (FW_IMAGE_OURS_OFFSET + (int)sizeof(aether_fw_desc_t))

typedef enum {
    FW_KIND_NONE = 0,   /* not an ESP application image at all -- not listed */
    FW_KIND_SYSTEM,     /* an image for the P4                              */
    FW_KIND_COPROC,     /* an image for a C6 or C5                          */
    FW_KIND_OTHER,      /* an ESP image for some other chip                 */
} fw_kind_t;

typedef struct {
    fw_kind_t kind;
    uint16_t  chip;
    uint16_t  min_rev;          /* major * 100 + minor, from the image header */
    uint16_t  max_rev;
    bool      hash_appended;
    char      version[33];
    char      project[33];
    char      date[17];         /* "Sep 28 2026" -- __DATE__, as built */
    char      time[17];         /* "16:35:17"                           */
    uint8_t   elf_sha[32];
    bool      has_desc;         /* an aether_fw_desc_t follows            */
    aether_fw_desc_t desc;
} fw_info_t;

/* Reads `len` bytes from the start of a file. False when it is not an ESP
 * application image (no 0xE9, no app descriptor): such a file is not a
 * firmware and the app does not list it. */
bool fw_image_parse(const uint8_t *head, size_t len, fw_info_t *out);

/* What the running device is, for the compatibility question. */
typedef struct {
    uint8_t  board;         /* fw_board_t                                   */
    uint16_t coproc_chip;   /* FW_CHIP_ESP32C6 / _C5                        */
    int      chip_rev;      /* this P4's revision, major * 100 + minor; -1 unknown */
} fw_host_t;

/* Whether `info` may be installed on `host`. ONE answer, not a reason: the
 * person is told a file is not compatible, never which board it was for. */
bool fw_image_compatible(const fw_info_t *info, const fw_host_t *host);

/* The build moment as a sortable number, YYYYMMDDhhmmss; 0 when the strings do
 * not parse. Git hashes have no order, so "newer" and "older" come from here. */
int64_t fw_image_build_stamp(const char *date, const char *time);

/* THE CO-PROCESSOR'S VERSION IS A NUMBER, and the P4 decides by it. Its
 * esp_app_desc_t.version comes from coproc/firmware/version.txt, "MAJOR.MINOR.
 * PATCH", moved by release-please when a release changes the co-processor (fix
 * -> patch, feat -> minor, breaking -> major). Two releases of the same number
 * are the same co-processor as far as an update is concerned: a new P4 image
 * that carries the version the chip already runs does not push it again.
 *
 * Strict: exactly three decimal fields, nothing before or after -- except an
 * "@slot" suffix, which is how the chip reports where it runs from. A
 * development build ("1.0.0+g1a2b3c4d", cmake/aether_version.cmake) does not
 * parse, and neither does a git describe ("5990546-dirty", the co-processor
 * from before numbering): the caller compares those some other way. */
typedef struct {
    uint32_t major, minor, patch;
} fw_semver_t;

bool fw_semver_parse(const char *s, fw_semver_t *out);

/* <0, 0, >0, like strcmp. */
int fw_semver_cmp(const fw_semver_t *a, const fw_semver_t *b);

/* The integrity rule: an image with hash_appended ends in the SHA-256 of every
 * byte before it. Given the file size, how many leading bytes are hashed; 0 if
 * the image cannot carry one. The caller streams the file through SHA-256 and
 * compares with the last 32 bytes. */
size_t fw_image_hashed_len(const fw_info_t *info, size_t file_size);

/* "V1" / "V2" / "AIR", or NULL. For the "installed" card only -- a refusal
 * never names a board. */
const char *fw_board_name(uint8_t board);

#ifdef __cplusplus
}
#endif
