/*
 * store_catalog — the app store's catalogue, as the device reads it.
 *
 * The published store carries catalog.txt beside catalog.json
 * (tools/web/catalog.mjs, catalogText()): one key=value a line, '#' starts a
 * comment, each app's lines prefixed with its id.
 *
 *   format=1
 *   categories=games,utilities,radio
 *   walkie.version=1.1.0
 *   walkie.api=1.0
 *   walkie.name=Walkie              or walkie.name.<lang>=, one a language
 *   walkie.desc.es=Habla con ...    the same two shapes
 *   walkie.color=#ff9f0a
 *   walkie.category=radio
 *   walkie.requires=lr2021,audio
 *   walkie.uses=gps,internet          what it opens without
 *   walkie.file=apps/walkie.aeapp   relative to catalog.txt
 *   walkie.size=106496
 *   walkie.sha256=<64 hex>
 *   walkie.icon=apps/walkie.png     optional, with icon_size and icon_sha256
 *
 * Plain lines rather than JSON for the reason update.txt has them
 * (fw_release.h): no JSON parser on the device, and a page of C the host
 * tests pin. A key this reader does not know is skipped; an app missing its
 * version, api, file, size or SHA-256 is left out; a format it cannot read
 * is refused.
 *
 * PURE C: the caller fetches the text, this decides.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STORE_CAT_FORMAT 1
#define STORE_CAT_LANGS  6 /* en es fr de it pt: os_lang_t's order */
#define STORE_CAT_ID     32
#define STORE_CAT_NAME   32
#define STORE_CAT_DESC   160
#define STORE_CAT_VER    16
#define STORE_CAT_WORD   16 /* a category or a capability */
#define STORE_CAT_REQS   8
#define STORE_CAT_PATH   64
#define STORE_CAT_SHELVES 16

typedef enum {
    STORE_CAT_OK = 0,
    STORE_CAT_E_FORMAT, /* not a catalogue, or a malformed line */
    STORE_CAT_E_NEWER,  /* a format this firmware cannot read */
} store_cat_err_t;

typedef struct {
    char id[STORE_CAT_ID];
    char version[STORE_CAT_VER];
    uint32_t api; /* (major << 16) | minor */
    char name[STORE_CAT_LANGS][STORE_CAT_NAME]; /* "" where not given */
    char desc[STORE_CAT_LANGS][STORE_CAT_DESC];
    uint32_t color; /* 0xRRGGBB; 0: none given */
    char category[STORE_CAT_WORD];
    char requires[STORE_CAT_REQS][STORE_CAT_WORD];
    int requires_count;
    char uses[STORE_CAT_REQS][STORE_CAT_WORD]; /* what it opens without */
    int uses_count;
    char file[STORE_CAT_PATH];
    uint32_t size;
    uint8_t sha256[32];
    char icon[STORE_CAT_PATH]; /* "": none */
    uint32_t icon_size;
    uint8_t icon_sha256[32];
    uint16_t have; /* internal: which keys were seen */
} store_cat_app_t;

typedef struct {
    char shelves[STORE_CAT_SHELVES][STORE_CAT_WORD]; /* categories, in order */
    int shelf_count;
    store_cat_app_t *apps; /* the caller's array */
    int cap;
    int count;
} store_cat_t;

/* Reads `len` bytes of `text` (not necessarily terminated) into `cat`, whose
 * `apps` and `cap` the caller sets. Apps past `cap` are dropped. */
store_cat_err_t store_cat_parse(const char *text, size_t len, store_cat_t *cat);

/* The app's name or description in language `lang`, English when that one
 * is not given, then the first given; never NULL. */
const char *store_cat_name(const store_cat_app_t *app, int lang);
const char *store_cat_desc(const store_cat_app_t *app, int lang);

/* Compares two versions as the web store does (aeapp.js compareVersions):
 * the first three numbers split at '.', '+' or '-'; missing ones are 0.
 * Negative, 0 or positive. */
int store_cat_version_cmp(const char *a, const char *b);

#ifdef __cplusplus
}
#endif
