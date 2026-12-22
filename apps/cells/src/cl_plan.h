/* Who a network code belongs to. */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* The operator's name, or its code ("214-07") when it is not in the table. */
void cl_operator(uint16_t mcc, uint16_t mnc, uint8_t digits, char *out, size_t cap);
/* The code, whatever the name. */
void cl_network(uint16_t mcc, uint16_t mnc, uint8_t digits, char *out, size_t cap);
