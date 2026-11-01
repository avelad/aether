#pragma once
#include "flipper_nfc_file.h"
#include <furi.h>
#include <nfc/protocols/nfc_device_base_i.h>
bool flipper_nfc_file_pack(const NfcDeviceBase *model,const void *data,uint8_t **text,size_t *size);
