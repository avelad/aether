/*
 * Calculator — basic and scientific, in both orientations.
 *
 * Key presses build an ASCII expression which calc_engine evaluates; nothing
 * here does arithmetic. The expression is kept as a token list rather than a
 * flat string so backspace removes "sin(" in one press instead of four, and so
 * an implicit "*" can be slipped in between "2" and "pi".
 *
 * History lives in RAM for the life of the app, by design — closing it clears
 * the list, and nothing reaches NVS or the card.
 *
 * Keys are individual buttons in flex rows rather than an lv_buttonmatrix: the
 * reference has three key colours, and per-key styling on a buttonmatrix means
 * intercepting draw tasks. Fifty objects costs nothing here.
 */
#include "app_calculator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "aether_keys.h"
#include "calc_engine.h"
#include "conv_engine.h"
#include "nvs.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"

/* --- i18n ------------------------------------------------------------- */

enum { T_NAME, T_HISTORY, T_EMPTY, T_MODE_BASIC, T_MODE_SCI, T_MODE_CONV, T_COUNT };

static const char *const STR[OS_LANG_COUNT][T_COUNT] = {
    [OS_LANG_EN] = {[T_NAME] = "Calculator", [T_HISTORY] = "History", [T_EMPTY] = "No calculations yet", [T_MODE_BASIC] = "Basic", [T_MODE_SCI] = "Scientific", [T_MODE_CONV] = "Converter"},
    [OS_LANG_ES] = {[T_NAME] = "Calculadora", [T_HISTORY] = "Historial", [T_EMPTY] = "Aún no hay cálculos", [T_MODE_BASIC] = "Básica", [T_MODE_SCI] = "Científica", [T_MODE_CONV] = "Conversor"},
    [OS_LANG_FR] = {[T_NAME] = "Calculatrice", [T_HISTORY] = "Historique", [T_EMPTY] = "Aucun calcul", [T_MODE_BASIC] = "Basique", [T_MODE_SCI] = "Scientifique", [T_MODE_CONV] = "Convertisseur"},
    [OS_LANG_DE] = {[T_NAME] = "Rechner", [T_HISTORY] = "Verlauf", [T_EMPTY] = "Noch keine Berechnungen", [T_MODE_BASIC] = "Standard", [T_MODE_SCI] = "Wissenschaftl.", [T_MODE_CONV] = "Umrechner"},
    [OS_LANG_IT] = {[T_NAME] = "Calcolatrice", [T_HISTORY] = "Cronologia", [T_EMPTY] = "Ancora nessun calcolo", [T_MODE_BASIC] = "Base", [T_MODE_SCI] = "Scientifica", [T_MODE_CONV] = "Convertitore"},
    [OS_LANG_PT] = {[T_NAME] = "Calculadora", [T_HISTORY] = "Histórico", [T_EMPTY] = "Ainda sem cálculos", [T_MODE_BASIC] = "Básica", [T_MODE_SCI] = "Científica", [T_MODE_CONV] = "Conversor"},
};

static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}

/* Comma for every language we ship except English. */
static const char *dec_sep(void)
{
    return os_i18n_lang() == OS_LANG_EN ? "." : ",";
}

/* --- key tables ------------------------------------------------------- */

typedef enum { K_NUM, K_FN, K_OP, K_SCI } kstyle_t;
typedef struct { const char *lbl; kstyle_t st; } key_t;

#define BSP "⌫"   /* ⌫ */

/* 4x5 — portrait basic, and the keypad half of both scientific layouts. */
static const key_t KEYPAD_45[5][4] = {
    {{BSP, K_FN},  {"AC", K_FN}, {"%", K_FN},  {"÷", K_OP}},
    {{"7", K_NUM}, {"8", K_NUM}, {"9", K_NUM}, {"×", K_OP}},
    {{"4", K_NUM}, {"5", K_NUM}, {"6", K_NUM}, {"−", K_OP}},
    {{"1", K_NUM}, {"2", K_NUM}, {"3", K_NUM}, {"+", K_OP}},
    {{"+/−", K_NUM}, {"0", K_NUM}, {",", K_NUM}, {"=", K_OP}},
};

/* 5x4 — landscape basic. Not a reflow: the reference moves ⌫/AC/% into the
 * fourth column and drops "=" beside "+". */
static const key_t KEYPAD_54[4][5] = {
    {{"7", K_NUM}, {"8", K_NUM}, {"9", K_NUM}, {BSP, K_FN}, {"÷", K_OP}},
    {{"4", K_NUM}, {"5", K_NUM}, {"6", K_NUM}, {"AC", K_FN}, {"×", K_OP}},
    {{"1", K_NUM}, {"2", K_NUM}, {"3", K_NUM}, {"%", K_FN},  {"−", K_OP}},
    {{"+/−", K_NUM}, {"0", K_NUM}, {",", K_NUM}, {"=", K_OP}, {"+", K_OP}},
};

/* 6x5 function block, and its 2nd-shift variant. 2nd swaps the six trig and
 * hyperbolic functions for their inverses; the reference also reshuffles a
 * couple of others, which we have left alone rather than invent. */
static const key_t FUNCS[5][6] = {
    {{"(", K_SCI}, {")", K_SCI}, {"mc", K_SCI}, {"m+", K_SCI}, {"m−", K_SCI}, {"mr", K_SCI}},
    {{"2ⁿᵈ", K_SCI}, {"x²", K_SCI}, {"x³", K_SCI}, {"xʸ", K_SCI}, {"eˣ", K_SCI}, {"10ˣ", K_SCI}},
    {{"¹/x", K_SCI}, {"²√x", K_SCI}, {"³√x", K_SCI}, {"ʸ√x", K_SCI}, {"ln", K_SCI}, {"log₁₀", K_SCI}},
    {{"x!", K_SCI}, {"sin", K_SCI}, {"cos", K_SCI}, {"tan", K_SCI}, {"e", K_SCI}, {"EE", K_SCI}},
    {{"Rand", K_SCI}, {"sinh", K_SCI}, {"cosh", K_SCI}, {"tanh", K_SCI}, {"π", K_SCI}, {"Grad", K_SCI}},
};

#define INV "⁻¹"   /* ⁻¹ */

static const key_t FUNCS_2ND[5][6] = {
    {{"(", K_SCI}, {")", K_SCI}, {"mc", K_SCI}, {"m+", K_SCI}, {"m−", K_SCI}, {"mr", K_SCI}},
    {{"2ⁿᵈ", K_SCI}, {"x²", K_SCI}, {"x³", K_SCI}, {"xʸ", K_SCI}, {"eˣ", K_SCI}, {"10ˣ", K_SCI}},
    {{"¹/x", K_SCI}, {"²√x", K_SCI}, {"³√x", K_SCI}, {"ʸ√x", K_SCI}, {"ln", K_SCI}, {"log₁₀", K_SCI}},
    {{"x!", K_SCI}, {"sin" INV, K_SCI}, {"cos" INV, K_SCI}, {"tan" INV, K_SCI}, {"e", K_SCI}, {"EE", K_SCI}},
    {{"Rand", K_SCI}, {"sinh" INV, K_SCI}, {"cosh" INV, K_SCI}, {"tanh" INV, K_SCI}, {"π", K_SCI}, {"Grad", K_SCI}},
};

/* --- state ------------------------------------------------------------ */

#define MAX_TOKENS 96
#define TOKEN_LEN  8
#define HIST_MAX   32
#define EXPR_LEN   (MAX_TOKENS * TOKEN_LEN + 1)

typedef struct {
    char expr[EXPR_LEN];
    char result[40];
} hist_t;

static char   s_tok[MAX_TOKENS][TOKEN_LEN];
static int    s_ntok;
static char   s_shown[64];        /* result text after "=", empty while typing */
static bool   s_has_result;
static double s_last;             /* value behind s_shown */
static double s_mem;
static bool   s_mem_set;
static bool   s_second;

static hist_t s_hist[HIST_MAX];
static int    s_nhist;

/* Three modes, reached from the menu on the mode button. Converter is a wholly
 * different screen; basic/scientific differ only in the keypad. */
typedef enum { MODE_BASIC, MODE_SCI, MODE_CONV } calc_mode_t;
static calc_mode_t  s_mode;
#define s_scientific (s_mode == MODE_SCI)   /* the keypad code still asks this */

static calc_angle_t s_angle = CALC_RAD;

static lv_obj_t *s_root;
static lv_obj_t *s_display;
static lv_obj_t *s_modelbl;
static lv_obj_t *s_keys;          /* rebuilt on rotation */
static lv_obj_t *s_histpanel;
static bool      s_was_landscape;

/* --- converter state -------------------------------------------------- */

static int   s_cvcat = CONV_LENGTH;
static int   s_cvfrom = 3, s_cvto = 5;  /* km -> ft, a useful default */
static int   s_cvactive;          /* 0 = top row is being typed, 1 = bottom */
static char  s_cvin[40] = "0";    /* the digits typed into the active row */

static lv_obj_t *s_cv_top, *s_cv_bot;      /* the two value labels */
static lv_obj_t *s_cv_topu, *s_cv_botu;    /* the two unit labels */
static lv_obj_t *s_cv_picker;
static lv_obj_t *s_cv_tabs, *s_cv_list;    /* kept, so category change refills
                                            * only the list and the tab scroll
                                            * survives */
static int       s_cv_which;               /* 0 = from unit, 1 = to unit */

/* Localized category names. The 98 unit *symbols* are language-neutral and come
 * from the engine; unit long-names are ES/EN for now, with the symbol always
 * shown so nothing is ever ambiguous (the other four languages' names are a
 * flagged follow-up — CONVERTER.md). */
static const char *const CVCAT[OS_LANG_COUNT][CONV_CATEGORY_COUNT] = {
    [OS_LANG_EN] = {[CONV_LENGTH] = "Length",[CONV_MASS] = "Mass",[CONV_TEMP] = "Temperature",[CONV_SPEED] = "Speed",[CONV_AREA] = "Area",[CONV_VOLUME] = "Volume",[CONV_TIME] = "Time",
                    [CONV_DATA] = "Data",[CONV_ENERGY] = "Energy",[CONV_POWER] = "Power",[CONV_PRESSURE] = "Pressure",[CONV_FORCE] = "Force",[CONV_ANGLE] = "Angle",[CONV_FUEL] = "Fuel"},
    [OS_LANG_ES] = {[CONV_LENGTH] = "Longitud",[CONV_MASS] = "Masa",[CONV_TEMP] = "Temperatura",[CONV_SPEED] = "Velocidad",[CONV_AREA] = "Área",[CONV_VOLUME] = "Volumen",[CONV_TIME] = "Tiempo",
                    [CONV_DATA] = "Datos",[CONV_ENERGY] = "Energía",[CONV_POWER] = "Potencia",[CONV_PRESSURE] = "Presión",[CONV_FORCE] = "Fuerza",[CONV_ANGLE] = "Ángulo",[CONV_FUEL] = "Consumo"},
    [OS_LANG_FR] = {[CONV_LENGTH] = "Longueur",[CONV_MASS] = "Masse",[CONV_TEMP] = "Température",[CONV_SPEED] = "Vitesse",[CONV_AREA] = "Surface",[CONV_VOLUME] = "Volume",[CONV_TIME] = "Temps",
                    [CONV_DATA] = "Données",[CONV_ENERGY] = "Énergie",[CONV_POWER] = "Puissance",[CONV_PRESSURE] = "Pression",[CONV_FORCE] = "Force",[CONV_ANGLE] = "Angle",[CONV_FUEL] = "Consommation"},
    [OS_LANG_DE] = {[CONV_LENGTH] = "Länge",[CONV_MASS] = "Masse",[CONV_TEMP] = "Temperatur",[CONV_SPEED] = "Geschw.",[CONV_AREA] = "Fläche",[CONV_VOLUME] = "Volumen",[CONV_TIME] = "Zeit",
                    [CONV_DATA] = "Daten",[CONV_ENERGY] = "Energie",[CONV_POWER] = "Leistung",[CONV_PRESSURE] = "Druck",[CONV_FORCE] = "Kraft",[CONV_ANGLE] = "Winkel",[CONV_FUEL] = "Verbrauch"},
    [OS_LANG_IT] = {[CONV_LENGTH] = "Lunghezza",[CONV_MASS] = "Massa",[CONV_TEMP] = "Temperatura",[CONV_SPEED] = "Velocità",[CONV_AREA] = "Area",[CONV_VOLUME] = "Volume",[CONV_TIME] = "Tempo",
                    [CONV_DATA] = "Dati",[CONV_ENERGY] = "Energia",[CONV_POWER] = "Potenza",[CONV_PRESSURE] = "Pressione",[CONV_FORCE] = "Forza",[CONV_ANGLE] = "Angolo",[CONV_FUEL] = "Consumo"},
    [OS_LANG_PT] = {[CONV_LENGTH] = "Comprimento",[CONV_MASS] = "Massa",[CONV_TEMP] = "Temperatura",[CONV_SPEED] = "Velocidade",[CONV_AREA] = "Área",[CONV_VOLUME] = "Volume",[CONV_TIME] = "Tempo",
                    [CONV_DATA] = "Dados",[CONV_ENERGY] = "Energia",[CONV_POWER] = "Potência",[CONV_PRESSURE] = "Pressão",[CONV_FORCE] = "Força",[CONV_ANGLE] = "Ângulo",[CONV_FUEL] = "Consumo"},
};

static const char *cvcat_name(int c)
{
    if (c < 0 || c >= CONV_CATEGORY_COUNT) return "";
    const char *s = CVCAT[os_i18n_lang()][c];
    return s ? s : CVCAT[OS_LANG_EN][c];
}

/* Unit long-names, in engine order per category, in all six languages. The
 * universal symbol is always shown beside the name, so it is authoritative even
 * where a translation is imperfect. */
static const char *const UNAME[OS_LANG_COUNT][CONV_CATEGORY_COUNT][10] = {
  [OS_LANG_EN] = {
    {"Millimeter","Centimeter","Meter","Kilometer","Inch","Foot","Yard","Mile","Nautical mile","Light-year"},
    {"Milligram","Gram","Kilogram","Tonne","Ounce","Pound","Stone","Carat"},
    {"Celsius","Fahrenheit","Kelvin"},
    {"Meters/second","Km/hour","Miles/hour","Knot","Feet/second","Mach"},
    {"Sq centimeter","Sq meter","Hectare","Sq kilometer","Sq inch","Sq foot","Sq yard","Acre","Sq mile"},
    {"Milliliter","Centiliter","Liter","Cubic meter","Fluid ounce","Cup","Pint","Quart","Gallon (US)","Gallon (UK)"},
    {"Millisecond","Second","Minute","Hour","Day","Week","Year"},
    {"Bit","Byte","Kilobyte","Megabyte","Gigabyte","Terabyte","Kibibyte","Mebibyte","Gibibyte"},
    {"Joule","Kilojoule","Calorie","Kilocalorie","Watt-hour","Kilowatt-hour","BTU","Electronvolt"},
    {"Watt","Kilowatt","Metric hp","Horsepower","BTU/hour"},
    {"Pascal","Hectopascal","Kilopascal","Bar","Millibar","Atmosphere","PSI","mmHg"},
    {"Newton","Kilonewton","Dyne","Kilogram-force","Pound-force"},
    {"Degree","Radian","Gradian","Arcminute","Arcsecond","Turn"},
    {"L/100km","km/L","MPG (US)","MPG (UK)"},
  },
  [OS_LANG_ES] = {
    {"Milímetro","Centímetro","Metro","Kilómetro","Pulgada","Pie","Yarda","Milla","Milla náutica","Año luz"},
    {"Miligramo","Gramo","Kilogramo","Tonelada","Onza","Libra","Piedra","Quilate"},
    {"Celsius","Fahrenheit","Kelvin"},
    {"Metros/segundo","Km/hora","Millas/hora","Nudo","Pies/segundo","Mach"},
    {"Centímetro²","Metro²","Hectárea","Kilómetro²","Pulgada²","Pie²","Yarda²","Acre","Milla²"},
    {"Mililitro","Centilitro","Litro","Metro cúbico","Onza líquida","Taza","Pinta","Cuarto","Galón (US)","Galón (imp.)"},
    {"Milisegundo","Segundo","Minuto","Hora","Día","Semana","Año"},
    {"Bit","Byte","Kilobyte","Megabyte","Gigabyte","Terabyte","Kibibyte","Mebibyte","Gibibyte"},
    {"Julio","Kilojulio","Caloría","Kilocaloría","Vatio-hora","Kilovatio-hora","BTU","Electronvoltio"},
    {"Vatio","Kilovatio","Caballo de vapor","Horsepower","BTU/hora"},
    {"Pascal","Hectopascal","Kilopascal","Bar","Milibar","Atmósfera","PSI","mmHg"},
    {"Newton","Kilonewton","Dina","Kilogramo-fuerza","Libra-fuerza"},
    {"Grado","Radián","Gradián","Minuto de arco","Segundo de arco","Vuelta"},
    {"L/100km","km/L","MPG (US)","MPG (UK)"},
  },
  [OS_LANG_FR] = {
    {"Millimètre","Centimètre","Mètre","Kilomètre","Pouce","Pied","Yard","Mille","Mille marin","Année-lumière"},
    {"Milligramme","Gramme","Kilogramme","Tonne","Once","Livre","Stone","Carat"},
    {"Celsius","Fahrenheit","Kelvin"},
    {"Mètres/seconde","Km/heure","Miles/heure","Nœud","Pieds/seconde","Mach"},
    {"Centimètre²","Mètre²","Hectare","Kilomètre²","Pouce²","Pied²","Yard²","Acre","Mille²"},
    {"Millilitre","Centilitre","Litre","Mètre cube","Once liquide","Tasse","Pinte","Quart","Gallon (US)","Gallon (imp.)"},
    {"Milliseconde","Seconde","Minute","Heure","Jour","Semaine","Année"},
    {"Bit","Octet","Kilooctet","Mégaoctet","Gigaoctet","Téraoctet","Kibioctet","Mébioctet","Gibioctet"},
    {"Joule","Kilojoule","Calorie","Kilocalorie","Wattheure","Kilowattheure","BTU","Électronvolt"},
    {"Watt","Kilowatt","Cheval-vapeur","Horsepower","BTU/heure"},
    {"Pascal","Hectopascal","Kilopascal","Bar","Millibar","Atmosphère","PSI","mmHg"},
    {"Newton","Kilonewton","Dyne","Kilogramme-force","Livre-force"},
    {"Degré","Radian","Grade","Minute d'arc","Seconde d'arc","Tour"},
    {"L/100km","km/L","MPG (US)","MPG (UK)"},
  },
  [OS_LANG_DE] = {
    {"Millimeter","Zentimeter","Meter","Kilometer","Zoll","Fuß","Yard","Meile","Seemeile","Lichtjahr"},
    {"Milligramm","Gramm","Kilogramm","Tonne","Unze","Pfund","Stone","Karat"},
    {"Celsius","Fahrenheit","Kelvin"},
    {"Meter/Sekunde","Km/Stunde","Meilen/Stunde","Knoten","Fuß/Sekunde","Mach"},
    {"Quadratzentimeter","Quadratmeter","Hektar","Quadratkilometer","Quadratzoll","Quadratfuß","Quadratyard","Acre","Quadratmeile"},
    {"Milliliter","Zentiliter","Liter","Kubikmeter","Flüssigunze","Tasse","Pint","Quart","Gallone (US)","Gallone (imp.)"},
    {"Millisekunde","Sekunde","Minute","Stunde","Tag","Woche","Jahr"},
    {"Bit","Byte","Kilobyte","Megabyte","Gigabyte","Terabyte","Kibibyte","Mebibyte","Gibibyte"},
    {"Joule","Kilojoule","Kalorie","Kilokalorie","Wattstunde","Kilowattstunde","BTU","Elektronenvolt"},
    {"Watt","Kilowatt","Pferdestärke","Horsepower","BTU/Stunde"},
    {"Pascal","Hektopascal","Kilopascal","Bar","Millibar","Atmosphäre","PSI","mmHg"},
    {"Newton","Kilonewton","Dyn","Kilogrammkraft","Pfundkraft"},
    {"Grad","Radiant","Gon","Bogenminute","Bogensekunde","Umdrehung"},
    {"L/100km","km/L","MPG (US)","MPG (UK)"},
  },
  [OS_LANG_IT] = {
    {"Millimetro","Centimetro","Metro","Chilometro","Pollice","Piede","Iarda","Miglio","Miglio nautico","Anno luce"},
    {"Milligrammo","Grammo","Chilogrammo","Tonnellata","Oncia","Libbra","Stone","Carato"},
    {"Celsius","Fahrenheit","Kelvin"},
    {"Metri/secondo","Km/ora","Miglia/ora","Nodo","Piedi/secondo","Mach"},
    {"Centimetro²","Metro²","Ettaro","Chilometro²","Pollice²","Piede²","Iarda²","Acro","Miglio²"},
    {"Millilitro","Centilitro","Litro","Metro cubo","Oncia liquida","Tazza","Pinta","Quarto","Gallone (US)","Gallone (imp.)"},
    {"Millisecondo","Secondo","Minuto","Ora","Giorno","Settimana","Anno"},
    {"Bit","Byte","Kilobyte","Megabyte","Gigabyte","Terabyte","Kibibyte","Mebibyte","Gibibyte"},
    {"Joule","Kilojoule","Caloria","Chilocaloria","Wattora","Chilowattora","BTU","Elettronvolt"},
    {"Watt","Kilowatt","Cavallo vapore","Horsepower","BTU/ora"},
    {"Pascal","Ettopascal","Kilopascal","Bar","Millibar","Atmosfera","PSI","mmHg"},
    {"Newton","Kilonewton","Dina","Chilogrammo-forza","Libbra-forza"},
    {"Grado","Radiante","Gradiante","Minuto d'arco","Secondo d'arco","Giro"},
    {"L/100km","km/L","MPG (US)","MPG (UK)"},
  },
  [OS_LANG_PT] = {
    {"Milímetro","Centímetro","Metro","Quilómetro","Polegada","Pé","Jarda","Milha","Milha náutica","Ano-luz"},
    {"Miligrama","Grama","Quilograma","Tonelada","Onça","Libra","Stone","Quilate"},
    {"Celsius","Fahrenheit","Kelvin"},
    {"Metros/segundo","Km/hora","Milhas/hora","Nó","Pés/segundo","Mach"},
    {"Centímetro²","Metro²","Hectare","Quilómetro²","Polegada²","Pé²","Jarda²","Acre","Milha²"},
    {"Mililitro","Centilitro","Litro","Metro cúbico","Onça líquida","Chávena","Pinta","Quarto","Galão (US)","Galão (imp.)"},
    {"Milissegundo","Segundo","Minuto","Hora","Dia","Semana","Ano"},
    {"Bit","Byte","Kilobyte","Megabyte","Gigabyte","Terabyte","Kibibyte","Mebibyte","Gibibyte"},
    {"Joule","Quilojoule","Caloria","Quilocaloria","Watt-hora","Quilowatt-hora","BTU","Eletrão-volt"},
    {"Watt","Quilowatt","Cavalo-vapor","Horsepower","BTU/hora"},
    {"Pascal","Hectopascal","Quilopascal","Bar","Milibar","Atmosfera","PSI","mmHg"},
    {"Newton","Quilonewton","Dina","Quilograma-força","Libra-força"},
    {"Grau","Radiano","Grado","Minuto de arco","Segundo de arco","Volta"},
    {"L/100km","km/L","MPG (US)","MPG (UK)"},
  },
};

static const char *cvunit_name(int c, int u)
{
    if (c < 0 || c >= CONV_CATEGORY_COUNT || u < 0 || u >= 10) return "";
    const char *s = UNAME[os_i18n_lang()][c][u];
    if (!s) s = UNAME[OS_LANG_EN][c][u];   /* any missing name falls back to EN */
    return s ? s : "";
}

/* --- persistence (mode + angle only; never the history) --------------- */

static void save_prefs(void)
{
    nvs_handle_t h;
    if (nvs_open("calc", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "angle", (int32_t)s_angle);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load_prefs(void)
{
    nvs_handle_t h;
    if (nvs_open("calc", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        /* The angle mode is worth remembering; the keypad is not. Opening in
         * scientific because that is where you last were means most sessions
         * start on the wrong keypad. */
        if (nvs_get_i32(h, "angle", &v) == ESP_OK && v >= CALC_DEG && v <= CALC_GRAD)
            s_angle = (calc_angle_t)v;
        if (nvs_get_i32(h, "cvcat", &v) == ESP_OK && v >= 0 && v < CONV_CATEGORY_COUNT)
            s_cvcat = v;
        if (nvs_get_i32(h, "cvfrom", &v) == ESP_OK) s_cvfrom = v;
        if (nvs_get_i32(h, "cvto", &v) == ESP_OK) s_cvto = v;
        nvs_close(h);
    }
}

/* --- token list ------------------------------------------------------- */

static void expr_build(char *out, size_t n)
{
    out[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < s_ntok; i++) {
        size_t l = strlen(s_tok[i]);
        if (used + l + 1 >= n) break;
        memcpy(out + used, s_tok[i], l);
        used += l;
        out[used] = '\0';
    }
}

static bool is_value_end(const char *t)
{
    if (!t || !*t) return false;
    char c = t[0];
    if ((c >= '0' && c <= '9') || c == '.') return true;
    return strcmp(t, ")") == 0 || strcmp(t, "pi") == 0 || strcmp(t, "e") == 0 ||
           strcmp(t, "!") == 0 || strcmp(t, "%") == 0;
}

static bool is_value_start(const char *t)
{
    if (!t || !*t) return false;
    char c = t[0];
    if ((c >= '0' && c <= '9') || c == '.') return true;
    if (strcmp(t, "(") == 0 || strcmp(t, "pi") == 0 || strcmp(t, "e") == 0) return true;
    /* "sin(", "sqrt(", "exp(" … */
    size_t l = strlen(t);
    return l > 1 && t[l - 1] == '(';
}

static void push_raw(const char *t)
{
    if (s_ntok >= MAX_TOKENS) return;
    strlcpy(s_tok[s_ntok++], t, TOKEN_LEN);
}

/* Append a token, inserting the multiplication the user did not type: "2" then
 * "pi" means 2*pi, and "(3)" then "(" means (3)*(. */
static void push(const char *t)
{
    if (s_has_result && is_value_start(t)) {
        /* Typing a fresh value after "=" starts a new calculation. */
        s_ntok = 0;
        s_has_result = false;
        s_shown[0] = '\0';
    }
    if (s_ntok > 0 && is_value_end(s_tok[s_ntok - 1]) && is_value_start(t)) push_raw("*");
    push_raw(t);
    s_has_result = false;
}

/* Push a computed number as its own token run (used by mr, Rand, history). */
static void push_number(double v)
{
    char buf[32];
    calc_format(v, buf, sizeof buf, '.');
    if (s_has_result) { s_ntok = 0; s_has_result = false; }
    if (s_ntok > 0 && is_value_end(s_tok[s_ntok - 1])) push_raw("*");
    for (const char *p = buf; *p; p++) {
        char c[2] = {*p, '\0'};
        push_raw(c);
    }
}

static void clear_all(void)
{
    s_ntok = 0;
    s_shown[0] = '\0';
    s_has_result = false;
    s_second = false;
}

static void backspace(void)
{
    if (s_has_result) { clear_all(); return; }
    if (s_ntok > 0) s_ntok--;
}

/* +/− toggles the sign of the number being typed, not of the whole
 * expression — which is what the key does on the reference. */
static void toggle_sign(void)
{
    int i = s_ntok;
    while (i > 0) {
        const char *t = s_tok[i - 1];
        char c = t[0];
        if (!((c >= '0' && c <= '9') || c == '.' || strcmp(t, "E") == 0)) break;
        i--;
    }
    if (i == s_ntok) { push_raw("-"); return; }          /* nothing typed yet */
    if (i > 0 && strcmp(s_tok[i - 1], "-") == 0) {
        for (int k = i - 1; k < s_ntok - 1; k++) memcpy(s_tok[k], s_tok[k + 1], TOKEN_LEN);
        s_ntok--;
        return;
    }
    if (s_ntok >= MAX_TOKENS) return;
    for (int k = s_ntok; k > i; k--) memcpy(s_tok[k], s_tok[k - 1], TOKEN_LEN);
    strlcpy(s_tok[i], "-", TOKEN_LEN);
    s_ntok++;
}

/* --- display ---------------------------------------------------------- */

static void refresh_display(void)
{
    char expr[EXPR_LEN];
    expr_build(expr, sizeof expr);

    const char *text = s_has_result ? s_shown : (expr[0] ? expr : "0");

    /* The label is right-aligned, so when the expression outgrows the width it
     * is the head that must go, not the tail the user is typing. */
    int px = lv_obj_get_width(s_display);
    if (px <= 0) px = lv_display_get_horizontal_resolution(NULL) - 32;
    size_t fits = (size_t)(px / 26);                 /* montserrat_48 digit ≈ 26 px */
    size_t len = strlen(text);
    if (fits > 4 && len > fits) {
        char cut[EXPR_LEN + 4];
        snprintf(cut, sizeof cut, "…%s", text + (len - fits + 1));
        lv_label_set_text(s_display, cut);
    } else {
        lv_label_set_text(s_display, text);
    }

    if (s_modelbl) {
        const char *m = s_angle == CALC_DEG ? "Deg" : (s_angle == CALC_RAD ? "Rad" : "Grad");
        if (s_mem_set) lv_label_set_text_fmt(s_modelbl, "%s  M", m);
        else           lv_label_set_text(s_modelbl, m);
    }
}

static bool evaluate(double *out)
{
    char expr[EXPR_LEN];
    expr_build(expr, sizeof expr);
    return calc_eval(expr, s_angle, out) == CALC_OK;
}

static void do_equals(void)
{
    char expr[EXPR_LEN];
    expr_build(expr, sizeof expr);

    double v = 0;
    calc_err_t e = calc_eval(expr, s_angle, &v);
    if (e != CALC_OK) {
        strlcpy(s_shown, calc_error_text(e, (int)os_i18n_lang()), sizeof s_shown);
        s_has_result = true;
        return;
    }

    calc_format(v, s_shown, sizeof s_shown, dec_sep()[0]);
    s_last = v;
    s_has_result = true;

    if (s_nhist == HIST_MAX) {
        memmove(&s_hist[0], &s_hist[1], sizeof(hist_t) * (HIST_MAX - 1));
        s_nhist--;
    }
    strlcpy(s_hist[s_nhist].expr, expr, sizeof s_hist[s_nhist].expr);
    strlcpy(s_hist[s_nhist].result, s_shown, sizeof s_hist[s_nhist].result);
    s_nhist++;

    /* Keep the result as the running value so "= then +" continues from it. */
    s_ntok = 0;
    push_number(v);
    s_has_result = true;
}

/* --- key handling ----------------------------------------------------- */

static void rebuild_keys(void);
static void build(void);

static void cv_on_key(const char *k);

static void on_key(lv_event_t *ev)
{
    const char *k = (const char *)lv_event_get_user_data(ev);
    if (s_mode == MODE_CONV) { cv_on_key(k); return; }
    os_haptic_tick();

    if (!strcmp(k, "AC")) { clear_all(); }
    else if (!strcmp(k, BSP)) { backspace(); }
    else if (!strcmp(k, "=")) { do_equals(); }
    else if (!strcmp(k, "+/−")) { toggle_sign(); }
    else if (!strcmp(k, "+")) { push("+"); }
    else if (!strcmp(k, "−")) { push("-"); }
    else if (!strcmp(k, "×")) { push("*"); }
    else if (!strcmp(k, "÷")) { push("/"); }
    else if (!strcmp(k, "%")) { push("%"); }
    else if (!strcmp(k, "(")) { push("("); }
    else if (!strcmp(k, ")")) { push(")"); }
    else if (!strcmp(k, ",") || !strcmp(k, ".")) { push("."); }
    else if (k[0] >= '0' && k[0] <= '9' && k[1] == '\0') { push(k); }

    /* scientific */
    else if (!strcmp(k, "x²")) { push("^"); push_raw("2"); }
    else if (!strcmp(k, "x³")) { push("^"); push_raw("3"); }
    else if (!strcmp(k, "xʸ")) { push("^"); }
    else if (!strcmp(k, "¹/x")) { push("^"); push_raw("-"); push_raw("1"); }
    else if (!strcmp(k, "eˣ")) { push("exp("); }
    else if (!strcmp(k, "10ˣ")) { push("10"); push_raw("^"); }
    else if (!strcmp(k, "²√x")) { push("sqrt("); }
    else if (!strcmp(k, "³√x")) { push("cbrt("); }
    else if (!strcmp(k, "ʸ√x")) { push("#"); }
    else if (!strcmp(k, "ln")) { push("ln("); }
    else if (!strcmp(k, "log₁₀")) { push("log("); }
    else if (!strcmp(k, "x!")) { push("!"); }
    else if (!strcmp(k, "sin")) { push("sin("); }
    else if (!strcmp(k, "cos")) { push("cos("); }
    else if (!strcmp(k, "tan")) { push("tan("); }
    else if (!strcmp(k, "sin" INV)) { push("asin("); }
    else if (!strcmp(k, "cos" INV)) { push("acos("); }
    else if (!strcmp(k, "tan" INV)) { push("atan("); }
    else if (!strcmp(k, "sinh")) { push("sinh("); }
    else if (!strcmp(k, "cosh")) { push("cosh("); }
    else if (!strcmp(k, "tanh")) { push("tanh("); }
    else if (!strcmp(k, "sinh" INV)) { push("asinh("); }
    else if (!strcmp(k, "cosh" INV)) { push("acosh("); }
    else if (!strcmp(k, "tanh" INV)) { push("atanh("); }
    else if (!strcmp(k, "e")) { push("e"); }
    else if (!strcmp(k, "π")) { push("pi"); }
    else if (!strcmp(k, "EE")) { push_raw("E"); }
    else if (!strcmp(k, "Rand")) { push_number((double)rand() / ((double)RAND_MAX + 1.0)); }
    else if (!strcmp(k, "Grad")) {
        s_angle = (calc_angle_t)((s_angle + 1) % 3);
        save_prefs();
    }
    else if (!strcmp(k, "2ⁿᵈ")) {
        s_second = !s_second;
        refresh_display();
        rebuild_keys();
        return;
    }
    else if (!strcmp(k, "mc")) { s_mem = 0; s_mem_set = false; }
    else if (!strcmp(k, "m+") || !strcmp(k, "m−")) {
        double v = 0;
        if (s_has_result) v = s_last;
        else if (!evaluate(&v)) v = 0;
        s_mem += (k[1] == '+') ? v : -v;
        s_mem_set = true;
    }
    else if (!strcmp(k, "mr")) { push_number(s_mem); }

    refresh_display();
}

/* --- layout ----------------------------------------------------------- */

static void style_key(lv_obj_t *b, kstyle_t st, bool big)
{
    uint32_t bg = 0x2c2c2e, fg = 0xffffff;
    switch (st) {
        case K_FN:  bg = 0xa5a5a5; fg = 0x1a1a1a; break;
        case K_OP:  bg = 0xf59f0b; break;
        case K_SCI: bg = 0x1c1c1e; break;
        default: break;
    }
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(b, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_set_style_text_font(b, big ? &aether_keys_28 : &aether_keys_18, LV_PART_MAIN);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
}

static lv_obj_t *make_row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_flex_grow(r, 1);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 6, LV_PART_MAIN);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

static void add_key(lv_obj_t *row, const key_t *k, bool big)
{
    const char *lbl = (!strcmp(k->lbl, ",")) ? dec_sep() : k->lbl;

    lv_obj_t *b = lv_button_create(row);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, LV_PCT(100));
    style_key(b, k->st, big);
    /* The label pointer is a string literal from the tables, so it outlives
     * the button; the handler compares against the same literals. */
    lv_obj_add_event_cb(b, on_key, LV_EVENT_CLICKED, (void *)k->lbl);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, lbl);
    lv_obj_center(l);
}

static lv_obj_t *make_grid(lv_obj_t *parent)
{
    lv_obj_t *g = lv_obj_create(parent);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(g, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(g, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(g, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(g, 6, LV_PART_MAIN);
    lv_obj_remove_flag(g, LV_OBJ_FLAG_SCROLLABLE);
    return g;
}

static void fill_funcs(lv_obj_t *g)
{
    const key_t (*t)[6] = s_second ? FUNCS_2ND : FUNCS;
    for (int r = 0; r < 5; r++) {
        lv_obj_t *row = make_row(g);
        for (int c = 0; c < 6; c++) add_key(row, &t[r][c], false);
    }
}

static void rebuild_keys(void)
{
    if (!s_keys) return;
    lv_obj_clean(s_keys);

    bool landscape = lv_display_get_horizontal_resolution(NULL) >
                     lv_display_get_vertical_resolution(NULL);

    /* Landscape basic is the one layout that is genuinely its own shape. */
    if (landscape && !s_scientific) {
        lv_obj_set_flex_flow(s_keys, LV_FLEX_FLOW_COLUMN);
        for (int r = 0; r < 4; r++) {
            lv_obj_t *row = make_row(s_keys);
            for (int c = 0; c < 5; c++) add_key(row, &KEYPAD_54[r][c], true);
        }
        return;
    }

    /* Everything else builds the SAME two containers, and basic simply leaves
     * the functions half empty. Matching the geometry by construction is the
     * only way switching modes cannot shift a key under the user's thumb —
     * computing an equivalent spacer got close, and close still moved them. */
    lv_obj_set_flex_flow(s_keys, landscape ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);

    lv_obj_t *funcs = make_grid(s_keys);
    lv_obj_t *pad = make_grid(s_keys);
    if (landscape) {
        lv_obj_set_height(funcs, LV_PCT(100));
        lv_obj_set_height(pad, LV_PCT(100));
        lv_obj_set_flex_grow(funcs, 6);
        lv_obj_set_flex_grow(pad, 4);
    } else {
        lv_obj_set_width(funcs, LV_PCT(100));
        lv_obj_set_width(pad, LV_PCT(100));
        lv_obj_set_flex_grow(funcs, 5);
        lv_obj_set_flex_grow(pad, 5);
    }

    if (s_scientific) fill_funcs(funcs);
    for (int r = 0; r < 5; r++) {
        lv_obj_t *row = make_row(pad);
        for (int c = 0; c < 4; c++) add_key(row, &KEYPAD_45[r][c], !landscape);
    }
}

/* --- history panel ---------------------------------------------------- */

static void close_history(lv_event_t *ev)
{
    (void)ev;
    if (s_histpanel) { lv_obj_delete(s_histpanel); s_histpanel = NULL; }
}

static void hist_pick(lv_event_t *ev)
{
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    if (i >= 0 && i < s_nhist) {
        double v = 0;
        if (calc_eval(s_hist[i].expr, s_angle, &v) == CALC_OK) push_number(v);
    }
    close_history(NULL);
    refresh_display();
}

static void open_history(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    if (s_histpanel) { close_history(NULL); return; }

    s_histpanel = lv_obj_create(s_root);
    lv_obj_set_size(s_histpanel, LV_PCT(100), LV_PCT(100));
    lv_obj_align(s_histpanel, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(s_histpanel, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_histpanel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_histpanel, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_histpanel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_histpanel, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_histpanel, 8, LV_PART_MAIN);

    lv_obj_t *bar = lv_obj_create(s_histpanel);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, T(T_HISTORY));
    lv_obj_set_style_text_color(title, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *close = lv_button_create(bar);
    lv_obj_set_style_bg_color(close, lv_color_hex(0x2c2c2e), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(close, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(close, close_history, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(close);
    lv_label_set_text(cl, LV_SYMBOL_CLOSE);
    lv_obj_center(cl);

    if (s_nhist == 0) {
        lv_obj_t *empty = lv_label_create(s_histpanel);
        lv_label_set_text(empty, T(T_EMPTY));
        lv_obj_set_style_text_color(empty, lv_color_hex(0x8a949e), LV_PART_MAIN);
        return;
    }

    lv_obj_t *list = lv_obj_create(s_histpanel);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(list, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 6, LV_PART_MAIN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    /* Newest first — the last thing computed is the thing most likely wanted. */
    for (int i = s_nhist - 1; i >= 0; i--) {
        lv_obj_t *row = lv_button_create(list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(row, 8, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_add_event_cb(row, hist_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *e = lv_label_create(row);
        lv_label_set_text(e, s_hist[i].expr);
        lv_obj_set_style_text_color(e, lv_color_hex(0x8a949e), LV_PART_MAIN);

        lv_obj_t *r = lv_label_create(row);
        lv_label_set_text_fmt(r, "= %s", s_hist[i].result);
        lv_obj_set_style_text_color(r, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }
}

/* --- chrome ----------------------------------------------------------- */

/* Rotation arrives as a resize of the app root; the keypad is a different
 * shape in each orientation, so it has to be rebuilt rather than reflowed. */
static void on_resize(lv_event_t *ev)
{
    (void)ev;
    bool landscape = lv_display_get_horizontal_resolution(NULL) >
                     lv_display_get_vertical_resolution(NULL);
    if (landscape == s_was_landscape) return;
    s_was_landscape = landscape;
    build();   /* the whole screen differs by orientation, converter included */
}

static lv_obj_t *round_button(lv_obj_t *parent, const char *sym, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 40, 40);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1c1c1e), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_font(l, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

/* --- converter -------------------------------------------------------- */

static void cv_save(void)
{
    nvs_handle_t h;
    if (nvs_open("calc", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "cvcat", s_cvcat);
        nvs_set_i32(h, "cvfrom", s_cvfrom);
        nvs_set_i32(h, "cvto", s_cvto);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* The active row shows what is typed; the other shows the conversion of it. */
static void cv_recompute(void)
{
    if (!s_cv_top) return;
    double in = atof(s_cvin);
    /* atof wants a '.'; the user may have typed the locale comma. */
    char norm[40];
    strlcpy(norm, s_cvin, sizeof norm);
    for (char *p = norm; *p; p++) if (*p == ',') *p = '.';
    in = atof(norm);

    int from = s_cvactive == 0 ? s_cvfrom : s_cvto;
    int to   = s_cvactive == 0 ? s_cvto   : s_cvfrom;
    double out = conv_apply(s_cvcat, from, to, in);

    char buf[40];
    conv_format(out, buf, sizeof buf, dec_sep()[0]);

    lv_obj_t *active_val = s_cvactive == 0 ? s_cv_top : s_cv_bot;
    lv_obj_t *other_val  = s_cvactive == 0 ? s_cv_bot : s_cv_top;
    lv_label_set_text(active_val, s_cvin);
    lv_label_set_text(other_val, buf);

    lv_label_set_text(s_cv_topu, conv_unit_symbol(s_cvcat, s_cvfrom));
    lv_label_set_text(s_cv_botu, conv_unit_symbol(s_cvcat, s_cvto));

    /* The row being typed is bright; the computed one is dimmed. */
    lv_obj_set_style_text_color(active_val, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_color(other_val, lv_color_hex(0x6b6b6e), LV_PART_MAIN);
}

static void cv_on_key(const char *k)
{
    os_haptic_tick();
    size_t len = strlen(s_cvin);

    if (!strcmp(k, "AC")) {
        strcpy(s_cvin, "0");
    } else if (!strcmp(k, BSP)) {
        if (len > 1) s_cvin[len - 1] = '\0';
        else strcpy(s_cvin, "0");
    } else if (!strcmp(k, "+/\xE2\x88\x92") || !strcmp(k, "+/−")) {
        if (s_cvin[0] == '-') memmove(s_cvin, s_cvin + 1, len);
        else if (strcmp(s_cvin, "0") != 0 && len + 1 < sizeof s_cvin) {
            memmove(s_cvin + 1, s_cvin, len + 1);
            s_cvin[0] = '-';
        }
    } else if (!strcmp(k, ",") || !strcmp(k, ".")) {
        if (!strchr(s_cvin, ',') && len + 1 < sizeof s_cvin) {
            strcat(s_cvin, ",");
        }
    } else if (k[0] >= '0' && k[0] <= '9' && k[1] == '\0') {
        if (!strcmp(s_cvin, "0")) s_cvin[0] = '\0';       /* replace leading 0 */
        if (len + 1 < sizeof s_cvin) strncat(s_cvin, k, 1);
    }
    /* =, %, and the operators do nothing in converter mode. */
    cv_recompute();
}

static void cv_swap_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    int t = s_cvfrom; s_cvfrom = s_cvto; s_cvto = t;
    cv_save();
    cv_recompute();
}

static void cv_picker_close(void)
{
    if (s_cv_picker) { lv_obj_delete(s_cv_picker); s_cv_picker = NULL; }
    s_cv_tabs = s_cv_list = NULL;   /* children of the picker, now gone */
}

/* which_row: 0 = the top (from) unit, 1 = the bottom (to) unit. Packed with the
 * unit index into the callback user-data. */
static void cv_pick_unit_cb(lv_event_t *e)
{
    int packed = (int)(intptr_t)lv_event_get_user_data(e);
    int which = packed >> 16, unit = packed & 0xffff;
    os_haptic_tick();
    if (which == 0) s_cvfrom = unit; else s_cvto = unit;
    cv_save();
    cv_picker_close();
    cv_recompute();
}

static void cv_pick_cat_cb(lv_event_t *e);   /* fwd */
static void cv_fill_list(void);
static void cv_picker_back_cb(lv_event_t *e) { (void)e; cv_picker_close(); }

static void cv_build_picker(int which)
{
    cv_picker_close();
    s_cv_which = which;
    /* On lv_layer_top(), not s_root: the root is a flex column, so a child there
     * lands in the flow instead of floating, which stacked the picker below the
     * keypad and left the mode menu showing through. The top layer floats above
     * everything. */
    s_cv_picker = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_cv_picker, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_cv_picker, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cv_picker, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cv_picker, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_cv_picker, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_cv_picker, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_cv_picker, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_cv_picker, 8, LV_PART_MAIN);

    /* Header: back (it covers the nav bar, so the edge-back gesture cannot help)
     * and the value being changed. */
    lv_obj_t *hdr = lv_obj_create(s_cv_picker);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hdr, 10, LV_PART_MAIN);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *back = lv_button_create(hdr);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(back, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(back, cv_picker_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT);
    lv_obj_center(bl);

    /* On the top layer the theme font does not apply, so ² ³ ′ ″ fell back to
     * LVGL's built-in font and rendered as tofu. Pin the UI font on the picker
     * root; everything under it inherits. */
    lv_obj_set_style_text_font(s_cv_picker, &aether_font_16, LV_PART_MAIN);

    /* Category tabs — a horizontal scroll of chips. Built once; a category
     * change only recolours them, so the horizontal scroll survives. */
    s_cv_tabs = lv_obj_create(s_cv_picker);
    lv_obj_set_width(s_cv_tabs, LV_PCT(100));
    lv_obj_set_height(s_cv_tabs, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_cv_tabs, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cv_tabs, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_cv_tabs, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_cv_tabs, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_cv_tabs, LV_FLEX_FLOW_ROW);
    lv_obj_set_scroll_dir(s_cv_tabs, LV_DIR_HOR);
    for (int c = 0; c < conv_category_count(); c++) {
        lv_obj_t *chip = lv_button_create(s_cv_tabs);
        lv_obj_set_height(chip, 30);
        lv_obj_set_style_radius(chip, 15, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(chip, 0, LV_PART_MAIN);
        bool on = (c == s_cvcat);
        lv_obj_set_style_bg_color(chip, lv_color_hex(on ? 0xf59f0b : 0x21262d), LV_PART_MAIN);
        lv_obj_add_event_cb(chip, cv_pick_cat_cb, LV_EVENT_CLICKED, (void *)(intptr_t)c);
        lv_obj_t *l = lv_label_create(chip);
        lv_label_set_text(l, cvcat_name(c));
        lv_obj_set_style_text_color(l, lv_color_hex(on ? 0x000000 : 0xc9d1d9), LV_PART_MAIN);
        lv_obj_center(l);
    }

    s_cv_list = lv_obj_create(s_cv_picker);
    lv_obj_set_width(s_cv_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_cv_list, 1);
    lv_obj_set_style_bg_opa(s_cv_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cv_list, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_cv_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_cv_list, LV_DIR_VER);

    cv_fill_list();

    /* Bring the active tab into view on open, so opening the picker on, say,
     * Angle does not leave its chip off the right edge. */
    lv_obj_update_layout(s_cv_tabs);
    if (s_cvcat < (int)lv_obj_get_child_count(s_cv_tabs))
        lv_obj_scroll_to_view(lv_obj_get_child(s_cv_tabs, s_cvcat), LV_ANIM_OFF);
}

/* (Re)populate the unit list for the current category. Each row shows the
 * localized name over the universal symbol, iOS-style. */
static void cv_fill_list(void)
{
    if (!s_cv_list) return;
    lv_obj_clean(s_cv_list);
    int cur = s_cv_which == 0 ? s_cvfrom : s_cvto;
    for (int u = 0; u < conv_unit_count(s_cvcat); u++) {
        lv_obj_t *row = lv_button_create(s_cv_list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 9, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(row, 1, LV_PART_MAIN);
        lv_obj_add_event_cb(row, cv_pick_unit_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)((s_cv_which << 16) | u));
        bool sel = (u == cur);

        lv_obj_t *nm = lv_label_create(row);
        lv_label_set_text(nm, cvunit_name(s_cvcat, u));
        lv_obj_set_style_text_color(nm, lv_color_hex(sel ? 0xf59f0b : 0xe6edf3), LV_PART_MAIN);

        lv_obj_t *sym = lv_label_create(row);
        lv_label_set_text(sym, conv_unit_symbol(s_cvcat, u));
        lv_obj_set_style_text_color(sym, lv_color_hex(sel ? 0xf59f0b : 0x6b7480), LV_PART_MAIN);
    }
}

static void cv_pick_cat_cb(lv_event_t *e)
{
    int c = (int)(intptr_t)lv_event_get_user_data(e);
    os_haptic_tick();
    if (c == s_cvcat) return;
    s_cvcat = c;
    s_cvfrom = 0;
    s_cvto = conv_unit_count(c) > 1 ? 1 : 0;
    strcpy(s_cvin, "0");
    s_cvactive = 0;
    cv_save();

    /* Only the chip colours and the unit list change — the tabs stay put, so
     * the horizontal scroll no longer jumps back to the start. */
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_cv_tabs); i++) {
        lv_obj_t *chip = lv_obj_get_child(s_cv_tabs, i);
        bool on = ((int)i == s_cvcat);
        lv_obj_set_style_bg_color(chip, lv_color_hex(on ? 0xf59f0b : 0x21262d), LV_PART_MAIN);
        lv_obj_t *lbl = lv_obj_get_child(chip, 0);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(on ? 0x000000 : 0xc9d1d9),
                                             LV_PART_MAIN);
    }
    cv_fill_list();
}

static void cv_unit_top_cb(lv_event_t *e) { (void)e; cv_build_picker(0); }
static void cv_unit_bot_cb(lv_event_t *e) { (void)e; cv_build_picker(1); }

/* A tappable "value  unit ⌄" row. */
static lv_obj_t *cv_row(lv_obj_t *parent, lv_obj_t **out_val, lv_obj_t **out_unit,
                        lv_event_cb_t unit_cb)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *val = lv_label_create(row);
    lv_obj_set_flex_grow(val, 1);
    lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(val, &aether_display_48, LV_PART_MAIN);
    lv_label_set_text(val, "0");

    /* The unit chip: symbol + a chevron, tap to open the picker. */
    lv_obj_t *chip = lv_button_create(row);
    lv_obj_set_height(chip, 34);
    lv_obj_set_style_bg_opa(chip, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(chip, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(chip, 4, LV_PART_MAIN);
    lv_obj_add_event_cb(chip, unit_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_flex_flow(chip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chip, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(chip, 3, LV_PART_MAIN);
    lv_obj_t *unit = lv_label_create(chip);
    lv_obj_set_style_text_color(unit, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_t *chev = lv_label_create(chip);
    lv_label_set_text(chev, LV_SYMBOL_UP LV_SYMBOL_DOWN);
    lv_obj_set_style_text_color(chev, lv_color_hex(0x8a949e), LV_PART_MAIN);

    *out_val = val;
    *out_unit = unit;
    return row;
}

static void build_converter(void)
{
    /* The two value rows, with a swap control between them. */
    s_cv_top = s_cv_bot = NULL;
    cv_row(s_root, &s_cv_top, &s_cv_topu, cv_unit_top_cb);

    lv_obj_t *mid = lv_obj_create(s_root);
    lv_obj_set_width(mid, LV_PCT(100));
    lv_obj_set_height(mid, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(mid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(mid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(mid, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(mid, 10, LV_PART_MAIN);
    lv_obj_remove_flag(mid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *swap = lv_button_create(mid);
    lv_obj_set_size(swap, 40, 34);
    lv_obj_set_style_bg_opa(swap, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(swap, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(swap, cv_swap_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *si = lv_label_create(swap);
    lv_label_set_text(si, LV_SYMBOL_UP LV_SYMBOL_DOWN);
    lv_obj_set_style_text_color(si, lv_color_hex(0xf59f0b), LV_PART_MAIN);
    lv_obj_center(si);
    lv_obj_t *line = lv_obj_create(mid);
    lv_obj_set_height(line, 1);
    lv_obj_set_flex_grow(line, 1);
    lv_obj_set_style_bg_color(line, lv_color_hex(0x2c2c2e), LV_PART_MAIN);
    lv_obj_set_style_border_width(line, 0, LV_PART_MAIN);

    cv_row(s_root, &s_cv_bot, &s_cv_botu, cv_unit_bot_cb);

    /* The keypad — reuse the basic one; cv_on_key reads the mode and routes. */
    s_keys = lv_obj_create(s_root);
    lv_obj_set_width(s_keys, LV_PCT(100));
    lv_obj_set_flex_grow(s_keys, 1);
    lv_obj_set_style_bg_opa(s_keys, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_keys, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_keys, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_keys, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_keys, 6, LV_PART_MAIN);
    lv_obj_remove_flag(s_keys, LV_OBJ_FLAG_SCROLLABLE);
    rebuild_keys();

    cv_recompute();
}

/* --- mode menu -------------------------------------------------------- */

static void set_mode(calc_mode_t m)
{
    if (m == s_mode && lv_obj_get_child_count(s_root) > 0) return;
    s_mode = m;
    s_cv_top = s_cv_bot = s_cv_topu = s_cv_botu = NULL;
    build();
}

static lv_obj_t *s_menu;   /* the backdrop holding the mode menu, or NULL */

static void menu_close(void)
{
    if (s_menu) { lv_obj_delete(s_menu); s_menu = NULL; }
}

static void menu_backdrop_cb(lv_event_t *e)
{
    /* Tap anywhere off the menu to dismiss. */
    if (lv_event_get_target(e) == s_menu) menu_close();
}

static void menu_pick_cb(lv_event_t *e)
{
    calc_mode_t m = (calc_mode_t)(intptr_t)lv_event_get_user_data(e);
    os_haptic_click();
    menu_close();
    set_mode(m);
}

static void open_mode_menu(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    menu_close();

    /* A full-screen transparent backdrop on the top layer catches the
     * outside-tap and floats the menu above the flex-laid root. */
    s_menu = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_menu, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_menu, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_menu, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_menu, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_menu, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_menu, menu_backdrop_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_text_font(s_menu, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *menu = lv_obj_create(s_menu);
    lv_obj_set_width(menu, 210);
    lv_obj_set_height(menu, LV_SIZE_CONTENT);
    lv_obj_align(menu, LV_ALIGN_TOP_RIGHT, -14, 66);
    lv_obj_set_style_bg_color(menu, lv_color_hex(0x2a2a2c), LV_PART_MAIN);
    lv_obj_set_style_radius(menu, 14, LV_PART_MAIN);
    lv_obj_set_style_border_width(menu, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(menu, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(menu, LV_FLEX_FLOW_COLUMN);

    const char *labels[3] = {T(T_MODE_BASIC), T(T_MODE_SCI), T(T_MODE_CONV)};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *it = lv_button_create(menu);
        lv_obj_set_width(it, LV_PCT(100));
        lv_obj_set_style_bg_opa(it, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_color(it, lv_color_hex(0x3a3a3c), LV_PART_MAIN | LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(it, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(it, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(it, 8, LV_PART_MAIN);
        lv_obj_add_event_cb(it, menu_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_set_flex_flow(it, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(it, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(it, 10, LV_PART_MAIN);
        lv_obj_t *l = lv_label_create(it);
        lv_label_set_text(l, labels[i]);
        lv_obj_set_style_text_color(l, lv_color_hex(i == (int)s_mode ? 0xf59f0b : 0xffffff),
                                    LV_PART_MAIN);
    }
}

/* Build the current mode's screen from scratch. Called on open, on a mode
 * change, and on rotation, so it must be idempotent — it cleans the root first. */
static void build(void)
{
    if (!s_root) return;
    cv_picker_close();
    menu_close();
    lv_obj_clean(s_root);
    s_display = s_modelbl = s_keys = NULL;
    s_cv_top = s_cv_bot = s_cv_topu = s_cv_botu = s_cv_picker = NULL;

    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_root, 4, LV_PART_MAIN);

    lv_obj_t *bar = lv_obj_create(s_root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    /* History only makes sense in the calculator modes. */
    if (s_mode != MODE_CONV) round_button(bar, AETHER_SYM_HISTORY, open_history);
    else                     lv_obj_add_flag(lv_obj_create(bar), LV_OBJ_FLAG_HIDDEN);
    round_button(bar, AETHER_SYM_CALC, open_mode_menu);

    if (s_mode == MODE_CONV) {
        build_converter();
        return;
    }

    s_display = lv_label_create(s_root);
    lv_obj_set_width(s_display, LV_PCT(100));
    lv_obj_set_style_text_align(s_display, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_display, &aether_display_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_display, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_text(s_display, "0");

    s_modelbl = lv_label_create(s_root);
    lv_obj_set_width(s_modelbl, LV_PCT(100));
    lv_obj_set_style_text_color(s_modelbl, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_set_style_opa(s_modelbl, s_scientific ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);

    s_keys = lv_obj_create(s_root);
    lv_obj_set_width(s_keys, LV_PCT(100));
    lv_obj_set_flex_grow(s_keys, 1);
    lv_obj_set_style_bg_opa(s_keys, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_keys, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_keys, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_keys, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_keys, 6, LV_PART_MAIN);
    lv_obj_remove_flag(s_keys, LV_OBJ_FLAG_SCROLLABLE);

    rebuild_keys();
    refresh_display();
}

static void on_create(lv_obj_t *root)
{
    load_prefs();
    s_mode = MODE_BASIC;   /* always open basic */
    clear_all();
    s_mem = 0;
    s_mem_set = false;
    s_nhist = 0;
    s_root = root;
    s_histpanel = NULL;
    s_was_landscape = lv_display_get_horizontal_resolution(NULL) >
                      lv_display_get_vertical_resolution(NULL);

    lv_obj_set_style_bg_color(root, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);

    build();
}

static void on_destroy(void)
{
    /* Overlays live on lv_layer_top(), which outlives the app root, so they
     * must be torn down explicitly or they leak onto the next screen. */
    cv_picker_close();
    menu_close();
    /* History is session-only: it goes when the app does. */
    s_nhist = 0;
    s_root = s_display = s_modelbl = s_keys = s_histpanel = NULL;
    s_cv_top = s_cv_bot = s_cv_topu = s_cv_botu = NULL;
    clear_all();
}

static const char *name(void) { return T(T_NAME); }

static const os_app_t APP = {
    .id = "calculator",
    .name = name,
    .icon = AETHER_SYM_CALC,
    .color = 0x495057,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_calculator_register(void) { os_app_register(&APP); }
