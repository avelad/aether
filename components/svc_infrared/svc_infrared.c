/* One worker owns SD files, the metadata engine, protocol objects and the IR
 * HAL. UI requests are bounded and non-blocking; snapshots contain no widgets. */
#include "svc_infrared.h"
#include "svc_infrared_universal.h"
#include "board_infrared.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define IR_DIR           "/sdcard/infrared"
#define IR_INDEX         IR_DIR "/library.tsv"
static SemaphoreHandle_t mutex, wake;
static ir_model_t *work, *published;
static ir_signal_t pending, frame, last_sent;
static uint32_t *published_trace;
static size_t trace_count;
static ir_request_t requests[8];
static uint32_t request_ids[8], request_epochs[8], next_id;
static unsigned head, tail;
static atomic_bool cancel_tx;
static atomic_uint cancel_epoch;
static unsigned operation_epoch;
static bool active;
static ir_reader_t *universal;
static int64_t next_send;
static bool universal_retry;
static bool universal_attempt;

static void publish(void)
{
    work->frequency = pending.frequency;
    work->pulses = pending.count;
    work->address = pending.message.address;
    work->command = pending.message.command;
    snprintf(work->protocol, sizeof(work->protocol), "%s", ir_signal_protocol(&pending));
    snprintf(work->signal_name, sizeof(work->signal_name), "%s", pending.name);
    xSemaphoreTake(mutex, portMAX_DELAY);
    work->generation = published->generation + 1;
    *published = *work;
    trace_count = pending.count;
    if (trace_count) {
        memcpy(published_trace, pending.timings, trace_count * sizeof(uint32_t));
    }
    xSemaphoreGive(mutex);
}
bool svc_ir_get(ir_model_t *out)
{
    if (!mutex || !out || xSemaphoreTake(mutex, 0) != pdTRUE) {
        return false;
    }
    *out = *published;
    xSemaphoreGive(mutex);
    ir_universals_get(&out->universals);
    return true;
}
size_t svc_ir_trace(uint32_t *timings, size_t cap)
{
    if (!mutex || !timings || xSemaphoreTake(mutex, 0) != pdTRUE) {
        return 0;
    }
    size_t n = trace_count < cap ? trace_count : cap;
    memcpy(timings, published_trace, n * sizeof(*timings));
    xSemaphoreGive(mutex);
    return n;
}
static bool radio_command(ir_command_t command)
{
    return command == IR_RECEIVE || command == IR_SEND_PENDING || command == IR_SEND_BUTTON ||
           command == IR_FILE_SEND || command == IR_UNIVERSAL_START || command == IR_UNIVERSAL_CONTINUE;
}
uint32_t svc_ir_submit(const ir_request_t *r)
{
    if (!mutex || !r || xSemaphoreTake(mutex, 0) != pdTRUE) {
        return 0;
    }
    bool cancel = r->command == IR_CANCEL || r->command == IR_CLOSE || r->command == IR_UNIVERSAL_FOUND ||
                  r->command == IR_UNIVERSAL_PAUSE || r->command == IR_UNIVERSAL_STOP;
    if (cancel) {
        /* Leaving or pausing also cancels taps already queued before this one.
         * Keep storage edits, but do not let a full send queue strand Close. */
        unsigned destination = head;
        for (unsigned source = head; source != tail; source = (source + 1) % 8) {
            if (!radio_command(requests[source].command)) {
                requests[destination] = requests[source];
                request_ids[destination] = request_ids[source];
                request_epochs[destination] = request_epochs[source];
                destination = (destination + 1) % 8;
            }
        }
        tail = destination;
    }
    unsigned next = (tail + 1) % 8;
    if (next == head) {
        xSemaphoreGive(mutex);
        return 0;
    }
    if (cancel) {
        atomic_fetch_add(&cancel_epoch, 1);
        atomic_store(&cancel_tx, true);
    }
    uint32_t id = ++next_id;
    if (!id) {
        id = ++next_id;
    }
    requests[tail] = *r;
    request_ids[tail] = id;
    request_epochs[tail] = atomic_load(&cancel_epoch);
    tail = next;
    xSemaphoreGive(mutex);
    xSemaphoreGive(wake);
    return id;
}
void svc_ir_close(void)
{
    atomic_store(&cancel_tx, true);
    ir_request_t request = {.command = IR_CLOSE};
    svc_ir_submit(&request);
}
static bool dequeue(ir_request_t *r, uint32_t *id, unsigned *epoch)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool available = head != tail;
    if (available) {
        *r = requests[head];
        *id = request_ids[head];
        *epoch = request_epochs[head];
        head = (head + 1) % 8;
    }
    xSemaphoreGive(mutex);
    return available;
}
static bool cancelled(void *unused)
{
    (void)unused;
    return atomic_load(&cancel_tx) || operation_epoch != atomic_load(&cancel_epoch);
}
static void stop(void)
{
    board_ir_receive_stop();
    ir_reader_close(universal);
    universal = NULL;
    work->paused = true;
    universal_attempt = false;
}
static bool persist(void)
{
    if (sg_library_save(&work->library, IR_INDEX)) {
        return true;
    }
    work->ready = sg_library_load(&work->library, IR_INDEX);
    return false;
}
static bool safe_file(const char *s)
{
    return s && *s && strcmp(s, ".") != 0 && strcmp(s, "..") != 0 && !strpbrk(s, "/\\:*?\"<>|");
}
static bool file_signal(const char *file, size_t index, ir_signal_t *out)
{
    if (!safe_file(file)) {
        return false;
    }
    char path[224];
    if (snprintf(path, sizeof(path), IR_DIR "/%s", file) >= (int)sizeof(path)) {
        return false;
    }
    ir_reader_t *reader = ir_reader_open(path);
    if (!reader) {
        return false;
    }
    bool ok = false;
    for (size_t i = 0; i <= index; i++) {
        if (ir_reader_next(reader, out) != 1) {
            break;
        }
        if (i == index) {
            ok = true;
        }
    }
    ir_reader_close(reader);
    return ok;
}
static void scan_files(void)
{
    work->file_count = 0;
    DIR *directory = opendir(IR_DIR);
    if (!directory) {
        return;
    }
    struct dirent *entry;
    while ((entry = readdir(directory)) && work->file_count < IR_FILES_MAX) {
        size_t n = strlen(entry->d_name);
        if (n < 4 || strcmp(entry->d_name + n - 3, ".ir") != 0 || n >= 128 || !safe_file(entry->d_name)) {
            continue;
        }
        ir_file_info_t *f = &work->files[work->file_count];
        memset(f, 0, sizeof(*f));
        memcpy(f->name, entry->d_name, n + 1); /* n < sizeof f->name, checked above */
        char path[sizeof IR_DIR + sizeof f->name];
        snprintf(path, sizeof(path), IR_DIR "/%s", f->name);
        ir_reader_t *reader = ir_reader_open(path);
        if (!reader) {
            continue;
        }
        ir_signal_t s = {0};
        int result;
        while ((result = ir_reader_next(reader, &s)) == 1) {
            f->buttons++;
        }
        ir_reader_close(reader);
        ir_signal_clear(&s);
        if (result == 0 && f->buttons) {
            work->file_count++;
        }
    }
    closedir(directory);
}
static bool open_file(size_t index)
{
    if (index >= work->file_count) {
        return false;
    }
    work->file_selected = index;
    work->file_button_count = 0;
    char path[224];
    snprintf(path, sizeof(path), IR_DIR "/%s", work->files[index].name);
    ir_reader_t *reader = ir_reader_open(path);
    if (!reader) {
        return false;
    }
    ir_signal_t signal = {0};
    int result;
    while ((result = ir_reader_next(reader, &signal)) == 1) {
        if (work->file_button_count == IR_FILE_BUTTONS_MAX) {
            result = -1;
            break;
        }
        ir_button_info_t *b = &work->file_buttons[work->file_button_count++];
        snprintf(b->name, sizeof(b->name), "%s", signal.name);
        snprintf(b->protocol, sizeof(b->protocol), "%s", ir_signal_protocol(&signal));
        b->raw = signal.raw;
    }
    ir_signal_clear(&signal);
    ir_reader_close(reader);
    return result == 0 && work->file_button_count && file_signal(work->files[index].name, 0, &pending);
}
static bool transmit(void)
{
    if (cancelled(NULL)) {
        return false;
    }
    bool ok = board_ir_transmit(&pending, cancelled, NULL);
    if (ok) {
        work->sent++;
        ir_signal_copy(&last_sent, &pending);
    }
    return ok;
}
static bool save_button(const ir_request_t *r)
{
    uint32_t remote = r->id;
    if (!remote) {
        remote = sg_library_add_remote(&work->library, r->name);
    }
    char file[SG_FILE_NAME];
    char path[224];
    unsigned sequence = 0;
    do {
        snprintf(file, sizeof(file), "%08lx%04x.ir", (unsigned long)(uint32_t)(esp_timer_get_time() / 1000),
            sequence++);
        snprintf(path, sizeof(path), IR_DIR "/%s", file);
        struct stat st;
        if (stat(path, &st) && errno == ENOENT) {
            break;
        }
    } while (sequence < 65536);
    if (!remote || !sg_library_add_button(&work->library, remote, r->button, file)) {
        work->name_error = true;
        work->ready = sg_library_load(&work->library, IR_INDEX);
        return false;
    }
    if (!ir_file_save(path, &pending, r->button)) {
        work->ready = sg_library_load(&work->library, IR_INDEX);
        return false;
    }
    if (!persist()) {
        remove(path);
        return false;
    }
    work->selected_remote = remote;
    scan_files();
    return true;
}
static bool universal_open(const ir_request_t *r)
{
    if (r->device < 0 || r->device >= IR_UNIVERSAL_COUNT || !*r->key) {
        return false;
    }
    stop();
    work->universal_device = r->device;
    snprintf(work->universal_key, sizeof(work->universal_key), "%s", r->key);
    work->state = IR_LOADING;
    publish();
    char path[224];
    snprintf(path, sizeof(path), IR_UNIVERSAL_DIR "/%s.ir", ir_universal_assets[r->device].name);
    ir_reader_t *reader = ir_reader_open(path);
    if (!reader) {
        return false;
    }
    ir_signal_t s = {0};
    int result;
    size_t total = 0;
    while ((result = ir_reader_next(reader, &s)) == 1) {
        if (!strcmp(s.name, r->key)) {
            total++;
        }
    }
    ir_signal_clear(&s);
    ir_reader_close(reader);
    if (result < 0 || !total) {
        return false;
    }
    universal = ir_reader_open(path);
    if (!universal) {
        return false;
    }
    work->universal_total = total;
    work->universal_progress = 0;
    work->universal_current = 0;
    work->paused = false;
    work->state = IR_UNIVERSAL;
    universal_retry = false;
    atomic_store(&cancel_tx, false);
    ir_signal_clear(&last_sent);
    next_send = esp_timer_get_time();
    return true;
}
/* A received frame becomes a protocol message when a decoder knows it. */
static bool decode_pending(void)
{
    if (!ir_decode_timings(pending.timings, pending.count, &pending.message)) {
        return false;
    }
    pending.raw = false;
    pending.frequency = infrared_get_protocol_frequency(pending.message.protocol);
    pending.duty_cycle = infrared_get_protocol_duty_cycle(pending.message.protocol);
    return true;
}
static bool handle_open(void)
{
    active = true;
    stop();
    work->state = IR_LOADING;
    publish();
    if (mkdir(IR_DIR, 0777) && errno != EEXIST) {
        return false;
    }
    /* The universal libraries are optional: the app offers to download them. */
    ir_universals_scan();
    if (!sg_library_load(&work->library, IR_INDEX)) {
        return false;
    }
    work->ready = true;
    work->state = IR_IDLE;
    scan_files();
    return board_ir_init(); /* Files remain usable if the hardware allocation fails. */
}
static bool handle_close(void)
{
    stop();
    board_ir_deinit();
    ir_signal_clear(&pending);
    ir_signal_clear(&last_sent);
    ir_signal_clear(&frame);
    active = false;
    work->state = IR_IDLE;
    return true;
}
static bool handle_send_pending(void)
{
    ir_state_t previous = work->state;
    work->state = IR_SENDING;
    publish();
    bool ok = transmit();
    work->state = previous;
    return ok;
}
static bool handle_send_button(const ir_request_t *r)
{
    if (r->index >= work->library.button_count) {
        return false;
    }
    stop();
    return file_signal(work->library.buttons[r->index].file, 0, &pending) && transmit();
}
static bool handle_file_signal(const ir_request_t *r)
{
    return r->index < work->file_button_count &&
           file_signal(work->files[work->file_selected].name, r->index, &pending);
}
static bool handle_edit_remote(const ir_request_t *r)
{
    if (!sg_library_rename(&work->library, r->id, r->name)) {
        work->name_error = true;
        return false;
    }
    for (size_t i = 0; i < work->library.remote_count; i++) {
        if (work->library.remotes[i].id == r->id) {
            work->library.remotes[i].favorite = r->favorite;
        }
    }
    return persist();
}
static bool handle_edit_button(const ir_request_t *r)
{
    if (!sg_library_rename_button(&work->library, r->index, r->button)) {
        work->name_error = true;
        return false;
    }
    return persist();
}
static bool handle_pause(void)
{
    work->paused = !work->paused;
    if (!work->paused) {
        atomic_store(&cancel_tx, false);
    }
    return true;
}
/* A long RAW order can make the appliance respond before TX finishes. Keep
 * the currently attempted record when the user confirms it. If cancellation
 * happened before the attempt, retain the previous code. */
static bool handle_found(void)
{
    if (!universal_attempt && (!work->universal_progress || !ir_signal_copy(&pending, &last_sent))) {
        return false;
    }
    if (!ir_signal_valid(&pending)) {
        return false;
    }
    work->paused = true;
    work->state = IR_MATCH;
    universal_retry = false;
    return true;
}
static bool handle_continue(void)
{
    if (!universal) {
        return false;
    }
    atomic_store(&cancel_tx, false);
    work->paused = false;
    work->state = IR_UNIVERSAL;
    next_send = esp_timer_get_time() + 180000;
    return true;
}
static bool handle_idle(void)
{
    stop();
    work->state = IR_IDLE;
    return true;
}
static bool handle(const ir_request_t *r)
{
    work->name_error = false;
    if (r->command == IR_SEND_PENDING || r->command == IR_SEND_BUTTON || r->command == IR_FILE_SEND) {
        atomic_store(&cancel_tx, false);
    }
    switch (r->command) {
    case IR_OPEN:
        return handle_open();
    case IR_CLOSE:
        return handle_close();
    case IR_CANCEL:
    case IR_UNIVERSAL_STOP:
        return handle_idle();
    case IR_RECEIVE:
        stop();
        ir_signal_clear(&pending);
        work->state = r->raw ? IR_RECORDING : IR_LISTENING;
        return board_ir_receive_start();
    case IR_STOP_RECEIVE:
        board_ir_receive_stop();
        work->state = pending.count ? IR_CAPTURED : IR_IDLE;
        return true;
    case IR_SEND_PENDING:
        return handle_send_pending();
    case IR_SEND_BUTTON:
        return handle_send_button(r);
    case IR_FILE_OPEN:
        stop();
        work->state = IR_IDLE;
        return open_file(r->index);
    case IR_FILE_SELECT:
        return handle_file_signal(r);
    case IR_FILE_SEND:
        return handle_file_signal(r) && transmit();
    case IR_SAVE:
        return save_button(r);
    case IR_EDIT_REMOTE:
        return handle_edit_remote(r);
    case IR_REMOVE_REMOTE:
        sg_library_remove_remote(&work->library, r->id);
        return persist();
    case IR_EDIT_BUTTON:
        return handle_edit_button(r);
    case IR_REMOVE_BUTTON:
        sg_library_remove_button(&work->library, r->index);
        return persist();
    case IR_UNIVERSAL_START:
        return universal_open(r);
    case IR_UNIVERSAL_PAUSE:
        return handle_pause();
    case IR_UNIVERSAL_FOUND:
        return handle_found();
    case IR_UNIVERSAL_CONTINUE:
        return handle_continue();
    case IR_DECODE:
        return decode_pending();
    }
    return false;
}
static void run_request(const ir_request_t *r, uint32_t id, unsigned epoch)
{
    operation_epoch = epoch;
    bool stale = radio_command(r->command) && epoch != atomic_load(&cancel_epoch);
    bool ok = stale || handle(r);
    work->completed = id;
    work->last_command = r->command;
    work->ok = ok;
    if (!ok && r->command != IR_DECODE) {
        stop();
        work->state = IR_FAILED;
    }
    publish();
}
static void receive_poll(void)
{
    int result = board_ir_receive_poll(&frame);
    if (result > 0) {
        ir_signal_clear(&pending);
        pending = frame;
        frame = (ir_signal_t){0};
        if (work->state == IR_LISTENING) {
            decode_pending();
            board_ir_receive_stop();
            work->state = IR_CAPTURED;
        }
        publish();
    } else if (result < 0) {
        stop();
        work->state = IR_FAILED;
        work->ok = false;
        publish();
    }
}
/* Send the candidate now in `pending`; a cancelled send is retried. */
static void universal_send(void)
{
    /* A candidate is counted only after successful hardware TX. */
    if (!cancelled(NULL)) {
        work->universal_current = work->universal_progress + 1;
        universal_attempt = true;
        publish();
    }
    if (transmit()) {
        work->universal_progress++;
        universal_retry = false;
    } else if (cancelled(NULL)) {
        universal_retry = true;
    } else {
        work->state = IR_FAILED;
        work->ok = false;
        stop();
    }
    next_send = esp_timer_get_time() + 180000;
}
static void universal_step(void)
{
    ir_signal_t candidate = {0};
    int result = 1;
    universal_attempt = false;
    if (!universal_retry) {
        while ((result = ir_reader_next(universal, &candidate)) == 1 &&
               strcmp(candidate.name, work->universal_key) != 0) {
        }
    }
    if (result == 1) {
        if (!universal_retry) {
            ir_signal_clear(&pending);
            pending = candidate;
            candidate = (ir_signal_t){0};
        }
        universal_send();
    } else {
        work->paused = true;
        if (result < 0) {
            work->state = IR_FAILED;
            work->ok = false;
        }
    }
    ir_signal_clear(&candidate);
    publish();
}
static bool receiving(void)
{
    return active && (work->state == IR_LISTENING || work->state == IR_RECORDING);
}
static bool trying_codes(void)
{
    return active && work->state == IR_UNIVERSAL && !work->paused;
}
static void worker(void *unused)
{
    (void)unused;
    while (true) {
        ir_request_t r;
        uint32_t id;
        unsigned epoch;
        if (dequeue(&r, &id, &epoch)) {
            run_request(&r, id, epoch);
        } else if (receiving()) {
            receive_poll();
        } else if (trying_codes() && esp_timer_get_time() >= next_send) {
            universal_step();
        }
        /* Sleep without periodic wakes when neither receiving nor trying codes.
         * Queue coalescing must not strand a second already-pending request. */
        xSemaphoreTake(mutex, portMAX_DELAY);
        bool queued = head != tail;
        xSemaphoreGive(mutex);
        bool polling = receiving() || trying_codes();
        if (!queued) {
            xSemaphoreTake(wake, polling ? pdMS_TO_TICKS(10) : portMAX_DELAY);
        }
    }
}
bool svc_ir_start(void)
{
    if (mutex) {
        return true;
    }
    work = heap_caps_calloc(1, sizeof(*work), MALLOC_CAP_SPIRAM);
    published = heap_caps_calloc(1, sizeof(*published), MALLOC_CAP_SPIRAM);
    published_trace = heap_caps_calloc(IR_TIMINGS_MAX, sizeof(*published_trace), MALLOC_CAP_SPIRAM);
    if (!work || !published || !published_trace) {
        free(work);
        free(published);
        free(published_trace);
        return false;
    }
    mutex = xSemaphoreCreateMutex();
    wake = xSemaphoreCreateBinary();
    if (!mutex || !wake || !ir_universals_init()) {
#ifndef AETHER_SIM
        if (mutex) {
            vSemaphoreDelete(mutex);
        }
        if (wake) {
            vSemaphoreDelete(wake);
        }
#endif
        mutex = wake = NULL;
        free(work);
        free(published);
        free(published_trace);
        return false;
    }
    if (xTaskCreate(worker, "infrared", 12288, NULL, 4, NULL) != pdPASS) {
#ifndef AETHER_SIM
        vSemaphoreDelete(mutex);
        vSemaphoreDelete(wake);
#endif
        mutex = wake = NULL;
        free(work);
        free(published);
        free(published_trace);
        return false;
    }
    return true;
}
