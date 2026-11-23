#include <furi.h>
#include "flipper_mfc_recovery.h"
#include <nfc/protocols/mf_classic/mf_classic_poller_i.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

/* The firmware linker embeds these; this test uses file-backed dictionaries. */
const uint8_t test_dict_start[] asm("_binary_mf_classic_dict_nfc_start") = {0};
const uint8_t test_dict_end[] asm("_binary_mf_classic_dict_nfc_end") = {0};
const uint8_t test_ulc_start[] asm("_binary_mf_ultralight_c_dict_nfc_start") = {0};
const uint8_t test_ulc_end[] asm("_binary_mf_ultralight_c_dict_nfc_end") = {0};

void vTaskDelay(unsigned ticks)
{
    (void)ticks;
}
unsigned uxTaskPriorityGet(void *task)
{
    (void)task;
    return 5;
}
void vTaskPrioritySet(void *task, unsigned priority)
{
    (void)task;
    (void)priority;
}
/* RF and nonce decryption are mocked here; PRNG distances are mfoc known answers. */
static unsigned sample_mode, sample_index;
MfClassicError mf_classic_poller_auth(MfClassicPoller *p, uint8_t b, MfClassicKey *k, MfClassicKeyType t,
    MfClassicAuthContext *a, bool backdoor)
{
    (void)p;
    (void)b;
    (void)k;
    (void)t;
    (void)a;
    assert(!backdoor);
    sample_index = 0;
    return MfClassicErrorNone;
}
MfClassicError mf_classic_poller_auth_nested(MfClassicPoller *p, uint8_t b, MfClassicKey *k,
    MfClassicKeyType t, MfClassicAuthContext *a, bool backdoor, bool early)
{
    (void)p;
    (void)b;
    (void)k;
    (void)t;
    assert(!backdoor && !early);
    const uint32_t samples[] = {0x01020304, 0x20f8ed56, 0x69becd0b};
    if (!sample_mode || (sample_mode == 1 && sample_index >= 3)) {
        return MfClassicErrorTimeout;
    }
    uint32_t value = sample_mode == 2 ? 0x01020304 : samples[sample_index++];
    for (unsigned i = 0; i < 4; i++) {
        a->nt.data[i] = value >> (24 - 8 * i);
    }
    return MfClassicErrorNone;
}
MfClassicError mf_classic_poller_halt(MfClassicPoller *p)
{
    (void)p;
    return MfClassicErrorNone;
}
uint32_t crypto1_decrypt_nt_enc(uint32_t uid, uint32_t encrypted, MfClassicKey key)
{
    (void)uid;
    (void)key;
    return encrypted;
}
static NfcCommand run(NfcGenericEvent event, void *context)
{
    (void)event;
    (void)context;
    return NfcCommandContinue;
}
const NfcPollerBase mf_classic_poller = {.run = run};
static void nonces(MfClassicPoller *p, bool hard)
{
    MfClassicPollerDictAttackContext *d = &p->mode_ctx.dict_attack_ctx;
    d->prng_type = hard ? MfClassicPrngTypeHard : MfClassicPrngTypeWeak;
    d->nested_nonce.count = hard ? 1 : 2;
    d->nested_nonce.nonces = calloc(2, sizeof *d->nested_nonce.nonces);
    assert(d->nested_nonce.nonces);
    d->nested_nonce.nonces[0] = (MfClassicNestedNonce){.cuid = 0x11223344,
        .key_idx = hard ? 79 : 12,
        .nt = hard ? 0 : 0x01020304,
        .nt_enc = hard ? 0xaabbccdd : 0x01020304 ^ 0x7075d0d0,
        .par = hard ? 11 : 10};
    d->nested_nonce.nonces[1] = (MfClassicNestedNonce){
        .cuid = 0x11223344, .key_idx = 12, .nt = 0x05060708, .nt_enc = 0x05060708 ^ 0x5059b189, .par = 3};
    p->mode = MfClassicPollerModeDictAttackEnhanced;
    p->state = MfClassicPollerStateNestedLog;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    char path[160], first[160], line[256];
    volatile bool stop = false;
    snprintf(path, sizeof path, "%s/11223344.nested.log", argv[1]);
    assert(flipper_mfc_recovery_begin(path, sizeof path, &stop));
    strcpy(first, path);
    MfClassicPoller poller = {0};
    nonces(&poller, false);
    Iso14443_3aPollerEvent iso = {.type = Iso14443_3aPollerEventTypeReady};
    NfcGenericEvent event = {.event_data = &iso};
    assert(flipper_mfc_recovery_poller.run(event, &poller) == NfcCommandContinue &&
           poller.state == MfClassicPollerStateNestedController);
    assert(flipper_mfc_recovery_nonces() == 2 && flipper_mfc_recovery_end());
    FILE *f = fopen(path, "r");
    assert(f && fgets(line, sizeof line, f));
    fclose(f);
    assert(!strcmp(line,
        "Sec 3 key A cuid 11223344 nt0 01020304 ks0 7075d0d0 par0 1010 nt1 05060708 ks1 5059b189 par1 0011 "
        "dist 0\n"));
    snprintf(path, sizeof path, "%s/11223344.nested.log", argv[1]);
    assert(flipper_mfc_recovery_begin(path, sizeof path, &stop));
    assert(strcmp(path, first));
    nonces(&poller, true);
    assert(flipper_mfc_recovery_poller.run(event, &poller) == NfcCommandContinue);
    assert(flipper_mfc_recovery_nonces() == 1 && flipper_mfc_recovery_end());
    f = fopen(path, "r");
    assert(f && fgets(line, sizeof line, f));
    fclose(f);
    assert(!strcmp(line, "Sec 39 key B cuid 11223344 nt0 00000000 ks0 aabbccdd par0 1011\n"));
    snprintf(path, sizeof path, "%s/failure.nested.log", argv[1]);
    assert(flipper_mfc_recovery_begin(path, sizeof path, &stop));
    assert(!unlink(path) && !mkdir(path, 0700));
    nonces(&poller, false);
    assert(flipper_mfc_recovery_poller.run(event, &poller) == NfcCommandContinue &&
           poller.state == MfClassicPollerStateFail);
    assert(!flipper_mfc_recovery_end());
    free(poller.mode_ctx.dict_attack_ctx.nested_nonce.nonces);
    rmdir(path);
    char dict_path[160];
    snprintf(dict_path, sizeof dict_path, "%s/keys.txt", argv[1]);
    f = fopen(dict_path, "w");
    assert(f);
    fputs("# keys\nFFFFFFFFFFFF\nA0 A1 A2 A3 A4 A5\ninvalid\n123456789ABC # test\n123456789ABCjunk\n", f);
    fclose(f);
    KeysDict *dict = keys_dict_alloc(dict_path, KeysDictModeOpenExisting, 6);
    assert(dict && keys_dict_get_total_keys(dict) == 3);
    uint8_t key[6];
    assert(keys_dict_get_next_key(dict, key, 6) && key[0] == 255);
    assert(keys_dict_get_next_key(dict, key, 6) && key[0] == 0xa0 && key[5] == 0xa5);
    assert(keys_dict_get_next_key(dict, key, 6) && key[0] == 0x12 && key[5] == 0xbc);
    assert(!keys_dict_get_next_key(dict, key, 6));
    keys_dict_rewind(dict);
    assert(keys_dict_get_next_key(dict, key, 6) && key[0] == 255);
    keys_dict_free(dict);
    const unsigned steps[] = {0, 1, 16, 64, 65535};
    const uint32_t expected[] = {0x01020304, 0x00810182, 0x0304a3bd, 0x20f8ed56, 0xd38b0304};
    for (unsigned i = 0; i < 5; i++) {
        assert(flipper_mfc_prng_successor(0x01020304, steps[i]) == expected[i]);
    }
    uint32_t last = 0;
    for (unsigned i = 0; i <= 65535; i++) {
        last = flipper_mfc_prng_successor(0x01020304, i);
    }
    assert(last == 0xd38b0304);
    poller.data = mf_classic_alloc();
    poller.mode = MfClassicPollerModeDictAttackEnhanced;
    sample_mode = 1;
    poller.state = MfClassicPollerStateNestedCalibrate;
    assert(flipper_mfc_recovery_poller.run(event, &poller) == NfcCommandContinue);
    assert(
        poller.state == MfClassicPollerStateNestedController && poller.mode_ctx.dict_attack_ctx.calibrated);
    assert(poller.mode_ctx.dict_attack_ctx.d_min == 61 && poller.mode_ctx.dict_attack_ctx.d_max == 67);
    sample_mode = 0;
    poller.state = MfClassicPollerStateNestedCalibrate;
    for (unsigned i = 0; i < 3; i++) {
        assert(flipper_mfc_recovery_poller.run(event, &poller) == NfcCommandReset);
    }
    assert(poller.state == MfClassicPollerStateFail && poller.mfc_event_data.error == MfClassicErrorProtocol);
    sample_mode = 2;
    poller.state = MfClassicPollerStateNestedCalibrate;
    assert(flipper_mfc_recovery_poller.run(event, &poller) == NfcCommandContinue &&
           poller.mode_ctx.dict_attack_ctx.static_encrypted);
    mf_classic_free(poller.data);
    puts(
        "Classic recovery port: native weak/hard nonce logs, separate sessions, storage failure, "
        "dictionaries, safe calibration and PRNG vectors passed");
}
