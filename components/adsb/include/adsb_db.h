/*
 * adsb_db — the aircraft database on the card: its file format, and the
 * builder that turns tar1090-db's CSV into it.
 *
 * Pure C, host-tested. svc_adsb owns the download and the inflate; this owns
 * every byte that reaches the file, so a test can check them without a
 * network.
 *
 * THE FILE. A 16-byte header ("AETHADSB", version, count -- little-endian),
 * then fixed 48-byte records sorted by ICAO address:
 *
 *   u32 icao | u8 flags (bit 0 military) | reg[12] | type[4] | desc[27]
 *
 * Fixed size so any record is one seek away and a lookup is a binary search
 * of about twenty reads.
 *
 * THE SOURCE. tar1090-db's aircraft.csv.gz (wiedehopf/tar1090-db, branch csv),
 * built from the Mictronics database: one row per address, ';'-separated,
 *   icao;registration;type;flags;description;year;owner;
 * with `flags` a string of '0'/'1' whose first character is "military". It
 * arrives sorted by address (checked 2026-10-26: 623,216 rows, none out of
 * order), so the records can be written as they are parsed; a row that is not
 * strictly after the last one is skipped rather than allowed to break the
 * binary search.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADSB_DB_MAGIC   "AETHADSB"
#define ADSB_DB_VERSION 1u
#define ADSB_DB_HEADER  16
#define ADSB_DB_RECORD  48

typedef struct {
    uint32_t icao;
    bool     military;
    char     reg[13];
    char     type[5];
    char     desc[28];
} adsb_db_entry_t;

void adsb_db_header(uint8_t out[ADSB_DB_HEADER], uint32_t count);
/* The record count, or -1 when this is not a database this build reads. */
int64_t adsb_db_header_count(const uint8_t in[ADSB_DB_HEADER]);
void adsb_db_pack(const adsb_db_entry_t *e, uint8_t out[ADSB_DB_RECORD]);
void adsb_db_unpack(const uint8_t in[ADSB_DB_RECORD], adsb_db_entry_t *e);

/* Where the DEFLATE data starts in a gzip stream (RFC 1952): 0 while the
 * header is not all here yet, -1 when this is not gzip. */
long adsb_gzip_header_len(const uint8_t *p, size_t n);

/* CSV in, records out. Feed it text in any slices; it keeps a partial line. */
typedef bool (*adsb_db_emit_fn)(void *ctx, const uint8_t rec[ADSB_DB_RECORD]);
typedef struct {
    char     line[320];
    size_t   len;
    bool     overlong;
    uint32_t rows;           /* records written */
    uint32_t skipped;        /* rows that did not parse or were out of order */
    uint32_t last_icao;
    bool     any;
    bool     failed;         /* the emit callback refused: a write error */
    adsb_db_emit_fn emit;
    void    *ctx;
} adsb_db_builder_t;

void adsb_db_builder_init(adsb_db_builder_t *b, adsb_db_emit_fn emit, void *ctx);
/* False once the emit callback has failed. */
bool adsb_db_builder_feed(adsb_db_builder_t *b, const char *text, size_t n);
/* The last line, if it had no newline. */
bool adsb_db_builder_finish(adsb_db_builder_t *b);

/* --- airlines -------------------------------------------------------------
 *
 * The first three letters of an airline callsign are the operator's ICAO
 * designator (IBE3170 -> IBE). The table is Mictronics' operators.json
 * (readsb-protobuf, GPL-3): {"IBE":["Iberia Lineas Aereas De Espana",
 * "Spain","IBERIA"], ...}, keys sorted, 6,310 of them on 2026-10-26. Keys
 * that are not three letters (special callsigns such as "FIRE LEAD") are not
 * designators and are skipped.
 *
 * THE FILE: a 16-byte header ("AETHAOPS", version, count) and fixed 128-byte
 * records sorted by designator:
 *
 *   code[4] | radio[26] | name[66] | country[32]
 *
 * `radio` is the radiotelephony designator ("IBERIA", "SKY RUNNER") -- what
 * the screen shows first; `name` is the operator's registered name. */
#define ADSB_OPS_MAGIC   "AETHAOPS"
#define ADSB_OPS_VERSION 1u
#define ADSB_OPS_RECORD  128

typedef struct {
    char code[4];
    char radio[26];
    char name[66];
    char country[32];
} adsb_operator_t;

void    adsb_ops_header(uint8_t out[ADSB_DB_HEADER], uint32_t count);
int64_t adsb_ops_header_count(const uint8_t in[ADSB_DB_HEADER]);
void    adsb_ops_pack(const adsb_operator_t *o, uint8_t out[ADSB_OPS_RECORD]);
void    adsb_ops_unpack(const uint8_t in[ADSB_OPS_RECORD], adsb_operator_t *o);

/* The designator an airline callsign starts with: three letters and then a
 * digit. "IBE3170" -> "IBE"; a registration flown as a callsign ("ECMSS",
 * "N838MH") is not one, and must not be taken for operator "ECM". */
bool adsb_callsign_designator(const char *callsign, char out[4]);

/* operators.json in, records out, in any slices. */
typedef bool (*adsb_ops_emit_fn)(void *ctx, const uint8_t rec[ADSB_OPS_RECORD]);
typedef struct {
    int      state;
    char     str[128];
    size_t   len;
    int      esc;                /* inside an escape: chars of \uXXXX left */
    uint32_t uni;
    int      field;              /* 0 key, 1..3 the array's strings */
    adsb_operator_t cur;
    bool     key_ok;
    uint32_t rows, skipped;
    bool     failed, malformed;
    adsb_ops_emit_fn emit;
    void    *ctx;
} adsb_ops_builder_t;

void adsb_ops_builder_init(adsb_ops_builder_t *b, adsb_ops_emit_fn emit, void *ctx);
/* False once the JSON is malformed or the emit callback failed. */
bool adsb_ops_builder_feed(adsb_ops_builder_t *b, const char *text, size_t n);

#ifdef __cplusplus
}
#endif
