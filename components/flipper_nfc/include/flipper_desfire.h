/* DESFire D40/EV1 and EV2 sessions. Legacy wire semantics follow libfreefare
 * c2b0cfa4b9fb0e4be88604f00b7a2405618d5abc (LGPL-3.0-or-later),
 * mifare_desfire{,_crypto,_key}.c; this bounded adapter uses mbedtls. */
#pragma once
#include "nfc_content.h"
#include <stdbool.h>
typedef bool (*flipper_desfire_exchange_t)(void *,const uint8_t *,size_t,uint8_t *,size_t,size_t *);
typedef void (*flipper_desfire_random_t)(void *,uint8_t *,size_t);
typedef struct {
    flipper_desfire_exchange_t exchange;
    flipper_desfire_random_t random;
    void *context,*random_context;
    const volatile bool *stop;
    nfc_desfire_cipher_t cipher;
    uint8_t key[24],iv[16],key_number;
    uint8_t ev2_mac_key[16],transaction[4];
    uint16_t counter;
    bool authenticated,ev2,d40;
} flipper_desfire_t;
void flipper_desfire_clear(flipper_desfire_t *s);
bool flipper_desfire_authenticate(flipper_desfire_t *s,const nfc_desfire_key_t *key);
/* Communication is 0=plain, 1=MAC, 3=encrypted.
 * Integrity failures return -2 and publish no plaintext. */
int flipper_desfire_read_command(flipper_desfire_t *s,const uint8_t *tx,size_t size,
    uint8_t communication,uint8_t *out,size_t capacity,size_t *got);
int flipper_desfire_ev2_write(flipper_desfire_t *s,uint8_t file,uint32_t offset,uint8_t mode,
    const uint8_t *data,size_t length);
/* CMAC with a caller-owned chaining IV; useful for independent NIST vectors. */
bool flipper_desfire_cmac(flipper_desfire_t *s,const uint8_t *data,size_t size,uint8_t mac[16]);
/* Transaction completion uses authenticated EV2 MACs. */
int flipper_desfire_ev2_transaction(flipper_desfire_t *s,bool commit);

/* PICC authentication. The caller owns the pending challenge and capabilities. */
size_t flipper_desfire_target_nonce_size(nfc_desfire_cipher_t cipher);
bool flipper_desfire_target_challenge(flipper_desfire_t *s,const nfc_desfire_key_t *key,
    bool d40,bool nonfirst,const uint8_t *challenge,uint8_t *encrypted);
/* A transaction and capabilities are supplied only for EV2First. */
bool flipper_desfire_target_accept(flipper_desfire_t *s,const uint8_t *challenge,
    const uint8_t *capabilities,const uint8_t *transaction,uint8_t token[32]);
bool flipper_desfire_legacy_protect_reply(flipper_desfire_t *s,uint8_t mode,uint8_t *data,
    size_t capacity,size_t *length);
bool flipper_desfire_ev2_check_command(flipper_desfire_t *s,const uint8_t *cmd,
                                       size_t length,size_t plain_length,uint8_t mode);
bool flipper_desfire_ev2_protect_reply(flipper_desfire_t *s,uint8_t mode,uint8_t *data,
                                      size_t capacity,size_t *length);
