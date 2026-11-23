/* Host test for the calculator engine: no hardware, no ESP-IDF, no LVGL.
 * Build+run with test/host/run.sh. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "calc_engine.h"

static int fails;
#define CHECK(cond, msg)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)

/* Evaluates to a value close to want. */
static void eq(const char *expr, double want, calc_angle_t a, const char *msg)
{
    double got = 0;
    calc_err_t e = calc_eval(expr, a, &got);
    if (e != CALC_OK) {
        printf("  FAIL: %s -> error %d\n", msg, (int)e);
        fails++;
        return;
    }
    if (fabs(got - want) > 1e-9 * (fabs(want) > 1 ? fabs(want) : 1)) {
        printf("  FAIL: %s -> %.12g, want %.12g\n", msg, got, want);
        fails++;
    }
}

/* Fails with exactly this error. */
static void err(const char *expr, calc_err_t want, const char *msg)
{
    double got = 0;
    calc_err_t e = calc_eval(expr, CALC_RAD, &got);
    if (e != want) {
        printf("  FAIL: %s -> error %d, want %d\n", msg, (int)e, (int)want);
        fails++;
    }
}

static void fmt(double v, char dec, const char *want, const char *msg)
{
    char buf[64];
    calc_format(v, buf, sizeof buf, dec);
    if (strcmp(buf, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, buf, want);
        fails++;
    }
}

static void test_precedence(void)
{
    printf("precedence and associativity\n");
    eq("2+3*4", 14, CALC_RAD, "* binds tighter than +");
    eq("(2+3)*4", 20, CALC_RAD, "parentheses override");
    eq("10-2-3", 5, CALC_RAD, "- is left associative");
    eq("100/10/2", 5, CALC_RAD, "/ is left associative");
    eq("2^3^2", 512, CALC_RAD, "^ is right associative (2^9, not 8^2)");
    eq("2*3^2", 18, CALC_RAD, "^ binds tighter than *");
    eq("-3+5", 2, CALC_RAD, "leading unary minus");
    eq("2--3", 5, CALC_RAD, "minus then unary minus");
    /* Deliberate: the keypad's +/- applies to the entered number, so the base
     * is already negative when ^ sees it. (-2)^2, not -(2^2). */
    eq("-2^2", 4, CALC_RAD, "unary minus binds into the power base");
}

static void test_functions(void)
{
    printf("functions and constants\n");
    eq("sqrt(16)", 4, CALC_RAD, "sqrt");
    eq("cbrt(27)", 3, CALC_RAD, "cbrt");
    eq("log(100)", 2, CALC_RAD, "log is base 10");
    eq("ln(e)", 1, CALC_RAD, "ln(e)");
    eq("exp(0)", 1, CALC_RAD, "exp(0)");
    eq("abs(-7)", 7, CALC_RAD, "abs");
    eq("pi", 3.14159265358979, CALC_RAD, "pi");
    eq("2*pi", 6.28318530717959, CALC_RAD, "constant in an expression");
    eq("sin(0)", 0, CALC_RAD, "sin(0)");
    eq("atan(1)", 0.785398163397448, CALC_RAD, "atan in radians");
    eq("sinh(0)", 0, CALC_RAD, "sinh");
    eq("acosh(1)", 0, CALC_RAD, "acosh");
    /* "exp" must win over the bare constant e, and "sinh" over "sin". */
    eq("exp(1)", 2.71828182845905, CALC_RAD, "exp parsed as a function, not e*xp");
    eq("sinh(1)", 1.1752011936438, CALC_RAD, "sinh parsed, not sin then h");
}

static void test_angles(void)
{
    printf("angle modes\n");
    eq("sin(90)", 1, CALC_DEG, "sin(90) in degrees");
    eq("sin(100)", 1, CALC_GRAD, "sin(100) in gradians");
    eq("cos(0)", 1, CALC_DEG, "cos(0)");
    eq("asin(1)", 90, CALC_DEG, "asin returns degrees");
    eq("asin(1)", 100, CALC_GRAD, "asin returns gradians");
    eq("atan(1)", 45, CALC_DEG, "atan returns degrees");
    /* Hyperbolics take a plain number, never an angle. */
    eq("tanh(0)", 0, CALC_DEG, "tanh ignores the angle mode");
}

static void test_postfix(void)
{
    printf("factorial and percent\n");
    eq("5!", 120, CALC_RAD, "5!");
    eq("0!", 1, CALC_RAD, "0!");
    eq("50%", 0.5, CALC_RAD, "percent divides by 100");
    eq("200*10%", 20, CALC_RAD, "percent inside a product");
    eq("3!+1", 7, CALC_RAD, "factorial binds tighter than +");
    err("(-1)!", CALC_ERR_DOMAIN, "factorial of a negative");
    err("0.5!", CALC_ERR_DOMAIN, "factorial of a non-integer");
    err("171!", CALC_ERR_RANGE, "171! overflows double");
    eq("170!", 7.25741561530799e306, CALC_RAD, "170! is the largest that fits");
}

static void test_roots(void)
{
    printf("y-th root (#)\n");
    eq("3#8", 2, CALC_RAD, "cube root of 8");
    eq("2#9", 3, CALC_RAD, "square root of 9");
    eq("3#-8", -2, CALC_RAD, "odd root of a negative is real");
    err("2#-4", CALC_ERR_DOMAIN, "even root of a negative is not real");
    err("0#5", CALC_ERR_DIV0, "zeroth root");
}

static void test_errors(void)
{
    printf("errors and malformed input\n");
    err("1/0", CALC_ERR_DIV0, "divide by zero");
    err("2/(3-3)", CALC_ERR_DIV0, "divide by a zero subexpression");
    err("0^-1", CALC_ERR_DIV0, "zero to a negative power");
    err("sqrt(-1)", CALC_ERR_DOMAIN, "sqrt of a negative");
    err("ln(0)", CALC_ERR_DOMAIN, "ln of zero");
    err("log(-5)", CALC_ERR_DOMAIN, "log of a negative");
    err("asin(2)", CALC_ERR_DOMAIN, "asin out of domain");
    err("(-8)^0.5", CALC_ERR_DOMAIN, "negative base, fractional exponent");
    err("", CALC_ERR_SYNTAX, "empty input");
    err("   ", CALC_ERR_SYNTAX, "blank input");
    err("2+", CALC_ERR_SYNTAX, "trailing operator");
    err("*2", CALC_ERR_SYNTAX, "leading operator");
    err("((2)", CALC_ERR_SYNTAX, "unclosed bracket");
    err("2)", CALC_ERR_SYNTAX, "unopened bracket");
    err("2 3", CALC_ERR_SYNTAX, "two numbers, no operator");
    err("sin", CALC_ERR_SYNTAX, "function with no argument");
    err("sin 1", CALC_ERR_SYNTAX, "function without brackets");
    err("1e999", CALC_ERR_RANGE, "literal overflows to infinity");

    double dummy = 0;
    CHECK(calc_eval(NULL, CALC_RAD, &dummy) == CALC_ERR_SYNTAX, "NULL expression");
    CHECK(calc_eval("1", CALC_RAD, NULL) == CALC_ERR_SYNTAX, "NULL output");

    /* Nesting past MAX_DEPTH must be refused, not smash the C stack. */
    char deep[256];
    int n = 40;
    for (int i = 0; i < n; i++) {
        deep[i] = '(';
    }
    deep[n] = '1';
    for (int i = 0; i < n; i++) {
        deep[n + 1 + i] = ')';
    }
    deep[2 * n + 1] = '\0';
    err(deep, CALC_ERR_DEPTH, "40 nested brackets");
}

static void test_numbers(void)
{
    printf("number literals\n");
    eq("1.5E3", 1500, CALC_RAD, "exponent literal");
    eq("1.5E-3", 0.0015, CALC_RAD, "negative exponent literal");
    eq(".5", 0.5, CALC_RAD, "leading dot");
    eq("007", 7, CALC_RAD, "leading zeros");
    /* strtod must not be handed a bare "inf"/"nan"/hex by the grammar. */
    err("inf", CALC_ERR_SYNTAX, "inf is not a literal");
    err("nan", CALC_ERR_SYNTAX, "nan is not a literal");
    err("0x10", CALC_ERR_SYNTAX, "hex is not a literal");
}

static void test_format(void)
{
    printf("display formatting\n");
    fmt(0.1 + 0.2, '.', "0.3", "float noise is rounded away");
    fmt(1.0 / 3.0, '.', "0.333333333333", "repeating decimal is truncated");
    fmt(2.0, '.', "2", "integers show no decimal point");
    fmt(-0.0, '.', "0", "negative zero shows as 0");
    fmt(-2.5, '.', "-2.5", "negative value");
    fmt(1234.5, ',', "1234,5", "comma separator for Spanish");
    fmt(0.1 + 0.2, ',', "0,3", "comma separator with rounding");
    fmt(1e20, '.', "1e+20", "large magnitude switches to exponent");
    fmt(INFINITY, '.', "Error", "infinity is not displayable");
    fmt(NAN, '.', "Error", "NaN is not displayable");

    /* A short buffer must truncate, not overrun. */
    char small[4];
    calc_format(123456.0, small, sizeof small, '.');
    CHECK(strlen(small) < sizeof small, "short buffer stays terminated");
}

static void test_errtext(void)
{
    printf("localized error text\n");
    CHECK(strcmp(calc_error_text(CALC_ERR_DIV0, 1), "No se puede dividir por cero") == 0,
        "Spanish divide-by-zero");
    CHECK(strlen(calc_error_text(CALC_ERR_DIV0, 3)) > 0, "German has text");
    CHECK(strlen(calc_error_text(CALC_ERR_DOMAIN, 99)) > 0, "out-of-range language falls back");
    CHECK(calc_error_text(CALC_OK, 0)[0] == '\0', "no text for success");
}

int main(void)
{
    test_precedence();
    test_functions();
    test_angles();
    test_postfix();
    test_roots();
    test_errors();
    test_numbers();
    test_format();
    test_errtext();

    if (fails) {
        printf("\n%d calculator test(s) failed.\n", fails);
        return 1;
    }
    printf("\nAll calculator engine tests passed.\n");
    return 0;
}
