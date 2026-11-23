/* Host test for the unit converter: no hardware, no ESP-IDF, no LVGL.
 *
 * Expected values are computed independently (from the factors in the spec,
 * cross-checked against reference sources), never against the engine's own
 * output -- a converter that agrees with itself proves nothing. Build+run with
 * test/host/run.sh. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "conv_engine.h"

static int fails;

/* Relative tolerance: these span 35 orders of magnitude, so absolute epsilon
 * is meaningless. */
static void near(conv_cat_t cat, int from, int to, double v, double want, const char *msg)
{
    double got = conv_apply(cat, from, to, v);
    double tol = fabs(want) * 1e-9 + 1e-12;
    if (fabs(got - want) > tol) {
        printf("  FAIL: %s -> %.12g, want %.12g\n", msg, got, want);
        fails++;
    }
}

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

/* Symbol index within a category, or -1. Lets the tests name units instead of
 * hard-coding indices that would silently rot if the tables were reordered. */
static int idx(conv_cat_t cat, const char *sym)
{
    for (int i = 0; i < conv_unit_count(cat); i++) {
        if (strcmp(conv_unit_symbol(cat, i), sym) == 0) {
            return i;
        }
    }
    return -1;
}

static void test_length(void)
{
    printf("length\n");
    conv_cat_t c = CONV_LENGTH;
    near(c, idx(c, "km"), idx(c, "m"), 1, 1000.0, "1 km = 1000 m");
    near(c, idx(c, "mi"), idx(c, "km"), 1, 1.609344, "1 mi = 1.609344 km");
    near(c, idx(c, "cm"), idx(c, "m"), 100, 1.0, "100 cm = 1 m");
    near(c, idx(c, "in"), idx(c, "cm"), 1, 2.54, "1 in = 2.54 cm");
    near(c, idx(c, "ft"), idx(c, "in"), 1, 12.0, "1 ft = 12 in");
    near(c, idx(c, "nmi"), idx(c, "m"), 1, 1852.0, "1 nmi = 1852 m");
    /* The extreme end, where float would have died. */
    near(c, idx(c, "ly"), idx(c, "km"), 1, 9460730472580.8, "1 ly in km");
    near(c, idx(c, "m"), idx(c, "m"), 42, 42.0, "same unit is identity");
}

static void test_mass(void)
{
    printf("mass\n");
    conv_cat_t c = CONV_MASS;
    near(c, idx(c, "kg"), idx(c, "lb"), 1, 2.2046226218487757, "1 kg in lb");
    near(c, idx(c, "lb"), idx(c, "oz"), 1, 16.0, "1 lb = 16 oz");
    near(c, idx(c, "t"), idx(c, "kg"), 1, 1000.0, "1 t = 1000 kg");
    near(c, idx(c, "g"), idx(c, "mg"), 1, 1000.0, "1 g = 1000 mg");
}

static void test_temperature(void)
{
    printf("temperature (offset, not a factor)\n");
    conv_cat_t c = CONV_TEMP;
    int C = idx(c,
            "\xC2\xB0"
            "C"),
        F = idx(c,
            "\xC2\xB0"
            "F"),
        K = idx(c, "K");
    near(c, C, F, 100, 212.0, "100 C = 212 F");
    near(c, C, F, 0, 32.0, "0 C = 32 F");
    near(c, F, C, 32, 0.0, "32 F = 0 C");
    near(c, F, C, 98.6, 37.0, "98.6 F = 37 C");
    near(c, C, K, 0, 273.15, "0 C = 273.15 K");
    near(c, K, C, 300, 26.85, "300 K = 26.85 C");
    near(c, C, F, -40, -40.0, "-40 is the same in both");
    near(c, K, F, 0, -459.67, "absolute zero in F");
}

static void test_data(void)
{
    printf("data (decimal vs binary)\n");
    conv_cat_t c = CONV_DATA;
    near(c, idx(c, "GB"), idx(c, "MB"), 1, 1000.0, "1 GB = 1000 MB (decimal)");
    near(c, idx(c, "GiB"), idx(c, "MiB"), 1, 1024.0, "1 GiB = 1024 MiB (binary)");
    /* The distinction that matters: a GiB is not a GB. */
    near(c, idx(c, "GiB"), idx(c, "GB"), 1, 1.073741824, "1 GiB = 1.0737 GB");
    near(c, idx(c, "B"), idx(c, "bit"), 1, 8.0, "1 byte = 8 bits");
}

static void test_volume(void)
{
    printf("volume (US vs Imperial)\n");
    conv_cat_t c = CONV_VOLUME;
    near(c, idx(c, "gal"), idx(c, "l"), 1, 3.785411784, "1 US gal in litres");
    near(c, idx(c, "gal UK"), idx(c, "l"), 1, 4.54609, "1 Imperial gal in litres");
    /* Confuse them and you are 20% out. */
    near(c, idx(c, "gal UK"), idx(c, "gal"), 1, 1.2009499255, "UK gal is 20% bigger");
    near(c, idx(c, "l"), idx(c, "ml"), 1, 1000.0, "1 l = 1000 ml");
}

static void test_fuel(void)
{
    printf("fuel economy (inverse)\n");
    conv_cat_t c = CONV_FUEL;
    int L100 = idx(c, "L/100km"), KML = idx(c, "km/L"), MPG = idx(c, "mpg");
    /* Halving L/100km doubles km/L -- the whole point of the special handling. */
    near(c, L100, KML, 5, 20.0, "5 L/100km = 20 km/L");
    near(c, L100, KML, 10, 10.0, "10 L/100km = 10 km/L");
    near(c, KML, L100, 20, 5.0, "20 km/L = 5 L/100km");
    near(c, L100, MPG, 5, 47.04291666666666, "5 L/100km in US mpg");
    /* Round trip through the inverse must come back. */
    double there = conv_apply(c, L100, MPG, 6.5);
    double back = conv_apply(c, MPG, L100, there);
    CHECK(fabs(back - 6.5) < 1e-9, "L/100km -> mpg -> L/100km round-trips");
}

static void test_misc(void)
{
    printf("speed, pressure, angle, energy, data-sanity\n");
    conv_cat_t s = CONV_SPEED;
    near(s, idx(s, "km/h"), idx(s, "m/s"), 3.6, 1.0, "3.6 km/h = 1 m/s");
    near(s, idx(s, "kn"), idx(s, "km/h"), 1, 1.852, "1 knot = 1.852 km/h");
    conv_cat_t p = CONV_PRESSURE;
    near(p, idx(p, "atm"), idx(p, "psi"), 1, 14.69594877551422, "1 atm in psi");
    near(p, idx(p, "bar"), idx(p, "Pa"), 1, 1e5, "1 bar = 100000 Pa");
    conv_cat_t a = CONV_ANGLE;
    near(a, idx(a, "rad"), idx(a, "\xC2\xB0"), 1, 57.29577951308232, "1 rad in degrees");
    near(a, idx(a, "\xC2\xB0"), idx(a, "rev"), 360, 1.0, "360 deg = 1 turn");
    conv_cat_t e = CONV_ENERGY;
    near(e, idx(e, "kWh"), idx(e, "J"), 1, 3.6e6, "1 kWh = 3.6 MJ");
    near(e, idx(e, "kcal"), idx(e, "cal"), 1, 1000.0, "1 kcal = 1000 cal");
}

static void test_bounds(void)
{
    printf("bounds and formatting\n");
    CHECK(conv_apply(CONV_LENGTH, -1, 0, 5) == 0, "negative index yields 0");
    CHECK(conv_apply(CONV_LENGTH, 0, 999, 5) == 0, "out-of-range index yields 0");
    CHECK(conv_apply(CONV_CATEGORY_COUNT, 0, 0, 5) == 0, "bad category yields 0");
    CHECK(conv_unit_count(CONV_LENGTH) == 10, "length has ten units");
    CHECK(conv_unit_count((conv_cat_t)-1) == 0, "bad category counts 0");
    CHECK(strcmp(conv_unit_symbol(CONV_LENGTH, 3), "km") == 0, "km is index 3");
    CHECK(conv_unit_symbol(CONV_LENGTH, 99)[0] == '\0', "out-of-range symbol empty");

    char buf[32];
    conv_format(1234.5, buf, sizeof buf, ',');
    CHECK(strcmp(buf, "1234,5") == 0, "comma separator");
    conv_format(1000.0, buf, sizeof buf, '.');
    CHECK(strcmp(buf, "1000") == 0, "integers show no point");

    /* Every category resolves and every unit has a non-empty symbol. */
    int total = 0;
    for (int c = 0; c < conv_category_count(); c++) {
        for (int u = 0; u < conv_unit_count((conv_cat_t)c); u++) {
            CHECK(conv_unit_symbol((conv_cat_t)c, u)[0] != '\0', "symbol present");
            total++;
        }
    }
    printf("  (%d units across %d categories)\n", total, conv_category_count());
}

int main(void)
{
    test_length();
    test_mass();
    test_temperature();
    test_data();
    test_volume();
    test_fuel();
    test_misc();
    test_bounds();

    if (fails) {
        printf("\n%d converter test(s) failed.\n", fails);
        return 1;
    }
    printf("\nAll converter engine tests passed.\n");
    return 0;
}
