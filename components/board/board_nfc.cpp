/* NFC discovery, memory reads, verified restoration and NFC-A emulation.
 *
 * The chip is the one the Flipper Zero uses, and on this device it rides the
 * keyboard expansion on V1/V2, or onboard I2C on AIR, and it is
 * only active inside the NFC app (board_nfc_read_start wakes it,
 * board_nfc_stop sleeps it).
 *
 * DRIVEN ON A DEDICATED TASK, AT 1 ms, and that is not a detail. rfalNfcWorker()
 * advances a state machine whose RF exchanges have windows of a few
 * milliseconds; ticked from the LVGL timer in 30 ms bursts with 20 ms gaps,
 * the anticollision of NFC-B/F/V cards dies in those gaps -- only NFC-A, the
 * simplest and fastest, survives. LILYGO's own
 * firmware runs the worker in a task calling it every 1 ms, and that is exactly
 * what this does: the task owns RFAL, and the app reads a mutex-protected result.
 *
 * WHY BOARD, NOT THE APP. The RFAL C stack is a component the app cannot include
 * without the board's chip handle, so the board owns the task and the app gets a
 * handful of C functions and a plain struct.
 */
#include "board.h"
#include "sdkconfig.h"

/* Derived here from the CONFIG, because board.cpp's macros are file-local --
 * undefined it would compile the AIR stub on a base board, and every NFC call
 * would return false.
 *
 * THE READER RIDES THE KEYBOARD EXPANSION, and both T-Display-P4 revisions
 * take it: the driver shares it between V1 and V2 with only the pins
 * differing (V2: CS 28, IRQ 27), so there is no version test.
 *
 * AIR has the same chip onboard over I2C, with no keyboard dependency. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) || defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#define BOARD_HAS_NFC 1
#else
#define BOARD_HAS_NFC 0
#endif

#if BOARD_HAS_NFC

#include <algorithm>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_log.h"
#include <mbedtls/platform_util.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "img_j2k.h"
#include "rfal_nfc.h"
#include "rfal_nfca.h"
#include "rfal_t2t.h"
#include "rfal_nfcv.h"
#include "rfal_nfcf.h"
#include "rfal_st25tb.h"
#include "rfal_rf.h"
#include "rfal_utils.h"
}

#include "flipper_nfc_mfc.h"
#include "flipper_nfc_v.h"
#include "flipper_nfc_felica.h"
#include "flipper_nfc_file.h"
#include "esp_random.h"
#include "flipper_nfc_signal.h"
#include "flipper_nfc_type4.h"
#include "flipper_nfc_ultralight.h"
#include "flipper_nfc_ul_unlock.h"
#include "flipper_nfc_emu.h"
#include "flipper_nfc_magic.h"
#include "flipper_nfc_select.h"
#include "nfc_read_mode.h"

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
using Driver = lilygo_device_driver::TDisplayP4AirDriver;
#define NFC_ACTIVE(d) nfc_air_mode(d, true)
#define NFC_SLEEP(d)  nfc_air_mode(d, false)
#else
using Driver = lilygo_device_driver::TDisplayP4Driver;
/* Expand to the existing driver calls on V1/V2; no extra wrapper is linked. */
#define NFC_ACTIVE(d) (d).SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kActive)
#define NFC_SLEEP(d)  (d).SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep)
#endif

/* flipper_hal_nfc_irq.c carries the IRQ pin as a bare number (it is C and has
 * no business including the C++ driver header); this keeps the two in step. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
static_assert(lilygo_device_driver::t_display_p4_air::gpio::st25r3916::kInt == 13,
    "NFC IRQ moved: update NFC_IRQ_GPIO in components/flipper_nfc/hal/flipper_hal_nfc_irq.c");
#elif defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
static_assert(lilygo_device_driver::t_display_p4::keyboard_expansion::gpio::t_mix_rf::st25r3916::kInt == 27,
    "NFC IRQ moved: update NFC_IRQ_GPIO in components/flipper_nfc/hal/flipper_hal_nfc_irq.c");
#else
static_assert(lilygo_device_driver::t_display_p4::keyboard_expansion::gpio::t_mix_rf::st25r3916::kInt == 26,
    "NFC IRQ moved: update NFC_IRQ_GPIO in components/flipper_nfc/hal/flipper_hal_nfc_irq.c");
#endif

#if !defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
static_assert(lilygo_device_driver::t_display_p4::keyboard_expansion::gpio::t_mix_rf::st25r3916::kMosi == 3,
    "NFC transparent TX uses the board SPI MOSI pin");
#endif

static const char *TAG = "board_nfc";

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
static bool nfc_air_mode(Driver &d, bool active)
{
    if (!d.IsSt25r3916Ready()) {
        return !active;
    }
    const ReturnCode result =
        active ? d.chip().st25r3916->StopLowPowerMode() : d.chip().st25r3916->StartLowPowerMode();
    if (result != RFAL_ERR_NONE) {
        ESP_LOGW(TAG, "onboard NFC power mode failed: %u", (unsigned)result);
    }
    return result == RFAL_ERR_NONE;
}
#endif

/* LILYGO's proven figures. */
#define DISCOVERY_DURATION_MS 500
#define ACTIVE_HOLD_MS        100    /* keep a found card before re-arming */
#define RESTART_DELAY_MS      50
#define DUMP_MAX              8192

/* --- the shared result, written by the task and read by the app ---------- */
static SemaphoreHandle_t s_mutex;
static TaskHandle_t s_task;
static volatile bool s_stop;
static flipper_passport_capture_t s_passport;

static void clear_passport()
{
    if (s_passport.image) {
        mbedtls_platform_zeroize(s_passport.image, s_passport.image_size);
    }
    if (s_passport.fields.pixels) {
        mbedtls_platform_zeroize(s_passport.fields.pixels, s_passport.fields.bytes);
    }
    free(s_passport.image);
    free(s_passport.fields.pixels);
    mbedtls_platform_zeroize(&s_passport, sizeof s_passport);
}
static volatile bool s_reading;
static board_nfc_read_mode_t s_read_mode;

static board_nfc_tag_t s_tag;          /* the last card seen                  */
EXT_RAM_BSS_ATTR static uint8_t s_dump[DUMP_MAX];
static size_t s_dump_len;
static bool s_new;          /* a card not yet handed to the app    */

/* For the keyboard LEDs (board_nfc_activity). Every task above shares s_task,
 * so "is the chip on" is s_task; what it is doing needs one more bit, and the
 * events are counted where they happen. */
static volatile uint32_t s_events;      /* cards read, writes finished         */
static volatile bool s_emulating;   /* emu_task, rather than a reader      */

static bool nfc_chip_ready()
{
    auto &d = Driver::GetInstance();
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    return d.IsSt25r3916Ready();
#else
    return d.IsTca8418Ready() && d.chip().st25r3916 != nullptr && d.chip().st25r3916->initialized();
#endif
}

static board_nfc_type_t type_of(const rfalNfcDevice *dev)
{
    switch (dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA: {
        const uint8_t sak = dev->dev.nfca.selRes.sak;
        if (rfalNfcaIsSelResT4T(&dev->dev.nfca.selRes)) {
            return BOARD_NFC_T_TYPE4;
        }
        if (sak & 0x08U) {
            return BOARD_NFC_T_CLASSIC;
        }
        return BOARD_NFC_T_ULTRALIGHT;
    }
    case RFAL_NFC_LISTEN_TYPE_NFCV:
        return BOARD_NFC_T_ISO15693;
    case RFAL_NFC_LISTEN_TYPE_NFCB:
        return dev->rfInterface == RFAL_NFC_INTERFACE_ISODEP ? BOARD_NFC_T_TYPE4 : BOARD_NFC_T_UNKNOWN;
    case RFAL_NFC_LISTEN_TYPE_ST25TB:
        return BOARD_NFC_T_ST25TB;
    default:
        return BOARD_NFC_T_UNKNOWN;
    }
}

static board_nfc_kind_t kind_of(const rfalNfcDevice *dev)
{
    switch (dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA:
        return BOARD_NFC_A;
    case RFAL_NFC_LISTEN_TYPE_NFCB:
        return BOARD_NFC_B;
    case RFAL_NFC_LISTEN_TYPE_NFCF:
        return BOARD_NFC_F;
    case RFAL_NFC_LISTEN_TYPE_NFCV:
        return BOARD_NFC_V;
    case RFAL_NFC_LISTEN_TYPE_ST25TB:
        return BOARD_NFC_ST25TB;
    default:
        return BOARD_NFC_NONE;
    }
}

static bool nfc_a_subtype(board_nfc_read_mode_t mode)
{
    return mode == BOARD_NFC_READ_CLASSIC || mode == BOARD_NFC_READ_ULTRALIGHT ||
           mode == BOARD_NFC_READ_DESFIRE || mode == BOARD_NFC_READ_TYPE4A;
}

static bool discovery_candidate(const rfalNfcDevice *dev, board_nfc_type_t *type)
{
    *type = type_of(dev);
    const auto kind = kind_of(dev);
    if (kind == BOARD_NFC_A && nfc_a_subtype(s_read_mode)) {
        const auto &a = dev->dev.nfca;
        const bool iso_dep = a.type == RFAL_NFCA_T4T || a.type == RFAL_NFCA_T4T_NFCDEP;
        switch (s_read_mode) {
        case BOARD_NFC_READ_CLASSIC:
            if (!(a.selRes.sak & 8)) {
                return false;
            }
            *type = BOARD_NFC_T_CLASSIC;
            return true;
        case BOARD_NFC_READ_ULTRALIGHT:
            return a.type == RFAL_NFCA_T2T && a.selRes.sak == 0;
        default:
            *type = BOARD_NFC_T_TYPE4;
            return iso_dep;
        }
    }
    return nfc_read_mode_matches(s_read_mode, kind, *type);
}

static bool rfal_isodep_exchange(
    void *context, const uint8_t *tx, size_t size, uint8_t *out, size_t cap, size_t *got);

static uint8_t s_read_next;
static void discovery_notify(rfalNfcState state)
{
    if (state == RFAL_NFC_STATE_POLL_TECHDETECT) {
        s_read_next = 0;
    }
}

static void select_discovery_candidate()
{
    rfalNfcDevice *devices = nullptr;
    uint8_t count = 0;
    if (rfalNfcGetDevicesFound(&devices, &count) == RFAL_ERR_NONE) {
        while (s_read_next < count) {
            uint8_t index = s_read_next++;
            board_nfc_type_t type = BOARD_NFC_T_UNKNOWN;
            if (discovery_candidate(devices + index, &type) && rfalNfcSelect(index) == RFAL_ERR_NONE) {
                return;
            }
        }
    }
    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_DISCOVERY);
}

/* --- the dumps, run on the task while the card is activated --------------- */

static bool t2t_version(uint8_t version[8], nfc_t2t_geometry_t *geometry)
{
    uint8_t cmd = 0x60;
    uint16_t got = 0;
    return rfalTransceiveBlockingTxRx(
               &cmd, 1, version, 8, &got, RFAL_TXRX_FLAGS_DEFAULT, rfalConvMsTo1fc(5U)) == RFAL_ERR_NONE &&
           got == 8 && nfc_t2t_geometry(version, geometry);
}

static size_t dump_t2t(uint8_t *buf, size_t cap, uint16_t pages)
{
    size_t n = 0;
    for (uint16_t p = 0; p < pages && !s_stop; p += 4) {
        /* READ returns four pages and can wrap at the end of memory. Anchor
         * the final read inside the tag, then copy only its remaining pages. */
        uint16_t first = p + 4 > pages ? pages - 4 : p;
        uint8_t rx[16];
        uint16_t got = 0;
        if (rfalT2TPollerRead((uint8_t)first, rx, sizeof rx, &got) != RFAL_ERR_NONE || got != 16) {
            break;
        }
        size_t take = (pages - p < 4 ? pages - p : 4) * 4;
        if (n + take > cap) {
            break;
        }
        memcpy(buf + n, rx + (p - first) * 4, take);
        n += take;
    }
    return n;
}

static bool v_geometry(const uint8_t *uid, uint16_t *blocks, uint8_t *size, board_nfc_tag_t *tag = nullptr)
{
    uint8_t rx[32];
    uint16_t got = 0;
    bool ok = rfalNfcvPollerGetSystemInformation(0x02, uid, rx, sizeof rx, &got) == RFAL_ERR_NONE &&
              nfc_v_geometry(rx, got, blocks, size);
    if (ok && tag) {
        tag->v_flags = rx[1] & 15;
        size_t at = 10;
        if ((rx[1] & 1) && at < got) {
            tag->dsfid = rx[at++];
        }
        if ((rx[1] & 2) && at < got) {
            tag->afi = rx[at++];
        }
        if (rx[1] & 4) {
            at += 2;
        }
        if ((rx[1] & 8) && at < got) {
            tag->ic_ref = rx[at];
        }
    }
    return ok;
}

/* RFAL adds addressed UID and ISO15693 CRC, and removes response CRC. */
static bool v_command(uint8_t command, const uint8_t *uid, const uint8_t *data, size_t size, uint8_t *rx,
    size_t cap, uint16_t *got)
{
    return !s_stop &&
           rfalNfcvPollerTransceiveReq(command, 0x02, 0x04, uid, data, size, rx, cap, got) == RFAL_ERR_NONE &&
           *got > 0 && !(rx[0] & 1);
}
static bool v_set_password(const uint8_t *uid, unsigned type, uint32_t password, const uint8_t random[2])
{
    if (type >= 5) {
        return false;
    }
    uint8_t request[5];
    uint8_t rx[8];
    uint16_t got = 0;
    request[0] = 1u << type;
    flipper_nfc_v_password(password, random, request + 1);
    const bool ok = v_command(0xb3, uid, request, sizeof request, rx, sizeof rx, &got) && got == 1;
    mbedtls_platform_zeroize(request, sizeof request);
    return ok;
}
static bool v_auth(const uint8_t *uid, unsigned type, uint32_t password)
{
    uint8_t rx[8];
    uint16_t got = 0;
    return v_command(0xb2, uid, nullptr, 0, rx, sizeof rx, &got) && got == 3 &&
           v_set_password(uid, type, password, rx + 1);
}
static void v_metadata(const uint8_t *uid, board_nfc_tag_t *t)
{
    if (!flipper_nfc_v_identify(t)) {
        return;
    }
    uint8_t rx[40];
    uint16_t got = 0;
    if (t->slix_type == 3) {
        if (v_command(0xab, uid, nullptr, 0, rx, sizeof rx, &got) && got == 8) {
            t->slix_system_info = true;
            t->slix_pointer = rx[1];
            t->slix_condition = rx[2];
            t->v_lock_dsfid = rx[3] & 4;
            t->v_lock_afi = rx[3] & 1;
            t->slix_lock_eas = rx[3] & 2;
            t->slix_lock_ppl = rx[3] & 8;
        }
        if (v_command(0xbd, uid, nullptr, 0, rx, sizeof rx, &got) && got == 33) {
            memcpy(t->signature, rx + 1, 32);
            t->slix_signature = true;
        }
    }
}
static size_t dump_nfcv(
    const uint8_t *uid, uint8_t *buf, size_t cap, uint16_t blocks, uint8_t size, board_nfc_tag_t *t = nullptr)
{
    size_t n = 0;
    for (uint16_t block = 0; block < blocks && block < 256 && !s_stop; block++) {
        uint8_t rx[34];
        uint16_t got = 0;
        if (rfalNfcvPollerReadSingleBlock(0x02, uid, (uint8_t)block, rx, sizeof rx, &got) != RFAL_ERR_NONE ||
            got < 2 || got > 33 || (rx[0] & 1)) {
            break;
        }
        if (!size) {
            size = got - 1;
        }
        if (got != size + 1 || n + size > cap) {
            break;
        }
        memcpy(buf + n, rx + 1, size);
        n += size;
    }
    if (t && t->blocks) {
        for (unsigned first = 0; first < t->blocks && first < 256 && !s_stop; first += 32) {
            unsigned count = t->blocks - first;
            if (count > 32) {
                count = 32;
            }
            uint8_t args[2] = {(uint8_t)first, (uint8_t)(count - 1)};
            uint8_t rx[33];
            uint16_t got = 0;
            if (rfalNfcvPollerTransceiveReq(
                    0x2c, 0x02, RFAL_NFCV_PARAM_SKIP, uid, args, 2, rx, sizeof rx, &got) != RFAL_ERR_NONE ||
                got != count + 1 || (rx[0] & 1)) {
                /* Some tags expose security only with the READ option flag. */
                for (unsigned b = first; b < t->blocks && b < 256 && !s_stop; b++) {
                    uint8_t option[34];
                    got = 0;
                    if (rfalNfcvPollerReadSingleBlock(0x42, uid, (uint8_t)b, option, sizeof option, &got) !=
                            RFAL_ERR_NONE ||
                        got != t->block_size + 2 || (option[0] & 1)) {
                        break;
                    }
                    t->v_security[b] = option[1];
                    t->v_security_count = b + 1;
                }
                break;
            }
            memcpy(t->v_security + first, rx + 1, count);
            t->v_security_count = first + count;
        }
    }
    return n;
}

static size_t dump_st25tb(uint8_t *buf, size_t cap, unsigned blocks)
{
    size_t n = 0;
    for (unsigned blk = 0; n + 4 <= cap && blk < blocks && !s_stop; blk++) {
        rfalSt25tbBlock b;
        if (rfalSt25tbPollerReadBlock(blk, &b) != RFAL_ERR_NONE) {
            break;
        }
        memcpy(buf + n, b, sizeof b);
        n += sizeof b;
    }
    return n;
}

/* RFAL inserts LEN during NFC-F TX and strips the received CRC. */
static bool felica_exchange(
    void *, const uint8_t *tx, size_t length, uint8_t *rx, size_t capacity, size_t *received)
{
    uint16_t got = 0;
    const ReturnCode status = rfalTransceiveBlockingTxRx(const_cast<uint8_t *>(tx + 1), length - 1, rx,
        capacity, &got, RFAL_TXRX_FLAGS_DEFAULT, rfalConvMsTo1fc(20U));
    *received = got;
    return status == RFAL_ERR_NONE;
}

/* THE SAME CARD, HELD, IS NOT NEWS. The task re-activates a card every ~100 ms
 * for as long as it sits on the reader; without this the app would rebuild its
 * result screen ten times a second. Only a DIFFERENT card (or the same one
 * re-presented after it left the field) counts as new. */
static uint8_t s_last_uid[10];
static uint8_t s_last_uid_len;
static board_nfc_type_t s_last_type;
static bool s_have_last;

static bool same_as_last(const board_nfc_tag_t *t)
{
    return s_have_last && s_last_type == t->type && s_last_uid_len == t->uid_len &&
           memcmp(s_last_uid, t->uid, t->uid_len) == 0;
}

/* What anticollision told us: kind, UID in reading order, and the protocol bytes. */
static board_nfc_tag_t tag_identity(const rfalNfcDevice *dev, board_nfc_type_t type)
{
    board_nfc_tag_t t = {};
    t.kind = kind_of(dev);
    t.type = type;
    t.uid_len = dev->nfcidLen > sizeof t.uid ? (uint8_t)sizeof t.uid : dev->nfcidLen;
    if (dev->nfcid && t.uid_len) {
        memcpy(t.uid, dev->nfcid, t.uid_len);
    }
    if (dev->type == RFAL_NFC_LISTEN_TYPE_NFCA) {
        t.atqa = (uint16_t)dev->dev.nfca.sensRes.anticollisionInfo |
                 ((uint16_t)dev->dev.nfca.sensRes.platformInfo << 8);
        t.sak = dev->dev.nfca.selRes.sak;
    }
    if (t.kind == BOARD_NFC_V || t.kind == BOARD_NFC_ST25TB) {
        for (unsigned i = 0; i < t.uid_len / 2; i++) {
            uint8_t v = t.uid[i];
            t.uid[i] = t.uid[t.uid_len - 1 - i];
            t.uid[t.uid_len - 1 - i] = v;
        }
    }
    if (t.kind == BOARD_NFC_B) {
        memcpy(t.protocol_data, &dev->dev.nfcb.sensbRes.appData, 4);
        memcpy(t.protocol_data + 4, &dev->dev.nfcb.sensbRes.protInfo, 3);
    }
    if (t.kind == BOARD_NFC_F) {
        memcpy(t.protocol_data, dev->dev.nfcf.sensfRes.PAD0, 8);
    }
    return t;
}

/* Reads what this kind of tag exposes without keys; returns the bytes captured. */
static size_t capture_memory(const rfalNfcDevice *dev, board_nfc_tag_t *t, uint8_t *dump, size_t cap)
{
    size_t dlen = 0;
    if (t->type == BOARD_NFC_T_ULTRALIGHT) {
        nfc_t2t_geometry_t g;
        if (t2t_version(t->version, &g)) {
            t->blocks = g.pages;
            t->block_size = 4;
            t->ultralight_identified = nfc_ul_version_type(t->version, &t->ultralight_type);
            /* PWD/PACK read as zeros without revealing their real values.
             * Discovery captures the known prefix; native authentication fills
             * the secret pages before memory emulation or magic cloning. */
            dlen = dump_t2t(dump, cap, g.pages - 2);
            t->writable = dlen >= (size_t)g.user_end * 4;
        } else {
            memset(t->version, 0, sizeof t->version);
            /* Other variants require native classification and sector-aware reads. */
        }
    } else if (flipper_felica_lite_s(t)) {
        if (flipper_felica_capture(t, dump, nullptr, nullptr, felica_exchange, nullptr, &s_stop, nullptr)) {
            dlen = NFC_F_DUMP_BYTES;
        }
    } else if (t->kind == BOARD_NFC_F) {
        dlen = flipper_felica_transit_capture(t, dump, cap, felica_exchange, nullptr, &s_stop);
    } else if (t->type == BOARD_NFC_T_ISO15693) {
        if (v_geometry(dev->nfcid, &t->blocks, &t->block_size, t)) {
            v_metadata(dev->nfcid, t);
            dlen = dump_nfcv(dev->nfcid, dump, cap, t->blocks, t->block_size, t);
            t->writable = dlen == (size_t)t->blocks * t->block_size;
        } else {
            v_metadata(dev->nfcid, t);
            /* A bounded read can still capture memory without system info;
             * the unknown geometry never enables restoration. */
            t->blocks = 0;
            t->block_size = 0;
            dlen = dump_nfcv(dev->nfcid, dump, cap, 256, 0);
        }
    } else if (t->type == BOARD_NFC_T_ST25TB) {
        if (flipper_nfc_st25tb_info(t->uid, &t->st25tb_type, &t->blocks)) {
            t->block_size = 4;
            dlen = dump_st25tb(dump, cap, t->blocks);
            rfalSt25tbBlock otp;
            if (t->st25tb_type == 0) {
                t->system_otp = 0;
                t->system_otp_read = true;
            } else if (rfalSt25tbPollerReadBlock(0xff, &otp) == RFAL_ERR_NONE) {
                memcpy(&t->system_otp, otp, 4);
                t->system_otp_read = true;
            }
        }
    }
    return dlen;
}

/* Probes a Classic or Ultralight for magic backdoors; true when that rebuilt the chip. */
static bool magic_handoff(board_nfc_tag_t *t)
{
    bool handoff = false;
    if (!s_stop && t->kind == BOARD_NFC_A &&
        (t->type == BOARD_NFC_T_CLASSIC || t->type == BOARD_NFC_T_ULTRALIGHT)) {
        auto &d = Driver::GetInstance();
        rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_IDLE);
        for (unsigned wait = 0; wait < 50 && rfalNfcGetState() != RFAL_NFC_STATE_IDLE; wait++) {
            d.chip().st25r3916->NfcWorker();
            vTaskDelay(pdMS_TO_TICKS(1));
        }
        if (rfalNfcGetState() == RFAL_NFC_STATE_IDLE && !s_stop) {
            if (s_read_mode != BOARD_NFC_READ_AUTO) {
                flipper_nfc_select_target(t);
            }
            t->magic_checked = flipper_magic_identify(t, &s_stop, &t->magic_kind);
            flipper_nfc_select_target(nullptr);
            /* No RFAL device pointer survives this rebuild. The owning task
             * rebinds its worker pointer and starts discovery again. */
            d.DeinitSt25r3916();
            d.InitSt25r3916();
            handoff = true;
            if (nfc_chip_ready()) {
                NFC_ACTIVE(d);
            }
        }
    }
    return handoff;
}

/* Capture the activated device into the shared result. Runs on the task. */
static bool capture(const rfalNfcDevice *dev, board_nfc_type_t type)
{
    board_nfc_tag_t t = tag_identity(dev, type);
    if (same_as_last(&t)) {
        return false;
    }

    EXT_RAM_BSS_ATTR static uint8_t dump[DUMP_MAX];
    size_t dlen = capture_memory(dev, &t, dump, sizeof dump);

    bool handoff = magic_handoff(&t);
    if (s_stop) {
        return handoff;
    }

    memcpy(s_last_uid, t.uid, sizeof s_last_uid);
    s_last_uid_len = t.uid_len;
    s_last_type = t.type;
    s_have_last = true;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_tag = t;
    memcpy(s_dump, dump, dlen);
    s_dump_len = dlen;
    s_new = true;
    s_events = s_events + 1;
    xSemaphoreGive(s_mutex);
    return handoff;
}

/* NFC compliance, as LILYGO uses -- not ISO. */
static void discovery_params(rfalNfcDiscoverParam *p)
{
    switch (s_read_mode) {
    case BOARD_NFC_READ_AUTO:
        p->techs2Find = RFAL_NFC_POLL_TECH_A | RFAL_NFC_POLL_TECH_B | RFAL_NFC_POLL_TECH_F |
                        RFAL_NFC_POLL_TECH_V | RFAL_NFC_POLL_TECH_ST25TB;
        break;
    case BOARD_NFC_READ_B:
        p->techs2Find = RFAL_NFC_POLL_TECH_B;
        break;
    case BOARD_NFC_READ_F:
        p->techs2Find = RFAL_NFC_POLL_TECH_F;
        break;
    case BOARD_NFC_READ_V:
        p->techs2Find = RFAL_NFC_POLL_TECH_V;
        break;
    case BOARD_NFC_READ_ST25TB:
        p->techs2Find = RFAL_NFC_POLL_TECH_ST25TB;
        break;
    default:
        p->techs2Find = RFAL_NFC_POLL_TECH_A;
        break;
    }
    if (nfc_a_subtype(s_read_mode)) {
        p->devLimit = 5; /* RFAL's device table capacity. */
        p->notifyCb = discovery_notify;
    }
    p->totalDuration = DISCOVERY_DURATION_MS;
}

/* A DESFire or Type 4A read wants an ISO-DEP card, and asks it which one it is. */
static bool type4_matched(rfalNfcDevice *dev, board_nfc_type_t *type, bool matched)
{
    if (matched && (s_read_mode == BOARD_NFC_READ_DESFIRE || s_read_mode == BOARD_NFC_READ_TYPE4A)) {
        matched = dev->rfInterface == RFAL_NFC_INTERFACE_ISODEP;
        if (matched) {
            unsigned timeout_ms = 300;
            flipper_type4_io_t io = {};
            io.exchange = rfal_isodep_exchange;
            io.context = &timeout_ms;
            io.stop = &s_stop;
            *type = flipper_type4_is_desfire(&io) ? BOARD_NFC_T_DESFIRE : BOARD_NFC_T_TYPE4;
            matched = nfc_read_mode_matches(s_read_mode, BOARD_NFC_A, *type);
        }
    }
    return matched;
}

/* Not the card asked for: sleep it so discovery reaches the next, or start over. */
static void skip_device(void)
{
    rfalNfcDevice *devices = nullptr;
    uint8_t count = 0;
    rfalNfcGetDevicesFound(&devices, &count);
    rfalNfcDeactivate(
        count > 1 && s_read_next < count ? RFAL_NFC_DEACTIVATE_SLEEP : RFAL_NFC_DEACTIVATE_DISCOVERY);
}

static void nfc_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    auto *chip = d.chip().st25r3916.get();

    rfalNfcDiscoverParam p;
    rfalNfcDefaultDiscParams(&p);
    /* NFC compliance, as LILYGO uses -- not ISO. */
    discovery_params(&p);

    if (rfalNfcDiscover(&p) != RFAL_ERR_NONE) {
        ESP_LOGE(TAG, "discovery would not start");
        NFC_SLEEP(d);
        s_reading = false;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    s_have_last = false;
    TickType_t last_seen = xTaskGetTickCount();
    while (!s_stop) {
        chip->NfcWorker();

        const auto state = rfalNfcGetState();
        if (state == RFAL_NFC_STATE_POLL_SELECT) {
            select_discovery_candidate();
        } else if (rfalNfcIsDevActivated(state)) {
            rfalNfcDevice *dev = NULL;
            bool handoff = false;
            board_nfc_type_t type = BOARD_NFC_T_UNKNOWN;
            bool matched =
                rfalNfcGetActiveDevice(&dev) == RFAL_ERR_NONE && dev && discovery_candidate(dev, &type);
            matched = type4_matched(dev, &type, matched);
            if (!matched) {
                skip_device();
                continue;
            }
            handoff = capture(dev, type);
            if (handoff) {
                chip = d.chip().st25r3916.get();
                if (s_stop || !chip || !nfc_chip_ready() || rfalNfcDiscover(&p) != RFAL_ERR_NONE) {
                    break;
                }
                last_seen = xTaskGetTickCount();
                continue;
            }
            last_seen = xTaskGetTickCount();
            /* Hold the card, then deactivate but STAY in discovery so the next
             * card is caught without re-arming. */
            vTaskDelay(pdMS_TO_TICKS(ACTIVE_HOLD_MS));
            if (rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_DISCOVERY) != RFAL_ERR_NONE) {
                vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            }
        } else if (s_have_last && xTaskGetTickCount() - last_seen >= pdMS_TO_TICKS(800)) {
            /* The card left the field -- so presenting it again is news. */
            s_have_last = false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    /* Back to idle, then to sleep: the chip is only powered inside the app. */
    if (chip && nfc_chip_ready()) {
        rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_IDLE);
        for (int i = 0; i < 20 && rfalNfcGetState() != RFAL_NFC_STATE_IDLE; i++) {
            chip->NfcWorker();
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
    NFC_SLEEP(d);
    s_reading = false;
    s_task = NULL;
    vTaskDelete(NULL);
}

/* Password operations run only on the NFC owner task; no key is logged. */
static board_nfc_v_keys_t s_v_keys;
static board_nfc_tag_t s_v_expected, s_v_tag;
EXT_RAM_BSS_ATTR static uint8_t s_v_dump[DUMP_MAX];
static size_t s_v_size;
static volatile board_nfc_data_state_t s_v_state;
static volatile unsigned s_v_percent;
static bool v_read_session()
{
    if (rfalNfcvPollerInitialize() != RFAL_ERR_NONE || rfalFieldOnAndStartGT() != RFAL_ERR_NONE) {
        return false;
    }
    const TickType_t started = xTaskGetTickCount();
    rfalNfcvInventoryRes inventory = {};
    const bool privacy = s_v_keys.mask & 4;
    bool inventoried = false;
    bool was_private = false;
    while (!s_stop && xTaskGetTickCount() - started < pdMS_TO_TICKS(15000)) {
        const ReturnCode result =
            rfalNfcvPollerInventory(RFAL_NFCV_NUM_SLOTS_1, 0, nullptr, &inventory, nullptr);
        if (result == RFAL_ERR_NONE) {
            inventoried = true;
            break;
        }
        if (privacy && result == RFAL_ERR_TIMEOUT) {
            uint8_t challenge[4];
            uint16_t length = 0;
            if (v_command(0xb2, nullptr, nullptr, 0, challenge, sizeof challenge, &length) && length == 3) {
                if (!v_set_password(nullptr, 2, s_v_keys.passwords[2], challenge + 1)) {
                    return false;
                }
                // Keep the field on between privacy unlock, inventory, and memory access.
                inventoried = rfalNfcvPollerInventory(
                                  RFAL_NFCV_NUM_SLOTS_1, 0, nullptr, &inventory, nullptr) == RFAL_ERR_NONE;
                was_private = inventoried;
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!inventoried || s_stop || inventory.UID[7] != 0xe0) {
        return false;
    }

    board_nfc_tag_t tag = {};
    tag.kind = BOARD_NFC_V;
    tag.type = BOARD_NFC_T_ISO15693;
    tag.uid_len = 8;
    for (unsigned i = 0; i < 8; i++) {
        tag.uid[i] = inventory.UID[7 - i];
    }
    if (s_v_expected.uid_len && memcmp(tag.uid, s_v_expected.uid, 8) != 0) {
        return false;
    }
    flipper_nfc_v_identify(&tag);
    for (unsigned i = 0; i < 5; i++) {
        if (!(s_v_keys.mask & (1u << i))) {
            continue;
        }
        if (!flipper_nfc_v_password_supported(&tag, i)) {
            return false;
        }
        if ((i != 2 || !was_private) && !v_auth(inventory.UID, i, s_v_keys.passwords[i])) {
            return false;
        }
    }
    v_geometry(inventory.UID, &tag.blocks, &tag.block_size, &tag);
    v_metadata(inventory.UID, &tag);
    s_v_percent = 20;
    s_v_size = dump_nfcv(
        inventory.UID, s_v_dump, sizeof s_v_dump, tag.blocks ? tag.blocks : 256, tag.block_size, &tag);
    if (s_stop) {
        return false;
    }
    tag.slix_privacy = was_private;
    tag.slix_password_mask = s_v_keys.mask;
    memcpy(tag.slix_passwords, s_v_keys.passwords, sizeof tag.slix_passwords);
    tag.writable = s_v_size == (size_t)tag.blocks * tag.block_size;
    s_v_tag = tag;
    s_v_percent = 100;
    s_events = s_events + 1;
    return true;
}

static void v_read_task(void *)
{
    auto &d = Driver::GetInstance();
    const bool ok = v_read_session();
    rfalFieldOff();
    mbedtls_platform_zeroize(&s_v_keys, sizeof s_v_keys);
    NFC_SLEEP(d);
    s_v_state = ok ? BOARD_NFC_DATA_DONE : BOARD_NFC_DATA_ERROR;
    s_task = nullptr;
    vTaskDelete(nullptr);
}
extern "C" bool board_nfc_v_start(const board_nfc_tag_t *expected, const board_nfc_v_keys_t *keys)
{
    if (!nfc_chip_ready() || s_task || (keys && (keys->mask & ~0x17)) ||
        (expected && (expected->kind != BOARD_NFC_V || expected->uid_len != 8))) {
        return false;
    }
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
    }
    if (!s_mutex) {
        return false;
    }
    s_v_expected = expected ? *expected : board_nfc_tag_t{};
    s_v_keys = keys ? *keys : board_nfc_v_keys_t{};
    s_v_size = 0;
    s_v_percent = 0;
    s_v_state = BOARD_NFC_DATA_READING;
    s_stop = false;
    auto &d = Driver::GetInstance();
    NFC_ACTIVE(d);
    if (xTaskCreate(v_read_task, "nfc_v", 6144, nullptr, 5, &s_task) != pdPASS) {
        mbedtls_platform_zeroize(&s_v_keys, sizeof s_v_keys);
        s_task = nullptr;
        NFC_SLEEP(d);
        return false;
    }
    return true;
}
extern "C" board_nfc_data_state_t board_nfc_v_status(unsigned *percent)
{
    if (percent) {
        *percent = s_v_percent;
    }
    return s_v_state;
}
extern "C" bool board_nfc_v_result(board_nfc_tag_t *tag, uint8_t *dump, size_t cap, size_t *size)
{
    if (s_v_state != BOARD_NFC_DATA_DONE || !tag || !dump || !size || cap < s_v_size) {
        return false;
    }
    *tag = s_v_tag;
    *size = s_v_size;
    memcpy(dump, s_v_dump, s_v_size);
    return true;
}

/* Explicit unlock pins IDm and PMm before sending an authentication frame. */
static board_nfc_tag_t s_felica_tag;
static uint8_t s_felica_key[16], s_felica_dump[NFC_F_DUMP_BYTES];
static volatile board_nfc_data_state_t s_felica_state;
static volatile unsigned s_felica_percent;

static bool felica_unlock()
{
    if (rfalNfcfPollerInitialize(RFAL_BR_212) != RFAL_ERR_NONE || rfalFieldOnAndStartGT() != RFAL_ERR_NONE) {
        return false;
    }
    const TickType_t started = xTaskGetTickCount();
    while (!s_stop && xTaskGetTickCount() - started < pdMS_TO_TICKS(15000)) {
        rfalFeliCaPollRes poll = {};
        uint8_t cards = 0;
        uint8_t collisions = 0;
        if (rfalFeliCaPoll(RFAL_FELICA_1_SLOT, 0xffff, RFAL_FELICA_POLL_RC_NO_REQUEST, &poll, 1, &cards,
                &collisions) == RFAL_ERR_NONE &&
            cards == 1 && !collisions && poll[0] == 18 && poll[1] == 1 &&
            !memcmp(poll + 2, s_felica_tag.uid, 8) && !memcmp(poll + 10, s_felica_tag.protocol_data, 8)) {
            uint8_t challenge[16];
            esp_fill_random(challenge, sizeof challenge);
            return flipper_felica_capture(&s_felica_tag, s_felica_dump, s_felica_key, challenge,
                felica_exchange, nullptr, &s_stop, &s_felica_percent);
        }
        vTaskDelay(pdMS_TO_TICKS(80));
    }
    return false;
}

static void felica_task(void *)
{
    auto &driver = Driver::GetInstance();
    const bool ok = felica_unlock();
    rfalFieldOff();
    mbedtls_platform_zeroize(s_felica_key, sizeof s_felica_key);
    NFC_SLEEP(driver);
    if (ok) {
        s_events = s_events + 1;
    }
    s_felica_state = ok ? BOARD_NFC_DATA_DONE : BOARD_NFC_DATA_ERROR;
    s_task = nullptr;
    vTaskDelete(nullptr);
}

extern "C" bool board_nfc_felica_start(const board_nfc_tag_t *expected, const uint8_t key[16])
{
    if (!nfc_chip_ready() || s_task || !key || !flipper_felica_lite_s(expected)) {
        return false;
    }
    s_felica_tag = *expected;
    memcpy(s_felica_key, key, 16);
    s_felica_percent = 0;
    s_felica_state = BOARD_NFC_DATA_READING;
    s_stop = false;
    auto &driver = Driver::GetInstance();
    NFC_ACTIVE(driver);
    if (xTaskCreate(felica_task, "nfc_felica", 6144, nullptr, 5, &s_task) == pdPASS) {
        return true;
    }
    mbedtls_platform_zeroize(s_felica_key, sizeof s_felica_key);
    s_task = nullptr;
    NFC_SLEEP(driver);
    return false;
}

extern "C" board_nfc_data_state_t board_nfc_felica_status(unsigned *percent)
{
    if (percent) {
        *percent = s_felica_percent;
    }
    return s_felica_state;
}

extern "C" bool board_nfc_felica_result(board_nfc_tag_t *tag, uint8_t *dump, size_t capacity, size_t *size)
{
    if (s_felica_state != BOARD_NFC_DATA_DONE || !tag || !dump || !size || capacity < NFC_F_DUMP_BYTES) {
        return false;
    }
    *tag = s_felica_tag;
    memcpy(dump, s_felica_dump, NFC_F_DUMP_BYTES);
    *size = NFC_F_DUMP_BYTES;
    return true;
}

/* --- writing ------------------------------------------------------------- */

EXT_RAM_BSS_ATTR static uint8_t s_wr_data[DUMP_MAX];
static board_nfc_type_t s_wr_type;
static volatile board_nfc_wr_state_t s_wr_state;
static volatile int s_wr_pct;

/* Write the user memory of `s_wr_data` to the activated tag `dev`. Returns
 * BOARD_NFC_WR_DONE or _ERROR. The UID and the read-only lead pages are never
 * written: an ordinary card's UID is fixed, and T2T pages 0-3 are the UID, the
 * lock bytes and the capability container. */
static board_nfc_tag_t s_wr_tag;
static board_nfc_wr_state_t write_st25tb(const rfalNfcDevice *dev)
{
    uint8_t uid[8];
    uint8_t type;
    uint16_t blocks;
    if (!dev->nfcid || dev->nfcidLen != sizeof uid) {
        return BOARD_NFC_WR_MISMATCH;
    }
    for (unsigned i = 0; i < sizeof uid; i++) {
        uid[i] = dev->nfcid[sizeof uid - 1 - i];
    }
    if (memcmp(uid, s_wr_tag.uid, 2) != 0) {
        return BOARD_NFC_WR_MISMATCH;
    }
    if (!flipper_nfc_st25tb_info(uid, &type, &blocks) || type != s_wr_tag.st25tb_type ||
        (uid[2] >> 2) != (s_wr_tag.uid[2] >> 2) || blocks != s_wr_tag.blocks) {
        return BOARD_NFC_WR_MISMATCH;
    }

    rfalSt25tbUID selected;
    rfalSt25tbBlock otp;
    if (rfalSt25tbPollerGetUID(&selected) != RFAL_ERR_NONE ||
        memcmp(selected, dev->nfcid, sizeof selected) != 0 ||
        rfalSt25tbPollerReadBlock(0xff, &otp) != RFAL_ERR_NONE) {
        return BOARD_NFC_WR_ERROR;
    }
    bool changed[128] = {};
    for (unsigned block = 7; block < blocks; block++) {
        if (s_stop) {
            return BOARD_NFC_WR_PARTIAL;
        }
        rfalSt25tbBlock current;
        if (rfalSt25tbPollerReadBlock(block, &current) != RFAL_ERR_NONE) {
            return BOARD_NFC_WR_ERROR;
        }
        changed[block] = memcmp(current, s_wr_data + block * 4, 4) != 0;
        if (changed[block] && !flipper_nfc_st25tb_unlocked(type, block, otp)) {
            return BOARD_NFC_WR_LOCKED;
        }
    }
    for (unsigned block = 7; block < blocks; block++) {
        if (s_stop) {
            return BOARD_NFC_WR_PARTIAL;
        }
        if (changed[block]) {
            rfalSt25tbBlock wanted;
            rfalSt25tbBlock actual;
            memcpy(wanted, s_wr_data + block * 4, 4);
            ReturnCode rc = rfalSt25tbPollerWriteBlock(block, &wanted);
            // RFAL can return the expected no-response timeout without doing its own readback.
            if ((rc != RFAL_ERR_NONE && rc != RFAL_ERR_TIMEOUT) ||
                rfalSt25tbPollerReadBlock(block, &actual) != RFAL_ERR_NONE ||
                memcmp(actual, wanted, 4) != 0) {
                return BOARD_NFC_WR_PARTIAL;
            }
        }
        s_wr_pct = (int)((block - 6) * 100 / (blocks - 7));
    }
    return BOARD_NFC_WR_DONE;
}

/* An ISO 15693 target must match the source geometry and accept its passwords. */
static board_nfc_wr_state_t v_prepare(const rfalNfcDevice *dev, size_t *end)
{
    uint16_t blocks;
    uint8_t size;
    board_nfc_tag_t destination = {};
    destination.kind = BOARD_NFC_V;
    destination.uid_len = 8;
    for (unsigned i = 0; i < 8; i++) {
        destination.uid[i] = dev->nfcid[7 - i];
    }
    v_metadata(dev->nfcid, &destination);
    if (!v_geometry(dev->nfcid, &blocks, &size) || size != s_wr_tag.block_size || blocks != s_wr_tag.blocks ||
        destination.slix_identified != s_wr_tag.slix_identified ||
        (destination.slix_identified && destination.slix_type != s_wr_tag.slix_type)) {
        return BOARD_NFC_WR_MISMATCH;
    }
    for (unsigned i = 0; i < 5; i++) {
        if (s_v_keys.mask & (1u << i)) {
            if (!flipper_nfc_v_password_supported(&destination, i) ||
                !v_auth(dev->nfcid, i, s_v_keys.passwords[i])) {
                return BOARD_NFC_WR_LOCKED;
            }
        }
    }
    *end = blocks;
    if (destination.slix_identified && destination.slix_type == 3) {
        if (blocks != 80 || size != 4) {
            return BOARD_NFC_WR_MISMATCH;
        }
        *end = 79; // Block 79 is the SLIX2 service-cycle counter.
    }
    return BOARD_NFC_WR_WRITING;
}

/* Refuses before writing anything when a locked block would have to change. */
static board_nfc_wr_state_t v_locked_check(const rfalNfcDevice *dev, size_t first, size_t end)
{
    for (size_t b = first; b < end && !s_stop; b++) {
        uint8_t rx[34];
        uint16_t got = 0;
        size_t size = s_wr_tag.block_size;
        ReturnCode e = rfalNfcvPollerReadSingleBlock(0x42, dev->nfcid, (uint8_t)b, rx, sizeof rx, &got);
        if (e == RFAL_ERR_NONE && got == size + 2 && !(rx[0] & 1)) {
            if ((rx[1] & 1) && memcmp(rx + 2, s_wr_data + b * size, size) != 0) {
                return BOARD_NFC_WR_LOCKED;
            }
        } else {
            e = rfalNfcvPollerReadSingleBlock(0x02, dev->nfcid, (uint8_t)b, rx, sizeof rx, &got);
            if (e != RFAL_ERR_NONE || got != size + 1 || (rx[0] & 1)) {
                return BOARD_NFC_WR_LOCKED;
            }
        }
    }
    if (s_stop) {
        return BOARD_NFC_WR_PARTIAL;
    }
    return BOARD_NFC_WR_WRITING;
}

/* Writes one Type 2 page and reads it back. */
static ReturnCode ul_write_block(size_t b)
{
    ReturnCode e;
    uint8_t rx[34];
    uint16_t got = 0;
    e = rfalT2TPollerWrite((uint8_t)b, s_wr_data + b * 4);
    if (e == RFAL_ERR_NONE) {
        e = rfalT2TPollerRead((uint8_t)b, rx, sizeof rx, &got);
        if (e == RFAL_ERR_NONE && (got != 16 || memcmp(rx, s_wr_data + b * 4, 4) != 0)) {
            e = RFAL_ERR_IO;
        }
    }
    return e;
}

/* Writes one ISO 15693 block unless it already holds the data, and reads it back. */
static ReturnCode v_write_block(const rfalNfcDevice *dev, size_t b)
{
    ReturnCode e;
    uint8_t rx[34];
    uint16_t got = 0;
    const size_t size = s_wr_tag.block_size;
    e = rfalNfcvPollerReadSingleBlock(0x02, dev->nfcid, (uint8_t)b, rx, sizeof rx, &got);
    if (e == RFAL_ERR_NONE && got == size + 1 && !(rx[0] & 1) &&
        !memcmp(rx + 1, s_wr_data + b * size, size)) {
        return RFAL_ERR_NONE;
    }
    e = rfalNfcvPollerWriteSingleBlock(0x42, dev->nfcid, (uint8_t)b, s_wr_data + b * size, size);
    if (e == RFAL_ERR_NONE) {
        e = rfalNfcvPollerReadSingleBlock(0x02, dev->nfcid, (uint8_t)b, rx, sizeof rx, &got);
        if (e == RFAL_ERR_NONE &&
            (got != size + 1 || (rx[0] & 1) || memcmp(rx + 1, s_wr_data + b * size, size) != 0)) {
            e = RFAL_ERR_IO;
        }
    }
    return e;
}

static board_nfc_wr_state_t do_write(const rfalNfcDevice *dev)
{
    if (type_of(dev) != s_wr_type) {
        return BOARD_NFC_WR_MISMATCH;
    }
    if (s_wr_type == BOARD_NFC_T_ST25TB) {
        return write_st25tb(dev);
    }
    size_t first = 0;
    size_t end = 0;
    if (s_wr_type == BOARD_NFC_T_ULTRALIGHT) {
        uint8_t version[8];
        nfc_t2t_geometry_t g;
        if (!t2t_version(version, &g) || memcmp(version, s_wr_tag.version, 8) != 0) {
            return BOARD_NFC_WR_MISMATCH;
        }
        first = 4;
        end = g.user_end;
    } else if (s_wr_type == BOARD_NFC_T_ISO15693) {
        board_nfc_wr_state_t ready = v_prepare(dev, &end);
        if (ready != BOARD_NFC_WR_WRITING) {
            return ready;
        }
    } else {
        return BOARD_NFC_WR_ERROR;
    }

    if (s_wr_type == BOARD_NFC_T_ISO15693) {
        board_nfc_wr_state_t ready = v_locked_check(dev, first, end);
        if (ready != BOARD_NFC_WR_WRITING) {
            return ready;
        }
    }
    size_t verified = 0;
    for (size_t b = first; b < end && !s_stop; b++) {
        ReturnCode e = s_wr_type == BOARD_NFC_T_ULTRALIGHT ? ul_write_block(b) : v_write_block(dev, b);
        if (e != RFAL_ERR_NONE) {
            if (verified) {
                return BOARD_NFC_WR_PARTIAL;
            }
            return e == RFAL_ERR_PROTO ? BOARD_NFC_WR_LOCKED : BOARD_NFC_WR_ERROR;
        }
        verified++;
        s_wr_pct = (int)(verified * 100 / (end - first));
    }
    return verified == end - first ? BOARD_NFC_WR_DONE : BOARD_NFC_WR_PARTIAL;
}

static void write_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    auto *chip = d.chip().st25r3916.get();

    rfalNfcDiscoverParam p;
    rfalNfcDefaultDiscParams(&p);
    p.techs2Find = s_wr_type == BOARD_NFC_T_ST25TB ? RFAL_NFC_POLL_TECH_ST25TB
                                                   : RFAL_NFC_POLL_TECH_A | RFAL_NFC_POLL_TECH_V;
    p.totalDuration = DISCOVERY_DURATION_MS;

    if (rfalNfcDiscover(&p) != RFAL_ERR_NONE) {
        mbedtls_platform_zeroize(&s_v_keys, sizeof s_v_keys);
        NFC_SLEEP(d);
        s_wr_state = BOARD_NFC_WR_ERROR;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    s_wr_state = BOARD_NFC_WR_WAIT;

    while (!s_stop && s_wr_state != BOARD_NFC_WR_DONE && s_wr_state != BOARD_NFC_WR_ERROR &&
           s_wr_state != BOARD_NFC_WR_LOCKED && s_wr_state != BOARD_NFC_WR_PARTIAL) {
        chip->NfcWorker();
        if (rfalNfcIsDevActivated(rfalNfcGetState())) {
            rfalNfcDevice *dev = NULL;
            if (rfalNfcGetActiveDevice(&dev) == RFAL_ERR_NONE && dev != NULL) {
                if (type_of(dev) != s_wr_type) {
                    ESP_LOGW(TAG, "write: card type %d != wanted %d", (int)type_of(dev), (int)s_wr_type);
                    /* Wrong card -- say so, drop it, keep waiting for the right
                     * one rather than failing the whole write. */
                    s_wr_state = BOARD_NFC_WR_MISMATCH;
                    vTaskDelay(pdMS_TO_TICKS(ACTIVE_HOLD_MS));
                    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_DISCOVERY);
                } else {
                    s_wr_state = BOARD_NFC_WR_WRITING;
                    s_wr_state = do_write(dev);
                    if (s_wr_state == BOARD_NFC_WR_MISMATCH) {
                        rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_DISCOVERY);
                        vTaskDelay(pdMS_TO_TICKS(ACTIVE_HOLD_MS));
                    }
                    if (s_wr_state == BOARD_NFC_WR_DONE) {
                        s_events = s_events + 1;
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_IDLE);
    for (int i = 0; i < 20 && rfalNfcGetState() != RFAL_NFC_STATE_IDLE; i++) {
        chip->NfcWorker();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    mbedtls_platform_zeroize(&s_v_keys, sizeof s_v_keys);
    NFC_SLEEP(d);
    s_task = NULL;
    vTaskDelete(NULL);
}

/* MIFARE Classic restore runs on Flipper's stack (defined in the MFC section). */
static void mfc_write_task(void *arg);
static void mfc_sync_task(void *arg);
static volatile unsigned s_ul_percent;

static bool write_start(
    const board_nfc_tag_t *tag, const uint8_t *data, size_t len, const board_nfc_v_keys_t *keys)
{
    if (tag && tag->type == BOARD_NFC_T_ULTRALIGHT) {
        return board_nfc_ultralight_write_start(tag, data, len, nullptr, 0);
    }
    if (!nfc_chip_ready() || !tag || !data || !len || len > DUMP_MAX || s_task) {
        return false;
    }
    const board_nfc_type_t type = tag->type;
    if (type == BOARD_NFC_T_ULTRALIGHT) {
        nfc_t2t_geometry_t g;
        if (!nfc_t2t_geometry(tag->version, &g) || tag->blocks != g.pages || tag->block_size != 4 ||
            len != (size_t)g.pages * 4) {
            return false;
        }
    } else if (type == BOARD_NFC_T_ISO15693) {
        if (!tag->blocks || tag->blocks > 256 || !tag->block_size || tag->block_size > 32 ||
            len != (size_t)tag->blocks * tag->block_size) {
            return false;
        }
    } else if (type == BOARD_NFC_T_ST25TB) {
        if (!flipper_nfc_st25tb_restore(tag, len)) {
            return false;
        }
    } else if (type == BOARD_NFC_T_CLASSIC) {
        if (!nfc_classic_sectors(tag->blocks) || len != (size_t)tag->blocks * 16 || tag->block_size != 16 ||
            !(tag->key_a_mask || tag->key_b_mask)) {
            return false;
        }
    } else {
        return false;
    }
    s_v_keys = keys ? *keys : board_nfc_v_keys_t{};
    s_wr_tag = *tag;
    memcpy(s_wr_data, data, len);
    s_wr_type = type;
    s_wr_state = BOARD_NFC_WR_WAIT;
    s_wr_pct = 0;
    s_stop = false;

    auto &d = Driver::GetInstance();
    if (!NFC_ACTIVE(d)) {
        ESP_LOGW(TAG, "the NFC chip was already awake");
    }

    /* Classic needs Crypto1 -- restore it on Flipper's stack (bigger, like the
     * read); the RFAL write_task handles the plain-memory types. */
    const bool classic = (type == BOARD_NFC_T_CLASSIC);
    if (xTaskCreate(classic ? mfc_write_task : write_task, "board_nfc_wr", classic ? 8192 : 4096, NULL, 5,
            &s_task) != pdPASS) {
        s_task = NULL;
        s_wr_state = BOARD_NFC_WR_ERROR;
        NFC_SLEEP(d);
        return false;
    }
    return true;
}

extern "C" bool board_nfc_write_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t len)
{
    return write_start(tag, data, len, nullptr);
}
extern "C" bool board_nfc_v_write_start(
    const board_nfc_tag_t *source, const uint8_t *dump, size_t size, const board_nfc_v_keys_t *keys)
{
    if (!source || source->kind != BOARD_NFC_V || (keys && (keys->mask & ~0x13))) {
        return false;
    }
    return write_start(source, dump, size, keys);
}

extern "C" board_nfc_wr_state_t board_nfc_write_status(int *pct)
{
    if (pct) {
        *pct = s_wr_type == BOARD_NFC_T_ULTRALIGHT ? (int)s_ul_percent : s_wr_pct;
    }
    return s_wr_state;
}

/* Full-memory Classic/NTAG listeners and NFC-A UID emulation share the same
 * RFAL-to-Flipper handoff. Classic encrypted parity uses RMT on V1/V2. */

static uint8_t s_emu_version[8];
static board_nfc_tag_t s_emu_tag;
static uint8_t s_emu_uid[10];
static uint8_t s_emu_uid_len;
static uint16_t s_emu_atqa;
static uint8_t s_emu_sak;
static uint8_t s_emu_mode;              /* flipper_emu_mode_t */
EXT_RAM_BSS_ATTR static uint8_t s_emu_data[DUMP_MAX];
static uint8_t *s_emu_document;
static nfc_desfire_key_t s_emu_desfire_keys[NFC_DESFIRE_KEYS_MAX];
static size_t s_emu_desfire_key_count;
static size_t s_emu_len;
static volatile uint8_t s_emu_active;    /* set by the Flipper worker thread */
static volatile board_nfc_emu_state_t s_emu_state;
static bool s_emu_capture;
static board_nfc_classic_snapshot_cb s_emu_completion;
static void *s_emu_context;
static uint8_t s_emu_password[4];
static board_nfc_data_state_t s_emu_capture_state;

static void emu_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();

    s_emu_state = BOARD_NFC_EMU_WAIT;

    flipper_emu_request_t req = {};
    req.mode = (flipper_emu_mode_t)s_emu_mode;
    memcpy(req.uid, s_emu_uid, s_emu_uid_len);
    req.uid_len = s_emu_uid_len;
    req.atqa[0] = (uint8_t)(s_emu_atqa & 0xFF);
    req.atqa[1] = (uint8_t)(s_emu_atqa >> 8);
    req.sak = s_emu_sak;
    req.tag = &s_emu_tag;
    req.desfire_keys = s_emu_desfire_keys;
    req.desfire_key_count = s_emu_desfire_key_count;
    if (s_emu_document) {
        req.dump = s_emu_document;
    } else if (s_emu_len) {
        req.dump = s_emu_data;
    } else {
        req.dump = nullptr;
    }
    req.dump_len = s_emu_len;
    req.blocks = s_emu_tag.blocks;
    req.ultralight_type = s_emu_tag.ultralight_type;
    req.ultralight_identified = s_emu_tag.ultralight_identified;
    req.key_a_mask = s_emu_tag.key_a_mask;
    req.key_b_mask = s_emu_tag.key_b_mask;
    memcpy(req.valid_blocks, s_emu_tag.valid_blocks, sizeof req.valid_blocks);
    memcpy(req.version, s_emu_version, 8);
    memcpy(req.signature, s_emu_tag.signature, sizeof req.signature);
    memcpy(req.tearing, s_emu_tag.tearing, sizeof req.tearing);
    memcpy(req.counters, s_emu_tag.counters, sizeof req.counters);
    req.auth_attempts = s_emu_tag.auth_attempts;
    req.active = &s_emu_active;
    req.stop = &s_stop;
    uint8_t password[4] = {};
    const bool capture = s_emu_capture;
    if (capture) {
        req.captured_pwd = password;
    }
    bool changed = false;
    if (s_emu_completion) {
        req.classic_snapshot = s_emu_data;
        req.classic_changed = &changed;
    }

    const bool ok = flipper_emu_run(&req) == FLIPPER_EMU_DONE;
    mbedtls_platform_zeroize(s_emu_desfire_keys, sizeof s_emu_desfire_keys);
    s_emu_desfire_key_count = 0;
    free(s_emu_document);
    s_emu_document = nullptr;
    if (!ok && !capture) {
        s_emu_state = BOARD_NFC_EMU_ERROR;
    }

    /* Restore RFAL: Deinit rebuilds its bus device, Init re-applies the chip
     * config and re-installs the IRQ-pin ISR (Flipper removed its own on the way
     * out). Same as mfc_task. */
    d.DeinitSt25r3916();
    d.InitSt25r3916();
    NFC_SLEEP(d);
    s_emulating = false;
    if (capture) {
        const bool publish = ok && !s_stop;
        if (publish) {
            memcpy(s_emu_password, password, sizeof password);
        }
        __atomic_store_n(
            &s_emu_capture_state, publish ? BOARD_NFC_DATA_DONE : BOARD_NFC_DATA_ERROR, __ATOMIC_RELEASE);
    }
    mbedtls_platform_zeroize(password, sizeof password);
    if (s_emu_completion) {
        s_emu_completion(ok && changed ? s_emu_data : nullptr, s_emu_len, s_emu_context);
    }
    s_emu_completion = nullptr;
    s_emu_context = nullptr;
    s_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_nfc_classic_emulation_available(void)
{
    return flipper_nfc_signal_supported();
}
extern "C" bool board_nfc_v_emulation_available(void)
{
    return flipper_nfc_signal_supported();
}

/* A capture, and any tag without a structured listener, answers with its UID. */
static uint8_t emu_mode(bool capture, bool felica, bool nfcv, bool classic, bool ul, bool desfire, bool ndef)
{
    if (capture) {
        return FLIPPER_EMU_MODE_UID;
    }
    if (felica) {
        return FLIPPER_EMU_MODE_FELICA;
    }
    if (nfcv) {
        return FLIPPER_EMU_MODE_ISO15693;
    }
    if (classic) {
        return FLIPPER_EMU_MODE_CLASSIC;
    }
    if (ul) {
        return FLIPPER_EMU_MODE_ULTRALIGHT;
    }
    if (desfire) {
        return FLIPPER_EMU_MODE_DESFIRE;
    }
    return ndef ? FLIPPER_EMU_MODE_NDEF : FLIPPER_EMU_MODE_UID;
}

/* Structured listeners own a copy of the document; memory listeners read the bounded buffer. */
static void emu_data_copy(const uint8_t *data, size_t len, bool structured, bool raw)
{
    if (structured) {
        s_emu_len = len;
    } else if (raw && data != nullptr) {
        if (len < sizeof s_emu_data) {
            s_emu_len = len;
        } else {
            s_emu_len = sizeof s_emu_data;
        }
    } else {
        s_emu_len = 0;
    }
    if (s_emu_len && !structured) {
        memcpy(s_emu_data, data, s_emu_len);
    }
}

/* Undoes the setup when the emulation task cannot start. */
static void emu_start_failed(bool capture)
{
    auto &d = Driver::GetInstance();
    free(s_emu_document);
    s_emu_document = nullptr;
    mbedtls_platform_zeroize(s_emu_desfire_keys, sizeof s_emu_desfire_keys);
    s_emu_desfire_key_count = 0;
    s_task = NULL;
    s_emulating = false;
    s_emu_state = BOARD_NFC_EMU_ERROR;
    s_emu_completion = nullptr;
    s_emu_context = nullptr;
    if (capture) {
        __atomic_store_n(&s_emu_capture_state, BOARD_NFC_DATA_ERROR, __ATOMIC_RELEASE);
    }
    NFC_SLEEP(d);
}

static bool emulate_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t len, bool capture,
    board_nfc_classic_snapshot_cb completion = nullptr, void *context = nullptr,
    const nfc_desfire_key_t *keys = nullptr, size_t key_count = 0)
{
    if (!nfc_chip_ready() || tag == NULL) {
        return false;
    }
    const bool nfcv = tag->kind == BOARD_NFC_V && data && flipper_nfc_v_emulatable(tag, len) &&
                      board_nfc_v_emulation_available();
    const bool felica = flipper_felica_emulatable(tag, data, len);
    if (!nfcv && !felica && (tag->kind != BOARD_NFC_A || !nfc_a_uid_valid(tag->uid_len))) {
        return false;
    }
    if (s_task != NULL) {
        return false;
    }

    s_emu_uid_len = tag->uid_len > sizeof s_emu_uid ? (uint8_t)sizeof s_emu_uid : tag->uid_len;
    memcpy(s_emu_uid, tag->uid, s_emu_uid_len);
    s_emu_atqa = tag->atqa;
    s_emu_sak = tag->sak;

    uint8_t type;
    const bool ul = tag->type == BOARD_NFC_T_ULTRALIGHT && data &&
                    nfc_ul_model(tag->ultralight_identified, tag->ultralight_type, tag->version, &type) &&
                    tag->blocks == nfc_ul_pages(type) && tag->block_size == 4 &&
                    len == nfc_ul_pages(type) * 4u;
    memcpy(s_emu_version, tag->version, 8);
    const bool classic =
        tag->type == BOARD_NFC_T_CLASSIC && data && tag->block_size == 16 &&
        len == (size_t)tag->blocks * 16 &&
        nfc_classic_complete(tag->valid_blocks, tag->blocks, tag->key_a_mask, tag->key_b_mask) &&
        board_nfc_classic_emulation_available();
    if (completion && !classic) {
        return false;
    }
    const bool desfire = !capture && tag->type == BOARD_NFC_T_DESFIRE && tag->applications && data && len &&
                         len <= FLIPPER_NFC_PAYLOAD_MAX;
    const bool ndef = !capture && tag->type == BOARD_NFC_T_TYPE4 && tag->ndef_captured && data && len &&
                      len <= FLIPPER_NFC_PAYLOAD_MAX;
    if (key_count && (!keys || !desfire || key_count > NFC_DESFIRE_KEYS_MAX)) {
        return false;
    }
    const bool structured = desfire || ndef;
    if (structured) {
        s_emu_document = (uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
        if (!s_emu_document) {
            return false;
        }
        memcpy(s_emu_document, data, len);
    }
    s_emu_desfire_key_count = key_count;
    if (key_count) {
        memcpy(s_emu_desfire_keys, keys, key_count * sizeof *keys);
    }
    s_emu_completion = completion;
    s_emu_context = context;
    s_emu_tag = *tag;
    s_emu_mode = emu_mode(capture, felica, nfcv, classic, ul, desfire, ndef);
    emu_data_copy(data, len, structured, ul || classic || nfcv || felica || capture);

    s_emu_active = 0;
    s_emu_state = BOARD_NFC_EMU_WAIT;
    s_emu_capture = capture;
    mbedtls_platform_zeroize(s_emu_password, sizeof s_emu_password);
    __atomic_store_n(
        &s_emu_capture_state, capture ? BOARD_NFC_DATA_READING : BOARD_NFC_DATA_IDLE, __ATOMIC_RELEASE);
    s_stop = false;
    s_emulating = true;

    auto &d = Driver::GetInstance();
    if (!NFC_ACTIVE(d)) {
        ESP_LOGW(TAG, "the NFC chip was already awake");
    }

    /* 8 KB like the other Flipper handoffs (mfc_task): the listener runs on its
     * own worker thread, but this task drives the bring-up and teardown. */
    if (xTaskCreate(emu_task, "board_nfc_emu", 8192, NULL, 5, &s_task) != pdPASS) {
        emu_start_failed(capture);
        return false;
    }
    return true;
}

extern "C" bool board_nfc_desfire_emulate_start(const board_nfc_tag_t *tag, const uint8_t *data,
    size_t length, const nfc_desfire_key_t *keys, size_t key_count)
{
    return key_count && emulate_start(tag, data, length, false, nullptr, nullptr, keys, key_count);
}

extern "C" bool board_nfc_emulate_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t len)
{
    return emulate_start(tag, data, len, false);
}

extern "C" bool board_nfc_emulate_classic_saved(const board_nfc_tag_t *tag, const uint8_t *data, size_t len,
    board_nfc_classic_snapshot_cb completion, void *context)
{
    return completion && emulate_start(tag, data, len, false, completion, context);
}

extern "C" bool board_nfc_ultralight_reader_start(
    const board_nfc_tag_t *tag, const uint8_t *dump, size_t size)
{
    return flipper_ul_capture_ready(tag, dump, size) && emulate_start(tag, dump, size, true);
}

extern "C" board_nfc_data_state_t board_nfc_ultralight_reader_status(void)
{
    const auto state = __atomic_load_n(&s_emu_capture_state, __ATOMIC_ACQUIRE);
    return state == BOARD_NFC_DATA_DONE && s_task ? BOARD_NFC_DATA_READING : state;
}

extern "C" bool board_nfc_ultralight_reader_result(uint8_t password[4])
{
    if (!password || board_nfc_ultralight_reader_status() != BOARD_NFC_DATA_DONE) {
        return false;
    }
    memcpy(password, s_emu_password, sizeof s_emu_password);
    mbedtls_platform_zeroize(s_emu_password, sizeof s_emu_password);
    __atomic_store_n(&s_emu_capture_state, BOARD_NFC_DATA_IDLE, __ATOMIC_RELEASE);
    return true;
}

extern "C" board_nfc_emu_state_t board_nfc_emulate_status(void)
{
    if (s_emu_state == BOARD_NFC_EMU_ERROR) {
        return BOARD_NFC_EMU_ERROR;
    }
    if (s_task == NULL) {
        return s_emu_state;               /* not running */
    }
    return s_emu_active ? BOARD_NFC_EMU_ACTIVE : BOARD_NFC_EMU_WAIT;
}

extern "C" board_radio_state_t board_nfc_activity(uint32_t *events)
{
    if (events) {
        *events = s_events;
    }
    if (s_task == NULL) {
        return BOARD_RADIO_IDLE;
    }
    /* Emulating is the device answering a reader with a card's identity -- the
     * one NFC mode that is not listening for somebody else's. */
    return s_emulating ? BOARD_RADIO_TRANSMITTING : BOARD_RADIO_LISTENING;
}

extern "C" bool board_nfc_read_start_mode(board_nfc_read_mode_t mode)
{
    if ((unsigned)mode >= BOARD_NFC_READ_MODE_COUNT || !nfc_chip_ready()) {
        return false;
    }
    if (s_task != NULL) {
        return s_reading && !s_stop && s_read_mode == mode;
    }

    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
    }
    if (s_mutex == NULL) {
        return false;
    }

    auto &d = Driver::GetInstance();
    /* Wake it; already-awake is not a failure -- the discover in the task is the
     * real gate. */
    if (!NFC_ACTIVE(d)) {
        ESP_LOGW(TAG, "the NFC chip was already awake");
    }

    s_stop = false;
    s_read_mode = mode;
    s_new = false;
    s_dump_len = 0;
    /* 8 KB task stack: RFAL, discovery scratch and the native Magic handoff. */
    s_reading = true;
    if (xTaskCreate(nfc_task, "board_nfc", 8192, NULL, 5, &s_task) != pdPASS) {
        s_reading = false;
        s_task = NULL;
        NFC_SLEEP(d);
        return false;
    }
    return true;
}

extern "C" bool board_nfc_read_start(void)
{
    return board_nfc_read_start_mode(BOARD_NFC_READ_AUTO);
}

extern "C" bool board_nfc_poll(board_nfc_tag_t *out)
{
    if (out == NULL || s_mutex == NULL) {
        return false;
    }
    bool got = false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_new) {
        *out = s_tag;
        s_new = false;
        got = true;
    }
    xSemaphoreGive(s_mutex);
    return got;
}

extern "C" size_t board_nfc_read_dump(uint8_t *buf, size_t cap)
{
    if (buf == NULL || cap == 0 || s_mutex == NULL) {
        return 0;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const size_t n = s_dump_len < cap ? s_dump_len : cap;
    memcpy(buf, s_dump, n);
    xSemaphoreGive(s_mutex);
    return n;
}

extern "C" void board_nfc_stop(void)
{
    if (s_task) {
        s_stop = true;
        /* The task deactivates and sleeps the chip on its way out. Wait for it so a
         * second start does not race a dying task. */
        for (int i = 0; i < 100 && s_task; i++) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    if (!s_task) {
        clear_passport();
        mbedtls_platform_zeroize(s_emu_password, sizeof s_emu_password);
        __atomic_store_n(&s_emu_capture_state, BOARD_NFC_DATA_IDLE, __ATOMIC_RELEASE);
    }
}

/* MIFARE Classic Mini/1K/4K use Flipper's async Standard dictionary poller.
 * RFAL remains idle while Flipper owns the IRQ; the live bus stays intact. */
#define MFC_SECTORS_MAX 40
#define MFC_MAXKEYS     512

static volatile board_nfc_mfc_state_t s_mfc_state = BOARD_NFC_MFC_IDLE;
static volatile uint8_t s_mfc_cur;
static volatile uint8_t s_mfc_opened;
static volatile uint16_t s_mfc_kidx;
static uint16_t s_mfc_kcnt;
static volatile uint8_t s_mfc_sectors = MFC_SECTORS_MAX;
#define MFC_DUMP_SIZE 4096
/* The dump and the key copy live in PSRAM, not the .bss: ~4 KB of internal RAM
 * here was enough to starve the startup DMA-pool reservation and hang the boot.
 * Allocated once, on the first attack, and kept. keyA/keyB stay static -- 192
 * bytes is not worth a pointer. */
static uint8_t *s_mfc_dump;
static uint8_t s_mfc_keyA[MFC_SECTORS_MAX][6];
static uint8_t s_mfc_keyB[MFC_SECTORS_MAX][6];
static flipper_mfc_identity_t s_mfc_identity;
static board_nfc_tag_t s_mfc_expected;
static uint64_t s_mfc_foundA, s_mfc_foundB, s_mfc_valid[4];
static uint8_t *s_mfc_keys;             /* PSRAM key copy, MFC_MAXKEYS*6 */
static uint16_t s_mfc_nkeys;
static bool s_mfc_recover;
static volatile uint8_t s_mfc_phase;
static volatile uint16_t s_mfc_nonces, s_mfc_recovered;
static volatile bool s_mfc_external;
static bool s_mfc_magic_checked;
static board_nfc_magic_kind_t s_mfc_magic_kind;

static void mfc_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();

    /* Hand the chip from RFAL to Flipper for the read, then back. The subtlety:
     * both stacks share one bus device (SPI on V1/V2, I2C on AIR), and
     * DeinitSt25r3916 tears that device down (Flipper's bridge would then fault
     * with "invalid dev handle"). So we keep RFAL's live bus device in
     * place and let furi_hal_nfc_init take over only the IRQ pin's ISR (RFAL is idle
     * meanwhile; this is the sole NFC task). Afterwards a Deinit+Init cycle
     * rebuilds RFAL's chip config and re-installs its interrupt for the
     * discovery/read path (RFAL is interrupt-driven, and Flipper removed its ISR
     * on the way out). */
    s_mfc_state = BOARD_NFC_MFC_RUNNING;

    flipper_mfc_request_t req = {};
    req.recover = s_mfc_recover;
    req.phase = &s_mfc_phase;
    req.nonces = &s_mfc_nonces;
    req.recovered = &s_mfc_recovered;
    req.external_required = &s_mfc_external;
    req.identity = &s_mfc_identity;
    req.keys = s_mfc_keys;
    req.nkeys = s_mfc_nkeys;
    req.sectors = MFC_SECTORS_MAX;
    req.sectors_read = &s_mfc_sectors;
    req.dump = s_mfc_dump;
    req.key_a = s_mfc_keyA;
    req.key_b = s_mfc_keyB;
    req.valid_blocks = s_mfc_valid;
    req.found_a = &s_mfc_foundA;
    req.found_b = &s_mfc_foundB;
    req.cur_sector = &s_mfc_cur;
    req.key_index = &s_mfc_kidx;
    req.opened = &s_mfc_opened;
    req.stop = &s_stop;

    board_nfc_mfc_state_t result = BOARD_NFC_MFC_ERROR;
    flipper_nfc_select_target(&s_mfc_expected);
    const auto read = flipper_mfc_read(&req);
    flipper_nfc_select_target(nullptr);
    switch (read) {
    case FLIPPER_MFC_DONE:
        result = BOARD_NFC_MFC_DONE;
        s_events = s_events + 1;
        break;
    case FLIPPER_MFC_UNSUPPORTED:
        result = BOARD_NFC_MFC_UNSUPPORTED;
        break;
    case FLIPPER_MFC_NOCARD:
        result = BOARD_NFC_MFC_NOCARD;
        break;
    default:
        result = BOARD_NFC_MFC_ERROR;
        break;
    }

    if (result == BOARD_NFC_MFC_DONE && !s_stop) {
        board_nfc_tag_t observed = {};
        observed.kind = BOARD_NFC_A;
        observed.type = BOARD_NFC_T_CLASSIC;
        observed.uid_len = s_mfc_identity.uid_len;
        memcpy(observed.uid, s_mfc_identity.uid, sizeof observed.uid);
        observed.sak = s_mfc_identity.sak;
        observed.atqa = s_mfc_identity.atqa[0] | ((uint16_t)s_mfc_identity.atqa[1] << 8);
        observed.magic_checked = flipper_magic_identify(&observed, &s_stop, &observed.magic_kind);
        s_mfc_magic_checked = observed.magic_checked;
        s_mfc_magic_kind = observed.magic_kind;
    }

    /* Restore RFAL: Deinit clears its interrupt-installed latch and rebuilds the
     * bus device; Init restores chip config and the IRQ ISR, then sleep it. */
    d.DeinitSt25r3916();
    d.InitSt25r3916();
    NFC_SLEEP(d);
    s_mfc_state = result;
    s_task = NULL;
    vTaskDelete(NULL);
}

/* MIFARE Classic restore: write the saved dump's data blocks back to a card on
 * Flipper's transport, authenticating with the keys the read left in the dump's
 * sector trailers. Same RFAL<->Flipper chip handoff as the read (mfc_task). */
static void mfc_write_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();

    s_wr_state = BOARD_NFC_WR_WRITING;

    flipper_mfc_write_request_t req = {};
    req.dump = s_wr_data;
    req.sectors = nfc_classic_sectors(s_wr_tag.blocks);
    memcpy(req.valid_blocks, s_wr_tag.valid_blocks, sizeof req.valid_blocks);
    req.key_a_mask = s_wr_tag.key_a_mask;
    req.key_b_mask = s_wr_tag.key_b_mask;
    req.pct = &s_wr_pct;
    req.stop = &s_stop;

    switch (flipper_mfc_write(&req)) {
    case FLIPPER_MFC_W_PARTIAL:
        s_wr_state = BOARD_NFC_WR_PARTIAL;
        break;
    case FLIPPER_MFC_W_DONE:
        s_wr_state = BOARD_NFC_WR_DONE;
        s_events = s_events + 1;
        break;
    default:
        s_wr_state = BOARD_NFC_WR_ERROR;
        break;
    }

    d.DeinitSt25r3916();
    d.InitSt25r3916();
    NFC_SLEEP(d);
    s_task = NULL;
    vTaskDelete(NULL);
}

EXT_RAM_BSS_ATTR static uint8_t s_sync_original[MFC_DUMP_SIZE];
static bool s_sync_writing;
static size_t s_sync_length;

static void mfc_sync_task(void *arg)
{
    (void)arg;
    auto &driver = Driver::GetInstance();
    flipper_mfc_sync_request_t req = {};
    req.blocks = s_wr_tag.blocks;
    req.identity.uid_len = s_wr_tag.uid_len;
    memcpy(req.identity.uid, s_wr_tag.uid, req.identity.uid_len);
    req.identity.atqa[0] = s_wr_tag.atqa;
    req.identity.atqa[1] = s_wr_tag.atqa >> 8;
    req.identity.sak = s_wr_tag.sak;
    req.original = s_sync_original;
    if (s_sync_writing) {
        req.modified = s_wr_data;
    } else {
        req.capture = s_wr_data;
    }
    req.pct = &s_wr_pct;
    req.stop = &s_stop;

    board_nfc_wr_state_t state = BOARD_NFC_WR_ERROR;
    switch (flipper_mfc_sync(&req)) {
    case FLIPPER_MFC_W_DONE:
        state = BOARD_NFC_WR_DONE;
        s_events = s_events + 1;
        break;
    case FLIPPER_MFC_W_MISMATCH:
        state = BOARD_NFC_WR_MISMATCH;
        break;
    case FLIPPER_MFC_W_PARTIAL:
        state = BOARD_NFC_WR_PARTIAL;
        break;
    default:
        break;
    }
    driver.DeinitSt25r3916();
    driver.InitSt25r3916();
    NFC_SLEEP(driver);
    s_wr_state = state;
    s_task = nullptr;
    vTaskDelete(nullptr);
}

extern "C" bool board_nfc_classic_sync_start(
    const board_nfc_tag_t *tag, const uint8_t *baseline, const uint8_t *modified, size_t length)
{
    if (!tag || !baseline || s_task || !nfc_chip_ready() || tag->kind != BOARD_NFC_A ||
        tag->type != BOARD_NFC_T_CLASSIC || (tag->uid_len != 4 && tag->uid_len != 7) ||
        tag->block_size != 16 || length != (size_t)tag->blocks * 16 ||
        !nfc_classic_complete(tag->valid_blocks, tag->blocks, tag->key_a_mask, tag->key_b_mask)) {
        return false;
    }
    s_wr_tag = *tag;
    s_wr_type = BOARD_NFC_T_CLASSIC;
    s_wr_pct = 0;
    s_wr_state = BOARD_NFC_WR_WAIT;
    s_stop = false;
    s_sync_length = length;
    s_sync_writing = modified != nullptr;
    memcpy(s_sync_original, baseline, length);
    if (modified) {
        memcpy(s_wr_data, modified, length);
    }
    auto &driver = Driver::GetInstance();
    NFC_ACTIVE(driver);
    if (xTaskCreate(mfc_sync_task, "nfc_classic_sync", 8192, nullptr, 5, &s_task) != pdPASS) {
        s_task = nullptr;
        s_wr_state = BOARD_NFC_WR_ERROR;
        NFC_SLEEP(driver);
        return false;
    }
    return true;
}

extern "C" bool board_nfc_classic_sync_result(uint8_t *data, size_t length)
{
    if (!data || s_task || s_wr_state != BOARD_NFC_WR_DONE || s_sync_writing || length != s_sync_length) {
        return false;
    }
    memcpy(data, s_wr_data, length);
    s_sync_length = 0;
    return true;
}

static bool mfc_start(const uint8_t *keys, uint16_t nkeys, const board_nfc_tag_t *seed, const uint8_t *dump,
    size_t len, bool recover)
{
    if (!nfc_chip_ready()) {
        return false;
    }
    if (s_task != NULL) {
        return false;
    }
    if (seed &&
        (seed->type != BOARD_NFC_T_CLASSIC || (seed->uid_len != 4 && seed->uid_len != 7) ||
            (len && (!dump || !nfc_classic_sectors(seed->blocks) || len != (size_t)seed->blocks * 16)))) {
        return false;
    }
    /* nkeys may be 0: these are only the user's extra keys, tried before the
     * board's embedded Flipper dictionary. */
    if (keys == NULL) {
        nkeys = 0;
    }
    if (nkeys > MFC_MAXKEYS) {
        nkeys = MFC_MAXKEYS;
    }

    /* Buffers in PSRAM, allocated once and kept -- see the note by the state. */
    if (s_mfc_dump == NULL) {
        s_mfc_dump = (uint8_t *)heap_caps_malloc(MFC_DUMP_SIZE, MALLOC_CAP_SPIRAM);
    }
    if (s_mfc_keys == NULL) {
        s_mfc_keys = (uint8_t *)heap_caps_malloc(MFC_MAXKEYS * 6, MALLOC_CAP_SPIRAM);
    }
    if (s_mfc_dump == NULL || s_mfc_keys == NULL) {
        ESP_LOGE(TAG, "MFC: out of PSRAM for the dump/keys");
        return false;
    }

    if (nkeys > 0) {
        memcpy(s_mfc_keys, keys, (size_t)nkeys * 6);
    }
    s_mfc_nkeys = nkeys;
    s_mfc_kcnt = nkeys;
    s_mfc_sectors = MFC_SECTORS_MAX;
    s_mfc_cur = 0;
    s_mfc_opened = 0;
    s_mfc_kidx = 0;
    memset(s_mfc_valid, 0, sizeof s_mfc_valid);
    s_mfc_foundA = 0;
    s_mfc_foundB = 0;
    memset(s_mfc_dump, 0, MFC_DUMP_SIZE);
    memset(s_mfc_keyA, 0, sizeof s_mfc_keyA);
    memset(s_mfc_keyB, 0, sizeof s_mfc_keyB);
    memset(&s_mfc_identity, 0, sizeof s_mfc_identity);
    s_mfc_magic_checked = false;
    s_mfc_magic_kind = BOARD_NFC_MAGIC_NONE;
    s_mfc_expected = seed ? *seed : board_nfc_tag_t{};
    s_mfc_recover = recover;
    s_mfc_phase = 0;
    s_mfc_nonces = 0;
    s_mfc_recovered = 0;
    s_mfc_external = false;
    if (seed) {
        s_mfc_identity.uid_len = seed->uid_len;
        memcpy(s_mfc_identity.uid, seed->uid, seed->uid_len);
        s_mfc_identity.atqa[0] = seed->atqa;
        s_mfc_identity.atqa[1] = seed->atqa >> 8;
        s_mfc_identity.sak = seed->sak;
        if (len) {
            memcpy(s_mfc_dump, dump, len);
            memcpy(s_mfc_valid, seed->valid_blocks, sizeof s_mfc_valid);
            unsigned sectors = nfc_classic_sectors(seed->blocks);
            uint64_t mask = (UINT64_C(1) << sectors) - 1;
            s_mfc_foundA = seed->key_a_mask & mask;
            s_mfc_foundB = seed->key_b_mask & mask;
            for (unsigned sector = 0; sector < sectors; sector++) {
                size_t trailer = (nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1) * 16;
                memcpy(s_mfc_keyA[sector], dump + trailer, 6);
                memcpy(s_mfc_keyB[sector], dump + trailer + 10, 6);
            }
        }
    }
    s_mfc_state = BOARD_NFC_MFC_WAIT;
    s_stop = false;

    auto &d = Driver::GetInstance();
    if (!NFC_ACTIVE(d)) {
        ESP_LOGW(TAG, "the NFC chip was already awake");
    }

    if (xTaskCreate(mfc_task, "board_nfc_mfc", 8192, NULL, 5, &s_task) != pdPASS) {
        s_task = NULL;
        s_mfc_state = BOARD_NFC_MFC_ERROR;
        NFC_SLEEP(d);
        return false;
    }
    return true;
}

extern "C" bool board_nfc_mfc_start(const uint8_t *keys, uint16_t nkeys)
{
    return mfc_start(keys, nkeys, nullptr, nullptr, 0, false);
}
extern "C" bool board_nfc_mfc_read_selected(const board_nfc_tag_t *tag, const uint8_t *keys, uint16_t nkeys)
{
    return tag && mfc_start(keys, nkeys, tag, nullptr, 0, false);
}
extern "C" bool board_nfc_mfc_recover_start(
    const board_nfc_tag_t *tag, const uint8_t *dump, size_t len, const uint8_t *keys, uint16_t nkeys)
{
    if (!tag) {
        return false;
    }
    return mfc_start(keys, nkeys, tag, dump, len, true);
}

extern "C" board_nfc_mfc_progress_t board_nfc_mfc_progress(void)
{
    board_nfc_mfc_progress_t p;
    p.state = s_mfc_state;
    p.phase = s_mfc_phase;
    p.nonces = s_mfc_nonces;
    p.recovered = s_mfc_recovered;
    p.external_required = s_mfc_external;
    p.sectors = s_mfc_sectors;
    p.cur_sector = s_mfc_cur;
    p.opened = s_mfc_opened;
    p.key_index = s_mfc_kidx;
    p.key_count = s_mfc_kcnt;
    return p;
}

extern "C" uint8_t board_nfc_mfc_result(uint8_t *dump, size_t dump_cap, uint8_t *key_a, uint8_t *key_b,
    uint64_t *found_a, uint64_t *found_b, uint64_t *valid_blocks, board_nfc_tag_t *tag)
{
    const size_t dn = (size_t)nfc_classic_blocks(s_mfc_sectors) * 16;
    if (dump && s_mfc_dump) {
        memcpy(dump, s_mfc_dump, dn < dump_cap ? dn : dump_cap);
    }
    if (key_a) {
        memcpy(key_a, s_mfc_keyA, (size_t)s_mfc_sectors * 6);
    }
    if (key_b) {
        memcpy(key_b, s_mfc_keyB, (size_t)s_mfc_sectors * 6);
    }
    if (valid_blocks) {
        memcpy(valid_blocks, s_mfc_valid, sizeof s_mfc_valid);
    }
    if (tag) {
        *tag = {};
        tag->kind = BOARD_NFC_A;
        tag->type = BOARD_NFC_T_CLASSIC;
        tag->uid_len = s_mfc_identity.uid_len;
        memcpy(tag->uid, s_mfc_identity.uid, sizeof tag->uid);
        tag->atqa = s_mfc_identity.atqa[0] | ((uint16_t)s_mfc_identity.atqa[1] << 8);
        tag->sak = s_mfc_identity.sak;
        tag->blocks = nfc_classic_blocks(s_mfc_sectors);
        tag->block_size = 16;
        tag->key_a_mask = s_mfc_foundA;
        tag->key_b_mask = s_mfc_foundB;
        memcpy(tag->valid_blocks, s_mfc_valid, sizeof tag->valid_blocks);
        tag->magic_checked = s_mfc_magic_checked;
        tag->magic_kind = s_mfc_magic_kind;
    }
    if (found_a) {
        *found_a = s_mfc_foundA;
    }
    if (found_b) {
        *found_b = s_mfc_foundB;
    }
    return s_mfc_sectors;
}

/* Native Ultralight jobs share the single chip owner with every other mode. */
static board_nfc_tag_t s_ul_expected, s_ul_tag;
EXT_RAM_BSS_ATTR static uint8_t s_ul_dump[492 * 4];
static uint8_t s_ul_key[16];
static size_t s_ul_key_size, s_ul_size;
static volatile board_nfc_data_state_t s_ul_state;
static bool s_ul_write;
static bool s_ul_dictionary;
static volatile board_nfc_ultralight_progress_t s_ul_progress;
static void ultralight_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    bool ok = false;
    board_nfc_wr_state_t written = BOARD_NFC_WR_ERROR;
    if (!s_ul_write) {
        flipper_nfc_select_target(&s_ul_expected);
    }
    if (s_ul_write) {
        s_wr_state = BOARD_NFC_WR_WRITING;
        written = flipper_ultralight_restore(
            &s_wr_tag, s_wr_data, s_ul_size, s_ul_key, s_ul_key_size, &s_stop, &s_ul_percent);
    } else if (s_ul_dictionary) {
        ok = flipper_ultralight_dictionary_run(&s_ul_expected, "/sdcard/nfc/mf_ultralight_c_dict_user.nfc",
            &s_stop, &s_ul_percent, &s_ul_progress, &s_ul_tag, s_ul_dump, sizeof s_ul_dump, &s_ul_size);
    } else {
        ok = flipper_ultralight_run(&s_ul_expected, s_ul_key, s_ul_key_size, &s_stop, &s_ul_percent,
            &s_ul_tag, s_ul_dump, sizeof s_ul_dump, &s_ul_size);
    }
    if (!s_ul_write && ok && !s_stop) {
        s_ul_tag.magic_checked = flipper_magic_identify(&s_ul_tag, &s_stop, &s_ul_tag.magic_kind);
    }
    flipper_nfc_select_target(nullptr);
    memset(s_ul_key, 0, sizeof s_ul_key);
    s_ul_key_size = 0;
    d.DeinitSt25r3916();
    d.InitSt25r3916();
    NFC_SLEEP(d);
    if (s_ul_write) {
        s_wr_pct = s_ul_percent;
        s_wr_state = written;
    } else {
        s_ul_state = ok ? BOARD_NFC_DATA_DONE : BOARD_NFC_DATA_ERROR;
    }
    if (ok || written == BOARD_NFC_WR_DONE) {
        s_events = s_events + 1;
    }
    s_task = nullptr;
    vTaskDelete(nullptr);
}
static bool ultralight_start_task(const uint8_t *key, size_t key_size)
{
    if ((key_size != 0 && key_size != 4 && key_size != 16) || (key_size && !key)) {
        return false;
    }
    memset(s_ul_key, 0, sizeof s_ul_key);
    if (key_size) {
        memcpy(s_ul_key, key, key_size);
    }
    s_ul_key_size = key_size;
    s_ul_progress.keys_tried = 0;
    s_ul_progress.keys_total = 0;
    s_ul_progress.key_found = false;
    s_ul_progress.exhausted = false;
    s_ul_progress.searching = s_ul_dictionary;
    s_ul_percent = 0;
    s_stop = false;
    auto &d = Driver::GetInstance();
    NFC_ACTIVE(d);
    if (xTaskCreate(ultralight_task, "nfc_ul", 8192, nullptr, 5, &s_task) != pdPASS) {
        memset(s_ul_key, 0, sizeof s_ul_key);
        s_task = nullptr;
        NFC_SLEEP(d);
        return false;
    }
    return true;
}
extern "C" bool board_nfc_ultralight_start(
    const board_nfc_tag_t *expected, const uint8_t *key, size_t key_size)
{
    if (!nfc_chip_ready() || s_task || !expected || expected->type != BOARD_NFC_T_ULTRALIGHT) {
        return false;
    }
    s_ul_expected = *expected;
    s_ul_size = 0;
    s_ul_write = false;
    s_ul_dictionary = false;
    s_ul_state = BOARD_NFC_DATA_READING;
    return ultralight_start_task(key, key_size);
}
extern "C" bool board_nfc_ultralight_dictionary_start(const board_nfc_tag_t *expected)
{
    if (!nfc_chip_ready() || s_task || !expected || expected->kind != BOARD_NFC_A ||
        expected->type != BOARD_NFC_T_ULTRALIGHT) {
        return false;
    }
    s_ul_expected = *expected;
    s_ul_size = 0;
    s_ul_write = false;
    s_ul_dictionary = true;
    s_ul_state = BOARD_NFC_DATA_READING;
    return ultralight_start_task(nullptr, 0);
}
extern "C" board_nfc_ultralight_progress_t board_nfc_ultralight_progress(void)
{
    return {s_ul_progress.keys_tried, s_ul_progress.keys_total, s_ul_progress.searching,
        s_ul_progress.key_found, s_ul_progress.exhausted};
}
extern "C" board_nfc_data_state_t board_nfc_ultralight_status(unsigned *percent)
{
    if (percent) {
        *percent = s_ul_percent;
    }
    return s_ul_state;
}
extern "C" bool board_nfc_ultralight_result(board_nfc_tag_t *tag, uint8_t *dump, size_t cap, size_t *size)
{
    if (s_ul_state != BOARD_NFC_DATA_DONE || !tag || !dump || !size || cap < s_ul_size) {
        return false;
    }
    *tag = s_ul_tag;
    *size = s_ul_size;
    memcpy(dump, s_ul_dump, s_ul_size);
    return true;
}
extern "C" bool board_nfc_ultralight_write_start(
    const board_nfc_tag_t *source, const uint8_t *dump, size_t size, const uint8_t *key, size_t key_size)
{
    uint8_t type;
    if (!nfc_chip_ready() || s_task || !source || !dump || source->type != BOARD_NFC_T_ULTRALIGHT ||
        !nfc_ul_model(source->ultralight_identified, source->ultralight_type, source->version, &type) ||
        source->blocks != nfc_ul_pages(type) || source->block_size != 4 ||
        !nfc_ul_user_complete(type, size)) {
        return false;
    }
    s_wr_tag = *source;
    memcpy(s_wr_data, dump, size);
    s_ul_size = size;
    s_ul_write = true;
    s_ul_dictionary = false;
    s_wr_type = BOARD_NFC_T_ULTRALIGHT;
    s_wr_state = BOARD_NFC_WR_WAIT;
    s_wr_pct = 0;
    return ultralight_start_task(key, key_size);
}

/* Type-4 data remains structured in a native Flipper document in PSRAM. */
static uint8_t *s_type4_document;
static size_t s_type4_size;
static board_nfc_tag_t s_type4_tag;
static volatile unsigned s_type4_progress;
static volatile board_nfc_data_state_t s_type4_state;
static board_nfc_tag_t s_type4_expected;
static nfc_content_request_t s_content_request;
static bool rfal_isodep_exchange(
    void *context, const uint8_t *tx, size_t size, uint8_t *out, size_t cap, size_t *got)
{
    const unsigned timeout_ms = context ? *static_cast<const unsigned *>(context) : 6000;
    *got = 0;
    if (s_stop || size > UINT16_MAX) {
        return false;
    }
    uint8_t *rx = nullptr;
    uint16_t *length = nullptr;
    if (rfalNfcDataExchangeStart(const_cast<uint8_t *>(tx), size, &rx, &length, 0) != RFAL_ERR_NONE) {
        return false;
    }
    auto &d = Driver::GetInstance();
    TickType_t start = xTaskGetTickCount();
    while (!s_stop && xTaskGetTickCount() - start < pdMS_TO_TICKS(timeout_ms)) {
        d.chip().st25r3916->NfcWorker();
        ReturnCode result = rfalNfcDataExchangeGetStatus();
        if (result == RFAL_ERR_BUSY) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        if (result != RFAL_ERR_NONE || !rx || !length || *length > cap) {
            return false;
        }
        memcpy(out, rx, *length);
        *got = *length;
        return true;
    }
    return false;
}
static void type4_random(void *, uint8_t *bytes, size_t size)
{
    esp_fill_random(bytes, size);
}
static bool type4_b_read(void)
{
    auto &d = Driver::GetInstance();
    auto *chip = d.chip().st25r3916.get();
    rfalNfcDiscoverParam p;
    rfalNfcDefaultDiscParams(&p);
    p.techs2Find = RFAL_NFC_POLL_TECH_B;
    p.totalDuration = DISCOVERY_DURATION_MS;
    if (rfalNfcDiscover(&p) != RFAL_ERR_NONE) {
        return false;
    }
    bool ok = false;
    TickType_t start = xTaskGetTickCount();
    while (!s_stop && xTaskGetTickCount() - start < pdMS_TO_TICKS(15000)) {
        chip->NfcWorker();
        if (rfalNfcIsDevActivated(rfalNfcGetState())) {
            rfalNfcDevice *dev = nullptr;
            if (rfalNfcGetActiveDevice(&dev) != RFAL_ERR_NONE || !dev ||
                dev->type != RFAL_NFC_LISTEN_TYPE_NFCB || dev->rfInterface != RFAL_NFC_INTERFACE_ISODEP ||
                dev->nfcidLen != 4) {
                break;
            }
            board_nfc_tag_t identity = {};
            identity.kind = BOARD_NFC_B;
            identity.type = BOARD_NFC_T_TYPE4;
            identity.uid_len = 4;
            /* PUPI may change on each field activation; retain this session's
             * actual identity, never a stale discovery identifier. */
            if (s_content_request.iso_pin_length &&
                (s_type4_expected.uid_len != 4 || memcmp(dev->nfcid, s_type4_expected.uid, 4) != 0)) {
                break;
            }
            memcpy(identity.uid, dev->nfcid, 4);
            memcpy(identity.protocol_data, &dev->dev.nfcb.sensbRes.appData, 4);
            memcpy(identity.protocol_data + 4, &dev->dev.nfcb.sensbRes.protInfo, 3);
            flipper_type4_io_t io = {};
            io.exchange = rfal_isodep_exchange;
            io.stop = &s_stop;
            io.progress = &s_type4_progress;
            io.request = &s_content_request;
            io.random = type4_random;
            io.passport = &s_passport;
            ok = flipper_type4_read_b(
                &io, &identity, &s_type4_tag, s_type4_document, FLIPPER_NFC_PAYLOAD_MAX, &s_type4_size);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_IDLE);
    for (unsigned wait = 0; wait < 50 && rfalNfcGetState() != RFAL_NFC_STATE_IDLE; wait++) {
        chip->NfcWorker();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return ok && !s_stop;
}
static void decode_passport_photo()
{
    if (!s_passport.image) {
        return;
    }
    uint8_t *pixels = nullptr;
    size_t bytes = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    /* DG2 holds a JPEG or, on most ID cards, a JPEG 2000 portrait. The J2K
     * decoder skips the wavelet levels the thumbnail does not need. */
    bool decoded = img_j2k_detect(s_passport.image, s_passport.image_size)
                       ? img_j2k_decode_rgb565(s_passport.image, s_passport.image_size, NFC_PASSPORT_PHOTO_WIDTH,
                             NFC_PASSPORT_PHOTO_HEIGHT, &pixels, &bytes, &w, &h)
                       : board_jpeg_decode_rgb565(s_passport.image, s_passport.image_size, &pixels, &bytes, &w, &h);
    mbedtls_platform_zeroize(s_passport.image, s_passport.image_size);
    free(s_passport.image);
    s_passport.image = nullptr;
    s_passport.image_size = 0;
    if (!decoded) {
        return;
    }

    const uint32_t dw = NFC_PASSPORT_PHOTO_WIDTH;
    const uint32_t dh = NFC_PASSPORT_PHOTO_HEIGHT;
    const size_t size = (size_t)dw * dh * 2;
    const size_t alignment = board_ppa_align();
    const size_t allocation = (size + alignment - 1) & ~(alignment - 1);
    auto *out =
        (uint16_t *)heap_caps_aligned_alloc(alignment, allocation, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (out) {
        memset(out, 0, allocation);
        if (!board_ppa_init() || !board_ppa_fit(pixels, w, h, out, allocation, dw, dh, 0)) {
            const bool width_limited = dw * h <= dh * w;
            const uint32_t fit_w = width_limited ? dw : std::max<uint32_t>(1, (dh * w + h / 2) / h);
            const uint32_t fit_h = width_limited ? std::max<uint32_t>(1, (dw * h + w / 2) / w) : dh;
            auto *src = (const uint16_t *)pixels;
            auto *dst = out + (dh - fit_h) / 2 * dw + (dw - fit_w) / 2;
            for (uint32_t y = 0; y < fit_h; y++) {
                for (uint32_t x = 0; x < fit_w; x++) {
                    dst[y * dw + x] = src[(y * h / fit_h) * w + x * w / fit_w];
                }
            }
        }
        s_passport.fields.pixels = (uint8_t *)out;
        s_passport.fields.bytes = size;
        s_passport.fields.width = dw;
        s_passport.fields.height = dh;
    }
    mbedtls_platform_zeroize(pixels, bytes);
    free(pixels);
}

static void type4_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    bool b = s_type4_expected.kind == BOARD_NFC_B;
    if (!b) {
        flipper_nfc_select_target(&s_type4_expected);
    }
    bool ok = b ? type4_b_read()
                : flipper_nfc_content_run(s_type4_expected.uid_len ? &s_type4_expected : nullptr,
                      &s_content_request, &s_stop, &s_type4_progress, &s_type4_tag, s_type4_document,
                      FLIPPER_NFC_PAYLOAD_MAX, &s_type4_size, &s_passport);
    flipper_nfc_select_target(nullptr);
    mbedtls_platform_zeroize(&s_content_request, sizeof s_content_request);
    if (!b) {
        d.DeinitSt25r3916();
        d.InitSt25r3916();
    }
    NFC_SLEEP(d);
    if (ok && !s_stop) {
        decode_passport_photo();
    }
    if (s_stop) {
        ok = false;
    }
    if (!ok) {
        clear_passport();
    }
    __atomic_store_n(&s_type4_state, ok ? BOARD_NFC_DATA_DONE : BOARD_NFC_DATA_ERROR, __ATOMIC_RELEASE);
    s_task = nullptr;
    vTaskDelete(nullptr);
}
extern "C" bool board_nfc_type4_start(void)
{
    return board_nfc_content_start(nullptr, nullptr);
}
extern "C" bool board_nfc_content_start(const board_nfc_tag_t *expected, const nfc_content_request_t *request)
{
    if (!nfc_chip_ready() || s_task ||
        (expected && expected->kind != BOARD_NFC_A && expected->kind != BOARD_NFC_B) ||
        (request &&
            (request->key_count > NFC_DESFIRE_KEYS_MAX || request->iso_aid_length > 16 ||
                (request->iso_aid_length && request->iso_aid_length < 5) ||
                request->iso_pin_length > NFC_ISO_PIN_MAX ||
                (request->iso_pin_length && (!request->iso_aid_length || !expected || !expected->uid_len)) ||
                (request->iso_directory &&
                    (request->iso_aid_length || request->key_count || request->write_length))))) {
        return false;
    }
    if (request && request->write_length &&
        (!expected || expected->kind != BOARD_NFC_A || expected->type != BOARD_NFC_T_DESFIRE ||
            expected->uid_len != 7 || request->write_length > NFC_DESFIRE_WRITE_MAX ||
            request->iso_aid_length)) {
        return false;
    }
    if (!s_type4_document) {
        s_type4_document = (uint8_t *)heap_caps_malloc(FLIPPER_NFC_PAYLOAD_MAX, MALLOC_CAP_SPIRAM);
    }
    if (!s_type4_document) {
        return false;
    }
    clear_passport();
    s_type4_expected = expected ? *expected : board_nfc_tag_t{};
    s_content_request = request ? *request : nfc_content_request_t{};
    s_type4_size = 0;
    s_type4_progress = 0;
    s_type4_state = BOARD_NFC_DATA_READING;
    s_stop = false;
    auto &d = Driver::GetInstance();
    NFC_ACTIVE(d);
    if (xTaskCreate(type4_task, "nfc_type4", 8192, nullptr, 5, &s_task) != pdPASS) {
        s_task = nullptr;
        s_type4_state = BOARD_NFC_DATA_ERROR;
        mbedtls_platform_zeroize(&s_content_request, sizeof s_content_request);
        NFC_SLEEP(d);
        return false;
    }
    return true;
}
extern "C" board_nfc_data_state_t board_nfc_type4_status(unsigned *percent)
{
    if (percent) {
        *percent = s_type4_progress;
    }
    return __atomic_load_n(&s_type4_state, __ATOMIC_ACQUIRE);
}
extern "C" bool board_nfc_type4_result(
    board_nfc_tag_t *tag, uint8_t *document, size_t cap, size_t *size, nfc_passport_t *passport)
{
    if (board_nfc_type4_status(nullptr) != BOARD_NFC_DATA_DONE || !s_type4_size || !tag || !size ||
        cap < s_type4_size) {
        return false;
    }
    if (document) {
        memcpy(document, s_type4_document, s_type4_size);
    }
    if (passport) {
        *passport = s_passport.fields;
        mbedtls_platform_zeroize(&s_passport.fields, sizeof s_passport.fields);
    }
    *tag = s_type4_tag;
    *size = s_type4_size;
    return true;
}

/* Magic preparation reads target identity/keys only. Writing requires a second
 * call with a complete source and the prepared destination still present. */
static board_nfc_magic_target_t s_magic_target;
static board_nfc_tag_t s_magic_source;
EXT_RAM_BSS_ATTR static uint8_t s_magic_source_data[DUMP_MAX], s_magic_target_data[DUMP_MAX];
EXT_RAM_BSS_ATTR static uint8_t s_magic_keys[MFC_MAXKEYS * 6];
static uint16_t s_magic_nkeys;
static size_t s_magic_source_size;
static uint8_t s_magic_password[4];
static volatile board_nfc_magic_state_t s_magic_state;
static volatile uint16_t s_magic_verified, s_magic_total;
static bool s_magic_write;
static void magic_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    bool ok = false;
    board_nfc_magic_state_t result = BOARD_NFC_MAGIC_ERROR;
    if (!s_magic_write) {
        ok = flipper_magic_detect(s_magic_password, &s_stop, &s_magic_target);
        if (ok && (s_magic_target.kind == BOARD_NFC_MAGIC_GEN2 ||
                      s_magic_target.kind == BOARD_NFC_MAGIC_POSSIBLE_GEN2)) {
            s_magic_state = BOARD_NFC_MAGIC_READING_KEYS;
            flipper_mfc_identity_t identity = {};
            uint8_t ka[40][6] = {};
            uint8_t kb[40][6] = {};
            uint64_t found_a = 0;
            uint64_t found_b = 0;
            uint64_t valid[4] = {};
            volatile uint8_t sectors = 40;
            flipper_mfc_request_t req = {};
            req.identity = &identity;
            req.keys = s_magic_keys;
            req.nkeys = s_magic_nkeys;
            req.sectors = 40;
            req.sectors_read = &sectors;
            req.dump = s_magic_target_data;
            req.key_a = ka;
            req.key_b = kb;
            req.found_a = &found_a;
            req.found_b = &found_b;
            req.valid_blocks = valid;
            req.stop = &s_stop;
            ok = flipper_mfc_read(&req) == FLIPPER_MFC_DONE &&
                 identity.uid_len == s_magic_target.tag.uid_len &&
                 !memcmp(identity.uid, s_magic_target.tag.uid, identity.uid_len);
            if (ok) {
                auto &tag = s_magic_target.tag;
                tag.blocks = nfc_classic_blocks(sectors);
                tag.block_size = 16;
                tag.key_a_mask = found_a;
                tag.key_b_mask = found_b;
                memcpy(tag.valid_blocks, valid, sizeof valid);
                uint64_t all = (UINT64_C(1) << sectors) - 1;
                bool keys = (found_a & all) == all && (found_b & all) == all;
                for (unsigned sector = 0; sector < sectors; sector++) {
                    unsigned block = nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1;
                    if (!nfc_classic_valid(valid, block)) {
                        keys = false;
                    }
                }
                result = keys ? BOARD_NFC_MAGIC_READY : BOARD_NFC_MAGIC_UNSUPPORTED;
            }
        } else if (ok) {
            result = BOARD_NFC_MAGIC_READY;
        }
    } else {
        bool attempted = false;
        ok = flipper_magic_clone(&s_magic_target, s_magic_password, &s_magic_source, s_magic_source_data,
            s_magic_source_size, s_magic_target_data, &s_stop, &s_magic_verified, &s_magic_total, &attempted);
        if (ok) {
            result = BOARD_NFC_MAGIC_DONE;
        } else if (attempted) {
            result = BOARD_NFC_MAGIC_PARTIAL;
        } else {
            result = BOARD_NFC_MAGIC_ERROR;
        }
        if (ok) {
            s_events = s_events + 1;
        }
    }
    d.DeinitSt25r3916();
    d.InitSt25r3916();
    NFC_SLEEP(d);
    s_magic_state = result;
    s_task = nullptr;
    vTaskDelete(nullptr);
}
static bool magic_start_task(void)
{
    s_stop = false;
    auto &d = Driver::GetInstance();
    NFC_ACTIVE(d);
    if (xTaskCreate(magic_task, "nfc_magic", 8192, nullptr, 5, &s_task) != pdPASS) {
        s_task = nullptr;
        s_magic_state = BOARD_NFC_MAGIC_ERROR;
        NFC_SLEEP(d);
        return false;
    }
    return true;
}
extern "C" bool board_nfc_magic_detect_start(const uint8_t password[4], const uint8_t *keys, uint16_t nkeys)
{
    if (!nfc_chip_ready() || s_task || !password || (nkeys && !keys)) {
        return false;
    }
    if (nkeys > MFC_MAXKEYS) {
        nkeys = MFC_MAXKEYS;
    }
    s_magic_nkeys = nkeys;
    if (nkeys) {
        memcpy(s_magic_keys, keys, (size_t)nkeys * 6);
    }
    memcpy(s_magic_password, password, 4);
    s_magic_target = {};
    s_magic_write = false;
    s_magic_verified = 0;
    s_magic_total = 0;
    s_magic_state = BOARD_NFC_MAGIC_DETECTING;
    return magic_start_task();
}
extern "C" bool board_nfc_magic_clone_start(const board_nfc_tag_t *source, const uint8_t *dump, size_t length)
{
    if (!nfc_chip_ready() || s_task || s_magic_state != BOARD_NFC_MAGIC_READY || length > DUMP_MAX ||
        !flipper_magic_source_valid(source, dump, length)) {
        return false;
    }
    s_magic_source = *source;
    memcpy(s_magic_source_data, dump, length);
    s_magic_source_size = length;
    s_magic_write = true;
    s_magic_verified = 0;
    s_magic_total = 0;
    s_magic_state = BOARD_NFC_MAGIC_WRITING;
    return magic_start_task();
}
extern "C" board_nfc_magic_progress_t board_nfc_magic_progress(void)
{
    board_nfc_magic_progress_t p = {};
    p.state = s_magic_state;
    p.verified = s_magic_verified;
    p.total = s_magic_total;
    p.percent = p.total ? (unsigned)p.verified * 100 / p.total : 0;
    if (p.state != BOARD_NFC_MAGIC_DETECTING && p.state != BOARD_NFC_MAGIC_READING_KEYS) {
        p.target = s_magic_target;
    }
    return p;
}

#else  /* unsupported board */

extern "C" board_radio_state_t board_nfc_activity(uint32_t *e)
{
    if (e) {
        *e = 0;
    }
    return BOARD_RADIO_IDLE;
}
extern "C" bool board_nfc_felica_start(const board_nfc_tag_t *, const uint8_t *)
{
    return false;
}
extern "C" board_nfc_data_state_t board_nfc_felica_status(unsigned *p)
{
    if (p) {
        *p = 0;
    }
    return BOARD_NFC_DATA_ERROR;
}
extern "C" bool board_nfc_felica_result(board_nfc_tag_t *, uint8_t *, size_t, size_t *)
{
    return false;
}
extern "C" bool board_nfc_v_start(const board_nfc_tag_t *, const board_nfc_v_keys_t *)
{
    return false;
}
extern "C" board_nfc_data_state_t board_nfc_v_status(unsigned *p)
{
    if (p) {
        *p = 0;
    }
    return BOARD_NFC_DATA_ERROR;
}
extern "C" bool board_nfc_v_result(board_nfc_tag_t *, uint8_t *, size_t, size_t *)
{
    return false;
}
extern "C" bool board_nfc_v_write_start(
    const board_nfc_tag_t *, const uint8_t *, size_t, const board_nfc_v_keys_t *)
{
    return false;
}
extern "C" bool board_nfc_v_emulation_available(void)
{
    return false;
}
extern "C" bool board_nfc_ultralight_start(const board_nfc_tag_t *, const uint8_t *, size_t)
{
    return false;
}
extern "C" board_nfc_data_state_t board_nfc_ultralight_status(unsigned *p)
{
    if (p) {
        *p = 0;
    }
    return BOARD_NFC_DATA_IDLE;
}
extern "C" bool board_nfc_ultralight_dictionary_start(const board_nfc_tag_t *t)
{
    (void)t;
    return false;
}
extern "C" bool board_nfc_ultralight_reader_start(const board_nfc_tag_t *, const uint8_t *, size_t)
{
    return false;
}
extern "C" board_nfc_data_state_t board_nfc_ultralight_reader_status(void)
{
    return BOARD_NFC_DATA_IDLE;
}
extern "C" bool board_nfc_ultralight_reader_result(uint8_t[4])
{
    return false;
}
extern "C" board_nfc_ultralight_progress_t board_nfc_ultralight_progress(void)
{
    return {};
}
extern "C" bool board_nfc_ultralight_result(board_nfc_tag_t *, uint8_t *, size_t, size_t *)
{
    return false;
}
extern "C" bool board_nfc_ultralight_write_start(
    const board_nfc_tag_t *, const uint8_t *, size_t, const uint8_t *, size_t)
{
    return false;
}
extern "C" bool board_nfc_type4_start(void)
{
    return false;
}
extern "C" bool board_nfc_content_start(const board_nfc_tag_t *t, const nfc_content_request_t *r)
{
    (void)t;
    (void)r;
    return false;
}
extern "C" bool board_nfc_magic_detect_start(const uint8_t p[4], const uint8_t *k, uint16_t n)
{
    (void)p;
    (void)k;
    (void)n;
    return false;
}
extern "C" bool board_nfc_magic_clone_start(const board_nfc_tag_t *s, const uint8_t *d, size_t n)
{
    (void)s;
    (void)d;
    (void)n;
    return false;
}
extern "C" board_nfc_magic_progress_t board_nfc_magic_progress(void)
{
    board_nfc_magic_progress_t p = {};
    return p;
}
extern "C" board_nfc_data_state_t board_nfc_type4_status(unsigned *p)
{
    if (p) {
        *p = 0;
    }
    return BOARD_NFC_DATA_IDLE;
}
extern "C" bool board_nfc_type4_result(board_nfc_tag_t *t, uint8_t *d, size_t c, size_t *n, nfc_passport_t *p)
{
    (void)t;
    (void)d;
    (void)c;
    (void)n;
    (void)p;
    return false;
}
extern "C" bool board_nfc_read_start(void)
{
    return false;
}
extern "C" bool board_nfc_read_start_mode(board_nfc_read_mode_t)
{
    return false;
}
extern "C" bool board_nfc_poll(board_nfc_tag_t *o)
{
    (void)o;
    return false;
}
extern "C" size_t board_nfc_read_dump(uint8_t *b, size_t c)
{
    (void)b;
    (void)c;
    return 0;
}
extern "C" void board_nfc_stop(void)
{
}
extern "C" bool board_nfc_write_start(const board_nfc_tag_t *t, const uint8_t *d, size_t l)
{
    (void)t;
    (void)d;
    (void)l;
    return false;
}
extern "C" board_nfc_wr_state_t board_nfc_write_status(int *pct)
{
    if (pct) {
        *pct = 0;
    }
    return BOARD_NFC_WR_IDLE;
}
extern "C" bool board_nfc_desfire_emulate_start(
    const board_nfc_tag_t *, const uint8_t *, size_t, const nfc_desfire_key_t *, size_t)
{
    return false;
}
extern "C" bool board_nfc_emulate_start(const board_nfc_tag_t *t, const uint8_t *d, size_t l)
{
    (void)t;
    (void)d;
    (void)l;
    return false;
}
extern "C" bool board_nfc_classic_sync_start(
    const board_nfc_tag_t *, const uint8_t *, const uint8_t *, size_t)
{
    return false;
}
extern "C" bool board_nfc_classic_sync_result(uint8_t *, size_t)
{
    return false;
}
extern "C" bool board_nfc_emulate_classic_saved(
    const board_nfc_tag_t *, const uint8_t *, size_t, board_nfc_classic_snapshot_cb, void *)
{
    return false;
}
extern "C" bool board_nfc_classic_emulation_available(void)
{
    return false;
}
extern "C" board_nfc_emu_state_t board_nfc_emulate_status(void)
{
    return BOARD_NFC_EMU_IDLE;
}
extern "C" bool board_nfc_mfc_recover_start(
    const board_nfc_tag_t *t, const uint8_t *d, size_t l, const uint8_t *k, uint16_t n)
{
    (void)t;
    (void)d;
    (void)l;
    (void)k;
    (void)n;
    return false;
}
extern "C" bool board_nfc_mfc_start(const uint8_t *k, uint16_t n)
{
    (void)k;
    (void)n;
    return false;
}
extern "C" bool board_nfc_mfc_read_selected(const board_nfc_tag_t *, const uint8_t *, uint16_t)
{
    return false;
}
extern "C" board_nfc_mfc_progress_t board_nfc_mfc_progress(void)
{
    board_nfc_mfc_progress_t p = {};
    p.state = BOARD_NFC_MFC_IDLE;
    return p;
}
extern "C" uint8_t board_nfc_mfc_result(uint8_t *d, size_t dc, uint8_t *a, uint8_t *b, uint64_t *fa,
    uint64_t *fb, uint64_t *vb, board_nfc_tag_t *t)
{
    (void)t;
    (void)vb;
    (void)d;
    (void)dc;
    (void)a;
    (void)b;
    (void)fa;
    (void)fb;
    return 0;
}

#endif
