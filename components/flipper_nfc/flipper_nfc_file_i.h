#pragma once
#include "flipper_nfc_file.h"
#include <furi.h>
#include <nfc/protocols/nfc_device_base_i.h>
#include <nfc/protocols/mf_desfire/mf_desfire.h>
bool flipper_nfc_file_pack(const NfcDeviceBase *model,const void *data,uint8_t **text,size_t *size);
MfDesfireData *flipper_nfc_file_desfire(const uint8_t *text,size_t size);
/* Definite-length BER tags used by ISO 7816 file metadata and EF.DIR. */
bool flipper_nfc_iso_tlv(const uint8_t **data,size_t *size,unsigned *tag,
                         const uint8_t **value,size_t *length);
