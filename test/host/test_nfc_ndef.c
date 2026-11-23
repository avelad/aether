#include "nfc_ndef.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t records[] = {
    0x91,
    1,
    5,
    'T',
    2,
    'e',
    'n',
    'H',
    'i',
    0x51,
    1,
    12,
    'U',
    4,
    'e',
    'x',
    'a',
    'm',
    'p',
    'l',
    'e',
    '.',
    'o',
    'r',
    'g',
};

typedef struct {
    unsigned count;
    nfc_ndef_kind_t kind[8];
    char value[8][512];
} Results;

static void visit(nfc_ndef_kind_t kind, const char *value, void *context)
{
    Results *r = context;
    assert(r->count < 8 && strlen(value) < sizeof r->value[0]);
    r->kind[r->count] = kind;
    strcpy(r->value[r->count++], value);
}

static void check_pair(Results *r)
{
    assert(r->count == 2 && r->kind[0] == NFC_NDEF_TEXT && r->kind[1] == NFC_NDEF_URI);
    assert(!strcmp(r->value[0], "Hi") && !strcmp(r->value[1], "https://example.org"));
    r->count = 0;
}

static bool mime(const char *type, const void *payload, size_t size, Results *results)
{
    uint8_t message[256] = {0xd2, strlen(type), size};
    size_t header = 3 + strlen(type);
    assert(header + size <= sizeof message);
    memcpy(message + 3, type, strlen(type));
    memcpy(message + header, payload, size);
    return nfc_ndef_each(message, header + size, visit, results);
}

static void check_media(void)
{
    Results r = {0};
    const char contact[] =
        "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Ana Garc\r\n "
        "\xc3\xad"
        "a\r\nTEL;TYPE=cell:+34123456789\r\n"
        "EMAIL:ana@example.org\r\nPHOTO:data:image/png;base64,hidden\r\nEND:VCARD\r\n";
    assert(mime("text/vcard", contact, sizeof contact - 1, &r));
    assert(r.count == 1 && r.kind[0] == NFC_NDEF_CONTACT &&
           !strcmp(r.value[0],
               "Ana Garc\xc3\xad"
               "a\n+34123456789\nana@example.org"));
    r.count = 0;
    const uint8_t wifi[] = {0x10, 0x0e, 0, 23, 0x10, 0x45, 0, 5, 'A', 'e', 't', 'h', 'r', 0x10, 0x03, 0, 2, 0,
        0x20, 0x10, 0x27, 0, 4, 't', 'e', 's', 't'};
    assert(mime("application/vnd.wfa.wsc", wifi, sizeof wifi, &r));
    assert(r.count == 1 && r.kind[0] == NFC_NDEF_WIFI &&
           !strcmp(r.value[0], "SSID: Aethr\nWPA2-Personal\nKey: test"));
    r.count = 0;
    assert(mime("application/vnd.wfa.wsc", wifi, sizeof wifi - 1, &r) && !r.count);
    const uint8_t classic[] = {13, 0, 6, 0xc4, 0x51, 0x78, 0x0c, 0, 4, 9, 'P', '4', 'X'};
    assert(mime("application/vnd.bluetooth.ep.oob", classic, sizeof classic, &r));
    assert(r.count == 1 && r.kind[0] == NFC_NDEF_BLUETOOTH && !strcmp(r.value[0], "00:0C:78:51:C4:06\nP4X"));
    r.count = 0;
    assert(mime("application/vnd.bluetooth.ep.oob", classic, sizeof classic - 1, &r) && !r.count);
    /* Bluetooth SIG / NFC Forum 1.2, LE OOB example device address. */
    const uint8_t le[] = {8, 0x1b, 0x18, 0x3b, 0x4b, 0x1c, 0x3b, 0xca, 1, 2, 0x1c, 0};
    assert(mime("application/vnd.bluetooth.le.oob", le, sizeof le, &r));
    assert(r.count == 1 && r.kind[0] == NFC_NDEF_BLUETOOTH && !strcmp(r.value[0], "CA:3B:1C:4B:3B:18"));
}

static void check_more_media(void)
{
    Results r = {0};
    const char list[] = "# Links\r\nhttps://example.org\r\nmailto:test@example.org\r\n";
    assert(mime("text/uri-list", list, sizeof list - 1, &r) && r.count == 2);
    assert(r.kind[0] == NFC_NDEF_URI && !strcmp(r.value[0], "https://example.org"));
    assert(!strcmp(r.value[1], "mailto:test@example.org"));
    r.count = 0;
    const char calendar[] =
        "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nSUMMARY:Meet\r\n ing\r\n"
        "DTSTART:20261106T080000Z\r\nLOCATION:Office\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
    assert(mime("text/calendar", calendar, sizeof calendar - 1, &r) && r.count == 1);
    assert(r.kind[0] == NFC_NDEF_CALENDAR && !strcmp(r.value[0], "Meeting\n20261106T080000Z\nOffice"));
    r.count = 0;
    const uint8_t poster[] = {0xd1, 2, 28, 'S', 'p', 0x91, 1, 2, 'U', 4, 'x', 0x11, 1, 10, 't', 't', 'e', 'x',
        't', '/', 'p', 'l', 'a', 'i', 'n', 0x51, 1, 4, 's', 0, 0, 4, 0};
    assert(nfc_ndef_each(poster, sizeof poster, visit, &r) && r.count == 3);
    assert(!strcmp(r.value[0], "https://x") && r.kind[1] == NFC_NDEF_TARGET &&
           !strcmp(r.value[1], "text/plain") && !strcmp(r.value[2], "1024 B"));
}

static void check_chunks(void)
{
    Results r = {0};
    /* Short first chunk with ID, long continuation, final short chunk, then a URI. */
    const uint8_t chunks[] = {
        0xb9,
        1,
        2,
        1,
        'T',
        0x40,
        2,
        'e',
        0x26,
        0,
        0,
        0,
        0,
        1,
        'n',
        0x16,
        0,
        2,
        'H',
        'i',
        0x51,
        1,
        12,
        'U',
        4,
        'e',
        'x',
        'a',
        'm',
        'p',
        'l',
        'e',
        '.',
        'o',
        'r',
        'g',
    };
    assert(nfc_ndef_each(chunks, sizeof chunks, visit, &r));
    check_pair(&r);
    uint8_t bad[sizeof chunks];
    memcpy(bad, chunks, sizeof bad);
    bad[15] = 0x17;
    assert(!nfc_ndef_each(bad, sizeof bad, visit, &r) && !r.count);
    for (size_t length = 0; length < sizeof chunks; length++) {
        assert(!nfc_ndef_each(chunks, length, visit, &r) && !r.count);
    }
    const uint8_t app[] = {
        0xd4,
        15,
        7,
        'a',
        'n',
        'd',
        'r',
        'o',
        'i',
        'd',
        '.',
        'c',
        'o',
        'm',
        ':',
        'p',
        'k',
        'g',
        'o',
        'r',
        'g',
        '.',
        'a',
        'p',
        'p',
    };
    assert(nfc_ndef_each(app, sizeof app, visit, &r));
    assert(r.count == 1 && r.kind[0] == NFC_NDEF_ANDROID && !strcmp(r.value[0], "org.app"));
    r.count = 0;
    assert(mime("application/json", "{\"n\":1}", 7, &r));
    assert(r.count == 1 && r.kind[0] == NFC_NDEF_TEXT && !strcmp(r.value[0], "{\"n\":1}"));
}

int main(void)
{
    Results r = {0};
    assert(nfc_ndef_each(records, sizeof records, visit, &r));
    check_pair(&r);
    for (size_t size = 0; size < sizeof records; size++) {
        assert(!nfc_ndef_each(records, size, visit, &r) && !r.count);
    }
    const uint8_t utf16[] = {
        0xc1, 1, 0, 0, 0, 13, 'T', 0x82, 'e', 's', 0xff, 0xfe, 0xf1, 0, 0x3d, 0xd8, 0x42, 0xde, 0x0a, 0};
    uint8_t poster[1 + 1 + 1 + 2 + sizeof utf16];
    memcpy(poster, (uint8_t[]){0xd1, 2, sizeof utf16, 'S', 'p'}, 5);
    memcpy(poster + 5, utf16, sizeof utf16);
    /* The unchunked, long header encloses 13 payload bytes and a surrogate pair. */
    assert(nfc_ndef_each(poster, sizeof poster, visit, &r));
    assert(r.count == 1 && r.kind[0] == NFC_NDEF_TEXT && !strcmp(r.value[0], "\xc3\xb1\xf0\x9f\x99\x82\n"));
    r.count = 0;

    uint8_t pages[64] = {[12] = 0xe1, 0x10, 6, 0, 2, 3, 0x71, 2, 2, 3, sizeof records};
    /* At absolute byte 29 (7 * 4 + 1), two reserved bytes split the Text record. */
    memcpy(pages + 23, records, 6);
    pages[29] = pages[30] = 0xff;
    memcpy(pages + 31, records + 6, sizeof records - 6);
    pages[31 + sizeof records - 6] = 0xfe;
    board_nfc_tag_t tag = {.type = BOARD_NFC_T_ULTRALIGHT};
    nfc_ndef_memory(&tag, pages, sizeof pages, visit, &r);
    check_pair(&r);
    nfc_ndef_memory(&tag, pages, 31 + sizeof records - 7, visit, &r);
    assert(!r.count);
    pages[15] = 0xf0;
    nfc_ndef_memory(&tag, pages, sizeof pages, visit, &r);
    assert(!r.count);

    uint8_t vicinity[64] = {0xe2, 0x40, 0, 0, 0, 0, 0, 7, 3, sizeof records};
    memcpy(vicinity + 10, records, sizeof records);
    vicinity[10 + sizeof records] = 0xfe;
    tag.type = BOARD_NFC_T_ISO15693;
    nfc_ndef_memory(&tag, vicinity, sizeof vicinity, visit, &r);
    check_pair(&r);
    vicinity[1] = 0x48;
    nfc_ndef_memory(&tag, vicinity, sizeof vicinity, visit, &r);
    assert(!r.count);

    /* NFC sector 1 on a Classic 1K. CRC-8/MIFARE-MAD for 01 03 E1 and 28 zero bytes is EB. */
    uint8_t classic[1024] = {[16] = 0xeb, 1, 3, 0xe1, [57] = 0xc1, [64] = 3, sizeof records};
    memcpy(classic + 66, records, sizeof records);
    classic[66 + sizeof records] = 0xfe;
    tag = (board_nfc_tag_t){.type = BOARD_NFC_T_CLASSIC, .blocks = 64, .valid_blocks = {0x7e}};
    nfc_ndef_memory(&tag, classic, sizeof classic, visit, &r);
    check_pair(&r);
    tag.valid_blocks[0] &= ~(UINT64_C(1) << 5);
    nfc_ndef_memory(&tag, classic, sizeof classic, visit, &r);
    assert(!r.count);
    tag.valid_blocks[0] |= UINT64_C(1) << 5;
    classic[16] ^= 1;
    nfc_ndef_memory(&tag, classic, sizeof classic, visit, &r);
    assert(!r.count);
    check_media();
    check_chunks();
    check_more_media();
    /* Handover Select 1.3 with an active carrier "0" and one auxiliary "A". */
    uint8_t handover[] = {0xd1, 2, 12, 'H', 's', 0x13, 0xd1, 2, 6, 'a', 'c', 1, 1, '0', 1, 1, 'A'};
    assert(nfc_ndef_each(handover, sizeof handover, visit, &r));
    assert(r.count == 2 && r.kind[0] == NFC_NDEF_HANDOVER && r.kind[1] == NFC_NDEF_HANDOVER);
    assert(!strcmp(r.value[0], "Hs 1.3") && !strcmp(r.value[1], "ID 0"));
    r.count = 0;
    handover[15] = 2;
    assert(nfc_ndef_each(handover, sizeof handover, visit, &r));
    assert(r.count == 1 && !strcmp(r.value[0], "Hs 1.3"));
    r.count = 0;
    handover[5] = 0x23;
    assert(nfc_ndef_each(handover, sizeof handover, visit, &r) && !r.count);
    puts("NDEF text, URI, Smart Poster, media, handover and captured memory mapping vectors passed");
}
