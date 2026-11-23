#include "flipper_nfc_select.h"
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller_i.h>
#include <string.h>

static Iso14443_3aData target;

void flipper_nfc_select_target(const board_nfc_tag_t *tag)
{
    target.uid_len = 0;
    if (!tag || tag->kind != BOARD_NFC_A || (tag->uid_len != 4 && tag->uid_len != 7 && tag->uid_len != 10) ||
        (tag->uid_len == 4 && tag->uid[0] == 0x08)) {
        return;
    }
    target.uid_len = tag->uid_len;
    memcpy(target.uid, tag->uid, tag->uid_len);
    target.atqa[0] = tag->atqa;
    target.atqa[1] = tag->atqa >> 8;
    target.sak = tag->sak;
}

Iso14443_3aError flipper_nfc_unselected_activate(Iso14443_3aPoller *poller, Iso14443_3aData *data);

Iso14443_3aError iso14443_3a_poller_activate(Iso14443_3aPoller *poller, Iso14443_3aData *data)
{
    if (!target.uid_len) {
        return flipper_nfc_unselected_activate(poller, data);
    }

    if (poller->state == Iso14443_3aPollerStateActivated) {
        iso14443_3a_poller_halt(poller);
    }
    poller->state = Iso14443_3aPollerStateIdle;
    memset(poller->data, 0, sizeof *poller->data);

    /* Wake all candidates. Their ATQA responses can collide, so only a CRC-
     * checked SELECT for every UID cascade proves that the target answered.
     * This port maps SensReq to WUPA, including on the unselected path. */
    nfc_iso14443a_poller_trx_short_frame(
        poller->nfc, NfcIso14443aShortFrameSensReq, poller->rx_buffer, ISO14443_3A_FDT_LISTEN_FC);
    for (size_t at = 0, level = 0; at < target.uid_len; level++) {
        uint8_t frame[7] = {ISO14443_3A_POLLER_SEL_CMD(level), 0x70};
        const bool cascade = target.uid_len - at > 4;
        if (cascade) {
            frame[2] = ISO14443_3A_POLLER_SDD_CL;
        }
        const size_t count = cascade ? 3 : 4;
        memcpy(frame + (cascade ? 3 : 2), target.uid + at, count);
        at += count;
        frame[6] = frame[2] ^ frame[3] ^ frame[4] ^ frame[5];
        bit_buffer_copy_bytes(poller->tx_buffer, frame, sizeof frame);
        Iso14443_3aError result = iso14443_3a_poller_send_standard_frame(
            poller, poller->tx_buffer, poller->rx_buffer, ISO14443_3A_FDT_LISTEN_FC);
        if (result != Iso14443_3aErrorNone) {
            return result;
        }
        if (bit_buffer_get_size(poller->rx_buffer) != 8) {
            return Iso14443_3aErrorCommunication;
        }
        const uint8_t sak = bit_buffer_get_byte(poller->rx_buffer, 0);
        if (cascade ? !(sak & 4) : sak != target.sak) {
            return Iso14443_3aErrorColResFailed;
        }
    }
    *poller->data = target;
    if (data) {
        *data = target;
    }
    poller->state = Iso14443_3aPollerStateActivated;
    return Iso14443_3aErrorNone;
}
