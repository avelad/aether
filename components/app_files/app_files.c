/*
 * Files — browse the microSD (/sdcard) with plain POSIX (no LVGL FS driver).
 * Folders navigate in place (with an up button); tapping a file pushes a
 * detail view that previews text and can delete. This app owns its strings.
 */
#include "app_files.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "os_dirwalk.h"
#include "os_text.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_list.h"
#include "os_swipe.h"

#define ROOT_DIR   "/sdcard"
#define PATHBUF    256
#define TEXT_CAP   4096

#include "app_files_i18n_T.inc"


static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *files_name(void) { return T(T_FILES); }

static char       s_path[PATHBUF] = ROOT_DIR;  /* directory being listed */
static char       s_file[PATHBUF];             /* file open in the detail view */
static lv_obj_t  *s_list;
static lv_obj_t  *s_path_lbl;
static char       s_textbuf[TEXT_CAP + 8];
typedef struct {
    char name[OS_DIR_NAME_MAX];
    bool isdir;
    long size;
} entry_t;

static entry_t  *s_entries;      /* grown on demand; no fixed ceiling */
static int       s_ecount, s_ecap;

/* Append one entry, growing the array (large blocks land in PSRAM). */
static entry_t *entry_push(void)
{
    if (s_ecount == s_ecap) {
        int cap = s_ecap ? s_ecap * 2 : 64;
        entry_t *n = realloc(s_entries, (size_t)cap * sizeof(entry_t));
        if (!n) return NULL;
        s_entries = n;
        s_ecap = cap;
    }
    return &s_entries[s_ecount++];
}

static void populate_list(void);

#define IMG_CAP (4 * 1024 * 1024)
static uint8_t       *s_imgbuf;
static lv_image_dsc_t s_imgdsc;

static bool is_image(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 ||
           strcasecmp(dot, ".png") == 0;
}

/* Dimensions straight out of the header -- LVGL needs them before it will
 * decode, and reading them is cheaper than a decode we might throw away. */
static bool image_dims(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    if (n > 24 && d[0] == 0x89 && memcmp(d + 1, "PNG", 3) == 0) {
        *w = ((uint32_t)d[16] << 24) | ((uint32_t)d[17] << 16) |
             ((uint32_t)d[18] << 8) | d[19];
        *h = ((uint32_t)d[20] << 24) | ((uint32_t)d[21] << 16) |
             ((uint32_t)d[22] << 8) | d[23];
        return *w && *h;
    }
    if (n > 4 && d[0] == 0xFF && d[1] == 0xD8) {
        size_t i = 2;
        while (i + 9 < n) {
            if (d[i] != 0xFF) { i++; continue; }
            uint8_t m = d[i + 1];
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
            uint32_t seg = ((uint32_t)d[i + 2] << 8) | d[i + 3];
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                *h = ((uint32_t)d[i + 5] << 8) | d[i + 6];
                *w = ((uint32_t)d[i + 7] << 8) | d[i + 8];
                return *w && *h;
            }
            if (seg < 2) break;
            i += 2 + seg;
        }
    }
    return false;
}

/* --- helpers --- */


static bool looks_binary(const char *buf, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (buf[i] == '\0') return true;   /* a NUL byte → not text */
    return false;
}

/* --- file detail (pushed view) --- */

static void detail_destroy(void)
{
    free(s_imgbuf);
    s_imgbuf = NULL;
}

static void delete_cb(lv_event_t *e)
{
    (void)e;
    remove(s_file);
    /* The list underneath is refreshed by on_resume when the pop lands, not
     * from here. This used to call populate_list() itself — a workaround from
     * before os_core had the hook, and the only reason Files did not show the
     * stale-list bug the Alarms editor did. */
    os_view_pop();
}

/* Scale the preview to fit its stage, whenever the stage settles.
 *
 * `e` is NULL for the initial call, so the objects come from statics rather
 * than from the event -- the same handler serves both and cannot disagree
 * with itself. */
static lv_obj_t *s_img_obj, *s_img_stage;

static void fit_image_cb(lv_event_t *e)
{
    if (e != NULL) {
        s_img_stage = lv_event_get_target(e);
        s_img_obj = (lv_obj_t *)lv_event_get_user_data(e);
    }
    if (s_img_obj == NULL || s_img_stage == NULL) return;
    if (!lv_obj_is_in_widget_tree(s_img_obj) || !lv_obj_is_in_widget_tree(s_img_stage)) return;

    const int32_t vw = lv_obj_get_content_width(s_img_stage);
    const int32_t vh = lv_obj_get_content_height(s_img_stage);
    const uint32_t iw = s_imgdsc.header.w, ih = s_imgdsc.header.h;
    if (vw <= 0 || vh <= 0 || iw == 0 || ih == 0) return;

    uint32_t zx = (uint32_t)(256 * vw) / iw;
    uint32_t zy = (uint32_t)(256 * vh) / ih;
    uint32_t z = zx < zy ? zx : zy;
    if (z > 256) z = 256;                 /* never upscale past 1:1 */
    lv_image_set_scale(s_img_obj, z ? z : 1);
}

static void file_detail(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);

    struct stat st;
    long size = (stat(s_file, &st) == 0) ? (long)st.st_size : 0;
    char sz[32];
    os_dirwalk_size_text(size, sz, sizeof(sz));

    lv_obj_t *info = lv_label_create(root);
    lv_label_set_text_fmt(info, "%s: %s", T(T_SIZE), sz);
    lv_obj_set_style_text_color(info, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    /* An image gets shown, not called a binary file.
     *
     * "THE SAME PATH THE GALLERY USES" WAS THE HALF THAT MATTERED LEAST. The
     * Gallery reads the bytes in, yes -- and then DECODES a JPEG to RGB565
     * before handing it over, because it always scales, and a scaled
     * LV_COLOR_FORMAT_RAW jpeg is the trap its own header warns about: LVGL's
     * TJPGD decoder works in areas, so the transform asks it for a strip, then
     * another, and re-decodes the whole file for each one. The refresh never
     * finishes, with the draw lock held.
     *
     * This preview kept the RAW descriptor and scaled it anyway. The simulator
     * hung on the Files sweep and a sampled stack pointed straight at
     * lv_draw_sw_transform re-entering the image decoder. On the device it is
     * the screen going dead.
     *
     * That header also notes "Music had the identical bug in its cover art".
     * Three now, so the rule is worth stating flatly: nothing hands LVGL an
     * encoded image it also scales. PNG stays encoded on purpose -- LODEPNG
     * decodes whole frames and has never had this problem. */
    if (is_image(s_file) && size > 0 && size <= IMG_CAP) {
        FILE *imf = fopen(s_file, "rb");
        if (imf) {
            free(s_imgbuf);
            s_imgbuf = malloc((size_t)size);
            size_t rd = s_imgbuf ? fread(s_imgbuf, 1, (size_t)size, imf) : 0;
            fclose(imf);
            uint32_t iw = 0, ih = 0;
            if (rd == (size_t)size && image_dims(s_imgbuf, rd, &iw, &ih)) {
                memset(&s_imgdsc, 0, sizeof(s_imgdsc));
                s_imgdsc.header.magic = LV_IMAGE_HEADER_MAGIC;
                s_imgdsc.header.w = (uint16_t)iw;
                s_imgdsc.header.h = (uint16_t)ih;
                s_imgdsc.data = s_imgbuf;
                s_imgdsc.data_size = rd;
                s_imgdsc.header.cf = LV_COLOR_FORMAT_RAW;

                if (s_imgbuf[0] == 0xFF && s_imgbuf[1] == 0xD8) {
                    uint8_t *px = NULL;
                    size_t   px_len = 0;
                    uint32_t dw = 0, dh = 0;
                    if (board_jpeg_decode_rgb565(s_imgbuf, rd, &px, &px_len,
                                                 &dw, &dh) && px) {
                        free(s_imgbuf);
                        s_imgbuf = px;
                        iw = dw;
                        ih = dh;
                        s_imgdsc.header.cf = LV_COLOR_FORMAT_RGB565;
                        s_imgdsc.header.w = (uint16_t)dw;
                        s_imgdsc.header.h = (uint16_t)dh;
                        s_imgdsc.header.stride = (uint32_t)dw * 2;
                        s_imgdsc.data = s_imgbuf;
                        s_imgdsc.data_size = (uint32_t)px_len;
                    } else {
                        /* Undecodable: show the file as a file rather than
                         * scaling something that would hang the screen. */
                        free(s_imgbuf);
                        s_imgbuf = NULL;
                        goto not_an_image;
                    }
                }

                lv_obj_t *stage = lv_obj_create(root);
                lv_obj_set_width(stage, LV_PCT(100));
                lv_obj_set_flex_grow(stage, 1);
                lv_obj_set_style_bg_color(stage, lv_color_hex(0x0b0e12), LV_PART_MAIN);
                lv_obj_set_style_border_width(stage, 0, LV_PART_MAIN);
                lv_obj_set_style_radius(stage, 12, LV_PART_MAIN);
                lv_obj_set_scrollable(stage, false);

                lv_obj_t *img = lv_image_create(stage);
                lv_image_set_src(img, &s_imgdsc);
                lv_obj_center(img);
                /* FITTED WHENEVER THE STAGE CHANGES, not once while it is
                 * still settling. The stage takes its height from flex_grow,
                 * so measuring it here reads whatever it happens to be before
                 * the labels above have claimed theirs -- and a `min` fit
                 * computed against a too-tall stage produces an image taller
                 * than the box it is in. The sweep saw it as 45 px of picture
                 * below the fold, sideways, with nothing able to scroll to it.
                 *
                 * A rotation is the same problem arriving later, so this is a
                 * handler rather than a second measurement. */
                s_img_stage = stage;
                s_img_obj = img;
                lv_obj_add_event_cb(stage, fit_image_cb, LV_EVENT_SIZE_CHANGED, img);
                lv_obj_update_layout(stage);
                fit_image_cb(NULL);               /* and once for the first draw */
                goto actions;
            }
not_an_image:
            free(s_imgbuf);
            s_imgbuf = NULL;
        }
    }

    /* Preview: read a chunk; show as text unless it looks binary. */
    lv_obj_t *card = lv_obj_create(root);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 12, LV_PART_MAIN);

    lv_obj_t *body = lv_label_create(card);
    lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(body, LV_PCT(100));

    FILE *f = fopen(s_file, "rb");
    size_t got = 0;
    if (f) { got = fread(s_textbuf, 1, TEXT_CAP, f); fclose(f); }
    if (!f || looks_binary(s_textbuf, got)) {
        lv_label_set_text(body, T(T_BINARY));
        lv_obj_set_style_text_color(body, lv_color_hex(0x7d8590), LV_PART_MAIN);
    } else {
        bool truncated = (size > TEXT_CAP);
        if (truncated) {
            strcpy(&s_textbuf[got], "\n");
            strcat(&s_textbuf[got], T(T_TRUNC));
        } else {
            s_textbuf[got] = '\0';
        }
        lv_label_set_text(body, s_textbuf);
        lv_obj_set_style_text_color(body, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }

actions:
    ;
    lv_obj_t *del = lv_button_create(root);
    lv_obj_set_width(del, LV_PCT(100));
    lv_obj_set_style_bg_color(del, lv_color_hex(0x8e2a2a), LV_PART_MAIN);
    lv_obj_set_style_radius(del, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(del, delete_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dl = lv_label_create(del);
    lv_label_set_text_fmt(dl, "%s  %s", LV_SYMBOL_TRASH, T(T_DELETE));
    lv_obj_center(dl);
}

/* --- folder listing --- */

static bool s_unreadable;

static void update_header(void)
{
    if (!s_path_lbl) return;
    if (s_unreadable) {
        lv_label_set_text_fmt(s_path_lbl, "%s\n%s", s_path, T(T_UNREADABLE));
        lv_obj_set_style_text_color(s_path_lbl, lv_color_hex(0xe3902b), LV_PART_MAIN);
    } else {
        lv_label_set_text(s_path_lbl, s_path);
        lv_obj_set_style_text_color(s_path_lbl, lv_color_hex(0x7d8590), LV_PART_MAIN);
    }
}

static void take_entry(const os_dir_entry_t *de, void *user)
{
    (void)user;
    entry_t *en = entry_push();
    if (!en) return;
    strlcpy(en->name, de->name, sizeof(en->name));
    en->isdir = de->isdir;
    en->size = de->size;
}

/* A FOLDER THAT WILL NOT OPEN IS NOT AN EMPTY FOLDER, and the return value
 * that says which was being thrown away -- os_dirwalk documents the difference
 * precisely because the two want different screens.
 *
 * It is not hypothetical. FatFs refuses any path containing 0x7F:
 *
 *     if (wc < 0x80 && strchr("*:<>|\"\?\x7F", (int)wc)) return FR_INVALID_NAME;
 *
 * and a card written elsewhere can hold exactly that -- one in testing had an
 * accent replaced by DEL in two folder names. readdir() lists them happily and
 * opendir() then refuses them, so the folders appeared, opened, and were
 * empty, with nothing anywhere saying why. */
static void scan_dir(void)
{
    s_ecount = 0;
    s_unreadable = false;
    if (!board_sd_mounted()) return;
    /* The walk is os_dirwalk's; what to keep is ours. Files keeps everything,
     * which is the whole difference between this app and the other two. */
    s_unreadable = (os_dirwalk(s_path, take_entry, NULL) < 0);
}

static void entry_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;

    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_ecount) return;
    char full[PATHBUF * 2];
    snprintf(full, sizeof(full), "%s/%s", s_path, s_entries[i].name);

    if (s_entries[i].isdir) {
        strlcpy(s_path, full, sizeof(s_path));
        populate_list();
        update_header();
    } else {
        strlcpy(s_file, full, sizeof(s_file));
        static os_view_t v;
        v.on_create = file_detail;
        v.on_destroy = detail_destroy;   /* frees the preview buffer */
        os_view_push(&v);
    }
}

/* The trash the swipe reveals. Only ever reached on a file row. */
static void swipe_delete_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_ecount || s_entries[i].isdir) return;
    char full[PATHBUF * 2];
    snprintf(full, sizeof(full), "%s/%s", s_path, s_entries[i].name);
    remove(full);
    populate_list();
}

static void build_row(lv_obj_t *parent, int i, void *user)
{
    (void)user;
    const entry_t *en = &s_entries[i];

    /* Files swipe aside to reveal a trash; FOLDERS DELIBERATELY DO NOT.
     * Deleting a folder deletes everything inside it, and a gesture is the wrong
     * shape for a decision that size — that one stays in the detail view, behind
     * a full-width red button you have to go and find. */
    lv_obj_t *row;
    if (en->isdir) {
        row = lv_obj_create(parent);
        lv_obj_set_width(row, LV_PCT(100));
        /* §2's floor. Folder rows do not go through os_swipe (deleting a folder
         * is not a gesture), so they need it stated here. */
        lv_obj_set_height(row, OS_ROW_MIN);   /* §2's floor -- a HEIGHT, see os_metrics.h */
        lv_obj_set_clickable(row, true);
        lv_obj_add_event_cb(row, entry_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    } else {
        row = os_swipe_row_create(parent, swipe_delete_cb, entry_cb,
                                  (void *)(intptr_t)i);
    }
    lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);   /* §6 */
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);
    /* §7's `body`, on the ROW so the folder glyph grows with the name. A 16 px
     * label in a 96 px cell reads as a mistake: the cell was made bigger for a
     * finger and the text stayed the size it was for a smaller one. */
    lv_obj_set_style_text_font(row, &aether_font_26, LV_PART_MAIN);

    lv_obj_t *ic = lv_label_create(row);
    lv_label_set_text(ic, en->isdir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE);
    lv_obj_set_style_text_color(ic, lv_color_hex(en->isdir ? 0x4c8dff : 0x8b98a5),
                                LV_PART_MAIN);

    lv_obj_t *nm = lv_label_create(row);
    /* COMPOSED HERE, NOT WHEN IT WAS STORED. The name is what opens the
     * file and must stay byte-exact; this is the only place it becomes
     * something a person reads. Doing it at draw time also keeps a list of
     * hundreds of entries from carrying a second copy of every name. */
    char label[OS_DIR_NAME_MAX];
    os_text_label(en->name, label, sizeof label);
    lv_label_set_text(nm, label);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(nm, 1);
    lv_obj_set_style_text_color(nm, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *tr = lv_label_create(row);
    if (en->isdir) {
        lv_label_set_text(tr, LV_SYMBOL_RIGHT);
    } else {
        char sz[32];
        os_dirwalk_size_text(en->size, sz, sizeof(sz));
        lv_label_set_text(tr, sz);
    }
    lv_obj_set_style_text_font(tr, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(tr, lv_color_hex(0x7d8590), LV_PART_MAIN);
}

static void populate_list(void)
{
    os_swipe_close_open();
    if (!s_list) return;
    scan_dir();
    os_list_set(s_list, s_ecount, build_row, NULL);
    update_header();
}


/* Back means "up one folder" while there is one to go up to.
 *
 * The rail's Back used to close the app outright, because folder navigation
 * never leaves view depth 1 -- so walking three folders in and pressing the
 * only obvious control threw the whole position away. The dedicated up button
 * beside the path existed to work around exactly that, and is gone with it.
 *
 * At the root there is nothing above, so this returns false and Back does what
 * it always did. */
static bool on_back(void)
{
    if (strcmp(s_path, ROOT_DIR) == 0) return false;
    char *slash = strrchr(s_path, '/');
    if (slash && slash != s_path) *slash = '\0';
    if (strlen(s_path) < strlen(ROOT_DIR)) strcpy(s_path, ROOT_DIR);
    populate_list();
    update_header();
    return true;
}

static void on_create(lv_obj_t *root)
{
    strlcpy(s_path, ROOT_DIR, sizeof(s_path));

    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);

    /* header: up button + current path */
    lv_obj_t *hdr = lv_obj_create(root);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(hdr, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(hdr, false);


    s_path_lbl = lv_label_create(hdr);
    lv_label_set_long_mode(s_path_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(s_path_lbl, 1);
    lv_obj_set_style_text_color(s_path_lbl, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    s_list = os_list_create(root);
    os_list_set_virtual(s_list, OS_ROW_MIN);

    populate_list();
    update_header();
}

static void on_destroy(void)
{
    s_list = NULL;
    free(s_entries);
    s_entries = NULL;
    s_ecount = s_ecap = 0;
}

/* Back from the file detail: whatever it did — deleting, most obviously — the
 * folder listing has to catch up. */
static void on_resume(void)
{
    populate_list();
}

static const os_app_t FILES_APP = {
    .id = "files",
    .name = files_name,
    .icon = AETHER_SYM_FILES,
    .color = 0x2f9e44,
    .needs_sd = true,
    .on_create = on_create,
    .on_back = on_back,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};

void app_files_register(void) { os_app_register(&FILES_APP); }
