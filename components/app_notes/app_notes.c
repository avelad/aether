/*
 * Notes — plain-text notes on the microSD, with a real editor.
 *
 * One file per note, /sdcard/notes/<epoch>.txt. A single index file would be
 * rewritten on every save, which is exactly what a mid-write power cut destroys
 * on a battery device with no graceful shutdown; per-file, a torn write costs
 * one note. Being plain .txt is also what makes them readable on a computer,
 * which is the point of putting them on the card.
 *
 * Selection is a mode, entered by long press. LVGL selects text by dragging,
 * and dragging is also how a long note is scrolled — they cannot both be the
 * default, so the mode makes which one is active visible.
 *
 * THE LAYOUT FOLLOWS UI-DESIGN AND IS VALIDATED IN THE SIMULATOR:
 *
 *   - the editor draws prose in §7's `body`-26, like its own list.
 *   - content is CONTENT_PCT of the root in both orientations, so a sideways
 *     line does not run to ~135 characters.
 *   - delete confirms through os_modal: a scrim, so the editor behind it is
 *     not live, and on lv_layer_top() where §15's grep gate can see it.
 *   - the editor is a pushed view, so back and the edge swipe are the
 *     shell's; the app draws no back button of its own.
 *   - a row shows the first line of the body and a relative time.
 *   - a search field finds a note.
 */
#include "os_storage.h"
#include "app_notes.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "os_clipboard.h"
#include "os_core.h"
#include "os_metrics.h"
#include "os_haptic.h"
#include "os_codeview.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_empty.h"
#include "os_list.h"
#include "os_modal.h"
#include "os_swipe.h"
#include "os_text.h"
#include "os_time.h"
#include "esp_attr.h"

#define NOTES_DIR "/sdcard/notes"
#define PATHBUF   320
#define TITLE_MAX 96
#define SNIP_MAX  128
#define NOTE_MAX  8192          /* a note is typed on a touch keyboard */
#define QUERY_MAX 48

/* CONTENT IS 90 % OF THE AVAILABLE WIDTH, and the margin is the other 10 %
 * split in two. One rule for both orientations and both panels, so nothing here
 * is a pixel count read off one screenshot: 568 px of root gives 511 of content
 * and a 28 px margin, which is §6's 32 within rounding; 1125 px sideways gives
 * 1012.
 *
 * What it costs, said rather than left to be found: sideways that is a ~130
 * character line, where §16 put the readable ceiling at 640 px (~70) when it
 * sized os_modal. Filling the glass is the choice that was taken here. */
#define CONTENT_PCT 90
#define EDGE_PCT    ((100 - CONTENT_PCT) / 2)

/* One line of `body` and one of `caption`, measured rather than derived from
 * the em: --audit-touch reports what the line box actually is. */
#define LINE_BODY    34
#define LINE_CAPTION 26
#define ROW_H        112

/* --- i18n ------------------------------------------------------------- */

#include "app_notes_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

/* --- state ------------------------------------------------------------ */

typedef struct {
    char name[64];       /* file name, e.g. "1784620346.txt" */
    char title[TITLE_MAX];
    char snip[SNIP_MAX];
    long long mtime;
} entry_t;

static entry_t *s_all;
static int s_acount;
static int *s_shown;
static int s_scount;   /* indices into s_all */

static lv_obj_t *s_root;
static lv_obj_t *s_list;
static lv_obj_t *s_editor;      /* the textarea, when a note is open */
static lv_obj_t *s_toolbar;
static lv_obj_t *s_paste_btn;
static lv_obj_t *s_undo_btn;
static lv_obj_t *s_search;
static lv_obj_t *s_view_root;   /* the pushed editor's root, while it is up */

static char s_query[QUERY_MAX];
static char s_open[64];        /* file name of the open note, "" for none */
static char *s_undo;            /* snapshot before the last destructive edit */
static bool s_selecting;
static bool s_was_wide;
static int32_t s_edge = 28;

static void show_list(void);
static void size_cb(lv_event_t *ev);

/* --- disk ------------------------------------------------------------- */

static void ensure_dir(void)
{
    os_storage_ensure(NOTES_DIR);
}

static void note_path(const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", NOTES_DIR, name);
}

/* The first line for the title and the rest, flattened, for the row beneath it.
 * Reads only the head of the file: a list of forty notes must not read forty
 * whole notes off a card. */
static void read_head(const char *name, entry_t *e)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    e->title[0] = e->snip[0] = '\0';

    FILE *f = fopen(path, "r");
    if (!f) {
        return;
    }
    char buf[512];
    size_t got = fread(buf, 1, sizeof buf - 1, f);
    buf[got] = '\0';
    fclose(f);

    const char *nl = strchr(buf, '\n');
    size_t tl = nl ? (size_t)(nl - buf) : strlen(buf);
    while (tl > 0 && buf[tl - 1] == '\r') {
        tl--;
    }
    if (tl >= TITLE_MAX) {
        tl = TITLE_MAX - 1;
    }
    memcpy(e->title, buf, tl);
    e->title[tl] = '\0';

    /* Runs of whitespace collapse to one space: a list shows a single line, and
     * a note whose second line is blank must not show a blank row. */
    size_t o = 0;
    for (const char *p = nl ? nl + 1 : buf + tl; *p && o < SNIP_MAX - 1; p++) {
        char c = (*p == '\n' || *p == '\r' || *p == '\t') ? ' ' : *p;
        if (c == ' ' && (o == 0 || e->snip[o - 1] == ' ')) {
            continue;
        }
        e->snip[o++] = c;
    }
    while (o > 0 && e->snip[o - 1] == ' ') {
        o--;
    }
    e->snip[o] = '\0';
}

static int by_mtime_desc(const void *a, const void *b)
{
    long long d = ((const entry_t *)b)->mtime - ((const entry_t *)a)->mtime;
    if (d > 0) {
        return 1;
    }
    if (d < 0) {
        return -1;
    }
    return 0;
}

/* Case-insensitive over ASCII only, and deliberately so: matching *á* against
 * *a* needs a fold table this app has no reason to carry, and a search that
 * quietly ignores the accent someone typed is worse than one that does not. */
static bool ci_contains(const char *hay, const char *needle)
{
    if (!needle[0]) {
        return true;
    }
    for (const char *h = hay; *h; h++) {
        const char *a = h;
        const char *b = needle;
        while (*a && *b && (*a | 32) == (*b | 32)) {
            a++;
            b++;
        }
        if (!*b) {
            return true;
        }
    }
    return false;
}

static void filter(void)
{
    free(s_shown);
    s_shown = calloc((size_t)(s_acount > 0 ? s_acount : 1), sizeof(int));
    s_scount = 0;
    if (!s_shown) {
        return;
    }
    for (int i = 0; i < s_acount; i++) {
        if (ci_contains(s_all[i].title, s_query) || ci_contains(s_all[i].snip, s_query)) {
            s_shown[s_scount++] = i;
        }
    }
}

static void scan(void)
{
    free(s_all);
    s_all = NULL;
    s_acount = 0;

    ensure_dir();
    DIR *d = opendir(NOTES_DIR);
    if (!d) {
        filter();
        return;
    }

    int cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".txt") != 0) {
            continue;
        }

        if (s_acount == cap) {
            int nc = cap ? cap * 2 : 32;
            entry_t *p = realloc(s_all, (size_t)nc * sizeof(entry_t));
            if (!p) {
                break;
            }
            s_all = p;
            cap = nc;
        }
        entry_t *n = &s_all[s_acount];
        strlcpy(n->name, e->d_name, sizeof n->name);
        read_head(e->d_name, n);

        char path[PATHBUF];
        note_path(e->d_name, path, sizeof path);
        struct stat st;
        n->mtime = (stat(path, &st) == 0) ? (long long)st.st_mtime : 0;
        s_acount++;
    }
    closedir(d);
    if (s_acount > 1) {
        qsort(s_all, (size_t)s_acount, sizeof(entry_t), by_mtime_desc);
    }
    filter();
}

static bool load_note(const char *name, char *out, size_t n)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    out[0] = '\0';

    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    size_t got = fread(out, 1, n - 1, f);
    out[got] = '\0';
    fclose(f);
    return true;
}

static void save_note(const char *name, const char *text)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) {
        return;
    }
    fwrite(text, 1, strlen(text), f);
    fclose(f);
}

static void delete_note(const char *name)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    remove(path);
}

/* --- "when", the way a person says it ---------------------------------- */

/* An absolute stamp on every row is the same eleven characters five times over,
 * and answers a question nobody asked about a note written two hours ago. Only
 * a note old enough for the date to matter gets one — and that one goes through
 * os_time_stamp, so it follows the date format in Settings. */
static void when_label(long long mtime, char *out, size_t n)
{
    time_t now = time(NULL);
    time_t m = (time_t)mtime;
    struct tm a;
    struct tm b;
    localtime_r(&m, &a);
    localtime_r(&now, &b);

    long diff = (long)(now - m);
    if (diff >= 0 && diff < 60) {
        snprintf(out, n, "%s", T(T_NOW));
        return;
    }
    if (diff >= 0 && diff < 3600) {
        snprintf(out, n, T(T_MIN_FMT), (int)(diff / 60));
        return;
    }

    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) {
        char clk[24];
        os_time_stamp(mtime, clk, sizeof clk);
        const char *sp = strchr(clk, ' ');          /* the time half of it */
        snprintf(out, n, "%s", sp ? sp + 1 : clk);
        return;
    }
    if (a.tm_year == b.tm_year && b.tm_yday - a.tm_yday == 1) {
        snprintf(out, n, "%s", T(T_YESTERDAY));
        return;
    }
    if (a.tm_year == b.tm_year) {
        snprintf(out, n, "%d %s", a.tm_mday, os_time_month_abbr(a.tm_mon + 1));
        return;
    }
    {
        char st[40];
        os_time_stamp(mtime, st, sizeof st);
        char *sp = strchr(st, ' ');                 /* the date half of it */
        if (sp) {
            *sp = '\0';
        }
        snprintf(out, n, "%s", st);
    }
}

static int word_count(const char *s)
{
    int n = 0;
    bool in = false;
    for (; *s; s++) {
        bool sp = (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t');
        if (!sp && !in) {
            n++;
            in = true;
        } else if (sp) {
            in = false;
        }
    }
    return n;
}

/* --- selection helpers ------------------------------------------------ */

/* LVGL reports the selection in character indices; every byte operation below
 * goes through os_text so an accented character is never cut in half. */
static bool selection_range(uint32_t *from, uint32_t *to)
{
    if (!s_editor) {
        return false;
    }
    lv_obj_t *lbl = lv_textarea_get_label(s_editor);
    if (!lbl) {
        return false;
    }
    uint32_t a = lv_label_get_text_selection_start(lbl);
    uint32_t b = lv_label_get_text_selection_end(lbl);
    if (a == LV_DRAW_LABEL_NO_TXT_SEL || b == LV_DRAW_LABEL_NO_TXT_SEL) {
        return false;
    }
    if (a == b) {
        return false;
    }
    if (a > b) {
        uint32_t t = a;
        a = b;
        b = t;
    }
    *from = a;
    *to = b;
    return true;
}

static void snapshot(void)
{
    if (!s_editor) {
        return;
    }
    const char *cur = lv_textarea_get_text(s_editor);
    if (!cur) {
        return;
    }
    free(s_undo);
    s_undo = strdup(cur);
}

static void refresh_tools(void)
{
    if (s_paste_btn) {
        lv_obj_set_style_opa(s_paste_btn, os_clipboard_has() ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
    }
    /* Undo says whether it would do anything, the way paste does. */
    if (s_undo_btn) {
        lv_obj_set_style_opa(s_undo_btn, s_undo ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
    }
}

static void remove_selection(void)
{
    uint32_t from;
    uint32_t to;
    if (!selection_range(&from, &to)) {
        return;
    }
    char *buf = strdup(lv_textarea_get_text(s_editor));
    if (!buf) {
        return;
    }
    os_text_remove(buf, from, to);
    lv_textarea_set_text(s_editor, buf);
    lv_textarea_set_cursor_pos(s_editor, (int32_t)from);
    free(buf);
    lv_textarea_clear_selection(s_editor);
}

/* --- toolbar actions -------------------------------------------------- */

static void sel_all_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_tick();
    lv_obj_t *lbl = lv_textarea_get_label(s_editor);
    if (!lbl) {
        return;
    }
    uint32_t n = os_text_char_count(lv_textarea_get_text(s_editor));
    lv_label_set_text_selection_start(lbl, 0);
    lv_label_set_text_selection_end(lbl, n);
}

static void copy_cb(lv_event_t *ev)
{
    (void)ev;
    uint32_t from;
    uint32_t to;
    if (!selection_range(&from, &to)) {
        return;
    }
    char buf[OS_CLIPBOARD_MAX];
    os_text_slice(lv_textarea_get_text(s_editor), from, to, buf, sizeof buf);
    os_clipboard_set(buf);
    os_haptic_click();
    refresh_tools();
}

static void cut_cb(lv_event_t *ev)
{
    uint32_t from;
    uint32_t to;
    if (!selection_range(&from, &to)) {
        return;
    }
    snapshot();                       /* the whole reason Undo exists */
    copy_cb(ev);
    remove_selection();
    refresh_tools();
}

static void paste_cb(lv_event_t *ev)
{
    (void)ev;
    if (!os_clipboard_has() || !s_editor) {
        return;
    }
    snapshot();
    uint32_t from;
    uint32_t to;
    if (selection_range(&from, &to)) {
        remove_selection();
    }
    lv_textarea_add_text(s_editor, os_clipboard_get());
    os_haptic_click();
    refresh_tools();
}

static void undo_cb(lv_event_t *ev)
{
    (void)ev;
    if (!s_undo || !s_editor) {
        return;
    }
    char *prev = s_undo;
    s_undo = strdup(lv_textarea_get_text(s_editor));   /* undo is its own redo */
    lv_textarea_set_text(s_editor, prev);
    free(prev);
    os_haptic_click();
    refresh_tools();
}

static void end_selection(lv_event_t *ev)
{
    (void)ev;
    s_selecting = false;
    if (s_editor) {
        lv_textarea_clear_selection(s_editor);
        lv_textarea_set_text_selection(s_editor, false);
        lv_obj_set_scroll_dir(s_editor, LV_DIR_VER);
    }
    if (s_toolbar) {
        lv_obj_set_hidden(s_toolbar, true);
    }
}

/* Long press on the body turns dragging from "scroll" into "select". */
static void editor_long_cb(lv_event_t *ev)
{
    (void)ev;
    if (s_selecting || !s_editor) {
        return;
    }
    s_selecting = true;
    os_haptic_click();
    lv_textarea_set_text_selection(s_editor, true);
    lv_obj_set_scroll_dir(s_editor, LV_DIR_NONE);   /* drag now selects */
    if (s_toolbar) {
        lv_obj_set_hidden(s_toolbar, false);
    }
    refresh_tools();
}

/* --- small builders --------------------------------------------------- */

static lv_obj_t *bare(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    return o;
}

/* §2 and §17: a chip is DRAWN at OS_CHIP_H and reaches the floor with an
 * invisible margin. Taking the drawing itself to 96 px is what came back as
 * "horrible y enormes" the first time it was tried across the OS. */
static lv_obj_t *chip(lv_obj_t *bar, const char *sym, uint32_t colour, lv_event_cb_t cb, bool material)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_size(b, OS_CHIP_H, OS_CHIP_H);
    os_touch_reach(b, OS_CHIP_H, OS_CHIP_H);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    }
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    /* The row mixes FontAwesome, which the text face carries, with Material
     * Symbols, which only the icon face has. A Material glyph that does not
     * name its own face draws as an empty box — APP-PATTERN §3. */
    lv_obj_set_style_text_font(l, material ? &aether_icons_20 : &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

/* MEASURED OFF THE ROOT, not off the panel: sideways the shell keeps a 96 px
 * rail, so the available width is 1125 and not 1232. The fallback is for the
 * first build, before the root has been laid out. */
static void set_edge(lv_obj_t *root)
{
    int32_t w = root ? lv_obj_get_width(root) : 0;
    if (w <= 0) {
        w = lv_display_get_horizontal_resolution(NULL);
    }
    s_edge = w * EDGE_PCT / 100;
}

static bool landscape(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

/* --- editor ----------------------------------------------------------- */

static void autosave(void)
{
    if (!s_open[0] || !s_editor) {
        return;
    }
    const char *txt = lv_textarea_get_text(s_editor);
    if (!txt) {
        return;
    }

    /* Decided: a note emptied of all text is removed rather than left as a
     * blank entry cluttering the list. */
    bool blank = true;
    for (const char *p = txt; *p; p++) {
        if (*p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') {
            blank = false;
            break;
        }
    }
    if (blank) {
        delete_note(s_open);
    } else {
        save_note(s_open, txt);
    }
}

static void hide_kb_cb(lv_event_t *ev)
{
    (void)ev;
    os_input_hide();
}

/* Hand the note to a phone.
 *
 * This device has no network, so a note written here is stuck here. A code is
 * the shortest way out that needs nothing on either side -- and the reason the
 * codeview says so rather than failing when the note is too long: a QR has a
 * ceiling and a note does not. */
static void share_cb(lv_event_t *ev)
{
    (void)ev;
    if (!s_editor) {
        return;
    }
    const char *txt = lv_textarea_get_text(s_editor);
    if (!txt || !txt[0]) {
        return;
    }

    /* The caption is the first line, which is what the list shows too, so what
     * is on screen can be recognised without scanning it. */
    char cap[48];
    size_t i = 0;
    while (txt[i] && txt[i] != '\n' && i < sizeof cap - 1) {
        cap[i] = txt[i];
        i++;
    }
    cap[i] = '\0';

    os_codeview_show(txt, T(T_SHARE), cap);
}

static void cancel_delete_cb(lv_event_t *ev)
{
    (void)ev;
    os_modal_close();
}

static void confirm_delete(lv_event_t *ev)
{
    (void)ev;
    delete_note(s_open);
    s_open[0] = '\0';
    free(s_undo);
    s_undo = NULL;
    os_modal_close();
    /* The editor is a pushed view when it is up; popping it is what gets back
     * to the list, and the list is rebuilt by on_resume. */
    if (os_view_depth() > 1) {
        os_view_pop();
    } else {
        show_list();
    }
}

/* Deleting what you are looking at is one tap from deleting what you meant to
 * keep, so it asks — through os_modal, which owns the scrim, the font and the
 * tap-outside. The box this replaces had none of the three. */
static void delete_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);

    lv_obj_t *q = lv_label_create(card);
    lv_label_set_text(q, T(T_DELETE));
    lv_obj_set_style_text_font(q, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(q, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *sub = lv_label_create(card);
    lv_label_set_text(sub, T(T_DELETE_SUB));
    lv_obj_set_style_text_font(sub, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x8a949e), LV_PART_MAIN);

    lv_obj_t *row = bare(card);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(row, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);

    const struct {
        int id;
        uint32_t bg, fg;
        lv_event_cb_t cb;
    } bs[] = {
        {T_CANCEL, 0x21262d, 0xe6edf3, cancel_delete_cb},
        {T_CONFIRM, 0x3d1518, 0xf85149, confirm_delete},
    };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = lv_button_create(row);
        lv_obj_set_height(b, OS_TOUCH_COMFY);   /* §2 comfortable, both of them */
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, 12, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(bs[i].bg), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, bs[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, T(bs[i].id));
        lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(l, lv_color_hex(bs[i].fg), LV_PART_MAIN);
        lv_obj_center(l);
    }
}

static void editor_changed_cb(lv_event_t *ev)
{
    (void)ev;
    /* The first edit is what there is to go back to. Typing itself does not
     * snapshot again — undo is one step, and the step people want is "before I
     * started", not "before the last letter". */
    if (!s_undo && s_editor) {
        s_undo = strdup(lv_textarea_get_text(s_editor));
        refresh_tools();
    }
}

/* Builds the editor INTO a parent, so the pushed view and any future pane are
 * the same code. */
static void build_editor(lv_obj_t *parent, const char *name)
{
    /* rebuild_editor_async() passes s_open straight back in, and a strlcpy of a
     * buffer onto itself is undefined — _FORTIFY_SOURCE aborts on it. */
    if (name != s_open) {
        strlcpy(s_open, name, sizeof s_open);
    }
    s_selecting = false;

    lv_obj_t *col = bare(parent);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);

    EXT_RAM_BSS_ATTR static char body[NOTE_MAX];
    load_note(name, body, sizeof body);

    /* --- what you can do with it ------------------------------------- */
    lv_obj_t *bar = bare(col);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(bar, s_edge, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, OS_CHIP_GAP, LV_PART_MAIN);

    /* NO BACK BUTTON. The shell has one, 96 px, and a left-edge swipe does the
     * same thing; this screen is a pushed view so both of them land on the
     * list. */
    lv_obj_t *lead = bare(bar);
    lv_obj_set_size(lead, 1, 1);
    lv_obj_set_flex_grow(lead, 1);

    s_undo_btn = chip(bar, LV_SYMBOL_REFRESH, 0xc9d1d9, undo_cb, false);
    chip(bar, AETHER_SYM_QR, 0xc9d1d9, share_cb, true);
    chip(bar, AETHER_SYM_KEYBOARD, 0xc9d1d9, hide_kb_cb, true);

    /* The trash sat 6 px from undo in a row of four identical icons. §2 puts
     * the point at which two targets stop merging under a thumb at 16 px, and
     * this pair is "put it back" next to "it is gone". */
    lv_obj_t *sp = bare(bar);
    lv_obj_set_size(sp, 40, 1);
    chip(bar, LV_SYMBOL_TRASH, 0xf85149, delete_cb, false);

    /* --- the note ---------------------------------------------------- */
    lv_obj_t *wrap = bare(col);
    lv_obj_set_width(wrap, LV_PCT(100));
    lv_obj_set_flex_grow(wrap, 1);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* Metadata this note has always had and the editor never showed. */
    lv_obj_t *meta = lv_label_create(wrap);
    char when[40];
    char m[96];
    long long mt = 0;
    for (int i = 0; i < s_acount; i++) {
        if (strcmp(s_all[i].name, name) == 0) {
            mt = s_all[i].mtime;
        }
    }
    when_label(mt, when, sizeof when);
    int words = word_count(body);
    char wbuf[32];
    if (words == 1) {
        snprintf(wbuf, sizeof wbuf, "%s", T(T_WORDS_ONE));
    } else {
        snprintf(wbuf, sizeof wbuf, T(T_WORDS_FMT), words);
    }
    snprintf(m, sizeof m, "%s · %s", when, wbuf);
    lv_label_set_text(meta, m);
    lv_obj_set_width(meta, LV_PCT(CONTENT_PCT));
    lv_obj_set_style_pad_bottom(meta, 12, LV_PART_MAIN);
    lv_obj_set_style_text_font(meta, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(meta, lv_color_hex(0x6e7681), LV_PART_MAIN);

    s_editor = lv_textarea_create(wrap);
    lv_obj_set_width(s_editor, LV_PCT(CONTENT_PCT));
    lv_obj_set_flex_grow(s_editor, 1);
    lv_textarea_set_one_line(s_editor, false);
    lv_textarea_set_cursor_click_pos(s_editor, true);
    lv_textarea_set_max_length(s_editor, NOTE_MAX - 1);
    lv_obj_set_style_bg_opa(s_editor, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_editor, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_editor, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_editor, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_text_color(s_editor, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_text_line_space(s_editor, 8, LV_PART_MAIN);
    lv_obj_add_event_cb(s_editor, editor_long_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(s_editor, editor_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    os_input_bind_multiline(s_editor);
    lv_textarea_set_text(s_editor, body);

    /* --- the selection toolbar, at the end of the reach --------------- */
    s_toolbar = bare(col);
    lv_obj_set_width(s_toolbar, LV_PCT(100));
    lv_obj_set_height(s_toolbar, OS_ROW_MIN);
    lv_obj_set_style_bg_color(s_toolbar, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_toolbar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_toolbar, 24, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_toolbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_toolbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_hidden(s_toolbar, true);

    const struct {
        int id;
        lv_event_cb_t cb;
    } tools[] = {
        {T_ALL, sel_all_cb},
        {T_COPY, copy_cb},
        {T_CUT, cut_cb},
        {T_PASTE, paste_cb},
        {T_DONE, end_selection},
    };
    for (int i = 0; i < 5; i++) {
        lv_obj_t *b = lv_button_create(s_toolbar);
        lv_obj_set_height(b, OS_CHIP_H);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(b, 10, LV_PART_MAIN);
        os_touch_reach(b, 90, OS_CHIP_H);
        lv_obj_add_event_cb(b, tools[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, T(tools[i].id));
        lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(l, lv_color_hex(i == 4 ? 0x8a949e : 0x4c8dff), LV_PART_MAIN);
        lv_obj_center(l);
        if (tools[i].id == T_PASTE) {
            s_paste_btn = b;
        }
    }
    refresh_tools();
}

/* --- the pushed editor view ------------------------------------------- */

static void editor_view_create(lv_obj_t *root)
{
    s_view_root = root;
    set_edge(root);
    lv_obj_set_style_bg_color(root, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(root, false);
    lv_obj_add_event_cb(root, size_cb, LV_EVENT_SIZE_CHANGED, NULL);
    build_editor(root, s_open);
}

static void editor_view_destroy(void)
{
    autosave();
    s_view_root = NULL;
    s_editor = s_toolbar = s_paste_btn = s_undo_btn = NULL;
    free(s_undo);
    s_undo = NULL;
    s_open[0] = '\0';
    s_selecting = false;
}

static const os_view_t EDITOR_VIEW = {
    .on_create = editor_view_create,
    .on_destroy = editor_view_destroy,
};

static void show_list_async(void *unused)
{
    (void)unused;
    show_list();
}

static void rebuild_editor_async(void *unused)
{
    (void)unused;
    if (!s_view_root || !s_open[0]) {
        return;
    }
    autosave();
    lv_obj_clean(s_view_root);
    s_editor = s_toolbar = s_paste_btn = s_undo_btn = NULL;
    set_edge(s_view_root);
    build_editor(s_view_root, s_open);
}

/* --- list ------------------------------------------------------------- */

/* The delete the swipe reveals. It is a tap on a trash button, not the swipe
 * itself: os_swipe only offers, so a careless flick while scrolling never
 * loses a note. */
static void swipe_delete_cb(lv_event_t *ev)
{
    if (os_list_click_blocked(s_list, ev)) {
        return;
    }
    int k = (int)(intptr_t)lv_event_get_user_data(ev);
    if (k < 0 || k >= s_scount) {
        return;
    }
    delete_note(s_all[s_shown[k]].name);
    show_list();
}

static void open_cb(lv_event_t *ev)
{
    if (os_list_click_blocked(s_list, ev)) {
        return;
    }
    int k = (int)(intptr_t)lv_event_get_user_data(ev);
    if (k < 0 || k >= s_scount) {
        return;
    }
    os_haptic_click();
    strlcpy(s_open, s_all[s_shown[k]].name, sizeof s_open);
    /* PUSHED, not built over the list. Rebuilding the app root from inside a
     * row's own CLICKED event deletes the row the event is being dispatched on,
     * and the tap then does nothing at all — silently. */
    os_view_push(&EDITOR_VIEW);
}

static void build_row(lv_obj_t *parent, int k, void *user)
{
    (void)user;
    if (k < 0 || k >= s_scount) {
        return;
    }
    const entry_t *e = &s_all[s_shown[k]];

    lv_obj_t *row = os_swipe_row_create(parent, swipe_delete_cb, open_cb, (void *)(intptr_t)k);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    /* AN EXPLICIT HEIGHT, not a minimum. os_list lays its rows out on a pitch,
     * so a row whose two labels may each wrap grows into the row below it —
     * photographed: the second note overlapped the first and the third. A list
     * row shows one line of each; the note itself shows the rest. */
    lv_obj_set_height(row, ROW_H);
    lv_obj_set_style_pad_ver(row, 12, LV_PART_MAIN);
    /* The row keeps its full width so the swipe and the divider reach the
     * glass; only its content is inset. */
    lv_obj_set_style_pad_hor(row, s_edge, LV_PART_MAIN);
    lv_obj_set_style_pad_row(row, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    /* Centred on the MAIN axis, which in a column is the vertical one. The four
     * other swipe lists flow as ROWS, where the same job is the CROSS argument
     * — which is why this is set per caller rather than once in os_swipe. */
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *top = bare(row);
    /* Layout only. Left clickable it counted as a 34 px control of its own on
     * top of the row. */
    lv_obj_set_clickable(top, false);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_height(top, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 12, LV_PART_MAIN);

    lv_obj_t *t = lv_label_create(top);
    lv_label_set_text(t, e->title[0] ? e->title : T(T_UNTITLED));
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_set_width(t, 0);
    lv_obj_set_height(t, LINE_BODY);           /* one line, then dots */
    lv_obj_set_style_text_font(t, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_text_color(t, lv_color_hex(e->title[0] ? 0xe6edf3 : 0x6e7681), LV_PART_MAIN);

    char when[40];
    when_label(e->mtime, when, sizeof when);
    lv_obj_t *w = lv_label_create(top);
    lv_label_set_text(w, when);
    lv_obj_set_style_text_font(w, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(w, lv_color_hex(0x6e7681), LV_PART_MAIN);

    /* THE SECOND LINE IS THE NOTE, not the date. A title on its own tells you
     * the name of a thing you already named. And no filler line for a note that
     * is only a title: the row has a fixed height, so the title centres in it.
     */
    if (!e->snip[0]) {
        return;
    }

    lv_obj_t *s = lv_label_create(row);
    lv_label_set_text(s, e->snip);
    lv_label_set_long_mode(s, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s, LV_PCT(100));
    lv_obj_set_height(s, LINE_CAPTION);
    lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s, lv_color_hex(0x8a949e), LV_PART_MAIN);
}

static void search_cb(lv_event_t *ev)
{
    lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(ev);
    strlcpy(s_query, lv_textarea_get_text(ta), sizeof s_query);
    filter();
    if (s_list) {
        os_list_set(s_list, s_scount, build_row, NULL);
    }
}

static void new_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    ensure_dir();
    char name[64];
    snprintf(name, sizeof name, "%lld.txt", (long long)time(NULL));
    save_note(name, "");
    scan();
    strlcpy(s_open, name, sizeof s_open);
    os_view_push(&EDITOR_VIEW);
}

static void show_list(void)
{
    /* Any revealed row is about to be freed; drop the reference first. */
    os_swipe_close_open();
    lv_obj_clean(s_root);
    s_list = s_search = NULL;
    s_editor = s_toolbar = s_paste_btn = s_undo_btn = NULL;
    s_was_wide = landscape();
    set_edge(s_root);
    scan();

    /* NO WRAPPER OBJECT between the root and the rows. An extra non-scrollable
     * container around a list is what --smoke reports as content below a fold
     * nobody can reach: the list scrolls perfectly well and the box does not. */
    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);

    /* "New note" is a floating button upright and a chip in the header
     * sideways, and that is an ORIENTATION decision rather than a cosmetic one:
     * upright there are 500 px of empty screen under the last row and the
     * button is where the thumb already is, while sideways the list is 470 px
     * tall and a 112 px circle over it costs a whole row. */
    bool compact = landscape();

    lv_obj_t *head = bare(s_root);
    lv_obj_set_width(head, LV_PCT(100));
    lv_obj_set_height(head, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(head, s_edge, LV_PART_MAIN);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* §7's `title`. The screen still names itself: os_core's status bar carries
     * a comment saying the title moved up there and no label was ever created,
     * so there is nothing above this to read. */
    lv_obj_t *h = lv_label_create(head);
    lv_label_set_text(h, T(T_NAME));
    lv_obj_set_style_text_font(h, &aether_font_32, LV_PART_MAIN);
    lv_obj_set_style_text_color(h, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    /* One trailing group, so the header is a title on one side and everything
     * else on the other, however many things "everything else" becomes. */
    lv_obj_t *tail = bare(head);
    lv_obj_set_size(tail, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tail, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tail, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tail, OS_CHIP_GAP, LV_PART_MAIN);

    lv_obj_t *c = lv_label_create(tail);
    char cbuf[40];
    if (s_acount == 1) {
        snprintf(cbuf, sizeof cbuf, "%s", T(T_COUNT_ONE));
    } else {
        snprintf(cbuf, sizeof cbuf, T(T_COUNT_FMT), s_acount);
    }
    lv_label_set_text(c, cbuf);
    lv_obj_set_style_text_font(c, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(c, lv_color_hex(0x6e7681), LV_PART_MAIN);

    if (compact) {
        chip(tail, LV_SYMBOL_PLUS, 0x7c5cff, new_cb, false);
    }

    /* A search field, because there was no way at all to find a note and the
     * notebook only grows. It is a band, not an icon that reveals a band: one
     * 96 px row is cheaper than a mode. */
    lv_obj_t *sw = bare(s_root);
    lv_obj_set_width(sw, LV_PCT(100));
    /* A DEFINITE height. The wrapper was LV_SIZE_CONTENT around a textarea that
     * is itself LV_SIZE_CONTENT and LV_PCT(100) wide — a circular measurement,
     * which LVGL resolves to something enormous rather than to an error:
     * --smoke reported this 96 px band as 5264 px tall. Nothing looked wrong in
     * any screenshot. */
    lv_obj_set_height(sw, OS_TOUCH_FLOOR + 8);
    lv_obj_set_flex_flow(sw, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sw, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);

    s_search = lv_textarea_create(sw);
    lv_textarea_set_one_line(s_search, true);
    lv_textarea_set_placeholder_text(s_search, T(T_SEARCH));
    lv_textarea_set_text(s_search, s_query);
    lv_obj_set_width(s_search, LV_PCT(CONTENT_PCT));
    /* Its height comes from the padding: a one-line textarea puts its label at
     * the TOP of whatever box it is given, so an 88 px box drew the placeholder
     * against the ceiling. 28, not 27 — --audit-touch measured 86 and said so.
     */
    lv_obj_set_height(s_search, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(s_search, 28, LV_PART_MAIN);
    lv_obj_set_style_radius(s_search, 14, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_search, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_search, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_search, 20, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_search, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_search, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_add_event_cb(s_search, search_cb, LV_EVENT_VALUE_CHANGED, NULL);
    os_input_bind(s_search);

    if (s_scount == 0) {
        /* An empty notebook is empty because nobody has written anything, and
         * saying so would be filler — the hint is NULL on purpose, and it is a
         * decision somebody made (os_empty.h). An empty SEARCH is the other
         * case: there the cause is invisible and worth a line. */
        if (s_query[0]) {
            os_empty(s_root, T(T_EMPTY_FIND), T(T_EMPTY_FIND_HINT));
        } else {
            os_empty(s_root, T(T_EMPTY), NULL);
        }
    } else {
        s_list = os_list_create(s_root);
        os_list_set_virtual(s_list, ROW_H);
        /* os_list_create() asks for flex_grow 1, and flex_grow only resolves
         * against a definite height. */
        lv_obj_set_height(s_list, 0);
        os_list_set(s_list, s_scount, build_row, NULL);
    }

    if (compact) {
        return;
    }

    lv_obj_t *fab = lv_button_create(s_root);
    lv_obj_set_ignore_layout(fab, true);
    lv_obj_set_size(fab, OS_TOUCH_COMFY, OS_TOUCH_COMFY);
    lv_obj_align(fab, LV_ALIGN_BOTTOM_RIGHT, -s_edge, -32);
    lv_obj_set_style_radius(fab, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(fab, lv_color_hex(0x7c5cff), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(fab, 24, LV_PART_MAIN);
    lv_obj_set_style_shadow_color(fab, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(fab, LV_OPA_50, LV_PART_MAIN);
    lv_obj_add_event_cb(fab, new_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *fl = lv_label_create(fab);
    lv_label_set_text(fl, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_font(fl, &aether_font_26, LV_PART_MAIN);
    lv_obj_center(fl);
}

/* §8 and APP-PATTERN §5: a layout that genuinely differs is REBUILT on the size
 * change, not nudged — and the orientation guard is not decoration.
 *
 * WITHOUT IT THIS CRASHES, deterministically, and ASan named it in one run:
 * lv_textarea_create() calls lv_obj_update_layout() from inside its own
 * constructor, that walks up and sends LV_EVENT_SIZE_CHANGED to the root, and
 * an unguarded handler lv_obj_clean()s the tree the constructor is still
 * standing in. Every other app in this OS compares the orientation first; this
 * is why. */
static void size_cb(lv_event_t *ev)
{
    (void)ev;
    if (landscape() == s_was_wide) {
        return;
    }
    s_was_wide = landscape();

    /* The 90 % widths re-resolve on their own; the margin is a pixel count and
     * does not. Cleaning a root from inside its own size event is the same
     * use-after-free the guard above exists for, hence the async. */
    if (s_view_root) {
        lv_async_call(rebuild_editor_async, NULL);
    } else {
        lv_async_call(show_list_async, NULL);
    }
}

/* --- app -------------------------------------------------------------- */

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_open[0] = '\0';
    s_query[0] = '\0';
    s_was_wide = landscape();
    lv_obj_set_style_bg_color(root, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
    lv_obj_add_event_cb(root, size_cb, LV_EVENT_SIZE_CHANGED, NULL);
    show_list();
}

/* The app root is never rebuilt while a view sits on top of it, so the list
 * behind the editor still shows the title the note had when it was opened. */
static void on_resume(void)
{
    show_list();
}

static void on_destroy(void)
{
    autosave();                       /* leaving the app is a save point too */
    free(s_all);
    s_all = NULL;
    s_acount = 0;
    free(s_shown);
    s_shown = NULL;
    s_scount = 0;
    free(s_undo);
    s_undo = NULL;
    s_root = s_list = s_editor = s_toolbar = s_paste_btn = NULL;
    s_undo_btn = s_search = s_view_root = NULL;
    s_open[0] = '\0';
    s_query[0] = '\0';
}

static const char *name(void)
{
    return T(T_NAME);
}

static const os_app_t APP = {
    .id = "notes",
    .name = name,
    .icon = AETHER_SYM_NOTES,
    .color = 0x7c5cff,
    .needs_sd = true,
    .on_create = on_create,
    .on_resume = on_resume,
    .on_destroy = on_destroy,
};

void app_notes_register(void)
{
    os_app_register(&APP);
}
