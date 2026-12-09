/* Wire expectations: NXP AN11004 (NDEF selection/CC/read), DESFire native
 * command layouts and ISO14443-4 I/R/S blocks. No expectations are generated
 * by the implementation under test. */
#include <furi.h>
#include "flipper_nfc_type4.h"
#include "flipper_nfc_isodep.h"
#include "../../components/flipper_nfc/flipper_nfc_bac.h"
#include "../../components/flipper_nfc/flipper_nfc_passport_i.h"
#include "../../components/flipper_nfc/flipper_nfc_chip_auth.h"
#include "../../components/flipper_nfc/flipper_desfire_target.h"
#include "../../components/flipper_nfc/flipper_ndef_target.h"
#include <nfc/protocols/iso14443_4a/iso14443_4a.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    const char *tx, *rx;
} Step;
#include "fixtures/nfc-desfire-protected.h"
#include "fixtures/nfc-desfire-ev2.h"
#include "fixtures/nfc-pace-ecdh.h"
#include "fixtures/nfc-chip-auth.h"
typedef struct {
    const Step *steps;
    unsigned count, index;
    volatile bool stop;
    unsigned cancel_at;
} Script;
static size_t hex(const char *s, uint8_t *out)
{
    size_t n = 0;
    while (*s) {
        unsigned b;
        assert(sscanf(s, "%2x", &b) == 1);
        out[n++] = b;
        s += 2;
        while (*s == ' ') {
            s++;
        }
    }
    return n;
}
static bool exchange(void *ctx, const uint8_t *tx, size_t size, uint8_t *rx, size_t cap, size_t *got)
{
    Script *s = ctx;
    assert(s->index < s->count);
    uint8_t expected[256];
    const Step *p = &s->steps[s->index++];
    size_t n = hex(p->tx, expected);
    if (n != size || memcmp(tx, expected, size)) {
        fprintf(stderr, "Unexpected command at %u: ", s->index);
        for (size_t i = 0; i < size; i++) {
            fprintf(stderr, "%02x", tx[i]);
        }
        abort();
    }
    uint8_t response[1024];
    n = hex(p->rx, response);
    if (n > cap) {
        return false;
    }
    memcpy(rx, response, n);
    *got = n;
    if (s->cancel_at && s->index == s->cancel_at) {
        s->stop = true;
    }
    return true;
}
static bool frame(
    void *ctx, const uint8_t *tx, size_t size, uint8_t *rx, size_t cap, size_t *got, uint32_t wait)
{
    assert(wait > 0 && wait <= 6780000);
    return exchange(ctx, tx, size, rx, cap, got);
}
static void random_bytes(void *context, uint8_t *out, size_t size)
{
    (void)context;
    for (size_t i = 0; i < size; i++) {
        out[i] = i;
    }
}
static const Step ndef[] = {
    {"60", "6d00"},
    {"00a4040007d276000085010100", "6102"},
    {"00c0000002", "aabb9000"},
    {"00a4000c02e103", "9000"},
    {"00b0000007", "000f20003b00349000"},
    {"00b0000708", "6c08"},
    {"00b0000708", "0406e104010000ff9000"},
    {"00a4000c02e104", "9000"},
    {"00b0000002", "00099000"},
    {"00b0000209", "d101055402656e48699000"},
};
static const Step desfire[] = {
    {"60", "af04010101001805"},
    {"af", "af04010101001805"},
    {"af", "000411223344556601020304050124"},
    {"6e", "00341200"},
    {"45", "000f01"},
    {"6400", "0001"},
    {"6a", "00010203"},
    {"5a010203", "00"},
    {"45", "000f01"},
    {"6400", "0002"},
    {"6f", "0001020304"},
    {"f501", "000000eeee040000"},
    {"bd01000000040000", "00deadbeef"},
    {"f502", "000200000000000000640000000000000000"},
    {"f503", "000400eeee030000040000020000"},
    {"bb03000000020000", "00010203040506"},
    {"f504", "000000eeee000000"},
};
static void bac_random(void *ctx, uint8_t *data, size_t size)
{
    (void)ctx;
    const char *value = size == 8 ? "781723860C06C226" : "0B795240CB7049B01C19B33E32804F0B";
    assert(size == 8 || size == 16);
    assert(hex(value, data) == size);
}

static void pace_random(void *ctx, uint8_t *data, size_t size)
{
    (void)ctx;
    memset(data, 1, size);
}

static void pace_directory(void)
{
    const nfc_content_request_t request = {.iso_pace = true, .iso_pace_can = {'1', '2', '3', '4', '5', '6'}};
    Script script = {.steps = pace_trace, .count = sizeof pace_trace / sizeof *pace_trace};
    flipper_type4_io_t io = {.exchange = exchange,
        .context = &script,
        .stop = &script.stop,
        .request = &request,
        .random = pace_random};
    uint8_t data[256];
    size_t size;
    assert(flipper_passport_directory(&io, data, sizeof data, &size) && size == 22 &&
           script.index == script.count);
    uint8_t expected[22];
    assert(hex("60145F0104303130365F36063034303030305C026175", expected) == sizeof expected);
    assert(!memcmp(data, expected, sizeof expected));
    Step corrupt[12];
    memcpy(corrupt, pace_trace, sizeof corrupt);
    corrupt[7].rx = "7c0a860801020304050607089000";
    script = (Script){.steps = corrupt, .count = 8};
    assert(!flipper_passport_directory(&io, data, sizeof data, &size) && !size && script.index == 8);
    script = (Script){.steps = pace_trace, .count = 7, .cancel_at = 7};
    assert(!flipper_passport_directory(&io, data, sizeof data, &size) && !size);
    nfc_content_request_t mrz = {.iso_pace = true};
    memcpy(mrz.iso_bac_mrz, "L898902C<369080619406236", sizeof mrz.iso_bac_mrz);
    io.request = &mrz;
    Step mrz_trace[sizeof pace_trace / sizeof *pace_trace];
    memcpy(mrz_trace, pace_trace, sizeof mrz_trace);
    mrz_trace[3] = pace_mrz_mse;
    mrz_trace[4] = pace_mrz_nonce;
    script = (Script){.steps = mrz_trace, .count = sizeof mrz_trace / sizeof *mrz_trace};
    const board_nfc_tag_t identity = {
        .kind = BOARD_NFC_B, .type = BOARD_NFC_T_TYPE4, .uid_len = 4, .uid = {1, 2, 3, 4}};
    board_nfc_tag_t tag;
    uint8_t document[1024];
    assert(flipper_type4_read_b(&io, &identity, &tag, document, sizeof document, &size));
    flipper_nfc_lds_t lds;
    assert(script.index == script.count && tag.kind == BOARD_NFC_B && tag.files_read == 1);
    assert(flipper_nfc_file_lds(document, size, &lds) && !strcmp(lds.lds, "0106"));

    Step holder_trace[sizeof mrz_trace / sizeof *mrz_trace +
                      sizeof pace_holder_trace / sizeof *pace_holder_trace];
    memcpy(holder_trace, mrz_trace, sizeof mrz_trace);
    memcpy(holder_trace + sizeof mrz_trace / sizeof *mrz_trace, pace_holder_trace, sizeof pace_holder_trace);
    script = (Script){.steps = holder_trace, .count = sizeof holder_trace / sizeof *holder_trace};
    flipper_passport_capture_t holder = {0};
    io.passport = &holder;
    assert(flipper_type4_read_b(&io, &identity, &tag, document, sizeof document, &size));
    assert(script.index == script.count && tag.files_read == 1 &&
           flipper_nfc_file_lds(document, size, &lds) && size < 400);
    assert(!strcmp(holder.fields.given, "ANNA MARIA") && !strcmp(holder.fields.surname, "ERIKSSON"));
    assert(!strcmp(holder.fields.number, "L898902C") && !strcmp(holder.fields.nationality, "UTO"));
    assert(!strcmp(holder.fields.birth, "06/08/69") && !strcmp(holder.fields.expiry, "23/06/94"));
    assert(holder.image_size == 15 && !memcmp(holder.image, "\xff\xd8\xff\xc0", 4));
    /* The transcript's EF.SOD is malformed and EF.COM lists no DG14. */
    assert(holder.fields.hashes == NFC_CHECK_UNSUPPORTED && holder.fields.signature == NFC_CHECK_NOT_DONE &&
           holder.fields.chip == NFC_CHECK_NOT_DONE && !holder.fields.id_card);
    free(holder.image);
    holder = (flipper_passport_capture_t){0};
    holder_trace[script.count - 1].rx = "6a82";
    script.index = 0;
    assert(flipper_type4_read_b(&io, &identity, &tag, document, sizeof document, &size));
    assert(!strcmp(holder.fields.surname, "ERIKSSON") && !holder.image);

    PassportSession session = {.aes = true};
    assert(hex(pace_session_enc, session.enc) == 16 && hex(pace_session_mac, session.mac) == 16);
    script = (Script){.steps = &pace_extended_offset, .count = 1};
    assert(flipper_passport_read_binary(&io, &session, 0x8000, data, 4));
    assert(script.index == 1 && !memcmp(data, "\xde\xad\xbe\xef", 4));
}

/* Chip Authentication against a scripted chip whose transcript comes from
 * independent affine arithmetic and OpenSSL (generate_nfc_pace_vectors.py). */
static void chip_authentication(void)
{
    Script script = {.steps = ca_trace, .count = sizeof ca_trace / sizeof *ca_trace};
    flipper_type4_io_t io = {.exchange = exchange, .context = &script, .stop = &script.stop, .random = pace_random};
    uint8_t dg14[512];
    size_t size = hex(ca_dg14, dg14);
    flipper_chip_auth_t ca;
    assert(flipper_chip_auth_parse(dg14, size, &ca));
    assert(ca.aes && ca.has_key_id && ca.key_id == 1 && ca.curve == MBEDTLS_ECP_DP_BP256R1 && ca.point_size == 65);
    assert(!flipper_chip_auth_parse(dg14, size - 3, &ca));
    assert(flipper_chip_auth_parse(dg14, size, &ca));

    const uint8_t head[4] = {0x61, 0x5b, 0x5f, 0x1f};
    PassportSession session = {.aes = true};
    assert(hex(pace_session_enc, session.enc) == 16 && hex(pace_session_mac, session.mac) == 16);
    assert(flipper_chip_auth_run(&io, &session, &ca, head) == NFC_CHECK_OK && script.index == script.count);

    /* A clone that copied DG14 but not the private key derives other keys. */
    Step clone[sizeof ca_trace / sizeof *ca_trace];
    memcpy(clone, ca_trace, sizeof clone);
    clone[3] = ca_clone_read;
    script = (Script){.steps = clone, .count = sizeof clone / sizeof *clone};
    session = (PassportSession){.aes = true};
    assert(hex(pace_session_enc, session.enc) == 16 && hex(pace_session_mac, session.mac) == 16);
    assert(flipper_chip_auth_run(&io, &session, &ca, head) == NFC_CHECK_FAILED && script.index == script.count);
}

static void bac_directory(void)
{
    /* ICAO Doc 9303-11, Appendix D.3/D.4, mutual authentication and EF.COM. */
    const Step trace[] = {
        {"00A4040C07A0000002471001", "9000"},
        {"0084000008", "4608F919887022129000"},
        {"008200002872C29C2371CC9BDB65B779B8E8D37B29ECC154AA56A8799FAE2F498F76ED92F25F1448EEA8AD90A728",
            "46B9342A41396CD7386BF5803104D7CEDC122B9132139BAF2EEDC94EE178534F2F2D235D074D74499000"},
        {"0CA4020C158709016375432908C044F68E08BF8B92D635FF24F800", "990290008E08FA855A5D4C50A8ED9000"},
        {"0CB000000D9701048E08ED6705417E96BA5500", "8709019FF0EC34F9922651990290008E08AD55CC17140B2DED9000"},
        {"0CB000040D9701128E082EA28A70F3C7B53500",
            "871901FB9235F4E4037F2327DCC8964F1F9B8C30F42C8E2FFF224A990290008E08C8B2787EAEA07D749000"},
    };
    nfc_content_request_t request = {0};
    memcpy(request.iso_bac_mrz, "L898902C<369080619406236", sizeof request.iso_bac_mrz);
    Script script = {.steps = trace, .count = sizeof trace / sizeof *trace};
    flipper_type4_io_t io = {.exchange = exchange,
        .context = &script,
        .stop = &script.stop,
        .request = &request,
        .random = bac_random};
    uint8_t data[256];
    size_t size;
    assert(flipper_passport_directory(&io, data, sizeof data, &size) && size == 22 && script.index == 6);
    uint8_t expected[22];
    assert(hex("60145F0104303130365F36063034303030305C026175", expected) == sizeof expected);
    assert(!memcmp(data, expected, sizeof expected));
    uint8_t doc[2048];
    board_nfc_tag_t tag;
    const board_nfc_tag_t identity = {.kind = BOARD_NFC_B, .uid_len = 4, .uid = {1, 2, 3, 4}};
    script = (Script){.steps = trace, .count = sizeof trace / sizeof *trace};
    assert(flipper_type4_read_b(&io, &identity, &tag, doc, sizeof doc, &size));
    flipper_nfc_lds_t info;
    assert(flipper_nfc_file_lds(doc, size, &info) && info.data_groups == 3 && !strcmp(info.lds, "0106") &&
           !strcmp(info.unicode, "040000"));
    Step corrupt[6];
    memcpy(corrupt, trace, sizeof trace);
    corrupt[4].rx = "8709019FF0EC34F9922651990290008E08AD55CC17140B2DEC9000";
    script = (Script){.steps = corrupt, .count = 5};
    assert(!flipper_passport_directory(&io, data, sizeof data, &size) && size == 0 && script.index == 5);
    script = (Script){.steps = trace, .count = 4, .cancel_at = 4};
    assert(!flipper_passport_directory(&io, data, sizeof data, &size) && size == 0);
}

static void ndef_frame(FlipperNdefTarget *target, const char *tx, const char *rx)
{
    uint8_t input[64], expected[64], actual[64];
    size_t sent = hex(tx, input), length = hex(rx, expected);
    assert(flipper_ndef_target_frame(target, input, sent, actual) == length &&
           !memcmp(actual, expected, length));
}

static void ndef_target(void)
{
    const uint8_t message[] = {0xd1, 1, 5, 'T', 2, 'e', 'n', 'H', 'i'};
    FlipperNdefTarget target = {.message = message, .size = sizeof message};
    ndef_frame(&target, "E080", "0205");
    ndef_frame(&target, "0200B0000002", "026986");
    ndef_frame(&target, "0300A4040007D276000085010100", "039000");
    ndef_frame(&target, "0200A4000C02E103", "029000");
    ndef_frame(&target, "0300B000000F", "03000F20010000FF0406E104000B00FF9000");
    ndef_frame(&target, "0200A4000C02E104", "029000");
    ndef_frame(&target, "0300B0000002", "0300099000");
    ndef_frame(&target, "0200B0000209", "02D101055402656E48699000");
    ndef_frame(&target, "0300D600000100", "036982");
    ndef_frame(&target, "C2", "C2");
    ndef_frame(&target, "0200B0000002", "");
    ndef_frame(&target, "E000", "0205");
    ndef_frame(&target, "0200A4040007D2760000850101", "029000");
    ndef_frame(&target, "0300A4000C02E103", "039000");
    ndef_frame(&target, "0200B000000F", "12000F20010000FF0406E104000B");
    ndef_frame(&target, "B2", "12000F20010000FF0406E104000B");
    ndef_frame(&target, "A3", "0300FF9000");
}

static void directory_app(
    const uint8_t *aid, size_t size, const uint8_t *label, size_t label_size, void *context)
{
    unsigned *seen = context;
    assert(*seen < 2 && size == 5 && aid[0] == 0xa0 && aid[4] == *seen + 1);
    if (!*seen) {
        assert(label_size == 4 && !memcmp(label, "Test", 4));
    } else {
        assert(!label && !label_size);
    }
    (*seen)++;
}

static void st25tb_restore(void)
{
    /* ST DS11456/DS11495 use b23 for block 7. DS11364/DS11469
     * and the SRIX parts use b24 for both 7 and 8. */
    static const struct {
        uint8_t code;
        uint16_t blocks;
        bool individual;
    } models[] = {
        {0x0c, 16, true},
        {0x06, 16, true},
        {0x04, 16, false},
        {0x0f, 64, false},
        {0x07, 128, false},
        {0x03, 128, false},
        {0x00, 128, false},
    };
    for (unsigned i = 0; i < sizeof models / sizeof *models; i++) {
        board_nfc_tag_t tag = {.kind = BOARD_NFC_ST25TB,
            .type = BOARD_NFC_T_ST25TB,
            .uid_len = 8,
            .uid = {0xe0, 2, models[i].code << 2 | 3},
            .block_size = 4};
        assert(flipper_nfc_st25tb_info(tag.uid, &tag.st25tb_type, &tag.blocks) &&
               tag.blocks == models[i].blocks);
        assert(flipper_nfc_st25tb_restore(&tag, tag.blocks * 4));
        assert(!flipper_nfc_st25tb_restore(&tag, tag.blocks * 4 - 1));
        uint8_t otp[] = {0xff, 0xff, 0x7f, 0xff};
        assert(flipper_nfc_st25tb_unlocked(tag.st25tb_type, 7, otp) != models[i].individual);
        assert(flipper_nfc_st25tb_unlocked(tag.st25tb_type, 8, otp));
        otp[2] = 0xff;
        otp[3] = 0xfe;
        assert(flipper_nfc_st25tb_unlocked(tag.st25tb_type, 7, otp) == models[i].individual);
        assert(!flipper_nfc_st25tb_unlocked(tag.st25tb_type, 8, otp));
        for (unsigned b = 0; b < 7; b++) {
            assert(!flipper_nfc_st25tb_unlocked(tag.st25tb_type, b, otp));
        }
        assert(!flipper_nfc_st25tb_unlocked(tag.st25tb_type, 255, otp));
        assert(flipper_nfc_st25tb_unlocked(tag.st25tb_type, 16, otp) == (tag.blocks > 16));
        tag.uid[1] = 3;
        assert(!flipper_nfc_st25tb_restore(&tag, tag.blocks * 4));
    }
}
static void content(void)
{
    Iso14443_4aData *iso = iso14443_4a_alloc();
    const uint8_t uid[] = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    assert(iso14443_4a_set_uid(iso, uid, sizeof uid));
    iso->iso14443_3a_data->sak = 0x20;
    iso->iso14443_3a_data->atqa[0] = 0x44;
    iso->ats_data.tl = 2;
    iso->ats_data.t0 = 8;
    uint8_t document[65536];
    size_t size = 0;
    board_nfc_tag_t tag;
    Script s = {.steps = ndef, .count = sizeof ndef / sizeof ndef[0]};
    flipper_type4_io_t io = {.exchange = exchange, .context = &s, .stop = &s.stop};
    assert(!flipper_type4_is_desfire(&io) && s.index == 1);
    s = (Script){.steps = desfire, .count = 3};
    assert(flipper_type4_is_desfire(&io) && s.index == 3);
    s = (Script){.steps = desfire, .count = 3, .cancel_at = 1};
    assert(!flipper_type4_is_desfire(&io) && s.index == 1);
    s = (Script){.steps = ndef, .count = sizeof ndef / sizeof ndef[0]};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size));
    assert(s.index == s.count && tag.type == BOARD_NFC_T_TYPE4 && tag.uid_len == 7);
    document[size] = 0;
    assert(strstr((char *)document, "NDEF data: D1 01 05 54 02 65 6E 48 69"));
    assert(tag.content_bytes == 9 && tag.files_read == 1);
    flipper_nfc_content_t entry;
    unsigned pages = 0;
    assert(flipper_nfc_file_content(document, size, 0, &entry, &pages) && pages == 1 && entry.ndef &&
           entry.length == 9 && entry.data[0] == 0xd1);
    s = (Script){.steps = desfire, .count = sizeof desfire / sizeof desfire[0]};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size));
    assert(s.index == s.count && tag.type == BOARD_NFC_T_DESFIRE && tag.applications == 1 && tag.files == 4 &&
           tag.files_read == 3 && tag.protected_content);
    document[size] = 0;
    assert(strstr((char *)document, "DE AD BE EF"));
    assert(strstr((char *)document, "01 02 03 04 05 06"));
    assert(flipper_nfc_file_content(document, size, 0, &entry, &pages) && pages == 4 && entry.file == 1 &&
           entry.readable && entry.data[0] == 0xde);
    assert(flipper_nfc_file_content(document, size, 1, &entry, &pages) && entry.file == 2 && !entry.readable);
    assert(
        flipper_nfc_file_content(document, size, 2, &entry, &pages) && entry.file == 3 && entry.length == 6);
    assert(flipper_nfc_file_content(document, size, 3, &entry, &pages) && entry.file == 4 && entry.readable &&
           !entry.length);
    Step protected_empty[sizeof desfire / sizeof desfire[0]];
    memcpy(protected_empty, desfire, sizeof desfire);
    protected_empty[sizeof desfire / sizeof desfire[0] - 1].rx = "0000000000000000";
    s = (Script){.steps = protected_empty, .count = sizeof protected_empty / sizeof protected_empty[0]};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && tag.files_read == 2);
    assert(flipper_nfc_file_content(document, size, 3, &entry, &pages) && !entry.readable);
    protected_empty[sizeof desfire / sizeof desfire[0] - 1].rx = "000400eeee030000040000000000";
    s = (Script){.steps = protected_empty, .count = sizeof protected_empty / sizeof protected_empty[0]};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && tag.files_read == 3);
    assert(flipper_nfc_file_content(document, size, 3, &entry, &pages) && entry.readable && !entry.length);
    s = (Script){.steps = ndef, .count = sizeof ndef / sizeof ndef[0], .cancel_at = 3};
    assert(!flipper_type4_read(&io, iso, &tag, document, sizeof document, &size));
    assert(s.index == 3);
    s = (Script){.steps = ndef, .count = sizeof ndef / sizeof ndef[0]};
    assert(!flipper_type4_read(&io, iso, &tag, document, 20, &size));
    board_nfc_tag_t b = {.kind = BOARD_NFC_B,
        .type = BOARD_NFC_T_TYPE4,
        .uid_len = 4,
        .uid = {1, 2, 3, 4},
        .protocol_data = {0x11, 0x22, 0x33, 0x44, 0, 0x81, 0x80}};
    s = (Script){.steps = ndef + 1, .count = sizeof ndef / sizeof ndef[0] - 1};
    assert(flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size));
    assert(s.index == s.count && tag.kind == BOARD_NFC_B && tag.type == BOARD_NFC_T_TYPE4 &&
           tag.files_read == 1);
    assert(!memcmp(tag.protocol_data, b.protocol_data, 7));
    assert(flipper_nfc_file_content(document, size, 0, &entry, &pages) && entry.ndef && entry.length == 9);
    const Step iso_file[] = {
        {"00a4040005a00000000100", "6f078405a0000000019000"},
        {"00a4000002123400", "6207820101800200049000"},
        {"00b0000004", "deadbeef9000"},
    };
    nfc_content_request_t request = {.iso_aid = {0xa0, 0, 0, 0, 1}, .iso_aid_length = 5, .iso_file = 0x1234};
    io.request = &request;
    s = (Script){.steps = iso_file, .count = 3};
    assert(flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == 3);
    assert(flipper_nfc_file_content(document, size, 0, &entry, &pages) && !entry.ndef && entry.iso7816 &&
           entry.file == 0x1234 && entry.length == 4 && entry.iso_aid_length == 5);
    assert(entry.data[0] == 0xde && !memcmp(entry.iso_aid, request.iso_aid, 5));
    s = (Script){.steps = iso_file, .count = 3};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && tag.kind == BOARD_NFC_A &&
           s.index == 3);
    const Step pin[] = {
        iso_file[0],
        iso_file[1],
        {"002000810431323334", "9000"},
        iso_file[2],
    };
    request.iso_pin_ref = 0x81;
    request.iso_pin_length = 4;
    memcpy(request.iso_pin, "1234", 4);
    s = (Script){.steps = pin, .count = 4};
    assert(flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == 4);
    document[size] = 0;
    assert(!strstr((char *)document, "31 32 33 34"));
    Step refused[3] = {pin[0], pin[1], {"002000810431323334", "63c2"}};
    s = (Script){.steps = refused, .count = 3};
    assert(!flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == 3);
    refused[2].rx = "6c08";
    s = (Script){.steps = refused, .count = 3};
    assert(!flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == 3);
    request.iso_pin_length = 0;
    const Step directory[] = {
        {"00a40204022f0000", "6a82"},
        {"00a4000c023f00", "9000"},
        {"00a40204022f0000", "62038201029000"},
        {"00b2010400", "610d4f05a000000001500454657374ffff9000"},
        {"00b2020400", "61074f05a000000002ff9000"},
        {"00b2030400", "6a83"},
    };
    nfc_content_request_t discover = {.iso_directory = true};
    io.request = &discover;
    s = (Script){.steps = directory, .count = sizeof directory / sizeof *directory};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == s.count);
    assert(tag.applications == 2 && tag.files_read == 1);
    unsigned seen = 0;
    assert(flipper_nfc_file_iso_directory(document, size, directory_app, &seen) && seen == 2);
    const Step transparent[] = {
        {"00a40204022f0000", "62078201018002000f9000"},
        {"00b000000f", "610d4f05a0000000015004546573749000"},
    };
    s = (Script){.steps = transparent, .count = 2};
    assert(flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && tag.applications == 1);
    Step corrupt[] = {transparent[0], {"00b000000f", "610d4f06a0000000015004546573749000"}};
    s = (Script){.steps = corrupt, .count = 2};
    assert(!flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == 2);
    io.request = &request;
    const Step records[] = {
        {"00a4040005a00000000100", "9000"},
        {"00a4000002123400", "6207820102800200069000"},
        {"00b2010400", "0102039000"},
        {"00b2020400", "0405069000"},
    };
    s = (Script){.steps = records, .count = 4};
    assert(flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == 4 &&
           tag.content_bytes == 6);
    const Step eof[] = {
        {"00a4040005a00000000100", "9000"},
        {"00a4000002123400", "9000"},
        {"00b00000ff", "11226282"},
    };
    s = (Script){.steps = eof, .count = 3};
    assert(flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && tag.content_bytes == 2 &&
           !tag.protected_content);
    Step malformed[3];
    memcpy(malformed, iso_file, sizeof malformed);
    malformed[1].rx = "6205800300019000";
    s = (Script){.steps = malformed, .count = 3};
    assert(!flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == 2);
    s = (Script){.steps = iso_file, .count = 3, .cancel_at = 2};
    assert(!flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size));
    request = (nfc_content_request_t){
        .key_count = 1, .keys = {{.application = {1, 2, 3}, .cipher = NFC_DESFIRE_AES}}};
    for (unsigned i = 0; i < 16; i++) {
        request.keys[0].bytes[i] = i;
    }
    io.random = random_bytes;
    s = (Script){.steps = protected_desfire, .count = sizeof protected_desfire / sizeof protected_desfire[0]};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == s.count);
    assert(tag.files == 2 && tag.files_read == 2 && tag.content_bytes == 4 && !tag.protected_content);
    assert(flipper_nfc_file_content(document, size, 1, &entry, &pages) && entry.file == 2 && entry.readable &&
           !entry.length);
    document[size] = 0;
    assert(!strstr((char *)document, "00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F"));
    Step bad_mac[sizeof protected_desfire / sizeof protected_desfire[0]];
    memcpy(bad_mac, protected_desfire, sizeof bad_mac);
    bad_mac[10].rx = "000f010000000000000000";
    s = (Script){.steps = bad_mac, .count = sizeof bad_mac / sizeof bad_mac[0]};
    assert(!flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == 11);
    Step closed[sizeof protected_desfire / sizeof protected_desfire[0] - 1];
    memcpy(closed, protected_desfire, 4 * sizeof(Step));
    closed[4] = (Step){"45", "9d"};
    closed[5] = (Step){"6a", "9d"};
    memcpy(closed + 6, protected_desfire + 7, sizeof protected_desfire - 7 * sizeof(Step));
    s = (Script){.steps = closed, .count = sizeof closed / sizeof closed[0]};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == s.count &&
           tag.applications == 1 && tag.files_read == 2 && tag.protected_content);
    const Step no_ndef[] = {
        {"60", "6d00"}, {"00a4040007d276000085010100", "6a82"}, {"00a4040005a000000404", "6d00"}};
    io.request = NULL;
    s = (Script){.steps = no_ndef, .count = 3};
    assert(!flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == s.count);
    const uint8_t history[] = {0x2a, 0x26, 0x00, 0xbc, 0x61, 0x4e};
    simple_array_init(iso->ats_data.t1_tk, sizeof history);
    memcpy(simple_array_get_data(iso->ats_data.t1_tk), history, sizeof history);
    iso->ats_data.tl = 2 + sizeof history;
    s = (Script){.steps = no_ndef, .count = 2};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == s.count);
    assert(tag.kind == BOARD_NFC_A && tag.type == BOARD_NFC_T_TYPE4 && !tag.files);
    assert(tag.ats_len == 2 + sizeof history && !memcmp(tag.ats + 2, history, sizeof history));
    s = (Script){.steps = no_ndef, .count = 2, .cancel_at = 2};
    assert(!flipper_type4_read(&io, iso, &tag, document, sizeof document, &size));
    const Step tmoney[] = {
        {"60", "6d00"},
        {"00a4040007d4100000030001", "9000"},
        {"904c000004", "000011309000"},
    };
    uint8_t *ats = simple_array_get_data(iso->ats_data.t1_tk);
    ats[0] = 4;
    ats[1] = 9;
    s = (Script){.steps = tmoney, .count = 3};
    assert(flipper_type4_read(&io, iso, &tag, document, sizeof document, &size) && s.index == s.count);
    uint32_t won;
    assert(!tag.files && flipper_nfc_file_tmoney_balance(document, size, &won) && won == 4400);
    s = (Script){.steps = tmoney, .count = 3, .cancel_at = 3};
    assert(!flipper_type4_read(&io, iso, &tag, document, sizeof document, &size));
    const Step calypso[] = {
        {"00a4040007d276000085010100", "6a82"},
        {"00a4040005a000000404", "6a82"},
        {"00a404000aa0000004040125090101", "9000"},
        {"00a4090002200000", "6a82"},
        {"00a4090002200100", "9000"},
        {"00b201041d", "08392848080d5f000000000000000000000000000000000000000000009000"},
        {"00a4090002202000", "9000"},
        {"00b201041d", "01832000000000000000000000000000000000000000000000000000009000"},
        {"00b202041d", "6a83"},
        {"00a4090002206900", "6982"},
        {"00a4090002201000", "9000"},
        {"00b201041d", "2698a500000000000000000000000000000000000000000000000000009000"},
        {"00b202041d", "6a83"},
    };
    s = (Script){.steps = calypso, .count = sizeof calypso / sizeof calypso[0]};
    assert(flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == s.count);
    assert(tag.kind == BOARD_NFC_B && tag.content_bytes == 87 && tag.files == 3 && tag.files_read == 3 &&
           tag.protected_content);
    assert(flipper_nfc_file_content(document, size, 0, &entry, &pages) && entry.iso7816 &&
           entry.file == 0x2001 && entry.iso_aid_length == 10 && entry.data[3] == 0x48 && pages == 3);
    assert(flipper_nfc_file_content(document, size, 1, &entry, &pages) && entry.file == 0x2020 &&
           entry.record == 1 && entry.length == 29 && entry.data[1] == 0x83);
    assert(flipper_nfc_file_content(document, size, 2, &entry, &pages) && entry.file == 0x2010 &&
           entry.record == 1 && entry.length == 29 && entry.data[0] == 0x26);
    s = (Script){.steps = calypso, .count = sizeof calypso / sizeof calypso[0], .cancel_at = 8};
    assert(!flipper_type4_read_b(&io, &b, &tag, document, sizeof document, &size) && s.index == 8);
    iso14443_4a_free(iso);
}
static void isodep(void)
{
    const Step steps[] = {
        {"0260", "f202"},
        {"f202", "120401"},
        {"a3", "030201"},
        {"026e", "b2"},
        {"026e", "02341200"},
    };
    Script script = {.steps = steps, .count = sizeof steps / sizeof steps[0]};
    flipper_isodep_t s = {.frame = frame, .context = &script, .stop = &script.stop, .fwt_fc = 4096};
    uint8_t rx[32], tx = 0x60;
    size_t n = 0;
    assert(flipper_isodep_exchange(&s, &tx, 1, rx, sizeof rx, &n));
    const uint8_t expected[] = {4, 1, 2, 1};
    assert(n == 4 && !memcmp(rx, expected, 4));
    tx = 0x6e;
    assert(flipper_isodep_exchange(&s, &tx, 1, rx, sizeof rx, &n));
    assert(script.index == script.count && n == 3 && rx[0] == 0x34);
    const Step bad[] = {{"0260", "f200"}};
    script = (Script){.steps = bad, .count = 1};
    s.sequence = 0;
    tx = 0x60;
    assert(!flipper_isodep_exchange(&s, &tx, 1, rx, sizeof rx, &n));
    const Step chained[] = {
        {"12000102030405060708090a0b0c", "a2"},
        {"130d0e0f10111213141516171819", "b3"},
        {"130d0e0f10111213141516171819", "f202"},
        {"f202", "a3"},
        {"021a1b1c1d1e1f20", "029000"},
    };
    script = (Script){.steps = chained, .count = sizeof chained / sizeof chained[0]};
    uint8_t request[33];
    for (unsigned i = 0; i < sizeof request; i++) {
        request[i] = i;
    }
    s.sequence = 0;
    assert(flipper_isodep_exchange(&s, request, sizeof request, rx, sizeof rx, &n));
    assert(script.index == script.count && n == 2 && rx[0] == 0x90 && rx[1] == 0);
    assert(s.sequence == 1);
}
void test_nfc_select(void);
static void ev2_restore(void)
{
    nfc_content_request_t request = {.key_count = 1,
        .write_file = 1,
        .write_offset = 2,
        .write_length = 4,
        .keys = {{.application = {1, 2, 3}, .cipher = NFC_DESFIRE_AES_EV2}},
        .write_data = {0xaa, 0xbb, 0xcc, 0xdd}};
    for (unsigned i = 0; i < 16; i++) {
        request.keys[0].bytes[i] = i;
    }
    unsigned percent = 0;
    Script script = {.steps = ev2_write, .count = sizeof ev2_write / sizeof *ev2_write};
    flipper_type4_io_t io = {.exchange = exchange,
        .context = &script,
        .stop = &script.stop,
        .request = &request,
        .random = random_bytes,
        .progress = &percent};
    assert(flipper_type4_write_desfire(&io) && script.index == script.count && percent == 100);
    request.write_offset = 8;
    script = (Script){.steps = ev2_write, .count = 7};
    assert(!flipper_type4_write_desfire(&io) && script.index == 7);
    request.write_offset = 2;
    script = (Script){.steps = ev2_write, .count = 8, .cancel_at = 8};
    assert(!flipper_type4_write_desfire(&io) && script.index == 8);
    Step damaged[sizeof ev2_write / sizeof *ev2_write];
    memcpy(damaged, ev2_write, sizeof damaged);
    char response[80];
    strcpy(response, damaged[9].rx);
    response[3] = response[3] == '0' ? '1' : '0';
    damaged[9].rx = response;
    script = (Script){.steps = damaged, .count = sizeof damaged / sizeof *damaged};
    assert(!flipper_type4_write_desfire(&io) && script.index == 10);
    script = (Script){.steps = ev2_backup, .count = sizeof ev2_backup / sizeof *ev2_backup};
    assert(flipper_type4_write_desfire(&io) && script.index == script.count && percent == 100);
    script = (Script){.steps = ev2_abort, .count = sizeof ev2_abort / sizeof *ev2_abort};
    assert(!flipper_type4_write_desfire(&io) && script.index == script.count && percent == 65);
    script = (Script){.steps = ev2_backup, .count = 9, .cancel_at = 9};
    assert(!flipper_type4_write_desfire(&io) && script.index == 9);
    memcpy(request.write_data, "\xde\xad\xbe\xef", 4);
    script = (Script){.steps = ev2_backup, .count = 8};
    assert(flipper_type4_write_desfire(&io) && script.index == 8 && percent == 100);
}
static void ev2_target_random(void *context, uint8_t *out, size_t size)
{
    (void)context;
    assert(size == 4 || size == 16);
    for (unsigned i = 0; i < size; i++) {
        out[i] = size == 4 ? 0x11 * (i + 1) : 16 + i;
    }
}

static void target_step(FlipperDesfireTarget *target, uint8_t sequence, const Step *step)
{
    uint8_t tx[64] = {2 | sequence}, expected[64] = {2 | sequence}, actual[64];
    size_t tx_size = hex(step->tx, tx + 1), expected_size = hex(step->rx, expected + 1);
    size_t n = flipper_desfire_target_frame(target, tx, tx_size + 1, actual);
    assert(n == expected_size + 1 && !memcmp(actual, expected, n));
}

static void ev2_emulate(void)
{
    uint8_t doc[8192];
    FILE *fp = fopen("test/host/fixtures/desfire-ev2-target.nfc", "rb");
    assert(fp);
    size_t length = fread(doc, 1, sizeof doc, fp);
    fclose(fp);
    const uint8_t uid[] = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    FlipperDesfireTarget *target = flipper_desfire_target_alloc(doc, length, uid, sizeof uid);
    nfc_desfire_key_t keys[] = {
        {.cipher = NFC_DESFIRE_AES_EV2, .application = {1, 2, 3}},
        {.cipher = NFC_DESFIRE_AES_EV2, .application = {1, 2, 3}, .number = 1},
    };
    for (unsigned i = 0; i < 16; i++) {
        keys[0].bytes[i] = i;
        keys[1].bytes[i] = i + 16;
    }
    assert(target && !flipper_desfire_target_set_keys(
                         target, (nfc_desfire_key_t[]){keys[0], keys[0]}, 2, ev2_target_random, NULL));
    assert(flipper_desfire_target_set_keys(target, keys, 2, ev2_target_random, NULL));
    uint8_t rx[64];
    const uint8_t rats[] = {0xe0, 0x80};
    assert(flipper_desfire_target_frame(target, rats, sizeof rats, rx) == 3 && rx[2] == 0x90);
    target_step(target, 0, &(Step){"710000", "ae"});
    target_step(target, 1, &ev2_write[3]);
    target_step(target, 0, &(Step){"ad01020000040000", "9d"});
    target_step(target, 1, &ev2_write[4]);
    target_step(target, 0, &ev2_write[5]);
    target_step(target, 1, &ev2_write[6]);
    target_step(target, 0, &ev2_write[7]);
    target_step(target, 1, &ev2_target_large[0]);
    target_step(target, 0, &ev2_target_large[1]);
    target_step(target, 1, &(Step){"ad01020000040000", "1e"});
    target_step(target, 0, &(Step){"ad01020000040000", "9d"});
    flipper_desfire_target_reset(target);
    assert(flipper_desfire_target_frame(target, rats, sizeof rats, rx) == 3);
    target_step(target, 0, &ev2_write[3]);
    target_step(target, 1, &(Step){"9071000002000000", "07feef74e1d5036e900eee118e94929391af"});
    target_step(
        target, 0, &(Step){"af0000000000000000000000000000000000000000000000000000000000000000", "ae"});

    flipper_desfire_target_reset(target);
    assert(flipper_desfire_target_frame(target, rats, sizeof rats, rx) == 3);
    target_step(target, 0, &ev2_write[3]);
    target_step(target, 1, &(Step){"7701", "ae"});
    for (unsigned i = 4; i <= 7; i++) {
        target_step(target, i & 1, &ev2_write[i]);
    }
    target_step(target, 0, &(Step){"ad03000000040000", "9d"});
    for (unsigned i = 0; i < 3; i++) {
        target_step(target, (i + 1) & 1, &ev2_nonfirst[i]);
    }
    target_step(target, 0, &(Step){"ad01020000040000", "9d"});
    target_step(target, 1, &ev2_nonfirst[0]);
    target_step(
        target, 0, &(Step){"af0000000000000000000000000000000000000000000000000000000000000000", "ae"});
    target_step(target, 1, &(Step){"7701", "ae"});
    flipper_desfire_target_free(target);
}

static bool dg1(const char *mrz, nfc_passport_t *fields)
{
    uint8_t data[100];
    size_t n = strlen(mrz);
    data[0] = 0x61;
    data[1] = n + 3;
    data[2] = 0x5f;
    data[3] = 0x1f;
    data[4] = n;
    memcpy(data + 5, mrz, n);
    return flipper_passport_dg1(data, n + 5, fields);
}

static void mrz_layouts(void)
{
    nfc_passport_t f;
    /* ICAO Doc 9303 part 5, Appendix B: TD1 specimen. */
    assert(dg1("I<UTOD231458907<<<<<<<<<<<<<<<"
               "7408122F1204159UTO<<<<<<<<<<<6"
               "ERIKSSON<<ANNA<MARIA<<<<<<<<<<",
        &f));
    assert(f.id_card && !strcmp(f.number, "D23145890") && !f.personal[0] && !strcmp(f.issuer, "UTO"));
    assert(!strcmp(f.surname, "ERIKSSON") && !strcmp(f.given, "ANNA MARIA") && f.sex == 'F');
    assert(!strcmp(f.birth, "12/08/74") && !strcmp(f.expiry, "15/04/12") && !strcmp(f.nationality, "UTO"));
    /* Spanish eID layout: support number on line 1, DNI number in its optional data. */
    assert(dg1("IDESPBAA000589599999999R<<<<<<"
               "8001014F3101012ESP<<<<<<<<<<<0"
               "ESPANOLA<ESPANOLA<<CARMEN<<<<<",
        &f));
    assert(!strcmp(f.number, "BAA000589") && !strcmp(f.personal, "99999999R"));
    assert(!strcmp(f.surname, "ESPANOLA ESPANOLA") && !strcmp(f.given, "CARMEN") && !strcmp(f.issuer, "ESP"));
    /* A wrong document number check digit is rejected. */
    assert(!dg1("I<UTOD231458906<<<<<<<<<<<<<<<"
                "7408122F1204159UTO<<<<<<<<<<<6"
                "ERIKSSON<<ANNA<MARIA<<<<<<<<<<",
        &f));
    /* ICAO Doc 9303 part 5 §4.2.2: a long number continues into the optional data. */
    assert(dg1("I<UTOD23145890<AB118<<<<<<<<<<"
               "7408122F1204159UTO<<<<<<<<<<<6"
               "ERIKSSON<<ANNA<MARIA<<<<<<<<<<",
        &f));
    assert(!strcmp(f.number, "D23145890AB11") && !f.personal[0]);
}

int main(void)
{
    content();
    isodep();
    test_nfc_select();
    ev2_restore();
    ev2_emulate();
    st25tb_restore();
    bac_directory();
    pace_directory();
    chip_authentication();
    mrz_layouts();
    ndef_target();
    puts(
        "DESFire/Type-4: application, EV2 write/commit/abort and authenticated target, NDEF target, ISO "
        "directory, PIN, BAC, PACE and Chip Authentication, TD1/TD3 MRZ, ISO-DEP, ST25TB maps and directed NFC-A vectors passed");
}
