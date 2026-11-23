/* SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from Xinyuan-LilyGO/lilygobox-espidf (LILYGO_L).
 * Hardware topology, configuration selection and teardown follow that source.
 */
#pragma once

#include "esp_err.h"

namespace aether::usb_host_service
{

esp_err_t Acquire();

esp_err_t Release();
bool Idle();

} // namespace aether::usb_host_service
