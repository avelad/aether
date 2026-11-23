/* Bounds storage failures at the seam around Flipper's enhanced poller.
 * Native backdoor analysis is excluded; this path uses authenticated nested
 * collection and never reaches upstream's assert-on-log-failure handler. */
#include "flipper_mfc_recovery.h"
#include <nfc/protocols/mf_classic/mf_classic_poller_i.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <math.h>
static char s_path[160];
static const volatile bool *s_stop;
static bool s_error;
static unsigned s_nonces;
static unsigned s_calibration_tries;
void flipper_mfc_prng_checkpoint(void)
{
    vTaskDelay(1);
}
bool flipper_mfc_recovery_begin(char *path, size_t capacity, const volatile bool *stop)
{
    s_stop = stop;
    s_error = false;
    s_nonces = 0;
    s_path[0] = 0;
    s_calibration_tries = 0;
    if (!path || capacity < 2) {
        return false;
    }
    const char *slash = strrchr(path, '/');
    if (slash && slash != path) {
        size_t n = (size_t)(slash - path);
        char parent[160];
        if (n >= sizeof parent) {
            return false;
        }
        memcpy(parent, path, n);
        parent[n] = 0;
        if (mkdir(parent, 0777) && errno != EEXIST) {
            return false;
        }
    }
    size_t prefix = strlen(path);
    const char suffix[] = ".nested.log";
    if (prefix < sizeof suffix - 1 || strcmp(path + prefix - (sizeof suffix - 1), suffix) != 0) {
        return false;
    }
    prefix -= sizeof suffix - 1;
    for (unsigned index = 0; index < 10000; index++) {
        int n = snprintf(s_path, sizeof s_path, "%.*s-%04u.nested.log", (int)prefix, path, index);
        if (n < 0 || (size_t)n >= sizeof s_path || (size_t)n >= capacity) {
            return false;
        }
        int fd = open(s_path, O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (fd < 0) {
            if (errno == EEXIST) {
                continue;
            }
            return false;
        }
        if (close(fd)) {
            return false;
        }
        memcpy(path, s_path, (size_t)n + 1);
        return true;
    }
    return false;
}
bool flipper_mfc_recovery_end(void)
{
    s_stop = NULL;
    s_path[0] = 0;
    return !s_error;
}
unsigned flipper_mfc_recovery_nonces(void)
{
    return s_nonces;
}
static bool log_nonces(MfClassicPollerDictAttackContext *d)
{
    if (!d->nested_nonce.count || !d->nested_nonce.nonces || !s_path[0]) {
        return false;
    }
    bool weak = d->prng_type == MfClassicPrngTypeWeak;
    unsigned pair = weak && !d->static_encrypted ? 2 : 1;
    if (d->nested_nonce.count % pair) {
        return false;
    }
    struct stat st;
    if (!stat(s_path, &st) && st.st_size > 32 * 1024 * 1024) {
        return false;
    }
    FILE *f = fopen(s_path, "a");
    if (!f) {
        return false;
    }
    bool ok = true;
    for (unsigned i = 0; ok && i < d->nested_nonce.count; i += pair) {
        const MfClassicNestedNonce *n = &d->nested_nonce.nonces[i];
        unsigned sector = n->key_idx / (weak ? 4 : 2);
        char key = (n->key_idx % (weak ? 4 : 2) < (weak ? 2 : 1)) ? 'A' : 'B';
        ok = fprintf(f, "Sec %u key %c cuid %08" PRIx32, sector, key, n->cuid) > 0;
        for (unsigned p = 0; ok && p < pair; p++) {
            n = &d->nested_nonce.nonces[i + p];
            ok = fprintf(f, " nt%u %08" PRIx32 " ks%u %08" PRIx32 " par%u %u%u%u%u", p, n->nt, p,
                     n->nt_enc ^ n->nt, p, (n->par >> 3) & 1, (n->par >> 2) & 1, (n->par >> 1) & 1,
                     n->par & 1) > 0;
        }
        if (ok && weak) {
            ok = fprintf(f, " dist %u", n->dist) > 0;
        }
        if (ok) {
            ok = fputc('\n', f) != EOF;
        }
        if (ok) {
            s_nonces += pair;
        }
    }
    if (fflush(f) || fsync(fileno(f))) {
        ok = false;
    }
    if (fclose(f)) {
        ok = false;
    }
    return ok;
}

/* Collects nested nonces from repeated authentications with the known key. */
static NfcCommand nonce_samples(MfClassicPoller *p, uint8_t block, uint32_t *samples, unsigned *count)
{
    MfClassicPollerDictAttackContext *d = &p->mode_ctx.dict_attack_ctx;
    MfClassicAuthContext auth = {0};
    MfClassicError error =
        mf_classic_poller_auth(p, block, &d->nested_known_key, d->nested_known_key_type, &auth, false);
    if (error == MfClassicErrorNone) {
        for (unsigned i = 0; i < MF_CLASSIC_NESTED_CALIBRATION_COUNT; i++) {
            if (s_stop && *s_stop) {
                return NfcCommandStop;
            }
            error = mf_classic_poller_auth_nested(
                p, block, &d->nested_known_key, d->nested_known_key_type, &auth, false, false);
            if (error != MfClassicErrorNone) {
                break;
            }
            samples[(*count)++] = bit_lib_bytes_to_num_be(auth.nt.data, 4);
        }
    }
    return NfcCommandContinue;
}

/* The PRNG distance between each pair of consecutive nonces; false when stopped. */
static bool nonce_distances(
    MfClassicPoller *p, const uint32_t *samples, unsigned count, uint16_t *distances, unsigned *valid)
{
    MfClassicPollerDictAttackContext *d = &p->mode_ctx.dict_attack_ctx;
    uint32_t cuid = iso14443_3a_get_cuid(p->data->iso14443_3a_data);
    uint32_t previous = count ? crypto1_decrypt_nt_enc(cuid, samples[0], d->nested_known_key) : 0;
    for (unsigned i = 1; i < count; i++) {
        uint32_t next = crypto1_decrypt_nt_enc(cuid, samples[i], d->nested_known_key);
        for (unsigned distance = 0; distance < 65535; distance++) {
            if ((distance & 2047) == 0 && s_stop && *s_stop) {
                return false;
            }
            if (flipper_mfc_prng_successor(previous, distance) == next) {
                distances[(*valid)++] = distance;
                break;
            }
        }
        previous = next;
    }
    return true;
}

/* The distances within three deviations of the median bound the window to search. */
static void distance_window(MfClassicPollerDictAttackContext *d, uint16_t *distances, unsigned valid)
{
    if (valid >= 2) {
        float sum = 0;
        float squares = 0;
        for (unsigned i = 0; i < valid; i++) {
            sum += distances[i];
            squares += (float)distances[i] * distances[i];
            for (unsigned j = i; j && distances[j] < distances[j - 1]; j--) {
                uint16_t t = distances[j];
                distances[j] = distances[j - 1];
                distances[j - 1] = t;
            }
        }
        float mean = sum / valid;
        float variance = squares / valid - mean * mean;
        float deviation = sqrtf(variance > 0 ? variance : 0);
        unsigned median =
            valid & 1 ? distances[valid / 2] : (distances[valid / 2 - 1] + distances[valid / 2]) / 2;
        for (unsigned i = 0; i < valid; i++) {
            if (fabsf((float)distances[i] - median) <= 3 * deviation) {
                if (distances[i] < d->d_min) {
                    d->d_min = distances[i];
                }
                if (distances[i] > d->d_max) {
                    d->d_max = distances[i];
                }
            }
        }
    }
}

/* Port-owned calibration keeps failed RF samples out of the distance array.
 * No stable distance is an operation error, never an assertion or uint16 wrap. */
static NfcCommand calibrate(MfClassicPoller *p)
{
    MfClassicPollerDictAttackContext *d = &p->mode_ctx.dict_attack_ctx;
    uint32_t samples[MF_CLASSIC_NESTED_CALIBRATION_COUNT];
    unsigned count = 0;
    uint16_t distances[MF_CLASSIC_NESTED_CALIBRATION_COUNT - 1];
    unsigned valid = 0;
    uint8_t block = mf_classic_get_first_block_num_of_sector(d->nested_known_key_sector);
    if (nonce_samples(p, block, samples, &count) == NfcCommandStop) {
        return NfcCommandStop;
    }
    unsigned repeated = 0;
    for (unsigned i = 1; i < count; i++) {
        repeated = samples[i] == samples[i - 1] ? repeated + 1 : 0;
        if (repeated >= 4) {
            d->static_encrypted = true;
            d->calibrated = true;
            p->state = MfClassicPollerStateNestedController;
            s_calibration_tries = 0;
            return NfcCommandContinue;
        }
    }
    if (!nonce_distances(p, samples, count, distances, &valid)) {
        return NfcCommandStop;
    }
    d->d_min = UINT16_MAX;
    d->d_max = 0;
    distance_window(d, distances, valid);
    mf_classic_poller_halt(p);
    if (d->d_min <= d->d_max && d->d_max < UINT16_MAX - 3) {
        d->d_min = d->d_min > 3 ? d->d_min - 3 : 0;
        d->d_max += 3;
        d->calibrated = true;
        p->state = MfClassicPollerStateNestedController;
        s_calibration_tries = 0;
        return NfcCommandContinue;
    }
    if (++s_calibration_tries >= 3) {
        p->mfc_event_data.error = MfClassicErrorProtocol;
        p->state = MfClassicPollerStateFail;
    }
    return NfcCommandReset;
}
static void *alloc(void *parent)
{
    return mf_classic_poller.alloc(parent);
}
static void destroy(void *p)
{
    mf_classic_poller.free(p);
}
static void callback(void *p, NfcGenericCallback cb, void *ctx)
{
    mf_classic_poller.set_callback(p, cb, ctx);
}
static bool detect(NfcGenericEvent e, void *p)
{
    return mf_classic_poller.detect(e, p);
}
static const void *data(const void *p)
{
    return mf_classic_poller.get_data(p);
}
static NfcCommand run(NfcGenericEvent event, void *context)
{
    MfClassicPoller *p = context;
    const Iso14443_3aPollerEvent *iso = event.event_data;
    if (iso->type == Iso14443_3aPollerEventTypeReady && p->mode == MfClassicPollerModeDictAttackEnhanced) {
        MfClassicPollerDictAttackContext *d = &p->mode_ctx.dict_attack_ctx;
        if (p->state == MfClassicPollerStateAnalyzeBackdoor) {
            d->enhanced_dict = true;
            d->backdoor = MfClassicBackdoorNone;
            bool known = p->data->key_a_mask || p->data->key_b_mask;
            if (mf_classic_is_card_read(p->data)) {
                p->state = MfClassicPollerStateSuccess;
            } else if (known) {
                p->state = MfClassicPollerStateNestedController;
            } else {
                p->state = MfClassicPollerStateRequestKey;
            }
        }
        if (p->state == MfClassicPollerStateNestedLog) {
            if (s_stop && *s_stop) {
                return NfcCommandStop;
            }
            if (!log_nonces(d)) {
                s_error = true;
                p->mfc_event_data.error = MfClassicErrorProtocol;
                p->state = MfClassicPollerStateFail;
            } else {
                free(d->nested_nonce.nonces);
                d->nested_nonce.nonces = NULL;
                d->nested_nonce.count = 0;
                p->state = MfClassicPollerStateNestedController;
            }
        }
        if (p->state == MfClassicPollerStateNestedCalibrate ||
            p->state == MfClassicPollerStateNestedDictAttack) {
            UBaseType_t priority = uxTaskPriorityGet(NULL);
            vTaskPrioritySet(NULL, 1);
            NfcCommand command = p->state == MfClassicPollerStateNestedCalibrate
                                     ? calibrate(p)
                                     : mf_classic_poller.run(event, context);
            vTaskPrioritySet(NULL, priority);
            return command;
        }
    }
    return mf_classic_poller.run(event, context);
}
const NfcPollerBase flipper_mfc_recovery_poller = {.alloc = alloc,
    .free = destroy,
    .set_callback = callback,
    .run = run,
    .detect = detect,
    .get_data = data};
