/*
 * Contacts — an address book that is a .vcf on the internal partition.
 *
 * On /store and not the card, because an address book has to survive a missing
 * microSD and a reflash, which is what that partition is for. One file, because
 * os_store can only read and write whole files and because that is how alarms
 * already work. Flash wear is not the concern it was for aircraft sightings:
 * that was a write per sighting, continuously; this is a write per deliberate
 * action, tens per year.
 *
 * Four screens: the list, a contact, the editor, and import. Import is the only
 * one worth arguing about — it shows what it is ABOUT to do and writes nothing
 * until the summary is accepted, because "I imported the wrong file" has no
 * undo when the result is merged into one file.
 *
 * No photos. 200 contacts of them would want 40 MB against an 832 KiB partition,
 * so they are dropped on import and the summary says how many, which makes it a
 * decision rather than a silent loss. Initials on a colour derived from the
 * name stand in, and the same name always gets the same colour.
 */
#include "app_contacts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "os_empty.h"
#include "os_codeview.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_label.h"
#include "os_list.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_store.h"
#include "os_storage.h"
#include "board.h"
#include "os_swipe.h"
#include "vcard.h"
#include "esp_attr.h"

#include "app_contacts_i18n_K.inc"

static const char *T(int id)
{
    const char *s = K_STR[os_i18n_lang()][id];
    return s ? s : K_STR[OS_LANG_EN][id];
}

#define BOOK_PATH    OS_STORE_ROOT "/contacts.vcf"
#define MAX_CONTACTS 512
/* Enough for MAX_CONTACTS fully-populated cards with their preserved extras.
 * Read and write both use it, so a book that fits in memory always fits back
 * on disk -- which is load-bearing: a book that emitted larger than this could
 * be written and then never read again. */
#define FILE_MAX (640u * 1024u)

/* --- the book ------------------------------------------------------------- */

/* Why a save did not happen. A silent `false` that nobody checks would leave
 * a contact on screen looking saved and gone at the next boot. They are separate because they call for different
 * things from the person holding the device. */
typedef enum {
    BOOK_OK = 0,
    BOOK_NO_SPACE,     /* the write failed and the partition is nearly full */
    BOOK_UNREADABLE,   /* the file exists but would not read; never write over
                        * it, because overwriting what we failed to read is how
                        * an address book disappears untouched */
    BOOK_FAILED,       /* the write failed for some other reason */
} book_err_t;

static vcard_t *s_book;
static int s_count;
static bool s_dirty;
static bool s_unreadable;
static book_err_t s_err;          /* what the list should be saying, if anything */
static bool s_cap_hit;      /* the list is full and something did not fit */

/* THE LIST IS REBUILT WHEN THE BOOK CHANGES, NOT WHENEVER A SCREEN CLOSES.
 *
 * on_resume() called show_list() unconditionally, on the reasoning that an edit
 * changes the order and the list behind would be stale. True, and it made every
 * step BACK from a contact rebuild sixty rows of nine objects each: measured on
 * the board, a third of a second of frozen interface per tap, and the smoke
 * sweep alone triggered it thirty times.
 *
 * So the three places that actually change the book say so, and returning from
 * a screen that changed nothing costs nothing. */
static bool s_list_stale;
/* The book has been read from the store at least once. Not the same as
 * s_book being allocated: the first open with no store yet must try again. */
static bool s_loaded;
static int s_imported = -1; /* how many the last import added; -1 = not an import */

static void *big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p ? p : heap_caps_malloc(n, MALLOC_CAP_DEFAULT);
}

static int cmp_cards(const void *a, const void *b)
{
    return vcard_compare((const vcard_t *)a, (const vcard_t *)b);
}

static void sort_book(void)
{
    if (s_count > 1) {
        qsort(s_book, (size_t)s_count, sizeof(vcard_t), cmp_cards);
    }
}

static void book_load(void)
{
    s_count = 0;
    s_unreadable = false;
    if (!s_book || !os_store_ready()) {
        return;
    }

    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return;
    }
    int n = os_store_read(BOOK_PATH, buf, FILE_MAX);
    if (n > 0) {
        s_count = vcard_parse(buf, (size_t)n, s_book, MAX_CONTACTS, NULL);
    } else if (n < 0) {
        /* os_store_read returns -1 for "missing" AND for "larger than the
         * buffer", and those want opposite behaviour: one is an empty book,
         * the other is a book that must not be written over. Read as empty,
         * it would be one save away from being destroyed. The file either opens
         * or it does not. */
        FILE *f = fopen(BOOK_PATH, "rb");
        if (f) {
            s_unreadable = true;
            fclose(f);
        }
    }
    free(buf);
    sort_book();
    s_loaded = true;
}

static book_err_t book_save(void)
{
    if (!os_store_ready()) {
        return BOOK_FAILED;
    }
    if (s_unreadable) {
        return BOOK_UNREADABLE;
    }
    /* An empty book is the file's absence, not an empty file: "never had one"
     * and "deleted the last one" should look the same on the next boot. */
    if (s_count == 0) {
        bool ok = os_store_remove(BOOK_PATH);
        if (ok) {
            s_dirty = false;
        }
        return ok ? BOOK_OK : BOOK_FAILED;
    }

    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return BOOK_FAILED;
    }
    size_t n = vcard_emit_all(s_book, s_count, buf, FILE_MAX);
    bool ok = n && os_store_write(BOOK_PATH, buf, n);
    free(buf);
    if (ok) {
        s_dirty = false;
        return BOOK_OK;
    }
    return os_store_low() ? BOOK_NO_SPACE : BOOK_FAILED;
}

/* --- the avatar ----------------------------------------------------------- */

/* The same name always gets the same colour, so a face in the list is
 * recognisable before it is read. Eight hues that all carry white text. */
static uint32_t name_colour(const char *s)
{
    static const uint32_t PALETTE[8] = {
        0x4c8dff,
        0x7c5cff,
        0xd6336c,
        0x2f9e44,
        0xe8590c,
        0x0c8599,
        0xae3ec9,
        0xb26a00,
    };
    uint32_t h = 2166136261u;                       /* FNV-1a, for spread */
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return PALETTE[h & 7];
}

/* First letter of the given name and of the family name. UTF-8, so a letter can
 * be several bytes and taking one would draw half of an Á. */
static void initials(const vcard_t *c, char *out, size_t max)
{
    char disp[VCARD_NAME_MAX * 2];
    const char *a = c->given[0] ? c->given : NULL;
    const char *b = c->family[0] ? c->family : NULL;
    if (!a && !b) {
        vcard_display_name(c, disp, sizeof disp);
        a = disp;
    }

    size_t o = 0;
    for (int k = 0; k < 2; k++) {
        const char *s = k ? b : a;
        if (!s || !s[0]) {
            continue;
        }
        size_t len = 1;
        unsigned char ch = (unsigned char)s[0];
        if (ch >= 0xF0) {
            len = 4;
        } else if (ch >= 0xE0) {
            len = 3;
        } else if (ch >= 0xC0) {
            len = 2;
        }
        if (o + len >= max) {
            break;
        }
        memcpy(out + o, s, len);
        o += len;
    }
    out[o] = '\0';
    if (!out[0]) {
        out[0] = '?';
        out[1] = '\0';
    }
}

static lv_obj_t *avatar(lv_obj_t *parent, const vcard_t *c, int size)
{
    char disp[VCARD_NAME_MAX * 2];
    char ini[8];
    vcard_display_name(c, disp, sizeof disp);
    initials(c, ini, sizeof ini);

    lv_obj_t *a = lv_obj_create(parent);
    lv_obj_set_size(a, size, size);
    lv_obj_set_style_radius(a, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(a, lv_color_hex(name_colour(disp)), LV_PART_MAIN);
    lv_obj_set_style_border_width(a, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(a, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(a, false);
    lv_obj_set_clickable(a, false);

    lv_obj_t *l = lv_label_create(a);
    lv_label_set_text(l, ini);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_center(l);
    return a;
}

/* --- shared furniture ----------------------------------------------------- */

static lv_obj_t *s_root;
static lv_obj_t *s_list, *s_search, *s_header, *s_toolbar, *s_results, *s_search_wrap, *s_clear;
static char s_query[VCARD_NAME_MAX * 2];
EXT_RAM_BSS_ATTR static int s_shown[MAX_CONTACTS], s_nshown;
static int s_open = -1;      /* which contact the detail view is showing */

static lv_obj_t *flat_row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(r, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(r, false);
    return r;
}

/* `material` picks the face. An AETHER_SYM_* glyph lives in aether_icons_20 and
 * NOT in the text face, so a label carrying one has to name its own font or it
 * draws as an empty box -- which is invisible to whoever wrote it, because the
 * LV_SYMBOL_* glyphs beside it are baked into aether_font_16 and come out fine.
 * --audit-fonts caught this one; it has caught it before. */
static lv_obj_t *icon_btn(lv_obj_t *parent, const char *sym, uint32_t colour, lv_event_cb_t cb, bool material)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 96, 96);
    os_touch_reach(b, 96, 96);   /* §2: drawing stays, target reaches */
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    if (material) {
        lv_obj_set_style_text_font(l, &aether_icons_20, LV_PART_MAIN);
    }
    lv_obj_center(l);
    return b;
}

static lv_obj_t *wide_btn(lv_obj_t *parent, const char *text, uint32_t colour, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_min_height(b, 96, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *text_label(lv_obj_t *parent, const char *text, uint32_t colour, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    return l;
}

/* One type scale for every screen and orientation. */
static lv_obj_t *body_text(lv_obj_t *parent, const char *text, uint32_t colour)
{
    return text_label(parent, text, colour, &aether_font_26);
}

static lv_obj_t *secondary_text(lv_obj_t *parent, const char *text)
{
    return text_label(parent, text, OS_C_DIM, &aether_font_20);
}

static lv_obj_t *heading(lv_obj_t *parent, const char *text)
{
    return text_label(parent, text, OS_C_TEXT, &aether_font_32);
}

static void column_root(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_text_font(root, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(root, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);
}

/* A screen taller than its root must say so, or in landscape — 464 px once the
 * bars are out — everything below the fold is simply unreachable. */
static void scrollable(lv_obj_t *root)
{
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
}

static void show_list(void);

/* --- the editor ----------------------------------------------------------- */

EXT_RAM_BSS_ATTR static vcard_t s_edit;          /* what is being edited, before it is kept */
static bool s_edit_is_new;
/* A contact read from a code, waiting for the app to open on it. The editor
 * says where it came from, warns when it is somebody already in the book, and
 * a save lands on the new contact rather than on the list. */
EXT_RAM_BSS_ATTR static vcard_t s_pending;
static bool s_pending_set;
static bool s_from_code;
static int s_dup = -1;       /* who in the book it matches, or -1 */
static bool s_just_saved;     /* the detail view says "saved" once */
/* The detail view was opened from the duplicate warning, over an editor that
 * is still open: look, do not touch -- editing it there would overwrite the
 * form underneath. */
static bool s_peek;
static lv_obj_t *s_edit_root;
static lv_obj_t *s_f_given, *s_f_family, *s_f_org, *s_f_title, *s_f_note;
static lv_obj_t *s_f_tel[VCARD_TEL_MAX], *s_dd_tel[VCARD_TEL_MAX];
static lv_obj_t *s_f_email[VCARD_EMAIL_MAX], *s_dd_email[VCARD_EMAIL_MAX];
static lv_obj_t *s_f_bd, *s_f_bm, *s_f_by;
static bool s_bday_shown;

/* The vCard TYPE this build offers, in the language on screen. The FILE keeps
 * the raw type -- "CELL", not "móvil" -- so the card still means something to
 * whatever reads it next. */
static const char *type_name(const char *raw)
{
    if (!raw || !raw[0]) {
        return T(K_T_OTHER);
    }
    if (!strcasecmp(raw, "CELL") || !strcasecmp(raw, "MOBILE") || !strcasecmp(raw, "IPHONE")) {
        return T(K_T_CELL);
    }
    if (!strcasecmp(raw, "HOME")) {
        return T(K_T_HOME);
    }
    if (!strcasecmp(raw, "WORK")) {
        return T(K_T_WORK);
    }
    if (!strcasecmp(raw, "MAIN")) {
        return T(K_T_MAIN);
    }
    if (!strcasecmp(raw, "FAX")) {
        return T(K_T_FAX);
    }
    return T(K_T_OTHER);
}

/* Options for the picker, and the index the current value sits at. A type the
 * card carried that we do not offer -- iOS writes plenty -- lands on "other"
 * rather than being dropped from the list and silently changing on save. */
static int type_options(const char *const *types, const char *cur, char *out, size_t max)
{
    size_t o = 0;
    int sel = 0;
    out[0] = '\0';
    for (int i = 0; types[i]; i++) {
        const char *n = type_name(types[i]);
        int add = snprintf(out + o, max - o, "%s%s", i ? "\n" : "", n);
        if (add > 0 && (size_t)add < max - o) {
            o += (size_t)add;
        }
        if (cur && !strcasecmp(cur, types[i])) {
            sel = i;
        }
    }
    return sel;
}

static void field_pull(lv_obj_t *ta, char *dst, size_t cap)
{
    const char *s = ta ? lv_textarea_get_text(ta) : "";
    size_t n = strlen(s);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, s, n);
    dst[n] = '\0';
}

static int field_int(lv_obj_t *ta)
{
    return ta ? atoi(lv_textarea_get_text(ta)) : 0;
}

/* Everything on screen back into s_edit. Called before every rebuild and
 * before saving, so adding a row never costs what was already typed. */
static void editor_pull(void)
{
    if (!s_edit_root) {
        return;
    }
    field_pull(s_f_given, s_edit.given, sizeof s_edit.given);
    field_pull(s_f_family, s_edit.family, sizeof s_edit.family);
    field_pull(s_f_org, s_edit.org, sizeof s_edit.org);
    field_pull(s_f_title, s_edit.title, sizeof s_edit.title);
    field_pull(s_f_note, s_edit.note, sizeof s_edit.note);

    for (int i = 0; i < s_edit.ntel; i++) {
        field_pull(s_f_tel[i], s_edit.tel[i].value, VCARD_VALUE_MAX);
        if (s_dd_tel[i]) {
            uint32_t k = lv_dropdown_get_selected(s_dd_tel[i]);
            snprintf(s_edit.tel[i].label, VCARD_LABEL_MAX, "%s", VCARD_TEL_TYPES[k]);
        }
    }
    for (int i = 0; i < s_edit.nemail; i++) {
        field_pull(s_f_email[i], s_edit.email[i].value, VCARD_VALUE_MAX);
        if (s_dd_email[i]) {
            uint32_t k = lv_dropdown_get_selected(s_dd_email[i]);
            snprintf(s_edit.email[i].label, VCARD_LABEL_MAX, "%s", VCARD_EMAIL_TYPES[k]);
        }
    }
    if (s_bday_shown) {
        /* A date that is not a date leaves the stored one alone. Clearing it
         * on a typo would lose a birthday nobody asked to remove -- the way to
         * remove one is the button that says so. */
        vcard_bday_set(&s_edit, field_int(s_f_by), field_int(s_f_bm), field_int(s_f_bd));
    }
}

static void editor_build(lv_obj_t *root);
static void push_detail(int index);
static void push_detail_peek(int index, bool peek);
static void editor_save_cb(lv_event_t *ev);
static void editor_cancel_cb(lv_event_t *ev);

static void editor_rebuild(void)
{
    if (!s_edit_root) {
        return;
    }
    editor_pull();
    os_input_hide();
    lv_obj_clean(s_edit_root);
    editor_build(s_edit_root);
}

static void add_tel_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    editor_pull();
    if (s_edit.ntel < VCARD_TEL_MAX) {
        memset(&s_edit.tel[s_edit.ntel], 0, sizeof s_edit.tel[0]);
        snprintf(s_edit.tel[s_edit.ntel].label, VCARD_LABEL_MAX, "%s", VCARD_TEL_TYPES[0]);
        s_edit.ntel++;
    }
    editor_rebuild();
}

static void add_email_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    editor_pull();
    if (s_edit.nemail < VCARD_EMAIL_MAX) {
        memset(&s_edit.email[s_edit.nemail], 0, sizeof s_edit.email[0]);
        snprintf(s_edit.email[s_edit.nemail].label, VCARD_LABEL_MAX, "%s", VCARD_EMAIL_TYPES[0]);
        s_edit.nemail++;
    }
    editor_rebuild();
}

static void del_tel_cb(lv_event_t *ev)
{
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    os_haptic_click();
    editor_pull();
    if (i >= 0 && i < s_edit.ntel) {
        memmove(&s_edit.tel[i], &s_edit.tel[i + 1], sizeof(vcard_field_t) * (size_t)(s_edit.ntel - i - 1));
        s_edit.ntel--;
    }
    editor_rebuild();
}

static void del_email_cb(lv_event_t *ev)
{
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    os_haptic_click();
    editor_pull();
    if (i >= 0 && i < s_edit.nemail) {
        memmove(
            &s_edit.email[i], &s_edit.email[i + 1], sizeof(vcard_field_t) * (size_t)(s_edit.nemail - i - 1));
        s_edit.nemail--;
    }
    editor_rebuild();
}

static void add_bday_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    editor_pull();
    s_bday_shown = true;
    editor_rebuild();
}

static void del_bday_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    editor_pull();
    s_bday_shown = false;
    s_edit.bday[0] = '\0';
    editor_rebuild();
}

/* --- the pieces a row is made of ------------------------------------------ */

static lv_obj_t *field(lv_obj_t *parent, const char *label, const char *value, bool multiline)
{
    if (label) {
        lv_obj_t *group = flat_row(parent);
        lv_obj_set_flex_flow(group, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(group, 4, LV_PART_MAIN);
        secondary_text(group, label);
        parent = group;
    }
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_textarea_set_one_line(ta, !multiline);
    lv_obj_set_height(ta, multiline ? 144 : 96);
    lv_obj_set_style_pad_ver(ta, 28, LV_PART_MAIN);
    lv_textarea_set_text(ta, value ? value : "");
    lv_obj_set_style_bg_color(ta, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_color(ta, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_border_width(ta, 1, LV_PART_MAIN);
    lv_obj_set_style_text_color(ta, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    if (multiline) {
        os_input_bind_multiline(ta);
    } else {
        os_input_bind(ta);
    }
    return ta;
}

/* A round − at the head of a row, the way a phone does it. */
static void minus_btn(lv_obj_t *parent, lv_event_cb_t cb, int index)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 96, 96);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BAD_FILL), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, LV_SYMBOL_MINUS);
    lv_obj_center(l);
}

/* And the green + row that adds one, which is the whole point of not showing
 * four empty slots. */
static void add_row(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *r = flat_row(parent);
    lv_obj_set_style_pad_column(r, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_min_height(r, 96, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 4, LV_PART_MAIN);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(r, true);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *b = lv_button_create(r);
    lv_obj_set_size(b, 30, 30);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_GOOD_FILL), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_set_clickable(b, false);
    lv_obj_t *pl = lv_label_create(b);
    lv_label_set_text(pl, LV_SYMBOL_PLUS);
    lv_obj_center(pl);

    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, text);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
}

/* One phone or email: [−] [type ▾] over the value. The picker is above rather
 * than beside because 540 px will not hold a readable type, a number and two
 * buttons on one line, and the number is what has to stay readable. */
static void contact_row(lv_obj_t *root, const char *const *types, vcard_field_t *f, int index, bool email,
    lv_obj_t **out_dd, lv_obj_t **out_ta)
{
    lv_obj_t *head = flat_row(root);
    lv_obj_set_style_pad_column(head, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_top(head, 6, LV_PART_MAIN);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    minus_btn(head, email ? del_email_cb : del_tel_cb, index);

    char opts[192];
    int sel = type_options(types, f->label, opts, sizeof opts);
    lv_obj_t *dd = lv_dropdown_create(head);
    lv_dropdown_set_options(dd, opts);
    lv_dropdown_set_selected(dd, (uint32_t)sel);
    lv_obj_set_width(dd, 180);
    lv_obj_set_height(dd, 96);
    lv_obj_set_style_pad_ver(dd, 28, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dd, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_color(dd, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_text_color(dd, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    *out_dd = dd;

    *out_ta = field(root, NULL, f->value, false);
}

/* A tinted strip with a line of text: where a contact came from, or who it
 * might already be. Built here rather than as os_modal, because it is part of
 * the form and has to scroll with it. */
static lv_obj_t *notice(lv_obj_t *parent, const char *text, uint32_t bg, uint32_t fg)
{
    lv_obj_t *box = flat_row(parent);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(box, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_radius(box, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_all(box, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(box, OS_TOUCH_GAP, LV_PART_MAIN);
    body_text(box, text, fg);
    return box;
}

static void see_existing_cb(lv_event_t *ev)
{
    (void)ev;
    if (s_dup < 0 || s_dup >= s_count) {
        return;
    }
    os_haptic_click();
    editor_pull();                 /* keep what was typed if they come back */
    os_input_hide();
    push_detail_peek(s_dup, true);
}

static void editor_build(lv_obj_t *root)
{
    heading(root, s_edit_is_new ? T(K_NEW) : T(K_EDIT));
    if (s_from_code) {
        notice(root, T(K_FROM_CODE), OS_C_BLUE_DIM, OS_C_LINK);
        if (s_dup >= 0 && s_dup < s_count) {
            char disp[VCARD_NAME_MAX * 2];
            char msg[160];
            vcard_display_name(&s_book[s_dup], disp, sizeof disp);
            /* The reason the match was made, and it is not always a number:
             * two cards with no number or address are one by name alone. */
            const bool by_name = s_edit.ntel == 0 && s_edit.nemail == 0;
            snprintf(msg, sizeof msg, T(by_name ? K_DUP_NAME : K_DUP_HERE), disp);
            lv_obj_t *box = notice(root, msg, 0x3d2a05, 0xf0b64d);
            wide_btn(box, T(K_SEE_EXISTING), OS_C_BTN, see_existing_cb, NULL);
        }
    }
    s_f_given = field(root, T(K_GIVEN), s_edit.given, false);
    s_f_family = field(root, T(K_FAMILY), s_edit.family, false);
    s_f_org = field(root, T(K_ORG), s_edit.org, false);
    s_f_title = field(root, T(K_TITLE), s_edit.title, false);
    os_input_set_autocap(s_f_given, true);
    os_input_set_autocap(s_f_family, true);
    os_input_set_autocap(s_f_org, true);
    os_input_set_autocap(s_f_title, true);

    /* Only the ones that exist, and a button to add another. Four empty slots
     * apiece filled the screen with nothing and made the note unreachable. */
    for (int i = 0; i < VCARD_TEL_MAX; i++) {
        s_f_tel[i] = s_dd_tel[i] = NULL;
    }
    for (int i = 0; i < s_edit.ntel; i++) {
        contact_row(root, VCARD_TEL_TYPES, &s_edit.tel[i], i, false, &s_dd_tel[i], &s_f_tel[i]);
    }
    if (s_edit.ntel < VCARD_TEL_MAX) {
        add_row(root, T(K_ADD_PHONE), add_tel_cb);
    }

    for (int i = 0; i < VCARD_EMAIL_MAX; i++) {
        s_f_email[i] = s_dd_email[i] = NULL;
    }
    for (int i = 0; i < s_edit.nemail; i++) {
        contact_row(root, VCARD_EMAIL_TYPES, &s_edit.email[i], i, true, &s_dd_email[i], &s_f_email[i]);
    }
    if (s_edit.nemail < VCARD_EMAIL_MAX) {
        add_row(root, T(K_ADD_EMAIL), add_email_cb);
    }

    s_f_bd = s_f_bm = s_f_by = NULL;
    if (s_bday_shown) {
        lv_obj_t *head = flat_row(root);
        lv_obj_set_style_pad_column(head, OS_TOUCH_GAP, LV_PART_MAIN);
        lv_obj_set_style_pad_top(head, 6, LV_PART_MAIN);
        lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        minus_btn(head, del_bday_cb, 0);
        lv_obj_t *l = lv_label_create(head);
        lv_label_set_text(l, T(K_BDAY));
        lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

        int y = 0;
        int m = 0;
        int d = 0;
        vcard_bday_get(&s_edit, &y, &m, &d);
        char sd[8] = "";
        char sm[8] = "";
        char sy[8] = "";
        if (d) {
            snprintf(sd, sizeof sd, "%d", d);
        }
        if (m) {
            snprintf(sm, sizeof sm, "%d", m);
        }
        if (y) {
            snprintf(sy, sizeof sy, "%d", y);
        }

        lv_obj_t *row = flat_row(root);
        lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
        struct {
            lv_obj_t **out;
            const char *ph;
            const char *val;
            int grow;
        } parts[3] = {{&s_f_bd, T(K_DAY), sd, 1}, {&s_f_bm, T(K_MONTH), sm, 1}, {&s_f_by, T(K_YEAR), sy, 2}};
        for (int i = 0; i < 3; i++) {
            lv_obj_t *ta = field(row, NULL, parts[i].val, false);
            lv_textarea_set_placeholder_text(ta, parts[i].ph);
            lv_textarea_set_accepted_chars(ta, "0123456789");
            lv_obj_set_width(ta, 0);
            lv_obj_set_flex_grow(ta, parts[i].grow);
            os_input_bind_number(ta);
            *parts[i].out = ta;
        }
        /* The year may be left empty on purpose: vCard records a day and month
         * with no year, and plenty of people know the date and not the year. */
    } else {
        add_row(root, T(K_ADD_BDAY), add_bday_cb);
    }

    s_f_note = field(root, T(K_NOTE), s_edit.note, true);

    if (s_edit.extra_len) {
        int n = 0;
        for (size_t i = 0; i < s_edit.extra_len; i += strlen(s_edit.extra + i) + 1) {
            n++;
        }
        char msg[96];
        snprintf(msg, sizeof msg, T(K_KEPT), n);
        secondary_text(root, msg);
    }

    lv_obj_t *row = flat_row(root);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_top(row, 6, LV_PART_MAIN);
    lv_obj_t *cancel = wide_btn(row, T(K_CANCEL), OS_C_BTN, editor_cancel_cb, NULL);
    lv_obj_set_flex_grow(cancel, 1);
    lv_obj_set_width(cancel, LV_SIZE_CONTENT);
    bool dup = s_from_code && s_dup >= 0 && s_dup < s_count;
    lv_obj_t *save = wide_btn(row, T(dup ? K_SAVE_ANYWAY : K_SAVE), OS_C_GOOD, editor_save_cb, NULL);
    lv_obj_set_flex_grow(save, 1);
    lv_obj_set_width(save, LV_SIZE_CONTENT);
}

static void editor_save_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    editor_pull();
    os_input_hide();

    /* Rows left blank are not fields. Rebuilt rather than edited in place so a
     * value cleared in the middle closes the gap instead of writing an empty
     * TEL on the next save. */
    vcard_field_t tel[VCARD_TEL_MAX];
    int ntel = 0;
    for (int i = 0; i < s_edit.ntel; i++) {
        if (s_edit.tel[i].value[0]) {
            tel[ntel++] = s_edit.tel[i];
        }
    }
    memcpy(s_edit.tel, tel, sizeof(vcard_field_t) * (size_t)ntel);
    s_edit.ntel = ntel;

    vcard_field_t em[VCARD_EMAIL_MAX];
    int nem = 0;
    for (int i = 0; i < s_edit.nemail; i++) {
        if (s_edit.email[i].value[0]) {
            em[nem++] = s_edit.email[i];
        }
    }
    memcpy(s_edit.email, em, sizeof(vcard_field_t) * (size_t)nem);
    s_edit.nemail = nem;

    char disp[VCARD_NAME_MAX * 2];
    vcard_display_name(&s_edit, disp, sizeof disp);
    if (!disp[0]) {
        os_view_pop();
        return;
    }    /* nothing to file it under */

    if (s_edit_is_new) {
        if (s_count >= MAX_CONTACTS) {
            /* The cap, and it is the one that actually bites: 512 contacts is
             * about 180 KB of an 832 KiB partition, so the list fills long
             * before the flash does. */
            s_cap_hit = true;
            s_imported = -1;
            os_view_pop();
            return;
        }
        s_book[s_count++] = s_edit;
        s_list_stale = true;
    } else if (s_open >= 0 && s_open < s_count) {
        s_book[s_open] = s_edit;
    }
    vcard_t kept = s_edit;
    sort_book();
    s_dirty = true;
    s_list_stale = true;
    s_err = book_save();
    /* The sort has moved things, so the detail view behind us is looking at
     * the wrong index. Go back to the list, which is always right. */
    s_open = -1;
    bool from_code = s_from_code && s_edit_is_new;
    s_from_code = false;
    s_dup = -1;
    os_view_pop();

    /* A contact that arrived from a code lands on itself, saying so: the list
     * would leave the person looking for what they just added. Found by
     * content, because the sort has moved it. */
    if (from_code && s_err == BOOK_OK) {
        for (int i = 0; i < s_count; i++) {
            /* Both are whole-struct copies of one record, padding included. */
            // NOLINTNEXTLINE(bugprone-suspicious-memory-comparison): copies of one record
            if (memcmp(&s_book[i], &kept, sizeof kept) == 0) {
                s_just_saved = true;
                push_detail(i);
                break;
            }
        }
    }
}

static void editor_cancel_cb(lv_event_t *ev)
{
    (void)ev;
    os_input_hide();
    s_from_code = false;
    s_dup = -1;
    os_view_pop();
}

static void editor_create(lv_obj_t *root)
{
    column_root(root);
    scrollable(root);
    s_edit_root = root;
    s_bday_shown = s_edit.bday[0] != '\0';
    editor_build(root);
}

static void editor_destroy(void)
{
    os_input_hide();
    s_edit_root = NULL;
    s_f_given = s_f_family = s_f_org = s_f_title = s_f_note = NULL;
    s_f_bd = s_f_bm = s_f_by = NULL;
    for (int i = 0; i < VCARD_TEL_MAX; i++) {
        s_f_tel[i] = s_dd_tel[i] = NULL;
    }
    for (int i = 0; i < VCARD_EMAIL_MAX; i++) {
        s_f_email[i] = s_dd_email[i] = NULL;
    }
}

static void push_editor(void)
{
    static os_view_t v;
    v.on_create = editor_create;
    v.on_destroy = editor_destroy;
    os_view_push(&v);
}

/* --- the contact ---------------------------------------------------------- */

static void edit_cb(lv_event_t *ev)
{
    (void)ev;
    if (s_open < 0 || s_open >= s_count) {
        return;
    }
    os_haptic_click();
    s_edit = s_book[s_open];
    s_edit_is_new = false;
    push_editor();
}

static void share_cb(lv_event_t *ev)
{
    (void)ev;
    if (s_open < 0 || s_open >= s_count) {
        return;
    }
    os_haptic_click();
    char me[1024];
    char disp[VCARD_NAME_MAX * 2];
    vcard_display_name(&s_book[s_open], disp, sizeof disp);
    if (vcard_mecard(&s_book[s_open], me, sizeof me)) {
        os_codeview_show(me, T(K_MECARD), disp);
    }
}

static void detail_line(lv_obj_t *root, const char *label, const char *value)
{
    if (!value || !value[0]) {
        return;
    }
    lv_obj_t *group = flat_row(root);
    lv_obj_set_flex_flow(group, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(group, 4, LV_PART_MAIN);
    secondary_text(group, label);
    body_text(group, value, OS_C_TEXT);
}

static void detail_create(lv_obj_t *root)
{
    column_root(root);
    scrollable(root);
    if (s_open < 0 || s_open >= s_count) {
        return;
    }
    const vcard_t *c = &s_book[s_open];

    lv_obj_t *head = flat_row(root);
    lv_obj_set_style_pad_column(head, 12, LV_PART_MAIN);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    avatar(head, c, 56);

    lv_obj_t *names = lv_obj_create(head);
    lv_obj_set_height(names, LV_SIZE_CONTENT);
    lv_obj_set_width(names, 0);
    lv_obj_set_flex_grow(names, 1);
    lv_obj_set_style_bg_opa(names, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(names, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(names, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(names, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(names, 4, LV_PART_MAIN);
    lv_obj_set_scrollable(names, false);

    char disp[VCARD_NAME_MAX * 2];
    vcard_display_name(c, disp, sizeof disp);
    heading(names, disp);
    if (c->title[0]) {
        secondary_text(names, c->title);
    }
    if (c->org[0]) {
        secondary_text(names, c->org);
    }

    for (int i = 0; i < c->ntel; i++) {
        char lab[48];
        snprintf(lab, sizeof lab, "%s%s%s", T(K_PHONE), c->tel[i].label[0] ? "  ·  " : "",
            c->tel[i].label[0] ? type_name(c->tel[i].label) : "");
        detail_line(root, lab, c->tel[i].value);
    }
    for (int i = 0; i < c->nemail; i++) {
        char lab[48];
        snprintf(lab, sizeof lab, "%s%s%s", T(K_EMAIL), c->email[i].label[0] ? "  ·  " : "",
            c->email[i].label[0] ? type_name(c->email[i].label) : "");
        detail_line(root, lab, c->email[i].value);
    }
    {
        int y = 0;
        int m = 0;
        int d = 0;
        if (vcard_bday_get(c, &y, &m, &d)) {
            char when[24];
            /* No year is a real answer, not a missing one. */
            if (y) {
                snprintf(when, sizeof when, "%02d/%02d/%04d", d, m, y);
            } else {
                snprintf(when, sizeof when, "%02d/%02d", d, m);
            }
            detail_line(root, T(K_BDAY), when);
        }
    }
    detail_line(root, T(K_NOTE), c->note);

    /* Everything the format carried that this build does not model. Shown
     * read-only rather than hidden: a contact that silently holds fields you
     * cannot see is a contact you cannot trust to export. */
    for (size_t i = 0; i < c->extra_len;) {
        const char *line = c->extra + i;
        i += strlen(line) + 1;
        const char *colon = strchr(line, ':');
        if (!colon) {
            continue;
        }

        /* The property name without its parameters: ADR;TYPE=HOME reads as
         * ADR. The parameters are still stored and still exported -- this is
         * only what the screen says. */
        char key[40];
        size_t kn = 0;
        while (line + kn < colon && line[kn] != ';' && kn + 1 < sizeof key) {
            kn++;
        }
        memcpy(key, line, kn);
        key[kn] = '\0';

        /* And the value with its structural semicolons turned into commas,
         * because ";;Calle Mayor 3;Madrid;;28013;España" is an address nobody
         * can read. Empty components collapse rather than leaving gaps. */
        char val[256];
        size_t o = 0;
        bool gap = false;
        for (const char *r = colon + 1; *r && o + 3 < sizeof val; r++) {
            if (*r == '\\' && r[1]) {
                val[o++] = *++r;
                continue;
            }
            if (*r == ';') {
                gap = (o > 0);
                continue;
            }
            if (gap) {
                val[o++] = ',';
                val[o++] = ' ';
                gap = false;
            }
            val[o++] = *r;
        }
        val[o] = '\0';
        detail_line(root, key, val);
    }

    if (s_peek) {
        return;
    }

    lv_obj_t *row = flat_row(root);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_top(row, 10, LV_PART_MAIN);
    lv_obj_t *e = wide_btn(row, T(K_EDIT), OS_C_BLUE, edit_cb, NULL);
    lv_obj_set_flex_grow(e, 1);
    lv_obj_set_width(e, LV_SIZE_CONTENT);
    lv_obj_t *s = wide_btn(row, T(K_SHARE), OS_C_BTN, share_cb, NULL);
    lv_obj_set_flex_grow(s, 1);
    lv_obj_set_width(s, LV_SIZE_CONTENT);

    if (s_just_saved) {
        s_just_saved = false;
        lv_obj_t *box = notice(root, T(K_SAVED), OS_C_GOOD_DIM, 0x8ddb9c);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
}

static void push_detail(int index)
{
    push_detail_peek(index, false);
}

static void push_detail_peek(int index, bool peek)
{
    if (index < 0 || index >= s_count) {
        return;
    }
    s_open = index;
    s_peek = peek;
    static os_view_t v;
    static char title[VCARD_NAME_MAX * 2];
    vcard_display_name(&s_book[index], title, sizeof title);
    v.on_create = detail_create;
    v.on_destroy = NULL;
    os_view_push(&v);
}

/* --- import --------------------------------------------------------------- */

#define VCF_MAX 32
/* A directory entry can be 255 bytes. Sized to hold one whole rather than to
 * hold most: a name that had to be cut is a name that will not open. */
typedef struct {
    char name[256];
} vcf_t;
EXT_RAM_BSS_ATTR static vcf_t s_vcf[VCF_MAX];
static int s_nvcf;

static vcard_t *s_incoming;      /* parsed, not yet merged */
static int s_nincoming;
static int s_new, s_dup, s_photos, s_skipped;
static char s_picked[256];

static bool is_vcf(const char *n)
{
    size_t l = strlen(n);
    return l > 4 && (strcasecmp(n + l - 4, ".vcf") == 0);
}

static void scan_card(void)
{
    s_nvcf = 0;
    DIR *d = opendir("/sdcard");
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) && s_nvcf < VCF_MAX) {
        if (e->d_name[0] != '.' && is_vcf(e->d_name)) {
            snprintf(s_vcf[s_nvcf++].name, sizeof s_vcf[0].name, "%s", e->d_name);
        }
    }
    closedir(d);
}

static void import_commit_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    int added = 0;
    s_cap_hit = false;
    for (int i = 0; i < s_nincoming; i++) {
        bool dup = false;
        for (int k = 0; k < s_count && !dup; k++) {
            dup = vcard_same_person(&s_book[k], &s_incoming[i]);
        }
        if (dup) {
            continue;
        }
        /* The summary promised N new. If the cap stops us short of that, say
         * so -- importing fewer than the number just shown, silently, is the
         * kind of thing nobody notices until the contact is missing. */
        if (s_count >= MAX_CONTACTS) {
            s_cap_hit = true;
            break;
        }
        s_book[s_count++] = s_incoming[i];
        added++;
    }
    s_imported = added;
    sort_book();
    if (added) {
        s_dirty = true;
        s_list_stale = true;
        s_err = book_save();
    }

    free(s_incoming);
    s_incoming = NULL;
    s_nincoming = 0;
    os_view_pop();                 /* the summary */
    os_view_pop();                 /* the file list */
}

static void import_cancel_cb(lv_event_t *ev)
{
    (void)ev;
    free(s_incoming);
    s_incoming = NULL;
    s_nincoming = 0;
    os_view_pop();
}

static void summary_create(lv_obj_t *root)
{
    column_root(root);
    scrollable(root);

    heading(root, T(K_IMPORT_TITLE));
    body_text(root, s_picked, OS_C_TEXT);

    char line[96];
    snprintf(line, sizeof line, T(K_SUM_NEW), s_new);
    body_text(root, line, OS_C_GOOD);
    if (s_dup) {
        snprintf(line, sizeof line, T(K_SUM_DUP), s_dup);
        secondary_text(root, line);
    }
    if (s_skipped) {
        snprintf(line, sizeof line, T(K_SUM_SKIP), s_skipped);
        secondary_text(root, line);
    }
    if (s_photos) {
        snprintf(line, sizeof line, T(K_SUM_PHOTO), s_photos);
        body_text(root, line, 0xe8590c);
    }

    /* Said plainly, because this screen exists so the answer can still be no. */
    secondary_text(root, T(K_SUM_ASK));

    lv_obj_t *row = flat_row(root);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_top(row, 10, LV_PART_MAIN);
    lv_obj_t *c = wide_btn(row, T(K_CANCEL), OS_C_BTN, import_cancel_cb, NULL);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_width(c, LV_SIZE_CONTENT);
    if (s_new > 0) {
        lv_obj_t *g = wide_btn(row, T(K_IMPORT), OS_C_GOOD_FILL, import_commit_cb, NULL);
        lv_obj_set_flex_grow(g, 1);
        lv_obj_set_width(g, LV_SIZE_CONTENT);
    }
}

static void pick_cb(lv_event_t *ev)
{
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    if (i < 0 || i >= s_nvcf) {
        return;
    }
    os_haptic_click();

    char path[288];
    snprintf(path, sizeof path, "/sdcard/%s", s_vcf[i].name);
    snprintf(s_picked, sizeof s_picked, "%s", s_vcf[i].name);

    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return;
    }
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(buf, 1, FILE_MAX, f) : 0;
    if (f) {
        fclose(f);
    }

    free(s_incoming);
    s_incoming = big_alloc(sizeof(vcard_t) * MAX_CONTACTS);
    s_nincoming = 0;
    s_new = s_dup = s_photos = s_skipped = 0;
    if (s_incoming && n) {
        s_nincoming = vcard_parse(buf, n, s_incoming, MAX_CONTACTS, &s_photos);
    }

    /* What the file claimed to hold, against what came back. The difference is
     * cards with nothing to file them under, and saying so is the difference
     * between "23 of 25" and quietly importing 23. */
    int cards = 0;
    for (size_t k = 0; k + 11 <= n; k++) {
        if (strncasecmp(buf + k, "BEGIN:VCARD", 11) == 0) {
            cards++;
        }
    }
    if (cards > s_nincoming) {
        s_skipped = cards - s_nincoming;
    }
    free(buf);

    /* Counted against the book AND against each other, so a file listing the
     * same person twice does not report two new ones and then add one. */
    for (int k = 0; k < s_nincoming; k++) {
        bool dup = false;
        for (int j = 0; j < s_count && !dup; j++) {
            dup = vcard_same_person(&s_book[j], &s_incoming[k]);
        }
        for (int j = 0; j < k && !dup; j++) {
            dup = vcard_same_person(&s_incoming[j], &s_incoming[k]);
        }
        if (dup) {
            s_dup++;
        } else {
            s_new++;
        }
    }

    static os_view_t v;
    v.on_create = summary_create;
    v.on_destroy = NULL;
    os_view_push(&v);
}

/* --- the card: export above, import below --------------------------------- */

static lv_obj_t *s_card_root;
static char s_export_msg[160];   /* what the last export did, shown once */
static uint32_t s_export_colour;

static void card_create(lv_obj_t *root);

static void export_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    if (s_dirty) {
        s_err = book_save();
    }

    /* The book as vCard 3.0, which both iOS and Android read -- the same bytes
     * the store holds, emitted fresh rather than copied, so a book that could
     * not be read from the store is never exported as if it were whole. */
    char *buf = big_alloc(FILE_MAX);
    size_t n = buf ? vcard_emit_all(s_book, s_count, buf, FILE_MAX) : 0;
    char name[128];
    bool ok = n && os_storage_export_file("/sdcard", T(K_FILE_STEM), "vcf", buf, n, name, sizeof name);
    free(buf);
    if (ok) {
        snprintf(s_export_msg, sizeof s_export_msg, T(K_EXPORTED), name);
        s_export_colour = 0x8ddb9c;
    } else {
        snprintf(s_export_msg, sizeof s_export_msg, "%s", T(K_EXPORT_FAIL));
        s_export_colour = OS_C_BAD;
    }
    if (s_card_root) {
        lv_obj_clean(s_card_root);
        card_create(s_card_root);
    }
}

static void card_create(lv_obj_t *root)
{
    s_card_root = root;
    column_root(root);
    scrollable(root);
    heading(root, T(K_CARD_TITLE));

    if (!board_sd_mounted()) {
        body_text(root, T(K_NO_CARD), OS_C_DIM);
        return;
    }

    secondary_text(root, T(K_TO_CARD));
    char label[64];
    if (s_count == 1) {
        snprintf(label, sizeof label, "%s", T(K_EXPORT_1));
    } else {
        snprintf(label, sizeof label, T(K_EXPORT_N), s_count);
    }
    /* An empty book or one that could not be read has nothing honest to
     * export: the button stays, off, rather than writing an empty file. */
    lv_obj_t *e = wide_btn(root, label, OS_C_BLUE, export_cb, NULL);
    if (s_count == 0 || s_unreadable) {
        lv_obj_set_state(e, LV_STATE_DISABLED, true);
        lv_obj_set_style_bg_opa(e, LV_OPA_40, LV_PART_MAIN);
    }
    if (s_export_msg[0]) {
        lv_obj_t *box = notice(root, s_export_msg, OS_C_CARD, s_export_colour);
        (void)box;
        s_export_msg[0] = '\0';
    } else {
        secondary_text(root, T(K_EXPORT_NOTE));
    }

    lv_obj_t *from = secondary_text(root, T(K_FROM_CARD));
    lv_obj_set_style_pad_top(from, 16, LV_PART_MAIN);
    scan_card();
    if (s_nvcf == 0) {
        body_text(root, T(K_NO_VCF), OS_C_DIM);
        return;
    }
    for (int i = 0; i < s_nvcf; i++) {
        wide_btn(root, s_vcf[i].name, OS_C_CARD, pick_cb, (void *)(intptr_t)i);
    }
}

static void card_destroy(void)
{
    s_card_root = NULL;
}

static void import_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    os_input_hide();
    static os_view_t v;
    v.on_create = card_create;
    v.on_destroy = card_destroy;
    os_view_push(&v);
}

/* --- when something could not be saved ------------------------------------ */

static void freeup_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    /* Settings owns the internal-storage readout and the prune, so this hands
     * over rather than growing a second place to do the same thing. */
    os_app_open("settings");
}

static void banner(lv_obj_t *root)
{
    if (s_unreadable) {
        body_text(root, T(K_UNREADABLE), OS_C_BAD);
        return;                      /* nothing else matters while this is true */
    }
    if (s_cap_hit) {
        char msg[96];
        /* After an import the useful number is how many actually arrived, not
         * how many the book holds -- the summary a moment ago promised more. */
        if (s_imported >= 0) {
            snprintf(msg, sizeof msg, T(K_SUM_CAP), s_imported);
        } else {
            snprintf(msg, sizeof msg, T(K_CAP), MAX_CONTACTS);
        }
        body_text(root, msg, 0xe8590c);
    }
    switch (s_err) {
    case BOOK_NO_SPACE: {
        body_text(root, T(K_NOSPACE), OS_C_BAD);
        lv_obj_t *b = wide_btn(root, T(K_FREEUP), OS_C_BTN, freeup_cb, NULL);
        lv_obj_set_height(b, 38);
        break;
    }
    case BOOK_FAILED:
        body_text(root, T(K_SAVEFAIL), OS_C_BAD);
        break;
    case BOOK_UNREADABLE:
        body_text(root, T(K_UNREADABLE), OS_C_BAD);
        break;
    default:
        break;
    }
}

/* --- the list ------------------------------------------------------------- */

static void row_open_cb(lv_event_t *ev)
{
    if (os_list_click_blocked(s_list, ev)) {
        return;
    }
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    os_haptic_click();
    os_input_hide();
    push_detail(i);
}

static void row_delete_cb(lv_event_t *ev)
{
    if (os_list_click_blocked(s_list, ev)) {
        return;
    }
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    if (i < 0 || i >= s_count) {
        return;
    }
    os_haptic_click();
    os_swipe_close_open();
    memmove(&s_book[i], &s_book[i + 1], sizeof(vcard_t) * (size_t)(s_count - i - 1));
    s_count--;
    s_dirty = true;
    s_list_stale = true;
    s_err = book_save();
    /* A delete that could not be written is a delete that did not happen, so
     * put the row back rather than leave the screen claiming otherwise.
     *
     * The editor deliberately does NOT do this: reloading there would throw
     * away what was just typed, and losing an edit to be truthful about it is
     * a worse trade than showing an unsaved one with the reason underneath.
     * Here it costs nothing. */
    if (s_err != BOOK_OK) {
        book_load();
    }
    show_list();
}

static void build_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= s_nshown) {
        return;
    }
    index = s_shown[index];
    const vcard_t *c = &s_book[index];

    lv_obj_t *row = os_swipe_row_create(parent, row_delete_cb, row_open_cb, (void *)(intptr_t)index);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);   /* §6 */
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    /* §7's `body` on the row: the name inherits it, the organisation under it
     * steps down to `caption`. A 96 px row with 16 px text in it was the
     * defect this pass is about. */
    lv_obj_set_style_text_font(row, &aether_font_26, LV_PART_MAIN);

    avatar(row, c, 56);   /* in proportion to a 96 px row */

    lv_obj_t *text = lv_obj_create(row);
    lv_obj_set_height(text, LV_SIZE_CONTENT);
    /* Width comes from flex_grow. Setting LV_SIZE_CONTENT as well makes the
     * labels' LV_PCT(100) resolve against a parent whose width depends on
     * them -- circular, and the long name clips instead of eliding. */
    lv_obj_set_width(text, 0);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_style_bg_opa(text, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(text, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(text, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(text, false);
    /* The row itself is what LVGL must hit-test, not the labels inside it. */
    lv_obj_set_clickable(text, false);

    char disp[VCARD_NAME_MAX * 2];
    vcard_display_name(c, disp, sizeof disp);
    lv_obj_t *n = lv_label_create(text);
    lv_label_set_text(n, disp[0] ? disp : T(K_UNNAMED));
    os_label_scroll(n);
    lv_obj_set_height(n, 32);
    lv_obj_set_width(n, LV_PCT(100));
    lv_obj_set_style_text_color(n, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

    const char *sub;
    if (c->org[0]) {
        sub = c->org;
    } else if (c->ntel) {
        sub = c->tel[0].value;
    } else if (c->nemail) {
        sub = c->email[0].value;
    } else {
        sub = NULL;
    }
    if (sub && strcmp(sub, disp) == 0) {
        sub = NULL;   /* not the name twice */
    }
    if (sub) {
        lv_obj_t *s = lv_label_create(text);
        lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
        lv_label_set_text(s, sub);
        os_label_cut(s);
        lv_obj_set_height(s, 26);
        lv_obj_set_width(s, LV_PCT(100));
        lv_obj_set_style_text_color(s, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    }
}

static void new_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    os_input_hide();
    memset(&s_edit, 0, sizeof s_edit);
    s_edit_is_new = true;
    s_open = -1;
    push_editor();
}

static void filter_list(void)
{
    os_swipe_close_open();
    s_nshown = 0;
    for (int i = 0; i < s_count; i++) {
        if (vcard_matches(&s_book[i], s_query)) {
            s_shown[s_nshown++] = i;
        }
    }
    if (s_clear) {
        if (s_query[0]) {
            lv_obj_set_hidden(s_clear, false);
        } else {
            lv_obj_set_hidden(s_clear, true);
        }
    }
    if (s_list) {
        os_list_set(s_list, s_nshown, build_row, NULL);
        if (s_nshown == 0) {
            /* ui-ok(empty): the add button and the search box are on the same screen */
            os_empty(s_list, T(s_count == 0 ? K_EMPTY : K_NO_RESULTS), NULL);
        }
    }
    if (s_results) {
        char text[96];
        if (s_count == 0) {
            snprintf(text, sizeof text, "%s", T(K_EMPTY));
        } else if (s_nshown == 0) {
            snprintf(text, sizeof text, "%s", T(K_NO_RESULTS));
        } else {
            snprintf(text, sizeof text, T(K_RESULTS), s_nshown, s_count);
        }
        lv_label_set_text(s_results, text);
        lv_obj_t *status = lv_obj_get_parent(s_results);
        if (s_nshown == 0) {
            lv_obj_set_hidden(status, true);
        } else {
            lv_obj_set_hidden(status, false);
        }
    }
}

static void search_cb(lv_event_t *ev)
{
    snprintf(s_query, sizeof s_query, "%s", lv_textarea_get_text(lv_event_get_target(ev)));
    filter_list();
}

static void clear_search_cb(lv_event_t *ev)
{
    (void)ev;
    if (s_search) {
        lv_textarea_set_text(s_search, "");
    }
}

static void list_layout(lv_event_t *ev)
{
    (void)ev;
    if (!s_header || !s_toolbar || !s_search) {
        return;
    }
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(s_header, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(s_toolbar, wide ? LV_SIZE_CONTENT : LV_PCT(100));
    lv_obj_set_width(s_search_wrap, wide ? 0 : LV_PCT(100));
    lv_obj_set_flex_grow(s_search_wrap, wide ? 1 : 0);
}

static void show_list(void)
{
    os_input_hide();
    os_swipe_close_open();
    s_list = s_search = s_header = s_toolbar = s_results = s_search_wrap = s_clear = NULL;
    lv_obj_clean(s_root);
    s_list_stale = false;

    s_header = flat_row(s_root);
    lv_obj_set_style_pad_column(s_header, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_header, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_flex_align(s_header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_toolbar = flat_row(s_header);
    lv_obj_set_style_pad_column(s_toolbar, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_flex_align(s_toolbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *title = heading(s_toolbar, T(K_NAME));
    lv_obj_set_flex_grow(title, 1);
    lv_obj_set_width(title, 0);
    lv_obj_set_style_min_width(title, 170, LV_PART_MAIN);
    lv_obj_t *import = wide_btn(s_toolbar, T(K_CARD), OS_C_BTN, import_cb, NULL);
    lv_obj_set_size(import, 160, 96);
    lv_obj_set_style_pad_all(import, 12, LV_PART_MAIN);
    icon_btn(s_toolbar, LV_SYMBOL_PLUS, OS_C_BLUE, new_cb, false);

    if (!os_store_ready()) {
        body_text(s_root, T(K_NOSTORE), OS_C_BAD);
        return;
    }
    s_search_wrap = flat_row(s_header);
    lv_obj_set_style_pad_column(s_search_wrap, OS_TOUCH_GAP, LV_PART_MAIN);
    s_search = lv_textarea_create(s_search_wrap);
    lv_obj_set_width(s_search, 0);
    lv_obj_set_flex_grow(s_search, 1);
    lv_textarea_set_one_line(s_search, true);
    lv_textarea_set_max_length(s_search, sizeof s_query - 1);
    lv_textarea_set_placeholder_text(s_search, T(K_SEARCH));
    lv_textarea_set_text(s_search, s_query);
    lv_obj_set_height(s_search, 96);
    lv_obj_set_style_pad_ver(s_search, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_search, 20, LV_PART_MAIN);
    lv_obj_set_style_radius(s_search, 14, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_search, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_search, &aether_font_26, LV_PART_MAIN);
    lv_obj_add_event_cb(s_search, search_cb, LV_EVENT_VALUE_CHANGED, NULL);
    os_input_bind(s_search);
    s_clear = wide_btn(s_search_wrap, T(K_CLEAR_SEARCH), OS_C_BTN, clear_search_cb, NULL);
    lv_obj_set_size(s_clear, 144, 96);
    lv_obj_set_style_pad_all(s_clear, 12, LV_PART_MAIN);
    list_layout(NULL);
    banner(s_root);
    lv_obj_t *status = flat_row(s_root);
    lv_obj_set_flex_align(status, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_results = secondary_text(status, "");
    lv_obj_set_width(s_results, 0);
    lv_obj_set_flex_grow(s_results, 1);
    s_list = os_list_create(s_root);
    os_list_set_virtual(s_list, OS_ROW_MIN);
    filter_list();
}

/* --- a contact from a code ----------------------------------------------- */

/* After on_create, not inside it: the editor is a pushed view, and pushing one
 * while the shell is still building the app's root would stack it on a view
 * that does not exist yet. */
static void open_pending(void *unused)
{
    (void)unused;
    if (!s_pending_set || !s_root) {
        return;
    }
    s_pending_set = false;
    s_edit = s_pending;
    s_edit_is_new = true;
    s_from_code = true;
    s_open = -1;
    s_dup = -1;
    for (int i = 0; i < s_count && s_dup < 0; i++) {
        if (vcard_same_person(&s_book[i], &s_edit)) {
            s_dup = i;
        }
    }
    push_editor();
}

bool app_contacts_create_from(const char *payload)
{
    if (!payload) {
        return false;
    }
    vcard_t c;
    bool ok;
    if (strncasecmp(payload, "MECARD:", 7) == 0) {
        ok = vcard_parse_mecard(payload, &c);
    } else {
        ok = vcard_parse(payload, strlen(payload), &c, 1, NULL) == 1;
        if (ok) {
            char disp[VCARD_NAME_MAX * 2];
            vcard_display_name(&c, disp, sizeof disp);
            ok = disp[0] != '\0';
        }
    }
    if (!ok) {
        return false;
    }
    s_pending = c;
    s_pending_set = true;
    os_app_open("contacts");
    return true;
}

/* --- app ------------------------------------------------------------------ */

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_open = -1;
    s_query[0] = '\0';
    column_root(root);
    lv_obj_set_scrollable(root, false);

    /* THE BOOK OUTLIVES THE SCREEN, which on_destroy() already says: "re-reading
     * a 300 KB file on every open to rebuild what we already have is work for
     * nothing". It was doing exactly that -- the allocation survived and the
     * contents were read again anyway. */
    if (!s_book) {
        s_book = big_alloc(sizeof(vcard_t) * MAX_CONTACTS);
    }
    if (!s_loaded) {
        book_load();
    }
    lv_obj_add_event_cb(root, list_layout, LV_EVENT_SIZE_CHANGED, NULL);
    show_list();
    if (s_pending_set) {
        lv_async_call(open_pending, NULL);
    }
}

/* The detail view can edit or the editor can add, and both change the order --
 * but most of the time neither did anything, and rebuilding the list to find
 * that out is the most expensive thing this app does. See s_list_stale. */
static void on_resume(void)
{
    if (s_root && s_list_stale) {
        show_list();
    }
}

static void on_destroy(void)
{
    os_swipe_close_open();
    os_input_hide();
    if (s_dirty) {
        s_err = book_save();
    }
    free(s_incoming);
    s_incoming = NULL;
    s_nincoming = 0;
    /* The book itself is kept: it is the app's data, not the screen's, and
     * re-reading a 300 KB file on every open to rebuild what we already have
     * is work for nothing. */
    s_root = s_list = s_search = s_header = s_toolbar = s_results = s_search_wrap = s_clear = NULL;
    s_open = -1;
}

static const char *name(void)
{
    return T(K_NAME);
}

static const os_app_t APP = {
    .id = "contacts",
    .name = name,
    .icon = AETHER_SYM_CONTACTS,
    .color = 0x0c8599,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};

int app_contacts_count(void)
{
    /* Off the file, not off s_book: Settings asks this without ever having
     * opened the app, and an in-memory count would read zero. Counting
     * BEGIN:VCARD rather than parsing is a hundredth of the work and gives the
     * same number. */
    if (!os_store_ready()) {
        return 0;
    }
    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return 0;
    }
    int n = os_store_read(BOOK_PATH, buf, FILE_MAX);
    int cards = 0;
    for (int k = 0; n > 0 && k + 11 <= n; k++) {
        if (strncasecmp(buf + k, "BEGIN:VCARD", 11) == 0) {
            cards++;
        }
    }
    free(buf);
    return cards;
}

void app_contacts_register(void)
{
    os_app_register(&APP);
}
