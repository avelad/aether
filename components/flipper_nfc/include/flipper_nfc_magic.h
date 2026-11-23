/* Bounded Magic-card protocol seam. Wire references and independent vectors
 * are documented in test/host/fixtures/nfc-magic-vectors.md. */
#pragma once
#include "board.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *context;
    /* Standard frames add/check CRC-A at the transport. Four-bit ACKs have no
     * CRC; raw seven/eight-bit backdoor frames bypass CRC entirely. */
    bool (*exchange)(void *, const uint8_t *, size_t, bool, uint8_t *, size_t, size_t *);
    const volatile bool *stop;
    volatile uint16_t *verified, *total;
} flipper_magic_io_t;

bool flipper_magic_source_valid(const board_nfc_tag_t *, const uint8_t *, size_t);
bool flipper_magic_gen1_open(const flipper_magic_io_t *, bool, board_nfc_tag_t *);
bool flipper_magic_gen4_probe(const flipper_magic_io_t *, const uint8_t[4], board_nfc_magic_target_t *);
bool flipper_magic_gen2_ats(const uint8_t *, size_t);
bool flipper_magic_clone_raw(const flipper_magic_io_t *, const board_nfc_magic_target_t *, const uint8_t[4],
    const board_nfc_tag_t *, const uint8_t *, size_t);
typedef enum {
    FLIPPER_MAGIC_AUTH,
    FLIPPER_MAGIC_READ,
    FLIPPER_MAGIC_WRITE
} flipper_magic_classic_action_t;
typedef struct {
    void *context;
    /* Each transaction activates and checks expected_uid before authenticating.
     * A successful block-0 write switches expected_uid to the source identity. */
    bool (*transaction)(void *, flipper_magic_classic_action_t, unsigned, bool, const uint8_t[6], uint8_t[16],
        const board_nfc_tag_t *);
    const volatile bool *stop;
    volatile uint16_t *verified, *total;
} flipper_magic_classic_io_t;
bool flipper_magic_clone_gen2(const flipper_magic_classic_io_t *, const board_nfc_tag_t *, const uint8_t *,
    size_t, const board_nfc_tag_t *, const uint8_t *);

/* Board-facing runners own the HAL for the duration of each call. */
/* One bounded, UID-pinned discovery pass, with no dictionary or write probes.
 * Gen4 uses the default password and revision query only. False means the
 * selected card could not be observed, rather than proof it is non-magic. */
bool flipper_magic_identify(const board_nfc_tag_t *, const volatile bool *, board_nfc_magic_kind_t *);
bool flipper_magic_detect(const uint8_t[4], const volatile bool *, board_nfc_magic_target_t *);
bool flipper_magic_clone(const board_nfc_magic_target_t *, const uint8_t[4], const board_nfc_tag_t *,
    const uint8_t *, size_t, const uint8_t *, const volatile bool *, volatile uint16_t *, volatile uint16_t *,
    bool *attempted);
#ifdef __cplusplus
}
#endif
