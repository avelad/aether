# Chip-free NFC models, shared by firmware, simulator and file-format tests.
set(FLIPPER_NFC_LIB "${CMAKE_CURRENT_LIST_DIR}/../../libraries/flipper-nfc/lib")
set(FLIPPER_NFC_MODEL_SRCS)
foreach(model iso14443_3a iso14443_3b iso14443_4a iso14443_4b iso15693_3 slix felica st25tb mf_classic mf_ultralight mf_desfire)
    list(APPEND FLIPPER_NFC_MODEL_SRCS "${FLIPPER_NFC_LIB}/nfc/protocols/${model}/${model}.c")
endforeach()
list(APPEND FLIPPER_NFC_MODEL_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/flipper_nfc_v.c"
    "${FLIPPER_NFC_LIB}/nfc/protocols/slix/slix_i.c"
    "${FLIPPER_NFC_LIB}/nfc/protocols/iso15693_3/iso15693_3_i.c"
    "${FLIPPER_NFC_LIB}/nfc/protocols/iso14443_4a/iso14443_4a_i.c"
    "${FLIPPER_NFC_LIB}/nfc/protocols/felica/felica_i.c"
    "${FLIPPER_NFC_LIB}/nfc/protocols/mf_desfire/mf_desfire_i.c"
    "${FLIPPER_NFC_LIB}/toolbox/simple_array.c"
    "${FLIPPER_NFC_LIB}/toolbox/bit_buffer.c"
    "${FLIPPER_NFC_LIB}/bit_lib/bit_lib.c")
