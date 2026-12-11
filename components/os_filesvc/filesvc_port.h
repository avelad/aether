/* Where the file service's bytes come from and go: UART0 on the device
 * (filesvc_uart.c), a pseudo-terminal in the simulator (sim/filesvc_sim.c). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    /* Up to `cap` bytes, waiting at most `timeout_ms`; returns how many. */
    int (*read)(uint8_t *buf, size_t cap, int timeout_ms);
    /* One whole frame, written so that no log line can land inside it. */
    void (*write)(const uint8_t *buf, size_t n);
    /* Once everything written has left, switch to `baud`. NULL for a port
     * with no line rate (USB); false for a rate it cannot make. */
    bool (*set_baud)(uint32_t baud);
} filesvc_port_t;

/* The port, or NULL when there is none to listen on. */
const filesvc_port_t *filesvc_port(void);
