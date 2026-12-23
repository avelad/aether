/* LoRaWAN frames: lw_frame.h. Layouts from LoRaWAN L2 1.0.4 (TS001) and 1.1,
 * the address prefixes from the NetID types of TS002. */
#include "lw_frame.h"

#include <string.h>

/* {id, length going down, length going up, names}; -1: not sent that way. */
static const struct {
    uint8_t cid;
    int8_t down, up;
    const char *down_name, *up_name;
} CMDS[] = {
    {0x01, 1, 1, "ResetConf", "ResetInd"},
    {0x02, 2, 0, "LinkCheckAns", "LinkCheckReq"},
    {0x03, 4, 1, "LinkADRReq", "LinkADRAns"},
    {0x04, 1, 0, "DutyCycleReq", "DutyCycleAns"},
    {0x05, 4, 1, "RXParamSetupReq", "RXParamSetupAns"},
    {0x06, 0, 2, "DevStatusReq", "DevStatusAns"},
    {0x07, 5, 1, "NewChannelReq", "NewChannelAns"},
    {0x08, 1, 0, "RXTimingSetupReq", "RXTimingSetupAns"},
    {0x09, 1, 0, "TxParamSetupReq", "TxParamSetupAns"},
    {0x0A, 4, 1, "DlChannelReq", "DlChannelAns"},
    {0x0B, 1, 1, "RekeyConf", "RekeyInd"},
    {0x0C, 1, 0, "ADRParamSetupReq", "ADRParamSetupAns"},
    {0x0D, 5, 0, "DeviceTimeAns", "DeviceTimeReq"},
    {0x0E, 2, -1, "ForceRejoinReq", NULL},
    {0x0F, 1, 1, "RejoinParamSetupReq", "RejoinParamSetupAns"},
    {0x10, 0, 1, "PingSlotInfoAns", "PingSlotInfoReq"},
    {0x11, 4, 1, "PingSlotChannelReq", "PingSlotChannelAns"},
    {0x13, 3, 1, "BeaconFreqReq", "BeaconFreqAns"},
    {0x20, 1, 1, "DeviceModeConf", "DeviceModeInd"},
};

static int cmd_len(uint8_t cid, bool up)
{
    for (size_t i = 0; i < sizeof CMDS / sizeof CMDS[0]; i++) {
        if (CMDS[i].cid == cid) {
            return up ? CMDS[i].up : CMDS[i].down;
        }
    }
    return -1;
}

const char *lw_cmd_name(uint8_t cid, bool up)
{
    for (size_t i = 0; i < sizeof CMDS / sizeof CMDS[0]; i++) {
        if (CMDS[i].cid == cid) {
            return up ? CMDS[i].up_name : CMDS[i].down_name;
        }
    }
    return NULL;
}

static void commands(const uint8_t *b, size_t n, lw_frame_t *f)
{
    size_t i = 0;
    while (i < n) {
        const int len = cmd_len(b[i], f->up);
        /* An unknown one says nothing of its length: the rest is lost. */
        if (len < 0 || i + 1u + (size_t)len > n || f->cmd_count == LW_CMDS_MAX) {
            f->cmds_rest = true;
            return;
        }
        lw_cmd_t *c = &f->cmd[f->cmd_count++];
        c->cid = b[i];
        c->len = (uint8_t)len;
        memcpy(c->p, b + i + 1, (size_t)len);
        i += 1u + (size_t)len;
    }
}

/* EUIs travel least significant byte first. */
static void eui(uint8_t out[8], const uint8_t *b)
{
    for (int i = 0; i < 8; i++) {
        out[i] = b[7 - i];
    }
}

static uint16_t le16(const uint8_t *b)
{
    return (uint16_t)(b[0] | b[1] << 8);
}

/* MHDR, then DevAddr 4, FCtrl 1, FCnt 2, FOpts 0-15, FPort and payload when
 * there is one, MIC 4. */
static bool data_frame(const uint8_t *b, size_t len, lw_frame_t *f)
{
    if (len < 12) {
        return false;
    }
    const uint8_t ctrl = b[5];
    const size_t opts = ctrl & 0x0Fu;
    f->data = true;
    f->addr = (uint32_t)b[1] | (uint32_t)b[2] << 8 | (uint32_t)b[3] << 16 | (uint32_t)b[4] << 24;
    f->adr = ctrl & 0x80u;
    f->ack = ctrl & 0x20u;
    f->more = !f->up && (ctrl & 0x10u);
    f->fcnt = le16(b + 6);
    if (8u + opts + 4u > len) {
        return false;
    }
    commands(b + 8, opts, f);
    const size_t rest = len - 12u - opts;
    if (rest) {
        f->port = b[8 + opts];
        f->payload_len = (uint8_t)(rest - 1u);
    }
    /* Bit 6 going down is reserved; commands come in the header or on port 0,
     * never both, and port 0 always has some; ports from 224 are reserved. */
    const bool reserved = !f->up && (ctrl & 0x40u);
    const bool both = f->port == 0 && (opts || !f->payload_len);
    return !reserved && !both && f->port < 224;
}

bool lw_parse(const uint8_t *b, size_t len, bool down, lw_frame_t *f)
{
    memset(f, 0, sizeof *f);
    f->port = -1;
    f->up = !down;
    if (!len || len > LW_FRAME_MAX) {
        return false;
    }
    f->type = b[0] >> 5;
    bool ok = (b[0] & 0x1Fu) == 0; /* reserved bits, and the major version: R1 */
    switch ((lw_type_t)f->type) {
    case LW_DATA_UP:
    case LW_DATA_UP_CONFIRMED:
    case LW_DATA_DOWN:
    case LW_DATA_DOWN_CONFIRMED: {
        const bool type_down = f->type == LW_DATA_DOWN || f->type == LW_DATA_DOWN_CONFIRMED;
        ok = data_frame(b, len, f) && ok && type_down == down;
        break;
    }
    case LW_JOIN_REQUEST:
        ok = ok && len == 23 && !down;
        if (ok) {
            f->join = true;
            eui(f->join_eui, b + 1);
            eui(f->dev_eui, b + 9);
            f->nonce = le16(b + 17);
        }
        break;
    case LW_JOIN_ACCEPT: ok = ok && (len == 17 || len == 33) && down; break;
    case LW_REJOIN_REQUEST:
        /* Types 0 and 2 carry NetID and DevEUI, type 1 JoinEUI and DevEUI. */
        ok = ok && !down && ((len == 19 && (b[1] == 0 || b[1] == 2)) || (len == 24 && b[1] == 1));
        if (ok) {
            f->join = true;
            eui(f->dev_eui, b + (b[1] == 1 ? 10 : 5));
            f->nonce = le16(b + (b[1] == 1 ? 18 : 13));
        }
        break;
    case LW_PROPRIETARY:
    default: ok = false; break;
    }
    f->sound = ok;
    return true;
}

int lw_addr_prefix_bits(uint32_t addr)
{
    /* The type is as many ones as lead the address, then a zero; each type
     * gives its networks an id of so many bits. */
    static const uint8_t ID_BITS[8] = {6, 6, 9, 11, 12, 13, 15, 17};
    int type = 0;
    while (type < 8 && (addr & 0x80000000u >> type)) {
        type++;
    }
    return type == 8 ? 0 : type + 1 + ID_BITS[type];
}

static const struct {
    uint32_t prefix;
    const char *name;
} NETS[] = {
#include "lw_nets.inc"
};

lw_net_t lw_net(uint32_t addr, const char **name)
{
    *name = NULL;
    const int bits = lw_addr_prefix_bits(addr);
    if (!bits) {
        return LW_NET_UNKNOWN;
    }
    if (addr < 0x04000000u) {
        return LW_NET_PRIVATE;
    }
    const uint32_t prefix = addr & ~(0xFFFFFFFFu >> bits);
    for (size_t i = 0; i < sizeof NETS / sizeof NETS[0]; i++) {
        if (NETS[i].prefix == prefix) {
            *name = NETS[i].name;
            return LW_NET_NAMED;
        }
    }
    return LW_NET_UNKNOWN;
}

int lw_eu_sf(uint8_t dr, int *bw_khz)
{
    if (dr > 6) {
        return 0;
    }
    *bw_khz = dr == 6 ? 250 : 125;
    return dr == 6 ? 7 : 12 - dr;
}

uint32_t lw_interval_s(uint16_t fcnt_a, int64_t us_a, uint16_t fcnt_b, int64_t us_b)
{
    const uint16_t step = (uint16_t)(fcnt_b - fcnt_a);
    if (!step || step >= 0x8000u || us_b <= us_a) {
        return 0;
    }
    return (uint32_t)((us_b - us_a + step * 500000ll) / (step * 1000000ll));
}
