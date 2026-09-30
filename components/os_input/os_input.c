#include "os_input.h"

#include "board.h"
#include "nvs.h"
#include "os_power.h"

#include <string.h>

#include "aether_emoji.h"
#include "aether_font.h"
#include "emoji.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_ui.h"

/* The keyboard is sized as a fraction of the screen, not a constant: rotating
 * to landscape leaves only ~464 px of content, where a fixed 420 px keyboard
 * would bury the field it exists to fill. Clamped so it stays usable at both
 * ends (portrait lands on KB_MAX, landscape on ~227). */
#define KB_PCT 42
#define KB_MIN 190
#define KB_MAX 420

static int kb_height(void)
{
    int h = (int)lv_display_get_vertical_resolution(NULL) * KB_PCT / 100;
    if (h < KB_MIN) h = KB_MIN;
    if (h > KB_MAX) h = KB_MAX;
    return h;
}

static lv_obj_t *s_keyboard;
static os_kb_mode_t s_kb_mode = OS_KB_BOTH;
static void (*s_key_action)(int key);
static bool (*s_key_sink)(int key, char ch);
static lv_timer_t *s_key_timer;

/* EVERY BOUND FIELD IN ONE GROUP, which is what makes Tab mean anything: it is
 * the OS's list of "places text can go, in the order they were built". Nothing
 * drives it with an indev -- focus still arrives by touch -- so the group is
 * used for its ORDER and for the focused state the cursor is drawn from.
 * LVGL removes a deleted object from its group by itself. */
static lv_group_t *s_group;

/* Auto-repeat. A keyboard whose Backspace deletes one character per press is a
 * keyboard you cannot correct a line with, and the same is true of an arrow you
 * have to tap forty times. The matrix reports press AND release, so "still
 * held" is knowable rather than guessed. */
static board_key_t s_held;
static char        s_held_ch;
static uint32_t    s_repeat_at;
#define REPEAT_DELAY_MS 450
#define REPEAT_EVERY_MS 55

/* THE GROUP IS THE TRUTH, and the keyboard's binding is the fallback.
 *
 * They can disagree, and it took a three-field form to show it: LVGL focuses
 * the first object added to an empty group, so a form arrives with its first
 * field focused and a cursor in it -- while lv_keyboard is bound to nothing,
 * because nobody has tapped. Reading only the keyboard meant the physical
 * keyboard typed into a field that was visibly waiting for it.
 *
 * Click-focus does not update the group either, so the handlers below push the
 * touch into it. One place decides, and the cursor is drawn from the same
 * state the characters go to. */
static lv_obj_t *focused_ta(void)
{
    if (s_group) {
        lv_obj_t *g = lv_group_get_focused(s_group);
        if (g && lv_obj_check_type(g, &lv_textarea_class)) return g;
    }
    return s_keyboard ? lv_keyboard_get_textarea(s_keyboard) : NULL;
}

/* Keep the group pointing at whatever the finger just focused. Guarded,
 * because focusing the already-focused object would send the events again. */
static void group_follow(lv_obj_t *ta)
{
    if (s_group == NULL || lv_group_get_focused(s_group) == ta) return;
    lv_group_focus_obj(ta);
}

static lv_obj_t *s_popover;   /* iOS-style accent picker, spawned on long-press */
static uint32_t  s_active_btn = LV_BUTTONMATRIX_BUTTON_NONE;
static bool      s_long_fired;
static bool      s_inserted;   /* the press put a character in, and it can be taken back */

/* ==========================================================================
 * 1. Layouts — real per-language maps (QWERTY / AZERTY / QWERTZ), iOS-like.
 *    Case switch uses the arrow glyph (LV_SYMBOL_UP/DOWN); "123"/"abc" swap
 *    the symbol page. All handled by keyboard_event() below (the stock
 *    lv_keyboard handler is removed so we own insertion timing).
 * ========================================================================== */

/* The bottom-right key is the only one whose label changes at runtime: a
 * single-line field gets a "done" tick, a note gets a newline. Every language
 * map points at this one buffer, so swapping it swaps all of them — the
 * alternative was duplicating twelve maps for one key. */
static char s_action_key[8] = LV_SYMBOL_OK;
static bool s_multiline;      /* the focused field accepts newlines */

#define BOTTOM_LETTERS "123", AETHER_EMOJI_KEY, ",", " ", ".", s_action_key, ""
#define BOTTOM_SYMBOLS "abc", AETHER_EMOJI_KEY, ",", " ", ".", s_action_key, ""

/* --- English / Italian (QWERTY) --- */
static const char *const map_en_lc[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};
static const char *const map_en_uc[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};
static const lv_buttonmatrix_ctrl_t ctrl_en[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 1, 1, 1, 1, 1, 2,
    2, 1, 1, 4, 1, 2};

/* --- Spanish (QWERTY + ñ) --- */
static const char *const map_es_lc[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "ñ", "\n",
    LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};
static const char *const map_es_uc[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "Ñ", "\n",
    LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};

/* --- Portuguese (QWERTY + ç) --- */
static const char *const map_pt_lc[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "ç", "\n",
    LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};
static const char *const map_pt_uc[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "Ç", "\n",
    LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};

/* --- French (AZERTY + ç) --- */
static const char *const map_fr_lc[] = {
    "a", "z", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "q", "s", "d", "f", "g", "h", "j", "k", "l", "m", "\n",
    LV_SYMBOL_UP, "w", "x", "c", "v", "b", "n", "ç", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};
static const char *const map_fr_uc[] = {
    "A", "Z", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "Q", "S", "D", "F", "G", "H", "J", "K", "L", "M", "\n",
    LV_SYMBOL_DOWN, "W", "X", "C", "V", "B", "N", "Ç", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};

/* Shared ctrl for the 10/10/9/5 pages (ES, PT, FR). */
static const lv_buttonmatrix_ctrl_t ctrl_10[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 1, 1, 1, 1, 1, 2,
    2, 1, 1, 4, 1, 2};

/* --- German (QWERTZ + ä ö ü ß) --- */
static const char *const map_de_lc[] = {
    "q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "ü", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "ö", "ä", "\n",
    LV_SYMBOL_UP, "y", "x", "c", "v", "b", "n", "m", "ß", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};
static const char *const map_de_uc[] = {
    "Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "Ü", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "Ö", "Ä", "\n",
    LV_SYMBOL_DOWN, "Y", "X", "C", "V", "B", "N", "M", "ß", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_LETTERS};
static const lv_buttonmatrix_ctrl_t ctrl_de[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 1, 1, 1, 1, 1, 1, 2,
    2, 1, 1, 4, 1, 2};

/* --- Symbols / numbers (shared, two pages like iOS) ---
 *
 * One page cannot hold the set. The old single page had no brace, bracket,
 * backslash, pipe, tilde, angle bracket or equals — which made a URL template
 * like https://…/{z}/{x}/{y}.jpg literally impossible to type, and that is
 * exactly what the Maps tile field asks for. Splitting into "123" and "#+="
 * follows iOS, and the second page is where the programmer's punctuation
 * lives.
 *
 * Every glyph here is checked against aether_font_16's ranges: ASCII covers
 * the brackets and operators, Latin-1 the pound and yen, and the currency and
 * general-punctuation ranges the euro and bullet. */
static const char *const map_sym[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "-", "/", ":", ";", "(", ")", "€", "&", "@", "\"", "\n",
    "#+=", ".", ",", "?", "!", "'", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_SYMBOLS};
static const lv_buttonmatrix_ctrl_t ctrl_sym[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 1, 1, 1, 2,
    2, 1, 1, 4, 1, 2};

static const char *const map_sym2[] = {
    "[", "]", "{", "}", "#", "%", "^", "*", "+", "=", "\n",
    "_", "\\", "|", "~", "<", ">", "$", "£", "¥", "•", "\n",
    "123", ".", ",", "?", "!", "'", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_SYMBOLS};
static const lv_buttonmatrix_ctrl_t ctrl_sym2[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 1, 1, 1, 2,
    2, 1, 1, 4, 1, 2};

/* --- Numeric keypad (PIN and number fields) --- */
static const char *const map_num[] = {
    "1", "2", "3", "\n",
    "4", "5", "6", "\n",
    "7", "8", "9", "\n",
    LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, ""};
static const lv_buttonmatrix_ctrl_t ctrl_num[] = {
    1, 1, 1,
    1, 1, 1,
    1, 1, 1,
    1, 1, 1};

/* --- Emoji picker (LV_KEYBOARD_MODE_USER_2) ---
 *
 * Built at runtime rather than written out, because the contents come from
 * aether_emoji_palette[] — the same generated list that produced the images. A
 * hand-written map here could offer a glyph the build does not carry, and it
 * would draw as an empty box with nothing to explain why.
 *
 * EMOJI_COLS wide. The set does not divide evenly, so the last row is padded
 * with hidden buttons: LVGL still gives them their share of the width, which
 * keeps every emoji the same size instead of stretching the short row. */
#define EMOJI_COLS 9
#define AETHER_EMOJI_MAX 64   /* generous: the palette is generated, not fixed */

static const char       *emoji_map[AETHER_EMOJI_MAX + 16];
static lv_buttonmatrix_ctrl_t emoji_ctrl[AETHER_EMOJI_MAX + 8];
static const char       *emoji_map2[AETHER_EMOJI_MAX + 16];
static lv_buttonmatrix_ctrl_t emoji_ctrl2[AETHER_EMOJI_MAX + 8];
static const char       *emoji_map3[AETHER_EMOJI_MAX + 16];
static lv_buttonmatrix_ctrl_t emoji_ctrl3[AETHER_EMOJI_MAX + 8];

/* Three pages rather than one long one. A hundred and thirty glyphs on a screen
 * is a search, not a choice, and a picker you have to read is slower than the
 * keyboard it was meant to save you from. Page 1 is what a mesh conversation
 * needs — an answer, a problem, a place; page 2 is what a person needs; page 3
 * is what a mesh says about itself — the hop-count keypad, a tower, solar. The
 * arrows step between them: one on the ends, two in the middle, always at the
 * same place in the bottom row. */
static void build_one_emoji_map(const char *const *palette, uint16_t count,
                                const char **map, lv_buttonmatrix_ctrl_t *ctrl,
                                const char *prev, const char *next)
{
    uint16_t n = count;
    if (n > AETHER_EMOJI_MAX) n = AETHER_EMOJI_MAX;

    const uint16_t rows = (uint16_t)((n + EMOJI_COLS - 1) / EMOJI_COLS);
    const uint16_t slots = (uint16_t)(rows * EMOJI_COLS);

    uint16_t m = 0, c = 0;
    for (uint16_t i = 0; i < slots; i++) {
        map[m++] = (i < n) ? palette[i] : " ";
        ctrl[c++] = (i < n) ? 1
                            : (lv_buttonmatrix_ctrl_t)(1 | LV_BUTTONMATRIX_CTRL_HIDDEN);
        if ((i + 1) % EMOJI_COLS == 0) map[m++] = "\n";
    }
    /* Same furniture as every other page, so leaving the picker is where the
     * thumb already expects it to be. The step arrows take their width from the
     * space bar, which is the one key with room to give: 4 units with one
     * arrow, 3 with two, so the row is 9 wide either way. */
    map[m++] = "abc";                   ctrl[c++] = 2;
    if (prev) { map[m++] = prev;        ctrl[c++] = 1; }
    if (next) { map[m++] = next;        ctrl[c++] = 1; }
    map[m++] = " ";                     ctrl[c++] = (prev && next) ? 3 : 4;
    map[m++] = LV_SYMBOL_BACKSPACE;     ctrl[c++] = 2;
    map[m] = "";
}

static void build_emoji_map(void)
{
    build_one_emoji_map(aether_emoji_palette, aether_emoji_palette_len,
                        emoji_map, emoji_ctrl, NULL, LV_SYMBOL_RIGHT);
    build_one_emoji_map(aether_emoji_palette2, aether_emoji_palette2_len,
                        emoji_map2, emoji_ctrl2, LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT);
    build_one_emoji_map(aether_emoji_palette3, aether_emoji_palette3_len,
                        emoji_map3, emoji_ctrl3, LV_SYMBOL_LEFT, NULL);
}

/* The picker draws its keys in the 28 px emoji face; everything else stays on
 * the UI font. Both faces carry identical metrics, so "abc" and the backspace
 * land in the same place on either page. */
static void set_mode(lv_keyboard_mode_t mode)
{
    lv_obj_set_style_text_font(s_keyboard,
                               (mode == LV_KEYBOARD_MODE_USER_2 ||
                                mode == LV_KEYBOARD_MODE_USER_3 ||
                                mode == LV_KEYBOARD_MODE_USER_4) ? emoji_font_key()
                                                               : &aether_font_16,
                               0);
    lv_keyboard_set_mode(s_keyboard, mode);
}

static void apply_language_map(os_lang_t lang)
{
    if (!s_keyboard) return;
    lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_2, emoji_map, emoji_ctrl);
    lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_3, emoji_map2, emoji_ctrl2);
    lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_4, emoji_map3, emoji_ctrl3);
    /* Both symbol pages are language-independent, but they carry the shared
     * action key, whose glyph flips between "done" and newline — so they are
     * re-applied here with the letter maps rather than once at init. */
    lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_SPECIAL, map_sym, ctrl_sym);
    lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_1, map_sym2, ctrl_sym2);

    switch (lang) {
        case OS_LANG_ES:
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER, map_es_lc, ctrl_10);
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_UPPER, map_es_uc, ctrl_10);
            break;
        case OS_LANG_PT:
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER, map_pt_lc, ctrl_10);
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_UPPER, map_pt_uc, ctrl_10);
            break;
        case OS_LANG_FR:
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER, map_fr_lc, ctrl_10);
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_UPPER, map_fr_uc, ctrl_10);
            break;
        case OS_LANG_DE:
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER, map_de_lc, ctrl_de);
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_UPPER, map_de_uc, ctrl_de);
            break;
        default:  /* EN, IT — plain QWERTY, accents via long-press */
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER, map_en_lc, ctrl_en);
            lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_TEXT_UPPER, map_en_uc, ctrl_en);
            break;
    }
}

/* ==========================================================================
 * 2. Long-press accent popover (á à â …). The base letter is a single ASCII
 *    char in the map, so we switch on it. The UI font carries Latin-1
 *    (0xA0-0xFF) plus œ/Œ (0x152/0x153) for French.
 * ========================================================================== */
static const char *acc_a_lc[] = {"á", "à", "â", "ä", "ã", "å", "æ", ""};
static const char *acc_e_lc[] = {"é", "è", "ê", "ë", ""};
static const char *acc_i_lc[] = {"í", "ì", "î", "ï", ""};
static const char *acc_o_lc[] = {"ó", "ò", "ô", "ö", "õ", "œ", ""};
static const char *acc_u_lc[] = {"ú", "ù", "û", "ü", ""};
static const char *acc_n_lc[] = {"ñ", ""};
static const char *acc_c_lc[] = {"ç", ""};
static const char *acc_a_uc[] = {"Á", "À", "Â", "Ä", "Ã", "Å", "Æ", ""};
static const char *acc_e_uc[] = {"É", "È", "Ê", "Ë", ""};
static const char *acc_i_uc[] = {"Í", "Ì", "Î", "Ï", ""};
static const char *acc_o_uc[] = {"Ó", "Ò", "Ô", "Ö", "Õ", "Œ", ""};
static const char *acc_u_uc[] = {"Ú", "Ù", "Û", "Ü", ""};
static const char *acc_n_uc[] = {"Ñ", ""};
static const char *acc_c_uc[] = {"Ç", ""};

static const char **accents_for(const char *txt)
{
    if (!txt || strlen(txt) != 1) return NULL;
    switch (txt[0]) {
        case 'a': return acc_a_lc;  case 'A': return acc_a_uc;
        case 'e': return acc_e_lc;  case 'E': return acc_e_uc;
        case 'i': return acc_i_lc;  case 'I': return acc_i_uc;
        case 'o': return acc_o_lc;  case 'O': return acc_o_uc;
        case 'u': return acc_u_lc;  case 'U': return acc_u_uc;
        case 'n': return acc_n_lc;  case 'N': return acc_n_uc;
        case 'c': return acc_c_lc;  case 'C': return acc_c_uc;
        default:  return NULL;
    }
}

static void close_popover(void)
{
    if (s_popover) {
        lv_obj_delete(s_popover);
        s_popover = NULL;
    }
}

static void popover_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    lv_obj_t *btnm = lv_event_get_target(e);
    uint32_t id = lv_buttonmatrix_get_selected_button(btnm);
    const char *txt = lv_buttonmatrix_get_button_text(btnm, id);
    lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);
    if (ta && txt && txt[0]) { lv_textarea_add_text(ta, txt); os_haptic_tick(); }
    close_popover();
}

static void spawn_accent_popover(const char **accents)
{
    close_popover();

    int count = 0;
    while (accents[count][0] != '\0') count++;
    if (count == 0) return;

    s_popover = lv_buttonmatrix_create(lv_layer_top());
    lv_buttonmatrix_set_map(s_popover, (const char **)accents);
    lv_obj_set_click_focusable(s_popover, false);

    /* Pin the UI font. An object on lv_layer_top() does NOT inherit the
     * display theme's font — it falls back to LVGL's Montserrat, which carries
     * no Latin-1 at all, so every single accent this popover exists to offer
     * drew as an empty box. lv_keyboard escapes it only because its own theme
     * style names a font; a bare button matrix has no such style. */
    lv_obj_set_style_text_font(s_popover, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_popover, &aether_font_16, LV_PART_ITEMS);

    lv_obj_set_style_bg_color(s_popover, lv_color_hex(0x2d333b), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_popover, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_popover, lv_color_hex(0x444c56), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_popover, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_popover, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_popover, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_popover, 4, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_popover, 24, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(s_popover, LV_OPA_40, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_popover, lv_color_hex(0x1f6feb), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(s_popover, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_popover, lv_color_hex(0xffffff), LV_PART_ITEMS);
    lv_obj_set_style_radius(s_popover, 8, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(s_popover, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_PRESSED);

    const int btn_w = 46, h = 60;
    int w = btn_w * count + 4 * (count + 1);
    lv_obj_set_size(s_popover, w, h);

    /* Float above the finger that opened it. */
    lv_point_t p = {LV_HOR_RES / 2, LV_VER_RES};
    lv_indev_t *indev = lv_indev_active();
    if (indev) lv_indev_get_point(indev, &p);

    lv_coord_t x = p.x - w / 2;
    lv_coord_t y = p.y - h - 24;
    if (x < 8) x = 8;
    if (x + w > LV_HOR_RES - 8) x = LV_HOR_RES - w - 8;
    if (y < 8) y = 8;
    lv_obj_set_pos(s_popover, x, y);

    lv_obj_add_event_cb(s_popover, popover_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ==========================================================================
 * 3. Keyboard driving (our own handler, so tap = base char, hold = accents).
 * ========================================================================== */
/* Whoever wants to know how much room the keyboard is taking. */
static void (*s_kb_cb)(int32_t);
static int32_t s_kb_shown;

void os_input_set_kb_cb(void (*fn)(int32_t height))
{
    s_kb_cb = fn;
    /* Told immediately, so a screen created while the keyboard is already up
     * does not have to wait for it to be lowered and raised again. */
    if (fn != NULL) fn(s_kb_shown);
}

static void show_kb(bool show)
{
    /* THE ONE PLACE THE DRAWN KEYBOARD GOES UP, which is why the setting is
     * enforced here rather than in each of the three focus handlers -- three
     * copies of a rule is three chances for one of them to be forgotten. */
    if (show && s_kb_mode == OS_KB_PHYSICAL) return;
    if (show) {
        /* Re-measure on every raise: the device may have been rotated while
         * the keyboard was down. */
        lv_obj_set_height(s_keyboard, kb_height());
        lv_obj_align(s_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_hidden(s_keyboard, false);
        s_kb_shown = kb_height();
    } else {
        close_popover();
        lv_obj_set_hidden(s_keyboard, true);
        s_kb_shown = 0;
    }
    if (s_kb_cb != NULL) s_kb_cb(s_kb_shown);
}

/* PUT THE FIELD WHERE THE PERSON CAN SEE IT.
 *
 * The keyboard lives on lv_layer_top() and covers the bottom 42% of the screen.
 * LVGL knows nothing about that -- layer_top is outside every screen's layout,
 * so a scrollable container has no idea part of it just became invisible, and
 * lv_obj_scroll_to_view() considers a field "in view" while it is behind the
 * keys.
 *
 * REPORTED AS "the keyboard opens but I cannot see what I am typing", on the
 * share-a-network field, which sits near the bottom of a long settings screen.
 * Every field low on a scrolling screen has the same problem and always did;
 * the ones written so far happened to sit high enough.
 *
 * So: after raising the keyboard, if the field is behind it, scroll the nearest
 * ancestor that CAN scroll until it is not. It is done here rather than in each
 * screen for the same reason unbind_if_current() is -- a screen that forgets
 * this is a screen somebody types into blind, and screens are written often. */
#define REVEAL_GAP 12          /* a little air under the field, not none */

static void reveal_focused(lv_obj_t *ta)
{
    if (s_keyboard == NULL || ta == NULL) return;

    /* Without this the coordinates are the previous frame's, and on the frame a
     * screen is built that means they are all zero. */
    lv_obj_update_layout(lv_screen_active());

    const int32_t kb_top = (int32_t)lv_display_get_vertical_resolution(NULL) - kb_height();

    lv_area_t a;
    lv_obj_get_coords(ta, &a);
    const int32_t over = a.y2 + REVEAL_GAP - kb_top;
    if (over <= 0) return;                       /* already clear of the keys */

    for (lv_obj_t *p = lv_obj_get_parent(ta); p != NULL; p = lv_obj_get_parent(p)) {
        if (!lv_obj_is_scrollable(p)) continue;
        /* Only a container that actually has somewhere to go. Asking one that
         * is already at its end to scroll does nothing and hides the fact that
         * the field cannot be revealed at all. */
        if (lv_obj_get_scroll_bottom(p) <= 0) continue;
        const int32_t room = lv_obj_get_scroll_bottom(p);
        lv_obj_scroll_by(p, 0, -(over < room ? over : room), LV_ANIM_ON);
        return;
    }
}

/* Backspace removes what a person SEES as one character, not one codepoint. A
 * keycap is three ("2" U+FE0F U+20E3), a flag two, a person with a skin tone or
 * a joined sign two to four, and LVGL's own delete takes one at a time -- so a
 * finger on backspace would strip the invisible parts first and look as though
 * nothing happened, and leave a bare digit behind. Ordinary text is one
 * codepoint and behaves exactly as before. */
static bool glyph_modifier(uint32_t c)
{
    return c == 0xFE0F || c == 0x20E3 || (c >= 0x1F3FB && c <= 0x1F3FF) ||
           (c >= 0xE0020 && c <= 0xE007F);
}

static bool regional_indicator(uint32_t c)
{
    return c >= 0x1F1E6 && c <= 0x1F1FF;
}

static uint32_t utf8_next_cp(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t c = p[0];
    int extra = 0;
    if (c < 0x80)      extra = 0;
    else if (c < 0xE0) { c &= 0x1F; extra = 1; }
    else if (c < 0xF0) { c &= 0x0F; extra = 2; }
    else               { c &= 0x07; extra = 3; }
    p++;
    for (; extra > 0 && (*p & 0xC0) == 0x80; extra--, p++) c = (c << 6) | (*p & 0x3F);
    *pp = (const char *)p;
    return c;
}

static void delete_glyph(lv_obj_t *ta)
{
    const char *txt = lv_textarea_get_text(ta);
    const uint32_t pos = lv_textarea_get_cursor_pos(ta);   /* in characters */

    /* The last few codepoints before the cursor, and how many regional
     * indicators run up to it (flags pair up from the start of the run). */
    uint32_t tail[8];
    unsigned have = 0, ri_run = 0;
    const char *p = txt;
    for (uint32_t i = 0; i < pos && *p; i++) {
        const uint32_t c = utf8_next_cp(&p);
        if (have == 8) { memmove(tail, tail + 1, 7 * sizeof tail[0]); have = 7; }
        tail[have++] = c;
        ri_run = regional_indicator(c) ? ri_run + 1 : 0;
    }

    unsigned n = 1;
    if (have) {
        int k = (int)have - 1;
        if (regional_indicator(tail[k])) {
            n = (ri_run % 2 == 0) ? 2 : 1;
        } else {
            n = 0;
            for (;;) {
                while (k >= 0 && glyph_modifier(tail[k])) { n++; k--; }
                if (k < 0) break;
                n++; k--;                                   /* the base */
                if (k >= 0 && tail[k] == 0x200D) { n++; k--; continue; }
                break;                                      /* not joined */
            }
            if (n == 0) n = 1;
        }
    }
    while (n--) lv_textarea_delete_char(ta);
}

static bool handle_key(const char *txt)
{
    if (!txt || !txt[0]) return false;
    lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);

    if (strcmp(txt, "123") == 0) {
        /* From the letters, and from the second symbol page back to the first. */
        set_mode(LV_KEYBOARD_MODE_SPECIAL);
    } else if (strcmp(txt, LV_SYMBOL_RIGHT) == 0) {
        /* Page 1 -> 2 -> 3; there is no arrow on page 3 to get here from. */
        set_mode(lv_keyboard_get_mode(s_keyboard) == LV_KEYBOARD_MODE_USER_2
                     ? LV_KEYBOARD_MODE_USER_3 : LV_KEYBOARD_MODE_USER_4);
    } else if (strcmp(txt, LV_SYMBOL_LEFT) == 0) {
        set_mode(lv_keyboard_get_mode(s_keyboard) == LV_KEYBOARD_MODE_USER_4
                     ? LV_KEYBOARD_MODE_USER_3 : LV_KEYBOARD_MODE_USER_2);
    } else if (strcmp(txt, AETHER_EMOJI_KEY) == 0) {
        /* The key's own glyph is deliberately outside the palette, so this can
         * never collide with typing an emoji from the picker. */
        set_mode(LV_KEYBOARD_MODE_USER_2);
    } else if (strcmp(txt, "#+=") == 0) {
        set_mode(LV_KEYBOARD_MODE_USER_1);
    } else if (strcmp(txt, "abc") == 0) {
        set_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
    } else if (strcmp(txt, LV_SYMBOL_UP) == 0) {
        set_mode(LV_KEYBOARD_MODE_TEXT_UPPER);
    } else if (strcmp(txt, LV_SYMBOL_DOWN) == 0) {
        set_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
    } else if (strcmp(txt, LV_SYMBOL_NEW_LINE) == 0) {
        /* Only ever on the map while a multiline field has focus. */
        if (ta) lv_textarea_add_text(ta, "\n");
    } else if (strcmp(txt, LV_SYMBOL_OK) == 0) {
        show_kb(false);
    } else if (!ta) {
        return false;
    } else if (strcmp(txt, LV_SYMBOL_BACKSPACE) == 0) {
        delete_glyph(ta);
    } else {
        lv_textarea_add_text(ta, txt);
        return true;                  /* a literal character went in */
    }
    return false;
}

static void keyboard_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *kb = lv_event_get_target(e);

    switch (code) {
        case LV_EVENT_PRESSED: {
            s_long_fired = false;
            if (s_popover) close_popover();
            /* On press, not on release: the feedback has to land with the
             * finger, otherwise it feels like lag rather than confirmation. */
            os_haptic_tick();

            /* AND SO DOES THE LETTER, for the same reason.
             *
             * Insertion used to wait for LV_EVENT_RELEASED, which costs a
             * whole finger-lift before anything appears -- and worse, a button
             * matrix tracks ONE press at a time. Typing quickly means pressing
             * the next key before releasing the last, and every one of those
             * overlaps was a key that never arrived. That is the dropped
             * letters; the delay was only the half you could see.
             *
             * The long-press accent picker still works: it takes the base
             * character back below before opening. */
            const uint32_t id = lv_buttonmatrix_get_selected_button(kb);
            s_active_btn = id;
            s_inserted = false;
            if (id != LV_BUTTONMATRIX_BUTTON_NONE)
                s_inserted = handle_key(lv_buttonmatrix_get_button_text(kb, id));
            break;
        }

        case LV_EVENT_VALUE_CHANGED:  /* selection settled on a key */
            break;

        case LV_EVENT_LONG_PRESSED: {
            uint32_t id = lv_buttonmatrix_get_selected_button(kb);
            if (id == LV_BUTTONMATRIX_BUTTON_NONE) break;
            const char **acc = accents_for(lv_buttonmatrix_get_button_text(kb, id));
            if (acc) {
                s_long_fired = true;
                /* The base character already went in on press, so take it back
                 * before offering its accents. Only when a character is what
                 * went in -- a shift or a page switch has nothing to undo. */
                if (s_inserted) {
                    lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);
                    if (ta) lv_textarea_delete_char(ta);
                    s_inserted = false;
                }
                spawn_accent_popover(acc);
            }
            break;
        }

        case LV_EVENT_LONG_PRESSED_REPEAT: {
            /* HOLD BACKSPACE AND IT KEEPS DELETING. Every other key repeating
             * would be wrong -- nobody holds "a" to get "aaaa", and the ones
             * that carry accents open a picker instead -- but a delete that
             * takes one character per press means clearing a line is thirty
             * deliberate taps.
             *
             * The base delete already happened on the press, so this only adds
             * the ones after it, at LVGL's repeat interval. */
            if (s_active_btn == LV_BUTTONMATRIX_BUTTON_NONE) break;
            const char *t = lv_buttonmatrix_get_button_text(kb, s_active_btn);
            if (t && strcmp(t, LV_SYMBOL_BACKSPACE) == 0) {
                lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);
                if (ta) {
                    lv_textarea_delete_char(ta);
                    os_haptic_tick();
                }
            }
            break;
        }

        case LV_EVENT_RELEASED:
            /* Nothing to insert here any more -- the press did it. The release
             * only clears the state the long-press handler reads. */
            s_active_btn = LV_BUTTONMATRIX_BUTTON_NONE;
            s_inserted = false;
            break;

        default:
            break;
    }
}

/* Point the shared action key at the right glyph before the map is applied. */
static void set_action_key(bool multiline)
{
    s_multiline = multiline;
    strlcpy(s_action_key, multiline ? LV_SYMBOL_NEW_LINE : LV_SYMBOL_OK,
            sizeof s_action_key);
}

/* The keyboard outlives every screen: it is parented to lv_layer_top(), while
 * the textarea it types into belongs to whatever view is up. Pop that view and
 * lv_keyboard keeps the freed pointer, and keyboard_event() below types into
 * whatever lv_keyboard_get_textarea() returns. Not the crash the smoke sweep
 * was hitting -- that one was Settings' own statics, and ASan named it -- but a
 * dangling pointer with a live path to it, closed here while it is cheap.
 *
 * So every bound textarea is watched for its own deletion, and the keyboard is
 * told to let go. Cheap, and it belongs here rather than in each screen: a
 * screen that forgot would crash the device, and screens are written often. */
static void unbind_if_current(lv_obj_t *ta)
{
    if (s_keyboard == NULL) return;
    if (lv_keyboard_get_textarea(s_keyboard) != ta) return;
    lv_keyboard_set_textarea(s_keyboard, NULL);
    show_kb(false);
}

static void textarea_event_multi(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *ta = lv_event_get_target(e);
    if (code == LV_EVENT_FOCUSED) {
        group_follow(ta);
        set_action_key(true);
        apply_language_map(os_i18n_lang());
        set_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
        lv_keyboard_set_textarea(s_keyboard, ta);
        show_kb(true);
        reveal_focused(ta);
    } else if (code == LV_EVENT_DEFOCUSED) {
        show_kb(false);
    } else if (code == LV_EVENT_DELETE) {
        unbind_if_current(ta);
    }
}

static void textarea_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *ta = lv_event_get_target(e);
    if (code == LV_EVENT_FOCUSED) {
        group_follow(ta);
        set_action_key(false);
        apply_language_map(os_i18n_lang());  /* match the active language */
        set_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
        lv_keyboard_set_textarea(s_keyboard, ta);
        show_kb(true);
        reveal_focused(ta);
    } else if (code == LV_EVENT_DEFOCUSED) {
        show_kb(false);
    } else if (code == LV_EVENT_DELETE) {
        unbind_if_current(ta);
    }
}

static void textarea_event_num(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *ta = lv_event_get_target(e);
    if (code == LV_EVENT_FOCUSED) {
        group_follow(ta);
        set_mode(LV_KEYBOARD_MODE_NUMBER);
        lv_keyboard_set_textarea(s_keyboard, ta);
        show_kb(true);
        reveal_focused(ta);
    } else if (code == LV_EVENT_DEFOCUSED) {
        show_kb(false);
    } else if (code == LV_EVENT_DELETE) {
        unbind_if_current(ta);
    }
}

/* --- the physical keyboard ------------------------------------------------ */

static void kb_mode_save(void)
{
    nvs_handle_t h;
    if (nvs_open("input", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, "kbmode", (int32_t)s_kb_mode);
    nvs_commit(h);
    nvs_close(h);
}

static void kb_mode_load(void)
{
    nvs_handle_t h;
    if (nvs_open("input", NVS_READONLY, &h) != ESP_OK) return;
    int32_t v = OS_KB_BOTH;
    if (nvs_get_i32(h, "kbmode", &v) == ESP_OK && v >= 0 && v <= OS_KB_BOTH)
        s_kb_mode = (os_kb_mode_t)v;
    nvs_close(h);
}

void os_input_set_kb_mode(os_kb_mode_t mode)
{
    if (mode < OS_KB_ONSCREEN || mode > OS_KB_BOTH) return;
    s_kb_mode = mode;
    kb_mode_save();
    /* A drawn keyboard that is up when "physical only" is chosen has to go
     * down: the setting is about what may appear, and one already on screen is
     * the most visible counter-example there is. */
    if (mode == OS_KB_PHYSICAL) {
        os_ui_lock();
        show_kb(false);
        os_ui_unlock();
    }
}

os_kb_mode_t os_input_kb_mode(void) { return s_kb_mode; }

void os_input_set_key_action_cb(void (*fn)(int key)) { s_key_action = fn; }
void os_input_set_key_sink(bool (*fn)(int key, char ch)) { s_key_sink = fn; }

/* WHERE A CHARACTER GOES: the field the drawn keyboard is bound to. That is
 * the OS's one answer to "what has focus", and using it means the physical
 * keyboard types into exactly what the drawn one would have. */

/* Keys that mean the same thing again if you hold them. Enter and Tab do not:
 * one is a decision and the other moves focus, and repeating either is how a
 * held finger fills a form or walks off the end of it. */
static bool repeatable(board_key_t k)
{
    return k == BOARD_KEY_CHAR || k == BOARD_KEY_BACKSPACE ||
           k == BOARD_KEY_LEFT || k == BOARD_KEY_RIGHT ||
           k == BOARD_KEY_UP   || k == BOARD_KEY_DOWN;
}

/* One key's effect on the focused field. Split out because the repeat below
 * has to reach exactly the same code the first press did. */
static void apply_key(board_key_t key, char ch)
{
    /* TAB FIRST, BEFORE THE FIELD IS REQUIRED. It moves focus, which is
     * something to do whether or not anything is focused YET -- and putting it
     * after the early return below is why it did nothing on the device: a
     * screen whose field had not been tapped had no focused textarea, so the
     * one key whose whole job is to give a field focus never ran.
     *
     * Focusing sends LV_EVENT_FOCUSED, which is what re-points the keyboard at
     * the new field, so nothing else has to be told. */
    if (key == BOARD_KEY_TAB) {
        if (s_group) lv_group_focus_next(s_group);
        return;
    }

    lv_obj_t *ta = focused_ta();
    if (ta == NULL) return;
    switch (key) {
    case BOARD_KEY_CHAR:      lv_textarea_add_char(ta, (uint32_t)ch); break;
    case BOARD_KEY_BACKSPACE: lv_textarea_delete_char(ta); break;
    case BOARD_KEY_LEFT:      lv_textarea_cursor_left(ta); break;
    case BOARD_KEY_RIGHT:     lv_textarea_cursor_right(ta); break;
    case BOARD_KEY_UP:        lv_textarea_cursor_up(ta); break;
    case BOARD_KEY_DOWN:      lv_textarea_cursor_down(ta); break;
    case BOARD_KEY_ENTER:
        /* The same split the drawn keyboard's bottom-right key makes: a
         * newline where one is allowed, and "done" where it is not.
         *
         * ASK THE FIELD, not `s_multiline`. That global is only written when a
         * focus event reaches one of the handlers below -- and the field the
         * physical keyboard types into very often never sent one: adding the
         * first object to an empty group makes LVGL focus it there and then,
         * before the handler is even attached, so opening a note put the
         * cursor in the editor with the OS still believing the last
         * single-line field it saw was current. Letters went in (they only
         * need the focused object); Enter took the "done" branch and did
         * nothing visible. Reading `one_line` off the field cannot go stale. */
        if (!lv_textarea_get_one_line(ta)) {
            lv_textarea_add_char(ta, '\n');
        } else {
            /* "Done" is what the drawn keyboard's OK key means, so it has to
             * do the same thing here -- the keyboard goes away -- as well as
             * telling the app, which is how a compose field sends. */
            lv_obj_send_event(ta, LV_EVENT_READY, NULL);
            show_kb(false);
        }
        break;
    case BOARD_KEY_ESC:
        lv_obj_send_event(ta, LV_EVENT_DEFOCUSED, NULL);
        show_kb(false);
        break;
    default: break;   /* modifiers are already applied; F-keys are unbound */
    }
}

/* 20 ms while a keyboard is fitted, because this is a keyboard. Without one
 * the timer would still wake the LVGL task fifty times a second for a read
 * that answers false before touching the bus -- on the AIR, which cannot carry
 * the accessory, for ever. Half a second is only how long plugging one in
 * takes to be noticed. */
#define KEY_POLL_MS    20
#define KEY_ABSENT_MS  500

static void key_tick(lv_timer_t *t)
{
    static uint32_t period = KEY_POLL_MS;
    const uint32_t want = board_keyboard_present() ? KEY_POLL_MS : KEY_ABSENT_MS;
    if (want != period) { period = want; lv_timer_set_period(t, want); }
    if (want == KEY_ABSENT_MS) { s_held = BOARD_KEY_NONE; return; }

    board_key_event_t ev;
    bool saw_any = false;

    /* Bounded: the TCA8418's FIFO is ten deep, and draining it without a
     * bound would let a stuck matrix hold the LVGL task. */
    for (int i = 0; i < 12 && board_read_key(&ev); i++) {
        saw_any = true;

        if (!ev.down) {
            /* A release ends the repeat, but only its own -- rolling off one
             * key onto another must not cancel the one now held. */
            if (ev.key == s_held) s_held = BOARD_KEY_NONE;
            continue;
        }

        /* A KEY IS A TOUCH, as far as the screen is concerned. Typing used to
         * let the display time out mid-sentence, because the idle clock only
         * ever saw the touchscreen. And a key on a dark screen WAKES it and
         * types nothing: the first press of a sentence would otherwise be
         * swallowed by the same wake that revealed the field. */
        if (!os_power_screen_is_on()) { os_power_wake(); s_held = BOARD_KEY_NONE; continue; }
        os_power_wake();

        /* WHOEVER HAS CLAIMED THE KEYBOARD GOES FIRST, before even the logo
         * key: a lock screen that let Home be pressed would not be a lock. */
        if (s_key_sink && s_key_sink((int)ev.key, ev.ch)) {
            s_held = BOARD_KEY_NONE;
            continue;
        }

        /* The keys that mean something to the OS go first and go nowhere near
         * a text field -- the logo key is Home whatever has focus. */
        if (ev.key == BOARD_KEY_LOGO || ev.key == BOARD_KEY_RECORD) {
            s_held = BOARD_KEY_NONE;
            if (s_key_action) s_key_action((int)ev.key);
            continue;
        }
        if (s_kb_mode == OS_KB_ONSCREEN) continue;   /* physical keys type nothing */

        apply_key(ev.key, ev.ch);

        if (repeatable(ev.key)) {
            s_held = ev.key;
            s_held_ch = ev.ch;
            s_repeat_at = lv_tick_get() + REPEAT_DELAY_MS;
        } else {
            s_held = BOARD_KEY_NONE;
        }
    }

    if (s_held == BOARD_KEY_NONE) return;
    if (s_kb_mode == OS_KB_ONSCREEN) { s_held = BOARD_KEY_NONE; return; }
    /* A field that has gone away takes the repeat with it -- otherwise closing
     * a screen mid-hold leaves a key deleting into whatever is focused next. */
    if (focused_ta() == NULL) { s_held = BOARD_KEY_NONE; return; }
    /* Signed difference, so the comparison survives the tick counter wrapping
     * -- which it does every 49 days, and a keyboard that stops repeating on
     * one particular afternoon is a bug nobody would ever reproduce. */
    if ((int32_t)(lv_tick_get() - s_repeat_at) < 0) return;

    apply_key(s_held, s_held_ch);
    s_repeat_at = lv_tick_get() + REPEAT_EVERY_MS;
    /* A held key is somebody at the device, so the screen stays up for it. */
    if (!saw_any) os_power_wake();
}

void os_input_init(void)
{
    if (s_keyboard != NULL) return;

    /* THE LVGL TASK IS ALREADY RUNNING WHEN THIS IS CALLED.
     *
     * app_main() calls this after os_ui_init(), which creates the LVGL task
     * before it returns, and os_core calls it later still -- so every lv_*
     * call below races lv_timer_handler(). The header says to guard them and
     * this file did not, anywhere.
     *
     * It crashed exactly where the race predicts. lv_buttonmatrix_set_map()
     * fills the button areas BEFORE it stores the map:
     *
     *     allocate_button_areas_and_controls(obj, map);
     *     btnm->map_p = map;
     *
     * A layout pass landing between those two lines re-enters update_map()
     * with map_p still NULL and loads through it. That is the boot loop --
     * "Load access fault, MTVAL 0x0, update_map at lv_buttonmatrix.c:1044".
     *
     * The window was always there. It only became certain when the refresh
     * period dropped from 33 ms to 10 ms and started sampling three times as
     * often; at 33 ms it was rare enough to look like nothing.
     *
     * The lock is recursive, so callers already on the LVGL task pay nothing. */
    os_ui_lock();

    s_keyboard = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(s_keyboard, LV_PCT(100), kb_height());
    lv_obj_align(s_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_hidden(s_keyboard, true);

    /* Own the key handling: drop the stock handler that types on press. */
    lv_obj_remove_event_cb(s_keyboard, lv_keyboard_def_event_cb);
    lv_obj_add_event_cb(s_keyboard, keyboard_event, LV_EVENT_ALL, NULL);

    build_emoji_map();
    apply_language_map(os_i18n_lang());
    lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_NUMBER, map_num, ctrl_num);

    kb_mode_load();
    /* One I2C register read per tick when the FIFO is empty, which is almost
     * always; key_tick() slows itself down while no keyboard is fitted. */
    if (s_key_timer == NULL) s_key_timer = lv_timer_create(key_tick, KEY_POLL_MS, NULL);

    os_ui_unlock();
}

/* THE CURSOR HAS TO BE DRAWN, and the default theme was not drawing one: a
 * focused, empty field showed nothing at all, so there was no way to tell where
 * a character would land or that the field was listening. Two pixels of border
 * down the left of the cursor part, blinking at the rate everything else does.
 *
 * And the click position, so tapping the middle of a word puts the cursor
 * there rather than at the end -- which is the whole point of having arrows to
 * nudge it with. */
static void prepare_field(lv_obj_t *ta)
{
    lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT,
                                 LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(ta, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(ta, lv_color_hex(0x4c8dff),
                                  LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_opa(ta, LV_OPA_COVER,
                                LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_anim_duration(ta, 700, LV_PART_CURSOR);
    lv_textarea_set_cursor_click_pos(ta, true);

    if (s_group == NULL) s_group = lv_group_create();
    lv_group_add_obj(s_group, ta);
}

void os_input_bind(lv_obj_t *textarea)
{
    if (textarea == NULL) return;
    os_ui_lock();
    prepare_field(textarea);
    lv_obj_add_event_cb(textarea, textarea_event, LV_EVENT_ALL, NULL);
    os_ui_unlock();
}

void os_input_hide(void)
{
    /* A multiline field has no "done" key -- the bottom-right one types a
     * newline -- so the app needs a way to put the keyboard away. */
    os_ui_lock();
    show_kb(false);
    os_ui_unlock();
}

void os_input_bind_multiline(lv_obj_t *textarea)
{
    if (textarea == NULL) return;
    os_ui_lock();
    prepare_field(textarea);
    lv_obj_add_event_cb(textarea, textarea_event_multi, LV_EVENT_ALL, NULL);
    os_ui_unlock();
}

void os_input_bind_number(lv_obj_t *textarea)
{
    if (textarea == NULL) return;
    os_ui_lock();
    prepare_field(textarea);
    lv_obj_add_event_cb(textarea, textarea_event_num, LV_EVENT_ALL, NULL);
    os_ui_unlock();
}
