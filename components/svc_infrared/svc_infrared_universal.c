/*
 * The universal libraries are Flipper's .ir files, fetched to the card on
 * request rather than carried in the firmware (they are 600 KB of a slot that
 * has little to spare). Each comes from the upstream commit the vendored copy
 * is pinned to and is kept only with the size and SHA-256 recorded at build
 * time. A file already on the card is never replaced, so a newer or edited
 * library the user copied there stays.
 *
 * Its own task, not the service worker: a download takes seconds to minutes
 * and the worker must keep answering key presses and captures meanwhile.
 */
#include "svc_infrared_universal.h"

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static SemaphoreHandle_t lock;
static ir_universals_t state;
static atomic_bool cancel;
static uint32_t base; /* bytes of the files already finished in this run */

bool ir_universals_init(void)
{
    if (!lock) {
        lock = xSemaphoreCreateMutex();
    }
    return lock != NULL;
}

static bool locked(void)
{
    return lock && xSemaphoreTake(lock, portMAX_DELAY) == pdTRUE;
}

static void path_of(size_t i, char *out, size_t capacity)
{
    snprintf(out, capacity, IR_UNIVERSAL_DIR "/%s.ir", ir_universal_assets[i].name);
}

static unsigned on_card(void)
{
    unsigned ready = 0;
    for (size_t i = 0; i < IR_UNIVERSAL_COUNT; i++) {
        char path[96];
        struct stat st;
        path_of(i, path, sizeof path);
        if (!stat(path, &st) && st.st_size > 0) {
            ready |= 1u << i;
        }
    }
    return ready;
}

void ir_universals_scan(void)
{
    unsigned ready = on_card();
    if (locked()) {
        state.ready = ready;
        xSemaphoreGive(lock);
    }
}

void ir_universals_get(ir_universals_t *out)
{
    if (locked()) {
        *out = state;
        xSemaphoreGive(lock);
    } else {
        *out = (ir_universals_t){0};
    }
}

static void progress(uint32_t done, void *ctx)
{
    (void)ctx;
    if (locked()) {
        state.done = base + done;
        xSemaphoreGive(lock);
    }
}

static void finish(ir_lib_state_t result, os_fetch_err_t error)
{
    unsigned ready = on_card();
    if (locked()) {
        state.ready = ready;
        state.error = error;
        state.state = result;
        xSemaphoreGive(lock);
    }
}

static void download_task(void *arg)
{
    (void)arg;
    bool made = (!mkdir("/sdcard/infrared", 0777) || errno == EEXIST) &&
                (!mkdir(IR_UNIVERSAL_DIR, 0777) || errno == EEXIST);
    os_fetch_err_t err = made ? OS_FETCH_OK : OS_FETCH_E_CARD;
    base = 0;
    for (size_t i = 0; err == OS_FETCH_OK && i < IR_UNIVERSAL_COUNT; i++) {
        if (on_card() & (1u << i)) {
            continue;
        }
        char url[192];
        char path[96];
        if (!ir_universal_url(i, url, sizeof url)) {
            err = OS_FETCH_E_MEMORY;
            break;
        }
        path_of(i, path, sizeof path);
        if (locked()) {
            state.current = (unsigned)i;
            xSemaphoreGive(lock);
        }
        const os_fetch_req_t req = {
            .url = url,
            .path = path,
            .size = ir_universal_assets[i].size,
            .sha256 = ir_universal_assets[i].sha256,
            .user_agent = "aether-infrared/1.0",
        };
        err = os_fetch_file(&req, &cancel, progress, NULL);
        base += ir_universal_assets[i].size;
        ir_universals_scan(); /* each library is usable as soon as it lands */
    }
    /* Cancelling is not a failure: the view goes back to "not downloaded". */
    finish(err == OS_FETCH_OK || err == OS_FETCH_E_CANCELLED ? IR_LIB_IDLE : IR_LIB_FAILED, err);
    vTaskDelete(NULL);
}

bool svc_ir_universals_download(void)
{
    unsigned ready = on_card();
    if (!locked()) {
        return false;
    }
    if (state.state == IR_LIB_DOWNLOADING) {
        xSemaphoreGive(lock);
        return false;
    }
    uint32_t total = 0;
    for (size_t i = 0; i < IR_UNIVERSAL_COUNT; i++) {
        if (!(ready & (1u << i))) {
            total += ir_universal_assets[i].size;
        }
    }
    state = (ir_universals_t){.ready = ready, .state = IR_LIB_DOWNLOADING, .total = total};
    atomic_store(&cancel, false);
    xSemaphoreGive(lock);
    /* TLS needs the room: the handshake alone is several KB of stack. */
    if (xTaskCreate(download_task, "ir_fetch", 8192, NULL, 3, NULL) != pdPASS) {
        finish(IR_LIB_FAILED, OS_FETCH_E_MEMORY);
        return false;
    }
    return true;
}

void svc_ir_universals_cancel(void)
{
    atomic_store(&cancel, true);
}
