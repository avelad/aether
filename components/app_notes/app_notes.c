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
#include "os_box.h"
#include "os_button.h"
#include "os_copy.h"
#include "os_field.h"
#include "os_item.h"
#include "os_palette.h"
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
#include "os_confirm.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_empty.h"
#include "os_label.h"
#include "os_list.h"
#include "os_modal.h"
#include "os_swipe.h"
#include "os_text.h"
#include "os_notice.h"
#include "os_save.h"
#include "os_time.h"
#include "os_words.h"
#include "esp_attr.h"

#define NOTES_DIR "/sdcard/notes"
#define PATHBUF   320
#define TITLE_MAX 96
#define SNIP_MAX  128
/* What the editor takes, in characters. Every key lays the whole text out
 * again: on V1 one costs 0.13 s in a note of 8 KB, 0.22 s in one of 16 KB and
 * 0.37 s in one of 30 KB. A longer note opens as its beginning, to be read and
 * copied. */
#define NOTE_CHARS 16384
#define NOTE_BYTES (NOTE_CHARS * 4)   /* UTF-8, at its widest */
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

/* --- i18n ------------------------------------------------------------- */

#include "app_notes_i18n_T.inc"

#define C_ACCENT 0x7c5cff

static const char *T(int id)
{
    if (id >= OS_W_FIRST) {
        return os_word(id);
    }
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
static lv_obj_t *s_wrap;        /* what holds the open note, where a notice goes */
static lv_obj_t *s_unsaved;     /* the notice that it could not be saved */
static lv_obj_t *s_paste_btn;
static lv_obj_t *s_undo_btn;
static lv_obj_t *s_search;
static lv_obj_t *s_view_root;   /* the pushed editor's root, while it is up */

static char s_query[QUERY_MAX];
static char s_open[64];        /* file name of the open note, "" for none */
static char *s_saved;           /* the open note as the card has it; NULL: not to be written */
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

/* A note a power cut left as "<name>.txt.bak" goes back to its name before the
 * list is read. One per pass, because the directory changes under readdir(). */
static void recover_notes(void)
{
    for (bool again = true; again;) {
        again = false;
        DIR *d = opendir(NOTES_DIR);
        if (!d) {
            return;
        }
        char path[PATHBUF];
        struct dirent *e;
        while (!again && (e = readdir(d)) != NULL) {
            const size_t l = strlen(e->d_name);
            if (l < 9 || strcmp(e->d_name + l - 8, ".txt.bak") != 0) {
                continue;
            }
            note_path(e->d_name, path, sizeof path);
            path[strlen(path) - 4] = '\0';
            struct stat st;
            again = stat(path, &st) != 0;
        }
        closedir(d);
        again = again && os_save_recover(path);
    }
}

static void scan(void)
{
    free(s_all);
    s_all = NULL;
    s_acount = 0;

    ensure_dir();
    recover_notes();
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

typedef enum {
    NOTE_OK,
    NOTE_CUT,        /* only its beginning is in *out: longer than the editor takes, or not all text */
    NOTE_UNREADABLE, /* *out is "" */
} note_state_t;

/* *out is the caller's to free, and NULL only without memory. */
static note_state_t load_note(const char *name, char **out)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    char *text = malloc(NOTE_BYTES + 1);
    *out = text;
    if (!text) {
        return NOTE_UNREADABLE;
    }
    text[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NOTE_UNREADABLE;
    }
    const size_t got = fread(text, 1, NOTE_BYTES, f);
    const bool failed = ferror(f) != 0;
    const bool more = !failed && fgetc(f) != EOF;
    fclose(f);
    text[failed ? 0 : got] = '\0';
    if (failed) {
        return NOTE_UNREADABLE;
    }
    const bool cut = more || strlen(text) != got || os_text_char_count(text) > NOTE_CHARS;
    if (cut) {
        text[os_text_byte_offset(text, NOTE_CHARS)] = '\0';
    }
    /* The rest of the 128 KB, back: a note is usually a few lines. */
    char *fit = realloc(text, strlen(text) + 1);
    if (fit) {
        *out = fit;
    }
    return cut ? NOTE_CUT : NOTE_OK;
}

static bool save_note(const char *name, const char *text)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    return os_save_file(path, text, strlen(text));
}

static void delete_note(const char *name)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    os_save_remove(path);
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
    os_copy(buf);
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

static void forget_editor(void)
{
    s_editor = s_toolbar = s_paste_btn = s_undo_btn = s_wrap = s_unsaved = NULL;
}

/* --- small builders --------------------------------------------------- */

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

/* --- editor ----------------------------------------------------------- */

/* Writes the open note when it differs from the card, and only then. False when
 * there was something to save and it is not saved. */
static bool autosave(void)
{
    const char *txt = s_open[0] && s_editor && s_saved ? lv_textarea_get_text(s_editor) : NULL;
    if (!txt) {
        return true;
    }

    /* Decided: a note emptied of all text is removed rather than left as a
     * blank entry cluttering the list. */
    if (txt[strspn(txt, " \n\r\t")] == '\0') {
        delete_note(s_open);
        return true;
    }
    if (strcmp(txt, s_saved) == 0) {
        return true;
    }
    if (!save_note(s_open, txt)) {
        return false;
    }
    char *now = strdup(txt);
    if (now) {
        free(s_saved);
        s_saved = now;
    }
    return true;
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

static void delete_yes(void *arg)
{
    (void)arg;
    delete_note(s_open);
    s_open[0] = '\0';
    free(s_undo);
    s_undo = NULL;
    /* The editor is a pushed view when it is up; popping it is what gets back
     * to the list, and the list is rebuilt by on_resume. */
    if (os_view_depth() > 1) {
        os_view_pop();
    } else {
        show_list();
    }
}

static void delete_cb(lv_event_t *ev)
{
    (void)ev;
    os_confirm(&(os_confirm_t){.question = T(T_DELETE), .yes = delete_yes});
}

static void editor_changed_cb(lv_event_t *ev)
{
    (void)ev;
    /* The first edit is what there is to go back to. Typing itself does not
     * snapshot again — undo is one step, and the step people want is "before I
     * started", not "before the last letter". */
    if (!s_undo && s_saved) {
        s_undo = strdup(s_saved);
        refresh_tools();
    }
}

/* The open note, into `parent`: from the card, or `draft` when the screen turned
 * with it open. */
static void build_editor(lv_obj_t *parent, const char *draft)
{
    s_selecting = false;

    lv_obj_t *col = os_box(parent);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 10, LV_PART_MAIN);

    note_state_t state = NOTE_OK;
    char *loaded = NULL;
    if (!draft) {
        state = load_note(s_open, &loaded);
        free(s_saved);
        s_saved = loaded && state == NOTE_OK ? strdup(loaded) : NULL;
        if (state == NOTE_OK && !s_saved) {
            state = NOTE_UNREADABLE; /* without memory for the copy, nothing may be written */
        }
    }
    const char *body = draft ? draft : loaded;
    if (!body) {
        body = "";
    }
    const bool editable = s_saved != NULL;

    /* --- what you can do with it ------------------------------------- */
    lv_obj_t *bar = os_box(col);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(bar, s_edge, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, OS_CHIP_GAP, LV_PART_MAIN);

    /* NO BACK BUTTON. The shell has one, 96 px, and a left-edge swipe does the
     * same thing; this screen is a pushed view so both of them land on the
     * list. */
    lv_obj_t *lead = os_box(bar);
    lv_obj_set_size(lead, 1, 1);
    lv_obj_set_flex_grow(lead, 1);

    if (editable) {
        s_undo_btn = os_button_icon_small(bar, OS_FACE_LVGL, LV_SYMBOL_REFRESH, OS_C_BTN, undo_cb, NULL);
    }
    os_button_icon_small(bar, OS_FACE_AETHER, AETHER_SYM_QR, OS_C_BTN, share_cb, NULL);
    if (editable) {
        os_button_icon_small(bar, OS_FACE_AETHER, AETHER_SYM_KEYBOARD, OS_C_BTN, hide_kb_cb, NULL);
    }

    /* The trash sat 6 px from undo in a row of four identical icons. §2 puts
     * the point at which two targets stop merging under a thumb at 16 px, and
     * this pair is "put it back" next to "it is gone". */
    lv_obj_t *sp = os_box(bar);
    lv_obj_set_size(sp, 40, 1);
    lv_obj_t *del = os_button_icon_small(bar, OS_FACE_LVGL, LV_SYMBOL_TRASH, OS_C_BTN, delete_cb, NULL);
    lv_obj_set_style_text_color(del, lv_color_hex(OS_C_BAD), LV_PART_MAIN);

    /* --- the note ---------------------------------------------------- */
    lv_obj_t *wrap = os_box(col);
    lv_obj_set_width(wrap, LV_PCT(100));
    lv_obj_set_flex_grow(wrap, 1);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(wrap, 10, LV_PART_MAIN);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* Metadata this note has always had and the editor never showed. */
    lv_obj_t *meta = lv_label_create(wrap);
    char when[40];
    char m[96];
    long long mt = 0;
    for (int i = 0; i < s_acount; i++) {
        if (strcmp(s_all[i].name, s_open) == 0) {
            mt = s_all[i].mtime;
        }
    }
    when_label(mt, when, sizeof when);
    const int words = word_count(body);
    char wbuf[32];
    if (words == 1) {
        snprintf(wbuf, sizeof wbuf, "%s", T(T_WORDS_ONE));
    } else {
        snprintf(wbuf, sizeof wbuf, T(T_WORDS_FMT), words);
    }
    if (editable) {
        snprintf(m, sizeof m, "%s · %s", when, wbuf);
    } else {
        snprintf(m, sizeof m, "%s", when); /* the words of a part are not the note's */
    }
    lv_label_set_text(meta, m);
    lv_obj_set_width(meta, LV_PCT(CONTENT_PCT));
    lv_obj_set_style_pad_bottom(meta, 12, LV_PART_MAIN);
    lv_obj_set_style_text_font(meta, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(meta, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);

    if (state != NOTE_OK) {
        lv_obj_t *say = os_box(wrap);
        lv_obj_set_width(say, LV_PCT(CONTENT_PCT));
        os_notice(say, state == NOTE_CUT ? OS_NOTICE_WARN : OS_NOTICE_BAD,
            T(state == NOTE_CUT ? T_READ_ONLY : T_UNREADABLE));
    }
    s_wrap = wrap;

    /* ui-ok(fields): the page itself, not a field on one */
    s_editor = lv_textarea_create(wrap);
    lv_obj_set_width(s_editor, LV_PCT(CONTENT_PCT));
    lv_obj_set_flex_grow(s_editor, 1);
    lv_textarea_set_one_line(s_editor, false);
    lv_textarea_set_cursor_click_pos(s_editor, true);
    lv_obj_set_style_bg_opa(s_editor, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_editor, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_editor, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_editor, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_text_color(s_editor, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_line_space(s_editor, 8, LV_PART_MAIN);
    lv_obj_add_event_cb(s_editor, editor_long_cb, LV_EVENT_LONG_PRESSED, NULL);
    if (editable) {
        os_input_bind_multiline(s_editor);
    }
    lv_textarea_set_text(s_editor, body);
    /* After the text: with a limit set, LVGL adds it one character at a time. */
    lv_textarea_set_max_length(s_editor, NOTE_CHARS);
    free(loaded);
    if (!editable) {
        lv_textarea_set_cursor_pos(s_editor, 0);
        lv_obj_update_layout(s_editor);
        lv_obj_scroll_to_y(s_editor, 0, LV_ANIM_OFF);
    }
    lv_obj_add_event_cb(s_editor, editor_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* --- the selection toolbar, at the end of the reach --------------- */
    s_toolbar = os_box(col);
    lv_obj_set_width(s_toolbar, LV_PCT(100));
    lv_obj_set_height(s_toolbar, OS_ROW_MIN);
    lv_obj_set_style_bg_color(s_toolbar, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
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
        {OS_W_COPY, copy_cb},
        {T_CUT, cut_cb},
        {T_PASTE, paste_cb},
        {OS_W_DONE, end_selection},
    };
    for (int i = 0; i < 5; i++) {
        if (!editable && (tools[i].id == T_CUT || tools[i].id == T_PASTE)) {
            continue;
        }
        lv_obj_t *b = os_button_bare(s_toolbar, OS_C_BG, 0, NULL, NULL);
        lv_obj_set_height(b, OS_CHIP_H);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(b, 10, LV_PART_MAIN);
        os_touch_reach(b, 90, OS_CHIP_H);
        lv_obj_add_event_cb(b, tools[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = os_label(b, T(tools[i].id), &aether_font_26, i == 4 ? OS_C_DIM : OS_C_LINK);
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
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(root, false);
    lv_obj_add_event_cb(root, size_cb, LV_EVENT_SIZE_CHANGED, NULL);
    build_editor(root, NULL);
}

/* A note the card did not take is not lost by going back: it says so and asks. */
static bool editor_view_back(void)
{
    const bool saved = autosave();
    if (!saved && !s_unsaved && s_wrap) {
        s_unsaved = os_box(s_wrap);
        lv_obj_set_width(s_unsaved, LV_PCT(CONTENT_PCT));
        lv_obj_move_to_index(s_unsaved, 0);
        os_notice(s_unsaved, OS_NOTICE_BAD, os_word(OS_W_CARD_WRITE_FAILED));
    }
    return os_view_ask(!saved);
}

static void editor_view_destroy(void)
{
    autosave();
    s_view_root = NULL;
    forget_editor();
    free(s_undo);
    s_undo = NULL;
    free(s_saved);
    s_saved = NULL;
    s_open[0] = '\0';
    s_selecting = false;
}

static const os_view_t EDITOR_VIEW = {
    .on_create = editor_view_create,
    .on_destroy = editor_view_destroy,
    .on_back = editor_view_back,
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
    /* What is on the screen, not what the card has: it may not take the save.
     * A note that is only shown is read again. */
    char *draft = s_saved && s_editor ? strdup(lv_textarea_get_text(s_editor)) : NULL;
    if (s_saved && !draft) {
        return; /* no memory: the old layout keeps the text */
    }
    lv_obj_clean(s_view_root);
    forget_editor();
    set_edge(s_view_root);
    build_editor(s_view_root, draft);
    free(draft);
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
    /* The second line is the note, not the date: a title on its own tells you
     * the name of a thing you already named. A note that is only a title has none. */
    const entry_t *e = &s_all[s_shown[k]];
    lv_obj_t *row = os_item(parent, &(os_item_t){.title = e->title[0] ? e->title : T(T_UNTITLED),
                                        .note = e->snip[0] ? e->snip : NULL,
                                        .clicked = open_cb,
                                        .deleted = swipe_delete_cb,
                                        .user_data = (void *)(intptr_t)k});
    /* The swipe and the line reach the glass; the words keep the margin. */
    lv_obj_set_style_pad_hor(row, s_edge, LV_PART_MAIN);
    char when[40];
    when_label(e->mtime, when, sizeof when);
    os_label(row, when, &aether_font_20, OS_C_FAINT);
}

static void fill_list(void)
{
    os_list_set(s_list, s_scount, build_row, NULL);
    if (!s_scount) {
        /* ui-ok(empty): the search is above it */
        os_empty(s_list, T(T_EMPTY_FIND), NULL);
    }
}

static void search_cb(lv_event_t *ev)
{
    lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(ev);
    strlcpy(s_query, lv_textarea_get_text(ta), sizeof s_query);
    filter();
    if (s_list) {
        fill_list();
    }
}

static void new_cb(lv_event_t *ev)
{
    (void)ev;
    ensure_dir();
    char name[64];
    snprintf(name, sizeof name, "%lld.txt", (long long)time(NULL));
    if (!save_note(name, "")) {
        os_confirm_failed(os_word(OS_W_CARD_WRITE_FAILED), NULL);
        return;
    }
    scan();
    strlcpy(s_open, name, sizeof s_open);
    os_view_push(&EDITOR_VIEW);
}

static void search_field(void)
{
    lv_obj_t *band = os_row(s_root, 0);
    lv_obj_set_style_pad_hor(band, s_edge, LV_PART_MAIN);
    s_search = os_search(band, os_word(OS_W_SEARCH), s_query, sizeof s_query - 1, C_ACCENT, search_cb, NULL);
}

static void show_list(void)
{
    /* Any revealed row is about to be freed; drop the reference first. */
    os_swipe_close_open();
    lv_obj_clean(s_root);
    s_list = s_search = NULL;
    forget_editor();
    s_was_wide = os_wide();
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
    bool compact = os_wide();

    lv_obj_t *head = os_box(s_root);
    lv_obj_set_width(head, LV_PCT(100));
    lv_obj_set_height(head, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(head, s_edge, LV_PART_MAIN);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* §7's `title`. The screen still names itself: os_core's status bar carries
     * a comment saying the title moved up there and no label was ever created,
     * so there is nothing above this to read. */
    os_label(head, T(T_NAME), &aether_font_32, OS_C_TEXT);

    /* One trailing group, so the header is a title on one side and everything
     * else on the other, however many things "everything else" becomes. */
    lv_obj_t *tail = os_box(head);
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
    lv_obj_set_style_text_color(c, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);

    if (compact) {
        os_button_icon_small(tail, OS_FACE_LVGL, LV_SYMBOL_PLUS, C_ACCENT, new_cb, NULL);
    }

    if (s_acount) {
        search_field();
    } else {
        s_query[0] = '\0'; /* nothing to search in, so no field and no search */
    }

    if (s_acount) {
        s_list = os_list_create(s_root);
        os_list_set_virtual(s_list, OS_ROW_MIN);
        /* os_list_create() asks for flex_grow 1, and flex_grow only resolves
         * against a definite height. */
        lv_obj_set_height(s_list, 0);
        fill_list();
    } else {
        /* ui-ok(empty): the add button is on the same screen */
        os_empty(s_root, T(T_EMPTY), NULL);
    }

    if (compact) {
        return;
    }

    lv_obj_t *fab = os_button_icon(s_root, OS_FACE_LVGL, LV_SYMBOL_PLUS, C_ACCENT, new_cb, NULL);
    lv_obj_set_ignore_layout(fab, true);
    lv_obj_set_size(fab, OS_TOUCH_COMFY, OS_TOUCH_COMFY);
    lv_obj_align(fab, LV_ALIGN_BOTTOM_RIGHT, -s_edge, -32);
    lv_obj_set_style_shadow_width(fab, 24, LV_PART_MAIN);
    lv_obj_set_style_shadow_color(fab, lv_color_hex(OS_C_BG), LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(fab, LV_OPA_50, LV_PART_MAIN);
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
    if (os_wide() == s_was_wide) {
        return;
    }
    s_was_wide = os_wide();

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
    s_was_wide = os_wide();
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
    free(s_saved);
    s_saved = NULL;
    forget_editor();
    s_root = s_list = s_search = s_view_root = NULL;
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
