#pragma once
#include <cstdint>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
struct usb_device_desc_t {
    uint16_t idVendor, idProduct;
    uint8_t bNumConfigurations;
};
struct usb_host_config_t {
    int intr_flags = 0;
    bool (*enum_filter_cb)(const usb_device_desc_t *, uint8_t *) = nullptr;
};
struct usb_host_lib_info_t {
    unsigned num_clients = 0;
};
esp_err_t usb_host_install(const usb_host_config_t *);
esp_err_t usb_host_uninstall();
esp_err_t usb_host_lib_handle_events(TickType_t, uint32_t *);
esp_err_t usb_host_lib_info(usb_host_lib_info_t *);
esp_err_t usb_host_device_free_all();
