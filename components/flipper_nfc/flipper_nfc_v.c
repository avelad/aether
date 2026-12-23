#include "flipper_nfc_v_i.h"
#include <string.h>

bool flipper_nfc_v_identify(board_nfc_tag_t *t)
{
    if (!t || t->kind != BOARD_NFC_V || t->uid_len != 8 || t->uid[0] != 0xe0) {
        return false;
    }
    Iso15693_3Data iso = {0};
    memcpy(iso.uid, t->uid, 8);
    SlixData slix = {.iso15693_3_data = &iso};
    SlixType type = slix_get_type(&slix);
    t->slix_identified = type < SlixTypeCount;
    if (t->slix_identified) {
        t->slix_type = type;
    }
    return t->slix_identified;
}
const char *flipper_nfc_v_name(const board_nfc_tag_t *t)
{
    static const char *const names[] = {"ICODE SLIX", "ICODE SLIX-S", "ICODE SLIX-L", "ICODE SLIX2"};
    return t && t->slix_identified && t->slix_type < SlixTypeCount ? names[t->slix_type] : "ISO15693";
}
bool flipper_nfc_v_password_supported(const board_nfc_tag_t *t, unsigned type)
{
    return t && t->slix_identified && t->slix_type < SlixTypeCount && type < SlixPasswordTypeCount &&
           slix_type_supports_password(t->slix_type, type);
}
bool flipper_nfc_v_emulatable(const board_nfc_tag_t *t, size_t length)
{
    if (!t || t->kind != BOARD_NFC_V || t->uid_len != 8 || t->uid[0] != 0xe0 || !t->blocks ||
        t->blocks > 256 || !t->block_size || t->block_size > 32 ||
        length != (size_t)t->blocks * t->block_size || t->v_security_count != t->blocks) {
        return false;
    }
    if (!t->slix_identified) {
        return true;
    }
    if (t->slix_type >= SlixTypeCount || t->block_size != SLIX_BLOCK_SIZE) {
        return false;
    }
    if (t->slix_type == SlixTypeSlix2 &&
        (t->blocks != SLIX_COUNTER_BLOCK_NUM + 1 || !t->slix_system_info || !t->slix_signature)) {
        return false;
    }
    unsigned needed =
        (t->slix_privacy ? 4 : 0) | (t->slix_condition & 0x11 ? 1 : 0) | (t->slix_condition & 0x22 ? 2 : 0);
    return t->slix_accept_all || (t->slix_password_mask & needed) == needed;
}
void flipper_nfc_v_password(uint32_t password, const uint8_t random[2], uint8_t wire[4])
{
    for (unsigned i = 0; i < 4; i++) {
        wire[i] = (uint8_t)(password >> (24 - i * 8)) ^ random[i % 2];
    }
}
void flipper_nfc_v_to_iso(Iso15693_3Data *data, const board_nfc_tag_t *t, const uint8_t *raw, size_t length)
{
    iso15693_3_reset(data);
    memcpy(data->uid, t->uid, 8);
    data->system_info.flags = t->v_flags & ~ISO15693_3_SYSINFO_FLAG_MEMORY;
    data->system_info.dsfid = t->dsfid;
    data->system_info.afi = t->afi;
    data->system_info.ic_ref = t->ic_ref;
    data->settings.lock_bits.dsfid = t->v_lock_dsfid;
    data->settings.lock_bits.afi = t->v_lock_afi;
    if (t->blocks && t->blocks <= 256 && t->block_size && t->block_size <= 32 &&
        length == (size_t)t->blocks * t->block_size) {
        data->system_info.flags |= ISO15693_3_SYSINFO_FLAG_MEMORY;
        data->system_info.block_count = t->blocks;
        data->system_info.block_size = t->block_size;
        simple_array_init(data->block_data, length);
        memcpy(simple_array_get_data(data->block_data), raw, length);
        simple_array_init(data->block_security, t->blocks);
        memcpy(simple_array_get_data(data->block_security), t->v_security,
            t->v_security_count <= t->blocks ? t->v_security_count : 0);
    }
}
void flipper_nfc_v_to_slix(SlixData *data, const board_nfc_tag_t *t)
{
    data->system_info.protection.pointer = t->slix_pointer;
    data->system_info.protection.condition = t->slix_condition;
    data->system_info.lock_bits.eas = t->slix_lock_eas;
    data->system_info.lock_bits.ppl = t->slix_lock_ppl;
    data->privacy = t->slix_privacy;
    data->capabilities = t->slix_accept_all ? SlixCapabilitiesAcceptAllPasswords : SlixCapabilitiesDefault;
    memcpy(data->signature, t->signature, 32);
    for (unsigned i = 0; i < 5; i++) {
        if (t->slix_password_mask & (1u << i)) {
            data->passwords[i] = t->slix_passwords[i];
        }
    }
}
void flipper_nfc_v_from_slix(board_nfc_tag_t *t, const SlixData *data)
{
    t->slix_identified = true;
    t->slix_type = slix_get_type(data);
    t->slix_pointer = data->system_info.protection.pointer;
    t->slix_condition = data->system_info.protection.condition;
    t->slix_lock_eas = data->system_info.lock_bits.eas;
    t->slix_lock_ppl = data->system_info.lock_bits.ppl;
    t->slix_privacy = data->privacy;
    t->slix_accept_all = data->capabilities == SlixCapabilitiesAcceptAllPasswords;
    memcpy(t->signature, data->signature, 32);
    memcpy(t->slix_passwords, data->passwords, sizeof t->slix_passwords);
}
