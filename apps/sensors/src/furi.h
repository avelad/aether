/*
 * The Furi names the vendored decoders use (libraries/flipper-weather-station
 * and libraries/flipper-subghz's blocks), for an app: no threads, records or
 * logs. Their asserts guard their own pointers and must not abort the
 * firmware (AGENTS.md, vendored code), so they compile to nothing.
 */
#pragma once

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define furi_assert(x) ((void)0)
#define furi_check(x)  ((void)0)
#define UNUSED(x)      (void)(x)
#define COUNT_OF(a)    (sizeof(a) / sizeof((a)[0]))

#define FURI_LOG_E(tag, ...) ((void)(tag))
#define FURI_LOG_W(tag, ...) ((void)(tag))
#define FURI_LOG_I(tag, ...) ((void)(tag))
#define FURI_LOG_D(tag, ...) ((void)(tag))

typedef struct FuriString FuriString;

FuriString *furi_string_alloc(void);
void furi_string_free(FuriString *s);
void furi_string_reset(FuriString *s);
void furi_string_set(FuriString *s, const char *text);
void furi_string_cat(FuriString *s, const char *text);
int furi_string_printf(FuriString *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int furi_string_cat_printf(FuriString *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
const char *furi_string_get_cstr(const FuriString *s);
