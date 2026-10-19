/*
 * Updates — the firmware of both chips, from the microSD card.
 *
 * This is the face; os_update is the part that keeps working when nobody is
 * looking at it. Everything slow -- the co-processor question, the hash, the
 * write -- happens on os_update's worker, and this screen only renders what it
 * publishes, on a timer.
 *
 * WHAT THE SCREEN SAYS, in order: what is installed (the system and the
 * co-processor, and whether the two are the pair the system was built with),
 * where updates come from (the card now, the Internet later -- shown, not
 * offered), and what the card holds. Every file on it is named by what its own
 * header says it is, never by its name, and a file that cannot be installed
 * says so in one generic sentence: which board it WAS for is not the person's
 * problem.
 *
 * Portrait is one column. Sideways it is two -- what is installed on the left,
 * what is on the card on the right -- and it is rebuilt on rotation, because no
 * amount of flex turns one into the other (APP-PATTERN §5).
 */
#include "app_updates.h"

#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_attr.h"
#include "fw_image.h"
#include "lvgl.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_time.h"
#include "os_update.h"

#include "app_updates_i18n_A.inc"

static const char *T(int id)
{
    const char *s = A_STR[os_i18n_lang()][id];
    return s ? s : A_STR[OS_LANG_EN][id];
}
static const char *app_name(void) { return T(A_NAME); }

/* The palette every other screen uses (UI-DESIGN; the mockup matched it). */
#define C_TEXT   0xe6edf3
#define C_MUTED  0x7d8590
#define C_DIM    0x6e7681
#define C_CARD   0x161b22
#define C_LINE   0x21262d
#define C_ACCENT 0x1f6feb
#define C_LINK   0x58a6ff
#define C_GREEN  0x3fb950
#define C_AMBER  0xe3902b
#define C_RED    0xe5484d

#define MAX_FILES 12

static EXT_RAM_BSS_ATTR os_update_file_t s_files[MAX_FILES];
static int  s_nfiles;
static bool s_sd;

static lv_obj_t   *s_root;
static lv_timer_t *s_tick;
static bool        s_wide;

/* The installed card's co-processor line, rewritten by the tick. */
static lv_obj_t *s_cp_val, *s_cp_cap, *s_cp_dot;

/* The confirmation's state. */
static int       s_pick = -1;
static lv_obj_t *s_keep_sw;

/* What the last install left behind, said once at the top of the card list. */
static bool     s_installing;
static char     s_result[128];
static uint32_t s_result_colour;

static bool s_probed;

static void build(void);

/* --- small builders ------------------------------------------------------- */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    /* A bare lv_obj is clickable, and a clickable child keeps the press to
     * itself: the file rows' text columns ate every tap meant for the row.
     * The one container that should respond says so itself. */
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *str, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, str);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

/* A label that takes the rest of a row and wraps inside it. */
static lv_obj_t *wrap(lv_obj_t *parent, const char *str, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, str, font, colour);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    return l;
}

static lv_obj_t *column(lv_obj_t *parent, int32_t gap)
{
    lv_obj_t *c = plain(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, gap, LV_PART_MAIN);
    return c;
}

static lv_obj_t *section(lv_obj_t *parent, const char *str)
{
    lv_obj_t *l = text(parent, str, &aether_font_20, C_MUTED);
    lv_obj_set_style_text_letter_space(l, 1, LV_PART_MAIN);
    lv_obj_set_style_margin_top(l, 8, LV_PART_MAIN);
    return l;
}

static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = column(parent, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(c, 8, LV_PART_MAIN);
    return c;
}

static void divider(lv_obj_t *parent)
{
    lv_obj_t *d = plain(parent);
    lv_obj_set_size(d, LV_PCT(100), 1);
    lv_obj_set_style_bg_color(d, lv_color_hex(C_LINE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, LV_PART_MAIN);
}

/* Name on the left, value on the right, a caption under both. Returns the
 * caption's row so a dot can go in front of it. */
static lv_obj_t *pair(lv_obj_t *parent, const char *name, const char *value,
                      lv_obj_t **value_out, lv_obj_t **caption_out)
{
    lv_obj_t *row = column(parent, 6);
    lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);
    lv_obj_t *top = plain(row);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 16, LV_PART_MAIN);
    text(top, name, &aether_font_26, C_TEXT);
    lv_obj_t *v = text(top, value, &aether_font_26, C_TEXT);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_width(v, LV_PCT(55), LV_PART_MAIN);
    if (value_out) *value_out = v;

    lv_obj_t *cap_row = plain(row);
    lv_obj_set_size(cap_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(cap_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cap_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cap_row, 10, LV_PART_MAIN);
    lv_obj_t *cap = text(cap_row, "", &aether_font_20, C_MUTED);
    lv_label_set_long_mode(cap, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_flex_grow(cap, 1);
    if (caption_out) *caption_out = cap;
    return cap_row;
}

static lv_obj_t *pill(lv_obj_t *parent, const char *str, uint32_t bg, uint32_t fg)
{
    lv_obj_t *p = plain(parent);
    lv_obj_set_size(p, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(p, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(p, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(p, 4, LV_PART_MAIN);
    text(p, str, &aether_font_20, fg);
    return p;
}

/* "Sep 28 2026" (the compiler's __DATE__) in the reader's own words. */
static void human_date(const char *date, const char *time, char *out, size_t cap)
{
    const int64_t st = fw_image_build_stamp(date, time);
    if (st == 0) { snprintf(out, cap, "%s", date); return; }
    const int day = (int)(st / 1000000 % 100);
    const int mon = (int)(st / 100000000 % 100);
    const int year = (int)(st / 10000000000LL);
    snprintf(out, cap, "%d %s %d", day, os_time_month_abbr(mon), year);
}

/* --- the installed card ---------------------------------------------------- */

static void cp_render(void)
{
    if (!s_cp_val) return;
    os_update_coproc_t cp;
    os_update_coproc(&cp);
    os_update_running_t run;
    os_update_running(&run);
    const char *chip = os_update_chip_name(run.host.coproc_chip);

    char line[128];
    uint32_t dot = C_MUTED;
    switch (cp.state) {
    case OS_UPD_CP_READY:
        lv_label_set_text(s_cp_val, cp.version);
        if (cp.pinned) {
            snprintf(line, sizeof line, "%s  \xC2\xB7  %s", chip, T(A_CP_PINNED));
            dot = C_AMBER;
        } else if (cp.matches_carried || !cp.sha_known) {
            /* A co-processor too old to report its hash is one the boot sync
             * already compared by version -- saying "different" would be a
             * guess. */
            snprintf(line, sizeof line, "%s  \xC2\xB7  %s", chip, T(A_CP_CARRIED));
            dot = 0x2f9e44;
        } else {
            snprintf(line, sizeof line, "%s  \xC2\xB7  %s", chip, T(A_CP_DIFFERENT));
            dot = C_AMBER;
        }
        break;
    case OS_UPD_CP_FOREIGN:
        /* Nothing on the card can fix this one: the P4 cannot reach the C6's
         * boot strap, so it is said in red rather than offered as an install. */
        lv_label_set_text(s_cp_val, "-");
        snprintf(line, sizeof line, "%s  \xC2\xB7  %s", chip, T(A_CP_FOREIGN));
        dot = C_RED;
        break;
    case OS_UPD_CP_ABSENT:
        lv_label_set_text(s_cp_val, "-");
        snprintf(line, sizeof line, "%s  \xC2\xB7  %s", chip, T(A_CP_ABSENT));
        dot = C_RED;
        break;
    default:
        lv_label_set_text(s_cp_val, "");
        snprintf(line, sizeof line, "%s  \xC2\xB7  %s", chip, T(A_CP_CONNECTING));
        break;
    }
    lv_label_set_text(s_cp_cap, line);
    lv_obj_set_style_bg_color(s_cp_dot, lv_color_hex(dot), LV_PART_MAIN);
}

static void build_installed(lv_obj_t *col)
{
    section(col, T(A_INSTALLED));
    lv_obj_t *c = card(col);

    os_update_running_t run;
    os_update_running(&run);
    lv_obj_t *cap;
    pair(c, T(A_SYSTEM), run.info.version, NULL, &cap);
    char when[32], line[128];
    human_date(run.info.date, run.info.time, when, sizeof when);
    const char *b = fw_board_name(run.info.has_desc ? run.info.desc.board : run.host.board);
    snprintf(line, sizeof line, "T-Display-P4 %s  \xC2\xB7  %s  \xC2\xB7  %s",
             b ? b : "", run.slot, when);
    lv_label_set_text(cap, line);

    divider(c);

    lv_obj_t *cap_row = pair(c, T(A_COPROC), "", &s_cp_val, &s_cp_cap);
    s_cp_dot = plain(cap_row);
    lv_obj_set_size(s_cp_dot, 14, 14);
    lv_obj_set_style_radius(s_cp_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cp_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_move_to_index(s_cp_dot, 0);
    cp_render();
}

/* Where updates come from. The Internet half is drawn and not offered: saying
 * it exists and is not here yet is more honest than leaving a gap. */
static void build_source(lv_obj_t *col)
{
    section(col, T(A_SOURCE));
    lv_obj_t *seg = plain(col);
    lv_obj_set_size(seg, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(seg, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(seg, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(seg, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(seg, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(seg, LV_FLEX_FLOW_ROW);

    lv_obj_t *sd = plain(seg);
    lv_obj_set_height(sd, LV_PCT(100));
    lv_obj_set_flex_grow(sd, 1);
    lv_obj_set_style_bg_color(sd, lv_color_hex(C_ACCENT), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sd, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(sd, 12, LV_PART_MAIN);
    lv_obj_center(text(sd, T(A_SD), &aether_font_26, 0xffffff));

    lv_obj_t *net = plain(seg);
    lv_obj_set_height(net, LV_PCT(100));
    lv_obj_set_flex_grow(net, 1);
    lv_obj_set_flex_flow(net, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(net, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    text(net, T(A_INTERNET), &aether_font_26, C_DIM);
    text(net, T(A_SOON), &aether_font_20, C_DIM);
}

/* --- the confirmation ----------------------------------------------------- */

static void cancel_cb(lv_event_t *e) { (void)e; os_modal_close(); s_pick = -1; }

static void install_cb(lv_event_t *e)
{
    (void)e;
    if (s_pick < 0 || s_pick >= s_nfiles) return;
    const bool keep = s_keep_sw && lv_obj_has_state(s_keep_sw, LV_STATE_CHECKED);
    const os_update_err_t err = os_update_install(&s_files[s_pick], keep);
    os_modal_close();
    s_keep_sw = NULL;
    if (err == OS_UPD_OK) {
        s_installing = true;
        s_result[0] = '\0';
        return;
    }
    static const int kErr[] = {
        [OS_UPD_E_POWER] = A_E_POWER, [OS_UPD_E_INCOMPATIBLE] = A_INCOMPATIBLE,
        [OS_UPD_E_READ] = A_E_READ, [OS_UPD_E_CORRUPT] = A_E_CORRUPT,
        [OS_UPD_E_WRITE] = A_E_WRITE, [OS_UPD_E_LINK] = A_E_LINK, [OS_UPD_E_BUSY] = A_E_BUSY,
    };
    snprintf(s_result, sizeof s_result, "%s", T(kErr[err]));
    s_result_colour = C_RED;
    build();
}

static void check_line(lv_obj_t *parent, const char *sym, uint32_t colour, const char *str)
{
    lv_obj_t *row = plain(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    /* A fixed column for the mark: ✕ is narrower than ✓, and the sentences
     * beside them must start on one line. */
    lv_obj_t *mark = text(row, sym, &aether_font_26, colour);
    lv_obj_set_width(mark, 32);
    lv_obj_t *l = text(row, str, &aether_font_26, C_TEXT);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_flex_grow(l, 1);
}

static void confirm(int idx)
{
    const os_update_file_t *f = &s_files[idx];
    const bool sys = f->info.kind == FW_KIND_SYSTEM;
    s_pick = idx;

    lv_obj_t *c = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(c, 16, LV_PART_MAIN);

    char buf[160];
    snprintf(buf, sizeof buf, T(sys ? A_ASK_SYS : A_ASK_CP), f->info.version);
    wrap(c, buf, &aether_font_32, C_TEXT);

    os_update_running_t run;
    os_update_running(&run);
    if (sys) {
        char when[32], now[96];
        human_date(run.info.date, run.info.time, when, sizeof when);
        snprintf(now, sizeof now, "%s  \xC2\xB7  %s", run.info.version, when);
        snprintf(buf, sizeof buf, T(A_NOW), now);
    } else {
        os_update_coproc_t cp;
        os_update_coproc(&cp);
        snprintf(buf, sizeof buf, T(A_NOW), cp.state == OS_UPD_CP_READY ? cp.version : "-");
    }
    wrap(c, buf, &aether_font_20, C_MUTED);

    lv_obj_t *checks = column(c, 12);
    check_line(checks, LV_SYMBOL_OK, C_GREEN, T(A_COMPAT));

    os_update_power_t pw;
    os_update_power(&pw);
    if (pw.external) {
        check_line(checks, LV_SYMBOL_OK, C_GREEN, T(A_BAT_EXT));
    } else if (pw.percent < 0) {
        check_line(checks, LV_SYMBOL_OK, C_GREEN, T(A_BAT_UNKNOWN));
    } else {
        snprintf(buf, sizeof buf, T(pw.ok ? A_BAT_OK : A_BAT_LOW), pw.percent);
        check_line(checks, pw.ok ? LV_SYMBOL_OK : LV_SYMBOL_CLOSE, pw.ok ? C_GREEN : C_RED, buf);
    }
    if (sys && f->info.has_desc && f->info.desc.coproc_chip != FW_CHIP_NONE) {
        snprintf(buf, sizeof buf, T(A_CARRIES), os_update_chip_name(f->info.desc.coproc_chip),
                 f->info.desc.coproc_version);
        check_line(checks, LV_SYMBOL_OK, C_GREEN, buf);
    }
    if (f->age == OS_UPD_AGE_OLDER)
        check_line(checks, LV_SYMBOL_WARNING, C_AMBER, T(A_OLDER_WARN));

    s_keep_sw = NULL;
    if (sys) {
        lv_obj_t *row = plain(c);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
        lv_obj_t *words = column(row, 4);
        lv_obj_set_width(words, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(words, 1);
        wrap(words, T(A_KEEP), &aether_font_26, C_TEXT);
        wrap(words, T(A_KEEP_NOTE), &aether_font_20, C_MUTED);
        s_keep_sw = lv_switch_create(row);
        lv_obj_set_size(s_keep_sw, 88, 48);
    }

    if (sys) {
        char note[256];
        snprintf(note, sizeof note, T(A_NOTE_TWO), run.info.version);
        wrap(c, note, &aether_font_20, C_MUTED);
        /* The same sentence for "system only" would promise a second step
         * that will not happen; the switch swaps it. */
    } else {
        wrap(c, T(A_NOTE_CP), &aether_font_20, C_MUTED);
    }
    wrap(c, T(A_CHECK_NOTE), &aether_font_20, C_MUTED);

    lv_obj_t *go = lv_button_create(c);
    lv_obj_set_size(go, LV_PCT(100), OS_TOUCH_COMFY);
    lv_obj_set_style_radius(go, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(go, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(go, lv_color_hex(pw.ok ? C_ACCENT : C_LINE), LV_PART_MAIN);
    lv_obj_center(text(go, T(sys ? A_GO_SYS : A_GO_CP), &aether_font_26,
                       pw.ok ? 0xffffff : C_DIM));
    /* Stays and says no rather than vanishing (the battery line above says
     * why); tapping it with too little battery does nothing. */
    if (pw.ok) lv_obj_add_event_cb(go, install_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *no = lv_button_create(c);
    lv_obj_set_size(no, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_opa(no, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(no, 0, LV_PART_MAIN);
    lv_obj_center(text(no, T(A_CANCEL), &aether_font_26, C_LINK));
    lv_obj_add_event_cb(no, cancel_cb, LV_EVENT_CLICKED, NULL);
}

static void keep_note_cb(lv_event_t *e);

static void row_cb(lv_event_t *e)
{
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_nfiles || !s_files[idx].compatible) return;
    if (os_update_busy()) {
        snprintf(s_result, sizeof s_result, "%s", T(A_E_BUSY));
        s_result_colour = C_AMBER;
        build();
        return;
    }
    confirm(idx);
    if (s_keep_sw) lv_obj_add_event_cb(s_keep_sw, keep_note_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* The note under the switch changes with it: two steps, or one. */
static void keep_note_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    lv_obj_t *c = lv_obj_get_parent(lv_obj_get_parent(sw));
    /* The note is the first wrapped caption after the switch's row. */
    const int32_t at = lv_obj_get_index(lv_obj_get_parent(sw)) + 1;
    lv_obj_t *note = lv_obj_get_child(c, at);
    if (!note) return;
    os_update_running_t run;
    os_update_running(&run);
    char buf[256];
    snprintf(buf, sizeof buf,
             T(lv_obj_has_state(sw, LV_STATE_CHECKED) ? A_NOTE_ONE : A_NOTE_TWO),
             run.info.version);
    lv_label_set_text(note, buf);
}

/* --- the card's contents -------------------------------------------------- */

static void build_file(lv_obj_t *c, int idx)
{
    const os_update_file_t *f = &s_files[idx];
    lv_obj_t *row = plain(c);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);

    lv_obj_t *words = column(row, 6);
    lv_obj_set_width(words, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(words, 1);

    char title[80];
    if (f->info.kind == FW_KIND_SYSTEM)      snprintf(title, sizeof title, "Aether %s", f->info.version);
    else if (f->info.kind == FW_KIND_COPROC) snprintf(title, sizeof title, T(A_COPROC_ROW), f->info.version);
    else                                     snprintf(title, sizeof title, "%s", f->name);
    lv_obj_t *t = wrap(words, title, &aether_font_26, f->compatible ? C_TEXT : C_DIM);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);

    char size[24], cap[160];
    os_update_fmt_size(f->size, size, sizeof size);
    const char *age = f->age == OS_UPD_AGE_NEWER ? T(A_NEWER)
                    : f->age == OS_UPD_AGE_OLDER ? T(A_OLDER)
                    : f->age == OS_UPD_AGE_SAME  ? T(A_SAME) : NULL;
    if (age && f->compatible)
        snprintf(cap, sizeof cap, "%s  \xC2\xB7  %s  \xC2\xB7  %s", f->name, size, age);
    else
        snprintf(cap, sizeof cap, "%s  \xC2\xB7  %s", f->name, size);
    wrap(words, cap, &aether_font_20, C_MUTED);

    if (!f->compatible) {
        wrap(words, T(A_INCOMPATIBLE), &aether_font_20, C_RED);
        return;
    }
    if (f->info.kind == FW_KIND_SYSTEM) pill(words, T(A_KIND_COMBINED), 0x0d2a4d, C_LINK);
    else                                pill(words, T(A_KIND_COPROC), 0x2b2412, C_AMBER);

    text(row, LV_SYMBOL_RIGHT, &aether_font_26, C_MUTED);
    lv_obj_set_clickable(row, true);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x1c2330), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
}

static void build_card_list(lv_obj_t *col)
{
    section(col, T(A_ON_CARD));
    if (s_result[0]) wrap(col, s_result, &aether_font_20, s_result_colour);

    lv_obj_t *c = card(col);
    if (!s_sd || s_nfiles == 0) {
        lv_obj_t *box = column(c, 8);
        lv_obj_set_style_pad_ver(box, 24, LV_PART_MAIN);
        wrap(box, T(s_sd ? A_EMPTY : A_NO_CARD), &aether_font_26, C_TEXT);
        if (s_sd) wrap(box, T(A_EMPTY_HINT), &aether_font_20, C_MUTED);
        return;
    }
    for (int i = 0; i < s_nfiles; i++) {
        if (i) divider(c);
        build_file(c, i);
    }
}

/* --- the screen -------------------------------------------------------------- */

static void rescan(void)
{
    s_sd = board_sd_mounted();
    s_nfiles = s_sd ? os_update_scan(s_files, MAX_FILES) : 0;
}

static void build(void)
{
    if (!s_root) return;
    lv_obj_clean(s_root);
    s_cp_val = s_cp_cap = s_cp_dot = NULL;

    s_wide = lv_display_get_horizontal_resolution(NULL) >
             lv_display_get_vertical_resolution(NULL);
    lv_obj_set_style_pad_hor(s_root, 32, LV_PART_MAIN);   /* §6: the screen margin */
    lv_obj_set_style_pad_ver(s_root, 16, LV_PART_MAIN);

    if (s_wide) {
        lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_column(s_root, 32, LV_PART_MAIN);
        lv_obj_t *left = column(s_root, 16);
        lv_obj_set_width(left, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(left, 1);
        lv_obj_t *right = column(s_root, 16);
        lv_obj_set_width(right, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(right, 1);
        build_installed(left);
        build_source(left);
        wrap(left, T(A_FOOT), &aether_font_20, C_MUTED);
        build_card_list(right);
    } else {
        lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(s_root, 16, LV_PART_MAIN);
        build_installed(s_root);
        build_source(s_root);
        build_card_list(s_root);
        wrap(s_root, T(A_FOOT), &aether_font_20, C_MUTED);
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    /* Ask the co-processor once, as soon as the worker is free -- at boot the
     * sync may still hold it. */
    if (!s_probed && !os_update_busy()) s_probed = os_update_probe();
    cp_render();

    if (s_installing && !os_update_busy()) {
        s_installing = false;
        os_update_status_t st;
        os_update_status(&st);
        if (st.phase == OS_UPD_DONE && st.op == OS_UPD_OP_COPROC) {
            os_update_coproc_t cp;
            os_update_coproc(&cp);
            snprintf(s_result, sizeof s_result, T(A_DONE_CP), cp.version);
            s_result_colour = C_GREEN;
        } else if (st.phase == OS_UPD_FAILED) {
            static const int kErr[] = {
                [OS_UPD_OK] = A_E_WRITE, [OS_UPD_E_POWER] = A_E_POWER,
                [OS_UPD_E_INCOMPATIBLE] = A_INCOMPATIBLE, [OS_UPD_E_READ] = A_E_READ,
                [OS_UPD_E_CORRUPT] = A_E_CORRUPT, [OS_UPD_E_WRITE] = A_E_WRITE,
                [OS_UPD_E_LINK] = A_E_LINK, [OS_UPD_E_BUSY] = A_E_BUSY,
            };
            snprintf(s_result, sizeof s_result, "%s", T(kErr[st.err]));
            s_result_colour = C_RED;
        }
        rescan();
        build();
        return;
    }
    if (board_sd_mounted() != s_sd && !os_modal_is_open()) { rescan(); build(); }
}

static void on_resize(lv_event_t *e)
{
    (void)e;
    const bool wide = lv_display_get_horizontal_resolution(NULL) >
                      lv_display_get_vertical_resolution(NULL);
    if (wide != s_wide) build();
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_probed = false;
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    rescan();
    build();
    s_tick = lv_timer_create(tick_cb, 500, NULL);
    tick_cb(NULL);
}

static void on_destroy(void)
{
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    if (os_modal_is_open() && s_pick >= 0) os_modal_close();
    s_pick = -1;
    s_keep_sw = NULL;
    s_root = NULL;
    s_cp_val = s_cp_cap = s_cp_dot = NULL;
    s_result[0] = '\0';
    s_installing = false;
    /* Gives the co-processor link back now, or when an install that outlives
     * this screen ends. */
    os_update_release();
}

static const os_app_t UPDATES_APP = {
    .id         = "updates",
    .name       = app_name,
    .icon       = AETHER_SYM_UPDATE,
    .color      = 0x2f9e44,
    .on_create  = on_create,
    .on_destroy = on_destroy,
};

void app_updates_register(void) { os_app_register(&UPDATES_APP); }
