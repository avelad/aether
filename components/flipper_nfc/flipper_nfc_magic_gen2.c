/* Authenticated CUID cloning; ordinary restore never enters this path.
 * ACL decisions use the native Classic model. Every copied block is verified,
 * and sector 0's keys change after its UID so restrictive source ACLs cannot
 * prevent the UID update. */
#include "flipper_nfc_magic.h"
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const flipper_magic_classic_io_t *io;
    const board_nfc_tag_t *expected;
    MfClassicData *current;
} Clone;
static bool action(Clone *c, flipper_magic_classic_action_t op, unsigned block, int key, uint8_t bytes[16])
{
    if (key < 0 || (c->io->stop && *c->io->stop)) {
        return false;
    }
    unsigned trailer = nfc_classic_first(nfc_classic_sector(block)) +
                       nfc_classic_sector_blocks(nfc_classic_sector(block)) - 1;
    return c->io->transaction(c->io->context, op, block, key != 0,
        c->current->block[trailer].data + (key ? 10 : 0), bytes, c->expected);
}
static bool allowed(MfClassicData *data, unsigned block, unsigned key, MfClassicAction action)
{
    if (!block && action == MfClassicActionDataWrite) {
        /* Gen2 removes the manufacturer's block-0 protection. The ACL group
         * itself is still group 0; block 4 selects that same group in the helper. */
        return mf_classic_is_allowed_access_data_block(
            (MfClassicSectorTrailer *)&data->block[3], 4, key, action);
    }
    return mf_classic_is_allowed_access(data, block, key, action);
}
static bool usable(MfClassicData *m, unsigned block, unsigned key)
{
    unsigned trailer = nfc_classic_first(nfc_classic_sector(block)) +
                       nfc_classic_sector_blocks(nfc_classic_sector(block)) - 1;
    return !key || (!allowed(m, trailer, 0, MfClassicActionKeyBRead) &&
                       !allowed(m, trailer, 1, MfClassicActionKeyBRead));
}
static int key_for(MfClassicData *m, unsigned block, MfClassicAction action)
{
    for (unsigned key = 0; key < 2; key++) {
        if (usable(m, block, key) && allowed(m, block, key, action)) {
            return key;
        }
    }
    return -1;
}
static int trailer_key(MfClassicData *m, unsigned block)
{
    for (unsigned key = 0; key < 2; key++) {
        if (usable(m, block, key) && allowed(m, block, key, MfClassicActionKeyAWrite) &&
            allowed(m, block, key, MfClassicActionACWrite) &&
            allowed(m, block, key, MfClassicActionKeyBWrite)) {
            return key;
        }
    }
    return -1;
}
static bool copy_data(
    Clone *c, unsigned block, const uint8_t *source, bool uid, const board_nfc_tag_t *identity)
{
    uint8_t bytes[16];
    memcpy(bytes, source, 16);
    if (!action(c, FLIPPER_MAGIC_WRITE, block, key_for(c->current, block, MfClassicActionDataWrite), bytes)) {
        return false;
    }
    if (uid) {
        c->expected = identity;
    }
    if (!action(c, FLIPPER_MAGIC_READ, block, key_for(c->current, block, MfClassicActionDataRead), bytes) ||
        memcmp(bytes, source, 16) != 0) {
        return false;
    }
    if (c->io->verified) {
        (*c->io->verified)++;
    }
    return true;
}
static bool copy_trailer(Clone *c, unsigned block, const uint8_t source[16])
{
    uint8_t bytes[16];
    memcpy(bytes, source, 16);
    if (!action(c, FLIPPER_MAGIC_WRITE, block, trailer_key(c->current, block), bytes)) {
        return false;
    }
    memcpy(c->current->block[block].data, source, 16);
    if (!action(c, FLIPPER_MAGIC_AUTH, block, 0, bytes) ||
        !action(c, FLIPPER_MAGIC_READ, block, key_for(c->current, block, MfClassicActionACRead), bytes) ||
        memcmp(bytes + 6, source + 6, 4) != 0) {
        return false;
    }
    int reader = key_for(c->current, block, MfClassicActionKeyBRead);
    if (reader >= 0) {
        if (!action(c, FLIPPER_MAGIC_READ, block, reader, bytes) || memcmp(bytes + 10, source + 10, 6) != 0) {
            return false;
        }
    } else if (!action(c, FLIPPER_MAGIC_AUTH, block, 1, bytes)) {
        return false;
    }
    if (c->io->verified) {
        (*c->io->verified)++;
    }
    return true;
}
bool flipper_magic_clone_gen2(const flipper_magic_classic_io_t *io, const board_nfc_tag_t *source,
    const uint8_t *source_data, size_t length, const board_nfc_tag_t *target, const uint8_t *target_data)
{
    if (!io || !io->transaction || !target || !target_data ||
        !flipper_magic_source_valid(source, source_data, length) || source->type != BOARD_NFC_T_CLASSIC ||
        target->type != BOARD_NFC_T_CLASSIC || target->blocks != source->blocks ||
        target->uid_len != source->uid_len) {
        return false;
    }
    if (io->verified) {
        *io->verified = 0;
    }
    if (io->total) {
        *io->total = source->blocks;
    }
    unsigned sectors = nfc_classic_sectors(source->blocks);
    uint64_t mask = (UINT64_C(1) << sectors) - 1;
    if ((target->key_a_mask & mask) != mask || (target->key_b_mask & mask) != mask) {
        return false;
    }
    MfClassicData *model = calloc(1, sizeof *model);
    if (!model) {
        return false;
    }
    memcpy(model->block, target_data, length);
    bool reset[40] = {0}, ok = true;
    Clone c = {.io = io, .expected = target, .current = model};
    /* Preflight the whole target before the first write. */
    for (unsigned sector = 0; ok && sector < sectors; sector++) {
        unsigned first = nfc_classic_first(sector);
        unsigned end = first + nfc_classic_sector_blocks(sector) - 1;
        if (!nfc_classic_valid(target->valid_blocks, end) || !nfc_classic_acl_valid(target_data + end * 16)) {
            ok = false;
            break;
        }
        bool writable = trailer_key(model, end) >= 0;
        for (unsigned b = first; b < end; b++) {
            if (key_for(model, b, MfClassicActionDataWrite) < 0) {
                writable = false;
            }
        }
        if (!writable) {
            if (key_for(model, end, MfClassicActionACWrite) < 0) {
                ok = false;
                break;
            }
            reset[sector] = true;
        }
    }
    for (unsigned sector = 0; ok && sector < sectors; sector++) {
        if (reset[sector]) {
            unsigned end = nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1;
            uint8_t bytes[16];
            memcpy(bytes, model->block[end].data, 16);
            bytes[6] = 0xff;
            bytes[7] = 7;
            bytes[8] = 0x80;
            ok = action(&c, FLIPPER_MAGIC_WRITE, end, key_for(model, end, MfClassicActionACWrite), bytes);
            if (ok) {
                memcpy(model->block[end].data, bytes, 16);
                ok = action(&c, FLIPPER_MAGIC_READ, end, key_for(model, end, MfClassicActionACRead), bytes) &&
                     !memcmp(bytes + 6, model->block[end].data + 6, 4);
            }
        }
    }
    for (unsigned b = 1; ok && b < source->blocks; b++) {
        if (!mf_classic_is_sector_trailer(b)) {
            ok = copy_data(&c, b, source_data + b * 16, false, source);
        }
    }
    for (unsigned sector = 1; ok && sector < sectors; sector++) {
        unsigned b = nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1;
        ok = copy_trailer(&c, b, source_data + b * 16);
    }
    if (ok) {
        ok = copy_data(&c, 0, source_data, true, source);
    }
    if (ok) {
        ok = copy_trailer(&c, 3, source_data + 48);
    }
    free(model);
    return ok;
}
