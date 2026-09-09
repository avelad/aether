/* NFC on the ST25R3916, Phase 1: find a tag and read it.
 *
 * The chip is the one the Flipper Zero uses, and on this device it rides the
 * keyboard expansion -- so everything here is gated on the accessory being
 * present, and board_keyboard_probe() is what brought the chip up. It is left
 * asleep between reads (InitKeyboardExpansion parks the whole accessory in
 * sleep), and a read wakes it for as long as the field is on.
 *
 * WHY THE GLUE IS HERE. The RFAL C stack is a component the LILYGO driver
 * already pulls in; the app cannot include it without the board's chip handle,
 * and the board is the layer that owns Driver::GetInstance(). So the app gets a
 * handful of C functions and a plain struct, and never sees a ReturnCode.
 *
 * ONE TASK. rfalNfc* is a single global state machine driven by
 * rfalNfcWorker(); two callers is two hands on one steering wheel. The app
 * drives it from the LVGL task and nothing else calls in while a read is open.
 */
#include "board.h"

#if BOARD_IS_BASE

#include <string.h>

#include "esp_log.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "rfal_nfc.h"
#include "rfal_nfca.h"
#include "rfal_t2t.h"
#include "rfal_nfcv.h"
#include "rfal_st25tb.h"
}

using Driver = lilygo_device_driver::TDisplayP4Driver;

static const char *TAG = "board_nfc";

/* The RFAL device the last poll activated, kept so read_dump() knows what it is
 * talking to without the app carrying RFAL types around. */
static rfalNfcDevice *s_dev;
static bool s_field_on;

static bool nfc_chip_ready()
{
    auto &d = Driver::GetInstance();
    return d.IsTca8418Ready() && d.chip().st25r3916 != nullptr &&
           d.chip().st25r3916->initialized();
}

/* SAK/ATQA -> the type a person recognises. The RF family is not enough:
 * Ultralight and Classic are both "NFC-A, T2T configuration", and the SAK is
 * what tells them apart (Classic sets bit 3; Ultralight's SAK is 0x00). */
static board_nfc_type_t type_of(const rfalNfcDevice *dev)
{
    switch (dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA: {
        const uint8_t sak = dev->dev.nfca.selRes.sak;
        if (rfalNfcaIsSelResT4T(&dev->dev.nfca.selRes)) return BOARD_NFC_T_DESFIRE;
        if (sak & 0x08U) return BOARD_NFC_T_CLASSIC;   /* Classic 1K/4K/Mini */
        return BOARD_NFC_T_ULTRALIGHT;                 /* Ultralight / NTAG   */
    }
    case RFAL_NFC_LISTEN_TYPE_NFCV:   return BOARD_NFC_T_ISO15693;
    case RFAL_NFC_LISTEN_TYPE_ST25TB: return BOARD_NFC_T_ST25TB;
    default:                          return BOARD_NFC_T_UNKNOWN;
    }
}

static board_nfc_kind_t kind_of(const rfalNfcDevice *dev)
{
    switch (dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA:   return BOARD_NFC_A;
    case RFAL_NFC_LISTEN_TYPE_NFCB:   return BOARD_NFC_B;
    case RFAL_NFC_LISTEN_TYPE_NFCF:   return BOARD_NFC_F;
    case RFAL_NFC_LISTEN_TYPE_NFCV:   return BOARD_NFC_V;
    case RFAL_NFC_LISTEN_TYPE_ST25TB: return BOARD_NFC_ST25TB;
    default:                          return BOARD_NFC_NONE;
    }
}

extern "C" bool board_nfc_read_start(void)
{
    if (!nfc_chip_ready()) return false;
    auto &d = Driver::GetInstance();

    /* The radios on the accessory share one antenna path; the field needs the
     * chip awake and out of the sleep the accessory init left it in. */
    if (!d.SetSt25r3916OperatingMode(
            Driver::St25r3916OperatingMode::kActive)) {
        ESP_LOGE(TAG, "the NFC chip would not wake");
        return false;
    }

    rfalNfcDiscoverParam p;
    rfalNfcDefaultDiscParams(&p);
    /* Everything the reader can identify. AP2P and Listen are for later phases
     * (peer-to-peer and card emulation) and are deliberately off. */
    p.techs2Find = RFAL_NFC_POLL_TECH_A | RFAL_NFC_POLL_TECH_B |
                   RFAL_NFC_POLL_TECH_F | RFAL_NFC_POLL_TECH_V |
                   RFAL_NFC_POLL_TECH_ST25TB;
    p.totalDuration = 200U;    /* one poll+listen cycle; the app polls us */

    if (rfalNfcDiscover(&p) != RFAL_ERR_NONE) {
        ESP_LOGE(TAG, "discovery would not start");
        d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
        return false;
    }
    s_dev = NULL;
    s_field_on = true;
    return true;
}

extern "C" bool board_nfc_poll(board_nfc_tag_t *out)
{
    if (!s_field_on || out == NULL || !nfc_chip_ready()) return false;
    auto &d = Driver::GetInstance();

    d.chip().st25r3916->NfcWorker();          /* runs rfalNfcWorker() once */

    if (rfalNfcGetState() != RFAL_NFC_STATE_ACTIVATED) return false;
    rfalNfcDevice *dev = NULL;
    if (rfalNfcGetActiveDevice(&dev) != RFAL_ERR_NONE || dev == NULL) return false;

    s_dev = dev;
    memset(out, 0, sizeof *out);
    out->kind = kind_of(dev);
    out->type = type_of(dev);
    out->uid_len = dev->nfcidLen > sizeof out->uid ? (uint8_t)sizeof out->uid
                                                    : dev->nfcidLen;
    if (dev->nfcid && out->uid_len) memcpy(out->uid, dev->nfcid, out->uid_len);
    if (dev->type == RFAL_NFC_LISTEN_TYPE_NFCA) {
        /* ATQA is the two SENS_RES bytes, little-endian on the wire. */
        out->atqa = (uint16_t)dev->dev.nfca.sensRes.anticollisionInfo |
                    ((uint16_t)dev->dev.nfca.sensRes.platformInfo << 8);
        out->sak = dev->dev.nfca.selRes.sak;
    }
    /* Ultralight, NFC-V and ST25TB are read as bytes in Phase 1; Classic needs
     * Crypto1 (Phase 3), and a bare-UID card has nothing more to give. */
    out->writable = (out->type == BOARD_NFC_T_ULTRALIGHT ||
                     out->type == BOARD_NFC_T_ISO15693 ||
                     out->type == BOARD_NFC_T_ST25TB);
    return true;
}

/* T2T: 4-byte pages, read 4 at a time (a READ returns 16 bytes). */
static size_t dump_t2t(uint8_t *buf, size_t cap)
{
    size_t n = 0;
    for (uint8_t blk = 0; n + 16 <= cap && blk < 64; blk += 4) {
        uint8_t rx[16];
        uint16_t got = 0;
        if (rfalT2TPollerRead(blk, rx, sizeof rx, &got) != RFAL_ERR_NONE) break;
        if (got == 0) break;
        const size_t take = got < 16 ? got : 16;
        memcpy(buf + n, rx, take);
        n += take;
    }
    return n;
}

/* NFC-V: single blocks, block size announced by the tag; read until a block
 * refuses, which is how the end of a tag with no known size is found. */
static size_t dump_nfcv(const rfalNfcDevice *dev, uint8_t *buf, size_t cap)
{
    size_t n = 0;
    for (uint16_t blk = 0; n < cap && blk < 256; blk++) {
        uint8_t rx[32];
        uint16_t got = 0;
        /* Addressed read: the flag and the UID pin it to this tag, so a second
         * tag in the field cannot answer. */
        if (rfalNfcvPollerReadSingleBlock(0x20, dev->nfcid, (uint8_t)blk,
                                          rx, sizeof rx, &got) != RFAL_ERR_NONE)
            break;
        if (got <= 1) break;                 /* first byte is the flags */
        const size_t take = (got - 1) < (cap - n) ? (size_t)(got - 1) : (cap - n);
        memcpy(buf + n, rx + 1, take);
        n += take;
    }
    return n;
}

static size_t dump_st25tb(uint8_t *buf, size_t cap)
{
    size_t n = 0;
    for (uint8_t blk = 0; n + 4 <= cap && blk < 64; blk++) {
        rfalSt25tbBlock b;
        if (rfalSt25tbPollerReadBlock(blk, &b) != RFAL_ERR_NONE) break;
        memcpy(buf + n, b, sizeof b);        /* 4 bytes per block */
        n += sizeof b;
    }
    return n;
}

extern "C" size_t board_nfc_read_dump(uint8_t *buf, size_t cap)
{
    if (buf == NULL || cap == 0 || s_dev == NULL || !nfc_chip_ready()) return 0;
    switch (s_dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA:
        /* Only the Ultralight/NTAG family is plain-byte readable; Classic is
         * Phase 3, T4T is APDU-only. */
        return type_of(s_dev) == BOARD_NFC_T_ULTRALIGHT ? dump_t2t(buf, cap) : 0;
    case RFAL_NFC_LISTEN_TYPE_NFCV:   return dump_nfcv(s_dev, buf, cap);
    case RFAL_NFC_LISTEN_TYPE_ST25TB: return dump_st25tb(buf, cap);
    default:                          return 0;
    }
}

extern "C" void board_nfc_stop(void)
{
    if (!s_field_on) return;
    s_field_on = false;
    s_dev = NULL;
    if (!nfc_chip_ready()) return;
    auto &d = Driver::GetInstance();
    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_IDLE);
    d.chip().st25r3916->NfcWorker();           /* let the deactivation run */
    d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
}

#else  /* AIR: no expansion NFC */

extern "C" bool   board_nfc_read_start(void) { return false; }
extern "C" bool   board_nfc_poll(board_nfc_tag_t *o) { (void)o; return false; }
extern "C" size_t board_nfc_read_dump(uint8_t *b, size_t c) { (void)b; (void)c; return 0; }
extern "C" void   board_nfc_stop(void) {}

#endif
