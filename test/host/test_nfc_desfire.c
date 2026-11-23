/* Independent OpenSSL authentication/CBC transcripts and NIST SP 800-38B. */
#include "flipper_desfire.h"
#include "../../components/flipper_nfc/flipper_desfire_target.h"
#include "fixtures/nfc-desfire-auth.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static size_t hex(const char *s, uint8_t *out)
{
    size_t n = 0;
    for (; *s; s += 2) {
        unsigned v;
        assert(sscanf(s, "%2x", &v) == 1);
        out[n++] = v;
    }
    return n;
}
typedef struct {
    const DfVector *v;
    unsigned step;
    bool damage_auth, damage_read;
    volatile bool stop;
} Script;
static void random_bytes(void *context, uint8_t *out, size_t n)
{
    (void)context;
    for (size_t i = 0; i < n; i++) {
        out[i] = i;
    }
}
static bool exchange(void *context, const uint8_t *tx, size_t size, uint8_t *rx, size_t cap, size_t *got)
{
    Script *s = context;
    uint8_t expected[64];
    const char *sent, *received;
    if (!s->step) {
        sent = s->v->start;
        received = s->v->b;
    } else if (s->step == 1) {
        sent = s->v->token;
        received = s->v->a;
    } else {
        assert(s->step == 2);
        sent = "bd01000000040000";
        received = s->v->reply;
    }
    size_t n = hex(sent, expected);
    assert(n == size && !memcmp(expected, tx, n));
    *got = hex(received, rx);
    assert(*got <= cap);
    if ((s->step == 1 && s->damage_auth) || (s->step == 2 && s->damage_read)) {
        rx[*got - 1] ^= 1;
    }
    s->step++;
    return true;
}
static void vectors(void)
{
    for (unsigned i = 0; i < sizeof df_vectors / sizeof df_vectors[0]; i++) {
        const DfVector *v = &df_vectors[i];
        nfc_desfire_key_t key = {.cipher = v->cipher};
        hex(v->key, key.bytes);
        Script script = {.v = v};
        flipper_desfire_t s = {
            .exchange = exchange, .context = &script, .random = random_bytes, .stop = &script.stop};
        assert(flipper_desfire_authenticate(&s, &key) && s.authenticated);
        uint8_t expected[24];
        size_t n = hex(v->session, expected);
        assert(!memcmp(s.key, expected, n));
        const uint8_t command[] = {0xbd, 1, 0, 0, 0, 4, 0, 0};
        uint8_t out[16];
        size_t got = 0;
        assert(!flipper_desfire_read_command(&s, command, sizeof command, v->mode, out, sizeof out, &got));
        const uint8_t data[] = {0xde, 0xad, 0xbe, 0xef};
        assert(got == 4 && !memcmp(out, data, 4) && script.step == 3);
        flipper_desfire_clear(&s);
        for (unsigned b = 0; b < sizeof s.key; b++) {
            assert(!s.key[b]);
        }
        script = (Script){.v = v, .damage_auth = true};
        assert(!flipper_desfire_authenticate(&s, &key) && !s.authenticated);
        if (v->mode || v->cipher >= 2) {
            script = (Script){.v = v, .damage_read = true};
            assert(flipper_desfire_authenticate(&s, &key));
            memset(out, 0x55, sizeof out);
            got = 123;
            assert(flipper_desfire_read_command(
                       &s, command, sizeof command, v->mode, out, sizeof out, &got) == -2);
            assert(!got && !s.authenticated);
            for (unsigned b = 0; b < sizeof out; b++) {
                assert(out[b] == 0x55);
            }
        }
        script = (Script){.v = v, .stop = true};
        assert(!flipper_desfire_authenticate(&s, &key) && !script.step);
    }
}
static void nist(void)
{
    flipper_desfire_t s = {.cipher = NFC_DESFIRE_AES};
    hex("2b7e151628aed2a6abf7158809cf4f3c", s.key);
    const char *messages[] = {"", "6bc1bee22e409f96e93d7e117393172a",
        "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411"};
    const char *answers[] = {"bb1d6929e95937287fa37d129b756746", "070a16b46b4d4144f79bdd9dd04a287c",
        "dfa66747de9ae63030ca32611497c827"};
    for (unsigned i = 0; i < 3; i++) {
        uint8_t data[64], expected[16], mac[16];
        size_t n = hex(messages[i], data);
        hex(answers[i], expected);
        memset(s.iv, 0, sizeof s.iv);
        assert(flipper_desfire_cmac(&s, data, n, mac) && !memcmp(mac, expected, 16));
    }
    flipper_desfire_clear(&s);
}
static void target_frame(FlipperDesfireTarget *target, const char *request, const char *response)
{
    uint8_t input[64], expected[64], actual[64];
    size_t n = hex(request, input), want = hex(response, expected);
    size_t got = flipper_desfire_target_frame(target, input, n, actual);
    if (got != want || memcmp(actual, expected, want)) {
        fprintf(stderr, "Target response to %s was ", request);
        for (size_t i = 0; i < got; i++) {
            fprintf(stderr, "%02x", actual[i]);
        }
        fprintf(stderr, ", expected %s\n", response);
    }
    assert(got == want && !memcmp(actual, expected, want));
}
static void public_target(const char *path)
{
    uint8_t document[4096], uid[] = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    FILE *file = fopen(path, "rb");
    assert(file);
    size_t length = fread(document, 1, sizeof document, file);
    assert(length && feof(file));
    fclose(file);
    const char secret[] = "Application 010203 File 2: CA FE BA BE\n";
    memcpy(document + length, secret, sizeof secret - 1);
    length += sizeof secret - 1;
    FlipperDesfireTarget *target = flipper_desfire_target_alloc(document, length, uid, sizeof uid);
    assert(target);
    target_frame(target, "0260", "");
    target_frame(target, "e000", "0205");
    target_frame(target, "0260", "02af04010101001805");
    target_frame(target, "03af", "03af04010101001805");
    target_frame(target, "02af", "1200041122334455660102030405");
    target_frame(target, "a3", "030124");
    target_frame(target, "026a", "0200010203");
    target_frame(target, "c2", "c2");
    target_frame(target, "e050", "0205");
    target_frame(target, "02906a000000", "020102039100");
    target_frame(target, "03905a00000301020300", "039100");
    target_frame(target, "02bd01000000040000", "0200deadbeef");
    target_frame(target, "02bd01000000040000", "0200deadbeef");
    target_frame(target, "03bd02000000040000", "039d");
    target_frame(target, "028d0100000001000000", "029d");
    target_frame(target, "03bd01030000040000", "03be");
    target_frame(target, "127100", "a2");
    target_frame(target, "0300", "039d");
    flipper_desfire_target_free(target);
}

static void card_random(void *context, uint8_t *out, size_t size)
{
    (void)context;
    for (size_t i = 0; i < size; i++) {
        out[i] = 16 + i;
    }
}

static void legacy_targets(const char *path, const DfVector *vectors, size_t count)
{
    char source[4096] = {0};
    FILE *file = fopen(path, "rb");
    assert(file);
    size_t length = fread(source, 1, sizeof source - 1, file);
    assert(length && feof(file));
    fclose(file);
    const uint8_t uid[] = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    for (size_t i = 0; i < count; i++) {
        const DfVector *v = &vectors[i];
        char document[4096], request[80], reply[80];
        const char *rest = strstr(source, "Application 010203 File IDs:");
        assert(rest);
        int n = snprintf(document, sizeof document, "%.*sApplication 010203 Key 0 Version: 00\n%s",
            (int)(rest - source), source, rest);
        assert(n > 0 && (size_t)n < sizeof document);
        char *keys = strstr(document, "Application 010203 Max Keys: 00");
        char *flags = strstr(document, "Application 010203 Flags: 00");
        char *mode = strstr(document, "File 1 Communication Settings: 00");
        char *rights = strstr(document, "File 1 Access Rights: EE EE");
        assert(keys && flags && mode && rights);
        keys[strlen("Application 010203 Max Keys: 0")] = '1';
        flags[strlen("Application 010203 Flags: 0")] = v->cipher < 2 ? '0' : v->cipher == 2 ? '4' : '8';
        mode[strlen("File 1 Communication Settings: 0")] = '0' + v->mode;
        memcpy(rights + strlen("File 1 Access Rights: "), "00 00", 5);
        FlipperDesfireTarget *target =
            flipper_desfire_target_alloc((const uint8_t *)document, n, uid, sizeof uid);
        nfc_desfire_key_t key = {.cipher = v->cipher, .application = {1, 2, 3}};
        hex(v->key, key.bytes);
        assert(target && flipper_desfire_target_set_keys(target, &key, 1, card_random, NULL));
        target_frame(target, "e080", "032590");
        target_frame(target, "025a010203", "0200");
        target_frame(target, "03bd01000000040000", "039d");
        snprintf(request, sizeof request, "02%s", v->start);
        snprintf(reply, sizeof reply, "02%s", v->b);
        target_frame(target, request, reply);
        snprintf(request, sizeof request, "03%s", v->token);
        snprintf(reply, sizeof reply, "03%s", v->a);
        target_frame(target, request, reply);
        snprintf(reply, sizeof reply, "02%s", v->reply);
        target_frame(target, "02bd01000000040000", reply);
        target_frame(target, "038d0100000001000000", "039d");
        target_frame(target, "025a010203", "0200");
        target_frame(target, "03bd01000000040000", "039d");
        flipper_desfire_target_free(target);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    nist();
    vectors();
    public_target(argv[1]);
    legacy_targets(argv[1], df_vectors, sizeof df_vectors / sizeof df_vectors[0]);
    legacy_targets(
        argv[1], df_iso_short_vectors, sizeof df_iso_short_vectors / sizeof df_iso_short_vectors[0]);
    puts("DESFire: independent authentication, cryptography and read-only target vectors passed");
}
