/*
 * Cheat sheets: the reference tables that need no translation (docs/apps/CHEATSHEETS.md).
 * Included by cheatsheets.c only; the translated names are looked up there.
 *
 * Sources: ICAO Annex 10 vol. II and the ITU Radio Regulations (spelling
 * alphabet), ITU-R M.1677-1 (Morse), RFC 9110 and the IANA registry (HTTP),
 * the World Meteorological Organization's Beaufort table in knots and km/h,
 * ERC/REC 70-03 and FCC 47 CFR 15 (ISM), the IARU band plans (amateur bands),
 * ICAO Annex 10 and Doc 4444 (squawk codes).
 */
#pragma once

#include <stdint.h>

/* Morse: '.' is a dot and '-' a dash; the screen draws them as · and –. */
typedef struct {
    const char *sign;
    const char *code;
} cs_morse_t;

static const cs_morse_t MORSE_LETTERS[] = {
    {"A", ".-"},   {"B", "-..."}, {"C", "-.-."}, {"D", "-.."},  {"E", "."},    {"F", "..-."}, {"G", "--."},
    {"H", "...."}, {"I", ".."},   {"J", ".---"}, {"K", "-.-"},  {"L", ".-.."}, {"M", "--"},   {"N", "-."},
    {"O", "---"},  {"P", ".--."}, {"Q", "--.-"}, {"R", ".-."},  {"S", "..."},  {"T", "-"},    {"U", "..-"},
    {"V", "...-"}, {"W", ".--"},  {"X", "-..-"}, {"Y", "-.--"}, {"Z", "--.."},
};

static const cs_morse_t MORSE_DIGITS[] = {
    {"1", ".----"}, {"2", "..---"}, {"3", "...--"}, {"4", "....-"}, {"5", "....."},
    {"6", "-...."}, {"7", "--..."}, {"8", "---.."}, {"9", "----."}, {"0", "-----"},
};

static const cs_morse_t MORSE_PUNCT[] = {
    {".", ".-.-.-"}, {",", "--..--"}, {":", "---..."}, {"?", "..--.."}, {"'", ".----."},
    {"-", "-....-"}, {"/", "-..-."},  {"(", "-.--."},   {")", "-.--.-"}, {"\"", ".-..-."}, {"=", "-...-"},
    {"+", ".-.-."},  {"\xC3\x97", "-..-"}, {"@", ".--.-."},
};

/* Procedural signals; `name` is a T_M_* string id, so it is set in cheatsheets.c. */
static const cs_morse_t MORSE_PRO[] = {
    {"VE", "...-."}, {"HH", "........"}, {"K", "-.-"}, {"AS", ".-..."},
    {"SK", "...-.-"}, {"CT", "-.-.-"}, {"AR", ".-.-."}, {"SOS", "...---..."},
};

/* ICAO radiotelephony spelling alphabet and digits. */
static const char *const NATO_WORDS[36] = {
    "Alfa", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf", "Hotel", "India", "Juliett",
    "Kilo", "Lima", "Mike", "November", "Oscar", "Papa", "Quebec", "Romeo", "Sierra", "Tango",
    "Uniform", "Victor", "Whiskey", "X-ray", "Yankee", "Zulu",
    "Zero", "Wun", "Too", "Tree", "Fower", "Fife", "Six", "Seven", "Ait", "Niner",
};

static const char *const ASCII_CTRL[33] = {
    "NUL", "SOH", "STX", "ETX", "EOT", "ENQ", "ACK", "BEL", "BS",  "HT",  "LF", "VT", "FF", "CR", "SO", "SI",
    "DLE", "DC1", "DC2", "DC3", "DC4", "NAK", "SYN", "ETB", "CAN", "EM",  "SUB", "ESC", "FS", "GS", "RS", "US",
    "SP",
};

/* Beaufort: wind speed ranges, knots and km/h. */
static const char *const BFT_KN[13] = {
    "<1", "1\xE2\x80\x93" "3", "4\xE2\x80\x93" "6", "7\xE2\x80\x93" "10", "11\xE2\x80\x93" "16", "17\xE2\x80\x93" "21",
    "22\xE2\x80\x93" "27", "28\xE2\x80\x93" "33", "34\xE2\x80\x93" "40", "41\xE2\x80\x93" "47", "48\xE2\x80\x93" "55",
    "56\xE2\x80\x93" "63", "\xE2\x89\xA5" "64",
};
static const char *const BFT_KMH[13] = {
    "<1", "1\xE2\x80\x93" "5", "6\xE2\x80\x93" "11", "12\xE2\x80\x93" "19", "20\xE2\x80\x93" "28", "29\xE2\x80\x93" "38",
    "39\xE2\x80\x93" "49", "50\xE2\x80\x93" "61", "62\xE2\x80\x93" "74", "75\xE2\x80\x93" "88", "89\xE2\x80\x93" "102",
    "103\xE2\x80\x93" "117", "\xE2\x89\xA5" "118",
};

/* HTTP status codes, in the names of RFC 9110 and the IANA registry; 418 is
 * RFC 2324's name, which the registry keeps as "(Unused)". */
typedef struct {
    uint16_t code;
    const char *name;
} cs_http_t;

static const cs_http_t HTTP[] = {
    {100, "Continue"}, {101, "Switching Protocols"}, {102, "Processing"}, {103, "Early Hints"},
    {200, "OK"}, {201, "Created"}, {202, "Accepted"}, {203, "Non-Authoritative Information"},
    {204, "No Content"}, {205, "Reset Content"}, {206, "Partial Content"}, {207, "Multi-Status"},
    {208, "Already Reported"}, {226, "IM Used"},
    {300, "Multiple Choices"}, {301, "Moved Permanently"}, {302, "Found"}, {303, "See Other"},
    {304, "Not Modified"}, {305, "Use Proxy"}, {307, "Temporary Redirect"}, {308, "Permanent Redirect"},
    {400, "Bad Request"}, {401, "Unauthorized"}, {402, "Payment Required"}, {403, "Forbidden"},
    {404, "Not Found"}, {405, "Method Not Allowed"}, {406, "Not Acceptable"},
    {407, "Proxy Authentication Required"}, {408, "Request Timeout"}, {409, "Conflict"}, {410, "Gone"},
    {411, "Length Required"}, {412, "Precondition Failed"}, {413, "Content Too Large"},
    {414, "URI Too Long"}, {415, "Unsupported Media Type"}, {416, "Range Not Satisfiable"},
    {417, "Expectation Failed"}, {418, "I'm a teapot"}, {421, "Misdirected Request"},
    {422, "Unprocessable Content"}, {423, "Locked"}, {424, "Failed Dependency"}, {425, "Too Early"},
    {426, "Upgrade Required"}, {428, "Precondition Required"}, {429, "Too Many Requests"},
    {431, "Request Header Fields Too Large"}, {451, "Unavailable For Legal Reasons"},
    {500, "Internal Server Error"}, {501, "Not Implemented"}, {502, "Bad Gateway"},
    {503, "Service Unavailable"}, {504, "Gateway Timeout"}, {505, "HTTP Version Not Supported"},
    {506, "Variant Also Negotiates"}, {507, "Insufficient Storage"}, {508, "Loop Detected"},
    {510, "Not Extended"}, {511, "Network Authentication Required"},
};

/* ISM rows: a heading band, then range / power / duty. A NULL range is a
 * note row whose text is `power`. Written with '.' decimals; the screen turns
 * them into ',' outside English. */
typedef struct {
    uint8_t band;       /* 0 433 MHz, 1 868 MHz, 2 915 MHz, 3 2.4 GHz */
    const char *range;
    const char *power;
    const char *duty;
} cs_ism_t;

static const char *const ISM_BAND[4] = {"433 MHz", "868 MHz", "915 MHz", "2.4 GHz"};

/* ERC/REC 70-03 annexes 1 and 3, as harmonised by Commission Decision
 * 2006/771/EC (amended by (EU) 2019/1345): rows 44b and 45c (433 MHz; the
 * 100 % row is 434.04-434.79 MHz only), 48, 50, 54, 56a/56b (868 MHz) and 57c
 * (2.4 GHz wideband data). The 868 MHz duty cycles are the alternative to the
 * spectrum-access techniques the decision also allows. */
static const cs_ism_t ISM_EU[] = {
    {0, "433.05\xE2\x80\x93" "434.79", "10 mW", "<10 %"},
    {0, "434.04\xE2\x80\x93" "434.79\n\xE2\x89\xA4" "25 kHz", "10 mW", "100 %"},
    {1, "868.0\xE2\x80\x93" "868.6", "25 mW", "1 %"},
    {1, "868.7\xE2\x80\x93" "869.2", "25 mW", "0.1 %"},
    {1, "869.4\xE2\x80\x93" "869.65", "500 mW", "10 %"},
    {1, "869.7\xE2\x80\x93" "870.0", "25 mW", "1 %"},
    {1, "869.7\xE2\x80\x93" "870.0", "5 mW", "100 %"},
    {2, NULL, NULL, NULL},
    {3, "2400\xE2\x80\x93" "2483.5", "100 mW", "100 %"},
};

/* FCC 47 CFR 15.247 and 15.249. */
static const cs_ism_t ISM_US[] = {
    {0, NULL, NULL, NULL},
    {1, NULL, NULL, NULL},
    {2, "902\xE2\x80\x93" "928", "1 W", "100 %"},
    {3, "2400\xE2\x80\x93" "2483.5", "1 W", "100 %"},
};

/* Amateur band edges in the IARU Region 1 and Region 2 band plans. National
 * rules differ: Region 1 6 m is 50-52 MHz where allocated, and Region 2 70 cm
 * is 420-450 MHz in the US but 430-440 MHz in the ITU table. */
typedef struct {
    const char *band;
    const char *r1;
    const char *r2;
    uint8_t tag; /* 0 HF, 1 VHF, 2 UHF */
} cs_ham_t;

#define EN "\xE2\x80\x93"
static const cs_ham_t HAM[] = {
    {"160 m", "1.810" EN "2.000", "1.800" EN "2.000", 0},
    {"80 m", "3.500" EN "3.800", "3.500" EN "4.000", 0},
    {"40 m", "7.000" EN "7.200", "7.000" EN "7.300", 0},
    {"30 m", "10.100" EN "10.150", "10.100" EN "10.150", 0},
    {"20 m", "14.000" EN "14.350", "14.000" EN "14.350", 0},
    {"17 m", "18.068" EN "18.168", "18.068" EN "18.168", 0},
    {"15 m", "21.000" EN "21.450", "21.000" EN "21.450", 0},
    {"12 m", "24.890" EN "24.990", "24.890" EN "24.990", 0},
    {"10 m", "28.000" EN "29.700", "28.000" EN "29.700", 0},
    {"6 m", "50" EN "52", "50" EN "54", 1},
    {"2 m", "144" EN "146", "144" EN "148", 1},
    {"70 cm", "430" EN "440", "420" EN "450", 2},
    {"23 cm", "1240" EN "1300", "1240" EN "1300", 2},
};
#undef EN

/* Resistor colours as drawn. */
static const uint32_t RES_HEX[12] = {
    0x000000, 0x6b3b1a, 0xe03131, 0xf08c00, 0xfcc419, 0x2f9e44,
    0x1c7ed6, 0x9c36b5, 0x868e96, 0xf1f3f5, 0xc9a227, 0xc0c0c0,
};

/* The multiplier of each colour, as printed in the tables. */
static const char *const RES_MULT[12] = {
    "\xC3\x97" "1", "\xC3\x97" "10", "\xC3\x97" "100", "\xC3\x97" "1 k", "\xC3\x97" "10 k", "\xC3\x97" "100 k",
    "\xC3\x97" "1 M", "\xC3\x97" "10 M", "\xC3\x97" "100 M", "\xC3\x97" "1 G", "\xC3\x97" "0.1", "\xC3\x97" "0.01",
};
