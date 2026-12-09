#include "flipper_nfc_passport_i.h"
#include "flipper_nfc_file_i.h"
#include <string.h>

bool flipper_passport_mrz_check(const uint8_t *part, size_t count, bool digits)
{
    static const unsigned weights[] = {7, 3, 1};
    unsigned sum = 0;
    for (size_t i = 0; i < count; i++) {
        unsigned value;
        if (part[i] >= '0' && part[i] <= '9') {
            value = part[i] - '0';
        } else if (!digits && part[i] >= 'A' && part[i] <= 'Z') {
            value = 10 + part[i] - 'A';
        } else if (!digits && part[i] == '<') {
            value = 0;
        } else {
            return false;
        }
        sum += value * weights[i % 3];
    }
    return part[count] == '0' + sum % 10;
}

static void display_name(char *out, const uint8_t *name, size_t size)
{
    size_t used = 0;
    for (size_t i = 0; i < size; i++) {
        if (name[i] != '<') {
            out[used++] = name[i];
        } else if (used && out[used - 1] != ' ') {
            out[used++] = ' ';
        }
    }
    if (used && out[used - 1] == ' ') {
        used--;
    }
    out[used] = 0;
}

static bool mrz_date(const uint8_t *value, char out[9])
{
    for (unsigned i = 0; i < 6; i++) {
        if ((value[i] < '0' || value[i] > '9') && value[i] != '<') {
            return false;
        }
    }
    if (!flipper_passport_mrz_check(value, 6, false)) {
        return false;
    }
    /* The MRZ encodes YYMMDD and does not identify a century. */
    const uint8_t order[] = {4, 5, 0, 2, 3, 0, 0, 1};
    for (unsigned i = 0; i < sizeof order; i++) {
        if (i == 2 || i == 5) {
            out[i] = '/';
        } else if (value[order[i]] == '<') {
            out[i] = '-';
        } else {
            out[i] = value[order[i]];
        }
    }
    return true;
}

/* Copies an MRZ field without its trailing filler. */
static void mrz_field(char *out, size_t capacity, const uint8_t *value, size_t size)
{
    while (size && value[size - 1] == '<') {
        size--;
    }
    if (size >= capacity) {
        size = capacity - 1;
    }
    memcpy(out, value, size);
    out[size] = 0;
}

static bool mrz_alpha(char out[4], const uint8_t *value)
{
    for (unsigned i = 0; i < 3 && value[i] != '<'; i++) {
        if (value[i] < 'A' || value[i] > 'Z') {
            return false;
        }
        out[i] = (char)value[i];
    }
    return true;
}

/* Document number: nine characters and a check digit, or, when the check
 * digit position holds '<', longer, continued in the optional data up to its
 * own check digit (ICAO Doc 9303 part 5, §4.2.2 note j). */
static bool mrz_number(char out[24], const uint8_t *number, const uint8_t *optional, size_t optional_size)
{
    if (number[9] != '<') {
        if (!flipper_passport_mrz_check(number, 9, false)) {
            return false;
        }
        mrz_field(out, 24, number, 9);
        return out[0] != 0;
    }
    size_t tail = 0;
    while (tail < optional_size && optional[tail] != '<') {
        tail++;
    }
    if (tail < 2 || 9 + tail - 1 >= 24) {
        return false;
    }
    uint8_t joined[24];
    memcpy(joined, number, 9);
    memcpy(joined + 9, optional, tail);
    if (!flipper_passport_mrz_check(joined, 9 + tail - 1, false)) {
        return false;
    }
    mrz_field(out, 24, joined, 9 + tail - 1);
    return true;
}

static void mrz_name(nfc_passport_t *parsed, const uint8_t *name, size_t size)
{
    size_t split = 0;
    while (split + 1 < size && !(name[split] == '<' && name[split + 1] == '<')) {
        split++;
    }
    if (split + 1 < size) {
        display_name(parsed->given, name + split + 2, size - split - 2);
        display_name(parsed->surname, name, split);
    } else {
        display_name(parsed->surname, name, size);
    }
}

/* ICAO Doc 9303 part 10 §4.7.1: DG1 is 61 { 5F1F <MRZ> }, a TD1 (3 x 30),
 * TD2 (2 x 36) or TD3 (2 x 44) machine readable zone. */
bool flipper_passport_dg1(const uint8_t *data, size_t size, nfc_passport_t *fields)
{
    const uint8_t *body;
    const uint8_t *mrz;
    size_t body_size;
    size_t length;
    unsigned tag;
    if (!flipper_nfc_iso_tlv(&data, &size, &tag, &body, &body_size) || tag != 0x61 || size ||
        !flipper_nfc_iso_tlv(&body, &body_size, &tag, &mrz, &length) || tag != 0x5f1f ||
        (length != 90 && length != 72 && length != 88)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (mrz[i] != '<' && !(mrz[i] >= 'A' && mrz[i] <= 'Z') && !(mrz[i] >= '0' && mrz[i] <= '9')) {
            return false;
        }
    }

    nfc_passport_t parsed = {0};
    const uint8_t *dates;
    bool ok = mrz_alpha(parsed.issuer, mrz + 2);
    if (length == 90) {
        /* TD1: line 1 type, issuer, number, optional data; line 2 dates, sex,
         * nationality, optional data, composite check; line 3 the name. */
        dates = mrz + 30;
        ok = ok && mrz_number(parsed.number, mrz + 5, mrz + 15, 15) && mrz_alpha(parsed.nationality, dates + 15);
        if (ok && mrz[14] != '<') {
            mrz_field(parsed.personal, sizeof parsed.personal, mrz + 15, 15);
        }
        mrz_name(&parsed, mrz + 60, 30);
        parsed.id_card = true;
    } else {
        /* TD2 and TD3: line 1 type, issuer and name; line 2 number,
         * nationality, dates and sex. */
        const size_t line = length / 2;
        const uint8_t *second = mrz + line;
        dates = second + 13;
        ok = ok && mrz_number(parsed.number, second, second + 28, line - 30) &&
             mrz_alpha(parsed.nationality, second + 10);
        if (ok && length == 88 && second[28] != '<' && flipper_passport_mrz_check(second + 28, 14, false)) {
            mrz_field(parsed.personal, sizeof parsed.personal, second + 28, 14);
        }
        mrz_name(&parsed, mrz + 5, line - 5);
        parsed.id_card = mrz[0] != 'P';
    }
    ok = ok && mrz_date(dates, parsed.birth) && mrz_date(dates + 8, parsed.expiry);
    if (!ok || !parsed.surname[0]) {
        return false;
    }
    parsed.sex = dates[7] == 'F' || dates[7] == 'M' ? (char)dates[7] : 0;
    *fields = parsed;
    return true;
}

static unsigned be16(const uint8_t *p)
{
    return (unsigned)p[0] << 8 | p[1];
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)be16(p) << 16 | be16(p + 2);
}

/* Bound allocations using the actual SOF dimensions before invoking the codec. */
static bool jpeg_dimensions(const uint8_t *p, size_t size)
{
    if (size < 4 || p[0] != 0xff || p[1] != 0xd8) {
        return false;
    }
    p += 2;
    size -= 2;
    while (size >= 4 && *p == 0xff) {
        p++;
        size--;
        if (*p == 0xff) {
            continue;
        }
        const uint8_t marker = *p++;
        size--;
        const unsigned length = be16(p);
        if (length < 2 || length > size || marker == 0xda || marker == 0xd9) {
            return false;
        }
        if (marker == 0xc0) {
            if (length < 8 || p[2] != 8) {
                return false;
            }
            unsigned height = be16(p + 3);
            unsigned width = be16(p + 5);
            return width && height && width <= 1280 && height <= 1280;
        }
        p += length;
        size -= length;
    }
    return false;
}

/* JPEG 2000 bounds: the SIZ segment of a codestream (T.800 A.5.1) or the
 * Image Header box of a JP2 file (T.800 I.5.3.1). */
static bool j2k_dimensions(const uint8_t *p, size_t size)
{
    uint32_t width = 0;
    uint32_t height = 0;
    static const uint8_t jp2[] = {0, 0, 0, 0x0c, 'j', 'P', ' ', ' ', 0x0d, 0x0a, 0x87, 0x0a};
    if (size >= 24 && p[0] == 0xff && p[1] == 0x4f && p[2] == 0xff && p[3] == 0x51) {
        /* Xsiz/Ysiz minus the image offsets XOsiz/YOsiz. */
        width = be32(p + 8) > be32(p + 16) ? be32(p + 8) - be32(p + 16) : 0;
        height = be32(p + 12) > be32(p + 20) ? be32(p + 12) - be32(p + 20) : 0;
    } else if (size >= sizeof jp2 && !memcmp(p, jp2, sizeof jp2)) {
        for (size_t at = 0; at + 22 <= size; at++) {
            if (!memcmp(p + at, "ihdr", 4)) {
                height = be32(p + at + 4);
                width = be32(p + at + 8);
                break;
            }
        }
    }
    return width && height && width <= 4096 && height <= 4096;
}

static bool facial_record(const uint8_t *data, size_t size, const uint8_t **jpeg, size_t *length)
{
    if (size < 46 ||
        memcmp(data,
            "FAC\0"
            "010\0",
            8) != 0 ||
        be32(data + 8) != size || !be16(data + 12)) {
        return false;
    }
    const uint8_t *face = data + 14;
    const uint32_t record = be32(face);
    const size_t image_info = 20u + 8u * be16(face + 4);
    /* ISO/IEC 19794-5 §5.7.2 image data type: 0 JPEG, 1 JPEG 2000. */
    if (record > size - 14 || record <= image_info + 12 || face[image_info + 1] > 1) {
        return false;
    }
    const uint8_t *image = face + image_info + 12;
    const size_t bytes = record - image_info - 12;
    if (face[image_info + 1] == 0 ? !jpeg_dimensions(image, bytes) : !j2k_dimensions(image, bytes)) {
        return false;
    }
    *jpeg = image;
    *length = bytes;
    return true;
}

bool flipper_passport_dg2(const uint8_t *data, size_t size, const uint8_t **jpeg, size_t *length)
{
    const uint8_t *group;
    const uint8_t *bit;
    const uint8_t *value;
    size_t group_size;
    size_t bit_size;
    size_t value_size;
    unsigned tag;
    if (!flipper_nfc_iso_tlv(&data, &size, &tag, &group, &group_size) || tag != 0x75 || size ||
        !flipper_nfc_iso_tlv(&group, &group_size, &tag, &data, &size) || tag != 0x7f61 || group_size ||
        !flipper_nfc_iso_tlv(&data, &size, &tag, &value, &value_size) || tag != 2 || value_size != 1 ||
        !*value) {
        return false;
    }
    for (unsigned i = 0, entries = *value; i < entries; i++) {
        if (!flipper_nfc_iso_tlv(&data, &size, &tag, &bit, &bit_size) || tag != 0x7f60) {
            return false;
        }
        while (bit_size) {
            if (!flipper_nfc_iso_tlv(&bit, &bit_size, &tag, &value, &value_size)) {
                return false;
            }
            if ((tag == 0x5f2e || tag == 0x7f2e) && facial_record(value, value_size, jpeg, length)) {
                return true;
            }
        }
    }
    return false;
}
