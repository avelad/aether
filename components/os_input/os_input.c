#include "os_input.h"
#include "lvgl_private.h" /* what an event handler listens to */

#include "board.h"
#include "nvs.h"
#include "os_palette.h"
#include "os_power.h"

#include <string.h>

#include "aether_emoji.h"
#include "aether_font.h"
#include "emoji.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_text.h"
#include "os_ui.h"

/* The keyboard is sized as a fraction of the screen, not a constant: rotating
 * to landscape leaves only ~464 px of content, where a fixed 420 px keyboard
 * would bury the field it exists to fill. Clamped so it stays usable at both
 * ends (portrait lands on KB_MAX, landscape on ~227). */
#define KB_PCT 42
#define KB_MIN 190
#define KB_MAX 420

/* Keep the outer keycaps away from the bezel and rounded bottom corners.
 * Narrow column gaps recover the space spent on the inset, so letters do not
 * become thinner on the portrait panel (including the 11-column German map).
 * The full-width background still catches touches over the covered app. */
#define KB_EDGE_INSET 32
#define KB_ROW_GAP    8
#define KB_COLUMN_GAP 4

static int kb_height(void)
{
    int h = (int)lv_display_get_vertical_resolution(NULL) * KB_PCT / 100;
    if (h < KB_MIN) {
        h = KB_MIN;
    }
    if (h > KB_MAX) {
        h = KB_MAX;
    }
    return h;
}

static lv_obj_t *s_keyboard;
static os_kb_mode_t s_kb_mode = OS_KB_BOTH;
static void (*s_key_action)(int key);
static bool (*s_key_sink)(int key, char ch);
static lv_timer_t *s_key_timer;

/* Registration does not start editing. Only the active view's fields can
 * receive text; covered views remain registered until LVGL deletes them. */
typedef struct input_field {
    struct input_field *next;
    lv_obj_t *obj;
    lv_keyboard_mode_t mode;
    bool multiline;
    bool autocap;
} input_field_t;
static input_field_t *s_fields;
static lv_obj_t *s_active, *s_view, *s_overlay;
static bool s_initial_focus;
static lv_obj_t *s_resized;
static int32_t s_original_height;
static board_key_t s_held;
static char s_held_ch;
static uint32_t s_repeat_at;
static lv_obj_t *s_nav;           /* the control the arrows have reached */
static lv_obj_t *s_nav_lost_scope;  /* see nav_deleted() */
static void nav_clear(void);
static bool nav_candidate(lv_obj_t *o);
static void nav_restore(void);
static input_field_t *find_field(lv_obj_t *ta);
#define REPEAT_DELAY_MS 450
#define REPEAT_EVERY_MS 55

static bool eligible(lv_obj_t *ta)
{
    lv_obj_t *scope = s_overlay ? s_overlay : s_view;
    if (!scope) {
        scope = lv_screen_active();
    }
    /* Full-screen curtains (lock, notifications, busy/update and alarms)
     * also suspend text without needing to know each application's overlay. */
    lv_obj_t *top = lv_layer_top();
    for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) {
        lv_obj_t *o = lv_obj_get_child(top, i);
        if (o == s_overlay || lv_obj_is_hidden(o)) {
            continue;
        }
        if (lv_obj_is_clickable(o) && lv_obj_get_width(o) >= lv_display_get_horizontal_resolution(NULL) &&
            lv_obj_get_height(o) >= lv_display_get_vertical_resolution(NULL)) {
            return false;
        }
    }
    bool inside = false;
    for (lv_obj_t *p = ta; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_is_hidden(p) || lv_obj_has_state(p, LV_STATE_DISABLED)) {
            return false;
        }
        if (p == scope) {
            inside = true;
        }
    }
    return inside;
}

static lv_obj_t *focused_ta(void)
{
    return s_active && eligible(s_active) ? s_active : NULL;
}

static lv_obj_t *s_popover;   /* iOS-style accent picker, spawned on long-press */
static uint32_t s_active_btn = LV_BUTTONMATRIX_BUTTON_NONE;
static bool s_long_fired;
static bool s_inserted;   /* the press put a character in, and it can be taken back */
static enum {
    CASE_AUTO,
    CASE_LOWER_ONCE,
    CASE_UPPER_LOCK
} s_case, s_press_case;
static uint32_t s_case_cursor;
static bool s_case_dirty = true;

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
static const char *const map_en_lc[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n", "a", "s", "d",
    "f", "g", "h", "j", "k", "l", "\n", LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE,
    "\n", BOTTOM_LETTERS};
static const char *const map_en_uc[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n", "A", "S", "D",
    "F", "G", "H", "J", "K", "L", "\n", LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};
static const lv_buttonmatrix_ctrl_t ctrl_en[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 4, 1, 2};

/* --- Spanish (QWERTY + ñ) --- */
static const char *const map_es_lc[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n", "a", "s", "d",
    "f", "g", "h", "j", "k", "l", "ñ", "\n", LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};
static const char *const map_es_uc[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n", "A", "S", "D",
    "F", "G", "H", "J", "K", "L", "Ñ", "\n", LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};

/* --- Portuguese (QWERTY + ç) --- */
static const char *const map_pt_lc[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n", "a", "s", "d",
    "f", "g", "h", "j", "k", "l", "ç", "\n", LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};
static const char *const map_pt_uc[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n", "A", "S", "D",
    "F", "G", "H", "J", "K", "L", "Ç", "\n", LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};

/* --- French (AZERTY + ç) --- */
static const char *const map_fr_lc[] = {"a", "z", "e", "r", "t", "y", "u", "i", "o", "p", "\n", "q", "s", "d",
    "f", "g", "h", "j", "k", "l", "m", "\n", LV_SYMBOL_UP, "w", "x", "c", "v", "b", "n", "ç",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};
static const char *const map_fr_uc[] = {"A", "Z", "E", "R", "T", "Y", "U", "I", "O", "P", "\n", "Q", "S", "D",
    "F", "G", "H", "J", "K", "L", "M", "\n", LV_SYMBOL_DOWN, "W", "X", "C", "V", "B", "N", "Ç",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};

/* Shared ctrl for the 10/10/9/5 pages (ES, PT, FR). */
static const lv_buttonmatrix_ctrl_t ctrl_10[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 4, 1, 2};

/* --- German (QWERTZ + ä ö ü ß) --- */
static const char *const map_de_lc[] = {"q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "ü", "\n", "a", "s",
    "d", "f", "g", "h", "j", "k", "l", "ö", "ä", "\n", LV_SYMBOL_UP, "y", "x", "c", "v", "b", "n", "m", "ß",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};
static const char *const map_de_uc[] = {"Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "Ü", "\n", "A", "S",
    "D", "F", "G", "H", "J", "K", "L", "Ö", "Ä", "\n", LV_SYMBOL_DOWN, "Y", "X", "C", "V", "B", "N", "M", "ß",
    LV_SYMBOL_BACKSPACE, "\n", BOTTOM_LETTERS};
static const lv_buttonmatrix_ctrl_t ctrl_de[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 4, 1, 2};

/* --- Symbols / numbers (shared, two pages like iOS) ---
 *
 * One page cannot hold the set: without brace, bracket, backslash, pipe,
 * tilde, angle bracket and equals, a URL template like
 * https://…/{z}/{x}/{y}.jpg is impossible to type, and that is exactly what
 * the Maps tile field asks for. Splitting into "123" and "#+="
 * follows iOS, and the second page is where the programmer's punctuation
 * lives.
 *
 * Every glyph here is checked against aether_font_16's ranges: ASCII covers
 * the brackets and operators, Latin-1 the pound and yen, and the currency and
 * general-punctuation ranges the euro and bullet. */
static const char *const map_sym[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n", "-", "/", ":",
    ";", "(", ")", "€", "&", "@", "\"", "\n", "#+=", ".", ",", "?", "!", "'", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_SYMBOLS};
static const lv_buttonmatrix_ctrl_t ctrl_sym[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 2, 2, 1, 1, 4, 1, 2};

static const char *const map_sym2[] = {"[", "]", "{", "}", "#", "%", "^", "*", "+", "=", "\n", "_", "\\", "|",
    "~", "<", ">", "$", "£", "¥", "•", "\n", "123", ".", ",", "?", "!", "'", LV_SYMBOL_BACKSPACE, "\n",
    BOTTOM_SYMBOLS};
static const lv_buttonmatrix_ctrl_t ctrl_sym2[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 2, 2, 1, 1, 4, 1, 2};

/* --- Numeric keypad (PIN and number fields) --- */
static const char *const map_num[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
    LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, ""};
static const lv_buttonmatrix_ctrl_t ctrl_num[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};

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
#define EMOJI_COLS      9
#define EMOJI_PAGE_SIZE 45
static const char *emoji_map[EMOJI_PAGE_SIZE + 16];
static lv_buttonmatrix_ctrl_t emoji_ctrl[EMOJI_PAGE_SIZE + 8];
static uint16_t s_emoji_page;

/* The generated catalogue is shared with reactions. Fixed-size pages keep the
 * keyboard geometry stable while the catalogue can grow without a UI edit. */
static void build_one_emoji_map(const char *const *palette, uint16_t count, const char **map,
    lv_buttonmatrix_ctrl_t *ctrl, const char *prev, const char *next)
{
    uint16_t n = count;
    if (n > EMOJI_PAGE_SIZE) {
        n = EMOJI_PAGE_SIZE;
    }

    const uint16_t rows = (uint16_t)((n + EMOJI_COLS - 1) / EMOJI_COLS);
    const uint16_t slots = (uint16_t)(rows * EMOJI_COLS);

    uint16_t m = 0;
    uint16_t c = 0;
    for (uint16_t i = 0; i < slots; i++) {
        map[m++] = (i < n) ? palette[i] : " ";
        ctrl[c++] = (i < n) ? 1 : (lv_buttonmatrix_ctrl_t)(1 | LV_BUTTONMATRIX_CTRL_HIDDEN);
        if ((i + 1) % EMOJI_COLS == 0) {
            map[m++] = "\n";
        }
    }
    /* Same furniture as every other page, so leaving the picker is where the
     * thumb already expects it to be. The step arrows take their width from the
     * space bar, which is the one key with room to give: 4 units with one
     * arrow, 3 with two, so the row is 9 wide either way. */
    map[m++] = "abc";
    ctrl[c++] = 2;
    if (prev) {
        map[m++] = prev;
        ctrl[c++] = 1;
    }
    if (next) {
        map[m++] = next;
        ctrl[c++] = 1;
    }
    map[m++] = " ";
    ctrl[c++] = (prev && next) ? 3 : 4;
    map[m++] = LV_SYMBOL_BACKSPACE;
    ctrl[c++] = 2;
    map[m] = "";
}

static void build_emoji_map(void)
{
    const uint16_t count = aether_emoji_catalog_len;
    const uint16_t pages = (count + EMOJI_PAGE_SIZE - 1) / EMOJI_PAGE_SIZE;
    if (!pages || s_emoji_page >= pages) {
        s_emoji_page = 0;
    }
    const uint16_t first = s_emoji_page * EMOJI_PAGE_SIZE;
    build_one_emoji_map(aether_emoji_catalog + first, count - first, emoji_map, emoji_ctrl,
        s_emoji_page ? LV_SYMBOL_LEFT : NULL, s_emoji_page + 1 < pages ? LV_SYMBOL_RIGHT : NULL);
}

/* The picker draws its keys in the 28 px emoji face; everything else stays on
 * the UI font. Both faces carry identical metrics, so "abc" and the backspace
 * land in the same place on either page. */
static void set_mode(lv_keyboard_mode_t mode)
{
    const bool emoji = mode == LV_KEYBOARD_MODE_USER_2;
    /* The emoji page has six rows and a 28 px face. Compact its inner gaps
     * so the bottom inset does not squeeze those glyphs in landscape. */
    lv_obj_set_style_pad_top(s_keyboard, emoji ? KB_COLUMN_GAP : KB_ROW_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_keyboard, emoji ? KB_COLUMN_GAP : KB_ROW_GAP, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_keyboard, emoji ? emoji_font_key() : &aether_font_16, 0);
    lv_keyboard_set_mode(s_keyboard, mode);
}

static bool autocap_enabled(lv_obj_t *ta)
{
    input_field_t *f = find_field(ta);
    return f && f->autocap && f->mode != LV_KEYBOARD_MODE_NUMBER && !lv_textarea_get_password_mode(ta);
}

static void sync_case(void)
{
    /* Keep the pressed map intact until release: long-press needs the case
     * of the base letter when it chooses the accent palette. */
    if (!s_active || !autocap_enabled(s_active) || s_popover || s_active_btn != LV_BUTTONMATRIX_BUTTON_NONE) {
        return;
    }
    lv_keyboard_mode_t mode = lv_keyboard_get_mode(s_keyboard);
    if (mode != LV_KEYBOARD_MODE_TEXT_LOWER && mode != LV_KEYBOARD_MODE_TEXT_UPPER) {
        return;
    }
    uint32_t pos = lv_textarea_get_cursor_pos(s_active);
    if (!s_case_dirty && pos == s_case_cursor) {
        return;
    }
    s_case_dirty = false;
    s_case_cursor = pos;
    bool upper = s_case == CASE_UPPER_LOCK ||
                 (s_case == CASE_AUTO && os_text_sentence_start(lv_textarea_get_text(s_active), pos));
    lv_keyboard_mode_t wanted = upper ? LV_KEYBOARD_MODE_TEXT_UPPER : LV_KEYBOARD_MODE_TEXT_LOWER;
    if (mode != wanted) {
        set_mode(wanted);
    }
}

static void add_typed(lv_obj_t *ta, const char *text)
{
    char upper[5];
    bool letter = autocap_enabled(ta) && os_text_upper_letter(text, upper);
    if (letter &&
        (s_case == CASE_UPPER_LOCK || (s_case == CASE_AUTO && os_text_sentence_start(lv_textarea_get_text(ta),
                                                                  lv_textarea_get_cursor_pos(ta))))) {
        text = upper;
    }
    uint32_t before = lv_textarea_get_cursor_pos(ta);
    /* Only keyboard input passes here. Drafts and pastes keep their case,
     * even when LVGL inserts them character by character to enforce limits. */
    lv_textarea_add_text(ta, text);
    if (s_active == ta && letter && s_case == CASE_LOWER_ONCE && lv_textarea_get_cursor_pos(ta) != before) {
        s_case = CASE_AUTO;
    }
    s_case_dirty = true;
    sync_case();
}

static void apply_language_map(os_lang_t lang)
{
    if (!s_keyboard) {
        return;
    }
    lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_2, emoji_map, emoji_ctrl);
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
    if (!txt || strlen(txt) != 1) {
        return NULL;
    }
    switch (txt[0]) {
    case 'a':
        return acc_a_lc;
    case 'A':
        return acc_a_uc;
    case 'e':
        return acc_e_lc;
    case 'E':
        return acc_e_uc;
    case 'i':
        return acc_i_lc;
    case 'I':
        return acc_i_uc;
    case 'o':
        return acc_o_lc;
    case 'O':
        return acc_o_uc;
    case 'u':
        return acc_u_lc;
    case 'U':
        return acc_u_uc;
    case 'n':
        return acc_n_lc;
    case 'N':
        return acc_n_uc;
    case 'c':
        return acc_c_lc;
    case 'C':
        return acc_c_uc;
    default:
        return NULL;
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
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) {
        return;
    }
    lv_obj_t *btnm = lv_event_get_target(e);
    uint32_t id = lv_buttonmatrix_get_selected_button(btnm);
    const char *txt = lv_buttonmatrix_get_button_text(btnm, id);
    lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);
    if (ta && txt && txt[0]) {
        add_typed(ta, txt);
        os_haptic_tick();
    }
    close_popover();
    sync_case();
}

static void spawn_accent_popover(const char **accents)
{
    close_popover();

    int count = 0;
    while (accents[count][0] != '\0') {
        count++;
    }
    if (count == 0) {
        return;
    }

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

    lv_obj_set_style_bg_color(s_popover, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_popover, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_popover, lv_color_hex(OS_C_OFF), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_popover, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_popover, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_popover, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_popover, 4, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_popover, 24, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(s_popover, LV_OPA_40, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_popover, lv_color_hex(OS_C_BLUE), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(s_popover, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_popover, lv_color_hex(OS_C_WHITE), LV_PART_ITEMS);
    lv_obj_set_style_radius(s_popover, 8, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(s_popover, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_PRESSED);

    const int btn_w = 46;
    const int h = 60;
    int w = btn_w * count + 4 * (count + 1);
    lv_obj_set_size(s_popover, w, h);

    /* Float above the finger that opened it. */
    lv_point_t p = {LV_HOR_RES / 2, LV_VER_RES};
    lv_indev_t *indev = lv_indev_active();
    if (indev) {
        lv_indev_get_point(indev, &p);
    }

    lv_coord_t x = p.x - w / 2;
    lv_coord_t y = p.y - h - 24;
    if (x < 8) {
        x = 8;
    }
    if (x + w > LV_HOR_RES - 8) {
        x = LV_HOR_RES - w - 8;
    }
    if (y < 8) {
        y = 8;
    }
    lv_obj_set_pos(s_popover, x, y);

    lv_obj_add_event_cb(s_popover, popover_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ==========================================================================
 * 3. Keyboard driving (our own handler, so tap = base char, hold = accents).
 * ========================================================================== */
/* Whoever wants to know how much room the keyboard is taking. */
static void (*s_kb_cb)(int32_t);
static lv_obj_t *s_cb_view;

static bool has_layout_callback(void)
{
    return s_kb_cb && !s_overlay && s_cb_view == s_view;
}
static int32_t s_kb_shown;

void os_input_set_kb_cb(void (*fn)(int32_t height))
{
    s_kb_cb = fn;
    s_cb_view = fn ? s_view : NULL;
    /* Told immediately, so a screen created while the keyboard is already up
     * does not have to wait for it to be lowered and raised again. */
    if (fn != NULL) {
        fn(s_kb_shown);
    }
}

static void restore_viewport(void);

static void show_kb(bool show)
{
    /* Apply the effective keyboard preference at the shared entry point. */
    if (show && s_kb_mode == OS_KB_PHYSICAL && board_keyboard_present()) {
        return;
    }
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
        restore_viewport();
    }
    if (has_layout_callback()) {
        s_kb_cb(s_kb_shown);
    }
}

/* The top-layer keyboard is outside the screen's layout. Reduce the active
 * viewport before scrolling so LVGL does not consider a covered field visible.
 * Composers with a dedicated layout callback reserve that space themselves. */
#define REVEAL_GAP 12          /* a little air under the field, not none */

static void restore_viewport(void)
{
    if (!s_resized) {
        return;
    }
    lv_obj_set_height(s_resized, s_original_height);
    s_resized = NULL;
}

static void reveal_focused(lv_obj_t *ta)
{
    if (!s_kb_shown || !ta) {
        return;
    }
    lv_obj_update_layout(lv_screen_active());
    const int32_t kb_top = lv_display_get_vertical_resolution(NULL) - s_kb_shown;
    /* Dedicated composers already reserve the keyboard's overlap. All other
     * views get a smaller viewport, so flex layouts and scroll ranges agree
     * about which part of the screen is available. */
    lv_obj_t *root = s_overlay ? s_overlay : s_view;
    if (root && !has_layout_callback()) {
        if (s_resized != root) {
            restore_viewport();
            s_resized = root;
            s_original_height = lv_obj_get_style_height(root, 0);
        }
        lv_area_t r;
        lv_obj_get_coords(root, &r);
        int32_t height = kb_top - r.y1 - REVEAL_GAP;
        if (height < 1) {
            height = 1;
        }
        lv_obj_set_height(root, height);
        lv_obj_update_layout(lv_screen_active());
    }
    /* Cursor visibility also works for a multiline editor taller than the
     * viewport. Scroll the outer form for ordinary one-line fields. */
    lv_obj_scroll_to_view_recursive(ta, LV_ANIM_OFF);
}

/* Backspace removes what a person SEES as one character, not one codepoint. A
 * keycap is three ("2" U+FE0F U+20E3), a flag two, a person with a skin tone or
 * a joined sign two to four, and LVGL's own delete takes one at a time -- so a
 * finger on backspace would strip the invisible parts first and look as though
 * nothing happened, and leave a bare digit behind. Ordinary text is one
 * codepoint and behaves exactly as before. */
static bool glyph_modifier(uint32_t c)
{
    return c == 0xFE0F || c == 0x20E3 || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F);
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
    if (c < 0x80) {
        extra = 0;
    } else if (c < 0xE0) {
        c &= 0x1F;
        extra = 1;
    } else if (c < 0xF0) {
        c &= 0x0F;
        extra = 2;
    } else {
        c &= 0x07;
        extra = 3;
    }
    p++;
    for (; extra > 0 && (*p & 0xC0) == 0x80; extra--, p++) {
        c = (c << 6) | (*p & 0x3F);
    }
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
    unsigned have = 0;
    unsigned ri_run = 0;
    const char *p = txt;
    for (uint32_t i = 0; i < pos && *p; i++) {
        const uint32_t c = utf8_next_cp(&p);
        if (have == 8) {
            memmove(tail, tail + 1, 7 * sizeof tail[0]);
            have = 7;
        }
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
                while (k >= 0 && glyph_modifier(tail[k])) {
                    n++;
                    k--;
                }
                if (k < 0) {
                    break;
                }
                n++;
                k--;                                   /* the base */
                if (k >= 0 && tail[k] == 0x200D) {
                    n++;
                    k--;
                    continue;
                }
                break;                                      /* not joined */
            }
            if (n == 0) {
                n = 1;
            }
        }
    }
    while (n--) {
        lv_textarea_delete_char(ta);
    }
}

static bool handle_key(const char *txt)
{
    if (!txt || !txt[0]) {
        return false;
    }
    lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);

    if (strcmp(txt, "123") == 0) {
        /* From the letters, and from the second symbol page back to the first. */
        set_mode(LV_KEYBOARD_MODE_SPECIAL);
    } else if (strcmp(txt, LV_SYMBOL_RIGHT) == 0) {
        if ((s_emoji_page + 1) * EMOJI_PAGE_SIZE < aether_emoji_catalog_len) {
            s_emoji_page++;
        }
        build_emoji_map();
        lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_2, emoji_map, emoji_ctrl);
        set_mode(LV_KEYBOARD_MODE_USER_2);
    } else if (strcmp(txt, LV_SYMBOL_LEFT) == 0) {
        if (s_emoji_page) {
            s_emoji_page--;
        }
        build_emoji_map();
        lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_2, emoji_map, emoji_ctrl);
        set_mode(LV_KEYBOARD_MODE_USER_2);
    } else if (strcmp(txt, AETHER_EMOJI_KEY) == 0 &&
               lv_keyboard_get_mode(s_keyboard) != LV_KEYBOARD_MODE_USER_2) {
        s_emoji_page = 0;
        build_emoji_map();
        lv_keyboard_set_map(s_keyboard, LV_KEYBOARD_MODE_USER_2, emoji_map, emoji_ctrl);
        set_mode(LV_KEYBOARD_MODE_USER_2);
    } else if (strcmp(txt, "#+=") == 0) {
        set_mode(LV_KEYBOARD_MODE_USER_1);
    } else if (strcmp(txt, "abc") == 0) {
        set_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
        s_case_dirty = true;
    } else if (strcmp(txt, LV_SYMBOL_UP) == 0) {
        s_case = CASE_UPPER_LOCK;
        s_case_dirty = true;
        set_mode(LV_KEYBOARD_MODE_TEXT_UPPER);
    } else if (strcmp(txt, LV_SYMBOL_DOWN) == 0) {
        s_case = CASE_LOWER_ONCE;
        s_case_dirty = true;
        set_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
    } else if (strcmp(txt, LV_SYMBOL_NEW_LINE) == 0) {
        /* Only ever on the map while a multiline field has focus. */
        if (ta) {
            lv_textarea_add_text(ta, "\n");
        }
    } else if (strcmp(txt, LV_SYMBOL_OK) == 0) {
        if (ta) {
            lv_obj_send_event(ta, LV_EVENT_READY, NULL);
        }
        os_input_hide();
    } else if (!ta) {
        return false;
    } else if (strcmp(txt, LV_SYMBOL_BACKSPACE) == 0) {
        delete_glyph(ta);
    } else {
        add_typed(ta, txt);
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
        if (s_popover) {
            close_popover();
        }
            /* On press, not on release: the feedback has to land with the
             * finger, otherwise it feels like lag rather than confirmation. */
        os_haptic_tick();

            /* AND SO DOES THE LETTER, for the same reason.
             *
             * Waiting for LV_EVENT_RELEASED costs a whole finger-lift before
             * anything appears -- and worse, a button matrix tracks ONE press
             * at a time. Typing quickly means pressing the next key before
             * releasing the last, and every one of those overlaps would be a
             * key that never arrives.
             *
             * The long-press accent picker works too: it takes the base
             * character back below before opening. */
        const uint32_t id = lv_buttonmatrix_get_selected_button(kb);
        s_active_btn = id;
        s_press_case = s_case;
        s_inserted = false;
        if (id != LV_BUTTONMATRIX_BUTTON_NONE) {
            s_inserted = handle_key(lv_buttonmatrix_get_button_text(kb, id));
        }
        break;
    }

    case LV_EVENT_VALUE_CHANGED:  /* selection settled on a key */
        break;

    case LV_EVENT_LONG_PRESSED: {
        uint32_t id = lv_buttonmatrix_get_selected_button(kb);
        if (id == LV_BUTTONMATRIX_BUTTON_NONE) {
            break;
        }
        const char **acc = accents_for(lv_buttonmatrix_get_button_text(kb, id));
        if (acc) {
            s_long_fired = true;
                /* The base character already went in on press, so take it back
                 * before offering its accents. Only when a character is what
                 * went in -- a shift or a page switch has nothing to undo. */
            if (s_inserted) {
                lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);
                if (ta) {
                    lv_textarea_delete_char(ta);
                }
                s_case = s_press_case;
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
        if (s_active_btn == LV_BUTTONMATRIX_BUTTON_NONE) {
            break;
        }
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
            /* Nothing to insert here -- the press did it. The release
             * only clears the state the long-press handler reads. */
        s_active_btn = LV_BUTTONMATRIX_BUTTON_NONE;
        s_inserted = false;
        sync_case();
        break;

    default:
        break;
    }
}

/* Point the shared action key at the right glyph before the map is applied. */
static void set_action_key(bool multiline)
{
    s_multiline = multiline;
    strlcpy(s_action_key, multiline ? LV_SYMBOL_NEW_LINE : LV_SYMBOL_OK, sizeof s_action_key);
}

static input_field_t *find_field(lv_obj_t *ta)
{
    for (input_field_t *f = s_fields; f; f = f->next) {
        if (f->obj == ta) {
            return f;
        }
    }
    return NULL;
}

static void activate(lv_obj_t *ta)
{
    input_field_t *f = find_field(ta);
    if (!f || !eligible(ta)) {
        return;
    }
    if (s_active != ta) {
        os_input_hide();
        f = find_field(ta);
        if (!f || !eligible(ta)) {
            return;
        }
        s_active = ta;
        /* Set the destination before the event, including a recursive focus
         * from LVGL's pointer handler. */
        lv_obj_send_event(ta, LV_EVENT_FOCUSED, NULL);
        f = find_field(ta);
        if (!f || s_active != ta) {
            return;
        }
    }
    set_action_key(f->multiline);
    apply_language_map(os_i18n_lang());
    set_mode(f->mode);
    lv_keyboard_set_textarea(s_keyboard, ta);
    s_case_dirty = true;
    sync_case();
    show_kb(true);
    reveal_focused(ta);
}

void os_input_focus(lv_obj_t *textarea)
{
    os_ui_lock();
    activate(textarea);
    os_ui_unlock();
}

static void textarea_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *ta = lv_event_get_target(e);
    if (code == LV_EVENT_FOCUSED || code == LV_EVENT_CLICKED) {
        activate(ta);
    } else if (code == LV_EVENT_DEFOCUSED) {
        if (s_active == ta) {
            s_active = NULL;
            lv_keyboard_set_textarea(s_keyboard, NULL);
            show_kb(false);
        }
    } else if (code == LV_EVENT_DELETE) {
        if (s_active == ta) {
            os_input_hide();
        }
        input_field_t **link = &s_fields;
        while (*link && (*link)->obj != ta) {
            link = &(*link)->next;
        }
        if (*link) {
            input_field_t *f = *link;
            *link = f->next;
            lv_free(f);
        }
    } else if (code == LV_EVENT_VALUE_CHANGED && s_active == ta) {
        s_case_dirty = true;
    }
}

static void scope_event(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_DELETE) {
        return;
    }
    lv_obj_t *root = lv_event_get_target(e);
    if (root == s_view || root == s_overlay) {
        os_input_hide();
    }
    if (s_resized == root) {
        s_resized = NULL;
    }
    if (s_cb_view == root) {
        s_kb_cb = NULL;
        s_cb_view = NULL;
    }
    if (s_view == root) {
        s_view = NULL;
    }
    if (s_overlay == root) {
        s_overlay = NULL;
    }
}

void os_input_set_view(lv_obj_t *root)
{
    os_input_hide();
    nav_clear();
    s_view = root;
    s_initial_focus = true;
    if (root) {
        lv_obj_remove_event_cb(root, scope_event);
        lv_obj_add_event_cb(root, scope_event, LV_EVENT_DELETE, NULL);
    }
}

void os_input_set_overlay(lv_obj_t *root)
{
    os_input_hide();
    nav_clear();
    s_overlay = root;
    s_initial_focus = root != NULL;
    if (root) {
        lv_obj_remove_event_cb(root, scope_event);
        lv_obj_add_event_cb(root, scope_event, LV_EVENT_DELETE, NULL);
    }
}

static void input_tick(lv_timer_t *t)
{
    (void)t;
    if (s_active && !eligible(s_active)) {
        os_input_hide();
    }
    if (s_nav_lost_scope) {
        nav_restore();
    }
    if (s_nav) {
        /* A finger on the glass ends keyboard navigation. */
        for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
            if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER &&
                lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) {
                nav_clear();
                break;
            }
        }
        if (s_nav && !nav_candidate(s_nav)) {
            nav_clear();
        }
    }
    if (s_initial_focus) {
        s_initial_focus = false;
        if (s_kb_mode == OS_KB_PHYSICAL && board_keyboard_present()) {
            for (input_field_t *f = s_fields; f; f = f->next) {
                if (eligible(f->obj)) {
                    activate(f->obj);
                    break;
                }
            }
        }
    }
    if (s_active && s_kb_mode == OS_KB_PHYSICAL && board_keyboard_present() && s_kb_shown) {
        show_kb(false);
    }
    sync_case();
    if (s_kb_shown && s_active) {
        /* Rotation and cursor movement can change the visible editing area. */
        lv_obj_set_height(s_keyboard, kb_height());
        lv_obj_align(s_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
        if (s_kb_shown != kb_height()) {
            s_kb_shown = kb_height();
            if (has_layout_callback()) {
                s_kb_cb(s_kb_shown);
            }
        }
        reveal_focused(s_active);
    }
}

/* --- the physical keyboard ------------------------------------------------ */

static void kb_mode_save(void)
{
    nvs_handle_t h;
    if (nvs_open("input", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, "kbmode", (int32_t)s_kb_mode);
    nvs_commit(h);
    nvs_close(h);
}

static void kb_mode_load(void)
{
    nvs_handle_t h;
    if (nvs_open("input", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t v = OS_KB_BOTH;
    if (nvs_get_i32(h, "kbmode", &v) == ESP_OK && v >= 0 && v <= OS_KB_BOTH) {
        s_kb_mode = (os_kb_mode_t)v;
    }
    nvs_close(h);
}

void os_input_set_kb_mode(os_kb_mode_t mode)
{
    if (mode < OS_KB_ONSCREEN || mode > OS_KB_BOTH) {
        return;
    }
    s_kb_mode = mode;
    kb_mode_save();
    /* A drawn keyboard that is up when "physical only" is chosen has to go
     * down: the setting is about what may appear, and one already on screen is
     * the most visible counter-example there is. */
    if (mode == OS_KB_PHYSICAL && board_keyboard_present()) {
        os_ui_lock();
        show_kb(false);
        os_ui_unlock();
    }
}

os_kb_mode_t os_input_kb_mode(void)
{
    return s_kb_mode;
}

void os_input_set_key_action_cb(void (*fn)(int key))
{
    s_key_action = fn;
}
void os_input_set_key_sink(bool (*fn)(int key, char ch))
{
    s_key_sink = fn;
}

/* Physical and virtual keys share the same explicitly active field. */

/* Keys that mean the same thing again if you hold them. Enter and Tab do not:
 * one is a decision and the other moves focus, and repeating either is how a
 * held finger fills a form or walks off the end of it. */
static bool repeatable(board_key_t k)
{
    return k == BOARD_KEY_CHAR || k == BOARD_KEY_BACKSPACE || k == BOARD_KEY_LEFT || k == BOARD_KEY_RIGHT ||
           k == BOARD_KEY_UP || k == BOARD_KEY_DOWN;
}

/* --- moving between controls with the arrows ------------------------------
 *
 * Outside a text field the arrows move a ring between the controls of the
 * foreground view or modal -- the same scope a field must be in to take text
 * -- to the nearest one in that direction; Enter presses it and Esc goes back.
 * Inside a field they never leave it: the cursor is what they move there, and
 * Esc ends the editing and leaves the ring on the field to carry on from.
 *
 * Spatial rather than tab order, because the screens are grids and two-column
 * lists, and the order objects were created in is not an order anybody sees.
 * The ring only exists while the keyboard is being used: a touch clears it, as
 * on a phone with a keyboard. */
#define NAV_MAX 256
/* The arrows put the ring here, rather than Esc leaving it on the field just
 * edited. Only then does typing start editing: Esc is a promise that further
 * keys go nowhere until somebody chooses a field again. */
static bool s_nav_arrived;
static lv_style_t s_ring;
static bool s_ring_ready;

static lv_obj_t *nav_scope(void)
{
    lv_obj_t *scope = s_overlay ? s_overlay : s_view;
    return scope ? scope : lv_screen_active();
}

static bool nav_inside(const lv_area_t *a, int32_t x, int32_t y)
{
    return x >= a->x1 && x <= a->x2 && y >= a->y1 && y <= a->y2;
}

/* Covered by something drawn over it: a later sibling, of it or of any
 * ancestor inside the scope, that is not hidden and contains its centre. The
 * case that matters is os_swipe's row, whose delete button sits BEHIND an
 * opaque front panel -- a finger cannot reach it, so the ring must not either:
 * it went there, out of sight, and Enter on it did nothing. */
static bool nav_covered(lv_obj_t *o)
{
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const lv_point_t c = {(a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2};
    const lv_obj_t *scope = nav_scope();
    for (lv_obj_t *n = o; n && n != scope; n = lv_obj_get_parent(n)) {
        lv_obj_t *p = lv_obj_get_parent(n);
        if (!p) {
            break;
        }
        const int32_t cnt = (int32_t)lv_obj_get_child_count(p);
        for (int32_t i = lv_obj_get_index(n) + 1; i < cnt; i++) {
            lv_obj_t *s = lv_obj_get_child(p, i);
            if (lv_obj_is_hidden(s) || lv_obj_is_floating(s)) {
                continue;
            }
            lv_area_t sa;
            lv_obj_get_coords(s, &sa);
            if (nav_inside(&sa, c.x, c.y)) {
                return true;
            }
        }
    }
    return false;
}

/* Whether it does something other than answer a hold: Enter is a tap, so a value
 * that is copied by holding it has nothing for the ring. */
static bool nav_answers(lv_obj_t *o)
{
    for (uint32_t i = 0; i < lv_obj_get_event_count(o); i++) {
        if ((lv_obj_get_event_dsc(o, i)->filter & ~(uint32_t)LV_EVENT_PREPROCESS) != LV_EVENT_LONG_PRESSED) {
            return true;
        }
    }
    return false;
}

/* Something a finger could press: clickable, with a handler of its own (LVGL
 * makes every container clickable, and a bare one does nothing), or a field,
 * and not hidden under something else. */
static bool nav_candidate(lv_obj_t *o)
{
    if (!lv_obj_is_clickable(o)) {
        return false;
    }
    if (lv_obj_get_width(o) <= 0 || lv_obj_get_height(o) <= 0) {
        return false;
    }
    if (!find_field(o) && !nav_answers(o)) {
        return false;
    }
    return eligible(o) && !nav_covered(o);
}

/* The innermost ones. A launcher page, a list or a card that takes taps of
 * its own (to swipe, to dismiss) holds the controls the arrows are for; the
 * ring belongs on those, so a candidate with candidates inside is skipped. */
static int nav_collect(lv_obj_t *o, lv_obj_t **out, int n)
{
    if (n >= NAV_MAX || lv_obj_is_hidden(o)) {
        return n;
    }
    const int before = n;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o) && n < NAV_MAX; i++) {
        n = nav_collect(lv_obj_get_child(o, i), out, n);
    }
    if (n == before && n < NAV_MAX && o != nav_scope() && nav_candidate(o)) {
        out[n++] = o;
    }
    return n;
}

/* WHERE THE RING WAS, WHEN A REBUILD TOOK ITS CONTROL AWAY. Lists rebuild
 * themselves -- Meshtastic's on every packet that changes a conversation --
 * and the ring went with the deleted row, so it vanished under the user every
 * few seconds. The next tick puts it back on whatever now sits in that place,
 * if the scope is still the one it was lost from. */
static lv_area_t s_nav_lost;
static bool s_nav_lost_arrived;

static void nav_deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) != s_nav) {
        return;
    }
    lv_obj_get_coords(s_nav, &s_nav_lost);
    s_nav_lost_scope = nav_scope();
    s_nav_lost_arrived = s_nav_arrived;
    s_nav = NULL;
}

static void nav_clear(void)
{
    s_nav_lost_scope = NULL;
    if (!s_nav) {
        return;
    }
    lv_obj_remove_event_cb(s_nav, nav_deleted);
    lv_obj_remove_state(s_nav, LV_STATE_FOCUS_KEY);
    lv_obj_remove_style(s_nav, &s_ring, LV_STATE_FOCUS_KEY);
    s_nav = NULL;
}

static void nav_set(lv_obj_t *o)
{
    s_nav_arrived = false;
    if (o == s_nav) {
        return;
    }
    nav_clear();
    if (!o) {
        return;
    }
    if (!s_ring_ready) {
        /* 2 dp of the cursor's blue, following the control's own corner
         * radius, drawn INSIDE its edge: a list row fills its list and a field
         * sits in a header that clips, and an outline outside either was cut
         * away -- the ring was there and nothing showed. */
        lv_style_init(&s_ring);
        lv_style_set_outline_width(&s_ring, 4);
        lv_style_set_outline_pad(&s_ring, -4);
        lv_style_set_outline_color(&s_ring, lv_color_hex(OS_C_LINK));
        lv_style_set_outline_opa(&s_ring, LV_OPA_COVER);
        s_ring_ready = true;
    }
    s_nav = o;
    lv_obj_add_style(o, &s_ring, LV_STATE_FOCUS_KEY);
    lv_obj_add_state(o, LV_STATE_FOCUS_KEY);
    lv_obj_add_event_cb(o, nav_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
    /* A paged container (the launcher) snaps when a finger lets go; scrolled
     * from here it would stop between two pages, so settle it on one. */
    for (lv_obj_t *p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
        if (lv_obj_get_scroll_snap_x(p) != LV_SCROLL_SNAP_NONE ||
            lv_obj_get_scroll_snap_y(p) != LV_SCROLL_SNAP_NONE) {
            lv_obj_update_snap(p, LV_ANIM_ON);
        }
    }
}

/* Gap between two ranges on one axis; 0 when they overlap. */
static int32_t nav_gap(int32_t a1, int32_t a2, int32_t b1, int32_t b2)
{
    if (b1 > a2) {
        return b1 - a2;
    }
    if (a1 > b2) {
        return a1 - b2;
    }
    return 0;
}

/* The first control in reading order, top-left. */
static lv_obj_t *nav_first(lv_obj_t *const *cand, int n)
{
    lv_obj_t *best = NULL;
    lv_area_t ba = {0};
    for (int i = 0; i < n; i++) {
        lv_area_t a;
        lv_obj_get_coords(cand[i], &a);
        if (!best || a.y1 < ba.y1 - 8 || (a.y1 <= ba.y1 + 8 && a.x1 < ba.x1)) {
            best = cand[i];
            ba = a;
        }
    }
    return best;
}
/* How far `a` lies past `c` in the arrow's direction; -1 when it is behind.
 * Wholly on that side (a few px of tolerance for touching edges), or failing
 * that its centre is: a wide row below a narrow button is still "down" from it. */
static int32_t nav_ahead(board_key_t key, const lv_area_t *c, const lv_area_t *a)
{
    const bool horiz = key == BOARD_KEY_LEFT || key == BOARD_KEY_RIGHT;
    int32_t ahead;
    switch (key) {
    case BOARD_KEY_RIGHT:
        ahead = a->x1 - c->x2;
        break;
    case BOARD_KEY_LEFT:
        ahead = c->x1 - a->x2;
        break;
    case BOARD_KEY_DOWN:
        ahead = a->y1 - c->y2;
        break;
    default:
        ahead = c->y1 - a->y2;
        break;
    }
    if (ahead >= -4) {
        return ahead < 0 ? 0 : ahead;
    }
    const int32_t cc = horiz ? (c->x1 + c->x2) / 2 : (c->y1 + c->y2) / 2;
    const int32_t ac = horiz ? (a->x1 + a->x2) / 2 : (a->y1 + a->y2) / 2;
    const bool fwd = key == BOARD_KEY_RIGHT || key == BOARD_KEY_DOWN;
    if (fwd ? ac <= cc : ac >= cc) {
        return -1;
    }
    return fwd ? ac - cc : cc - ac;
}
static void nav_move(board_key_t key)
{
    static lv_obj_t *cand[NAV_MAX];
    const int n = nav_collect(nav_scope(), cand, 0);
    if (n == 0) {
        return;
    }
    if (s_nav && !nav_candidate(s_nav)) {
        nav_clear();
    }

    /* The first arrow shows where the ring is rather than moving it. */
    if (!s_nav) {
        nav_set(nav_first(cand, n));
        s_nav_arrived = true;
        return;
    }

    lv_area_t c;
    lv_obj_get_coords(s_nav, &c);
    const bool horiz = key == BOARD_KEY_LEFT || key == BOARD_KEY_RIGHT;
    lv_obj_t *best = NULL;
    int64_t best_score = 0;
    for (int i = 0; i < n; i++) {
        lv_area_t a;
        lv_obj_get_coords(cand[i], &a);
        const int32_t ahead = cand[i] == s_nav ? -1 : nav_ahead(key, &c, &a);
        if (ahead < 0) {
            continue;
        }
        /* Sideways distance counts three times over: in a grid the next
         * column on the same row must beat a closer cell on the row below. */
        const int32_t side = horiz ? nav_gap(c.y1, c.y2, a.y1, a.y2) : nav_gap(c.x1, c.x2, a.x1, a.x2);
        const int64_t score = (int64_t)ahead + 3 * (int64_t)side;
        if (!best || score < best_score) {
            best = cand[i];
            best_score = score;
        }
    }
    if (best) {
        nav_set(best);
    }
    s_nav_arrived = s_nav != NULL;
}

static void nav_restore(void)
{
    lv_obj_t *scope = s_nav_lost_scope;
    s_nav_lost_scope = NULL;
    if (s_nav || scope != nav_scope() || s_active) {
        return;
    }
    static lv_obj_t *cand[NAV_MAX];
    const int n = nav_collect(scope, cand, 0);
    const int32_t cx = (s_nav_lost.x1 + s_nav_lost.x2) / 2;
    const int32_t cy = (s_nav_lost.y1 + s_nav_lost.y2) / 2;
    for (int i = 0; i < n; i++) {
        lv_area_t a;
        lv_obj_get_coords(cand[i], &a);
        if (nav_inside(&a, cx, cy)) {
            nav_set(cand[i]);
            s_nav_arrived = s_nav_lost_arrived;
            return;
        }
    }
}

/* What a finger does, in the order a finger does it -- RELEASED is where LVGL
 * toggles a checkable control, CLICKED is where most handlers live -- and
 * stopping if any of it deleted the control. */
static void nav_press(void)
{
    lv_obj_t *o = s_nav;
    if (!o || !nav_candidate(o)) {
        nav_clear();
        return;
    }
    if (find_field(o)) {
        nav_clear();
        activate(o);
        return;
    }
    static const lv_event_code_t seq[] = {
        LV_EVENT_PRESSED,
        LV_EVENT_RELEASED,
        LV_EVENT_SHORT_CLICKED,
        LV_EVENT_CLICKED,
    };
    for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++) {
        if (lv_obj_send_event(o, seq[i], NULL) != LV_RESULT_OK) {
            return;
        }
    }
}

/* A key with no field being edited. */
static void nav_key(board_key_t key, char ch)
{
    switch (key) {
    case BOARD_KEY_LEFT:
    case BOARD_KEY_RIGHT:
    case BOARD_KEY_UP:
    case BOARD_KEY_DOWN:
        nav_move(key);
        break;
    case BOARD_KEY_ENTER:
        nav_press();
        break;
    case BOARD_KEY_ESC:
        nav_clear();
        if (s_key_action) {
            s_key_action((int)BOARD_KEY_ESC);
        }
        break;
    case BOARD_KEY_CHAR:
        /* Typing on a field the ring is on starts editing it, with that
         * character: an editor that opened without taking focus (a new note)
         * should not swallow the first word until somebody presses Enter. */
        if (s_nav && s_nav_arrived && find_field(s_nav)) {
            lv_obj_t *ta = s_nav;
            nav_clear();
            activate(ta);
            if (focused_ta() == ta) {
                char text[] = {ch, '\0'};
                add_typed(ta, text);
            }
        }
        break;
    default:
        break;
    }
}

/* One key's effect on the focused field. Split out because the repeat below
 * has to reach exactly the same code the first press did. */
static void apply_key(board_key_t key, char ch)
{
    /* Tab can begin editing when no field is active. */
    if (key == BOARD_KEY_TAB) {
        input_field_t *start = find_field(s_active ? s_active : s_nav);
        input_field_t *f = start && start->next ? start->next : s_fields;
        input_field_t *first = f;
        while (f) {
            if (eligible(f->obj)) {
                nav_clear();
                activate(f->obj);
                break;
            }
            f = f->next ? f->next : s_fields;
            if (f == first) {
                break;
            }
        }
        return;
    }

    lv_obj_t *ta = focused_ta();
    if (ta == NULL) {
        nav_key(key, ch);
        return;
    }
    switch (key) {
    case BOARD_KEY_CHAR: {
        char text[] = {ch, '\0'};
        add_typed(ta, text);
        break;
    }
    case BOARD_KEY_BACKSPACE:
        lv_textarea_delete_char(ta);
        break;
    case BOARD_KEY_LEFT:
        lv_textarea_cursor_left(ta);
        break;
    case BOARD_KEY_RIGHT:
        lv_textarea_cursor_right(ta);
        break;
    case BOARD_KEY_UP:
        lv_textarea_cursor_up(ta);
        break;
    case BOARD_KEY_DOWN:
        lv_textarea_cursor_down(ta);
        break;
    case BOARD_KEY_ENTER:
        /* Enter inserts a newline in multiline fields and commits a single line. */
        if (!lv_textarea_get_one_line(ta)) {
            lv_textarea_add_char(ta, '\n');
        } else {
            /* "Done" is what the drawn keyboard's OK key means, so it has to
             * do the same thing here -- the keyboard goes away -- as well as
             * telling the app, which is how a compose field sends. */
            lv_obj_send_event(ta, LV_EVENT_READY, NULL);
            os_input_hide();
        }
        break;
    case BOARD_KEY_ESC:
        /* Out of the field, and the ring on it: the arrows carry on from here. */
        os_input_hide();
        nav_set(ta);
        break;
    default:
        break;   /* modifiers are already applied; F-keys are unbound */
    }
}

/* 20 ms while a keyboard is fitted, because this is a keyboard. Without one
 * the timer would still wake the LVGL task fifty times a second for a read
 * that answers false before touching the bus -- on the AIR, which cannot carry
 * the accessory, for ever. Half a second is only how long plugging one in
 * takes to be noticed. */
#define KEY_POLL_MS   20
#define KEY_ABSENT_MS 500

static void key_tick(lv_timer_t *t)
{
    static uint32_t period = KEY_POLL_MS;
    const uint32_t want = board_keyboard_present() ? KEY_POLL_MS : KEY_ABSENT_MS;
    if (want != period) {
        period = want;
        lv_timer_set_period(t, want);
    }
    if (want == KEY_ABSENT_MS) {
        s_held = BOARD_KEY_NONE;
        return;
    }

    board_key_event_t ev;
    bool saw_any = false;

    /* Bounded: the TCA8418's FIFO is ten deep, and draining it without a
     * bound would let a stuck matrix hold the LVGL task. */
    for (int i = 0; i < 12 && board_read_key(&ev); i++) {
        saw_any = true;

        if (!ev.down) {
            /* A release ends the repeat, but only its own -- rolling off one
             * key onto another must not cancel the one now held. */
            if (ev.key == s_held) {
                s_held = BOARD_KEY_NONE;
            }
            continue;
        }

        /* A KEY IS A TOUCH, as far as the screen is concerned, or the display
         * would time out mid-sentence while somebody types. And a key on a dark screen WAKES it and
         * types nothing: the first press of a sentence would otherwise be
         * swallowed by the same wake that revealed the field. */
        if (!os_power_screen_is_on()) {
            os_power_wake();
            s_held = BOARD_KEY_NONE;
            continue;
        }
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
            if (s_key_action) {
                s_key_action((int)ev.key);
            }
            continue;
        }
        if (s_kb_mode == OS_KB_ONSCREEN) {
            continue;   /* physical keys type nothing */
        }

        apply_key(ev.key, ev.ch);

        if (repeatable(ev.key)) {
            s_held = ev.key;
            s_held_ch = ev.ch;
            s_repeat_at = lv_tick_get() + REPEAT_DELAY_MS;
        } else {
            s_held = BOARD_KEY_NONE;
        }
    }

    if (s_held == BOARD_KEY_NONE) {
        return;
    }
    if (s_kb_mode == OS_KB_ONSCREEN) {
        s_held = BOARD_KEY_NONE;
        return;
    }
    /* A field that has gone away takes the repeat with it -- otherwise closing
     * a screen mid-hold leaves a key deleting into whatever is focused next. */
    if (focused_ta() == NULL && s_nav == NULL) {
        s_held = BOARD_KEY_NONE;
        return;
    }
    /* Signed difference, so the comparison survives the tick counter wrapping
     * -- which it does every 49 days, and a keyboard that stops repeating on
     * one particular afternoon is a bug nobody would ever reproduce. */
    if ((int32_t)(lv_tick_get() - s_repeat_at) < 0) {
        return;
    }

    apply_key(s_held, s_held_ch);
    s_repeat_at = lv_tick_get() + REPEAT_EVERY_MS;
    /* A held key is somebody at the device, so the screen stays up for it. */
    if (!saw_any) {
        os_power_wake();
    }
}

void os_input_init(void)
{
    if (s_keyboard != NULL) {
        return;
    }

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
    lv_obj_set_style_pad_left(s_keyboard, KB_EDGE_INSET, LV_PART_MAIN);
    lv_obj_set_style_pad_right(s_keyboard, KB_EDGE_INSET, LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_keyboard, KB_ROW_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_keyboard, KB_EDGE_INSET, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_keyboard, KB_ROW_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_keyboard, KB_COLUMN_GAP, LV_PART_MAIN);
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
    if (s_key_timer == NULL) {
        s_key_timer = lv_timer_create(key_tick, KEY_POLL_MS, NULL);
    }
    lv_timer_create(input_tick, 30, NULL);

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
    lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(ta, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(ta, lv_color_hex(OS_C_LINK), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_opa(ta, LV_OPA_COVER, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_anim_duration(ta, 700, LV_PART_CURSOR);
    lv_textarea_set_cursor_click_pos(ta, true);
}

static void bind_field(lv_obj_t *ta, lv_keyboard_mode_t mode, bool multiline)
{
    if (!ta) {
        return;
    }
    os_ui_lock();
    input_field_t *f = find_field(ta);
    if (!f) {
        f = lv_malloc(sizeof *f);
        if (!f) {
            os_ui_unlock();
            return;
        }
        *f = (input_field_t){.obj = ta};
        input_field_t **tail = &s_fields;
        while (*tail) {
            tail = &(*tail)->next;
        }
        *tail = f;
        prepare_field(ta);
        lv_obj_add_event_cb(ta, textarea_event, LV_EVENT_ALL, NULL);
    }
    f->mode = mode;
    f->multiline = multiline;
    f->autocap = multiline;
    os_ui_unlock();
}

void os_input_bind(lv_obj_t *textarea)
{
    bind_field(textarea, LV_KEYBOARD_MODE_TEXT_LOWER, false);
}
void os_input_bind_multiline(lv_obj_t *textarea)
{
    bind_field(textarea, LV_KEYBOARD_MODE_TEXT_LOWER, true);
}
void os_input_bind_number(lv_obj_t *textarea)
{
    bind_field(textarea, LV_KEYBOARD_MODE_NUMBER, false);
}

void os_input_set_autocap(lv_obj_t *textarea, bool enabled)
{
    os_ui_lock();
    input_field_t *f = find_field(textarea);
    if (f) {
        f->autocap = enabled;
        s_case_dirty = true;
        if (s_active == textarea) {
            sync_case();
        }
    }
    os_ui_unlock();
}

void os_input_hide(void)
{
    os_ui_lock();
    lv_obj_t *ta = s_active;
    s_active = NULL;
    s_held = BOARD_KEY_NONE;
    s_case = CASE_AUTO;
    s_case_dirty = true;
    s_active_btn = LV_BUTTONMATRIX_BUTTON_NONE;
    if (s_keyboard) {
        lv_keyboard_set_textarea(s_keyboard, NULL);
        show_kb(false);
    }
    if (ta) {
        lv_obj_send_event(ta, LV_EVENT_DEFOCUSED, NULL);
    }
    os_ui_unlock();
}
