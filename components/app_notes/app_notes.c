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
#include "os_swipe.h"
#include "os_text.h"
#include "os_time.h"

#define NOTES_DIR  "/sdcard/notes"
#define PATHBUF    320
#define TITLE_MAX  64
#define NOTE_MAX   8192          /* a note is typed on a touch keyboard */

/* --- i18n ------------------------------------------------------------- */

#include "app_notes_i18n_T.inc"


static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

/* --- state ------------------------------------------------------------ */

typedef struct {
    char     name[64];        /* file name, e.g. "1784620346.txt" */
    char     title[TITLE_MAX];
    long long mtime;
} entry_t;

static entry_t *s_entries;
static int      s_ecount;

static lv_obj_t *s_root;
static lv_obj_t *s_list;
static lv_obj_t *s_editor;      /* the textarea, when a note is open */
static lv_obj_t *s_toolbar;
static lv_obj_t *s_paste_btn;

static char  s_open[64];        /* file name of the open note, "" for none */
static char *s_undo;            /* snapshot before the last destructive edit */
static bool  s_selecting;

static void show_list(void);

/* --- disk ------------------------------------------------------------- */

static void ensure_dir(void)
{
    os_storage_ensure(NOTES_DIR);
}

static void note_path(const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", NOTES_DIR, name);
}

/* First line, trimmed, for the list. Reads only what it needs. */
static void read_title(const char *name, char *out, size_t n)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    out[0] = '\0';

    FILE *f = fopen(path, "r");
    if (!f) return;
    if (fgets(out, (int)n, f)) {
        size_t l = strlen(out);
        while (l > 0 && (out[l - 1] == '\n' || out[l - 1] == '\r')) out[--l] = '\0';
    }
    fclose(f);
}

static int by_mtime_desc(const void *a, const void *b)
{
    long long d = ((const entry_t *)b)->mtime - ((const entry_t *)a)->mtime;
    return d > 0 ? 1 : (d < 0 ? -1 : 0);
}

static void scan(void)
{
    free(s_entries);
    s_entries = NULL;
    s_ecount = 0;

    ensure_dir();
    DIR *d = opendir(NOTES_DIR);
    if (!d) return;

    int cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".txt") != 0) continue;

        if (s_ecount == cap) {
            int nc = cap ? cap * 2 : 32;
            entry_t *p = realloc(s_entries, (size_t)nc * sizeof(entry_t));
            if (!p) break;
            s_entries = p;
            cap = nc;
        }
        entry_t *n = &s_entries[s_ecount];
        strlcpy(n->name, e->d_name, sizeof n->name);
        read_title(e->d_name, n->title, sizeof n->title);

        char path[PATHBUF];
        note_path(e->d_name, path, sizeof path);
        struct stat st;
        n->mtime = (stat(path, &st) == 0) ? (long long)st.st_mtime : 0;
        s_ecount++;
    }
    closedir(d);
    if (s_ecount > 1) qsort(s_entries, (size_t)s_ecount, sizeof(entry_t), by_mtime_desc);
}

static bool load_note(const char *name, char *out, size_t n)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    out[0] = '\0';

    FILE *f = fopen(path, "r");
    if (!f) return false;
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
    if (!f) return;
    fwrite(text, 1, strlen(text), f);
    fclose(f);
}

static void delete_note(const char *name)
{
    char path[PATHBUF];
    note_path(name, path, sizeof path);
    remove(path);
}

/* --- selection helpers ------------------------------------------------ */

/* LVGL reports the selection in character indices; every byte operation below
 * goes through os_text so an accented character is never cut in half. */
static bool selection_range(uint32_t *from, uint32_t *to)
{
    if (!s_editor) return false;
    lv_obj_t *lbl = lv_textarea_get_label(s_editor);
    if (!lbl) return false;
    uint32_t a = lv_label_get_text_selection_start(lbl);
    uint32_t b = lv_label_get_text_selection_end(lbl);
    if (a == LV_DRAW_LABEL_NO_TXT_SEL || b == LV_DRAW_LABEL_NO_TXT_SEL) return false;
    if (a == b) return false;
    if (a > b) { uint32_t t = a; a = b; b = t; }
    *from = a;
    *to = b;
    return true;
}

static void snapshot(void)
{
    if (!s_editor) return;
    const char *cur = lv_textarea_get_text(s_editor);
    if (!cur) return;
    free(s_undo);
    s_undo = strdup(cur);
}

static void refresh_toolbar(void)
{
    if (s_paste_btn) {
        lv_obj_set_style_opa(s_paste_btn, os_clipboard_has() ? LV_OPA_COVER : LV_OPA_40,
                             LV_PART_MAIN);
    }
}

static void remove_selection(void)
{
    uint32_t from, to;
    if (!selection_range(&from, &to)) return;
    char *buf = strdup(lv_textarea_get_text(s_editor));
    if (!buf) return;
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
    if (!lbl) return;
    uint32_t n = os_text_char_count(lv_textarea_get_text(s_editor));
    lv_label_set_text_selection_start(lbl, 0);
    lv_label_set_text_selection_end(lbl, n);
}

static void copy_cb(lv_event_t *ev)
{
    (void)ev;
    uint32_t from, to;
    if (!selection_range(&from, &to)) return;
    char buf[OS_CLIPBOARD_MAX];
    os_text_slice(lv_textarea_get_text(s_editor), from, to, buf, sizeof buf);
    os_clipboard_set(buf);
    os_haptic_click();
    refresh_toolbar();
}

static void cut_cb(lv_event_t *ev)
{
    uint32_t from, to;
    if (!selection_range(&from, &to)) return;
    snapshot();                       /* the whole reason Undo exists */
    copy_cb(ev);
    remove_selection();
}

static void paste_cb(lv_event_t *ev)
{
    (void)ev;
    if (!os_clipboard_has() || !s_editor) return;
    snapshot();
    uint32_t from, to;
    if (selection_range(&from, &to)) remove_selection();
    lv_textarea_add_text(s_editor, os_clipboard_get());
    os_haptic_click();
}

static void undo_cb(lv_event_t *ev)
{
    (void)ev;
    if (!s_undo || !s_editor) return;
    char *prev = s_undo;
    s_undo = strdup(lv_textarea_get_text(s_editor));   /* undo is its own redo */
    lv_textarea_set_text(s_editor, prev);
    free(prev);
    os_haptic_click();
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
    if (s_toolbar) { lv_obj_add_flag(s_toolbar, LV_OBJ_FLAG_HIDDEN); }
}

/* Long press on the body turns dragging from "scroll" into "select". */
static void editor_long_cb(lv_event_t *ev)
{
    (void)ev;
    if (s_selecting || !s_editor) return;
    s_selecting = true;
    os_haptic_click();
    lv_textarea_set_text_selection(s_editor, true);
    lv_obj_set_scroll_dir(s_editor, LV_DIR_NONE);   /* drag now selects */
    if (s_toolbar) lv_obj_remove_flag(s_toolbar, LV_OBJ_FLAG_HIDDEN);
    refresh_toolbar();
}

/* --- editor ----------------------------------------------------------- */

static void autosave(void)
{
    if (!s_open[0] || !s_editor) return;
    const char *txt = lv_textarea_get_text(s_editor);
    if (!txt) return;

    /* Decided: a note emptied of all text is removed rather than left as a
     * blank entry cluttering the list. */
    bool blank = true;
    for (const char *p = txt; *p; p++) {
        if (*p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') { blank = false; break; }
    }
    if (blank) delete_note(s_open);
    else       save_note(s_open, txt);
}

static void close_editor(lv_event_t *ev)
{
    (void)ev;
    autosave();
    s_open[0] = '\0';
    free(s_undo);
    s_undo = NULL;
    s_selecting = false;
    show_list();
}

static void confirm_delete(lv_event_t *ev)
{
    delete_note(s_open);
    s_open[0] = '\0';
    free(s_undo);
    s_undo = NULL;
    lv_obj_t *box = (lv_obj_t *)lv_event_get_user_data(ev);
    if (box) lv_obj_delete(box);
    show_list();
}

static void dismiss_box(lv_event_t *ev)
{
    lv_obj_t *box = (lv_obj_t *)lv_event_get_user_data(ev);
    if (box) lv_obj_delete(box);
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
    if (!s_editor) return;
    const char *txt = lv_textarea_get_text(s_editor);
    if (!txt || !txt[0]) return;

    /* The caption is the first line, which is what the list shows too, so what
     * is on screen can be recognised without scanning it. */
    char cap[48];
    size_t i = 0;
    while (txt[i] && txt[i] != '\n' && i < sizeof cap - 1) { cap[i] = txt[i]; i++; }
    cap[i] = '\0';

    os_codeview_show(txt, T(T_SHARE), cap);
}

static void delete_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();

    /* Deleting what you are looking at is one tap from deleting what you meant
     * to keep, so it asks. */
    lv_obj_t *box = lv_obj_create(s_root);
    lv_obj_set_size(box, LV_PCT(84), LV_SIZE_CONTENT);
    /* s_root is a flex column, and a child of a flex container is LAID OUT, not
     * positioned — so lv_obj_center() was quietly ignored and the dialog landed
     * at the bottom of the flow. Opting out of the layout is what makes centre
     * mean centre. Same trap as the Calculator's overlays. */
    lv_obj_add_flag(box, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_center(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_radius(box, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(box, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(box, 12, LV_PART_MAIN);

    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *q = lv_label_create(box);
    lv_label_set_text(q, T(T_DELETE));
    lv_obj_set_style_text_color(q, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_text_align(q, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    lv_obj_t *row = lv_obj_create(box);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *no = lv_button_create(row);
    lv_obj_set_style_bg_color(no, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(no, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(no, dismiss_box, LV_EVENT_CLICKED, box);
    lv_obj_t *nl = lv_label_create(no);
    lv_label_set_text(nl, T(T_CANCEL));
    lv_obj_center(nl);

    lv_obj_t *yes = lv_button_create(row);
    lv_obj_set_style_bg_color(yes, lv_color_hex(0x3d1518), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(yes, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(yes, confirm_delete, LV_EVENT_CLICKED, box);
    lv_obj_t *yl = lv_label_create(yes);
    lv_label_set_text(yl, T(T_CONFIRM));
    lv_obj_set_style_text_color(yl, lv_color_hex(0xf85149), LV_PART_MAIN);
    lv_obj_center(yl);
}

static void hide_kb_cb(lv_event_t *ev)
{
    (void)ev;
    os_input_hide();
}

static lv_obj_t *tool(lv_obj_t *bar, const char *txt, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(bar);
    /* §2, WHICH THE ICON BUTTON BESIDE IT ALREADY FOLLOWED. 30 px is 2.4 mm
     * against a fingertip of 8 to 10, and UI-DESIGN.md names these buttons
     * outright as "10 % of the area" they should have.
     *
     * The drawing stays -- a text tool button that grew to 96 px would dominate
     * a bar it is meant to sit quietly in -- and only the TARGET reaches the
     * floor, which is exactly the split the spec insists on: "the visual size
     * and the touch size are different numbers". */
    lv_obj_set_height(b, 30);
    os_touch_reach(b, 60, 30);
    lv_obj_set_style_radius(b, 7, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 6, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *icon_btn(lv_obj_t *bar, const char *sym, uint32_t colour,
                          lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_size(b, 38, 32);
    os_touch_reach(b, 38, 32);   /* §2: drawing stays, target reaches */
    lv_obj_set_style_radius(b, 8, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void show_editor(const char *name)
{
    strlcpy(s_open, name, sizeof s_open);
    lv_obj_clean(s_root);
    s_list = NULL;
    s_selecting = false;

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

    icon_btn(bar, LV_SYMBOL_LEFT, 0xc9d1d9, close_editor);

    lv_obj_t *right = lv_obj_create(bar);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(right, 6, LV_PART_MAIN);
    /* The rest of this row is FontAwesome, which LVGL's symbols live in and the
     * text font carries. qr_code is Material, in the icon font -- so this one
     * label has to name its own face or it draws as an empty box. */
    lv_obj_t *qb = icon_btn(right, AETHER_SYM_QR, 0xc9d1d9, share_cb);
    lv_obj_set_style_text_font(lv_obj_get_child(qb, 0), &aether_icons_20,
                               LV_PART_MAIN);
    icon_btn(right, LV_SYMBOL_REFRESH, 0xc9d1d9, undo_cb);
    icon_btn(right, LV_SYMBOL_KEYBOARD, 0xc9d1d9, hide_kb_cb);
    icon_btn(right, LV_SYMBOL_TRASH, 0xf85149, delete_cb);

    /* Hidden until a long press turns selection on. */
    s_toolbar = lv_obj_create(s_root);
    lv_obj_set_width(s_toolbar, LV_PCT(100));
    lv_obj_set_height(s_toolbar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_toolbar, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_radius(s_toolbar, 8, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_toolbar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_toolbar, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_toolbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_toolbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_toolbar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_toolbar, LV_OBJ_FLAG_HIDDEN);
    tool(s_toolbar, T(T_ALL), sel_all_cb);
    tool(s_toolbar, T(T_COPY), copy_cb);
    tool(s_toolbar, T(T_CUT), cut_cb);
    s_paste_btn = tool(s_toolbar, T(T_PASTE), paste_cb);
    tool(s_toolbar, T(T_DONE), end_selection);

    s_editor = lv_textarea_create(s_root);
    lv_obj_set_width(s_editor, LV_PCT(100));
    lv_obj_set_flex_grow(s_editor, 1);
    lv_textarea_set_one_line(s_editor, false);
    lv_textarea_set_cursor_click_pos(s_editor, true);
    lv_textarea_set_max_length(s_editor, NOTE_MAX - 1);
    lv_obj_set_style_bg_opa(s_editor, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_editor, 0, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_editor, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_add_event_cb(s_editor, editor_long_cb, LV_EVENT_LONG_PRESSED, NULL);
    os_input_bind_multiline(s_editor);

    static char body[NOTE_MAX];
    load_note(name, body, sizeof body);
    lv_textarea_set_text(s_editor, body);
}

/* --- list ------------------------------------------------------------- */

/* The delete the swipe reveals. It is a tap on a trash button, not the swipe
 * itself: os_swipe only offers, so a careless flick while scrolling no longer
 * loses a note. */
static void swipe_delete_cb(lv_event_t *ev)
{
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    if (i < 0 || i >= s_ecount) return;
    delete_note(s_entries[i].name);
    show_list();
}

static void open_cb(lv_event_t *ev)
{
    int i = (int)(intptr_t)lv_event_get_user_data(ev);
    if (i < 0 || i >= s_ecount) return;
    os_haptic_click();
    show_editor(s_entries[i].name);
}

static void build_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= s_ecount) return;
    const entry_t *e = &s_entries[index];

    lv_obj_t *row = os_swipe_row_create(parent, swipe_delete_cb, open_cb,
                                        (void *)(intptr_t)index);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 2, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    /* Centred on the MAIN axis, which in a column is the vertical one. The row
     * now has a 96 px floor under it (§2), so for a short note there is slack
     * where there used to be none, and title-plus-date sat at the top of it
     * with the space underneath. The four other swipe lists flow as ROWS, where
     * the same job is the CROSS argument — which is why this is set per caller
     * rather than once in os_swipe. */
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    /* §7's `body`, on the row so the title inherits and the date can step down
     * from it. A 96 px row with 16 px text in it is the defect this whole pass
     * is about: the cell was made bigger for a finger, the text was not. */
    lv_obj_set_style_text_font(row, &aether_font_26, LV_PART_MAIN);

    lv_obj_t *t = lv_label_create(row);
    lv_label_set_text(t, e->title[0] ? e->title : T(T_UNTITLED));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_set_style_text_color(t, lv_color_hex(e->title[0] ? 0xe6edf3 : 0x8a949e),
                                LV_PART_MAIN);

    char when[40];
    os_time_stamp(e->mtime, when, sizeof when);
    lv_obj_t *d = lv_label_create(row);
    lv_label_set_text(d, when);
    lv_obj_set_style_text_font(d, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(d, lv_color_hex(0x8a949e), LV_PART_MAIN);
}

static void new_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    ensure_dir();
    char name[64];
    snprintf(name, sizeof name, "%lld.txt", (long long)time(NULL));
    save_note(name, "");
    show_editor(name);
}

static void show_list(void)
{
    /* Any revealed row is about to be freed; drop the reference first. */
    os_swipe_close_open();
    lv_obj_clean(s_root);
    s_editor = s_toolbar = s_paste_btn = NULL;
    scan();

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

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, T(T_NAME));
    lv_obj_set_style_text_color(title, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    icon_btn(bar, LV_SYMBOL_PLUS, 0x4c8dff, new_cb);

    if (s_ecount == 0) {
        /* NULL hint on purpose: an empty notebook is empty because nobody has
         * written anything, and saying so would be filler. The parameter exists
         * so that is a decision somebody made — see os_empty.h. */
        os_empty(s_root, T(T_EMPTY), NULL);
        return;
    }

    s_list = os_list_create(s_root);
    os_list_set(s_list, s_ecount, build_row, NULL);
}

/* --- app -------------------------------------------------------------- */

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_open[0] = '\0';
    lv_obj_set_style_bg_color(root, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    show_list();
}

static void on_destroy(void)
{
    autosave();                       /* leaving the app is a save point too */
    free(s_entries);
    s_entries = NULL;
    s_ecount = 0;
    free(s_undo);
    s_undo = NULL;
    s_root = s_list = s_editor = s_toolbar = s_paste_btn = NULL;
    s_open[0] = '\0';
}

static const char *name(void) { return T(T_NAME); }

static const os_app_t APP = {
    .id = "notes",
    .name = name,
    .icon = AETHER_SYM_NOTES,
    .color = 0x7c5cff,
    .needs_sd = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_notes_register(void) { os_app_register(&APP); }
