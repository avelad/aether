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

bool flipper_passport_dg1(const uint8_t *data, size_t size, nfc_passport_t *fields)
{
    const uint8_t *body;
    const uint8_t *mrz;
    size_t body_size;
    size_t length;
    unsigned tag;
    if (!flipper_nfc_iso_tlv(&data, &size, &tag, &body, &body_size) || tag != 0x61 || size ||
        !flipper_nfc_iso_tlv(&body, &body_size, &tag, &mrz, &length) || tag != 0x5f1f || body_size ||
        length != 88 || mrz[0] != 'P') {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (mrz[i] != '<' && !(mrz[i] >= 'A' && mrz[i] <= 'Z') && !(mrz[i] >= '0' && mrz[i] <= '9')) {
            return false;
        }
    }

    const uint8_t *second = mrz + 44;
    nfc_passport_t parsed = {0};
    if (!flipper_passport_mrz_check(second, 9, false) || !mrz_date(second + 13, parsed.birth) ||
        !mrz_date(second + 21, parsed.expiry)) {
        return false;
    }
    size_t number = 9;
    while (number && second[number - 1] == '<') {
        number--;
    }
    memcpy(parsed.number, second, number);
    for (unsigned i = 0; i < 3; i++) {
        if (second[10 + i] == '<') {
            break;
        }
        if (second[10 + i] < 'A' || second[10 + i] > 'Z') {
            return false;
        }
        parsed.nationality[i] = second[10 + i];
    }
    const uint8_t *name = mrz + 5;
    size_t split = 0;
    while (split < 38 && !(name[split] == '<' && name[split + 1] == '<')) {
        split++;
    }
    if (split < 38) {
        display_name(parsed.given, name + split + 2, 37 - split);
    }
    display_name(parsed.surname, name, split == 38 ? 39 : split);
    if (!parsed.surname[0] || !parsed.number[0]) {
        return false;
    }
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
    if (record > size - 14 || record <= image_info + 12 || face[image_info + 1] != 0) {
        return false;
    }
    const uint8_t *image = face + image_info + 12;
    const size_t bytes = record - image_info - 12;
    if (!jpeg_dimensions(image, bytes)) {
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
