/*
 * app_nfc — read NFC tags and keep them. Phase 1.
 *
 * The chip is on the keyboard expansion (see board_nfc.c), so the app is
 * `needs_keyboard` on V1/V2; AIR uses its onboard reader. Two modes, a segmented
 * control at the top the way the mockup shows: Read, and Saved.
 *
 *  - READ turns the field on and polls board_nfc_poll() on a timer. When a tag
 *    activates it shows what it is and, where the type allows, its memory. Save
 *    writes it to the store.
 *  - SAVED lists the store, one file per card on the microSD, and swipes a row
 *    aside to delete it (os_swipe: the swipe only offers, a second tap deletes).
 *
 * Writing and card emulation are later phases. The screen is built so they slot
 * in as a third and fourth segment without moving what is here.
 */
#include "app_nfc.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The Crypto1 read needs a few kilobytes of scratch (the dump, the key list,
 * the hex the result draws). It lives in PSRAM, not the .bss: a few kilobytes
 * of internal RAM was enough to starve the startup DMA-pool reservation and
 * hang the board's boot. On the host there is no PSRAM, so plain malloc. */
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "esp_heap_caps.h"
static void *nfc_big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(n);
}
#else
static void *nfc_big_alloc(size_t n) { return malloc(n); }
#endif

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "lvgl.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_power.h"
#include "os_swipe.h"
#include "esp_attr.h"

#define NFC_DIR   "/sdcard/nfc"
#define DUMP_MAX  1024        /* plenty for Phase 1's T2T / NFC-V / ST25TB */

/* --- string table: the enum and T_STR are both generated from the JSON. -- */
#include "app_nfc_i18n_T.inc"
static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

/* --- state --------------------------------------------------------------- */
typedef enum { MODE_READ, MODE_SAVED } nfc_mode_t;
static nfc_mode_t  s_mode;
static lv_obj_t   *s_root;
static lv_obj_t   *s_body;          /* everything below the segmented control */
static lv_timer_t *s_poll;
static bool        s_field;         /* the reader field is on */
static bool        s_wake;          /* the screen is held while it is */
static lv_obj_t   *s_save_btn;      /* confirms in place on save          */
static lv_timer_t *s_wr_timer;      /* polls the board's write progress    */
static lv_obj_t   *s_wr_lbl;
static lv_obj_t   *s_wr_bar;
static bool        s_ctx_saved;   /* acting on a saved card, not a read one */

/* --- MIFARE Classic dictionary read (Phase 3) ---------------------------- */
static lv_timer_t *s_mfc_timer;    /* polls the board's dictionary progress */
static lv_obj_t   *s_mfc_lbl;
static lv_obj_t   *s_mfc_bar;
#define MFC_DATA_SIZE 1024
static uint8_t    *s_mfc_data;                     /* the decrypted dump (PSRAM) */
static uint8_t     s_mfc_ka[16 * 6], s_mfc_kb[16 * 6];
static uint64_t    s_mfc_fa, s_mfc_fb;             /* per-sector found bitmaps */
static uint8_t     s_mfc_secs;


/* THE SCREEN STAYS ON THROUGHOUT THE READ TAB, like the Recorder while
 * recording: a reader that goes dark ten seconds after you open it, before you
 * have found the card to wave, is a reader you fight. Tied to the tab, NOT to
 * whether the RF field actually started -- the first version held the lock only
 * on a successful board_nfc_read_start(), so a chip that refused to start left
 * BOTH no read and a screen that kept sleeping, which is exactly the pair of
 * symptoms that were reported. Saved and a closed app release it. */
static void set_wake(bool on)
{
    if (on == s_wake) return;
    s_wake = on;
    if (on) os_power_wake_lock();
    else    os_power_wake_unlock();
}

static void field_on(void)
{
    if (!s_field) s_field = board_nfc_read_start();
}

static void field_off(void)
{
    if (s_field) { board_nfc_stop(); s_field = false; }
}

/* The most recent read, held so Save can write it and the detail can draw it. */
static board_nfc_tag_t s_tag;
static bool            s_have_tag;
EXT_RAM_BSS_ATTR static uint8_t         s_dump[DUMP_MAX];
static size_t          s_dump_len;

/* ---- the store: one file per card --------------------------------------- */

/* A saved card is a tiny binary: a header the app owns, then the raw dump. The
 * name is the UID, so re-saving the same card overwrites rather than piling up
 * duplicates. */
/* PACKED, because this is an on-disk format. Unpacked, the compiler aligns
 * dump_len to a 4-byte boundary and slips two pad bytes in ahead of it, so the
 * struct is 28 bytes with dump_len at offset 24 -- a layout no tool that did
 * not include this header could reproduce, and one an arch or ABI change could
 * shift under our feet. Packed, the bytes are exactly what is written here:
 * 26 bytes, dump_len at 22. Member reads of atqa/dump_len become byte-wise,
 * which every target we run on does correctly. */
typedef struct __attribute__((packed)) {
    char     magic[4];   /* "ANFC" */
    uint8_t  version;
    uint8_t  kind;
    uint8_t  type;
    uint8_t  uid_len;
    uint8_t  uid[10];
    uint16_t atqa;
    uint8_t  sak;
    uint8_t  _pad;
    uint32_t dump_len;
} card_hdr_t;

static void uid_hex(const uint8_t *uid, uint8_t len, char *out, size_t cap)
{
    size_t n = 0;
    for (uint8_t i = 0; i < len && n + 3 < cap; i++)
        n += (size_t)snprintf(out + n, cap - n, i ? ":%02X" : "%02X", uid[i]);
    if (len == 0 && cap) out[0] = '\0';
}

static const char *type_name(board_nfc_type_t t)
{
    switch (t) {
    case BOARD_NFC_T_ULTRALIGHT: return T(T_T_ULTRALIGHT);
    case BOARD_NFC_T_CLASSIC:    return T(T_T_CLASSIC);
    case BOARD_NFC_T_DESFIRE:    return T(T_T_DESFIRE);
    case BOARD_NFC_T_ISO15693:   return T(T_T_ISO15693);
    case BOARD_NFC_T_ST25TB:     return T(T_T_ST25TB);
    default:                     return T(T_T_UNKNOWN);
    }
}

static const char *kind_name(board_nfc_kind_t k)
{
    switch (k) {
    case BOARD_NFC_A:      return "NFC-A";
    case BOARD_NFC_B:      return "NFC-B";
    case BOARD_NFC_F:      return "NFC-F";
    case BOARD_NFC_V:      return "NFC-V";
    case BOARD_NFC_ST25TB: return "ST25TB";
    default:               return "—";
    }
}

static void store_save(void)
{
    if (!s_have_tag) return;
    mkdir(NFC_DIR, 0777);
    /* The filename is the bare UID hex with NO separators: FAT rejects ':' (and
     * it only surfaced on hardware -- the host filesystem the simulator uses
     * allows it). The displayed UID still gets its colons from the header. */
    char name[24], path[128];
    size_t nn = 0;
    for (uint8_t i = 0; i < s_tag.uid_len && nn + 2 < sizeof name; i++)
        nn += (size_t)snprintf(name + nn, sizeof name - nn, "%02X", s_tag.uid[i]);
    name[nn] = '\0';
    snprintf(path, sizeof path, "%s/%s.anfc", NFC_DIR, nn ? name : "unknown");

    FILE *f = fopen(path, "wb");
    if (!f) return;
    card_hdr_t h = {
        .magic = {'A','N','F','C'}, .version = 1,
        .kind = (uint8_t)s_tag.kind, .type = (uint8_t)s_tag.type,
        .uid_len = s_tag.uid_len, .atqa = s_tag.atqa, .sak = s_tag.sak,
        .dump_len = (uint32_t)s_dump_len,
    };
    memcpy(h.uid, s_tag.uid, sizeof h.uid);
    fwrite(&h, sizeof h, 1, f);
    if (s_dump_len) fwrite(s_dump, 1, s_dump_len, f);
    fclose(f);
}

/* ---- little building blocks --------------------------------------------- */

static void clear_body(void)
{
    os_swipe_close_open();
    /* A write screen's timer references labels in the body; stop it before the
     * body is wiped, so it never ticks against freed objects. */
    if (s_wr_timer)  { lv_timer_delete(s_wr_timer);  s_wr_timer = NULL; }
    if (s_mfc_timer) { lv_timer_delete(s_mfc_timer); s_mfc_timer = NULL; }
    s_save_btn = NULL;
    s_wr_lbl = s_wr_bar = NULL;
    s_mfc_lbl = s_mfc_bar = NULL;
    lv_obj_clean(s_body);
}

static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(c, false);
    return c;
}

static void kv_row(lv_obj_t *c, const char *k, const char *v)
{
    lv_obj_t *r = lv_obj_create(c);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);
    lv_obj_t *kl = lv_label_create(r);
    lv_label_set_text(kl, k);
    lv_obj_t *vl = lv_label_create(r);
    lv_label_set_text(vl, v);
    lv_obj_set_style_text_color(vl, lv_color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(vl, &aether_font_16, LV_PART_MAIN);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_flex_grow(vl, 1);
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

/* ---- READ --------------------------------------------------------------- */

static void build_read(void);
static void build_saved(void);
static void build_mfc(void);
static void mfc_start_cb(lv_event_t *e) { (void)e; build_mfc(); }

static void save_cb(lv_event_t *e)
{
    (void)e;
    store_save();
    os_haptic_click();
    /* STAY ON READ. Bouncing to the Saved tab after every save would break the
     * "wave one after another" flow the field-stays-on design is for. The
     * button confirms in place and goes green; the next card rebuilds it. */
    if (s_save_btn) {
        lv_obj_set_style_bg_color(s_save_btn, lv_color_hex(0x2f9e44), LV_PART_MAIN);
        lv_obj_t *l = lv_obj_get_child(s_save_btn, 0);
        if (l) lv_label_set_text(l, T(T_SAVED_OK));
    }
}

/* ---- WRITE -------------------------------------------------------------- */

static void wr_stop(void)
{
    if (s_wr_timer) { lv_timer_delete(s_wr_timer); s_wr_timer = NULL; }
    board_nfc_stop();
    s_field = false;   /* the write task owned the chip, not the read field */
    s_wr_lbl = s_wr_bar = NULL;
}

static void wr_back_cb(lv_event_t *e)
{
    (void)e;
    wr_stop();
    if (s_ctx_saved) build_saved();   /* came from the Saved list */
    else             build_read();    /* came from a freshly read card */
}

static void wr_tick(lv_timer_t *t)
{
    (void)t;
    int pct = 0;
    const board_nfc_wr_state_t st = board_nfc_write_status(&pct);
    if (s_wr_lbl == NULL) return;

    char buf[48];
    switch (st) {
    case BOARD_NFC_WR_WAIT:
        lv_label_set_text(s_wr_lbl, T(T_WRITE_HOLD));
        break;
    case BOARD_NFC_WR_MISMATCH:
        lv_label_set_text(s_wr_lbl, T(T_WRITE_MISMATCH));
        lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0xf0b429), LV_PART_MAIN);
        break;
    case BOARD_NFC_WR_WRITING:
        snprintf(buf, sizeof buf, T(T_WRITING), pct);
        lv_label_set_text(s_wr_lbl, buf);
        if (s_wr_bar) lv_obj_set_width(s_wr_bar, LV_PCT(pct));
        break;
    case BOARD_NFC_WR_DONE:
        lv_label_set_text(s_wr_lbl, T(T_WRITE_DONE));
        lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0x2f9e44), LV_PART_MAIN);
        if (s_wr_bar) lv_obj_set_width(s_wr_bar, LV_PCT(100));
        if (s_wr_timer) { lv_timer_delete(s_wr_timer); s_wr_timer = NULL; }
        os_haptic_click();
        break;
    case BOARD_NFC_WR_LOCKED:
        lv_label_set_text(s_wr_lbl, T(T_WRITE_LOCKED));
        lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0xf0b429), LV_PART_MAIN);
        if (s_wr_timer) { lv_timer_delete(s_wr_timer); s_wr_timer = NULL; }
        break;
    case BOARD_NFC_WR_ERROR:
        lv_label_set_text(s_wr_lbl, T(T_WRITE_ERR));
        lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        if (s_wr_timer) { lv_timer_delete(s_wr_timer); s_wr_timer = NULL; }
        break;
    default: break;
    }
}

/* Writes whatever is currently in s_tag/s_dump -- the read result, or a saved
 * card loaded into them. */
static void build_write(void)
{
    set_wake(true);
    field_off();             /* the read field must let go before the writer */
    clear_body();

    if (!board_nfc_write_start(s_tag.type, s_dump, s_dump_len)) {
        wr_back_cb(NULL);
        return;
    }

    lv_obj_t *wrap = lv_obj_create(s_body);
    lv_obj_set_size(wrap, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(wrap, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(wrap, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(wrap, false);

    lv_obj_t *ic = lv_label_create(wrap);
    lv_label_set_text(ic, AETHER_SYM_NFC);
    lv_obj_set_style_text_font(ic, &aether_icons_40, LV_PART_MAIN);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xf0b429), LV_PART_MAIN);

    s_wr_lbl = lv_label_create(wrap);
    lv_label_set_text(s_wr_lbl, T(T_WRITE_HOLD));
    lv_label_set_long_mode(s_wr_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_wr_lbl, LV_PCT(80));
    lv_obj_set_style_text_align(s_wr_lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    lv_obj_t *track = lv_obj_create(wrap);
    lv_obj_remove_style_all(track);
    lv_obj_set_size(track, LV_PCT(60), 8);
    lv_obj_set_style_radius(track, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(track, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(track, false);
    s_wr_bar = lv_obj_create(track);
    lv_obj_remove_style_all(s_wr_bar);
    lv_obj_set_height(s_wr_bar, LV_PCT(100));
    lv_obj_set_width(s_wr_bar, LV_PCT(0));
    lv_obj_set_style_radius(s_wr_bar, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_wr_bar, lv_color_hex(0x2f6fd8), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_wr_bar, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *back = lv_button_create(wrap);
    lv_obj_set_height(back, OS_CHIP_H);
    lv_obj_set_style_pad_hor(back, 22, LV_PART_MAIN);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(back, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(back, wr_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(back));
    lv_label_set_text(lv_obj_get_child(back, 0), T(T_DONE));

    if (s_wr_timer == NULL) s_wr_timer = lv_timer_create(wr_tick, 100, NULL);
}

static void write_cb(lv_event_t *e) { (void)e; build_write(); }

/* ---- EMULATE ------------------------------------------------------------ */

static void emu_back_cb(lv_event_t *e)
{
    (void)e;
    if (s_wr_timer) { lv_timer_delete(s_wr_timer); s_wr_timer = NULL; }
    board_nfc_stop();
    s_field = false;
    s_wr_lbl = NULL;
    if (s_ctx_saved) build_saved();
    else             build_read();
}

static void emu_tick(lv_timer_t *t)
{
    (void)t;
    if (s_wr_lbl == NULL) return;
    switch (board_nfc_emulate_status()) {
    case BOARD_NFC_EMU_WAIT:
        lv_label_set_text(s_wr_lbl, T(T_EMU_HINT));
        lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0x8b949e), LV_PART_MAIN);
        break;
    case BOARD_NFC_EMU_ACTIVE:
        lv_label_set_text(s_wr_lbl, T(T_EMU_ACTIVE));
        lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0x2f9e44), LV_PART_MAIN);
        break;
    case BOARD_NFC_EMU_ERROR:
        lv_label_set_text(s_wr_lbl, T(T_EMU_ERR));
        lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        if (s_wr_timer) { lv_timer_delete(s_wr_timer); s_wr_timer = NULL; }
        break;
    default: break;
    }
}

static void build_emulate(void)
{
    set_wake(true);
    field_off();
    clear_body();

    if (!board_nfc_emulate_start(&s_tag, s_dump, s_dump_len)) {
        emu_back_cb(NULL);
        return;
    }

    lv_obj_t *wrap = lv_obj_create(s_body);
    lv_obj_set_size(wrap, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(wrap, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(wrap, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(wrap, false);

    lv_obj_t *ic = lv_label_create(wrap);
    lv_label_set_text(ic, AETHER_SYM_NFC);
    lv_obj_set_style_text_font(ic, &aether_icons_40, LV_PART_MAIN);
    lv_obj_set_style_text_color(ic, lv_color_hex(0x2f9e44), LV_PART_MAIN);

    lv_obj_t *big = lv_label_create(wrap);
    lv_label_set_text(big, T(T_EMU_EMIT));
    lv_obj_set_style_text_font(big, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(big, lv_color_hex(0x2f9e44), LV_PART_MAIN);

    char sub[40];
    uid_hex(s_tag.uid, s_tag.uid_len, sub, sizeof sub);
    lv_obj_t *uidl = lv_label_create(wrap);
    lv_label_set_text(uidl, sub);
    lv_obj_set_style_text_font(uidl, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(uidl, lv_color_hex(0x8b949e), LV_PART_MAIN);

    s_wr_lbl = lv_label_create(wrap);
    lv_label_set_text(s_wr_lbl, T(T_EMU_HINT));
    lv_label_set_long_mode(s_wr_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_wr_lbl, LV_PCT(80));
    lv_obj_set_style_text_align(s_wr_lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_wr_lbl, lv_color_hex(0x8b949e), LV_PART_MAIN);

    lv_obj_t *stop = lv_button_create(wrap);
    lv_obj_set_height(stop, OS_CHIP_H);
    lv_obj_set_style_pad_hor(stop, 22, LV_PART_MAIN);
    lv_obj_set_style_bg_color(stop, lv_color_hex(0x8e2a2a), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(stop, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(stop, emu_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(stop));
    lv_label_set_text(lv_obj_get_child(stop, 0), T(T_STOP));

    if (s_wr_timer == NULL) s_wr_timer = lv_timer_create(emu_tick, 150, NULL);
}

static void emu_cb(lv_event_t *e) { (void)e; build_emulate(); }

static void build_read(void)
{
    set_wake(true);          /* the Read tab keeps the screen on */
    clear_body();

    /* Nothing found yet: the field is on and searching. */
    if (!s_have_tag) {
        field_on();
        lv_obj_t *wrap = lv_obj_create(s_body);
        lv_obj_set_size(wrap, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(wrap, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(wrap, 12, LV_PART_MAIN);
        lv_obj_set_scrollable(wrap, false);

        lv_obj_t *ring = lv_label_create(wrap);
        lv_label_set_text(ring, AETHER_SYM_NFC);
        lv_obj_set_style_text_font(ring, &aether_icons_40, LV_PART_MAIN);
        lv_obj_set_style_text_color(ring, lv_color_hex(0x4c8dff), LV_PART_MAIN);

        lv_obj_t *h = lv_label_create(wrap);
        lv_label_set_text(h, T(T_HINT_TAP));
        lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(h, LV_PCT(80));
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

        lv_obj_t *sub = lv_label_create(wrap);
        lv_label_set_text(sub, T(T_LOOKING));
        lv_obj_set_style_text_color(sub, lv_color_hex(0x484f58), LV_PART_MAIN);
        lv_obj_set_style_text_font(sub, &aether_font_16, LV_PART_MAIN);
        return;
    }

    /* A tag is in hand: identify it, and show its memory where we could read it. */
    s_ctx_saved = false;
    /* The card facts and the hex scroll ABOVE a pinned action bar: landscape is
     * short, and with the bar as just another scrolling child, Guardar /
     * Escribir / Emular sat off the bottom edge until you scrolled -- actions
     * you cannot see are actions you do not know you have. The scroller grows to
     * fill; the bar keeps its height and stays put at the foot. */
    lv_obj_t *scroll = lv_obj_create(s_body);
    lv_obj_set_width(scroll, LV_PCT(100));
    lv_obj_set_flex_grow(scroll, 1);
    lv_obj_set_style_bg_opa(scroll, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(scroll, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(scroll, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(scroll, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);

    char buf[64];
    lv_obj_t *info = card(scroll);
    kv_row(info, T(T_TYPE), type_name(s_tag.type));
    kv_row(info, T(T_TECH), kind_name(s_tag.kind));
    uid_hex(s_tag.uid, s_tag.uid_len, buf, sizeof buf);
    kv_row(info, T(T_UID), buf);
    if (s_tag.kind == BOARD_NFC_A) {
        snprintf(buf, sizeof buf, "%04X / %02X", s_tag.atqa, s_tag.sak);
        kv_row(info, T(T_ATQA), buf);
    }
    if (s_dump_len) {
        snprintf(buf, sizeof buf, T(T_BYTES), (int)s_dump_len);
        kv_row(info, T(T_MEMORY), buf);
    }

    /* The dump, or an honest line about why there is none. */
    if (s_dump_len) {
        lv_obj_t *hexc = card(scroll);
        lv_obj_t *hx = lv_label_create(hexc);
        lv_obj_set_style_text_font(hx, &aether_font_16, LV_PART_MAIN);
        lv_obj_set_style_text_color(hx, lv_color_hex(0x8b949e), LV_PART_MAIN);
        lv_obj_set_style_pad_all(hx, 8, LV_PART_MAIN);
        lv_obj_set_width(hx, LV_PCT(100));
        char hexbuf[512];
        size_t n = 0;
        const size_t shown = s_dump_len < 96 ? s_dump_len : 96;
        for (size_t i = 0; i < shown && n + 4 < sizeof hexbuf; i++) {
            n += (size_t)snprintf(hexbuf + n, sizeof hexbuf - n, "%02X%s",
                                  s_dump[i], (i % 8 == 7) ? "\n" : " ");
        }
        lv_label_set_text(hx, hexbuf);
    } else {
        lv_obj_t *note = lv_label_create(scroll);
        lv_label_set_text(note, s_tag.type == BOARD_NFC_T_CLASSIC
                                    ? T(T_CLASSIC_NOTE) : T(T_NO_DUMP));
        lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(note, LV_PCT(100));
        lv_obj_set_style_text_color(note, lv_color_hex(0xf0b429), LV_PART_MAIN);
        lv_obj_set_style_pad_hor(note, 4, LV_PART_MAIN);
    }

    /* A COMPACT SAVE, AND A LINE THAT SAYS JUST WAVE THE NEXT ONE. There is no
     * "read another" button any more: the field stays on and the screen
     * replaces itself when a different card is presented, so a full-width
     * 96 px button pair -- which filled the short landscape screen -- was both
     * too big and no longer needed. The button sits inline with the hint. */
    lv_obj_t *bar = lv_obj_create(s_body);
    lv_obj_remove_style_all(bar);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(bar, false);

    s_save_btn = lv_button_create(bar);
    lv_obj_set_height(s_save_btn, OS_CHIP_H);
    lv_obj_set_style_pad_hor(s_save_btn, 22, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_save_btn, lv_color_hex(0x2f6fd8), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_save_btn, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_save_btn, save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(s_save_btn));
    lv_label_set_text(lv_obj_get_child(s_save_btn, 0), T(T_SAVE));

    /* Escribir, only where the type can be written and there is a dump to
     * write. Emular joins it here in the next phase. */
    if (s_tag.writable && s_dump_len > 0) {
        lv_obj_t *wb = lv_button_create(bar);
        lv_obj_set_height(wb, OS_CHIP_H);
        lv_obj_set_style_pad_hor(wb, 18, LV_PART_MAIN);
        lv_obj_set_style_bg_color(wb, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(wb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(wb, write_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_center(lv_label_create(wb));
        lv_label_set_text(lv_obj_get_child(wb, 0), T(T_WRITE));
    }

    /* Leer datos, for a Classic -- its memory is enciphered, so unlike the
     * other types Save alone leaves you only the UID. This runs the dictionary. */
    if (s_tag.type == BOARD_NFC_T_CLASSIC) {
        lv_obj_t *rb = lv_button_create(bar);
        lv_obj_set_height(rb, OS_CHIP_H);
        lv_obj_set_style_pad_hor(rb, 18, LV_PART_MAIN);
        lv_obj_set_style_bg_color(rb, lv_color_hex(0x2f9e44), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(rb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(rb, mfc_start_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_center(lv_label_create(rb));
        lv_label_set_text(lv_obj_get_child(rb, 0), T(T_READ_DATA));
    }

    /* Emular, for NFC-A cards -- the device answers a reader with this UID. */
    if (s_tag.kind == BOARD_NFC_A) {
        lv_obj_t *eb = lv_button_create(bar);
        lv_obj_set_height(eb, OS_CHIP_H);
        lv_obj_set_style_pad_hor(eb, 18, LV_PART_MAIN);
        lv_obj_set_style_bg_color(eb, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(eb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(eb, emu_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_center(lv_label_create(eb));
        lv_label_set_text(lv_obj_get_child(eb, 0), T(T_EMULATE));
    }

    lv_obj_t *more = lv_label_create(bar);
    lv_label_set_text(more, T(T_WAVE_NEXT));
    lv_label_set_long_mode(more, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_flex_grow(more, 1);
    lv_obj_set_style_text_color(more, lv_color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(more, &aether_font_16, LV_PART_MAIN);
}

static void read_tick(lv_timer_t *t)
{
    (void)t;
    /* KEEP POLLING, even with a card already shown: the field stays on and a
     * different card replaces what is on screen, so reading one after another
     * is just waving them past. board_nfc_poll() only returns true for a card
     * that is actually new (the board dedupes a held card), so this does not
     * churn while one sits on the reader. */
    if (s_mode != MODE_READ || !s_field) return;
    board_nfc_tag_t tag;
    if (!board_nfc_poll(&tag)) return;

    s_tag = tag;
    s_have_tag = true;
    s_dump_len = tag.writable ? board_nfc_read_dump(s_dump, sizeof s_dump) : 0;
    os_haptic_click();
    build_read();
}

/* ---- MIFARE Classic: Crypto1 + dictionary ------------------------------- */

static int hexnib(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* The user's own keys: 12-hex-per-line from a keys.txt on the microSD. The main
 * dictionary is Flipper's ~2000-key list, embedded in flash and streamed by the
 * board (components/flipper_nfc); these are tried first. Returns the count. */
static uint16_t dict_load(uint8_t *buf, uint16_t cap)
{
    uint16_t n = 0;

    FILE *f = fopen(NFC_DIR "/keys.txt", "r");
    if (f) {
        char line[64];
        while (fgets(line, sizeof line, f) && n < cap) {
            uint8_t k[6];
            bool ok = true;
            for (int b = 0; b < 6 && ok; b++) {
                int hi = hexnib(line[b * 2]), lo = hexnib(line[b * 2 + 1]);
                if (hi < 0 || lo < 0) ok = false;
                else k[b] = (uint8_t)((hi << 4) | lo);
            }
            if (ok) memcpy(buf + (size_t)n++ * 6, k, 6);
        }
        fclose(f);
    }
    return n;
}

#define MFC_KEYCAP 512
static uint8_t *s_keybuf;               /* the dictionary handed to the board (PSRAM) */

static void mfc_back_cb(lv_event_t *e)
{
    (void)e;
    if (s_mfc_timer) { lv_timer_delete(s_mfc_timer); s_mfc_timer = NULL; }
    board_nfc_stop();
    build_read();
}

static void mfc_save_cb(lv_event_t *e)
{
    /* The decrypted sectors become the card's stored memory. */
    size_t n = (size_t)s_mfc_secs * 64;
    if (n > sizeof s_dump) n = sizeof s_dump;
    memcpy(s_dump, s_mfc_data, n);
    s_dump_len = n;
    store_save();
    lv_obj_t *l = lv_obj_get_child(lv_event_get_target(e), 0);
    if (l) lv_label_set_text(l, T(T_SAVED_OK));
}

static void build_mfc_result(void)
{
    clear_body();
    if (s_mfc_data == NULL) s_mfc_data = nfc_big_alloc(MFC_DATA_SIZE);
    if (s_mfc_data == NULL) { build_read(); return; }
    s_mfc_secs = board_nfc_mfc_result(s_mfc_data, MFC_DATA_SIZE,
                                      s_mfc_ka, s_mfc_kb, &s_mfc_fa, &s_mfc_fb);
    const int opened = __builtin_popcountll(s_mfc_fa | s_mfc_fb);

    lv_obj_t *scroll = lv_obj_create(s_body);
    lv_obj_set_width(scroll, LV_PCT(100));
    lv_obj_set_flex_grow(scroll, 1);
    lv_obj_set_style_bg_opa(scroll, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(scroll, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(scroll, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(scroll, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);

    char buf[64];
    snprintf(buf, sizeof buf, T(T_MFC_OPENED), opened, s_mfc_secs);
    lv_obj_t *head = lv_label_create(scroll);
    lv_label_set_text(head, buf);
    lv_obj_set_style_text_color(head, opened == s_mfc_secs ? lv_color_hex(0x2f9e44)
                                     : lv_color_hex(0xf0b429), LV_PART_MAIN);

    if (opened == 0) {
        lv_obj_t *note = lv_label_create(scroll);
        lv_label_set_text(note, T(T_MFC_NONE));
        lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(note, LV_PCT(100));
        lv_obj_set_style_text_color(note, lv_color_hex(0x8b949e), LV_PART_MAIN);
    } else {
        lv_obj_t *hexc = card(scroll);
        lv_obj_t *hx = lv_label_create(hexc);
        lv_obj_set_style_text_font(hx, &aether_font_16, LV_PART_MAIN);
        lv_obj_set_style_text_color(hx, lv_color_hex(0x8b949e), LV_PART_MAIN);
        lv_obj_set_style_pad_all(hx, 8, LV_PART_MAIN);
        lv_obj_set_width(hx, LV_PCT(100));
        /* Transient: the label copies the text, so the scratch is freed here. */
        const size_t HEXCAP = 4096;
        char *hexbuf = nfc_big_alloc(HEXCAP);
        if (hexbuf) {
            size_t o = 0;
            for (uint8_t s = 0; s < s_mfc_secs; s++) {
                const bool open = ((s_mfc_fa | s_mfc_fb) >> s) & 1u;
                if (!open) {
                    o += (size_t)snprintf(hexbuf + o, HEXCAP - o, "S%-2u  --\n", s);
                    continue;
                }
                for (uint8_t b = 0; b < 4 && o + 60 < HEXCAP; b++) {
                    o += (size_t)snprintf(hexbuf + o, HEXCAP - o, "S%-2u B%u ", s, b);
                    const uint8_t *blk = &s_mfc_data[((size_t)s * 4 + b) * 16];
                    for (int i = 0; i < 16 && o + 4 < HEXCAP; i++)
                        o += (size_t)snprintf(hexbuf + o, HEXCAP - o, "%02X", blk[i]);
                    if (o + 2 < HEXCAP) hexbuf[o++] = '\n';
                }
                if (o + 2 >= HEXCAP) break;
            }
            hexbuf[o < HEXCAP ? o : HEXCAP - 1] = '\0';
            lv_label_set_text(hx, hexbuf);
            free(hexbuf);
        }
    }

    /* A pinned bar: Guardar the dump, or read another card. */
    lv_obj_t *bar = lv_obj_create(s_body);
    lv_obj_remove_style_all(bar);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bar, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(bar, false);

    if (opened > 0) {
        lv_obj_t *sb = lv_button_create(bar);
        lv_obj_set_height(sb, OS_CHIP_H);
        lv_obj_set_style_pad_hor(sb, 22, LV_PART_MAIN);
        lv_obj_set_style_bg_color(sb, lv_color_hex(0x2f6fd8), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(sb, mfc_save_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_center(lv_label_create(sb));
        lv_label_set_text(lv_obj_get_child(sb, 0), T(T_SAVE));
    }
    lv_obj_t *ab = lv_button_create(bar);
    lv_obj_set_height(ab, OS_CHIP_H);
    lv_obj_set_style_pad_hor(ab, 18, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ab, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(ab, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(ab, mfc_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(ab));
    lv_label_set_text(lv_obj_get_child(ab, 0), T(T_AGAIN));
}

static void mfc_tick(lv_timer_t *t)
{
    (void)t;
    board_nfc_mfc_progress_t p = board_nfc_mfc_progress();

    if (p.state == BOARD_NFC_MFC_DONE) {
        if (s_mfc_timer) { lv_timer_delete(s_mfc_timer); s_mfc_timer = NULL; }
        os_haptic_click();
        build_mfc_result();
        return;
    }
    if (p.state == BOARD_NFC_MFC_NOCARD || p.state == BOARD_NFC_MFC_ERROR) {
        if (s_mfc_timer) { lv_timer_delete(s_mfc_timer); s_mfc_timer = NULL; }
        if (s_mfc_lbl) {
            lv_label_set_text(s_mfc_lbl, T(T_MFC_HINT));
            lv_obj_set_style_text_color(s_mfc_lbl, lv_color_hex(0xf0b429), LV_PART_MAIN);
        }
        return;
    }
    if (s_mfc_lbl) {
        char buf[48];
        snprintf(buf, sizeof buf, T(T_MFC_SECTORS), p.cur_sector + 1, p.sectors);
        lv_label_set_text(s_mfc_lbl, buf);
    }
    if (s_mfc_bar && p.sectors)
        lv_obj_set_width(s_mfc_bar, LV_PCT((p.cur_sector * 100) / p.sectors));
}

static void build_mfc(void)
{
    set_wake(true);
    field_off();          /* the read field; the dictionary drives its own */
    clear_body();

    if (s_keybuf == NULL) s_keybuf = nfc_big_alloc(MFC_KEYCAP * 6);
    if (s_keybuf == NULL) { build_read(); return; }
    uint16_t n = dict_load(s_keybuf, MFC_KEYCAP);
    if (!board_nfc_mfc_start(s_keybuf, n)) { build_read(); return; }

    lv_obj_t *wrap = lv_obj_create(s_body);
    lv_obj_set_size(wrap, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(wrap, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(wrap, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(wrap, false);

    lv_obj_t *ic = lv_label_create(wrap);
    lv_label_set_text(ic, AETHER_SYM_NFC);
    lv_obj_set_style_text_font(ic, &aether_icons_40, LV_PART_MAIN);
    lv_obj_set_style_text_color(ic, lv_color_hex(0x4c8dff), LV_PART_MAIN);

    lv_obj_t *title = lv_label_create(wrap);
    lv_label_set_text(title, T(T_DECRYPTING));
    lv_obj_set_style_text_font(title, &aether_font_26, LV_PART_MAIN);

    s_mfc_lbl = lv_label_create(wrap);
    lv_label_set_text(s_mfc_lbl, T(T_MFC_HINT));
    lv_obj_set_style_text_color(s_mfc_lbl, lv_color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_mfc_lbl, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *track = lv_obj_create(wrap);
    lv_obj_remove_style_all(track);
    lv_obj_set_size(track, LV_PCT(70), 8);
    lv_obj_set_style_radius(track, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(track, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(track, false);
    s_mfc_bar = lv_obj_create(track);
    lv_obj_remove_style_all(s_mfc_bar);
    lv_obj_set_height(s_mfc_bar, LV_PCT(100));
    lv_obj_set_width(s_mfc_bar, LV_PCT(0));
    lv_obj_set_style_radius(s_mfc_bar, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_mfc_bar, lv_color_hex(0x2f9e44), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_mfc_bar, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *stop = lv_button_create(wrap);
    lv_obj_set_height(stop, OS_CHIP_H);
    lv_obj_set_style_pad_hor(stop, 22, LV_PART_MAIN);
    lv_obj_set_style_bg_color(stop, lv_color_hex(0x8e2a2a), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(stop, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(stop, mfc_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(stop));
    lv_label_set_text(lv_obj_get_child(stop, 0), T(T_STOP));

    s_mfc_timer = lv_timer_create(mfc_tick, 200, NULL);
}

/* ---- SAVED -------------------------------------------------------------- */

static char s_del_name[64];   /* the file the open swipe row would delete */

static void del_cb(lv_event_t *e)
{
    (void)e;
    if (s_del_name[0]) {
        char path[128];
        snprintf(path, sizeof path, "%s/%.100s", NFC_DIR, s_del_name);
        remove(path);
    }
    os_haptic_click();
    build_saved();
}

/* The delete button's user-data is the row's file name, copied into a single
 * slot when the swipe opens -- only one row is ever open (os_swipe holds that
 * invariant), so one slot is enough. */
/* Load a saved .anfc into s_tag/s_dump, so the write and emulate paths -- which
 * both act on those -- work from a stored card just as from a freshly read one. */
static bool load_saved(const char *name)
{
    char path[128];
    snprintf(path, sizeof path, "%s/%.100s", NFC_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    card_hdr_t h = {0};
    if (fread(&h, sizeof h, 1, f) != 1 || memcmp(h.magic, "ANFC", 4) != 0) {
        fclose(f);
        return false;
    }
    memset(&s_tag, 0, sizeof s_tag);
    s_tag.kind = (board_nfc_kind_t)h.kind;
    s_tag.type = (board_nfc_type_t)h.type;
    s_tag.uid_len = h.uid_len;
    memcpy(s_tag.uid, h.uid, sizeof s_tag.uid);
    s_tag.atqa = h.atqa;
    s_tag.sak = h.sak;
    s_tag.writable = (s_tag.type == BOARD_NFC_T_ULTRALIGHT ||
                      s_tag.type == BOARD_NFC_T_ISO15693 ||
                      s_tag.type == BOARD_NFC_T_ST25TB ||
                      s_tag.type == BOARD_NFC_T_CLASSIC);
    s_dump_len = h.dump_len < sizeof s_dump ? h.dump_len : sizeof s_dump;
    if (s_dump_len) { if (fread(s_dump, 1, s_dump_len, f) != s_dump_len) s_dump_len = 0; }
    fclose(f);
    s_have_tag = true;
    return true;
}

/* A saved row's own Escribir / Emular: load THAT card into s_tag/s_dump, then
 * hand off to the very screens the read result uses. s_ctx_saved makes their
 * Volver come back to this list rather than to Read. */
static void row_write_cb(lv_event_t *e)
{
    const char *name = (const char *)lv_event_get_user_data(e);
    if (name && load_saved(name)) { s_ctx_saved = true; build_write(); }
}

static void row_emu_cb(lv_event_t *e)
{
    const char *name = (const char *)lv_event_get_user_data(e);
    if (name && load_saved(name)) { s_ctx_saved = true; build_emulate(); }
}

/* A compact action button for a saved row -- 40 dp, not the 64 dp chip the
 * result screen uses: a list stacks these, so they have to be small. */
static void row_action(lv_obj_t *row, const char *text, uint32_t rgb,
                       lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(row);
    lv_obj_set_height(b, 40);
    lv_obj_set_style_pad_hor(b, 14, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(rgb), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_center(l);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
}

static void arm_delete(lv_event_t *e)
{
    const char *name = (const char *)lv_event_get_user_data(e);
    strncpy(s_del_name, name ? name : "", sizeof s_del_name - 1);
    s_del_name[sizeof s_del_name - 1] = '\0';
    del_cb(e);
}

static void build_saved(void)
{
    set_wake(false);         /* Saved is a static list; let it time out */
    clear_body();

    if (!board_info()->sd_mounted) {
        lv_obj_t *m = lv_label_create(s_body);
        lv_label_set_text(m, T(T_NOSD));
        lv_label_set_long_mode(m, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(m, LV_PCT(100));
        lv_obj_set_style_text_color(m, lv_color_hex(0x8b949e), LV_PART_MAIN);
        return;
    }

    lv_obj_t *list = lv_obj_create(s_body);
    lv_obj_set_size(list, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);

    /* Names are held so their pointers stay alive for the swipe callbacks: the
     * delete button keeps a `void*` to the file name, and a stack string would
     * be gone by the time it fires. */
    EXT_RAM_BSS_ATTR static char names[64][64];
    int n = 0;

    DIR *d = opendir(NFC_DIR);
    struct dirent *de;
    while (d && (de = readdir(d)) != NULL && n < 64) {
        const size_t l = strlen(de->d_name);
        if (l < 6 || strcmp(de->d_name + l - 5, ".anfc") != 0) continue;
        strncpy(names[n], de->d_name, sizeof names[n] - 1);
        names[n][sizeof names[n] - 1] = '\0';
        n++;
    }
    if (d) closedir(d);

    if (n == 0) {
        lv_obj_t *e1 = lv_label_create(list);
        lv_label_set_text(e1, T(T_EMPTY));
        lv_obj_set_style_text_color(e1, lv_color_hex(0xe6edf3), LV_PART_MAIN);
        lv_obj_t *e2 = lv_label_create(list);
        lv_label_set_text(e2, T(T_EMPTY_HINT));
        lv_label_set_long_mode(e2, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(e2, LV_PCT(100));
        lv_obj_set_style_text_color(e2, lv_color_hex(0x8b949e), LV_PART_MAIN);
        lv_obj_set_style_text_font(e2, &aether_font_16, LV_PART_MAIN);
        return;
    }

    for (int i = 0; i < n; i++) {
        char path[128];
        snprintf(path, sizeof path, "%s/%.100s", NFC_DIR, names[i]);
        card_hdr_t h = {0};
        FILE *f = fopen(path, "rb");
        if (f) { fread(&h, sizeof h, 1, f); fclose(f); }

        lv_obj_t *front = os_swipe_row_create(list, arm_delete, NULL, names[i]);
        lv_obj_set_style_bg_color(front, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_radius(front, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_all(front, 10, LV_PART_MAIN);
        lv_obj_set_flex_flow(front, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(front, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(front, 10, LV_PART_MAIN);

        lv_obj_t *ic = lv_label_create(front);
        lv_label_set_text(ic, AETHER_SYM_NFC);
        /* The icon lives in the icon font, not the text font -- without this it
         * falls back to the row's text face, which has no such glyph and draws
         * a tofu box. */
        lv_obj_set_style_text_font(ic, &aether_icons_28, LV_PART_MAIN);
        lv_obj_set_style_text_color(ic, lv_color_hex(0x4c8dff), LV_PART_MAIN);

        lv_obj_t *col = lv_obj_create(front);
        lv_obj_set_flex_grow(col, 1);
        lv_obj_set_height(col, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_scrollable(col, false);

        /* The name is the UID minus the extension -- what the store filed it
         * under, which is what a person will recognise it by until Phase 2
         * lets them rename it. */
        char title[48];
        strncpy(title, names[i], sizeof title - 1);
        title[sizeof title - 1] = '\0';
        char *dot = strrchr(title, '.');
        if (dot) *dot = '\0';
        lv_obj_t *nm = lv_label_create(col);
        lv_label_set_text(nm, title[0] ? title : T(T_NONAME));

        lv_obj_t *sub = lv_label_create(col);
        lv_label_set_text(sub, type_name((board_nfc_type_t)h.type));
        lv_obj_set_style_text_color(sub, lv_color_hex(0x8b949e), LV_PART_MAIN);
        lv_obj_set_style_text_font(sub, &aether_font_16, LV_PART_MAIN);

        /* Escribir and/or Emular, right on the row, per what the type supports:
         * user memory can be written (T2T / NFC-V / ST25TB restore the raw
         * blocks; a Classic restores its data blocks with the saved keys), and
         * an NFC-A card can be emulated. A row may show both or one. */
        bool writable = (h.type == BOARD_NFC_T_ULTRALIGHT ||
                         h.type == BOARD_NFC_T_ISO15693 ||
                         h.type == BOARD_NFC_T_ST25TB ||
                         h.type == BOARD_NFC_T_CLASSIC) && h.dump_len > 0;
        if (writable)
            row_action(front, T(T_WRITE), 0x2f6fd8, row_write_cb, names[i]);
        if (h.kind == BOARD_NFC_A)
            row_action(front, T(T_EMULATE), 0x2f9e44, row_emu_cb, names[i]);
    }
}

/* ---- the segmented control and the shell -------------------------------- */

static lv_obj_t *s_seg_read, *s_seg_saved;

static void seg_paint(void)
{
    lv_obj_set_style_bg_color(s_seg_read,
        s_mode == MODE_READ ? lv_color_hex(0x2f6fd8) : lv_color_hex(0x21262d),
        LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_seg_saved,
        s_mode == MODE_SAVED ? lv_color_hex(0x2f6fd8) : lv_color_hex(0x21262d),
        LV_PART_MAIN);
}

static void to_read(lv_event_t *e)
{
    (void)e;
    if (s_mode == MODE_READ) return;
    s_mode = MODE_READ;
    seg_paint();
    build_read();
}

static void to_saved(lv_event_t *e)
{
    (void)e;
    if (s_mode == MODE_SAVED) return;
    s_mode = MODE_SAVED;
    seg_paint();
    field_off();
    board_nfc_stop();        /* a write in flight lets go when you leave Read */
    build_saved();
}

static lv_obj_t *seg_button(lv_obj_t *bar, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_style_radius(b, 8, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(b));
    lv_label_set_text(lv_obj_get_child(b, 0), text);
    return b;
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_have_tag = false;
    s_field = false;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);

    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(bar, false);
    s_seg_read  = seg_button(bar, T(T_READ),  to_read);
    s_seg_saved = seg_button(bar, T(T_SAVED), to_saved);
    seg_paint();

    s_body = lv_obj_create(root);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_body, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);

    s_mode = MODE_READ;
    build_read();

    /* 50 ms: faster than a card can be waved past, and board_nfc_poll() is one
     * RFAL worker turn plus a register read when the field is empty. */
    if (s_poll == NULL) s_poll = lv_timer_create(read_tick, 50, NULL);
}

static void on_destroy(void)
{
    if (s_poll) { lv_timer_delete(s_poll); s_poll = NULL; }
    if (s_wr_timer) { lv_timer_delete(s_wr_timer); s_wr_timer = NULL; }
    field_off();
    board_nfc_stop();        /* in case a write was in flight */
    set_wake(false);
    os_swipe_close_open();
    s_root = s_body = NULL;
    s_seg_read = s_seg_saved = NULL;
    s_wr_lbl = s_wr_bar = NULL;
}

static const char *nfc_name(void) { return T(T_NAME); }

static const os_app_t NFC_APP = {
    .id         = "nfc",
    .name       = nfc_name,
    .icon       = AETHER_SYM_NFC,
    .color      = 0x2f6fd8,
    /* AIR's reader is onboard; V1/V2 need the keyboard expansion. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    .needs_keyboard = false,
#else
    .needs_keyboard = true,
#endif
    .on_create  = on_create,
    .on_destroy = on_destroy,
};

#ifdef AETHER_SIM
void app_nfc_register(void)
{
    /* The host selects its board at runtime, while firmware selects at build. */
    static os_app_t app;
    app = NFC_APP;
    if (board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR)
        app.needs_keyboard = false;
    os_app_register(&app);
}
#else
void app_nfc_register(void) { os_app_register(&NFC_APP); }
#endif
