/* Match the native poller's compact .nfc page order. The upstream I2C listener
 * uses physical offsets for some configuration/session pages; translating at
 * this seam keeps files and live reads in one canonical model. */
#include <nfc/protocols/mf_ultralight/mf_ultralight_listener_i.h>
uint16_t mf_ultralight_i2c_provide_page_by_requested(uint16_t page, MfUltralightListener *p)
{
    const MfUltralightType type = p->data->type;
    if (type == MfUltralightTypeNTAGI2C1K) {
        if (p->sector == 0 && page >= 0xe8 && page <= 0xe9) {
            return 227 + page - 0xe8;
        }
        if (p->sector == 3 && page >= 0xf8 && page <= 0xf9) {
            return 229 + page - 0xf8;
        }
    } else if (type == MfUltralightTypeNTAGI2C2K) {
        if (p->sector == 1) {
            if (page >= 0xe8 && page <= 0xe9) {
                return 481 + page - 0xe8;
            }
            return 256 + page;
        }
        if (p->sector == 3 && page >= 0xf8 && page <= 0xf9) {
            return 483 + page - 0xf8;
        }
    } else if (type == MfUltralightTypeNTAGI2CPlus1K || type == MfUltralightTypeNTAGI2CPlus2K) {
        if (p->sector == 0 && page >= 0xec && page <= 0xed) {
            return 234 + page - 0xec;
        }
        if (p->sector == 3 && page >= 0xf8 && page <= 0xf9) {
            return 234 + page - 0xf8;
        }
        if (type == MfUltralightTypeNTAGI2CPlus2K && p->sector == 1) {
            return 236 + page;
        }
    }
    return page;
}
bool flipper_ultralight_secret_page(MfUltralightType type, uint16_t page, unsigned sector)
{
    return sector == 0 && mf_ultralight_is_page_pwd_or_pack(type, page);
}

/* A NAK also has no CRC. Require the actual four-bit ACK before sending the
 * sector packet; otherwise a failed selection can leave sector 0 active. */
#include <nfc/protocols/mf_ultralight/mf_ultralight_poller_i.h>
MfUltralightError mf_ultralight_poller_read_page_from_sector(
    MfUltralightPoller *p, uint8_t sector, uint8_t page, MfUltralightPageReadCommandData *data)
{
    const uint8_t select[] = {0xc2, 0xff};
    bit_buffer_copy_bytes(p->tx_buffer, select, sizeof select);
    Iso14443_3aError e = iso14443_3a_poller_send_standard_frame(
        p->iso14443_3a_poller, p->tx_buffer, p->rx_buffer, MF_ULTRALIGHT_POLLER_STANDARD_FWT_FC);
    if (e != Iso14443_3aErrorWrongCrc || bit_buffer_get_size(p->rx_buffer) != 4 ||
        (bit_buffer_get_byte(p->rx_buffer, 0) & 15) != 10) {
        return MfUltralightErrorProtocol;
    }
    const uint8_t packet[] = {sector, 0, 0, 0};
    bit_buffer_copy_bytes(p->tx_buffer, packet, sizeof packet);
    e = iso14443_3a_poller_send_standard_frame(
        p->iso14443_3a_poller, p->tx_buffer, p->rx_buffer, MF_ULTRALIGHT_POLLER_STANDARD_FWT_FC);
    /* NXP's second phase succeeds by remaining silent. */
    if (e != Iso14443_3aErrorTimeout) {
        return MfUltralightErrorProtocol;
    }
    return mf_ultralight_poller_read_page(p, page, data);
}
