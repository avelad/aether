#include "calc_engine.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Strict C11 does not guarantee M_PI/M_E, and this file is built both by
 * ESP-IDF and by the host test with -std=c11. Own them. */
#define CALC_PI 3.14159265358979323846
#define CALC_E  2.71828182845904523536

#define MAX_DEPTH 32   /* parenthesis nesting; also bounds the C stack */

typedef struct {
    const char *p;
    calc_angle_t angle;
    calc_err_t err;
    int depth;
} P;

static double parse_expr(P *s);

static void fail(P *s, calc_err_t e)
{
    if (s->err == CALC_OK) {
        s->err = e;   /* keep the first, most specific error */
    }
}

static void skip(P *s)
{
    while (*s->p == ' ') {
        s->p++;
    }
}

/* --- angle conversion ------------------------------------------------- */

static double to_rad(const P *s, double v)
{
    if (s->angle == CALC_DEG) {
        return v * CALC_PI / 180.0;
    }
    if (s->angle == CALC_GRAD) {
        return v * CALC_PI / 200.0;
    }
    return v;
}

static double from_rad(const P *s, double v)
{
    if (s->angle == CALC_DEG) {
        return v * 180.0 / CALC_PI;
    }
    if (s->angle == CALC_GRAD) {
        return v * 200.0 / CALC_PI;
    }
    return v;
}

/* --- functions -------------------------------------------------------- */

/* Longest-first: "asin" must be tried before "a", "sinh" before "sin", and
 * "exp" before the bare constant e. */
static const char *const FN[] = {
    "asinh",
    "acosh",
    "atanh",
    "asin",
    "acos",
    "atan",
    "sinh",
    "cosh",
    "tanh",
    "sin",
    "cos",
    "tan",
    "sqrt",
    "cbrt",
    "log",
    "ln",
    "exp",
    "abs",
};
#define FN_COUNT ((int)(sizeof(FN) / sizeof(FN[0])))

static double apply_fn(P *s, int i, double v)
{
    switch (i) {
    case 0:
        return asinh(v);
    case 1:
        if (v < 1.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return acosh(v);
    case 2:
        if (v <= -1.0 || v >= 1.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return atanh(v);
    case 3:
        if (v < -1.0 || v > 1.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return from_rad(s, asin(v));
    case 4:
        if (v < -1.0 || v > 1.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return from_rad(s, acos(v));
    case 5:
        return from_rad(s, atan(v));
    case 6:
        return sinh(v);
    case 7:
        return cosh(v);
    case 8:
        return tanh(v);
    case 9:
        return sin(to_rad(s, v));
    case 10:
        return cos(to_rad(s, v));
    case 11:
        return tan(to_rad(s, v));
    case 12:
        if (v < 0.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return sqrt(v);
    case 13:
        return cbrt(v);
    case 14:
        if (v <= 0.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return log10(v);
    case 15:
        if (v <= 0.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return log(v);
    case 16:
        return exp(v);
    default:
        return fabs(v);
    }
}

/* --- grammar ---------------------------------------------------------- */

static double parse_paren(P *s)
{
    if (++s->depth > MAX_DEPTH) {
        fail(s, CALC_ERR_DEPTH);
        return 0;
    }
    s->p++;                              /* '(' */
    double v = parse_expr(s);
    skip(s);
    if (*s->p != ')') {
        fail(s, CALC_ERR_SYNTAX);
        return 0;
    }
    s->p++;
    s->depth--;
    return v;
}

static double parse_primary(P *s)
{
    skip(s);
    if (*s->p == '(') {
        return parse_paren(s);
    }

    for (int i = 0; i < FN_COUNT; i++) {
        size_t n = strlen(FN[i]);
        if (strncmp(s->p, FN[i], n) != 0) {
            continue;
        }
        s->p += n;
        skip(s);
        if (*s->p != '(') {
            fail(s, CALC_ERR_SYNTAX);
            return 0;
        }
        return apply_fn(s, i, parse_paren(s));
    }

    if (strncmp(s->p, "pi", 2) == 0) {
        s->p += 2;
        return CALC_PI;
    }
    if (*s->p == 'e' && !isalpha((unsigned char)s->p[1])) {
        s->p++;
        return CALC_E;
    }

    if (isdigit((unsigned char)*s->p) || *s->p == '.') {
        /* The leading digit/dot keeps strtod off "inf" and "nan", but NOT off
         * hex — "0x10" starts with a digit and strtod would happily read 16.
         * The keypad cannot produce it; a malformed expression could. */
        if (s->p[0] == '0' && (s->p[1] == 'x' || s->p[1] == 'X')) {
            fail(s, CALC_ERR_SYNTAX);
            return 0;
        }
        char *end;
        double v = strtod(s->p, &end);
        if (end == s->p) {
            fail(s, CALC_ERR_SYNTAX);
            return 0;
        }
        s->p = end;
        return v;
    }

    fail(s, CALC_ERR_SYNTAX);
    return 0;
}

static double factorial(P *s, double v)
{
    if (v < 0.0 || v != floor(v)) {
        fail(s, CALC_ERR_DOMAIN);
        return 0;
    }
    if (v > 170.0) {
        fail(s, CALC_ERR_RANGE);
        return 0;
    }   /* 171! overflows double */
    double r = 1.0;
    for (int i = 2; i <= (int)v; i++) {
        r *= i;
    }
    return r;
}

static double parse_postfix(P *s)
{
    double v = parse_primary(s);
    for (;;) {
        skip(s);
        if (*s->p == '!') {
            s->p++;
            v = factorial(s, v);
        } else if (*s->p == '%') {
            s->p++;
            v /= 100.0;
        } else {
            return v;
        }
    }
}

static double parse_unary(P *s)
{
    skip(s);
    if (*s->p == '-') {
        s->p++;
        return -parse_unary(s);
    }
    if (*s->p == '+') {
        s->p++;
        return parse_unary(s);
    }
    return parse_postfix(s);
}

static double parse_power(P *s)
{
    double base = parse_unary(s);
    skip(s);
    if (*s->p != '^') {
        return base;
    }
    s->p++;
    double e = parse_power(s);            /* right associative: 2^3^2 == 2^9 */
    if (base < 0.0 && e != floor(e)) {
        fail(s, CALC_ERR_DOMAIN);
        return 0;
    }
    if (base == 0.0 && e < 0.0) {
        fail(s, CALC_ERR_DIV0);
        return 0;
    }
    return pow(base, e);
}

/* a # b — the a-th root of b, i.e. the keypad's y√x. */
static double nth_root(P *s, double a, double b)
{
    if (a == 0.0) {
        fail(s, CALC_ERR_DIV0);
        return 0;
    }
    if (b < 0.0) {
        /* Real only for an odd integer degree: the cube root of -8 is -2, but
         * the square root of -8 is not a real number. */
        if (a != floor(a) || fmod(a, 2.0) == 0.0) {
            fail(s, CALC_ERR_DOMAIN);
            return 0;
        }
        return -pow(-b, 1.0 / a);
    }
    return pow(b, 1.0 / a);
}

static double parse_root(P *s)
{
    double v = parse_power(s);
    for (;;) {
        skip(s);
        if (*s->p != '#') {
            return v;
        }
        s->p++;
        v = nth_root(s, v, parse_power(s));
    }
}

static double parse_term(P *s)
{
    double v = parse_root(s);
    for (;;) {
        skip(s);
        char c = *s->p;
        if (c != '*' && c != '/') {
            return v;
        }
        s->p++;
        double r = parse_root(s);
        if (c == '*') {
            v *= r;
            continue;
        }
        if (r == 0.0) {
            fail(s, CALC_ERR_DIV0);
            return 0;
        }
        v /= r;
    }
}

static double parse_expr(P *s)
{
    double v = parse_term(s);
    for (;;) {
        skip(s);
        char c = *s->p;
        if (c != '+' && c != '-') {
            return v;
        }
        s->p++;
        double r = parse_term(s);
        v = (c == '+') ? v + r : v - r;
    }
}

calc_err_t calc_eval(const char *expr, calc_angle_t angle, double *out)
{
    if (!expr || !out) {
        return CALC_ERR_SYNTAX;
    }

    P s = {.p = expr, .angle = angle, .err = CALC_OK, .depth = 0};
    skip(&s);
    if (*s.p == '\0') {
        return CALC_ERR_SYNTAX;
    }

    double v = parse_expr(&s);
    skip(&s);
    if (s.err != CALC_OK) {
        return s.err;
    }
    if (*s.p != '\0') {
        return CALC_ERR_SYNTAX;     /* trailing garbage */
    }
    if (!isfinite(v)) {
        return CALC_ERR_RANGE;
    }

    *out = v;
    return CALC_OK;
}

/* --- display ---------------------------------------------------------- */

void calc_format(double v, char *buf, size_t n, char dec)
{
    if (!buf || n == 0) {
        return;
    }
    if (!isfinite(v)) {
        snprintf(buf, n, "Error");
        return;
    }
    if (v == 0.0) {
        v = fabs(v);            /* never show "-0" */
    }

    /* %g already drops trailing zeros and picks exponent form when the
     * magnitude needs it, which is what turns 0.1+0.2 back into "0.3". */
    snprintf(buf, n, "%.*g", CALC_SIG_DIGITS, v);

    if (dec != '.') {
        for (char *q = buf; *q; q++) {
            if (*q == '.') {
                *q = dec;
                break;
            }
        }
    }
}

/* --- errors ----------------------------------------------------------- */

#include "os_i18n.h"
#include "calc_engine_i18n_E.inc"

static const int ERROR_IDS[] = {
    [CALC_ERR_SYNTAX] = E_CALC_ERR_SYNTAX,
    [CALC_ERR_DIV0] = E_CALC_ERR_DIV0,
    [CALC_ERR_DOMAIN] = E_CALC_ERR_DOMAIN,
    [CALC_ERR_RANGE] = E_CALC_ERR_RANGE,
    [CALC_ERR_DEPTH] = E_CALC_ERR_DEPTH,
};

const char *calc_error_text(calc_err_t e, int lang)
{
    if (e == CALC_OK) {
        return "";
    }
    if (e < 0 || e > CALC_ERR_DEPTH) {
        e = CALC_ERR_SYNTAX;
    }
    if (lang < 0 || lang >= OS_LANG_COUNT) {
        lang = OS_LANG_EN;
    }
    const int id = ERROR_IDS[e];
    const char *s = E_STR[lang][id];
    return s ? s : E_STR[OS_LANG_EN][id];
}
