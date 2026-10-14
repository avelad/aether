/* SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from Xinyuan-LilyGO/lilygobox-espidf, LILYGO_L,
 * 384a4e6905b2d769bb92cf7eee45ac667b207211 (2026-10-14).
 * Hardware topology, configuration selection and teardown follow that source.
 */
#pragma once

#include "iot_usbh_cdc.h"
#include "iot_usbh_ecm.h"

namespace aether::usb_ethernet::internal {

esp_err_t InstallCdc(const usbh_cdc_driver_config_t* config);

esp_err_t EnableDeviceEvents(const iot_eth_driver_t* driver);

void CancelDeviceEvents();

esp_err_t CloseEcmPort(const iot_eth_driver_t* driver);

void ResetTransport();
bool DevicePresent();

void EnableEcmPromiscuousMode(bool enabled);

}
