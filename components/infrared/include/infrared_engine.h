#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "infrared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IR_TIMINGS_MAX 4096
#define IR_NAME_MAX    64
typedef struct {
    char name[IR_NAME_MAX];
    bool raw;
    InfraredMessage message;
    uint32_t frequency;
    float duty_cycle;
    uint32_t *timings; /* Alternating mark/space durations, starting with a mark. */
    size_t count;
} ir_signal_t;
/* Owned signal outputs must be zero-initialized before first use. */

void ir_signal_clear(ir_signal_t *signal);
bool ir_signal_copy(ir_signal_t *out, const ir_signal_t *signal);
bool ir_signal_valid(const ir_signal_t *signal);
const char *ir_signal_protocol(const ir_signal_t *signal);
bool ir_decode_timings(const uint32_t *timings, size_t count, InfraredMessage *message);
/* Include upstream's minimum frame count (notably Sony SIRC). */
bool ir_encode_signal(const ir_signal_t *signal, uint32_t **timings, size_t *count);
/* ESP RMT word layout: duration0:15, level0:1, duration1:15, level1:1. */
size_t ir_rmt_word_count(const uint32_t *timings, size_t count);
bool ir_rmt_pack(const uint32_t *timings, size_t count, uint32_t *words, size_t capacity);

typedef struct ir_reader ir_reader_t;
ir_reader_t *ir_reader_open(const char *path);
/* 1: complete valid record, 0: EOF, -1: malformed record. Never crosses name blocks. */
int ir_reader_next(ir_reader_t *reader, ir_signal_t *signal);
void ir_reader_close(ir_reader_t *reader);
bool ir_file_save(const char *path, const ir_signal_t *signal, const char *name);
bool ir_assets_install(const char *directory);

#ifdef __cplusplus
}
#endif
