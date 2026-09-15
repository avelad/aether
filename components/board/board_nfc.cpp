/* NFC on the ST25R3916, Phase 1: find a tag and read it.
 *
 * The chip is the one the Flipper Zero uses, and on this device it rides the
 * keyboard expansion -- so everything here is gated on the accessory, and it is
 * only powered inside the NFC app (board_nfc_read_start wakes it,
 * board_nfc_stop sleeps it).
 *
 * DRIVEN ON A DEDICATED TASK, AT 1 ms, and that is not a detail. rfalNfcWorker()
 * advances a state machine whose RF exchanges have windows of a few
 * milliseconds; the first version ticked it from the LVGL timer in 30 ms bursts
 * with 20 ms gaps, and in those gaps the anticollision of NFC-B/F/V cards died
 * -- only NFC-A, which is the simplest and fastest, survived. So only MIFARE
 * Classic read and a transport card the phone read did not. LILYGO's own
 * firmware runs the worker in a task calling it every 1 ms, and that is exactly
 * what this does: the task owns RFAL, and the app reads a mutex-protected result.
 *
 * WHY BOARD, NOT THE APP. The RFAL C stack is a component the app cannot include
 * without the board's chip handle, so the board owns the task and the app gets a
 * handful of C functions and a plain struct.
 */
#include "board.h"
#include "sdkconfig.h"

/* BOARD_IS_BASE is file-local in board.cpp, so derive it here from the same
 * CONFIGs -- undefined it would compile the AIR stub on a base board, which is
 * the bug that made every NFC call return false and no card ever read.
 *
 * AND THE VERSION TEST IS NOT OPTIONAL, for the same reason in reverse.
 * lilygo_device_driver 2.3.0 sets CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4 on
 * V2 as well, and V2 HAS NO ST25R3916 -- no reader, no SPI bus for one, and no
 * `chip().st25r3916` member in the driver to call. Testing only the device
 * would not have produced a quiet stub this time; it would have failed to
 * compile. Which is the better failure, but this is the honest condition:
 * the reader is on V1, and on V1 alone.
 *
 * (The AIR does carry an ST25R3916. It is stubbed here because nothing has
 * brought the AIR's reader up, not because the part is absent.) */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define BOARD_IS_BASE 1
#else
#define BOARD_IS_BASE 0
#endif

#if BOARD_IS_BASE

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lilygo_device_driver.h"

extern "C" {
#include "rfal_nfc.h"
#include "rfal_nfca.h"
#include "rfal_t2t.h"
#include "rfal_nfcv.h"
#include "rfal_st25tb.h"
#include "rfal_rf.h"
#include "rfal_utils.h"
}

#include "crypto1.h"

using Driver = lilygo_device_driver::TDisplayP4Driver;

static const char *TAG = "board_nfc";

/* LILYGO's proven figures. */
#define DISCOVERY_DURATION_MS   500
#define ACTIVE_HOLD_MS          100    /* keep a found card before re-arming */
#define RESTART_DELAY_MS         50
#define DUMP_MAX               1024

/* --- the shared result, written by the task and read by the app ---------- */
static SemaphoreHandle_t s_mutex;
static TaskHandle_t       s_task;
static volatile bool      s_stop;

static board_nfc_tag_t s_tag;          /* the last card seen                  */
static uint8_t         s_dump[DUMP_MAX];
static size_t          s_dump_len;
static bool            s_new;          /* a card not yet handed to the app    */

static bool nfc_chip_ready()
{
    auto &d = Driver::GetInstance();
    return d.IsTca8418Ready() && d.chip().st25r3916 != nullptr &&
           d.chip().st25r3916->initialized();
}

static board_nfc_type_t type_of(const rfalNfcDevice *dev)
{
    switch (dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA: {
        const uint8_t sak = dev->dev.nfca.selRes.sak;
        if (rfalNfcaIsSelResT4T(&dev->dev.nfca.selRes)) return BOARD_NFC_T_DESFIRE;
        if (sak & 0x08U) return BOARD_NFC_T_CLASSIC;
        return BOARD_NFC_T_ULTRALIGHT;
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

/* --- the dumps, run on the task while the card is activated --------------- */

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

static size_t dump_nfcv(const rfalNfcDevice *dev, uint8_t *buf, size_t cap)
{
    size_t n = 0;
    for (uint16_t blk = 0; n < cap && blk < 256; blk++) {
        uint8_t rx[32];
        uint16_t got = 0;
        if (rfalNfcvPollerReadSingleBlock(0x20, dev->nfcid, (uint8_t)blk,
                                          rx, sizeof rx, &got) != RFAL_ERR_NONE)
            break;
        if (got <= 1) break;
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
        memcpy(buf + n, b, sizeof b);
        n += sizeof b;
    }
    return n;
}

static size_t dump_of(const rfalNfcDevice *dev, uint8_t *buf, size_t cap)
{
    switch (dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA:
        /* Only Ultralight/NTAG is plain-byte readable; Classic is Phase 3,
         * T4T is APDU-only. */
        return type_of(dev) == BOARD_NFC_T_ULTRALIGHT ? dump_t2t(buf, cap) : 0;
    case RFAL_NFC_LISTEN_TYPE_NFCV:   return dump_nfcv(dev, buf, cap);
    case RFAL_NFC_LISTEN_TYPE_ST25TB: return dump_st25tb(buf, cap);
    default:                          return 0;
    }
}

/* THE SAME CARD, HELD, IS NOT NEWS. The task re-activates a card every ~100 ms
 * for as long as it sits on the reader; without this the app would rebuild its
 * result screen ten times a second. Only a DIFFERENT card (or the same one
 * re-presented after it left the field) counts as new. */
static uint8_t         s_last_uid[10];
static uint8_t         s_last_uid_len;
static board_nfc_type_t s_last_type;
static bool            s_have_last;

static bool same_as_last(const board_nfc_tag_t *t)
{
    return s_have_last && s_last_type == t->type &&
           s_last_uid_len == t->uid_len &&
           memcmp(s_last_uid, t->uid, t->uid_len) == 0;
}

/* Capture the activated device into the shared result. Runs on the task. */
static void capture(const rfalNfcDevice *dev)
{
    board_nfc_tag_t t = {};
    t.kind = kind_of(dev);
    t.type = type_of(dev);
    t.uid_len = dev->nfcidLen > sizeof t.uid ? (uint8_t)sizeof t.uid
                                             : dev->nfcidLen;
    if (dev->nfcid && t.uid_len) memcpy(t.uid, dev->nfcid, t.uid_len);
    if (dev->type == RFAL_NFC_LISTEN_TYPE_NFCA) {
        t.atqa = (uint16_t)dev->dev.nfca.sensRes.anticollisionInfo |
                 ((uint16_t)dev->dev.nfca.sensRes.platformInfo << 8);
        t.sak = dev->dev.nfca.selRes.sak;
    }
    t.writable = (t.type == BOARD_NFC_T_ULTRALIGHT ||
                  t.type == BOARD_NFC_T_ISO15693 ||
                  t.type == BOARD_NFC_T_ST25TB);

    if (same_as_last(&t)) return;          /* held card, already reported */

    /* The dump while the card is still activated -- this is the only moment it
     * can be read, before the deactivate below. */
    uint8_t dump[DUMP_MAX];
    const size_t dlen = t.writable ? dump_of(dev, dump, sizeof dump) : 0;

    memcpy(s_last_uid, t.uid, sizeof s_last_uid);
    s_last_uid_len = t.uid_len;
    s_last_type = t.type;
    s_have_last = true;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_tag = t;
    memcpy(s_dump, dump, dlen);
    s_dump_len = dlen;
    s_new = true;
    xSemaphoreGive(s_mutex);
}

static void nfc_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    auto *chip = d.chip().st25r3916.get();

    rfalNfcDiscoverParam p;
    rfalNfcDefaultDiscParams(&p);
    /* NFC compliance, as LILYGO uses -- not ISO. */
    p.techs2Find = RFAL_NFC_POLL_TECH_A | RFAL_NFC_POLL_TECH_B |
                   RFAL_NFC_POLL_TECH_F | RFAL_NFC_POLL_TECH_V |
                   RFAL_NFC_POLL_TECH_ST25TB;
    p.totalDuration = DISCOVERY_DURATION_MS;

    if (rfalNfcDiscover(&p) != RFAL_ERR_NONE) {
        ESP_LOGE(TAG, "discovery would not start");
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    s_have_last = false;
    TickType_t last_seen = xTaskGetTickCount();
    while (!s_stop) {
        chip->NfcWorker();

        if (rfalNfcIsDevActivated(rfalNfcGetState())) {
            rfalNfcDevice *dev = NULL;
            if (rfalNfcGetActiveDevice(&dev) == RFAL_ERR_NONE && dev != NULL)
                capture(dev);
            last_seen = xTaskGetTickCount();
            /* Hold the card, then deactivate but STAY in discovery so the next
             * card is caught without re-arming. */
            vTaskDelay(pdMS_TO_TICKS(ACTIVE_HOLD_MS));
            if (rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_DISCOVERY) != RFAL_ERR_NONE)
                vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
        } else if (s_have_last &&
                   xTaskGetTickCount() - last_seen >= pdMS_TO_TICKS(800)) {
            /* The card left the field -- so presenting it again is news. */
            s_have_last = false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    /* Back to idle, then to sleep: the chip is only powered inside the app. */
    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_IDLE);
    for (int i = 0; i < 20 && rfalNfcGetState() != RFAL_NFC_STATE_IDLE; i++) {
        chip->NfcWorker();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
    s_task = NULL;
    vTaskDelete(NULL);
}

/* --- writing ------------------------------------------------------------- */

static uint8_t  s_wr_data[DUMP_MAX];
static size_t   s_wr_len;
static board_nfc_type_t s_wr_type;
static volatile board_nfc_wr_state_t s_wr_state;
static volatile int      s_wr_pct;

/* Write the user memory of `s_wr_data` to the activated tag `dev`. Returns
 * BOARD_NFC_WR_DONE or _ERROR. The UID and the read-only lead pages are never
 * written: an ordinary card's UID is fixed, and T2T pages 0-3 are the UID, the
 * lock bytes and the capability container. */
static board_nfc_wr_state_t do_write(const rfalNfcDevice *dev)
{
    if (type_of(dev) != s_wr_type) return BOARD_NFC_WR_MISMATCH;

    switch (dev->type) {
    case RFAL_NFC_LISTEN_TYPE_NFCA: {              /* T2T: 4-byte pages */
        const uint8_t first = 4;                   /* user memory starts here */
        const size_t pages = s_wr_len / 4;
        if (pages <= first) return BOARD_NFC_WR_ERROR;
        for (size_t p = first; p < pages; p++) {
            if (rfalT2TPollerWrite((uint8_t)p, s_wr_data + p * 4) != RFAL_ERR_NONE)
                return BOARD_NFC_WR_ERROR;
            s_wr_pct = (int)((p - first + 1) * 100 / (pages - first));
        }
        return BOARD_NFC_WR_DONE;
    }
    case RFAL_NFC_LISTEN_TYPE_NFCV: {               /* 4-byte blocks */
        const size_t blocks = s_wr_len / 4;
        for (size_t b = 0; b < blocks && b < 256; b++) {
            if (rfalNfcvPollerWriteSingleBlock(0x20, dev->nfcid, (uint8_t)b,
                                               s_wr_data + b * 4, 4) != RFAL_ERR_NONE)
                return BOARD_NFC_WR_ERROR;
            s_wr_pct = (int)((b + 1) * 100 / blocks);
        }
        return BOARD_NFC_WR_DONE;
    }
    case RFAL_NFC_LISTEN_TYPE_ST25TB: {             /* 4-byte blocks */
        const size_t blocks = s_wr_len / 4;
        for (size_t b = 0; b < blocks && b < 64; b++) {
            rfalSt25tbBlock blk;
            memcpy(blk, s_wr_data + b * 4, sizeof blk);
            if (rfalSt25tbPollerWriteBlock((uint8_t)b, &blk) != RFAL_ERR_NONE)
                return BOARD_NFC_WR_ERROR;
            s_wr_pct = (int)((b + 1) * 100 / blocks);
        }
        return BOARD_NFC_WR_DONE;
    }
    default:
        return BOARD_NFC_WR_MISMATCH;
    }
}

static void write_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    auto *chip = d.chip().st25r3916.get();

    rfalNfcDiscoverParam p;
    rfalNfcDefaultDiscParams(&p);
    p.techs2Find = RFAL_NFC_POLL_TECH_A | RFAL_NFC_POLL_TECH_V | RFAL_NFC_POLL_TECH_ST25TB;
    p.totalDuration = DISCOVERY_DURATION_MS;

    if (rfalNfcDiscover(&p) != RFAL_ERR_NONE) {
        s_wr_state = BOARD_NFC_WR_ERROR;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    s_wr_state = BOARD_NFC_WR_WAIT;

    while (!s_stop && s_wr_state != BOARD_NFC_WR_DONE &&
           s_wr_state != BOARD_NFC_WR_ERROR) {
        chip->NfcWorker();
        if (rfalNfcIsDevActivated(rfalNfcGetState())) {
            rfalNfcDevice *dev = NULL;
            if (rfalNfcGetActiveDevice(&dev) == RFAL_ERR_NONE && dev != NULL) {
                if (type_of(dev) != s_wr_type) {
                    /* Wrong card -- say so, drop it, keep waiting for the right
                     * one rather than failing the whole write. */
                    s_wr_state = BOARD_NFC_WR_MISMATCH;
                    vTaskDelay(pdMS_TO_TICKS(ACTIVE_HOLD_MS));
                    rfalNfcDeactivate(RFAL_NFC_DEACTIVATE_DISCOVERY);
                } else {
                    s_wr_state = BOARD_NFC_WR_WRITING;
                    s_wr_state = do_write(dev);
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
    d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
    s_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_nfc_write_start(board_nfc_type_t type, const uint8_t *data, size_t len)
{
    if (!nfc_chip_ready() || data == NULL || len == 0) return false;
    if (type != BOARD_NFC_T_ULTRALIGHT && type != BOARD_NFC_T_ISO15693 &&
        type != BOARD_NFC_T_ST25TB)
        return false;
    if (s_task != NULL) return false;               /* something else is on */

    s_wr_len = len < sizeof s_wr_data ? len : sizeof s_wr_data;
    memcpy(s_wr_data, data, s_wr_len);
    s_wr_type = type;
    s_wr_state = BOARD_NFC_WR_WAIT;
    s_wr_pct = 0;
    s_stop = false;

    auto &d = Driver::GetInstance();
    if (!d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kActive))
        ESP_LOGW(TAG, "the NFC chip was already awake");

    if (xTaskCreate(write_task, "board_nfc_wr", 4096, NULL, 5, &s_task) != pdPASS) {
        s_task = NULL;
        s_wr_state = BOARD_NFC_WR_ERROR;
        d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
        return false;
    }
    return true;
}

extern "C" board_nfc_wr_state_t board_nfc_write_status(int *pct)
{
    if (pct) *pct = s_wr_pct;
    return s_wr_state;
}

/* --- emulation (NFC-A card emulation) ------------------------------------- */

static uint8_t  s_emu_uid[10];
static uint8_t  s_emu_uid_len;
static uint16_t s_emu_atqa;
static uint8_t  s_emu_sak;
static uint8_t  s_emu_data[DUMP_MAX];
static size_t   s_emu_len;
static volatile board_nfc_emu_state_t s_emu_state;

/* A Type-2 READ (0x30 blk) wants 16 bytes -- four pages from `blk`, wrapping at
 * the end of memory as the spec says. Serve them from the saved dump. */
static void t2t_read_response(uint8_t blk, uint8_t out[16])
{
    const size_t pages = s_emu_len / 4;
    for (int i = 0; i < 16; i++) {
        const size_t page = (pages ? ((blk + i / 4) % pages) : 0);
        const size_t off = page * 4 + (i % 4);
        out[i] = off < s_emu_len ? s_emu_data[off] : 0;
    }
}

static void emu_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();
    auto *chip = d.chip().st25r3916.get();

    rfalLmConfPA confA = {};
    confA.nfcidLen = (s_emu_uid_len >= 10) ? RFAL_LM_NFCID_LEN_10
                   : (s_emu_uid_len >= 7)  ? RFAL_LM_NFCID_LEN_07
                                           : RFAL_LM_NFCID_LEN_04;
    memcpy(confA.nfcid, s_emu_uid, s_emu_uid_len);
    confA.SENS_RES[0] = (uint8_t)(s_emu_atqa & 0xFF);
    confA.SENS_RES[1] = (uint8_t)(s_emu_atqa >> 8);
    confA.SEL_RES = s_emu_sak;

    static uint8_t rxBuf[64];
    uint16_t rxLen = 0;
    if (rfalListenStart(RFAL_LM_MASK_NFCA, &confA, NULL, NULL,
                        rxBuf, sizeof rxBuf, &rxLen) != RFAL_ERR_NONE) {
        s_emu_state = BOARD_NFC_EMU_ERROR;
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    s_emu_state = BOARD_NFC_EMU_WAIT;

    while (!s_stop) {
        rfalWorker();
        bool dataFlag = false;
        rfalBitRate br;
        const rfalLmState st = rfalListenGetState(&dataFlag, &br);

        if (st == RFAL_LM_STATE_ACTIVE_A || st == RFAL_LM_STATE_ACTIVE_Ax)
            s_emu_state = BOARD_NFC_EMU_ACTIVE;
        else if (st == RFAL_LM_STATE_IDLE || st == RFAL_LM_STATE_READY_A)
            s_emu_state = BOARD_NFC_EMU_WAIT;

        if (dataFlag) {
            const uint16_t bytes = (uint16_t)((rxLen + 7) / 8);   /* rxLen is bits */
            if (bytes >= 1 && rxBuf[0] == 0x30 && bytes >= 2) {   /* T2T READ */
                uint8_t resp[16];
                t2t_read_response(rxBuf[1], resp);
                rfalTransceiveBlockingTx(resp, sizeof resp, rxBuf, sizeof rxBuf,
                                         &rxLen, RFAL_TXRX_FLAGS_DEFAULT,
                                         rfalConvMsTo1fc(20));
            } else if (bytes >= 1 && (rxBuf[0] == 0x50 || rxBuf[0] == 0x52)) {
                rfalListenSetState(RFAL_LM_STATE_SLEEP_A);      /* HALT / WUPA */
            } else {
                /* Anything we do not implement (WRITE, sector auth): let the
                 * frame go unanswered rather than sending a wrong reply. */
                rfalListenSetState(st);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    rfalListenStop();
    d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
    (void)chip;
    s_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_nfc_emulate_start(const board_nfc_tag_t *tag,
                                        const uint8_t *data, size_t len)
{
    if (!nfc_chip_ready() || tag == NULL) return false;
    if (tag->kind != BOARD_NFC_A) return false;
    if (s_task != NULL) return false;

    s_emu_uid_len = tag->uid_len > sizeof s_emu_uid ? (uint8_t)sizeof s_emu_uid
                                                    : tag->uid_len;
    memcpy(s_emu_uid, tag->uid, s_emu_uid_len);
    s_emu_atqa = tag->atqa;
    s_emu_sak = tag->sak;
    s_emu_len = (data && len) ? (len < sizeof s_emu_data ? len : sizeof s_emu_data) : 0;
    if (s_emu_len) memcpy(s_emu_data, data, s_emu_len);
    s_emu_state = BOARD_NFC_EMU_WAIT;
    s_stop = false;

    auto &d = Driver::GetInstance();
    if (!d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kActive))
        ESP_LOGW(TAG, "the NFC chip was already awake");

    if (xTaskCreate(emu_task, "board_nfc_emu", 4096, NULL, 5, &s_task) != pdPASS) {
        s_task = NULL;
        s_emu_state = BOARD_NFC_EMU_ERROR;
        d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
        return false;
    }
    return true;
}

extern "C" board_nfc_emu_state_t board_nfc_emulate_status(void)
{
    return s_emu_state;
}

extern "C" bool board_nfc_read_start(void)
{
    if (!nfc_chip_ready()) return false;
    if (s_task != NULL) return true;               /* already running */

    if (s_mutex == NULL) s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL) return false;

    auto &d = Driver::GetInstance();
    /* Wake it; already-awake is not a failure -- the discover in the task is the
     * real gate. */
    if (!d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kActive))
        ESP_LOGW(TAG, "the NFC chip was already awake");

    s_stop = false;
    s_new = false;
    s_dump_len = 0;
    /* 4 KB: the RFAL worker plus a 1 KB dump buffer on the stack. */
    if (xTaskCreate(nfc_task, "board_nfc", 4096, NULL, 5, &s_task) != pdPASS) {
        s_task = NULL;
        d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
        return false;
    }
    return true;
}

extern "C" bool board_nfc_poll(board_nfc_tag_t *out)
{
    if (out == NULL || s_mutex == NULL) return false;
    bool got = false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_new) { *out = s_tag; s_new = false; got = true; }
    xSemaphoreGive(s_mutex);
    return got;
}

extern "C" size_t board_nfc_read_dump(uint8_t *buf, size_t cap)
{
    if (buf == NULL || cap == 0 || s_mutex == NULL) return 0;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const size_t n = s_dump_len < cap ? s_dump_len : cap;
    memcpy(buf, s_dump, n);
    xSemaphoreGive(s_mutex);
    return n;
}

extern "C" void board_nfc_stop(void)
{
    if (s_task == NULL) return;
    s_stop = true;
    /* The task deactivates and sleeps the chip on its way out. Wait for it so a
     * second start does not race a dying task. */
    for (int i = 0; i < 100 && s_task != NULL; i++) vTaskDelay(pdMS_TO_TICKS(5));
}

/* ======================================================================== *
 *  MIFARE Classic — software Crypto1 over the raw transceive.  (Phase 3)
 *
 *  The ST25R3916 has no Crypto1, so every authenticated byte is enciphered here
 *  in software (components/crypto1) and shipped bit by bit: MIFARE carries nine
 *  bits per byte -- eight of data and a parity bit that is itself part of the
 *  keystream -- so frames leave with the reader's automatic parity OFF, the
 *  parity woven in by hand, and come back with parity KEPT to be stripped the
 *  same way. After authentication the cipher free-runs and both directions draw
 *  from that one continuous keystream.
 *
 *  A failed MIFARE authentication halts the card, and a dictionary is hundreds
 *  of tries, so this drives the low-level NFC-A poller directly and reselects
 *  (WUPA + anticollision) before each attempt -- milliseconds, where the
 *  discovery loop the read path uses is half a second.
 *
 *  UNVERIFIED ON HARDWARE. The cipher is host-proven; this transport's framing
 *  and timing are bench work and are not proven until a default-key sector
 *  actually reads. The ESP_LOGs are here for that bring-up.
 * ======================================================================== */
#define MFC_SECTORS_1K  16
#define MFC_MAXKEYS     512
#define MFC_ENC_FLAGS   ( (uint32_t)RFAL_TXRX_FLAGS_CRC_TX_MANUAL \
                        | (uint32_t)RFAL_TXRX_FLAGS_CRC_RX_KEEP   \
                        | (uint32_t)RFAL_TXRX_FLAGS_PAR_TX_NONE   \
                        | (uint32_t)RFAL_TXRX_FLAGS_PAR_RX_KEEP   \
                        | (uint32_t)RFAL_TXRX_FLAGS_AGC_ON )

static volatile board_nfc_mfc_state_t s_mfc_state = BOARD_NFC_MFC_IDLE;
static volatile uint8_t  s_mfc_cur;
static volatile uint8_t  s_mfc_opened;
static volatile uint16_t s_mfc_kidx;
static uint16_t s_mfc_kcnt;
static uint8_t  s_mfc_sectors = MFC_SECTORS_1K;
#define MFC_DUMP_SIZE (MFC_SECTORS_1K * 4 * 16)
/* The dump and the key copy live in PSRAM, not the .bss: ~4 KB of internal RAM
 * here was enough to starve the startup DMA-pool reservation and hang the boot.
 * Allocated once, on the first attack, and kept. keyA/keyB stay static -- 192
 * bytes is not worth a pointer. */
static uint8_t *s_mfc_dump;
static uint8_t  s_mfc_keyA[MFC_SECTORS_1K][6];
static uint8_t  s_mfc_keyB[MFC_SECTORS_1K][6];
static uint64_t s_mfc_foundA, s_mfc_foundB;
static uint8_t *s_mfc_keys;             /* PSRAM key copy, MFC_MAXKEYS*6 */
static uint16_t s_mfc_nkeys;

/* ISO 14443-A CRC (CRC_A): init 0x6363, reflected poly 0x8408. */
static uint16_t crc_a(const uint8_t *d, int n)
{
    uint16_t crc = 0x6363;
    for (int i = 0; i < n; i++) {
        uint8_t b = (uint8_t)(d[i] ^ (uint8_t)crc);
        b = (uint8_t)(b ^ (b << 4));
        crc = (uint16_t)((crc >> 8) ^ ((uint16_t)b << 8) ^ ((uint16_t)b << 3)
                         ^ ((uint16_t)b >> 4));
    }
    return crc;
}

/* Pack n data bytes as 8 data bits (LSB first) + 1 parity bit each. */
static uint16_t mfc_pack(const uint8_t *data, uint8_t n, const uint8_t *par,
                         uint8_t *out)
{
    memset(out, 0, (size_t)(n * 9 + 7) / 8);
    uint16_t bit = 0;
    for (uint8_t i = 0; i < n; i++) {
        for (uint8_t b = 0; b < 8; b++) {
            if (data[i] & (1u << b)) out[bit >> 3] |= (uint8_t)(1u << (bit & 7));
            bit++;
        }
        if (par[i]) out[bit >> 3] |= (uint8_t)(1u << (bit & 7));
        bit++;
    }
    return bit;
}

/* De-interleave a 9-bit-per-byte RX stream back to bytes; parity discarded. */
static uint8_t mfc_unpack(const uint8_t *in, uint16_t bits, uint8_t *out,
                          uint8_t cap)
{
    uint8_t n = 0;
    for (uint16_t base = 0; base + 8U <= bits && n < cap; base += 9) {
        uint8_t v = 0;
        for (uint8_t b = 0; b < 8; b++)
            if (in[(base + b) >> 3] & (1u << ((base + b) & 7)))
                v |= (uint8_t)(1u << b);
        out[n++] = v;
    }
    return n;
}

/* One transceive on the active card, lengths in bits. Returns RX bits or -1.
 *
 * The worker here MUST be rfalWorker(), the low-level RF one -- a manual
 * rfalStartTransceive() is its state machine to advance, NOT the high-level
 * rfalNfcWorker() the discovery loop uses. Driving the wrong one leaves the
 * transceive BUSY for ever, and the first bench run did exactly that: it hung
 * the task, starved the co-processor and froze the screen. The bound is the
 * belt to that: even a wedged transceive returns here. */
static int mfc_xcv(uint8_t *tx, uint16_t txbits, uint8_t *rx, uint16_t rxcapbits,
                   uint32_t flags)
{
    uint16_t rcvd = 0;
    rfalTransceiveContext ctx;
    ctx.txBuf = tx;   ctx.txBufLen = txbits;
    ctx.rxBuf = rx;   ctx.rxBufLen = rxcapbits;   ctx.rxRcvdLen = &rcvd;
    ctx.flags = flags;  ctx.fwt = 20000;   /* ~1.2 ms at 13.56 MHz; the NRT fires */
    if (rfalStartTransceive(&ctx) != RFAL_ERR_NONE) return -1;
    ReturnCode e;
    int guard = 0;
    do {
        rfalWorker();
        e = rfalGetTransceiveStatus();
    } while (e == RFAL_ERR_BUSY && ++guard < 20000);
    if (e != RFAL_ERR_NONE) return -1;
    return (int)rcvd;
}

/* Wake and reselect the card: fills uid (returns its length) and SAK. */
static bool mfc_select(uint8_t *uid, uint8_t *uidlen, uint8_t *sak)
{
    rfalNfcaSensRes sens;
    if (rfalNfcaPollerCheckPresence(RFAL_14443A_SHORTFRAME_CMD_WUPA, &sens)
            != RFAL_ERR_NONE)
        return false;
    bool coll = false;
    rfalNfcaSelRes sel;
    if (rfalNfcaPollerSingleCollisionResolution(1, &coll, &sel, uid, uidlen)
            != RFAL_ERR_NONE)
        return false;
    if (sak) *sak = sel.sak;
    return true;
}

/* First-authentication to `block`. On success the cipher `cs` is left
 * authenticated for the reads that follow. */
static bool mfc_auth(crypto1_state_t *cs, uint32_t uid, uint8_t block,
                     bool key_b, const uint8_t key[6])
{
    /* AUTH (clear): the chip adds CRC and parity; the 4-byte nonce reply has
     * neither CRC nor a check we want RFAL to make. */
    uint8_t cmd[2] = { (uint8_t)(key_b ? 0x61 : 0x60), block };
    uint8_t ntb[8];
    int rb = mfc_xcv(cmd, (uint16_t)rfalConvBytesToBits(2), ntb,
                     (uint16_t)rfalConvBytesToBits(sizeof ntb),
                     (uint32_t)RFAL_TXRX_FLAGS_CRC_TX_AUTO
                     | (uint32_t)RFAL_TXRX_FLAGS_CRC_RX_MANUAL
                     | (uint32_t)RFAL_TXRX_FLAGS_PAR_TX_AUTO
                     | (uint32_t)RFAL_TXRX_FLAGS_PAR_RX_REMV
                     | (uint32_t)RFAL_TXRX_FLAGS_AGC_ON);
    if (rb < (int)rfalConvBytesToBits(4)) return false;
    uint32_t nt = ((uint32_t)ntb[0] << 24) | ((uint32_t)ntb[1] << 16)
                | ((uint32_t)ntb[2] << 8) | ntb[3];

    uint64_t k = 0;
    for (int i = 0; i < 6; i++) k = (k << 8) | key[i];
    crypto1_init(cs, k);
    crypto1_word(cs, uid ^ nt, 0);          /* absorb uid ^ nt */

    /* {nR}{aR}: the reader nonce is fed into the cipher, the answer free-runs;
     * each byte carries an enciphered parity bit. */
    const uint32_t nr = 0xa1b2c3d4u;
    const uint32_t ar = crypto1_prng_successor(nt, 64);
    uint8_t ct[8], par[8];
    for (int i = 0; i < 4; i++) {
        uint8_t pt = (uint8_t)(nr >> (24 - 8 * i));
        ct[i]  = (uint8_t)(pt ^ crypto1_byte(cs, pt, 0));
        par[i] = (uint8_t)(crypto1_oddparity(pt) ^ crypto1_peek(cs));
    }
    for (int i = 0; i < 4; i++) {
        uint8_t pt = (uint8_t)(ar >> (24 - 8 * i));
        ct[4 + i]  = (uint8_t)(pt ^ crypto1_byte(cs, 0, 0));
        par[4 + i] = (uint8_t)(crypto1_oddparity(pt) ^ crypto1_peek(cs));
    }
    uint8_t tx[16];
    uint16_t txbits = mfc_pack(ct, 8, par, tx);

    /* {aT}: 4 enciphered bytes, nine bits each. */
    uint8_t rx[8];
    rb = mfc_xcv(tx, txbits, rx, (uint16_t)(sizeof rx * 8), MFC_ENC_FLAGS);
    if (rb < 36) return false;
    uint8_t atb[4];
    mfc_unpack(rx, (uint16_t)rb, atb, 4);
    uint32_t at = 0;
    for (int i = 0; i < 4; i++)
        at = (at << 8) | (uint8_t)(atb[i] ^ crypto1_byte(cs, 0, 0));
    return at == crypto1_prng_successor(nt, 96);
}

/* Enciphered READ of one 16-byte block; only valid after mfc_auth to its
 * sector. */
static bool mfc_read(crypto1_state_t *cs, uint8_t block, uint8_t out[16])
{
    uint8_t plain[4] = { 0x30, block, 0, 0 };
    uint16_t c = crc_a(plain, 2);
    plain[2] = (uint8_t)(c & 0xFF);
    plain[3] = (uint8_t)(c >> 8);
    uint8_t ct[4], par[4];
    for (int i = 0; i < 4; i++) {
        ct[i]  = (uint8_t)(plain[i] ^ crypto1_byte(cs, 0, 0));
        par[i] = (uint8_t)(crypto1_oddparity(plain[i]) ^ crypto1_peek(cs));
    }
    uint8_t tx[8];
    uint16_t txbits = mfc_pack(ct, 4, par, tx);
    uint8_t rx[24];                       /* 18 bytes * 9 bits = 162 */
    int rb = mfc_xcv(tx, txbits, rx, (uint16_t)(sizeof rx * 8), MFC_ENC_FLAGS);
    if (rb < 18 * 9) return false;
    uint8_t resp[18];
    mfc_unpack(rx, (uint16_t)rb, resp, 18);
    for (int i = 0; i < 18; i++)
        resp[i] = (uint8_t)(resp[i] ^ crypto1_byte(cs, 0, 0));
    if (crc_a(resp, 16) != (uint16_t)(resp[16] | (resp[17] << 8))) return false;
    memcpy(out, resp, 16);
    return true;
}

/* The dictionary sweep. Returns the final state; the task does the cleanup. */
static board_nfc_mfc_state_t mfc_run(void)
{
    rfalNfcaPollerInitialize();
    rfalFieldOnAndStartGT();

    uint8_t uid[10], uidlen = 0, sak = 0;
    for (int tries = 0; !mfc_select(uid, &uidlen, &sak); tries++) {
        if (s_stop) return BOARD_NFC_MFC_ERROR;
        rfalWorker();
        vTaskDelay(pdMS_TO_TICKS(50));
        if (tries > 200) return BOARD_NFC_MFC_NOCARD;
    }
    ESP_LOGI(TAG, "MFC: card selected, uidlen=%u sak=%02X", uidlen, sak);

    const uint8_t *u = (uidlen > 4) ? uid + (uidlen - 4) : uid;
    const uint32_t uidw = ((uint32_t)u[0] << 24) | ((uint32_t)u[1] << 16)
                        | ((uint32_t)u[2] << 8) | u[3];

    s_mfc_state = BOARD_NFC_MFC_RUNNING;
    for (uint8_t sec = 0; sec < s_mfc_sectors && !s_stop; sec++) {
        s_mfc_cur = sec;
        const uint8_t blk0 = (uint8_t)(sec * 4);
        bool gotA = false, gotB = false;

        for (uint16_t ki = 0; ki < s_mfc_nkeys && !s_stop && !(gotA && gotB); ki++) {
            s_mfc_kidx = ki;
            const uint8_t *key = s_mfc_keys + (size_t)ki * 6;

            /* A breath between keys: the auth and reselect below are tight RF
             * spins, and a whole sweep of them back to back would starve the
             * idle task's watchdog and the co-processor. One tick per key is
             * invisible to the RF and keeps the rest of the system alive. */
            vTaskDelay(1);

            for (int kt = 0; kt < 2 && !s_stop; kt++) {
                const bool key_b = (kt == 1);
                if (key_b ? gotB : gotA) continue;
                if (!mfc_select(uid, &uidlen, &sak)) {
                    vTaskDelay(pdMS_TO_TICKS(5));
                    if (!mfc_select(uid, &uidlen, &sak))
                        return BOARD_NFC_MFC_NOCARD;
                }
                crypto1_state_t cs;
                if (!mfc_auth(&cs, uidw, blk0, key_b, key)) continue;
                if (key_b) { memcpy(s_mfc_keyB[sec], key, 6); s_mfc_foundB |= (1ull << sec); gotB = true; }
                else       { memcpy(s_mfc_keyA[sec], key, 6); s_mfc_foundA |= (1ull << sec); gotA = true; }
                for (uint8_t b = 0; b < 4; b++) {
                    uint8_t data[16];
                    if (mfc_read(&cs, (uint8_t)(blk0 + b), data))
                        memcpy(&s_mfc_dump[(size_t)(blk0 + b) * 16], data, 16);
                    else break;   /* trailer or a re-auth boundary */
                }
            }
        }
        if (gotA || gotB) s_mfc_opened = (uint8_t)(s_mfc_opened + 1);
    }
    ESP_LOGI(TAG, "MFC: done, %u/%u sectors opened", s_mfc_opened, s_mfc_sectors);
    return s_stop ? BOARD_NFC_MFC_ERROR : BOARD_NFC_MFC_DONE;
}

static void mfc_task(void *arg)
{
    (void)arg;
    auto &d = Driver::GetInstance();

    s_mfc_state = mfc_run();

    rfalFieldOff();
    for (int i = 0; i < 20; i++) { rfalWorker(); vTaskDelay(pdMS_TO_TICKS(1)); }
    d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
    s_task = NULL;
    vTaskDelete(NULL);
}

extern "C" bool board_nfc_mfc_start(const uint8_t *keys, uint16_t nkeys)
{
    if (!nfc_chip_ready() || keys == NULL || nkeys == 0) return false;
    if (s_task != NULL) return false;
    if (nkeys > MFC_MAXKEYS) nkeys = MFC_MAXKEYS;

    /* Buffers in PSRAM, allocated once and kept -- see the note by the state. */
    if (s_mfc_dump == NULL)
        s_mfc_dump = (uint8_t *)heap_caps_malloc(MFC_DUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (s_mfc_keys == NULL)
        s_mfc_keys = (uint8_t *)heap_caps_malloc(MFC_MAXKEYS * 6, MALLOC_CAP_SPIRAM);
    if (s_mfc_dump == NULL || s_mfc_keys == NULL) {
        ESP_LOGE(TAG, "MFC: out of PSRAM for the dump/keys");
        return false;
    }

    memcpy(s_mfc_keys, keys, (size_t)nkeys * 6);
    s_mfc_nkeys = nkeys;
    s_mfc_kcnt = nkeys;
    s_mfc_sectors = MFC_SECTORS_1K;
    s_mfc_cur = s_mfc_opened = 0;
    s_mfc_kidx = 0;
    s_mfc_foundA = s_mfc_foundB = 0;
    memset(s_mfc_dump, 0, MFC_DUMP_SIZE);
    memset(s_mfc_keyA, 0, sizeof s_mfc_keyA);
    memset(s_mfc_keyB, 0, sizeof s_mfc_keyB);
    s_mfc_state = BOARD_NFC_MFC_WAIT;
    s_stop = false;

    auto &d = Driver::GetInstance();
    if (!d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kActive))
        ESP_LOGW(TAG, "the NFC chip was already awake");

    if (xTaskCreate(mfc_task, "board_nfc_mfc", 8192, NULL, 5, &s_task) != pdPASS) {
        s_task = NULL;
        s_mfc_state = BOARD_NFC_MFC_ERROR;
        d.SetSt25r3916OperatingMode(Driver::St25r3916OperatingMode::kSleep);
        return false;
    }
    return true;
}

extern "C" board_nfc_mfc_progress_t board_nfc_mfc_progress(void)
{
    board_nfc_mfc_progress_t p;
    p.state      = s_mfc_state;
    p.sectors    = s_mfc_sectors;
    p.cur_sector = s_mfc_cur;
    p.opened     = s_mfc_opened;
    p.key_index  = s_mfc_kidx;
    p.key_count  = s_mfc_kcnt;
    return p;
}

extern "C" uint8_t board_nfc_mfc_result(uint8_t *dump, size_t dump_cap,
                                        uint8_t *key_a, uint8_t *key_b,
                                        uint64_t *found_a, uint64_t *found_b)
{
    const size_t dn = (size_t)s_mfc_sectors * 64;
    if (dump && s_mfc_dump) memcpy(dump, s_mfc_dump, dn < dump_cap ? dn : dump_cap);
    if (key_a) memcpy(key_a, s_mfc_keyA, (size_t)s_mfc_sectors * 6);
    if (key_b) memcpy(key_b, s_mfc_keyB, (size_t)s_mfc_sectors * 6);
    if (found_a) *found_a = s_mfc_foundA;
    if (found_b) *found_b = s_mfc_foundB;
    return s_mfc_sectors;
}

#else  /* AIR: no expansion NFC */

extern "C" bool   board_nfc_read_start(void) { return false; }
extern "C" bool   board_nfc_poll(board_nfc_tag_t *o) { (void)o; return false; }
extern "C" size_t board_nfc_read_dump(uint8_t *b, size_t c) { (void)b; (void)c; return 0; }
extern "C" void   board_nfc_stop(void) {}
extern "C" bool   board_nfc_write_start(board_nfc_type_t t, const uint8_t *d, size_t l)
{ (void)t; (void)d; (void)l; return false; }
extern "C" board_nfc_wr_state_t board_nfc_write_status(int *pct)
{ if (pct) *pct = 0; return BOARD_NFC_WR_IDLE; }
extern "C" bool board_nfc_emulate_start(const board_nfc_tag_t *t, const uint8_t *d, size_t l)
{ (void)t; (void)d; (void)l; return false; }
extern "C" board_nfc_emu_state_t board_nfc_emulate_status(void) { return BOARD_NFC_EMU_IDLE; }
extern "C" bool board_nfc_mfc_start(const uint8_t *k, uint16_t n)
{ (void)k; (void)n; return false; }
extern "C" board_nfc_mfc_progress_t board_nfc_mfc_progress(void)
{ board_nfc_mfc_progress_t p = {}; p.state = BOARD_NFC_MFC_IDLE; return p; }
extern "C" uint8_t board_nfc_mfc_result(uint8_t *d, size_t dc, uint8_t *a, uint8_t *b,
                                        uint64_t *fa, uint64_t *fb)
{ (void)d; (void)dc; (void)a; (void)b; (void)fa; (void)fb; return 0; }

#endif
