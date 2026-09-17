#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
void svc_scan_poll(uint32_t now_ms);
bool svc_scan_link_request(uint8_t op, const void *arg, size_t len);
