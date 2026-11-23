#include "flipper_nfc_select.h"
#include "nfc_read_mode.h"
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller_i.h>
#include <assert.h>
#include <string.h>

static const uint8_t select_7[][7] = {
    {0x93, 0x70, 0x88, 0x04, 0xa1, 0x36, 0x1b},
    {0x95, 0x70, 0x0c, 0x79, 0x58, 0x80, 0xad},
};
static const uint8_t select_4[][7] = {{0x93, 0x70, 0x04, 0x82, 0xcd, 0x31, 0x7a}};
static const uint8_t (*frames)[7];
static unsigned frame_count, frame_index, wakes, halts, fallbacks;
static uint8_t final_sak;
static bool broken_crc;

NfcError nfc_iso14443a_poller_trx_short_frame(
    Nfc *nfc, NfcIso14443aShortFrame frame, BitBuffer *rx, uint32_t fwt)
{
    (void)nfc;
    (void)rx;
    (void)fwt;
    assert(frame == NfcIso14443aShortFrameSensReq);
    wakes++;
    /* The two faces can collide in the short response. SELECT must still
     * work when the intended UID is in the RF field. */
    return NfcErrorTimeout;
}

Iso14443_3aError iso14443_3a_poller_send_standard_frame(
    Iso14443_3aPoller *poller, const BitBuffer *tx, BitBuffer *rx, uint32_t fwt)
{
    (void)poller;
    (void)fwt;
    assert(frame_index < frame_count && bit_buffer_get_size(tx) == 56 &&
           !memcmp(bit_buffer_get_data(tx), frames[frame_index], 7));
    if (broken_crc) {
        return Iso14443_3aErrorWrongCrc;
    }
    const uint8_t sak = ++frame_index < frame_count ? 4 : final_sak;
    bit_buffer_copy_bytes(rx, &sak, 1);
    return Iso14443_3aErrorNone;
}

Iso14443_3aError iso14443_3a_poller_halt(Iso14443_3aPoller *poller)
{
    halts++;
    poller->state = Iso14443_3aPollerStateIdle;
    return Iso14443_3aErrorNone;
}

Iso14443_3aError flipper_nfc_unselected_activate(Iso14443_3aPoller *poller, Iso14443_3aData *data)
{
    (void)poller;
    (void)data;
    fallbacks++;
    return Iso14443_3aErrorNotPresent;
}

void test_nfc_select(void)
{
    Iso14443_3aData data = {0}, observed = {0};
    Iso14443_3aPoller poller = {
        .data = &data, .tx_buffer = bit_buffer_alloc(32), .rx_buffer = bit_buffer_alloc(32)};
    const board_nfc_tag_t type4 = {.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_TYPE4,
        .uid_len = 7,
        .uid = {4, 0xa1, 0x36, 0x0c, 0x79, 0x58, 0x80},
        .atqa = 0x44,
        .sak = 0x20};
    const board_nfc_tag_t classic = {.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_CLASSIC,
        .uid_len = 4,
        .uid = {4, 0x82, 0xcd, 0x31},
        .atqa = 4,
        .sak = 8};
    assert(!nfc_read_mode_matches(BOARD_NFC_READ_CLASSIC, type4.kind, type4.type));
    assert(nfc_read_mode_matches(BOARD_NFC_READ_CLASSIC, classic.kind, classic.type));
    assert(nfc_read_mode_matches(BOARD_NFC_READ_TYPE4A, type4.kind, type4.type));
    assert(!nfc_read_mode_matches(BOARD_NFC_READ_V, type4.kind, type4.type));

    flipper_nfc_select_target(&type4);
    frames = select_7;
    frame_count = 2;
    final_sak = 0x20;
    assert(iso14443_3a_poller_activate(&poller, &observed) == Iso14443_3aErrorNone);
    assert(observed.sak == 0x20 && observed.atqa[0] == 0x44 && observed.uid_len == 7 &&
           !memcmp(observed.uid, type4.uid, 7) && wakes == 1 && frame_index == 2);

    flipper_nfc_select_target(&classic);
    frames = select_4;
    frame_count = 1;
    frame_index = 0;
    final_sak = 0x20;
    assert(iso14443_3a_poller_activate(&poller, NULL) == Iso14443_3aErrorColResFailed && halts == 1 &&
           !data.uid_len && poller.state == Iso14443_3aPollerStateIdle);
    frame_index = 0;
    final_sak = 8;
    assert(iso14443_3a_poller_activate(&poller, &observed) == Iso14443_3aErrorNone && observed.uid_len == 4 &&
           !memcmp(observed.uid, classic.uid, 4));
    frame_index = 0;
    broken_crc = true;
    assert(iso14443_3a_poller_activate(&poller, NULL) == Iso14443_3aErrorWrongCrc && !data.uid_len);

    flipper_nfc_select_target(NULL);
    assert(iso14443_3a_poller_activate(&poller, NULL) == Iso14443_3aErrorNotPresent && fallbacks == 1);
    bit_buffer_free(poller.tx_buffer);
    bit_buffer_free(poller.rx_buffer);
}
