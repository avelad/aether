/*
 * calc_engine — expression evaluator for the Calculator app.
 *
 * Deliberately free of LVGL, ESP-IDF and hardware so it can be built and
 * tested on the host (test/host/test_calc_engine.c). The UI turns key presses
 * into an ASCII expression and hands it here; nothing about the display,
 * the keypad or the board leaks into this file.
 *
 * Expression grammar (ASCII, so it is printable and testable):
 *
 *   expr    := term (('+' | '-') term)*
 *   term    := root (('*' | '/') root)*
 *   root    := power ('#' power)*          a # b  ==  the a-th root of b
 *   power   := unary ('^' power)?          right associative
 *   unary   := '-'* postfix
 *   postfix := primary ('!' | '%')*        factorial, percent (x/100)
 *   primary := number | 'pi' | 'e' | '(' expr ')' | func '(' expr ')'
 *
 *   number  := digits ['.' digits] ['E' ['+'|'-'] digits]
 *   func    := sin cos tan asin acos atan sinh cosh tanh asinh acosh atanh
 *              ln log sqrt cbrt exp abs
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CALC_OK,
    CALC_ERR_SYNTAX,    /* malformed input */
    CALC_ERR_DIV0,      /* division by zero */
    CALC_ERR_DOMAIN,    /* sqrt(-1), ln(0), acos(2), 0.5! … */
    CALC_ERR_RANGE,     /* result is not finite */
    CALC_ERR_DEPTH,     /* parentheses nested past the limit */
} calc_err_t;

/* Angle unit for the trig functions and their inverses. */
typedef enum {
    CALC_DEG,
    CALC_RAD,
    CALC_GRAD,
} calc_angle_t;

/* Evaluate expr. On CALC_OK, *out holds the result; otherwise *out is
 * untouched. Safe on NULL/empty input (returns CALC_ERR_SYNTAX). */
calc_err_t calc_eval(const char *expr, calc_angle_t angle, double *out);

/* Format v for the display: up to CALC_SIG_DIGITS significant digits, trailing
 * zeros stripped, switching to exponent form when the magnitude needs it.
 * `dec` is the decimal separator to emit ('.' or ',') — the Calculator follows
 * the UI language, so this is a parameter rather than a constant. */
void calc_format(double v, char *buf, size_t n, char dec);

#define CALC_SIG_DIGITS 12

/* Localized one-line message for an error, in the given language index
 * (os_lang_t values; out of range falls back to English). */
const char *calc_error_text(calc_err_t e, int lang);

#ifdef __cplusplus
}
#endif
