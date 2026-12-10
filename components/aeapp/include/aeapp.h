/*
 * The .aeapp package: one file that carries an external app -- its manifest,
 * code and icon -- and the Ed25519 signature of its publisher.
 *
 * Little-endian throughout:
 *
 *   header   "AEAPP" 0x1A, u16 format (1), u32 entry count, u32 zero    16 bytes
 *   entries  u16 name length, name, u32 size, data                     repeated
 *   trailer  "AESIG" 0x1A, u16 format (1), public key[32], signature[64] 104 bytes
 *
 * Names are 1..64 bytes of [a-z0-9._-] and do not start with '.'; each
 * appears once. The entries fill the space between header and trailer
 * exactly. The signature is Ed25519 (RFC 8032) by the key in the trailer over
 * the 12 bytes "AEAPP-SIG-v1" followed by the SHA-512 of every byte before the
 * trailer. tools/apps/aeapp.py writes and signs packages; docs/apps/
 * EXTERNAL-APPS.md §3 is the format's description.
 *
 * Plain stdio, so the same code runs on the device, in the simulator and in
 * host tests.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AEAPP_FORMAT   1
#define AEAPP_HEADER   16
#define AEAPP_TRAILER  104
#define AEAPP_NAME_MAX 64
#define AEAPP_KEY      32
#define AEAPP_SIG      64

typedef enum {
    AEAPP_OK,
    AEAPP_E_IO,        /* the file could not be read */
    AEAPP_E_FORMAT,    /* not a package, or a newer format, or malformed */
    AEAPP_E_UNTRUSTED, /* well formed and signed, by a key not on the list */
    AEAPP_E_SIGNATURE, /* signed by a trusted key, but not these bytes */
} aeapp_err_t;

typedef struct {
    FILE *f;              /* not owned */
    uint32_t count;       /* entries */
    uint32_t content_end; /* where the trailer starts */
    uint8_t key[AEAPP_KEY];
    uint8_t sig[AEAPP_SIG];
} aeapp_t;

typedef struct {
    char name[AEAPP_NAME_MAX + 1];
    uint32_t offset; /* of the data, from the start of the file */
    uint32_t size;
} aeapp_entry_t;

/* Check the header and trailer and that the entries fill the space between
 * them with valid, distinct names. Reads `f` from its start; keeps it. */
aeapp_err_t aeapp_open(aeapp_t *pkg, FILE *f);

/* The entry called `name`. */
bool aeapp_find(const aeapp_t *pkg, const char *name, aeapp_entry_t *out);

/* Read `entry` whole into a buffer from malloc (NUL-terminated, the NUL not
 * counted). NULL if it is larger than `max` or cannot be read. */
char *aeapp_read(const aeapp_t *pkg, const aeapp_entry_t *entry, uint32_t max);

/* Whether the trailer's key is one of `trusted` and its signature covers
 * every byte before the trailer. Reads the whole file. */
aeapp_err_t aeapp_verify(const aeapp_t *pkg, const uint8_t (*trusted)[AEAPP_KEY], size_t count);

/* Ed25519 verification of `msg`, for the known-answer tests. */
bool aeapp_ed25519_verify(const uint8_t sig[AEAPP_SIG], const uint8_t key[AEAPP_KEY], const void *msg, size_t len);

bool aeapp_name_ok(const char *name);

#ifdef __cplusplus
}
#endif
