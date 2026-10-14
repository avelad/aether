#pragma once
#include "lvgl.h"
#include <stdbool.h>
bool settings_usb_supported(void);
const char *settings_usb_eth_state(void);
const char *settings_usb_eth_note(void);
const char *settings_usb_eth_off_note(void);
void settings_usb_create(lv_obj_t *root);
