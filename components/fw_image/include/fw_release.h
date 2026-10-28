/*
 * fw_release — what a published release offers this board.
 *
 * Every GitHub release carries update.txt (tools/buildsys/release-assets.mjs,
 * docs/RELEASES.md): one key=value per line, '#' starts a comment.
 *
 *   format=1
 *   tag=aether-v1.2.0              the release the files below belong to
 *   version=1.2.0                  the system
 *   coproc=1.1.0                   the co-processor every system carries
 *   v1.file=aether-v1-1.2.0.bin    per board (v1, v2, air) and per
 *   v1.version=1.2.0               co-processor chip (c6, c5): the file,
 *   v1.size=5728928                its version, its size in bytes and its
 *   v1.sha256=<64 hex>             SHA-256; a board's system also names the
 *   v1.coproc=1.1.0                co-processor version it carries
 *
 * Plain lines rather than JSON so the device needs no JSON parser and this
 * one is a page of C the host tests pin. A key this reader does not know is
 * skipped, so the publisher can add one without stranding older devices; a
 * change they cannot read raises `format`, and they say so instead of
 * guessing.
 *
 * PURE C, like fw_image.h: the caller fetches the text, this decides.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW_RELEASE_FORMAT 1

typedef enum {
    FW_RELEASE_OK = 0,
    FW_RELEASE_E_FORMAT,     /* not a manifest, or one with a bad line      */
    FW_RELEASE_E_NEWER,      /* a format this firmware cannot read          */
    FW_RELEASE_E_MISSING,    /* nothing for the asked-for board or chip     */
} fw_release_err_t;

typedef struct {
    char     tag[48];
    char     file[64];
    char     version[32];
    char     coproc[32];     /* a system: the co-processor it carries       */
    uint32_t size;
    uint8_t  sha256[32];
} fw_release_t;

/* The entry for `key` ("v1", "v2", "air", "c6", "c5") in a manifest of `len`
 * bytes (not necessarily terminated). */
fw_release_err_t fw_release_parse(const char *text, size_t len, const char *key,
                                  fw_release_t *out);

/* The manifest key for a board (fw_board_t), NULL for an unknown one. */
const char *fw_release_board_key(int board);

#ifdef __cplusplus
}
#endif
