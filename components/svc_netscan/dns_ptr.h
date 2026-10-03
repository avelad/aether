#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* IPv4 is supplied in dotted notation; DNS packets follow RFC 1035. */
size_t netscan_ptr_query(const char *ip, uint16_t id, uint8_t *packet, size_t capacity);
bool netscan_ptr_answer(const uint8_t *packet, size_t length, const char *ip,
                        uint16_t id, char *name, size_t capacity);
