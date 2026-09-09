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
 * CONFIG -- undefined it would compile the AIR stub on a base board, which is
 * the bug that made every NFC call return false and no card ever read. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4)
#define BOARD_IS_BASE 1
#else
#define BOARD_IS_BASE 0
#endif

#if BOARD_IS_BASE

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lilygo_device_driver_library.h"

extern "C" {
#include "rfal_nfc.h"
#include "rfal_nfca.h"
#include "rfal_t2t.h"
#include "rfal_nfcv.h"
#include "rfal_st25tb.h"
#include "rfal_rf.h"
#include "rfal_utils.h"
}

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

#endif
