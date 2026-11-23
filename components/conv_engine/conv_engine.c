#include "conv_engine.h"

#include <stdio.h>
#include <string.h>

/* A unit is a symbol and a factor to the category's base unit. The base unit is
 * simply the one whose factor is 1. Temperature and fuel do not fit this model
 * and set factor = 0 as a marker; they are handled by their own functions. */
typedef struct {
    const char *sym;
    double factor;
} unit_t;

/* Longitud — base: metre */
static const unit_t LENGTH[] = {
    {"mm", 0.001},
    {"cm", 0.01},
    {"m", 1},
    {"km", 1000},
    {"in", 0.0254},
    {"ft", 0.3048},
    {"yd", 0.9144},
    {"mi", 1609.344},
    {"nmi", 1852},
    {"ly", 9.4607304725808e15},
};

/* Masa — base: kilogram */
static const unit_t MASS[] = {
    {"mg", 1e-6},
    {"g", 0.001},
    {"kg", 1},
    {"t", 1000},
    {"oz", 0.028349523125},
    {"lb", 0.45359237},
    {"st", 6.35029318},
    {"ct", 0.0002},
};

/* Temperatura — order fixed: the temp functions index by this. */
static const unit_t TEMP[] = {
    {"\xC2\xB0"
     "C",
        0},
    {"\xC2\xB0"
     "F",
        0},
    {"K", 0},
};

/* Velocidad — base: m/s */
static const unit_t SPEED[] = {
    {"m/s", 1},
    {"km/h", 0.2777777777777778},
    {"mph", 0.44704},
    {"kn", 0.5144444444444445},
    {"ft/s", 0.3048},
    {"Mach", 340.29},
};

/* Área — base: m² */
static const unit_t AREA[] = {
    {"cm\xC2\xB2", 1e-4},
    {"m\xC2\xB2", 1},
    {"ha", 1e4},
    {"km\xC2\xB2", 1e6},
    {"in\xC2\xB2", 6.4516e-4},
    {"ft\xC2\xB2", 0.09290304},
    {"yd\xC2\xB2", 0.83612736},
    {"ac", 4046.8564224},
    {"mi\xC2\xB2", 2.589988110336e6},
};

/* Volumen — base: litre. US and Imperial both present. */
static const unit_t VOLUME[] = {
    {"ml", 0.001},
    {"cl", 0.01},
    {"l", 1},
    {"m\xC2\xB3", 1000},
    {"fl oz", 0.0295735295625},
    {"cup", 0.2365882365},
    {"pt", 0.473176473},
    {"qt", 0.946352946},
    {"gal", 3.785411784},
    {"gal UK", 4.54609},
};

/* Tiempo — base: second */
static const unit_t TIME[] = {
    {"ms", 0.001},
    {"s", 1},
    {"min", 60},
    {"h", 3600},
    {"d", 86400},
    {"wk", 604800},
    {"yr", 31557600},
};

/* Datos — base: byte. Decimal and binary both present. */
static const unit_t DATA[] = {
    {"bit", 0.125},
    {"B", 1},
    {"kB", 1e3},
    {"MB", 1e6},
    {"GB", 1e9},
    {"TB", 1e12},
    {"KiB", 1024},
    {"MiB", 1048576},
    {"GiB", 1073741824.0},
};

/* Energía — base: joule */
static const unit_t ENERGY[] = {
    {"J", 1},
    {"kJ", 1000},
    {"cal", 4.184},
    {"kcal", 4184},
    {"Wh", 3600},
    {"kWh", 3.6e6},
    {"BTU", 1055.05585262},
    {"eV", 1.602176634e-19},
};

/* Potencia — base: watt */
static const unit_t POWER[] = {
    {"W", 1},
    {"kW", 1000},
    {"CV", 735.49875},
    {"hp", 745.69987158},
    {"BTU/h", 0.29307107017},
};

/* Presión — base: pascal */
static const unit_t PRESSURE[] = {
    {"Pa", 1},
    {"hPa", 100},
    {"kPa", 1000},
    {"bar", 1e5},
    {"mbar", 100},
    {"atm", 101325},
    {"psi", 6894.757293168},
    {"mmHg", 133.322387415},
};

/* Fuerza — base: newton */
static const unit_t FORCE[] = {
    {"N", 1},
    {"kN", 1000},
    {"dyn", 1e-5},
    {"kgf", 9.80665},
    {"lbf", 4.4482216153},
};

/* Ángulo — base: degree */
static const unit_t ANGLE[] = {
    {"\xC2\xB0", 1},
    {"rad", 57.29577951308232},
    {"grad", 0.9},
    {"\xE2\x80\xB2", 0.016666666666666666},
    {"\xE2\x80\xB3", 0.0002777777777777778},
    {"rev", 360},
};

/* Consumo — order fixed: the fuel functions index by this. */
static const unit_t FUEL[] = {
    {"L/100km", 0},
    {"km/L", 0},
    {"mpg", 0},
    {"mpg UK", 0},
};

#define TAB(a) {a, (int)(sizeof(a) / sizeof((a)[0]))}
static const struct {
    const unit_t *units;
    int count;
} CATS[CONV_CATEGORY_COUNT] = {
    [CONV_LENGTH] = TAB(LENGTH),
    [CONV_MASS] = TAB(MASS),
    [CONV_TEMP] = TAB(TEMP),
    [CONV_SPEED] = TAB(SPEED),
    [CONV_AREA] = TAB(AREA),
    [CONV_VOLUME] = TAB(VOLUME),
    [CONV_TIME] = TAB(TIME),
    [CONV_DATA] = TAB(DATA),
    [CONV_ENERGY] = TAB(ENERGY),
    [CONV_POWER] = TAB(POWER),
    [CONV_PRESSURE] = TAB(PRESSURE),
    [CONV_FORCE] = TAB(FORCE),
    [CONV_ANGLE] = TAB(ANGLE),
    [CONV_FUEL] = TAB(FUEL),
};

int conv_category_count(void)
{
    return CONV_CATEGORY_COUNT;
}

int conv_unit_count(conv_cat_t cat)
{
    if (cat < 0 || cat >= CONV_CATEGORY_COUNT) {
        return 0;
    }
    return CATS[cat].count;
}

const char *conv_unit_symbol(conv_cat_t cat, int unit)
{
    if (cat < 0 || cat >= CONV_CATEGORY_COUNT) {
        return "";
    }
    if (unit < 0 || unit >= CATS[cat].count) {
        return "";
    }
    return CATS[cat].units[unit].sym;
}

/* --- temperature: index 0=C, 1=F, 2=K --- */

static double temp_to_c(int u, double v)
{
    switch (u) {
    case 1:
        return (v - 32.0) * 5.0 / 9.0;   /* F -> C */
    case 2:
        return v - 273.15;               /* K -> C */
    default:
        return v;
    }
}
static double temp_from_c(int u, double c)
{
    switch (u) {
    case 1:
        return c * 9.0 / 5.0 + 32.0;
    case 2:
        return c + 273.15;
    default:
        return c;
    }
}

/* --- fuel: index 0=L/100km, 1=km/L, 2=mpg US, 3=mpg UK ---
 * Base is L/100km. km/L and mpg are inversely related to it, so a factor table
 * would be wrong; convert through litres-per-100-km explicitly. */
#define KM_PER_MILE  1.609344
#define L_PER_GAL_US 3.785411784
#define L_PER_GAL_UK 4.54609

static double fuel_to_l100(int u, double v)
{
    if (v == 0) {
        return 0;
    }
    switch (u) {
    case 1:
        return 100.0 / v;                                   /* km/L */
    case 2:
        return (100.0 * L_PER_GAL_US) / (v * KM_PER_MILE);  /* mpg US */
    case 3:
        return (100.0 * L_PER_GAL_UK) / (v * KM_PER_MILE);  /* mpg UK */
    default:
        return v;
    }
}
static double fuel_from_l100(int u, double l)
{
    if (l == 0) {
        return 0;
    }
    switch (u) {
    case 1:
        return 100.0 / l;
    case 2:
        return (100.0 * L_PER_GAL_US) / (l * KM_PER_MILE);
    case 3:
        return (100.0 * L_PER_GAL_UK) / (l * KM_PER_MILE);
    default:
        return l;
    }
}

double conv_apply(conv_cat_t cat, int from, int to, double value)
{
    int n = conv_unit_count(cat);
    if (n == 0 || from < 0 || from >= n || to < 0 || to >= n) {
        return 0;
    }
    if (from == to) {
        return value;
    }

    if (cat == CONV_TEMP) {
        return temp_from_c(to, temp_to_c(from, value));
    }
    if (cat == CONV_FUEL) {
        return fuel_from_l100(to, fuel_to_l100(from, value));
    }

    /* Factor categories: to base, then from base. */
    return value * CATS[cat].units[from].factor / CATS[cat].units[to].factor;
}

void conv_format(double v, char *buf, unsigned n, char dec)
{
    if (!buf || n == 0) {
        return;
    }
    /* 10 significant digits: enough to be trustworthy across the range without
     * showing float noise. %g strips trailing zeros and picks exponent form. */
    snprintf(buf, n, "%.10g", v);
    if (dec != '.') {
        for (char *p = buf; *p; p++) {
            if (*p == '.') {
                *p = dec;
                break;
            }
        }
    }
}
