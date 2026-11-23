#pragma once
#include "board.h"

static inline bool nfc_read_mode_matches(
    board_nfc_read_mode_t mode, board_nfc_kind_t kind, board_nfc_type_t type)
{
    switch (mode) {
    case BOARD_NFC_READ_AUTO:
        return kind != BOARD_NFC_NONE;
    case BOARD_NFC_READ_CLASSIC:
        return kind == BOARD_NFC_A && type == BOARD_NFC_T_CLASSIC;
    case BOARD_NFC_READ_ULTRALIGHT:
        return kind == BOARD_NFC_A && type == BOARD_NFC_T_ULTRALIGHT;
    case BOARD_NFC_READ_DESFIRE:
        return kind == BOARD_NFC_A && type == BOARD_NFC_T_DESFIRE;
    case BOARD_NFC_READ_TYPE4A:
        return kind == BOARD_NFC_A && type == BOARD_NFC_T_TYPE4;
    case BOARD_NFC_READ_A:
        return kind == BOARD_NFC_A;
    case BOARD_NFC_READ_B:
        return kind == BOARD_NFC_B;
    case BOARD_NFC_READ_F:
        return kind == BOARD_NFC_F;
    case BOARD_NFC_READ_V:
        return kind == BOARD_NFC_V;
    case BOARD_NFC_READ_ST25TB:
        return kind == BOARD_NFC_ST25TB;
    default:
        return false;
    }
}
