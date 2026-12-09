/* NFC: adaptive card library and foreground read/write/emulation workflows. */
#include "app_nfc.h"
#include "nfc_file.h"
#include "nfc_shadow.h"
#include "nfc_dict_ui.h"
#include "flipper_nfc_dictionary.h"
#include "flipper_nfc_file.h"
#include "flipper_nfc_type4.h"
#include "flipper_nfc_v.h"
#include "flipper_nfc_felica.h"
#include "flipper_nfc_ul_unlock.h"
#include "flipper_nfc_magic.h"
#include "nfc_name.h"
#include "nfc_transit.h"
#include "nfc_ndef.h"
#include "nfc_card_profile.h"
#include "nfc_ui.h"
#include "aether_icons.h"
#include "board.h"
#include "os_svc.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_list.h"
#include "os_modal.h"
#include "os_power.h"
#include "os_ui.h"
#include "esp_attr.h"
#include "lvgl_private.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define NFC_DIR "/sdcard/nfc"
#include "app_nfc_i18n_T.inc"
static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
typedef enum {
    READ,
    SAVED,
    DICTIONARY,
    FILE_VIEW,
    MEMORY,
    TECH,
    TRANSIT,
    CLASSIC,
    RESULT,
    WRITE,
    EMULATE,
    NAME,
    DELETE_CARD,
    MAGIC,
    UL_KEY,
    UL_UNLOCK,
    UL_READER,
    CONTENT_KEY,
    V_KEY,
    PASSPORT
} page_t;
typedef enum {
    OP_NONE,
    OP_CLASSIC,
    OP_WRITE,
    OP_SYNC,
    OP_EMULATE,
    OP_TYPE4,
    OP_DESFIRE_WRITE,
    OP_MAGIC_DETECT,
    OP_MAGIC_CLONE,
    OP_ULTRALIGHT,
    OP_UL_CAPTURE,
    OP_V,
    OP_FELICA
} operation_t;
static lv_obj_t *s_root, *s_left, *s_right, *s_status, *s_progress, *s_name_field, *s_error;
static lv_timer_t *s_timer;
static page_t s_page, s_return, s_op_return;
static operation_t s_operation;
static bool s_wide, s_relayout, s_field, s_wake, s_have_tag, s_saved, s_renaming, s_stopped;
static board_nfc_read_mode_t s_read_mode, s_read_choice;
static bool s_read_modal, s_read_waiting;
static uint32_t s_read_since;
static lv_obj_t *s_read_options[BOARD_NFC_READ_MODE_COUNT];
static board_nfc_tag_t s_tag;
static nfc_passport_t s_passport;
static lv_image_dsc_t s_passport_portrait;
static lv_obj_t *s_passport_image;
static nfc_transit_t s_transit;
static nfc_card_profile_t s_card_profile;
EXT_RAM_BSS_ATTR static uint8_t s_dump[NFC_DUMP_MAX];
EXT_RAM_BSS_ATTR static uint8_t s_keys[NFC_DICTIONARY_CLASSIC_LIMIT * NFC_DICTIONARY_CLASSIC];
EXT_RAM_BSS_ATTR static uint8_t s_original[NFC_CLASSIC_IMAGE_MAX], s_modified[NFC_CLASSIC_IMAGE_MAX];
static bool s_sync_shadow, s_sync_modified, s_sync_modal, s_sync_update;
static int s_sync_notice, s_sync_op_title;
static char s_snapshot_path[128];
enum {
    SNAPSHOT_IDLE,
    SNAPSHOT_PENDING,
    SNAPSHOT_SAVED,
    SNAPSHOT_ERROR
};
static int s_snapshot_state;
static size_t s_dump_len, s_mem_offset;
typedef struct {
    flipper_nfc_content_t content;
    unsigned first_row;
} memory_part_t;
static memory_part_t *s_memory_parts;
static unsigned s_memory_count, s_memory_capacity, s_memory_rows;
static lv_obj_t *s_memory_list;
static int32_t s_memory_scroll;
static size_t s_memory_scroll_page = SIZE_MAX;
/* os_list adds an eight-pixel gap between its fixed-height rows. */
#define MEMORY_ROW_HEIGHT 36
#define MEMORY_ROW_PITCH  (MEMORY_ROW_HEIGHT + 8)
static char s_filename[64], s_alias[NFC_NAME_CAP], s_draft[NFC_NAME_CAP];
static uint8_t s_sectors;
static uint64_t s_key_a, s_key_b;
static uint32_t s_last_op;
static const char *s_op_text;
static int s_op_percent;
static uint32_t s_op_color;
static bool s_op_done, s_start_pending, s_recovery, s_report_external;
static uint16_t s_dictionary_count, s_report_recovered;
static uint32_t s_start_at;
static unsigned s_content_pages;
static lv_obj_t *s_magic_password_field;
static char s_magic_password_text[9];
static uint8_t s_magic_password[4];
static page_t s_magic_return;
static board_nfc_magic_progress_t s_magic_report;
static bool s_magic_ready, s_magic_result;
static lv_obj_t *s_ul_key_field;
static char s_ul_key_text[33];
static uint8_t s_ul_key[16];
static size_t s_ul_key_size;
static bool s_ul_writing;
static page_t s_ul_return;
static bool s_ul_dictionary;
static bool s_ul_unlock_read;
static board_nfc_data_state_t s_ul_capture;
static board_nfc_ultralight_progress_t s_ul_report;
static nfc_content_request_t s_content_request;
static page_t s_content_return;
typedef enum {
    CONTENT_PUBLIC,
    CONTENT_DESFIRE,
    CONTENT_ISO,
    CONTENT_WRITE,
    CONTENT_DIRECTORY,
    CONTENT_BAC,
    CONTENT_EMULATE,
    CONTENT_PACE
} content_mode_t;
static content_mode_t s_content_mode;
static unsigned s_content_cipher, s_content_emu_cipher;
static bool s_desfire_emu_protected;
static lv_obj_t *s_content_pin_field, *s_content_ref_field;
static char s_content_pin_text[2 * NFC_ISO_PIN_MAX + 1], s_content_ref_text[3];
static lv_obj_t *s_content_aid_field, *s_content_key_field, *s_content_number_field, *s_content_file_field;
static lv_obj_t *s_content_offset_field, *s_content_payload_field;
/* Up to thirteen additional numbered keys after the primary slot. */
static char s_content_extra_text[13 * (2 + 1 + 48 + 1)];
static lv_obj_t *s_content_extra_field;
static char s_content_aid_text[33], s_content_key_text[49], s_content_number_text[3], s_content_file_text[5];
static char s_content_offset_text[7], s_content_payload_text[2 * NFC_DESFIRE_WRITE_MAX + 1];
static board_nfc_v_keys_t s_v_keys;
static lv_obj_t *s_v_fields[3];
static char s_v_text[3][9];
static page_t s_v_return;
static bool s_v_writing, s_v_hidden;
static void v_key_open(bool writing, bool hidden);
static void v_read_cb(lv_event_t *e)
{
    (void)e;
    v_key_open(false, false);
}
static void v_unlock_cb(lv_event_t *e)
{
    (void)e;
    v_key_open(false, true);
}
static void ultralight_key_open(bool writing);
static void content_options(lv_event_t *e);
static bool content_card(void)
{
    return s_tag.type == BOARD_NFC_T_DESFIRE || s_tag.type == BOARD_NFC_T_TYPE4 ||
           (s_tag.kind == BOARD_NFC_B && (s_tag.protocol_data[5] & 15) == 1);
}
static void render(void);
static void go(page_t page);
static void stop_all(void);
static void passport_forget(void)
{
    if (s_passport_image) {
        lv_image_set_src(s_passport_image, NULL);
    }
    if (s_passport.pixels) {
        lv_image_cache_drop(&s_passport_portrait);
    }
    free(s_passport.pixels);
    s_passport = (nfc_passport_t){0};
    s_passport_portrait = (lv_image_dsc_t){0};
}
static void activity(void);
static void open_name(bool rename);
static void sync_menu(lv_event_t *event);

static bool wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}
static void wake(bool on)
{
    if (on == s_wake) {
        return;
    }
    s_wake = on;
    if (on) {
        os_power_wake_lock();
    } else {
        os_power_wake_unlock();
    }
}
static void uid_text(const board_nfc_tag_t *tag, char *out, size_t cap, bool separators)
{
    size_t n = 0;
    out[0] = 0;
    for (unsigned i = 0; i < tag->uid_len && i < sizeof tag->uid && n + 4 < cap; i++) {
        n += (size_t)snprintf(out + n, cap - n, i && separators ? ":%02X" : "%02X", tag->uid[i]);
    }
}
static void imported_name(const char *filename, const board_nfc_tag_t *tag, char *out, size_t cap)
{
    size_t n = strlen(filename);
    char uid[32];
    uid_text(tag, uid, sizeof uid, false);
    if (n < 4 || n - 4 >= cap) {
        return;
    }
    memcpy(out, filename, n - 4);
    out[n - 4] = 0;
    if (!strcasecmp(out, uid)) {
        out[0] = 0;
    }
}
static const char *type_name(board_nfc_type_t type)
{
    switch (type) {
    case BOARD_NFC_T_CLASSIC:
        return T(T_T_CLASSIC);
    case BOARD_NFC_T_ULTRALIGHT:
        return T(T_T_ULTRALIGHT);
    case BOARD_NFC_T_DESFIRE:
        return T(T_T_DESFIRE);
    case BOARD_NFC_T_TYPE4:
        return T(T_T_TYPE4);
    case BOARD_NFC_T_ISO15693:
        return T(T_T_ISO15693);
    case BOARD_NFC_T_ST25TB:
        return T(T_T_ST25TB);
    default:
        return T(T_T_UNKNOWN);
    }
}
static const char *kind_name(board_nfc_kind_t k)
{
    switch (k) {
    case BOARD_NFC_A:
        return "NFC-A";
    case BOARD_NFC_B:
        return "NFC-B";
    case BOARD_NFC_F:
        return "NFC-F";
    case BOARD_NFC_V:
        return "NFC-V";
    case BOARD_NFC_ST25TB:
        return "ST25TB";
    default:
        return "—";
    }
}
static void card_path(char *out, size_t cap)
{
    snprintf(out, cap, NFC_DIR "/%s", s_filename);
}
static void identify_file(void)
{
    s_filename[0] = 0;
    nfc_file_capture_name(NFC_DIR, &s_tag, s_filename, sizeof s_filename);
    char path[128];
    card_path(path, sizeof path);
    s_alias[0] = 0;
    if (s_filename[0]) {
        nfc_name_load(path, s_alias, sizeof s_alias);
    }
    nfc_transit_parse(&s_tag, s_dump, s_dump_len, &s_transit);
    nfc_card_profile(&s_tag, s_dump, s_dump_len, &s_card_profile);
}
static bool sync_available(void)
{
    return s_saved && s_tag.type == BOARD_NFC_T_CLASSIC && nfc_card_memory_emulatable(&s_tag, s_dump_len);
}

static void sync_use(bool modified)
{
    s_sync_modified = modified && s_sync_shadow;
    memcpy(s_dump, s_sync_modified ? s_modified : s_original, s_dump_len);
    nfc_transit_parse(&s_tag, s_dump, s_dump_len, &s_transit);
    nfc_card_profile(&s_tag, s_dump, s_dump_len, &s_card_profile);
}

static void sync_refresh(bool prefer_modified)
{
    char path[128];
    card_path(path, sizeof path);
    s_sync_shadow = nfc_shadow_load(path, &s_tag, s_original, s_dump_len, s_modified);
    sync_use(prefer_modified);
}

static void sync_loaded(void)
{
    s_sync_notice = 0;
    s_sync_shadow = s_sync_modified = false;
    if (!sync_available()) {
        return;
    }
    memcpy(s_original, s_dump, s_dump_len);
    sync_refresh(true);
}

typedef struct {
    board_nfc_tag_t tag;
    char path[128];
} classic_snapshot_t;

static void sync_snapshot(const uint8_t *data, size_t length, void *context)
{
    classic_snapshot_t *request = context;
    int result = SNAPSHOT_IDLE;
    if (data) {
        result =
            nfc_shadow_save(request->path, &request->tag, data, length) ? SNAPSHOT_SAVED : SNAPSHOT_ERROR;
    }
    free(request);
    __atomic_store_n(&s_snapshot_state, result, __ATOMIC_RELEASE);
}

static bool sync_snapshot_ready(void)
{
    int snapshot = __atomic_load_n(&s_snapshot_state, __ATOMIC_ACQUIRE);
    if (snapshot < SNAPSHOT_SAVED) {
        return false;
    }
    __atomic_store_n(&s_snapshot_state, SNAPSHOT_IDLE, __ATOMIC_RELEASE);
    char path[128];
    card_path(path, sizeof path);
    if (!sync_available() || strcmp(path, s_snapshot_path) != 0) {
        return false;
    }
    if (snapshot == SNAPSHOT_SAVED) {
        sync_refresh(true);
    }
    s_sync_notice = snapshot == SNAPSHOT_SAVED ? T_SYNC_SAVED : T_SYNC_SAVE_ERROR;
    return true;
}

static bool start_emulation(void)
{
    if (s_desfire_emu_protected) {
        bool ok = board_nfc_desfire_emulate_start(
            &s_tag, s_dump, s_dump_len, s_content_request.keys, s_content_request.key_count);
        if (ok) {
            memset(&s_content_request, 0, sizeof s_content_request);
        }
        return ok;
    }
    if (!sync_available() || !board_nfc_classic_emulation_available()) {
        return board_nfc_emulate_start(&s_tag, s_dump, s_dump_len);
    }
    if (__atomic_load_n(&s_snapshot_state, __ATOMIC_ACQUIRE) == SNAPSHOT_PENDING) {
        return false;
    }
    sync_snapshot_ready();
    classic_snapshot_t *request = malloc(sizeof *request);
    if (!request) {
        return false;
    }
    request->tag = s_tag;
    card_path(request->path, sizeof request->path);
    memcpy(s_snapshot_path, request->path, strlen(request->path) + 1);
    __atomic_store_n(&s_snapshot_state, SNAPSHOT_PENDING, __ATOMIC_RELEASE);
    if (board_nfc_emulate_classic_saved(&s_tag, s_dump, s_dump_len, sync_snapshot, request)) {
        return true;
    }
    free(request);
    __atomic_store_n(&s_snapshot_state, SNAPSHOT_IDLE, __ATOMIC_RELEASE);
    return false;
}

static const char *tag_name(const board_nfc_tag_t *tag)
{
    uint8_t type;
    if (tag->type == BOARD_NFC_T_ULTRALIGHT &&
        nfc_ul_model(tag->ultralight_identified, tag->ultralight_type, tag->version, &type)) {
        return nfc_ul_name(type);
    }
    if (tag->kind == BOARD_NFC_V) {
        return flipper_nfc_v_name(tag);
    }
    if (tag->kind == BOARD_NFC_F) {
        return flipper_felica_lite_s(tag) ? "FeliCa Lite-S" : "FeliCa";
    }
    return type_name(tag->type);
}
static const char *card_title(void)
{
    const char *profile = nfc_transit_name(s_transit.profile);
    if (!profile) {
        profile = s_card_profile.name;
    }
    if (s_alias[0]) {
        return s_alias;
    }
    if (profile) {
        return profile;
    }
    return tag_name(&s_tag);
}
/* Claims cover queued and running operations, including native Ultralight and
 * magic sessions; prepared destinations and completed results release them. */
static void activity(void)
{
    const bool busy = s_field || (s_operation != OP_NONE && !s_op_done);
    if (busy) {
        os_chip_claim(OS_CHIP_NFC, "nfc", false);
    } else {
        os_chip_release(OS_CHIP_NFC, "nfc");
    }
}
static void stop_all(void)
{
    if (s_field || s_operation != OP_NONE) {
        board_nfc_stop();
    }
    if (s_operation == OP_TYPE4 || s_operation == OP_DESFIRE_WRITE || s_operation == OP_EMULATE) {
        memset(&s_content_request, 0, sizeof s_content_request);
    }
    if (s_operation == OP_V || (s_operation == OP_WRITE && s_tag.kind == BOARD_NFC_V)) {
        memset(&s_v_keys, 0, sizeof s_v_keys);
    }
    if (s_operation == OP_FELICA) {
        memset(s_ul_key, 0, sizeof s_ul_key);
        s_ul_key_size = 0;
    }
    if (s_operation == OP_ULTRALIGHT && s_ul_unlock_read) {
        memset(s_ul_key, 0, sizeof s_ul_key);
        s_ul_key_size = 0;
        s_ul_unlock_read = false;
    }
    s_field = false;
    s_start_pending = false;
    s_operation = OP_NONE;
    activity();
}
static void read_start(void)
{
    if (!s_field && !s_stopped) {
        s_field = board_nfc_read_start_mode(s_read_mode);
        if (s_field) {
            s_read_since = lv_tick_get();
            s_read_waiting = false;
        }
        activity();
    }
}
static lv_obj_t *text(lv_obj_t *p, const char *s)
{
    return nf_text(p, s, &aether_font_26, NF_TEXT);
}
static lv_obj_t *small(lv_obj_t *p, const char *s)
{
    return nf_text(p, s, &aether_font_20, NF_MUTED);
}
static void heading(lv_obj_t *p, const char *s)
{
    nf_text(p, s, &aether_font_32, NF_TEXT);
}
static lv_obj_t *row(lv_obj_t *p)
{
    return nf_box(p, true, false);
}
static void button(lv_obj_t *p, int id, lv_event_cb_t cb, uint32_t color)
{
    nf_button(p, T(id), cb, color, NULL);
}
static void go_cb(lv_event_t *e)
{
    go((page_t)(uintptr_t)lv_event_get_user_data(e));
}
static void pair(lv_obj_t *p, int a, lv_event_cb_t acb, int b, lv_event_cb_t bcb)
{
    lv_obj_t *r = row(p);
    nf_grow(nf_button(r, T(a), acb, NF_INSET, NULL));
    nf_grow(nf_button(r, T(b), bcb, NF_INSET, NULL));
}
static const char *observed_magic(void)
{
    if (!s_tag.magic_checked) {
        return NULL;
    }
    switch (s_tag.magic_kind) {
    case BOARD_NFC_MAGIC_GEN1A:
        return "Gen1A";
    case BOARD_NFC_MAGIC_GEN1B:
        return "Gen1B";
    case BOARD_NFC_MAGIC_GEN2:
        return "Gen2 / CUID";
    case BOARD_NFC_MAGIC_GEN4:
        return "Gen4 GTU";
    default:
        return NULL;
    }
}
static void magic_label(lv_obj_t *p)
{
    const char *magic = observed_magic();
    char line[64];
    if (magic) {
        snprintf(line, sizeof line, T(T_MAGIC_CARD), magic);
        nf_text(p, line, &aether_font_20, NF_LILAC);
    }
}
static void info(lv_obj_t *p)
{
    lv_obj_t *c = nf_box(p, false, true);
    small(c, T(s_saved ? T_SAVED_CARD : T_FOUND));
    heading(c, card_title());
    char line[128];
    char uid[40];
    uid_text(&s_tag, uid, sizeof uid, true);
    if (s_alias[0] || s_transit.profile || s_card_profile.name) {
        snprintf(line, sizeof line, "%s · %s", tag_name(&s_tag), kind_name(s_tag.kind));
    } else {
        snprintf(line, sizeof line, "%s", kind_name(s_tag.kind));
    }
    small(c, line);
    magic_label(c);
    if (s_tag.kind == BOARD_NFC_F) {
        snprintf(line, sizeof line, "IDm: %s", uid);
        small(c, line);
        snprintf(line, sizeof line, "PMm: %02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X", s_tag.protocol_data[0],
            s_tag.protocol_data[1], s_tag.protocol_data[2], s_tag.protocol_data[3], s_tag.protocol_data[4],
            s_tag.protocol_data[5], s_tag.protocol_data[6], s_tag.protocol_data[7]);
        small(c, line);
        if (flipper_felica_lite_s(&s_tag)) {
            snprintf(line, sizeof line, T(T_FELICA_READ), s_tag.felica_blocks_read);
            small(c, line);
        }
        return;
    }
    small(c, T(T_UID));
    text(c, uid);
    if (s_dump_len && (!flipper_nfc_file_structured(&s_tag) || s_tag.files)) {
        unsigned bytes = flipper_nfc_file_structured(&s_tag) ? s_tag.content_bytes : s_dump_len;
        snprintf(line, sizeof line, T(T_BYTES), (int)bytes);
        small(c, line);
    }
    if (s_tag.kind == BOARD_NFC_V && s_tag.blocks && s_tag.block_size) {
        snprintf(line, sizeof line, T(T_V_BLOCKS), (unsigned)(s_dump_len / s_tag.block_size), s_tag.blocks);
        small(c, line);
        if (s_dump_len != (size_t)s_tag.blocks * s_tag.block_size) {
            small(c, T(T_PARTIAL_READ));
        }
    }
}
static void return_cb(lv_event_t *e)
{
    (void)e;
    if (s_operation == OP_SYNC && !s_sync_update && !s_start_pending && !s_op_done) {
        s_sync_notice = T_SYNC_STOPPED;
    }
    stop_all();
    if (s_op_return == READ) {
        s_stopped = false;
    }
    go(s_op_return);
}
static void save_cb(lv_event_t *e)
{
    (void)e;
    open_name(false);
}
static void rename_cb(lv_event_t *e)
{
    (void)e;
    open_name(true);
}
static void read_tab(lv_event_t *e)
{
    (void)e;
    stop_all();
    s_saved = false;
    s_stopped = false;
    go(READ);
}
static void saved_tab(lv_event_t *e)
{
    (void)e;
    stop_all();
    go(SAVED);
}
static void dictionary_tab(lv_event_t *e)
{
    (void)e;
    if (s_page == DICTIONARY) {
        return;
    }
    stop_all();
    nfc_dict_ui_open();
    go(DICTIONARY);
}
static void another_cb(lv_event_t *e)
{
    (void)e;
    stop_all();
    s_have_tag = false;
    s_saved = false;
    s_stopped = false;
    go(READ);
}
static void memory_cb(lv_event_t *e)
{
    (void)e;
    s_return = s_page;
    s_mem_offset = 0;
    s_memory_scroll = 0;
    s_memory_scroll_page = SIZE_MAX;
    go(MEMORY);
}
static void passport_cb(lv_event_t *e)
{
    (void)e;
    go(PASSPORT);
}
static void passport_done(lv_event_t *e)
{
    (void)e;
    go(RESULT);
}
static void details_cb(lv_event_t *e)
{
    (void)e;
    s_return = s_page;
    go(TECH);
}
static void detail_back(lv_event_t *e)
{
    (void)e;
    go(s_return);
}
static void transit_cb(lv_event_t *e)
{
    (void)e;
    s_return = s_page;
    go(TRANSIT);
}

static int transit_label(nfc_transit_field_t field)
{
    static const int labels[] = {
        [TRANSIT_BALANCE] = T_TRANSIT_BALANCE,
        [TRANSIT_TRIPS_LEFT] = T_TRANSIT_LEFT,
        [TRANSIT_TRIPS_USED] = T_TRANSIT_USED,
        [TRANSIT_WEEKLY] = T_TRANSIT_WEEK,
        [TRANSIT_VALID_FROM] = T_TRANSIT_FROM,
        [TRANSIT_VALID_TO] = T_TRANSIT_TO,
        [TRANSIT_USE_BEFORE] = T_TRANSIT_BEFORE,
        [TRANSIT_EXPIRY] = T_TRANSIT_EXPIRY,
        [TRANSIT_TRANSFER_END] = T_TRANSIT_TRANSFER,
        [TRANSIT_LAST_TRANSACTION] = T_TRANSIT_LAST,
        [TRANSIT_TOP_UP] = T_TRANSIT_TOP_UP,
        [TRANSIT_FARE] = T_TRANSIT_FARE,
        [TRANSIT_LAST_RIDE] = T_TRANSIT_LAST_RIDE,
        [TRANSIT_SALE_DATE] = T_TRANSIT_SALE_DATE,
        [TRANSIT_RIDE] = T_TRANSIT_RIDE,
        [TRANSIT_TRANSACTION] = T_TRANSIT_TRANSACTION,
    };
    return labels[field];
}

static void transit_money(const nfc_transit_row_t *entry, char *buf, size_t cap)
{
    bool euros = s_transit.profile == TRANSIT_ZARAGOZA_BUS || s_transit.profile == TRANSIT_LAZO;
    const char *sign;
    if (entry->number < 0 || ((s_transit.profile == TRANSIT_BIP || euros) && entry->field == TRANSIT_FARE)) {
        sign = "-";
    } else if (entry->field == TRANSIT_TOP_UP) {
        sign = "+";
    } else {
        sign = "";
    }
    uint32_t amount = entry->number < 0 ? 0u - (uint32_t)entry->number : (uint32_t)entry->number;
    if (s_transit.profile == TRANSIT_BIP || s_transit.profile == TRANSIT_TMONEY ||
        s_transit.profile == TRANSIT_JAPAN_IC) {
        const char *currency;
        if (s_transit.profile == TRANSIT_BIP) {
            currency = "CLP";
        } else if (s_transit.profile == TRANSIT_TMONEY) {
            currency = "KRW";
        } else {
            currency = "JPY";
        }
        snprintf(buf, cap, "%s%lu %s", sign, (unsigned long)amount, currency);
        return;
    }
    const char *currency = "RUB";
    switch (s_transit.profile) {
    case TRANSIT_OPAL:
    case TRANSIT_GO_CARD:
    case TRANSIT_SMARTRIDER:
        currency = "AUD";
        break;
    case TRANSIT_CLIPPER:
    case TRANSIT_CHARLIE:
        currency = "USD";
        break;
    case TRANSIT_METROMONEY:
        currency = "GEL";
        break;
    case TRANSIT_OCTOPUS:
        currency = "HKD";
        break;
    case TRANSIT_TIANJIN:
        currency = "CNY";
        break;
    case TRANSIT_RAV_KAV:
        currency = "ILS";
        break;
    case TRANSIT_ZARAGOZA_BUS:
    case TRANSIT_LAZO:
        currency = "EUR";
        break;
    default:
        break;
    }
    /* Zaragoza stores thousandths of a euro. Keep the third digit when needed. */
    unsigned scale = euros && amount % 10 ? 1000 : 100;
    if (euros && scale == 100) {
        amount /= 10;
    }
    snprintf(buf, cap, "%s%lu%c%0*lu %s", sign, (unsigned long)(amount / scale),
        os_i18n_lang() == OS_LANG_EN ? '.' : ',', scale == 1000 ? 3 : 2, (unsigned long)(amount % scale),
        currency);
}

static void transit_value(const nfc_transit_row_t *entry, char *buf, size_t cap)
{
    const nfc_transit_date_t d = entry->date;
    bool money =
        entry->field == TRANSIT_BALANCE || entry->field == TRANSIT_TOP_UP || entry->field == TRANSIT_FARE;
    size_t used = 0;
    if (money) {
        transit_money(entry, buf, cap);
        used = strlen(buf);
    }
    if (d.timed) {
        snprintf(buf + used, cap - used, "%s%04u-%02u-%02u %02u:%02u", used ? "\n" : "", d.year, d.month,
            d.day, d.hour, d.minute);
    } else if (d.year && d.day) {
        snprintf(buf, cap, "%04u-%02u-%02u", d.year, d.month, d.day);
    } else if (d.year) {
        snprintf(buf, cap, "%04u-%02u", d.year, d.month);
    } else if (!money) {
        snprintf(buf, cap, "%ld", (long)entry->number);
    }
}

static void transit_preview(lv_obj_t *parent)
{
    if (!s_transit.count) {
        return;
    }
    const nfc_transit_row_t *entry = &s_transit.rows[0];
    char value[72];
    char line[144];
    transit_value(entry, value, sizeof value);
    snprintf(line, sizeof line, "%s · %s", T(transit_label(entry->field)), value);
    small(parent, line);
}

static void render_transit(void)
{
    info(s_left);
    if (s_transit.profile == TRANSIT_CLIPPER) {
        char title[96];
        snprintf(title, sizeof title, "%s (UTC)", T(T_TRANSIT));
        heading(s_right, title);
    } else {
        heading(s_right, T(T_TRANSIT));
    }
    lv_obj_set_scrollable(s_right, false);
    lv_obj_t *scroll = nf_scroll(s_right);
    const char *profile = nfc_transit_name(s_transit.profile);
    if (s_alias[0] && strcmp(s_alias, profile) != 0) {
        small(scroll, profile);
    }
    if (s_transit.card_number[0]) {
        small(scroll, T(T_TRANSIT_NUMBER));
        text(scroll, s_transit.card_number);
    }
    if (s_transit.profile == TRANSIT_CRTM) {
        char summary[96];
        snprintf(summary, sizeof summary, T(T_FILES_READ), s_tag.files_read, s_tag.files);
        text(scroll, summary);
        if (s_tag.protected_content) {
            small(scroll, T(T_PROTECTED));
        }
    } else if (!s_transit.count && !s_transit.card_number[0]) {
        small(scroll, T(T_TRANSIT_NO_RECORDS));
    }
    static const int titles[] = {
        [TRANSIT_METRO] = T_TRANSIT_METRO,
        [TRANSIT_EDINY] = T_TRANSIT_EDINY,
        [TRANSIT_TAT] = T_TRANSIT_TAT,
        [TRANSIT_GROUND] = T_TRANSIT_GROUND,
        [TRANSIT_PASS_1] = T_TRANSIT_PASS_1,
        [TRANSIT_PASS_2] = T_TRANSIT_PASS_2,
    };
    nfc_transit_section_t section = TRANSIT_MAIN;
    for (unsigned i = 0; i < s_transit.count; i++) {
        const nfc_transit_row_t *entry = &s_transit.rows[i];
        if (entry->section != section) {
            section = entry->section;
            if (section == TRANSIT_PODOROZHNIK_WALLET) {
                heading(scroll, nfc_transit_name(TRANSIT_PODOROZHNIK));
            } else if (section == TRANSIT_TROIKA_WALLET) {
                heading(scroll, nfc_transit_name(TRANSIT_TROIKA));
            } else if (section >= TRANSIT_CALYPSO_PASS_1 && section <= TRANSIT_CALYPSO_PASS_4) {
                char title[64];
                snprintf(title, sizeof title, T(T_TRANSIT_PASS_NUMBER),
                    (unsigned)(section - TRANSIT_CALYPSO_PASS_1 + 1));
                heading(scroll, title);
            } else {
                heading(scroll, T(titles[section]));
            }
        }
        char value[72];
        transit_value(entry, value, sizeof value);
        lv_obj_t *line = row(scroll);
        const char *label = T(transit_label(entry->field));
        char ride_label[96];
        if (entry->agency) {
            const char *agency = nfc_transit_clipper_agency(entry->agency);
            if (agency) {
                snprintf(ride_label, sizeof ride_label, "%s\n%s", label, agency);
            } else {
                snprintf(ride_label, sizeof ride_label, "%s\n#%04X", label, (unsigned)entry->agency);
            }
            label = ride_label;
        }
        nf_grow(small(line, label));
        lv_obj_t *reading = text(line, value);
        nf_grow(reading);
        lv_obj_set_style_text_align(reading, LV_TEXT_ALIGN_RIGHT, 0);
    }
    button(s_right, T_DONE, detail_back, NF_INSET);
}
static void operation_start(operation_t op)
{
    s_op_return = s_page;
    stop_all();
    s_op_done = false;
    s_op_percent = 0;
    s_op_color = NF_MUTED;
    if (op != OP_SYNC) {
        s_sync_op_title = 0;
    }
    int hint_id;
    if (op == OP_SYNC) {
        hint_id = T_SYNC_HOLD;
    } else if (op == OP_DESFIRE_WRITE) {
        hint_id = T_DESFIRE_WRITE_HOLD;
    } else if (op == OP_WRITE) {
        if (s_tag.type == BOARD_NFC_T_ST25TB) {
            hint_id = T_ST25TB_WRITE_HOLD;
        } else {
            hint_id = T_WRITE_HOLD;
        }
    } else if (op == OP_EMULATE) {
        hint_id = T_EMU_HINT;
    } else if (op == OP_FELICA) {
        hint_id = T_FELICA_HOLD;
    } else if (op == OP_ULTRALIGHT && s_ul_unlock_read) {
        hint_id = T_UL_ORIGINAL;
    } else {
        hint_id = T_MFC_HINT;
    }
    s_op_text = T(hint_id);
    s_operation = op;
    s_start_pending = true;
    s_start_at = lv_tick_get();
    activity();
    int next;
    if (op == OP_WRITE || op == OP_SYNC || op == OP_DESFIRE_WRITE) {
        next = WRITE;
    } else if (op == OP_EMULATE) {
        next = EMULATE;
    } else {
        next = CLASSIC;
    }
    go(next);
}
static void write_cb(lv_event_t *e)
{
    (void)e;
    if (s_tag.type == BOARD_NFC_T_ULTRALIGHT) {
        ultralight_key_open(true);
    } else if (flipper_nfc_v_password_supported(&s_tag, 0) || flipper_nfc_v_password_supported(&s_tag, 1)) {
        v_key_open(true, false);
    } else {
        operation_start(OP_WRITE);
    }
}
static void emulate_cb(lv_event_t *e)
{
    (void)e;
    s_desfire_emu_protected = false;
    operation_start(OP_EMULATE);
}
typedef enum {
    SYNC_UPDATE,
    SYNC_WRITE,
    SYNC_DISCARD
} sync_action_t;

static void sync_modal_deleted(lv_event_t *event)
{
    (void)event;
    s_sync_modal = false;
}
static void sync_close(lv_event_t *event)
{
    (void)event;
    os_modal_close();
}
static lv_obj_t *sync_dialog(int title)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    s_sync_modal = true;
    lv_obj_add_event_cb(card, sync_modal_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_pad_row(card, 12, 0);
    heading(card, T(title));
    return card;
}

static void sync_toggle(lv_event_t *event)
{
    (void)event;
    sync_close(NULL);
    sync_use(!s_sync_modified);
    render();
}

static void sync_confirmed(lv_event_t *event)
{
    sync_action_t action = (sync_action_t)(uintptr_t)lv_event_get_user_data(event);
    sync_close(NULL);
    if (!sync_available()) {
        return;
    }
    if (action == SYNC_DISCARD) {
        char path[128];
        card_path(path, sizeof path);
        if (nfc_shadow_discard(path)) {
            sync_refresh(false);
            s_sync_notice = T_SYNC_DISCARDED;
        } else {
            s_sync_notice = T_SYNC_SAVE_ERROR;
        }
        render();
        return;
    }
    if (action == SYNC_WRITE && !s_sync_shadow) {
        return;
    }
    s_sync_update = action == SYNC_UPDATE;
    s_sync_op_title = s_sync_update ? T_SYNC_UPDATE : T_SYNC_WRITE;
    operation_start(OP_SYNC);
}

static void sync_ask(lv_event_t *event)
{
    sync_action_t action = (sync_action_t)(uintptr_t)lv_event_get_user_data(event);
    int title_id;
    if (action == SYNC_DISCARD) {
        title_id = T_SYNC_DISCARD;
    } else if (action == SYNC_UPDATE) {
        title_id = T_SYNC_UPDATE;
    } else {
        title_id = T_SYNC_WRITE;
    }
    lv_obj_t *card = sync_dialog(title_id);
    int confirm_id;
    if (action == SYNC_DISCARD) {
        confirm_id = T_SYNC_DISCARD_CONFIRM;
    } else if (action == SYNC_UPDATE) {
        confirm_id = T_SYNC_UPDATE_CONFIRM;
    } else {
        confirm_id = T_SYNC_WRITE_CONFIRM;
    }
    small(card, T(confirm_id));
    lv_obj_t *actions = row(card);
    nf_grow(nf_button(actions, T(T_CANCEL), sync_close, NF_INSET, NULL));
    nf_grow(nf_button(actions, T(T_SYNC_CONFIRM), sync_confirmed, NF_ACCENT, (void *)(uintptr_t)action));
}

static void sync_menu(lv_event_t *event)
{
    (void)event;
    if (!sync_available()) {
        return;
    }
    int snapshot = __atomic_load_n(&s_snapshot_state, __ATOMIC_ACQUIRE);
    if (snapshot != SNAPSHOT_PENDING && sync_snapshot_ready()) {
        render();
    }
    lv_obj_t *card = sync_dialog(T_SYNC);
    if (snapshot == SNAPSHOT_PENDING) {
        small(card, T(T_SYNC_SAVING));
        button(card, T_DONE, sync_close, NF_INSET);
        return;
    }
    char path[128];
    card_path(path, sizeof path);
    small(card, T(s_sync_modified ? T_SYNC_MODIFIED : T_SYNC_ORIGINAL));
    if (s_sync_notice) {
        small(card, T(s_sync_notice));
    }
    lv_obj_t *first = row(card);
    if (s_sync_shadow) {
        nf_grow(nf_button(first, T(s_sync_modified ? T_SYNC_SHOW_ORIGINAL : T_SYNC_SHOW_MODIFIED),
            sync_toggle, NF_INSET, NULL));
    }
    nf_grow(nf_button(first, T(T_SYNC_UPDATE), sync_ask, NF_INSET, (void *)(uintptr_t)SYNC_UPDATE));
    if (s_sync_shadow || nfc_shadow_exists(path)) {
        lv_obj_t *second = row(card);
        if (s_sync_shadow) {
            nf_grow(nf_button(second, T(T_SYNC_WRITE), sync_ask, NF_TINT, (void *)(uintptr_t)SYNC_WRITE));
        }
        nf_grow(nf_button(second, T(T_SYNC_DISCARD), sync_ask, NF_INSET, (void *)(uintptr_t)SYNC_DISCARD));
    }
    button(card, T_DONE, sync_close, NF_INSET);
}

static int nib(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}
static uint16_t dictionary(void)
{
    return (uint16_t)flipper_nfc_dictionary_classic_keys(s_keys, NFC_DICTIONARY_CLASSIC_LIMIT);
}
static bool magic_source(void)
{
    return flipper_magic_source_valid(&s_tag, s_dump, s_dump_len);
}
static void magic_exit(lv_event_t *e)
{
    (void)e;
    stop_all();
    os_input_hide();
    s_magic_ready = false;
    if (s_magic_return == READ) {
        s_stopped = false;
    }
    go(s_magic_return);
}
static void magic_again(lv_event_t *e)
{
    (void)e;
    stop_all();
    s_magic_ready = s_magic_result = false;
    go(MAGIC);
}
static void magic_stop(lv_event_t *e)
{
    (void)e;
    bool writing = s_operation == OP_MAGIC_CLONE;
    stop_all();
    s_magic_ready = false;
    s_magic_result = writing;
    if (writing) {
        s_magic_report = board_nfc_magic_progress();
        s_magic_report.state = BOARD_NFC_MAGIC_PARTIAL;
    }
    go(MAGIC);
}
static void magic_begin(operation_t operation)
{
    stop_all();
    os_input_hide();
    s_operation = operation;
    s_start_pending = true;
    s_start_at = lv_tick_get();
    s_op_done = false;
    s_op_percent = 0;
    s_op_color = NF_MUTED;
    s_op_text = T(operation == OP_MAGIC_DETECT ? T_MAGIC_DETECTING : T_MAGIC_CLONING);
    s_magic_ready = s_magic_result = false;
    activity();
    go(MAGIC);
}
static void magic_detect(lv_event_t *e)
{
    (void)e;
    if (s_magic_password_field) {
        snprintf(s_magic_password_text, sizeof s_magic_password_text, "%s",
            lv_textarea_get_text(s_magic_password_field));
    }
    bool valid = strlen(s_magic_password_text) == 8;
    for (unsigned i = 0; valid && i < 4; i++) {
        int a = nib(s_magic_password_text[2 * i]);
        int b = nib(s_magic_password_text[2 * i + 1]);
        if (a < 0 || b < 0) {
            valid = false;
        } else {
            s_magic_password[i] = (a << 4) | b;
        }
    }
    if (!valid) {
        if (s_error) {
            lv_label_set_text(s_error, T(T_MAGIC_PASSWORD_ERR));
            lv_obj_set_hidden(s_error, false);
        }
        return;
    }
    s_dictionary_count = dictionary();
    magic_begin(OP_MAGIC_DETECT);
}
static void magic_clone(lv_event_t *e)
{
    (void)e;
    magic_begin(OP_MAGIC_CLONE);
}
static void magic_cb(lv_event_t *e)
{
    (void)e;
    s_magic_return = s_page;
    stop_all();
    s_magic_ready = s_magic_result = false;
    snprintf(s_magic_password_text, sizeof s_magic_password_text, "00000000");
    memset(s_magic_password, 0, 4);
    memset(&s_magic_report, 0, sizeof s_magic_report);
    go(MAGIC);
}
static bool magic_compatible(void)
{
    const board_nfc_magic_target_t *t = &s_magic_report.target;
    if (t->kind == BOARD_NFC_MAGIC_GEN4) {
        return true;
    }
    if (s_tag.type != BOARD_NFC_T_CLASSIC || t->tag.uid_len != s_tag.uid_len ||
        t->tag.blocks != s_tag.blocks) {
        return false;
    }
    return t->kind == BOARD_NFC_MAGIC_GEN2 || t->kind == BOARD_NFC_MAGIC_POSSIBLE_GEN2 ||
           ((t->kind == BOARD_NFC_MAGIC_GEN1A || t->kind == BOARD_NFC_MAGIC_GEN1B) && s_tag.uid_len == 4);
}
static const char *magic_kind(void)
{
    switch (s_magic_report.target.kind) {
    case BOARD_NFC_MAGIC_GEN1A:
        return "Gen1A";
    case BOARD_NFC_MAGIC_GEN1B:
        return "Gen1B";
    case BOARD_NFC_MAGIC_GEN2:
        return "Gen2 / CUID";
    case BOARD_NFC_MAGIC_GEN4:
        return "Gen4 GTU";
    default:
        return "Classic / Gen2?";
    }
}
static void render_magic(void)
{
    lv_obj_t *source = nf_box(s_left, false, true);
    char uid[40];
    uid_text(&s_tag, uid, sizeof uid, true);
    small(source, T(T_MAGIC_SOURCE));
    heading(source, card_title());
    small(source, tag_name(&s_tag));
    text(source, uid);
    nf_text(source, T(T_MAGIC_OVERWRITE), &aether_font_20, NF_WARN);
    if (s_operation == OP_MAGIC_DETECT || s_operation == OP_MAGIC_CLONE) {
        heading(s_right, T(s_operation == OP_MAGIC_DETECT ? T_MAGIC_DETECTING : T_MAGIC_CLONING));
        s_status = small(s_right, s_op_text ? s_op_text : "");
        s_progress = lv_bar_create(s_right);
        lv_obj_set_size(s_progress, LV_PCT(100), 12);
        lv_bar_set_value(s_progress, s_op_percent, LV_ANIM_OFF);
        lv_obj_t *actions = nf_box(s_right, false, false);
        lv_obj_set_flex_grow(actions, 1);
        lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        button(actions, T_STOP, magic_stop, NF_INSET);
        return;
    }
    if (s_magic_ready) {
        lv_obj_t *details = nf_scroll(s_right);
        heading(details, T(T_MAGIC_DETECTED));
        text(details, magic_kind());
        uid_text(&s_magic_report.target.tag, uid, sizeof uid, true);
        text(details, uid);
        if (s_magic_report.target.kind == BOARD_NFC_MAGIC_POSSIBLE_GEN2) {
            small(details, T(T_MAGIC_TENTATIVE));
        }
        bool compatible = magic_compatible();
        if (!compatible) {
            small(details, T(T_MAGIC_INCOMPATIBLE));
        }
        lv_obj_t *r = row(s_right);
        nf_grow(nf_button(r, T(T_MAGIC_OTHER), magic_again, NF_INSET, NULL));
        if (compatible) {
            nf_grow(nf_button(r, T(T_MAGIC_CLONE), magic_clone, NF_TINT, NULL));
        }
        return;
    }
    if (s_magic_result) {
        bool done = s_magic_report.state == BOARD_NFC_MAGIC_DONE;
        int label;
        if (done) {
            label = T_MAGIC_DONE;
        } else if (s_magic_report.state == BOARD_NFC_MAGIC_PARTIAL) {
            label = T_MAGIC_PARTIAL;
        } else if (s_magic_report.state == BOARD_NFC_MAGIC_UNSUPPORTED) {
            label = T_MAGIC_INCOMPATIBLE;
        } else {
            label = T_MAGIC_ERROR;
        }
        nf_text(s_right, T(label), &aether_font_26, done ? NF_GREEN : NF_WARN);
        lv_obj_t *actions = nf_box(s_right, false, false);
        lv_obj_set_flex_grow(actions, 1);
        lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        pair(actions, T_MAGIC_OTHER, magic_again, T_DONE, magic_exit);
        return;
    }
    heading(s_right, T(T_MAGIC_PREPARE));
    small(s_right, T(T_MAGIC_HINT));
    small(s_right, T(T_MAGIC_PASSWORD));
    s_magic_password_field = lv_textarea_create(s_right);
    lv_textarea_set_one_line(s_magic_password_field, true);
    lv_textarea_set_max_length(s_magic_password_field, 8);
    lv_obj_set_size(s_magic_password_field, LV_PCT(100), OS_TOUCH_FLOOR);
    lv_obj_set_style_text_font(s_magic_password_field, &aether_font_26, 0);
    lv_obj_set_style_bg_color(s_magic_password_field, lv_color_hex(NF_CARD), 0);
    lv_obj_set_style_text_color(s_magic_password_field, lv_color_hex(NF_TEXT), 0);
    lv_textarea_set_text(s_magic_password_field, s_magic_password_text);
    os_input_bind(s_magic_password_field);
    os_input_set_autocap(s_magic_password_field, false);
    s_error = nf_text(s_right, "", &aether_font_20, NF_WARN);
    lv_obj_set_hidden(s_error, true);
    button(s_right, T_MAGIC_DETECT, magic_detect, NF_TINT);
}
static bool recoverable(void)
{
    unsigned sectors = nfc_classic_sectors(s_tag.blocks);
    uint64_t mask = sectors ? (UINT64_C(1) << sectors) - 1 : 0;
    return s_tag.type == BOARD_NFC_T_CLASSIC &&
           (!sectors || (s_tag.key_a_mask & mask) != mask || (s_tag.key_b_mask & mask) != mask);
}
static void classic_cb(lv_event_t *e)
{
    (void)e;
    s_recovery = false;
    s_dictionary_count = dictionary();
    operation_start(OP_CLASSIC);
}
static void recover_cb(lv_event_t *e)
{
    (void)e;
    s_recovery = true;
    s_dictionary_count = dictionary();
    operation_start(OP_CLASSIC);
}
static void public_cb(lv_event_t *e)
{
    (void)e;
    s_recovery = false;
    memset(&s_content_request, 0, sizeof s_content_request);
    operation_start(OP_TYPE4);
}
static bool data_card(void)
{
    return s_tag.type == BOARD_NFC_T_ULTRALIGHT || s_tag.type == BOARD_NFC_T_CLASSIC || content_card();
}
static void ultralight_cb(lv_event_t *e)
{
    (void)e;
    ultralight_key_open(false);
}
static void data_actions(lv_obj_t *p)
{
    if (s_tag.type == BOARD_NFC_T_ULTRALIGHT) {
        nf_grow(nf_button(p, T(T_READ_DATA), ultralight_cb, NF_ACCENT, NULL));
        return;
    }
    if (s_tag.type == BOARD_NFC_T_CLASSIC) {
        nf_grow(nf_button(p, T(T_READ_DATA), classic_cb, NF_ACCENT, NULL));
    } else {
        nf_grow(nf_button(p, T(T_READ_PUBLIC), public_cb, NF_ACCENT, NULL));
    }
    if (recoverable()) {
        nf_grow(nf_button(p, T(T_RECOVER_KEYS), recover_cb, NF_INSET, NULL));
    }
}
static bool can_emulate_card(void)
{
    return s_tag.kind == BOARD_NFC_A || flipper_felica_emulatable(&s_tag, s_dump, s_dump_len) ||
           (s_tag.kind == BOARD_NFC_V && board_nfc_v_emulation_available() &&
               nfc_card_memory_emulatable(&s_tag, s_dump_len));
}
static bool v_can_read_with_key(void)
{
    return s_tag.kind == BOARD_NFC_V &&
           (flipper_nfc_v_password_supported(&s_tag, 0) || flipper_nfc_v_password_supported(&s_tag, 2));
}
static void block_read_actions(lv_obj_t *parent)
{
    heading(parent, T(T_MEMORY));
    lv_obj_t *inspect = row(parent);
    if (s_dump_len) {
        nf_grow(nf_button(inspect, T(T_VIEW_MEMORY), memory_cb, NF_INSET, NULL));
    }
    nf_grow(nf_button(inspect, T(T_DETAILS), details_cb, NF_INSET, NULL));
    if (v_can_read_with_key()) {
        nf_grow(nf_button(inspect, T(T_READ_DATA), v_read_cb, NF_INSET, NULL));
    }
    if (flipper_felica_lite_s(&s_tag)) {
        nf_grow(nf_button(inspect, T(T_READ_DATA), ultralight_cb, NF_INSET, NULL));
    }

    lv_obj_t *actions = row(parent);
    nf_grow(nf_button(actions, T(T_SAVE), save_cb, NF_INSET, NULL));
    if (nfc_card_writable(&s_tag, s_dump_len)) {
        nf_grow(nf_button(actions, T(T_WRITE), write_cb, NF_INSET, NULL));
    }
    if (can_emulate_card()) {
        nf_grow(nf_button(actions, T(T_EMULATE), emulate_cb, NF_INSET, NULL));
    }
}
/* A fresh read's actions in the wide layout. */
static void wide_read_actions(lv_obj_t *p)
{
    heading(p, T(data_card() ? T_READ_MEMORY : T_MEMORY));
    lv_obj_t *first = row(p);
    if (data_card()) {
        data_actions(first);
    } else if (s_dump_len) {
        nf_grow(nf_button(first, T(T_VIEW_MEMORY), memory_cb, NF_INSET, NULL));
    }
    nf_grow(nf_button(first, T(T_DETAILS), details_cb, NF_INSET, NULL));
    if (magic_source()) {
        nf_grow(nf_button(first, T(T_MAGIC_CLONE), magic_cb, NF_TINT, NULL));
    }
    if (content_card()) {
        button(p, T_CONTENT_OPTIONS, content_options, NF_TINT);
    }
    if (s_transit.profile) {
        button(p, T_TRANSIT, transit_cb, NF_TINT);
    }
    lv_obj_t *actions = nf_box(p, false, false);
    lv_obj_set_flex_grow(actions, 1);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t *last = row(actions);
    nf_grow(nf_button(last, T(T_SAVE), save_cb, NF_INSET, NULL));
    if (nfc_card_writable(&s_tag, s_dump_len)) {
        nf_grow(nf_button(last, T(T_WRITE), write_cb, NF_INSET, NULL));
    }
    if (can_emulate_card()) {
        nf_grow(nf_button(last, T(T_EMULATE), emulate_cb, NF_INSET, NULL));
    }
}

static void memory_actions(lv_obj_t *p)
{
    if (!s_wide) {
        heading(p, T(T_MEMORY));
    }
    lv_obj_t *r = row(p);
    nf_grow(nf_button(r, T(T_VIEW_MEMORY), memory_cb, NF_INSET, NULL));
    if (s_tag.type == BOARD_NFC_T_ULTRALIGHT || flipper_felica_lite_s(&s_tag)) {
        nf_grow(nf_button(r, T(T_READ_DATA), ultralight_cb, NF_INSET, NULL));
    }
    if (recoverable()) {
        nf_grow(nf_button(r, T(T_RECOVER_KEYS), recover_cb, NF_INSET, NULL));
    }
    if (magic_source()) {
        nf_grow(nf_button(r, T(s_tag.type == BOARD_NFC_T_ULTRALIGHT ? T_MAGIC_CLONE : T_CLONE_MAGIC),
            magic_cb, NF_TINT, NULL));
    }
}

/* Save or rename/delete, then write and emulate. */
static void card_actions(lv_obj_t *p, bool saved)
{
    lv_obj_t *actions = nf_box(p, false, false);
    if (s_tag.kind != BOARD_NFC_V && s_tag.kind != BOARD_NFC_F) {
        lv_obj_set_flex_grow(actions, 1);
    }
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    if (!saved) {
        pair(actions, s_saved ? T_SAVED_OK : T_SAVE, save_cb, T_DETAILS, details_cb);
    } else {
        pair(actions, T_RENAME, rename_cb, T_DELETE, go_cb);
    }
    /* Delete needs a destination; keep the action's explicit callback data. */
    if (saved) {
        lv_obj_t *r = lv_obj_get_child(actions, -1);
        lv_obj_t *del = lv_obj_get_child(r, 1);
        lv_obj_remove_event_cb(del, go_cb);
        lv_obj_add_event_cb(del, go_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)DELETE_CARD);
    }
    lv_obj_t *r = row(actions);
    if (nfc_card_writable(&s_tag, s_dump_len)) {
        nf_grow(nf_button(r, T(T_WRITE), write_cb, NF_INSET, NULL));
    }
    if (can_emulate_card()) {
        nf_grow(nf_button(r, T(T_EMULATE), emulate_cb, NF_INSET, NULL));
    }
    if (!lv_obj_get_child_count(r)) {
        lv_obj_delete(r);
    }
}

static void action_area(lv_obj_t *p, bool saved)
{
    if (!saved && (s_tag.kind == BOARD_NFC_V || flipper_felica_lite_s(&s_tag))) {
        block_read_actions(p);
        return;
    }
    if (s_wide && !saved) {
        wide_read_actions(p);
        return;
    }

    if (!saved && data_card()) {
        heading(p, T(T_READ_MEMORY));
        data_actions(row(p));
    } else if (s_dump_len) {
        memory_actions(p);
    }
    if (saved && sync_available()) {
        button(p, T_SYNC, sync_menu, NF_TINT);
    }
    if (content_card()) {
        button(p, T_CONTENT_OPTIONS, content_options, NF_TINT);
    }
    if (s_transit.profile) {
        button(p, T_TRANSIT, transit_cb, NF_TINT);
    }
    if (v_can_read_with_key()) {
        button(p, T_READ_DATA, v_read_cb, NF_INSET);
    }
    if (!s_dump_len && flipper_felica_lite_s(&s_tag)) {
        button(p, T_READ_DATA, ultralight_cb, NF_INSET);
    }
    card_actions(p, saved);
}
static const char *read_mode_name(board_nfc_read_mode_t mode)
{
    switch (mode) {
    case BOARD_NFC_READ_AUTO:
        return T(T_READ_AUTO);
    case BOARD_NFC_READ_CLASSIC:
        return "MIFARE Classic";
    case BOARD_NFC_READ_ULTRALIGHT:
        return "Ultralight / NTAG";
    case BOARD_NFC_READ_DESFIRE:
        return "DESFire";
    case BOARD_NFC_READ_TYPE4A:
        return T(T_READ_TYPE4A);
    case BOARD_NFC_READ_A:
        return "NFC-A";
    case BOARD_NFC_READ_B:
        return "NFC-B";
    case BOARD_NFC_READ_F:
        return "FeliCa";
    case BOARD_NFC_READ_V:
        return "NFC-V";
    case BOARD_NFC_READ_ST25TB:
        return "ST25TB";
    default:
        return "";
    }
}

static void read_mode_set(board_nfc_read_mode_t mode)
{
    s_read_mode = mode;
    another_cb(NULL);
}

static void read_mode_auto(lv_event_t *e)
{
    (void)e;
    read_mode_set(BOARD_NFC_READ_AUTO);
}
static void read_mode_closed(lv_event_t *e)
{
    (void)e;
    s_read_modal = false;
}
static void read_mode_cancel(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}
static void read_mode_apply(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    if (s_read_choice != s_read_mode) {
        read_mode_set(s_read_choice);
    }
}

static void read_mode_choose(lv_event_t *e)
{
    s_read_choice = (board_nfc_read_mode_t)(uintptr_t)lv_event_get_user_data(e);
    for (unsigned i = 0; i < BOARD_NFC_READ_MODE_COUNT; i++) {
        lv_obj_set_style_bg_color(
            s_read_options[i], lv_color_hex(i == s_read_choice ? NF_TINT : NF_INSET), 0);
    }
}

static void render_read_mode(void)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    s_read_modal = true;
    lv_obj_add_event_cb(card, read_mode_closed, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_pad_all(card, 16, 0);
    lv_obj_set_style_pad_row(card, 8, 0);
    if (s_wide) {
        lv_obj_set_style_max_width(card, 960, 0);
    }
    heading(card, T(T_READ_MODE));
    lv_obj_t *r = card;
    const unsigned columns = s_wide ? 5 : 3;
    for (unsigned i = 0; i < BOARD_NFC_READ_MODE_COUNT; i++) {
        if (i && (i - 1) % columns == 0) {
            r = row(card);
            lv_obj_set_style_pad_column(r, 8, 0);
        }
        lv_obj_t *b = nf_button(r, read_mode_name((board_nfc_read_mode_t)i), read_mode_choose,
            i == s_read_choice ? NF_TINT : NF_INSET, (void *)(uintptr_t)i);
        lv_obj_set_height(b, OS_TOUCH_FLOOR);
        lv_obj_set_style_pad_hor(b, 8, 0);
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &aether_font_20, 0);
        if (i) {
            nf_grow(b);
        }
        s_read_options[i] = b;
    }
    r = row(card);
    nf_grow(nf_button(r, T(T_CANCEL), read_mode_cancel, NF_INSET, NULL));
    nf_grow(nf_button(r, T(T_READ_APPLY), read_mode_apply, NF_ACCENT, NULL));
}

static void read_mode_open(lv_event_t *e)
{
    (void)e;
    s_read_choice = s_read_mode;
    render_read_mode();
}

static void read_mode_button(lv_obj_t *parent)
{
    char label[96];
    snprintf(label, sizeof label, "%s\n%s", T(T_READ_MODE), read_mode_name(s_read_mode));
    lv_obj_t *b = nf_button(parent, label, read_mode_open, NF_INSET, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &aether_font_20, 0);
}

static void read_v_shortcut(lv_obj_t *parent)
{
    lv_obj_t *unlock = nf_button(parent, T(T_V_UNLOCK), v_unlock_cb, NF_BG, NULL);
    lv_obj_set_style_bg_opa(unlock, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(unlock, lv_color_hex(NF_INSET), LV_STATE_PRESSED);
    lv_obj_t *label = lv_obj_get_child(unlock, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(NF_MUTED), 0);
    lv_obj_set_style_text_font(label, &aether_font_20, 0);
}

static void render_read(void)
{
    if (!s_have_tag) {
        lv_obj_t *c = nf_box(s_left, false, false);
        lv_obj_set_height(c, LV_PCT(100));
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        nf_text(c, AETHER_SYM_NFC, &aether_icons_40, NF_LILAC);
        heading(c, T(s_read_waiting ? T_READ_NO_REPLY : T_HINT_TAP));
        if (s_read_mode == BOARD_NFC_READ_AUTO) {
            small(c, T(T_LOOKING));
        } else {
            char hint[96];
            snprintf(hint, sizeof hint, T(T_READ_LOOKING), read_mode_name(s_read_mode));
            small(c, hint);
        }
        read_mode_button(s_right);
        if (s_read_waiting) {
            button(s_right, T_READ_BACK_AUTO, read_mode_auto, NF_INSET);
        } else if (s_read_mode == BOARD_NFC_READ_AUTO) {
            small(s_right, T(T_READ_HYBRID));
        }
        if (s_read_mode != BOARD_NFC_READ_V) {
            return;
        }
        lv_obj_t *footer = nf_box(s_right, false, false);
        if (s_wide) {
            lv_obj_set_flex_grow(footer, 1);
        }
        lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        read_v_shortcut(footer);
        return;
    }
    info(s_left);
    read_mode_button(s_wide ? s_left : s_right);
    action_area(s_right, false);
    if (s_read_mode == BOARD_NFC_READ_V) {
        read_v_shortcut(s_wide ? s_left : s_right);
    }
}
static bool load(const char *name)
{
    char path[128];
    snprintf(path, sizeof path, NFC_DIR "/%s", name);
    if (!nfc_file_load(path, &s_tag, s_dump, sizeof s_dump, &s_dump_len)) {
        return false;
    }
    snprintf(s_filename, sizeof s_filename, "%s", name);
    s_alias[0] = 0;
    if (!nfc_name_load(path, s_alias, sizeof s_alias)) {
        imported_name(name, &s_tag, s_alias, sizeof s_alias);
    }
    nfc_transit_parse(&s_tag, s_dump, s_dump_len, &s_transit);
    nfc_card_profile(&s_tag, s_dump, s_dump_len, &s_card_profile);
    s_saved = s_have_tag = true;
    sync_loaded();
    return true;
}
static void select_card(lv_event_t *e)
{
    const char *name = lv_event_get_user_data(e);
    stop_all();
    if (load(name)) {
        go(s_wide ? SAVED : FILE_VIEW);
    }
}
static int compare_names(const void *a, const void *b)
{
    return strcmp(a, b);
}
/* Whether a directory entry is a card to list: a .nfc file, or a backup whose original is gone, that loads. It goes into names[count]. */
static bool saved_name(const char *d_name, char (*names)[64], int count)
{
    size_t n = strlen(d_name);
    if (n >= sizeof names[0]) {
        return false;
    }
    char candidate[64];
    memcpy(candidate, d_name, n + 1);
    if (n > 8 && !strcmp(candidate + n - 8, ".nfc.bak")) {
        candidate[n - 4] = 0;
        n -= 4;
        char original[128];
        snprintf(original, sizeof original, NFC_DIR "/%s", candidate);
        struct stat st;
        if (!stat(original, &st)) {
            return false;
        }
    }
    if (n < 5 || strcmp(candidate + n - 4, ".nfc") != 0 ||
        !strcasecmp(candidate, NFC_DICTIONARY_ULTRALIGHT_USER_FILE)) {
        return false;
    }
    bool duplicate = false;
    for (int i = 0; i < count; i++) {
        if (!strcmp(candidate, names[i])) {
            duplicate = true;
        }
    }
    if (duplicate) {
        return false;
    }
    char path[128];
    snprintf(path, sizeof path, NFC_DIR "/%s", candidate);
    board_nfc_tag_t tag;
    size_t len;
    if (!nfc_file_load(path, &tag, NULL, NFC_DUMP_MAX, &len)) {
        return false;
    }
    strcpy(names[count], candidate);
    return true;
}

static void saved_row(lv_obj_t *list, char *name)
{
    char path[128];
    char alias[NFC_NAME_CAP];
    char uid[40];
    char meta[160];
    board_nfc_tag_t tag;
    size_t len;
    snprintf(path, sizeof path, NFC_DIR "/%.63s", name);
    if (!nfc_file_load(path, &tag, NULL, NFC_DUMP_MAX, &len)) {
        return;
    }
    alias[0] = 0;
    if (!nfc_name_load(path, alias, sizeof alias)) {
        imported_name(name, &tag, alias, sizeof alias);
    }
    uid_text(&tag, uid, sizeof uid, true);
    lv_obj_t *b = nf_button(list, "", select_card, NF_CARD, name);
    lv_obj_clean(b);
    lv_obj_set_height(b, 112);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(b, 16, 0);
    lv_obj_set_style_pad_row(b, 8, 0);
    lv_obj_t *nm = text(b, alias[0] ? alias : tag_name(&tag));
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(nm, lv_font_get_line_height(&aether_font_26));
    snprintf(meta, sizeof meta, "%s · %s", tag_name(&tag), uid);
    lv_obj_t *sub = small(b, meta);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(sub, lv_font_get_line_height(&aether_font_20));
}

/* The wide layout's preview of the chosen card, and what it can do. */
static void saved_preview(void)
{
    lv_obj_t *nm = nf_text(s_right, card_title(), &aether_font_32, NF_TEXT);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(nm, lv_font_get_line_height(&aether_font_32));
    char uid[40];
    uid_text(&s_tag, uid, sizeof uid, true);
    small(s_right, uid);
    transit_preview(s_right);
    lv_obj_t *r = row(s_right);
    nf_grow(nf_button(r, T(T_OPEN_CARD), go_cb, NF_ACCENT, (void *)(uintptr_t)FILE_VIEW));
    if (s_transit.profile) {
        nf_grow(nf_button(r, T(T_TRANSIT), transit_cb, NF_TINT, NULL));
    } else {
        nf_grow(nf_button(r, T(T_RENAME), rename_cb, NF_INSET, NULL));
        if (magic_source()) {
            nf_grow(nf_button(r, T(T_MAGIC_CLONE), magic_cb, NF_TINT, NULL));
        }
    }
    r = row(s_right);
    if (s_transit.profile) {
        nf_grow(nf_button(r, T(T_RENAME), rename_cb, NF_INSET, NULL));
        if (magic_source()) {
            nf_grow(nf_button(r, T(T_MAGIC_CLONE), magic_cb, NF_TINT, NULL));
        }
        r = row(s_right);
    }
    if (nfc_card_writable(&s_tag, s_dump_len)) {
        nf_grow(nf_button(r, T(T_WRITE), write_cb, NF_INSET, NULL));
    }
    if (can_emulate_card()) {
        nf_grow(nf_button(r, T(T_EMULATE), emulate_cb, NF_INSET, NULL));
    }
    if (!lv_obj_get_child_count(r)) {
        lv_obj_delete(r);
    }
}

static void render_saved(void)
{
    heading(s_left, T(T_SAVED));
    lv_obj_t *list = nf_scroll(s_left);
    EXT_RAM_BSS_ATTR static char names[64][64];
    int count = 0;
    DIR *d = opendir(NFC_DIR);
    struct dirent *de;
    while (d && (de = readdir(d)) && count < 64) {
        if (saved_name(de->d_name, names, count)) {
            count++;
        }
    }
    if (d) {
        closedir(d);
    }
    /* Filename order is deterministic across FAT and the host filesystem. */
    qsort(names, (size_t)count, sizeof names[0], compare_names);
    for (int i = 0; i < count; i++) {
        saved_row(list, names[i]);
    }
    if (!count) {
        heading(list, T(T_EMPTY));
        small(list, T(T_EMPTY_HINT));
    }
    if (s_wide && s_have_tag && s_saved) {
        saved_preview();
    } else {
        small(s_right, T(T_PICK));
        button(s_right, T_READ, read_tab, NF_ACCENT);
    }
}
static size_t memory_bytes(void)
{
    if (flipper_felica_lite_s(&s_tag) && s_dump_len == NFC_F_DUMP_BYTES) {
        return NFC_F_BLOCKS * NFC_F_BLOCK_BYTES;
    }
    return s_dump_len;
}
static size_t felica_hex_row(char *line, size_t capacity, size_t offset)
{
    unsigned slot = offset / NFC_F_BLOCK_BYTES;
    unsigned at = offset % NFC_F_BLOCK_BYTES;
    bool readable = slot != NFC_F_KEY_SLOT && flipper_felica_block_read(s_dump, slot);
    size_t pos = snprintf(line, capacity, "%02X.%02X  ", flipper_felica_address(slot), at);
    for (unsigned i = 0; i < 8; i++) {
        if (readable) {
            pos +=
                snprintf(line + pos, capacity - pos, "%02X ", s_dump[slot * NFC_F_RECORD_BYTES + 2 + at + i]);
        } else {
            pos += snprintf(line + pos, capacity - pos, "-- ");
        }
    }
    return pos;
}
static void prev_memory(lv_event_t *e)
{
    (void)e;
    size_t step = flipper_nfc_file_structured(&s_tag) ? 1 : 64;
    if (s_mem_offset >= step) {
        s_mem_offset -= step;
    }
    render();
}
static void next_memory(lv_event_t *e)
{
    (void)e;
    if (flipper_nfc_file_structured(&s_tag)) {
        if (s_mem_offset + 1 < s_content_pages) {
            s_mem_offset++;
        }
    } else if (s_mem_offset + 64 < memory_bytes()) {
        s_mem_offset += 64;
    }
    render();
}
static unsigned memory_headers(const flipper_nfc_content_t *c)
{
    return c->offset ? 0 : 2u + !c->readable + !!c->record;
}
static void memory_clear(void)
{
    free(s_memory_parts);
    s_memory_parts = NULL;
    s_memory_count = s_memory_capacity = s_memory_rows = 0;
    s_memory_list = NULL;
}
static bool memory_cache(const flipper_nfc_content_t *content, void *context)
{
    (void)context;
    if (s_memory_count == s_memory_capacity) {
        unsigned cap = s_memory_capacity ? s_memory_capacity * 2 : 16;
        memory_part_t *parts = realloc(s_memory_parts, cap * sizeof *parts);
        if (!parts) {
            return false;
        }
        s_memory_parts = parts;
        s_memory_capacity = cap;
    }
    s_memory_parts[s_memory_count++] = (memory_part_t){.content = *content, .first_row = s_memory_rows};
    s_memory_rows += memory_headers(content) + (content->length + 7) / 8;
    return true;
}
static unsigned memory_part_at(unsigned row)
{
    unsigned lo = 0;
    unsigned hi = s_memory_count;
    while (lo + 1 < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (s_memory_parts[mid].first_row <= row) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}
static void memory_remember(void)
{
    s_memory_scroll = lv_obj_get_scroll_y(s_memory_list);
    if (s_memory_scroll < 0) {
        s_memory_scroll = 0;
    }
    unsigned first = (unsigned)s_memory_scroll / MEMORY_ROW_PITCH;
    s_mem_offset = flipper_nfc_file_structured(&s_tag) ? memory_part_at(first) : (first / 8) * 64u;
    s_memory_scroll_page = s_mem_offset;
}
static void memory_scrolled(lv_event_t *e)
{
    /* Rotation can resize and clamp the old viewport before render runs.
     * Retain the last scroll in the original orientation during that gap. */
    if (lv_event_get_target(e) == s_memory_list && s_wide && wide()) {
        memory_remember();
    }
}
/* A structured part's header rows: what it is, its record, how much was captured. */
static void memory_header_text(const flipper_nfc_content_t *entry, unsigned local, char *line, size_t size)
{
    if (local == 0) {
        if (entry->ndef) {
            snprintf(line, size, "%s", T(T_NDEF));
        } else if (entry->iso7816 && !entry->iso_aid_length) {
            snprintf(line, size, "%s", T(T_ISO_DIRECTORY));
        } else if (entry->iso7816) {
            char aid[33] = {0};
            for (unsigned i = 0; i < entry->iso_aid_length; i++) {
                snprintf(aid + i * 2, 3, "%02X", entry->iso_aid[i]);
            }
            snprintf(line, size, T(T_ISO_ENTRY), aid, (unsigned)entry->file);
        } else {
            char aid[7];
            snprintf(aid, sizeof aid, "%02X%02X%02X", entry->application[0], entry->application[1],
                entry->application[2]);
            snprintf(line, size, T(T_ENTRY), aid, (unsigned)entry->file);
        }
    } else if (entry->record && local == 1) {
        snprintf(line, size, T(T_ISO_RECORD), (unsigned)entry->record);
    } else if (local == 1u + !!entry->record) {
        snprintf(line, size, T(T_DATA_COUNT), (unsigned)entry->captured, (unsigned)entry->declared);
    } else {
        snprintf(line, size, "%s", T(T_PROTECTED));
    }
}
/* Eight bytes of memory as hex, "--" for an unread Classic sector. */
static void memory_hex_text(
    const flipper_nfc_content_t *entry, size_t offset, size_t first, size_t end, char *line, size_t size)
{
    size_t at = (size_t)snprintf(line, size, "%04X  ", (unsigned)offset);
    for (size_t j = first; j < first + 8 && j < end; j++) {
        if (!entry && s_tag.type == BOARD_NFC_T_CLASSIC &&
            !nfc_classic_valid(s_tag.valid_blocks, (unsigned)(j / 16))) {
            at += (size_t)snprintf(line + at, size - at, "-- ");
        } else {
            at += (size_t)snprintf(line + at, size - at, "%02X ", entry ? entry->data[j] : s_dump[j]);
        }
    }
}
static void memory_row(lv_obj_t *parent, int index, void *context)
{
    (void)context;
    char line[160] = {0};
    bool metadata = false;
    const flipper_nfc_content_t *entry = NULL;
    size_t offset = (size_t)index * 8;
    size_t first = offset;
    size_t end = s_dump_len;
    if (flipper_nfc_file_structured(&s_tag) && s_memory_count) {
        unsigned part = memory_part_at((unsigned)index);
        unsigned local = (unsigned)index - s_memory_parts[part].first_row;
        entry = &s_memory_parts[part].content;
        unsigned headers = memory_headers(entry);
        if (local < headers) {
            metadata = true;
            memory_header_text(entry, local, line, sizeof line);
        } else {
            first = (local - headers) * 8;
            offset = entry->offset + first;
            end = entry->length;
        }
    }
    if (flipper_felica_lite_s(&s_tag)) {
        felica_hex_row(line, sizeof line, offset);
    } else if (!metadata) {
        memory_hex_text(entry, offset, first, end, line, sizeof line);
    }
    lv_obj_t *label = metadata ? small(parent, line) : text(parent, line);
    lv_obj_set_height(label, MEMORY_ROW_HEIGHT);
    lv_label_set_long_mode(label, metadata ? LV_LABEL_LONG_MODE_SCROLL_CIRCULAR : LV_LABEL_LONG_MODE_CLIP);
}
typedef struct {
    lv_obj_t *parent;
    unsigned count;
} ndef_view_t;

static void render_ndef_record(nfc_ndef_kind_t kind, const char *value, void *context)
{
    ndef_view_t *view = context;
    if (view->count == 16) {
        small(view->parent, T(T_NDEF_MORE));
    } else if (view->count < 16) {
        if (!view->count) {
            heading(view->parent, T(T_NDEF));
        }
        lv_obj_t *record = nf_box(view->parent, false, false);
        lv_obj_set_style_pad_row(record, 2, 0);
        static const int labels[] = {T_NDEF_TEXT, T_NDEF_URI, T_NDEF_CONTACT, T_NDEF_WIFI, T_NDEF_BLUETOOTH,
            T_NDEF_ANDROID, T_NDEF_CALENDAR, T_NDEF_TARGET, T_NDEF_HANDOVER};
        small(record, T(labels[kind]));
        text(record, value);
    }
    view->count++;
}

static void render_iso_app(
    const uint8_t *aid, size_t aid_size, const uint8_t *label, size_t label_size, void *context)
{
    ndef_view_t *view = context;
    if (view->count++ >= 16) {
        return;
    }
    char value[33] = {0};
    char name[49] = {0};
    for (size_t i = 0; i < aid_size; i++) {
        snprintf(value + i * 2, 3, "%02X", aid[i]);
    }

    for (size_t i = 0; i < label_size && i < sizeof name - 1; i++) {
        name[i] = label[i] >= 32 && label[i] < 127 ? label[i] : '?';
    }
    if (name[0]) {
        small(view->parent, name);
    }
    text(view->parent, value);
}

static void render_iso_directory(lv_obj_t *parent)
{
    if (s_tag.type != BOARD_NFC_T_TYPE4 || !s_tag.files_read) {
        return;
    }
    /* Add the title before the entries, discarding the section for other files. */
    lv_obj_t *section = nf_box(parent, false, false);
    heading(section, T(T_ISO_DIRECTORY));
    ndef_view_t view = {.parent = section};
    if (!flipper_nfc_file_iso_directory(s_dump, s_dump_len, render_iso_app, &view)) {
        lv_obj_delete(section);
    } else if (view.count > 16) {
        small(section, T(T_NDEF_MORE));
    } else if (!view.count) {
        small(section, T(T_NO_PUBLIC_FILES));
    }
}

static void render_lds(lv_obj_t *parent)
{
    if (s_tag.type != BOARD_NFC_T_TYPE4 || !s_tag.files_read) {
        return;
    }
    flipper_nfc_lds_t info;
    if (!flipper_nfc_file_lds(s_dump, s_dump_len, &info)) {
        return;
    }
    heading(parent, T(T_LDS_INDEX));
    char line[24];
    snprintf(line, sizeof line, "LDS %.2s.%s", info.lds, info.lds + 2);
    small(parent, line);
    snprintf(line, sizeof line, "Unicode %.2s.%.2s.%s", info.unicode, info.unicode + 2, info.unicode + 4);
    small(parent, line);
    char groups[128];
    size_t used = 0;
    for (unsigned i = 0; i < 16; i++) {
        if (info.data_groups & (1u << i)) {
            used += (size_t)snprintf(groups + used, sizeof groups - used, "%sDG%u", used ? " · " : "", i + 1);
        }
    }
    text(parent, groups);
}

static void passport_field(lv_obj_t *column, int label, const char *value)
{
    lv_obj_t *field = nf_box(column, false, false);
    lv_obj_set_style_pad_row(field, 2, 0);
    small(field, T(label));
    os_ui_label_scroll_circular(text(field, *value ? value : "—"));
}

/* One authenticity check: its name and what it found. */
static void passport_check(lv_obj_t *parent, int label, uint8_t check)
{
    static const int states[] = {
        T_CHECK_NOT_DONE, T_CHECK_OK, T_CHECK_FAILED, T_CHECK_UNKNOWN, T_CHECK_UNSUPPORTED};
    static const uint32_t colors[] = {NF_MUTED, NF_GREEN, NF_RED, NF_WARN, NF_MUTED};
    const unsigned state = check < sizeof states / sizeof *states ? check : NFC_CHECK_NOT_DONE;
    lv_obj_t *line = row(parent);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    /* nf_text labels are full width; in a row the name takes what the state
     * leaves, and the state keeps its own width. */
    lv_obj_t *name = small(line, T(label));
    lv_obj_set_width(name, 1);
    nf_grow(name);
    lv_obj_t *value = nf_text(line, T(states[state]), &aether_font_20, colors[state]);
    lv_obj_set_width(value, LV_SIZE_CONTENT);
}

/* ICAO 9303-11: the data is the issuer's when the hashes match the signed
 * security object and its signer chains to the country's CSCA; the chip is
 * the original when it also passes Chip Authentication. */
static void passport_verdict(lv_obj_t *parent)
{
    const uint8_t checks[] = {s_passport.hashes, s_passport.signature, s_passport.csca, s_passport.chip};
    bool failed = false;
    for (unsigned i = 0; i < sizeof checks; i++) {
        failed = failed || checks[i] == NFC_CHECK_FAILED;
    }
    const bool data = s_passport.hashes == NFC_CHECK_OK && s_passport.signature == NFC_CHECK_OK &&
                      s_passport.csca == NFC_CHECK_OK;
    int verdict = T_VERDICT_UNVERIFIED;
    uint32_t color = NF_WARN;
    if (failed) {
        verdict = T_VERDICT_FAKE;
        color = NF_RED;
    } else if (data && s_passport.chip == NFC_CHECK_OK) {
        verdict = T_VERDICT_GENUINE;
        color = NF_GREEN;
    } else if (data) {
        verdict = T_VERDICT_DATA;
        color = NF_GREEN;
    }
    lv_obj_t *box = nf_box(parent, false, true);
    lv_obj_set_style_pad_all(box, 10, 0);
    lv_obj_set_style_pad_row(box, 8, 0);
    nf_text(box, T(verdict), &aether_font_26, color);
    passport_check(box, T_CHECK_HASHES, s_passport.hashes);
    passport_check(box, T_CHECK_SIGNATURE, s_passport.signature);
    passport_check(box, T_CHECK_CSCA, s_passport.csca);
    if (s_passport.csca_name[0]) {
        small(box, s_passport.csca_name);
    }
    passport_check(box, T_CHECK_CHIP, s_passport.chip);
}

static void render_passport(void)
{
    if (s_wide) {
        lv_obj_set_style_pad_ver(s_root, 12, 0);
        lv_obj_set_style_pad_row(s_root, 10, 0);
    }
    heading(s_root, T(s_passport.id_card ? T_ID_CARD : T_PASSPORT));
    lv_obj_t *scroll = nf_scroll(s_root);
    lv_obj_t *card = nf_box(scroll, true, true);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_t *photo = nf_box(card, false, false);
    lv_obj_set_width(photo, NFC_PASSPORT_PHOTO_WIDTH);
    lv_obj_set_style_pad_row(photo, 4, 0);
    if (s_passport.pixels) {
        s_passport_portrait = (lv_image_dsc_t){
            .header = {.magic = LV_IMAGE_HEADER_MAGIC,
                .cf = LV_COLOR_FORMAT_RGB565,
                .w = s_passport.width,
                .h = s_passport.height,
                .stride = s_passport.width * 2},
            .data_size = s_passport.bytes,
            .data = s_passport.pixels,
        };
        s_passport_image = lv_image_create(photo);
        lv_image_set_src(s_passport_image, &s_passport_portrait);
        small(photo, T(T_PASSPORT_PHOTO));
    } else {
        small(photo, T(T_PASSPORT_NO_PHOTO));
    }

    lv_obj_t *fields = nf_box(card, false, false);
    lv_obj_set_style_pad_row(fields, 10, 0);
    nf_grow(fields);
    const char sex[] = {s_passport.sex, 0};
    int labels[8] = {T_PASSPORT_GIVEN, T_PASSPORT_SURNAME, T_PASSPORT_NATIONALITY,
        s_passport.id_card ? T_PASSPORT_DOCUMENT : T_PASSPORT_NUMBER, T_PASSPORT_BIRTH, T_PASSPORT_EXPIRY};
    const char *values[8] = {s_passport.given, s_passport.surname, s_passport.nationality, s_passport.number,
        s_passport.birth, s_passport.expiry};
    unsigned count = 6;
    if (s_passport.personal[0]) {
        labels[count] = T_PASSPORT_PERSONAL;
        values[count++] = s_passport.personal;
    }
    if (s_passport.sex) {
        labels[count] = T_PASSPORT_SEX;
        values[count++] = sex;
    }
    for (unsigned i = 0; i < count;) {
        if (s_wide) {
            lv_obj_t *pair = row(fields);
            for (unsigned j = 0; j < 2; j++, i++) {
                lv_obj_t *column = nf_box(pair, false, false);
                nf_grow(column);
                if (i < count) {
                    passport_field(column, labels[i], values[i]);
                }
            }
        } else {
            passport_field(fields, labels[i], values[i]);
            i++;
        }
    }
    passport_verdict(scroll);
    lv_obj_t *actions = row(s_root);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *done = nf_button(actions, T(T_DONE), passport_done, NF_INSET, NULL);
    if (s_wide) {
        lv_obj_set_width(done, LV_PCT(34));
        lv_obj_set_height(done, OS_TOUCH_FLOOR);
    }
}

static bool render_ndef(lv_obj_t *parent)
{
    ndef_view_t view = {.parent = parent};
    if (s_tag.type == BOARD_NFC_T_TYPE4 && s_tag.files_read) {
        size_t length = 0;
        uint8_t *payload = flipper_nfc_file_ndef(s_dump, s_dump_len, &length);
        nfc_ndef_each(payload, length, render_ndef_record, &view);
        free(payload);
    } else {
        nfc_ndef_memory(&s_tag, s_dump, s_dump_len, render_ndef_record, &view);
    }
    return view.count > 0;
}
static void render_card_profile(lv_obj_t *parent)
{
    static const int labels[] = {
        [NFC_CARD_ACCESS_CODE] = T_PROFILE_ACCESS,
        [NFC_CARD_CHECKSUM] = T_PROFILE_CHECKSUM,
        [NFC_CARD_NUMBER] = T_TRANSIT_NUMBER,
        [NFC_CARD_VALUE] = T_PROFILE_VALUE,
        [NFC_CARD_FIGURE] = T_PROFILE_FIGURE,
        [NFC_CARD_FACILITY] = T_PROFILE_FACILITY,
        [NFC_CARD_ISSUE] = T_PROFILE_ISSUE,
        [NFC_CARD_BITS] = T_PROFILE_BITS,
        [NFC_CARD_BALANCE] = T_TRANSIT_BALANCE,
        [NFC_CARD_PREVIOUS_BALANCE] = T_PROFILE_PREVIOUS_BALANCE,
        [NFC_CARD_ROOM] = T_PROFILE_ROOM,
        [NFC_CARD_START] = T_TRANSIT_FROM,
        [NFC_CARD_END] = T_TRANSIT_TO,
        [NFC_CARD_RIDES] = T_TRANSIT_LEFT,
        [NFC_CARD_PRODUCTION] = T_PROFILE_PRODUCTION,
        [NFC_CARD_OPERATIONS] = T_PROFILE_OPERATIONS,
        [NFC_CARD_HISTORY] = T_TRANSIT_TRANSACTION,
        [NFC_CARD_TYPE] = T_PROFILE_TYPE,
    };
    if (!s_card_profile.count) {
        return;
    }
    heading(parent, s_card_profile.name);
    for (unsigned i = 0; i < s_card_profile.count; i++) {
        lv_obj_t *record = nf_box(parent, false, false);
        lv_obj_set_style_pad_row(record, 2, 0);
        small(record, T(labels[s_card_profile.rows[i].field]));
        text(record, s_card_profile.rows[i].value);
    }
}
static void render_memory_wide(void)
{
    bool structured = flipper_nfc_file_structured(&s_tag);
    heading(s_left, T(structured ? T_CONTENT : T_MEMORY));
    if (structured && !flipper_nfc_file_content_each(s_dump, s_dump_len, memory_cache, NULL)) {
        memory_clear();
    }
    unsigned count = structured ? s_memory_rows : (unsigned)((memory_bytes() + 7) / 8);
    s_content_pages = s_memory_count;
    s_memory_list = os_list_create(s_left);
    os_list_set_virtual(s_memory_list, MEMORY_ROW_HEIGHT);
    os_list_set(s_memory_list, (int)count, memory_row, NULL);
    if (!count) {
        small(s_left, T(structured ? T_NO_PUBLIC_FILES : T_NO_DUMP));
    }
    unsigned first;
    if (structured) {
        if (s_mem_offset < s_memory_count) {
            first = s_memory_parts[s_mem_offset].first_row;
        } else {
            first = 0;
        }
    } else {
        first = (unsigned)(s_mem_offset / 8);
    }
    lv_obj_update_layout(s_memory_list);
    lv_obj_scroll_to_y(s_memory_list,
        s_memory_scroll_page == s_mem_offset ? s_memory_scroll : (int32_t)(first * MEMORY_ROW_PITCH),
        LV_ANIM_OFF);
    lv_obj_add_event_cb(s_memory_list, memory_scrolled, LV_EVENT_SCROLL, NULL);
    lv_obj_set_scrollable(s_right, false);
    lv_obj_t *summary = nf_scroll(s_right);
    render_card_profile(summary);
    render_ndef(summary);
    render_iso_directory(summary);
    render_lds(summary);
    info(summary);
    lv_obj_set_style_pad_row(lv_obj_get_child(summary, 0), 8, 0);
    button(s_right, T_DONE, detail_back, NF_INSET);
}
/* The structured part at the page offset: its header lines, then its bytes into hex. */
static size_t structured_memory(lv_obj_t *scroll, bool decoded, char *hex, size_t size)
{
    size_t o = 0;
    flipper_nfc_content_t entry;
    if (flipper_nfc_file_content(s_dump, s_dump_len, (unsigned)s_mem_offset, &entry, &s_content_pages)) {
        char line[128];
        if (entry.ndef) {
            if (!decoded) {
                heading(scroll, T(T_NDEF));
            }
        } else if (entry.iso7816 && !entry.iso_aid_length) {
            text(scroll, T(T_ISO_DIRECTORY));
        } else if (entry.iso7816) {
            char aid[33] = {0};
            for (unsigned i = 0; i < entry.iso_aid_length; i++) {
                snprintf(aid + i * 2, 3, "%02X", entry.iso_aid[i]);
            }
            snprintf(line, sizeof line, T(T_ISO_ENTRY), aid, (unsigned)entry.file);
            text(scroll, line);
        } else {
            char aid[8];
            snprintf(aid, sizeof aid, "%02X%02X%02X", entry.application[0], entry.application[1],
                entry.application[2]);
            snprintf(line, sizeof line, T(T_ENTRY), aid, (unsigned)entry.file);
            text(scroll, line);
        }
        if (entry.record) {
            snprintf(line, sizeof line, T(T_ISO_RECORD), (unsigned)entry.record);
            small(scroll, line);
        }
        snprintf(line, sizeof line, T(T_DATA_COUNT), (unsigned)entry.captured, (unsigned)entry.declared);
        small(scroll, line);
        if (!entry.readable) {
            small(scroll, T(T_PROTECTED));
        }
        for (size_t i = 0; i < entry.length; i += 8) {
            o += (size_t)snprintf(hex + o, size - o, "%04X  ", (unsigned)(entry.offset + i));
            for (size_t j = i; j < i + 8 && j < entry.length; j++) {
                o += (size_t)snprintf(hex + o, size - o, "%02X ", entry.data[j]);
            }
            o += (size_t)snprintf(hex + o, size - o, "\n");
        }
    } else {
        small(scroll, T(T_NO_PUBLIC_FILES));
    }
    return o;
}
/* Sixty-four bytes of raw memory from the page offset, as hex rows. */
static size_t raw_memory(char *hex, size_t size)
{
    size_t o = 0;
    size_t end = s_mem_offset + 64;
    if (end > memory_bytes()) {
        end = memory_bytes();
    }
    for (size_t i = s_mem_offset; i < end; i += 8) {
        if (flipper_felica_lite_s(&s_tag)) {
            o += felica_hex_row(hex + o, size - o, i);
            o += (size_t)snprintf(hex + o, size - o, "\n");
            continue;
        }
        o += (size_t)snprintf(hex + o, size - o, "%04X  ", (unsigned)i);
        for (size_t j = i; j < i + 8 && j < end; j++) {
            if (s_tag.type == BOARD_NFC_T_CLASSIC &&
                !nfc_classic_valid(s_tag.valid_blocks, (unsigned)(j / 16))) {
                o += (size_t)snprintf(hex + o, size - o, "-- ");
            } else {
                o += (size_t)snprintf(hex + o, size - o, "%02X ", s_dump[j]);
            }
        }
        o += (size_t)snprintf(hex + o, size - o, "\n");
    }
    return o;
}
static void render_memory(void)
{
    if (s_wide) {
        render_memory_wide();
        return;
    }
    bool structured = flipper_nfc_file_structured(&s_tag);
    heading(s_left, T(structured ? T_CONTENT : T_MEMORY));
    lv_obj_t *scroll = nf_scroll(s_left);
    char hex[640];
    size_t o = 0;
    if (!s_mem_offset) {
        render_card_profile(scroll);
    }
    bool decoded = !s_mem_offset && render_ndef(scroll);
    if (!s_mem_offset) {
        render_iso_directory(scroll);
        render_lds(scroll);
    }
    if (structured) {
        o = structured_memory(scroll, decoded, hex, sizeof hex);
    } else {
        o = raw_memory(hex, sizeof hex);
    }
    if (o) {
        text(scroll, hex);
    }
    /* Portrait keeps its paged memory controls. */
    info(s_wide ? nf_scroll(s_right) : s_right);
    lv_obj_t *actions = nf_box(s_right, false, false);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    pair(actions, T_PREVIOUS, prev_memory, T_NEXT, next_memory);
    button(actions, T_DONE, detail_back, NF_INSET);
}
static void render_tech(void)
{
    info(s_left);
    lv_obj_t *c = nf_box(s_right, false, true);
    char line[80];
    heading(c, T(T_DETAILS));
    if (s_tag.kind == BOARD_NFC_A) {
        snprintf(line, sizeof line, "%s: %04X / %02X", T(T_ATQA), s_tag.atqa, s_tag.sak);
        text(c, line);
    }
    snprintf(line, sizeof line, "%s: %s", T(T_TECH), kind_name(s_tag.kind));
    text(c, line);
    if (s_tag.kind == BOARD_NFC_V) {
        snprintf(line, sizeof line, T(T_V_BLOCKS),
            s_tag.block_size ? (unsigned)(s_dump_len / s_tag.block_size) : 0, s_tag.blocks);
        text(c, line);
        snprintf(
            line, sizeof line, "DSFID: %02X · AFI: %02X · IC: %02X", s_tag.dsfid, s_tag.afi, s_tag.ic_ref);
        small(c, line);
        unsigned locked = 0;
        for (unsigned i = 0; i < s_tag.v_security_count; i++) {
            if (s_tag.v_security[i] & 1) {
                locked++;
            }
        }
        snprintf(line, sizeof line, T(T_V_LOCKS), locked, s_tag.v_security_count);
        small(c, line);
        if (s_tag.slix_system_info) {
            snprintf(line, sizeof line, T(T_V_PROTECTION), s_tag.slix_condition, s_tag.slix_pointer);
            small(c, line);
        }
        if (s_tag.slix_signature) {
            small(c, T(T_V_SIGNATURE));
        }
        if (s_tag.slix_identified && s_tag.slix_type == 3 && s_dump_len >= 320) {
            snprintf(line, sizeof line, T(T_V_COUNTER), (unsigned)(s_dump[316] | s_dump[317] << 8));
            small(c, line);
        }
    }
    if (recoverable()) {
        button(s_right, T_RECOVER_KEYS, recover_cb, NF_ACCENT);
    }
    if (magic_source()) {
        pair(s_right, T_CLONE_MAGIC, magic_cb, T_DONE, detail_back);
    } else {
        button(s_right, T_DONE, detail_back, NF_INSET);
    }
}
static void op_screen(int title_id)
{
    if (s_operation == OP_V && s_v_hidden) {
        heading(s_left, T(T_V_UNLOCK));
        small(s_left, T(T_V_SINGLE));
    } else {
        info(s_left);
    }
    if (s_recovery && s_page == CLASSIC) {
        small(s_left, T(T_RECOVERY_HINT));
    }
    heading(s_right, T(s_recovery && s_page == CLASSIC ? T_RECOVER_KEYS : title_id));

    s_status = nf_text(s_right, s_op_text ? s_op_text : "", &aether_font_26, s_op_color);
    if (s_page == EMULATE && s_tag.type == BOARD_NFC_T_DESFIRE && s_tag.applications) {
        small(s_right, T(s_desfire_emu_protected ? T_DESFIRE_EMU_PROTECTED : T_DESFIRE_EMU_PUBLIC));
    }
    if (s_page == EMULATE && s_tag.kind == BOARD_NFC_A && s_tag.ndef_captured) {
        small(s_right, T(T_NDEF_EMU));
    }
    if (s_page != EMULATE) {
        s_progress = lv_bar_create(s_right);
        lv_obj_set_size(s_progress, LV_PCT(100), 12);
        lv_bar_set_range(s_progress, 0, 100);
        lv_bar_set_value(s_progress, s_op_percent, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_progress, lv_color_hex(NF_EDGE), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_progress, lv_color_hex(NF_ACCENT), LV_PART_INDICATOR);
        lv_obj_set_style_border_width(s_progress, 0, LV_PART_MAIN);
    }
    lv_obj_t *actions = nf_box(s_right, false, false);
    lv_obj_set_flex_grow(actions, 1);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    button(actions,
        s_page == EMULATE || s_page == CLASSIC || s_operation == OP_SYNC || s_operation == OP_DESFIRE_WRITE
            ? T_STOP
            : T_DONE,
        return_cb, NF_INSET);
}
static void ultralight_result(void)
{
    info(s_left);
    lv_obj_set_style_pad_row(lv_obj_get_child(s_left, 0), 8, 0);
    lv_obj_set_clickable(s_left, true);
    lv_obj_set_scrollable(s_left, true);
    lv_obj_set_scroll_dir(s_left, LV_DIR_VER);
    small(s_left, T(s_dump_len == s_tag.blocks * 4u ? T_COMPLETE : T_PARTIAL_READ));
    char line[64];
    snprintf(line, sizeof line, T(T_UL_PAGES), (unsigned)(s_dump_len / 4), s_tag.blocks);
    small(s_left, line);
    if (s_ul_report.key_found) {
        small(s_left, T(T_UL_DICT_FOUND));
    } else if (s_ul_report.exhausted) {
        small(s_left, T(T_UL_DICT_EMPTY));
    }
    heading(s_right, T(T_MEMORY));
    lv_obj_t *r = row(s_right);
    nf_grow(nf_button(r, T(T_VIEW_MEMORY), memory_cb, NF_INSET, NULL));
    nf_grow(nf_button(r, T(T_SAVE), save_cb, NF_ACCENT, NULL));
    if (magic_source()) {
        nf_grow(nf_button(r, T(T_MAGIC_CLONE), magic_cb, NF_TINT, NULL));
    }
    r = row(s_right);
    nf_grow(nf_button(r, T(T_READ_DATA), ultralight_cb, NF_INSET, NULL));
    if (nfc_card_writable(&s_tag, s_dump_len)) {
        nf_grow(nf_button(r, T(T_WRITE), write_cb, NF_INSET, NULL));
    }
    nf_grow(nf_button(r, T(T_AGAIN), another_cb, NF_INSET, NULL));
}

/* A structured card (DESFire, Type 4): its applications, files and content actions. */
static void structured_result(void)
{
    lv_obj_set_clickable(s_left, true);
    lv_obj_set_scrollable(s_left, true);
    lv_obj_set_scroll_dir(s_left, LV_DIR_VER);
    lv_obj_t *c = nf_box(s_left, false, true);
    lv_obj_set_style_pad_row(c, 8, 0);
    char summary[96];
    char uid[40];
    heading(c, card_title());
    if (s_alias[0]) {
        small(c, tag_name(&s_tag));
    }
    uid_text(&s_tag, uid, sizeof uid, true);
    text(c, uid);
    snprintf(summary, sizeof summary, T(T_APPLICATIONS), s_tag.applications, s_tag.files);
    text(c, summary);
    snprintf(summary, sizeof summary, T(T_FILES_READ), s_tag.files_read, s_tag.files);
    small(c, summary);
    if (s_tag.protected_content) {
        small(c, T(T_PROTECTED));
    }
    if (s_passport.surname[0]) {
        button(c, s_passport.id_card ? T_ID_CARD : T_PASSPORT, passport_cb, NF_TINT);
    }
    transit_preview(c);
    const bool ndef = s_tag.kind == BOARD_NFC_A && s_tag.ndef_captured;
    lv_obj_t *options = ndef && s_wide ? s_left : s_right;
    heading(s_right, T(T_CONTENT));
    pair(s_right, T_VIEW_MEMORY, memory_cb, T_SAVE, save_cb);
    if (s_transit.profile) {
        pair(options, T_TRANSIT, transit_cb, T_CONTENT_OPTIONS, content_options);
    } else {
        button(options, T_CONTENT_OPTIONS, content_options, NF_TINT);
    }
    if ((s_tag.type == BOARD_NFC_T_DESFIRE && s_tag.applications) || ndef) {
        pair(s_right, T_EMULATE, emulate_cb, T_AGAIN, another_cb);
    } else {
        button(s_right, T_AGAIN, another_cb, NF_INSET);
    }
}

static void classic_summary(lv_obj_t *c, int opened)
{
    char line[96];
    /* Found keys do not prove that every block was read. */
    bool complete = s_tag.blocks > 0 && s_dump_len == (size_t)s_tag.blocks * 16;
    for (unsigned block = 0; block < s_tag.blocks; block++) {
        if (!nfc_classic_valid(s_tag.valid_blocks, block)) {
            complete = false;
        }
    }
    small(c, T(complete ? T_COMPLETE : T_PARTIAL_READ));
    if (s_recovery) {
        snprintf(line, sizeof line, T(T_RECOVERY_FOUND), s_report_recovered);
        small(c, line);
        if (s_report_external) {
            small(c, T(T_RECOVERY_EXTERNAL));
        }
        if (!opened) {
            small(c, T(T_RECOVERY_NEEDS_KEY));
        }
    }
}

static void classic_wide_actions(int opened)
{
    if (!opened) {
        small(s_right, T(T_MFC_NONE));
    } else {
        lv_obj_t *r = row(s_right);
        nf_grow(nf_button(r, T(T_VIEW_MEMORY), memory_cb, NF_INSET, NULL));
        nf_grow(nf_button(r, T(T_SAVE), save_cb, NF_ACCENT, NULL));
        if (magic_source()) {
            nf_grow(nf_button(r, T(T_MAGIC_CLONE), magic_cb, NF_TINT, NULL));
        }
    }
    lv_obj_t *r = row(s_right);
    if (nfc_card_writable(&s_tag, s_dump_len)) {
        nf_grow(nf_button(r, T(T_WRITE), write_cb, NF_INSET, NULL));
    }
    if (recoverable()) {
        nf_grow(nf_button(r, T(T_RECOVER_KEYS), recover_cb, NF_INSET, NULL));
    }
    nf_grow(nf_button(r, T(T_AGAIN), another_cb, NF_INSET, NULL));
    if (s_transit.profile) {
        button(s_right, T_TRANSIT, transit_cb, NF_TINT);
    }
}

static void render_result(void)
{
    if (s_tag.kind == BOARD_NFC_V || flipper_felica_lite_s(&s_tag)) {
        info(s_left);
        action_area(s_right, false);
        return;
    }
    if (s_tag.type == BOARD_NFC_T_ULTRALIGHT) {
        ultralight_result();
        return;
    }
    if (flipper_nfc_file_structured(&s_tag)) {
        structured_result();
        return;
    }

    char line[96];
    int opened = __builtin_popcountll(s_key_a | s_key_b);
    lv_obj_t *c = nf_box(s_left, false, true);
    snprintf(line, sizeof line, T(T_MFC_OPENED), opened, s_sectors);
    heading(c, line);
    magic_label(c);
    if (s_transit.profile) {
        text(c, nfc_transit_name(s_transit.profile));
        transit_preview(c);
    }
    classic_summary(c, opened);
    lv_obj_t *scroll = nf_scroll(s_left);
    for (unsigned sector = 0; sector < s_sectors; sector++) {
        snprintf(line, sizeof line, "%02u  %s", sector,
            T(((s_key_a | s_key_b) >> sector) & 1 ? T_SECTOR_OPEN : T_SECTOR_CLOSED));
        small(scroll, line);
    }
    if (s_wide) {
        classic_wide_actions(opened);
        return;
    }
    if (!opened) {
        small(s_right, T(T_MFC_NONE));
    } else {
        lv_obj_t *r = row(s_right);
        nf_grow(nf_button(r, T(T_VIEW_MEMORY), memory_cb, NF_INSET, NULL));
        nf_grow(nf_button(r, T(T_SAVE), save_cb, NF_ACCENT, NULL));
        if (magic_source()) {
            nf_grow(nf_button(r, T(T_MAGIC_CLONE), magic_cb, NF_TINT, NULL));
        }
    }
    lv_obj_t *r = row(s_right);
    if (nfc_card_writable(&s_tag, s_dump_len)) {
        nf_grow(nf_button(r, T(T_WRITE), write_cb, NF_INSET, NULL));
    }
    if (recoverable()) {
        nf_grow(nf_button(r, T(T_RECOVER_KEYS), recover_cb, NF_INSET, NULL));
    }
    if (!lv_obj_get_child_count(r)) {
        lv_obj_delete(r);
    }
    if (s_transit.profile) {
        pair(s_right, T_TRANSIT, transit_cb, T_AGAIN, another_cb);
    } else {
        button(s_right, T_AGAIN, another_cb, NF_INSET);
    }
}
static void ultralight_key_cancel(lv_event_t *e)
{
    (void)e;
    if (s_ul_key_field) {
        lv_textarea_set_text(s_ul_key_field, "");
    }
    memset(s_ul_key_text, 0, sizeof s_ul_key_text);
    os_input_hide();
    go(s_ul_return);
}
static void ultralight_dictionary(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    memset(s_ul_key, 0, sizeof s_ul_key);
    s_ul_key_size = 0;
    s_ul_key_text[0] = 0;
    if (s_ul_key_field) {
        lv_textarea_set_text(s_ul_key_field, "");
    }
    page_t back = s_ul_return;
    s_recovery = false;
    s_ul_dictionary = true;
    operation_start(OP_ULTRALIGHT);
    s_op_return = back;
}
static void ultralight_key_commit(lv_event_t *e)
{
    (void)e;
    const char *value = lv_textarea_get_text(s_ul_key_field);
    size_t n = strlen(value);
    const bool felica = flipper_felica_lite_s(&s_tag);
    bool ok = felica ? n == 32 : n == 0 || n == 8 || n == 32;
    for (size_t i = 0; i < n; i++) {
        if (nib(value[i]) < 0) {
            ok = false;
        }
    }
    if (!ok) {
        lv_label_set_text(s_error, T(felica ? T_FELICA_KEY_HINT : T_UL_KEY_ERROR));
        lv_obj_set_hidden(s_error, false);
        lv_obj_scroll_to_view(s_error, LV_ANIM_OFF);
        return;
    }
    memset(s_ul_key, 0, sizeof s_ul_key);
    s_ul_key_size = n / 2;
    for (size_t i = 0; i < n / 2; i++) {
        s_ul_key[i] = (uint8_t)((nib(value[i * 2]) << 4) | nib(value[i * 2 + 1]));
    }
    if (felica) {
        lv_textarea_set_text(s_ul_key_field, "");
        memset(s_ul_key_text, 0, sizeof s_ul_key_text);
    } else {
        snprintf(s_ul_key_text, sizeof s_ul_key_text, "%s", value);
    }
    os_input_hide();
    page_t back = s_ul_return;
    s_ul_dictionary = false;
    s_recovery = false;
    int next_op;
    if (felica) {
        next_op = OP_FELICA;
    } else if (s_ul_writing) {
        next_op = OP_WRITE;
    } else {
        next_op = OP_ULTRALIGHT;
    }
    operation_start(next_op);
    s_op_return = back;
}
static void ultralight_key_open(bool writing)
{
    s_ul_return = s_page;
    s_ul_writing = writing;
    s_ul_key_text[0] = 0;
    s_ul_key_size = 0;
    memset(s_ul_key, 0, sizeof s_ul_key);
    s_ul_dictionary = false;
    s_ul_report = (board_nfc_ultralight_progress_t){0};
    stop_all();
    go(UL_KEY);
}

static void ul_unlock_options(lv_event_t *e)
{
    (void)e;
    if (s_ul_key_field) {
        lv_textarea_set_text(s_ul_key_field, "");
    }
    memset(s_ul_key_text, 0, sizeof s_ul_key_text);
    os_input_hide();
    go(UL_UNLOCK);
}

static void ul_unlock_back(lv_event_t *e)
{
    (void)e;
    go(UL_KEY);
}

static void ul_unlock_read(void)
{
    s_ul_key_size = 4;
    s_ul_dictionary = false;
    s_recovery = false;
    s_ul_unlock_read = true;
    operation_start(OP_ULTRALIGHT);
    s_op_return = UL_UNLOCK;
}

static void ul_derive(lv_event_t *e)
{
    nfc_ul_profile_t profile = (nfc_ul_profile_t)(uintptr_t)lv_event_get_user_data(e);
    if (flipper_ul_derive_password(&s_tag, profile, s_ul_key)) {
        ul_unlock_read();
    }
}

static void ul_reader_start(lv_event_t *e)
{
    (void)e;
    stop_all();
    s_ul_capture = BOARD_NFC_DATA_READING;
    s_operation = OP_UL_CAPTURE;
    s_op_done = false;
    s_start_pending = true;
    s_start_at = lv_tick_get();
    activity();
    go(UL_READER);
}

static void ul_reader_exit(lv_event_t *e)
{
    (void)e;
    stop_all();
    memset(s_ul_key, 0, sizeof s_ul_key);
    s_ul_key_size = 0;
    s_ul_capture = BOARD_NFC_DATA_IDLE;
    go(UL_UNLOCK);
}

static void ul_reader_continue(lv_event_t *e)
{
    (void)e;
    if (s_ul_capture == BOARD_NFC_DATA_DONE) {
        ul_unlock_read();
    }
}

static void render_ul_unlock(void)
{
    info(s_left);
    heading(s_right, T(T_UL_UNLOCK));
    lv_obj_set_scrollable(s_right, false);
    lv_obj_t *methods = nf_scroll(s_right);
    uint8_t type = 0;
    if (flipper_ul_capture_ready(&s_tag, s_dump, s_dump_len)) {
        button(methods, T_UL_READER, ul_reader_start, NF_INSET);
    }
    if (flipper_ul_pwd_model(&s_tag, &type) && (type == 5 || type == 6)) {
        small(methods, T(T_UL_PROFILE_HINT));
        nf_button(methods, T(type == 6 ? T_UL_AMIIBO : T_UL_XIAOMI), ul_derive, NF_INSET,
            (void *)(uintptr_t)(type == 6 ? NFC_UL_AMIIBO : NFC_UL_XIAOMI));
    }
    button(s_right, T_CANCEL, ul_unlock_back, NF_INSET);
}

static void render_ul_reader(void)
{
    info(s_left);
    heading(s_right, T(T_UL_READER));
    lv_obj_set_scrollable(s_right, false);
    lv_obj_t *status = nf_scroll(s_right);
    if (s_ul_capture == BOARD_NFC_DATA_DONE) {
        text(status, T(T_UL_CAPTURED));
        small(status, T(T_UL_ORIGINAL));
        pair(s_right, T_CANCEL, ul_reader_exit, T_READ_DATA, ul_reader_continue);
    } else {
        text(status, T(s_ul_capture == BOARD_NFC_DATA_ERROR ? T_UL_CAPTURE_ERR : T_UL_READER_HOLD));
        button(s_right, T_CANCEL, ul_reader_exit, NF_INSET);
    }
}

static void render_ultralight_key(void)
{
    const bool felica = flipper_felica_lite_s(&s_tag);
    info(s_left);
    heading(s_right, T(felica ? T_FELICA_KEY : T_UL_KEY));
    lv_obj_set_scrollable(s_right, false);
    lv_obj_t *fields = nf_scroll(s_right);
    small(fields, T(felica ? T_FELICA_KEY_HINT : T_UL_KEY_HINT));
    s_ul_key_field = lv_textarea_create(fields);
    lv_textarea_set_one_line(s_ul_key_field, true);
    lv_textarea_set_max_length(s_ul_key_field, 32);
    lv_textarea_set_text(s_ul_key_field, s_ul_key_text);
    if (felica) {
        lv_textarea_set_password_mode(s_ul_key_field, true);
    } else {
        lv_textarea_set_placeholder_text(s_ul_key_field, T(T_UL_PUBLIC));
    }
    lv_obj_set_size(s_ul_key_field, LV_PCT(100), OS_TOUCH_FLOOR);
    lv_obj_set_style_text_font(s_ul_key_field, &aether_font_26, 0);
    lv_obj_set_style_bg_color(s_ul_key_field, lv_color_hex(NF_CARD), 0);
    lv_obj_set_style_text_color(s_ul_key_field, lv_color_hex(NF_TEXT), 0);
    os_input_bind(s_ul_key_field);
    os_input_set_autocap(s_ul_key_field, false);
    small(fields, T(T_UL_PRESENT));
    s_error = nf_text(fields, "", &aether_font_20, NF_WARN);
    lv_obj_set_hidden(s_error, true);
    uint8_t type = 0;
    if (!s_ul_writing && flipper_ul_pwd_model(&s_tag, &type) &&
        (type == 5 || type == 6 || flipper_ul_capture_ready(&s_tag, s_dump, s_dump_len))) {
        button(fields, T_UL_UNLOCK, ul_unlock_options, NF_TINT);
    }
    lv_obj_t *actions = nf_box(s_right, false, false);
    if (!s_ul_writing && s_tag.ultralight_identified && s_tag.ultralight_type == 2) {
        button(actions, T_UL_DICT, ultralight_dictionary, NF_ACCENT);
    }
    pair(actions, T_CANCEL, ultralight_key_cancel, s_ul_writing ? T_WRITE : T_READ_DATA,
        ultralight_key_commit);
}
static void content_fields_save(void)
{
    if (s_content_pin_field) {
        snprintf(
            s_content_pin_text, sizeof s_content_pin_text, "%s", lv_textarea_get_text(s_content_pin_field));
    }
    if (s_content_ref_field) {
        snprintf(
            s_content_ref_text, sizeof s_content_ref_text, "%s", lv_textarea_get_text(s_content_ref_field));
    }
    if (s_content_aid_field) {
        snprintf(
            s_content_aid_text, sizeof s_content_aid_text, "%s", lv_textarea_get_text(s_content_aid_field));
    }
    if (s_content_extra_field) {
        snprintf(s_content_extra_text, sizeof s_content_extra_text, "%s",
            lv_textarea_get_text(s_content_extra_field));
    }
    if (s_content_key_field) {
        snprintf(
            s_content_key_text, sizeof s_content_key_text, "%s", lv_textarea_get_text(s_content_key_field));
    }
    if (s_content_number_field) {
        snprintf(s_content_number_text, sizeof s_content_number_text, "%s",
            lv_textarea_get_text(s_content_number_field));
    }
    if (s_content_file_field) {
        snprintf(s_content_file_text, sizeof s_content_file_text, "%s",
            lv_textarea_get_text(s_content_file_field));
    }
    if (s_content_offset_field) {
        snprintf(s_content_offset_text, sizeof s_content_offset_text, "%s",
            lv_textarea_get_text(s_content_offset_field));
    }
    if (s_content_payload_field) {
        snprintf(s_content_payload_text, sizeof s_content_payload_text, "%s",
            lv_textarea_get_text(s_content_payload_field));
    }
}
static void content_forget(void)
{
    if (s_content_pin_field) {
        lv_textarea_set_text(s_content_pin_field, "");
    }
    memset(s_content_pin_text, 0, sizeof s_content_pin_text);
    if (s_content_extra_field) {
        lv_textarea_set_text(s_content_extra_field, "");
    }
    memset(s_content_extra_text, 0, sizeof s_content_extra_text);
    if (s_content_key_field) {
        lv_textarea_set_text(s_content_key_field, "");
    }
    if (s_content_payload_field) {
        lv_textarea_set_text(s_content_payload_field, "");
    }
    memset(s_content_key_text, 0, sizeof s_content_key_text);
    memset(s_content_payload_text, 0, sizeof s_content_payload_text);
}
static void content_cancel(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    content_forget();
    memset(&s_content_request, 0, sizeof s_content_request);
    go(s_content_return);
}
static bool parse_hex(const char *value, uint8_t *out, size_t min, size_t max, size_t *length)
{
    size_t n = strlen(value);
    if (n % 2 || n < min * 2 || n > max * 2) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (nib(value[i]) < 0) {
            return false;
        }
    }
    for (size_t i = 0; i < n / 2; i++) {
        out[i] = (nib(value[2 * i]) << 4) | nib(value[2 * i + 1]);
    }
    if (length) {
        *length = n / 2;
    }
    return true;
}
static bool parse_desfire_extra_keys(size_t key_size)
{
    const char *entry = s_content_extra_text;
    unsigned used = 1u << s_content_request.keys[0].number;
    while (*entry) {
        if (*entry < '0' || *entry > '9') {
            return false;
        }
        char *separator;
        unsigned long number = strtoul(entry, &separator, 10);
        if (*separator != '=' || number > 13 || (used & (1u << number))) {
            return false;
        }
        entry = separator + 1;
        size_t length = strcspn(entry, ",");
        if (length != 2 * key_size) {
            return false;
        }
        nfc_desfire_key_t *key = &s_content_request.keys[s_content_request.key_count];
        memcpy(key->application, s_content_request.keys[0].application, sizeof key->application);
        key->cipher = s_content_request.keys[0].cipher;
        key->number = number;
        for (size_t i = 0; i < key_size; i++) {
            int high = nib(entry[2 * i]);
            int low = nib(entry[2 * i + 1]);
            if (high < 0 || low < 0) {
                return false;
            }
            key->bytes[i] = (uint8_t)((high << 4) | low);
        }
        used |= 1u << number;
        s_content_request.key_count++;
        entry += length;
        if (*entry == ',') {
            entry++;
            if (!*entry) {
                return false;
            }
        }
    }
    return true;
}

static bool parse_bac_mrz(const char *text, uint8_t mrz[NFC_ISO_BAC_MRZ_SIZE])
{
    const size_t length = strlen(text);
    if (length == 44) {
        memcpy(mrz, text, 10);
        memcpy(mrz + 10, text + 13, 7);
        memcpy(mrz + 17, text + 21, 7);
    } else if (length == NFC_ISO_BAC_MRZ_SIZE) {
        memcpy(mrz, text, length);
    } else {
        return false;
    }
    return flipper_passport_mrz_check(mrz, 9, false) && flipper_passport_mrz_check(mrz + 10, 6, true) &&
           flipper_passport_mrz_check(mrz + 17, 6, true);
}

/* The DESFire key (and, for a write, the file range and bytes) from the form. */
static bool desfire_request(bool writing, bool emulating, int *error)
{
    bool valid = true;
    nfc_desfire_key_t *key = &s_content_request.keys[0];
    if (writing) {
        key->cipher = NFC_DESFIRE_AES_EV2;
    } else if (emulating) {
        key->cipher = s_content_emu_cipher;
    } else {
        key->cipher = s_content_cipher;
    }
    const unsigned sizes[] = {8, 16, 24, 16, 16};
    char *end = NULL;
    unsigned long number = strtoul(s_content_number_text, &end, 10);
    valid = s_content_number_text[0] && end && !*end && number <= 13 &&
            (unsigned)key->cipher < sizeof sizes / sizeof *sizes &&
            parse_hex(s_content_aid_text, key->application, 3, 3, NULL) &&
            parse_hex(s_content_key_text, key->bytes, sizes[key->cipher], sizes[key->cipher], NULL);
    if (valid && writing) {
        uint8_t file;
        uint8_t offset[3];
        size_t length;
        valid = (key->application[0] | key->application[1] | key->application[2]) &&
                parse_hex(s_content_file_text, &file, 1, 1, NULL) && file <= 31 &&
                parse_hex(s_content_offset_text, offset, 3, 3, NULL) &&
                parse_hex(
                    s_content_payload_text, s_content_request.write_data, 1, NFC_DESFIRE_WRITE_MAX, &length);
        if (valid) {
            s_content_request.write_file = file;
            s_content_request.write_length = length;
            s_content_request.write_offset = (uint32_t)offset[0] << 16 | (uint32_t)offset[1] << 8 | offset[2];
        }
    }
    key->number = number;
    if (valid) {
        s_content_request.key_count = 1;
        if (emulating && !parse_desfire_extra_keys(sizes[key->cipher])) {
            valid = false;
            *error = T_DESFIRE_EXTRA_ERROR;
        }
    }
    return valid;
}

/* The ISO 7816 application, file and optional PIN from the form. */
static bool iso_request(int *error)
{
    bool valid = true;
    uint8_t file[2];
    size_t n = 0;
    valid = parse_hex(s_content_aid_text, s_content_request.iso_aid, 5, 16, &n) &&
            parse_hex(s_content_file_text, file, 2, 2, NULL);
    if (valid) {
        s_content_request.iso_aid_length = n;
        s_content_request.iso_file = (uint16_t)file[0] << 8 | file[1];
        if (s_content_pin_text[0] || s_content_ref_text[0]) {
            valid = parse_hex(s_content_ref_text, &s_content_request.iso_pin_ref, 1, 1, NULL) &&
                    parse_hex(s_content_pin_text, s_content_request.iso_pin, 1, NFC_ISO_PIN_MAX, &n);
            if (valid) {
                s_content_request.iso_pin_length = n;
            } else {
                *error = T_CONTENT_PIN_ERROR;
            }
        }
    }
    return valid;
}

/* The BAC MRZ or the PACE CAN from the form. */
static bool passport_request(int *error)
{
    bool valid = true;
    bool pace = s_content_mode == CONTENT_PACE;
    s_content_request.iso_pace = pace;
    valid = parse_bac_mrz(s_content_key_text, s_content_request.iso_bac_mrz);
    if (pace && strlen(s_content_key_text) == sizeof s_content_request.iso_pace_can &&
        strspn(s_content_key_text, "0123456789") == sizeof s_content_request.iso_pace_can) {
        memcpy(s_content_request.iso_pace_can, s_content_key_text, sizeof s_content_request.iso_pace_can);
        valid = true;
    }
    *error = pace ? T_CONTENT_PACE_ERROR : T_CONTENT_BAC_ERROR;
    return valid;
}

static void content_commit(lv_event_t *e)
{
    (void)e;
    content_fields_save();
    memset(&s_content_request, 0, sizeof s_content_request);
    bool valid = true;
    const bool writing = s_content_mode == CONTENT_WRITE;
    const bool emulating = s_content_mode == CONTENT_EMULATE;
    int error;
    if (writing) {
        error = T_DESFIRE_WRITE_INPUT;
    } else if (s_content_mode == CONTENT_DESFIRE || emulating) {
        error = T_CONTENT_KEY_ERROR;
    } else {
        error = T_CONTENT_ISO_ERROR;
    }
    if (s_content_mode == CONTENT_DESFIRE || writing || emulating) {
        valid = desfire_request(writing, emulating, &error);
    } else if (s_content_mode == CONTENT_ISO) {
        valid = iso_request(&error);
    } else if (s_content_mode == CONTENT_DIRECTORY) {
        s_content_request.iso_directory = true;
    } else if (s_content_mode == CONTENT_BAC || s_content_mode == CONTENT_PACE) {
        valid = passport_request(&error);
    }
    if (!valid) {
        memset(&s_content_request, 0, sizeof s_content_request);
        lv_label_set_text(s_error, T(error));
        lv_obj_set_hidden(s_error, false);
        lv_obj_scroll_to_view(s_error, LV_ANIM_OFF);
        return;
    }
    content_forget();
    os_input_hide();
    page_t back = s_content_return;
    s_recovery = false;
    s_desfire_emu_protected = emulating;
    int next_op;
    if (writing) {
        next_op = OP_DESFIRE_WRITE;
    } else if (emulating) {
        next_op = OP_EMULATE;
    } else {
        next_op = OP_TYPE4;
    }
    operation_start(next_op);
    s_op_return = back;
}
static const content_mode_t *content_methods(unsigned *count)
{
    static const content_mode_t a[] = {
        CONTENT_PUBLIC, CONTENT_DESFIRE, CONTENT_ISO, CONTENT_DIRECTORY, CONTENT_BAC, CONTENT_PACE};
    static const content_mode_t b[] = {
        CONTENT_PUBLIC, CONTENT_ISO, CONTENT_DIRECTORY, CONTENT_BAC, CONTENT_PACE};
    static const content_mode_t df[] = {CONTENT_PUBLIC, CONTENT_DESFIRE, CONTENT_ISO, CONTENT_WRITE,
        CONTENT_DIRECTORY, CONTENT_BAC, CONTENT_PACE, CONTENT_EMULATE};
    static const content_mode_t df_unstable[] = {CONTENT_PUBLIC, CONTENT_DESFIRE, CONTENT_ISO,
        CONTENT_DIRECTORY, CONTENT_BAC, CONTENT_PACE, CONTENT_EMULATE};
    if (s_tag.kind == BOARD_NFC_B) {
        *count = sizeof b / sizeof *b;
        return b;
    }
    if (s_tag.type == BOARD_NFC_T_DESFIRE && s_tag.applications) {
        if (s_tag.uid_len == 7) {
            *count = sizeof df / sizeof *df;
            return df;
        }
        *count = sizeof df_unstable / sizeof *df_unstable;
        return df_unstable;
    }
    if (s_tag.type == BOARD_NFC_T_DESFIRE && s_tag.uid_len == 7) {
        *count = sizeof df / sizeof *df - 1;
        return df;
    }
    *count = sizeof a / sizeof *a;
    return a;
}
static void content_mode_changed(lv_event_t *e)
{
    content_fields_save();
    unsigned selected = lv_dropdown_get_selected(lv_event_get_target(e));
    unsigned count;
    const content_mode_t *methods = content_methods(&count);
    if (selected < count) {
        if (s_content_mode != methods[selected] &&
            (s_content_mode == CONTENT_BAC || s_content_mode == CONTENT_PACE ||
                methods[selected] == CONTENT_BAC || methods[selected] == CONTENT_PACE ||
                s_content_mode == CONTENT_EMULATE || methods[selected] == CONTENT_EMULATE)) {
            content_forget();
        }
        s_content_mode = methods[selected];
        s_relayout = true;
    }
}
static void content_cipher_changed(lv_event_t *e)
{
    unsigned selected = lv_dropdown_get_selected(lv_event_get_target(e));
    if (s_content_mode == CONTENT_EMULATE) {
        s_content_emu_cipher = selected;
    } else {
        s_content_cipher = selected;
    }
}
static lv_obj_t *content_dropdown(lv_obj_t *p, const char *options, unsigned selected, lv_event_cb_t cb)
{
    lv_obj_t *dd = lv_dropdown_create(p);
    lv_obj_set_size(dd, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(dd, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_font(dd, &aether_icons_20, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(dd, lv_color_hex(NF_CARD), 0);
    lv_obj_set_style_text_color(dd, lv_color_hex(NF_TEXT), 0);
    lv_dropdown_set_symbol(dd, AETHER_SYM_DOWN);
    lv_dropdown_set_options(dd, options);
    lv_dropdown_set_selected(dd, selected);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_SELECTED);
    lv_obj_set_style_text_line_space(list, 64, LV_PART_MAIN);
    lv_obj_add_event_cb(dd, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return dd;
}
static lv_obj_t *content_field(
    lv_obj_t *p, int label, const char *value, unsigned max, bool secret, bool number)
{
    small(p, T(label));
    lv_obj_t *field = lv_textarea_create(p);
    lv_textarea_set_one_line(field, true);
    lv_textarea_set_max_length(field, max);
    lv_textarea_set_text(field, value);
    lv_textarea_set_password_mode(field, secret);
    lv_obj_set_size(field, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(field, &aether_font_26, 0);
    lv_obj_set_style_bg_color(field, lv_color_hex(NF_CARD), 0);
    lv_obj_set_style_text_color(field, lv_color_hex(NF_TEXT), 0);
    if (number) {
        os_input_bind_number(field);
    } else {
        os_input_bind(field);
        os_input_set_autocap(field, false);
    }
    return field;
}
static void v_fields_save(void)
{
    for (unsigned i = 0; i < 3; i++) {
        if (s_v_fields[i]) {
            snprintf(s_v_text[i], sizeof s_v_text[i], "%s", lv_textarea_get_text(s_v_fields[i]));
        }
    }
}
static void v_forget(void)
{
    for (unsigned i = 0; i < 3; i++) {
        if (s_v_fields[i]) {
            lv_textarea_set_text(s_v_fields[i], "");
        }
    }
    memset(s_v_text, 0, sizeof s_v_text);
}
static void v_cancel(lv_event_t *e)
{
    (void)e;
    v_forget();
    memset(&s_v_keys, 0, sizeof s_v_keys);
    os_input_hide();
    go(s_v_return);
}
static void v_commit(lv_event_t *e)
{
    (void)e;
    v_fields_save();
    memset(&s_v_keys, 0, sizeof s_v_keys);
    bool valid = true;
    for (unsigned i = 0; i < 3; i++) {
        if (s_v_text[i][0]) {
            uint8_t bytes[4];
            if (!parse_hex(s_v_text[i], bytes, 4, 4, NULL)) {
                valid = false;
                break;
            }
            s_v_keys.mask |= 1u << i;
            s_v_keys.passwords[i] =
                (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3];
        }
    }
    if (s_v_hidden && !(s_v_keys.mask & 4)) {
        valid = false;
    }
    if (!valid) {
        memset(&s_v_keys, 0, sizeof s_v_keys);
        lv_label_set_text(s_error, T(T_V_ERROR));
        lv_obj_set_hidden(s_error, false);
        lv_obj_scroll_to_view(s_error, LV_ANIM_OFF);
        return;
    }
    v_forget();
    os_input_hide();
    page_t back = s_v_return;
    s_recovery = false;
    operation_start(s_v_writing ? OP_WRITE : OP_V);
    s_op_return = back;
}
static void v_key_open(bool writing, bool hidden)
{
    s_v_return = s_page;
    stop_all();
    s_v_writing = writing;
    s_v_hidden = hidden;
    memset(&s_v_keys, 0, sizeof s_v_keys);
    memset(s_v_text, 0, sizeof s_v_text);
    go(V_KEY);
}
static void render_v_key(void)
{
    if (s_v_hidden) {
        heading(s_left, T(T_V_UNLOCK));
        small(s_left, T(T_V_SINGLE));
    } else {
        info(s_left);
    }
    heading(s_right, T(T_V_KEYS));
    lv_obj_set_scrollable(s_right, false);
    lv_obj_t *fields = nf_scroll(s_right);
    small(fields, T(T_V_HINT));
    if (!s_v_hidden && flipper_nfc_v_password_supported(&s_tag, 0)) {
        s_v_fields[0] = content_field(fields, T_V_READ, s_v_text[0], 8, true, false);
    }
    if (s_v_writing && flipper_nfc_v_password_supported(&s_tag, 1)) {
        s_v_fields[1] = content_field(fields, T_V_WRITE, s_v_text[1], 8, true, false);
    }
    if (!s_v_writing && (s_v_hidden || flipper_nfc_v_password_supported(&s_tag, 2))) {
        s_v_fields[2] = content_field(fields, T_V_PRIVACY, s_v_text[2], 8, true, false);
    }
    if (!s_v_hidden) {
        small(fields, T(T_V_SINGLE));
    }
    s_error = nf_text(fields, "", &aether_font_20, NF_WARN);
    lv_obj_set_hidden(s_error, true);
    pair(s_right, T_CANCEL, v_cancel, s_v_writing ? T_WRITE : T_READ_DATA, v_commit);
}
static void content_options(lv_event_t *e)
{
    (void)e;
    s_content_return = s_page;
    stop_all();
    memset(&s_content_request, 0, sizeof s_content_request);
    s_content_extra_text[0] = 0;
    s_content_aid_text[0] = s_content_key_text[0] = s_content_file_text[0] = s_content_payload_text[0] = 0;
    strcpy(s_content_offset_text, "000000");
    snprintf(s_content_number_text, sizeof s_content_number_text, "0");
    s_content_cipher = NFC_DESFIRE_AES;
    s_content_emu_cipher = NFC_DESFIRE_AES_EV2;
    s_content_pin_text[0] = s_content_ref_text[0] = 0;
    s_content_mode = s_tag.kind == BOARD_NFC_B ? CONTENT_ISO : CONTENT_DESFIRE;
    go(CONTENT_KEY);
}
static void method_dropdown(lv_obj_t *fields, bool passport)
{
    if (!s_wide || !passport) {
        small(fields, T(T_CONTENT_METHOD));
    }
    char options[384];
    static const int labels[] = {T_CONTENT_PUBLIC, T_CONTENT_DESFIRE, T_CONTENT_ISO, T_DESFIRE_WRITE,
        T_CONTENT_DIRECTORY, T_CONTENT_BAC, T_DESFIRE_EMU_KEY, T_CONTENT_PACE};
    unsigned count;
    unsigned selected = 0;
    size_t offset = 0;
    const content_mode_t *methods = content_methods(&count);
    for (unsigned i = 0; i < count; i++) {
        int n =
            snprintf(options + offset, sizeof options - offset, "%s%s", i ? "\n" : "", T(labels[methods[i]]));
        if (n < 0 || (size_t)n >= sizeof options - offset) {
            break;
        }
        offset += (size_t)n;
        if (methods[i] == s_content_mode) {
            selected = i;
        }
    }
    content_dropdown(fields, options, selected, content_mode_changed);
}
static void desfire_fields(lv_obj_t *fields, bool writing, bool emulating)
{
    lv_obj_t *identifiers = row(fields);
    lv_obj_t *aid = nf_box(identifiers, false, false);
    lv_obj_t *number = nf_box(identifiers, false, false);
    nf_grow(aid);
    nf_grow(number);
    s_content_aid_field = content_field(aid, T_CONTENT_AID, s_content_aid_text, 6, false, false);
    s_content_number_field =
        content_field(number, T_CONTENT_KEY_NUMBER, s_content_number_text, 2, false, true);
    if (writing) {
        small(fields, "AES-128 (EV2)");
    } else {
        small(fields, T(T_CONTENT_CIPHER));
        content_dropdown(fields, "DES\n2K3DES\n3K3DES\nAES-128\nAES-128 (EV2)",
            emulating ? s_content_emu_cipher : s_content_cipher, content_cipher_changed);
    }
    s_content_key_field =
        content_field(fields, T_CONTENT_KEY, s_content_key_text, writing ? 32 : 48, true, false);
    if (writing) {
        lv_obj_t *range = row(fields);
        lv_obj_t *id = nf_box(range, false, false);
        lv_obj_t *offset = nf_box(range, false, false);
        nf_grow(id);
        nf_grow(offset);
        s_content_file_field = content_field(id, T_CONTENT_FILE, s_content_file_text, 2, false, false);
        s_content_offset_field =
            content_field(offset, T_DESFIRE_OFFSET, s_content_offset_text, 6, false, false);
        s_content_payload_field = content_field(
            fields, T_DESFIRE_BYTES, s_content_payload_text, 2 * NFC_DESFIRE_WRITE_MAX, false, false);
        small(fields, T(T_DESFIRE_WRITE_NOTE));
    } else if (emulating) {
        s_content_extra_field = content_field(
            fields, T_DESFIRE_EXTRA_KEYS, s_content_extra_text, sizeof s_content_extra_text - 1, true, false);
        small(fields, T(T_DESFIRE_EXTRA_HINT));
    } else {
        small(fields, T(T_CONTENT_NOTE));
    }
}
static void iso_fields(lv_obj_t *fields)
{
    s_content_aid_field = content_field(fields, T_CONTENT_AID, s_content_aid_text, 32, false, false);
    s_content_file_field = content_field(fields, T_CONTENT_FILE, s_content_file_text, 4, false, false);
    small(fields, T(T_CONTENT_PIN_NOTE));
    s_content_ref_field = content_field(fields, T_CONTENT_PIN_REF, s_content_ref_text, 2, false, false);
    s_content_pin_field =
        content_field(fields, T_CONTENT_PIN, s_content_pin_text, 2 * NFC_ISO_PIN_MAX, true, false);
}
static void render_content_key(void)
{
    bool writing = s_content_mode == CONTENT_WRITE, emulating = s_content_mode == CONTENT_EMULATE;
    bool passport = s_content_mode == CONTENT_BAC || s_content_mode == CONTENT_PACE;
    info(s_left);
    lv_obj_set_scrollable(s_right, false);
    int heading_id;
    if (writing) {
        heading_id = T_DESFIRE_WRITE;
    } else if (emulating) {
        heading_id = T_DESFIRE_EMU_KEY;
    } else {
        heading_id = T_CONTENT_READ;
    }
    heading(s_right, T(heading_id));
    lv_obj_t *fields = nf_scroll(s_right);
    method_dropdown(fields, passport);
    if (s_content_mode == CONTENT_DIRECTORY) {
        small(fields, T(T_CONTENT_DIRECTORY_NOTE));
    } else if (passport) {
        bool pace = s_content_mode == CONTENT_PACE;
        small(s_wide ? s_left : fields, T(pace ? T_CONTENT_PACE_NOTE : T_CONTENT_BAC_NOTE));
        s_content_key_field = content_field(
            fields, pace ? T_CONTENT_PACE_SECRET : T_CONTENT_BAC_MRZ, s_content_key_text, 44, true, false);
    } else if (s_content_mode != CONTENT_PUBLIC) {
        if (s_content_mode == CONTENT_DESFIRE || writing || emulating) {
            desfire_fields(fields, writing, emulating);
        } else {
            iso_fields(fields);
        }
    }
    s_error = nf_text(fields, "", &aether_font_20, NF_WARN);
    lv_obj_set_hidden(s_error, true);
    lv_obj_t *actions = row(s_right);
    nf_grow(nf_button(actions, T(T_CANCEL), content_cancel, NF_INSET, NULL));
    int commit_id;
    if (writing) {
        commit_id = T_WRITE;
    } else if (emulating) {
        commit_id = T_EMULATE;
    } else {
        commit_id = T_CONTENT_READ;
    }
    nf_grow(nf_button(actions, T(commit_id), content_commit, NF_ACCENT, NULL));
}
static void name_commit(lv_event_t *e)
{
    (void)e;
    const char *value = lv_textarea_get_text(s_name_field);
    snprintf(s_draft, sizeof s_draft, "%s", value);
    os_input_hide();
    /* Trim ASCII padding without changing the user's capitalization. */
    size_t n = strlen(s_draft);
    while (n && s_draft[n - 1] == ' ') {
        s_draft[--n] = 0;
    }
    size_t start = 0;
    while (s_draft[start] == ' ') {
        start++;
    }
    if (start) {
        memmove(s_draft, s_draft + start, strlen(s_draft + start) + 1);
    }
    mkdir(NFC_DIR, 0777);
    if (!s_renaming && !nfc_file_capture_name(NFC_DIR, &s_tag, s_filename, sizeof s_filename)) {
        lv_label_set_text(s_error, T(T_SAVE_ERR));
        lv_obj_set_hidden(s_error, false);
        return;
    }
    char path[128];
    card_path(path, sizeof path);
    if (!s_renaming && s_tag.type == BOARD_NFC_T_CLASSIC &&
        (nfc_shadow_exists(path) ||
            (__atomic_load_n(&s_snapshot_state, __ATOMIC_ACQUIRE) == SNAPSHOT_PENDING &&
                !strcmp(path, s_snapshot_path)))) {
        lv_label_set_text(s_error, T(T_SYNC_OVERWRITE));
        lv_obj_set_hidden(s_error, false);
        return;
    }
    bool ok = s_renaming || nfc_file_save(path, &s_tag, s_dump, s_dump_len);
    if (ok) {
        ok = nfc_name_save(path, s_draft);
    }
    if (!ok) {
        lv_label_set_text(s_error, T(T_SAVE_ERR));
        lv_obj_set_hidden(s_error, false);
        return;
    }
    snprintf(s_alias, sizeof s_alias, "%s", s_draft);
    s_saved = true;
    if (!s_renaming) {
        sync_loaded();
    }
    os_haptic_click();
    os_input_hide();
    go(s_renaming ? s_return : SAVED);
}
static void name_cancel(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    go(s_return);
}
static void open_name(bool rename)
{
    s_return = s_page;
    s_renaming = rename;
    snprintf(s_draft, sizeof s_draft, "%s", s_alias);
    stop_all();
    go(NAME);
}
static void render_name(void)
{
    lv_obj_set_style_pad_ver(s_root, 16, 0);
    heading(s_root, T(s_renaming ? T_RENAME : T_SAVE_CARD));
    lv_obj_t *form = nf_box(s_root, s_wide, false);
    lv_obj_t *fields = nf_box(form, false, false);
    lv_obj_t *actions = nf_box(form, false, false);
    if (s_wide) {
        lv_obj_set_width(fields, LV_PCT(58));
        nf_grow(actions);
    }
    small(fields, T(T_CUSTOM_NAME));
    s_name_field = lv_textarea_create(fields);
    lv_textarea_set_one_line(s_name_field, true);
    lv_obj_set_size(s_name_field, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(s_name_field, &aether_font_26, 0);
    lv_obj_set_style_bg_color(s_name_field, lv_color_hex(NF_CARD), 0);
    lv_obj_set_style_text_color(s_name_field, lv_color_hex(NF_TEXT), 0);
    lv_textarea_set_max_length(s_name_field, 32);
    lv_textarea_set_text(s_name_field, s_draft);
    lv_textarea_set_placeholder_text(s_name_field, T(T_NAME_HINT));
    os_input_bind(s_name_field);
    os_input_set_autocap(s_name_field, true);
    s_error = nf_text(s_root, "", &aether_font_20, NF_WARN);
    lv_obj_set_hidden(s_error, true);
    if (!s_wide) {
        small(actions, T(T_NAME_OPTIONAL));
    }
    pair(actions, T_CANCEL, name_cancel, T_SAVE, name_commit);
}
static void delete_commit(lv_event_t *e)
{
    (void)e;
    char path[128];
    char backup[140];
    card_path(path, sizeof path);
    if ((s_tag.type == BOARD_NFC_T_CLASSIC &&
            ((__atomic_load_n(&s_snapshot_state, __ATOMIC_ACQUIRE) == SNAPSHOT_PENDING &&
                 !strcmp(path, s_snapshot_path)) ||
                !nfc_shadow_discard(path))) ||
        remove(path)) {
        lv_label_set_text(s_status, T(T_DELETE_ERR));
        return;
    }
    snprintf(backup, sizeof backup, "%s.bak", path);
    remove(backup);
    nfc_name_remove(path);
    s_have_tag = s_saved = false;
    s_alias[0] = 0;
    go(SAVED);
}
static void delete_cancel(lv_event_t *e)
{
    (void)e;
    go(FILE_VIEW);
}
static void on_resize(lv_event_t *e)
{
    (void)e;
    if (s_wide != wide()) {
        s_relayout = true;
    }
}
/* Which form field had focus when the page was torn down. */
typedef struct {
    bool content;
    unsigned content_focus;
    bool ul;
    bool magic;
    bool v;
    unsigned v_focus;
    bool name;
} focus_t;

/* Saves what the open form fields hold and which one had focus, before a rebuild drops them. */
static focus_t fields_detach(void)
{
    focus_t f = {0};
    content_fields_save();
    f.content = false;
    f.content_focus = 0;
    lv_obj_t *content_fields[] = {s_content_aid_field, s_content_number_field, s_content_key_field,
        s_content_extra_field, s_content_file_field, s_content_offset_field, s_content_payload_field,
        s_content_ref_field, s_content_pin_field};
    for (unsigned i = 0; i < sizeof content_fields / sizeof *content_fields; i++) {
        if (content_fields[i] && lv_obj_has_state(content_fields[i], LV_STATE_FOCUSED)) {
            f.content = true;
            f.content_focus = i;
        }
    }
    if (s_content_aid_field || s_content_file_field || s_content_key_field) {
        os_input_hide();
    }
    s_content_aid_field = s_content_key_field = s_content_extra_field = s_content_number_field =
        s_content_file_field = s_content_offset_field = s_content_payload_field = s_content_pin_field =
            s_content_ref_field = NULL;
    f.ul = s_ul_key_field && lv_obj_has_state(s_ul_key_field, LV_STATE_FOCUSED);
    if (s_ul_key_field) {
        snprintf(s_ul_key_text, sizeof s_ul_key_text, "%s", lv_textarea_get_text(s_ul_key_field));
        os_input_hide();
        s_ul_key_field = NULL;
    }
    f.magic = s_magic_password_field && lv_obj_has_state(s_magic_password_field, LV_STATE_FOCUSED);
    if (s_magic_password_field) {
        snprintf(s_magic_password_text, sizeof s_magic_password_text, "%s",
            lv_textarea_get_text(s_magic_password_field));
        os_input_hide();
        s_magic_password_field = NULL;
    }
    v_fields_save();
    f.v = false;
    f.v_focus = 0;
    for (unsigned i = 0; i < 3; i++) {
        if (s_v_fields[i] && lv_obj_has_state(s_v_fields[i], LV_STATE_FOCUSED)) {
            f.v = true;
            f.v_focus = i;
        }
    }
    for (unsigned i = 0; i < 3; i++) {
        if (s_v_fields[i]) {
            os_input_hide();
            s_v_fields[i] = NULL;
        }
    }
    f.name = s_name_field && lv_obj_has_state(s_name_field, LV_STATE_FOCUSED);
    if (s_name_field) {
        snprintf(s_draft, sizeof s_draft, "%s", lv_textarea_get_text(s_name_field));
        os_input_hide();
    }
    return f;
}

/* The Read / Saved / Dictionary tabs. */
static void nav_tabs(void)
{
    lv_obj_t *nav = row(s_root);
    lv_obj_set_height(nav, s_wide ? OS_TOUCH_FLOOR : OS_ROW_MIN);
    lv_obj_set_style_pad_column(nav, 16, 0);
    nf_grow(nf_button(nav, T(T_READ), read_tab, s_page == READ ? NF_TINT : NF_INSET, NULL));
    nf_grow(nf_button(nav, T(T_SAVED), saved_tab,
        s_page != DICTIONARY && (s_page == SAVED || s_saved) ? NF_TINT : NF_INSET, NULL));
    lv_obj_t *dict_tab =
        nf_button(nav, T(T_DICT), dictionary_tab, s_page == DICTIONARY ? NF_TINT : NF_INSET, NULL);
    nf_grow(dict_tab);
    if (!s_wide) {
        lv_obj_set_style_text_font(lv_obj_get_child(dict_tab, 0), &aether_font_20, 0);
    }
    if (s_wide) {
        lv_obj_set_width(nav, LV_PCT(67));
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(nav); i++) {
        lv_obj_t *tab = lv_obj_get_child(nav, i);
        lv_obj_set_style_pad_hor(tab, 8, 0);
        if (s_wide) {
            lv_obj_set_height(tab, OS_TOUCH_FLOOR);
        }
    }
}

/* How the two panes share the page: side by side when wide, stacked otherwise. */
static void body_layout(void)
{
    if (s_wide) {
        lv_obj_set_size(s_left, LV_PCT(48), LV_PCT(100));
        lv_obj_set_size(s_right, 0, LV_PCT(100));
        nf_grow(s_right);
        if (s_page != SAVED && s_page != MEMORY && s_page != RESULT) {
            lv_obj_set_clickable(s_left, true);
            lv_obj_set_scrollable(s_left, true);
            lv_obj_set_scroll_dir(s_left, LV_DIR_VER);
        }
    } else {
        lv_obj_set_height(s_left, LV_SIZE_CONTENT);
        lv_obj_set_height(s_right, 0);
        lv_obj_set_flex_grow(s_right, 1);
        if (s_page == SAVED || s_page == MEMORY || s_page == RESULT || (!s_have_tag && s_page == READ)) {
            lv_obj_set_height(s_left, 0);
            lv_obj_set_flex_grow(s_left, 1);
            lv_obj_set_height(s_right, LV_SIZE_CONTENT);
            lv_obj_set_flex_grow(s_right, 0);
        }
    }
}

static void render_file_view(void)
{
    info(s_left);
    transit_preview(s_left);
    if (sync_available()) {
        small(s_left, T(s_sync_modified ? T_SYNC_MODIFIED : T_SYNC_ORIGINAL));
        if (s_sync_notice) {
            small(s_left, T(s_sync_notice));
        }
    }
    action_area(s_right, true);
}

static void render(void)
{
    if (!s_root) {
        return;
    }
    const focus_t focus = fields_detach();
    s_status = s_progress = s_name_field = s_error = NULL;
    if (s_memory_list && s_wide == wide()) {
        memory_remember();
    }
    s_memory_list = NULL;
    lv_obj_clean(s_root);
    s_passport_image = NULL;
    memory_clear();
    s_wide = wide();
    s_relayout = false;
    lv_obj_set_style_bg_color(s_root, lv_color_hex(NF_BG), 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_root, 32, 0);
    lv_obj_set_style_pad_row(s_root, 16, 0);
    lv_obj_set_style_text_font(s_root, &aether_font_26, 0);
    lv_obj_set_style_text_color(s_root, lv_color_hex(NF_TEXT), 0);
    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(s_root, false);
    if (s_page != NAME && s_page != DELETE_CARD && s_page != MAGIC && s_page != UL_KEY &&
        s_page != UL_UNLOCK && s_page != UL_READER && s_page != CONTENT_KEY && s_page != V_KEY &&
        s_page != TRANSIT) {
        nav_tabs();
    }
    if (s_page == NAME) {
        render_name();
        if (focus.name) {
            os_input_focus(s_name_field);
        }
        return;
    }
    if (s_page == PASSPORT) {
        render_passport();
        return;
    }
    lv_obj_t *body = nf_box(s_root, s_wide, false);
    lv_obj_set_height(body, 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_style_pad_column(body, 24, 0);
    s_left = nf_box(body, false, false);
    s_right = nf_box(body, false, false);
    /* A short viewport or wrapped translation must never strand an action. */
    lv_obj_set_clickable(s_right, true);
    lv_obj_set_scrollable(s_right, true);
    lv_obj_set_scroll_dir(s_right, LV_DIR_VER);
    body_layout();
    switch (s_page) {
    case READ:
        render_read();
        break;
    case SAVED:
        render_saved();
        break;
    case DICTIONARY:
        nfc_dict_ui_render(s_left, s_right, s_wide);
        break;
    case FILE_VIEW:
        render_file_view();
        break;
    case MEMORY:
        render_memory();
        break;
    case TECH:
        render_tech();
        break;
    case TRANSIT:
        render_transit();
        break;
    case CLASSIC:
        op_screen(s_operation == OP_TYPE4 ? T_CONTENT_READ : T_READING);
        break;
    case WRITE:
        op_screen(s_sync_op_title ? s_sync_op_title : T_WRITE);
        break;
    case EMULATE:
        op_screen(T_EMU_EMIT);
        break;
    case RESULT:
        render_result();
        break;
    case NAME:
        render_name();
        break;
    case PASSPORT:
        break;
    case V_KEY:
        render_v_key();
        if (focus.v && s_v_fields[focus.v_focus]) {
            os_input_focus(s_v_fields[focus.v_focus]);
        }
        break;
    case UL_KEY:
        render_ultralight_key();
        if (focus.ul) {
            os_input_focus(s_ul_key_field);
        }
        break;
    case UL_UNLOCK:
        render_ul_unlock();
        break;
    case UL_READER:
        render_ul_reader();
        break;
    case CONTENT_KEY: {
        render_content_key();
        lv_obj_t *fields[] = {s_content_aid_field, s_content_number_field, s_content_key_field,
            s_content_extra_field, s_content_file_field, s_content_offset_field, s_content_payload_field,
            s_content_ref_field, s_content_pin_field};
        if (focus.content && fields[focus.content_focus]) {
            os_input_focus(fields[focus.content_focus]);
        }
        break;
    }
    case MAGIC:
        render_magic();
        if (focus.magic && s_magic_password_field) {
            os_input_focus(s_magic_password_field);
        }
        break;
    case DELETE_CARD:
        info(s_left);
        heading(s_right, T(T_DELETE_CONFIRM));
        s_status = small(s_right, "");
        pair(s_right, T_CANCEL, delete_cancel, T_DELETE, delete_commit);
        break;
    }
}
static void go(page_t page)
{
    if (s_page == DICTIONARY && page != DICTIONARY) {
        nfc_dict_ui_close();
    }
    if (page == READ || page == SAVED || page == DICTIONARY || (page == CLASSIC && s_operation == OP_TYPE4)) {
        passport_forget();
    }
    s_page = page;
    bool reading =
        page == READ || page == RESULT || page == PASSPORT || ((page == MEMORY || page == TECH) && !s_saved);
    wake(reading || page == MAGIC || page == UL_KEY || page == UL_UNLOCK || page == UL_READER ||
         page == CONTENT_KEY || page == V_KEY || page == NAME || page == CLASSIC || page == WRITE ||
         page == EMULATE || s_field || s_operation != OP_NONE);
    if (page == READ) {
        read_start();
    }
    render();
}
static void finish_classic(void)
{
    board_nfc_mfc_progress_t progress = board_nfc_mfc_progress();
    s_report_recovered = progress.recovered;
    s_report_external = progress.external_required;
    s_saved = false;
    uint8_t ka[40 * 6];
    uint8_t kb[40 * 6];
    s_sectors =
        board_nfc_mfc_result(s_dump, sizeof s_dump, ka, kb, &s_key_a, &s_key_b, s_tag.valid_blocks, &s_tag);
    s_dump_len = (size_t)nfc_classic_blocks(s_sectors) * 16;
    if (s_dump_len > sizeof s_dump) {
        s_dump_len = sizeof s_dump;
    }
    s_tag.blocks = nfc_classic_blocks(s_sectors);
    s_tag.block_size = 16;
    s_tag.key_a_mask = s_key_a;
    s_tag.key_b_mask = s_key_b;
    for (unsigned sec = 0; sec < s_sectors; sec++) {
        size_t offset = (nfc_classic_first(sec) + nfc_classic_sector_blocks(sec) - 1) * 16;
        if (offset + 16 > s_dump_len) {
            break;
        }
        if ((s_key_a >> sec) & 1) {
            memcpy(s_dump + offset, ka + sec * 6, 6);
        }
        if ((s_key_b >> sec) & 1) {
            memcpy(s_dump + offset + 10, kb + sec * 6, 6);
        }
    }
    s_tag.writable = nfc_card_writable(&s_tag, s_dump_len);
    identify_file();
    stop_all();
    os_haptic_click();
    go(RESULT);
}
/* The read page: a tag in the field, or the hint that none came. */
static void read_poll(void)
{
    read_start();
    board_nfc_tag_t tag;
    if (s_field && !s_read_modal && board_nfc_poll(&tag)) {
        s_tag = tag;
        s_have_tag = true;
        s_saved = false;
        s_dump_len = board_nfc_read_dump(s_dump, sizeof s_dump);
        s_read_waiting = false;
        identify_file();
        os_haptic_click();
        render();
    } else if (s_field && !s_read_modal && !s_have_tag && !s_read_waiting &&
               s_read_mode != BOARD_NFC_READ_AUTO && lv_tick_elaps(s_read_since) >= 4000) {
        s_read_waiting = true;
        render();
    }
}

/* Starts the pending operation on the reader. False while it is still busy. */
static bool start_try(void)
{
    bool ok = false;
    if (s_operation == OP_CLASSIC) {
        if (s_recovery) {
            ok = board_nfc_mfc_recover_start(&s_tag, s_dump, s_dump_len, s_keys, s_dictionary_count);
        } else if (s_read_mode != BOARD_NFC_READ_AUTO) {
            ok = board_nfc_mfc_read_selected(&s_tag, s_keys, s_dictionary_count);
        } else {
            ok = board_nfc_mfc_start(s_keys, s_dictionary_count);
        }
    }
    if (s_operation == OP_ULTRALIGHT) {
        ok = s_ul_dictionary ? board_nfc_ultralight_dictionary_start(&s_tag)
                             : board_nfc_ultralight_start(&s_tag, s_ul_key, s_ul_key_size);
        if (ok && s_ul_unlock_read) {
            memset(s_ul_key, 0, sizeof s_ul_key);
            s_ul_key_size = 0;
        }
    }
    if (s_operation == OP_UL_CAPTURE) {
        ok = board_nfc_ultralight_reader_start(&s_tag, s_dump, s_dump_len);
    }
    if (s_operation == OP_FELICA) {
        ok = board_nfc_felica_start(&s_tag, s_ul_key);
        if (ok) {
            memset(s_ul_key, 0, sizeof s_ul_key);
            s_ul_key_size = 0;
        }
    }
    if (s_operation == OP_V) {
        ok = board_nfc_v_start(s_v_hidden ? NULL : &s_tag, &s_v_keys);
        if (ok) {
            memset(&s_v_keys, 0, sizeof s_v_keys);
        }
    }
    if (s_operation == OP_TYPE4 || s_operation == OP_DESFIRE_WRITE) {
        ok = board_nfc_content_start(&s_tag, &s_content_request);
        if (ok) {
            memset(&s_content_request, 0, sizeof s_content_request);
        }
    }
    if (s_operation == OP_MAGIC_DETECT) {
        ok = board_nfc_magic_detect_start(s_magic_password, s_keys, s_dictionary_count);
    }
    if (s_operation == OP_MAGIC_CLONE) {
        ok = board_nfc_magic_clone_start(&s_tag, s_dump, s_dump_len);
    }
    if (s_operation == OP_WRITE) {
        if (s_tag.type == BOARD_NFC_T_ULTRALIGHT) {
            ok = board_nfc_ultralight_write_start(&s_tag, s_dump, s_dump_len, s_ul_key, s_ul_key_size);
        } else if (s_tag.kind == BOARD_NFC_V) {
            ok = board_nfc_v_write_start(&s_tag, s_dump, s_dump_len, &s_v_keys);
        } else {
            ok = board_nfc_write_start(&s_tag, s_dump, s_dump_len);
        }
    }
    if (s_operation == OP_EMULATE) {
        ok = start_emulation();
    }
    if (s_operation == OP_SYNC) {
        ok = board_nfc_classic_sync_start(&s_tag, s_original, s_sync_update ? NULL : s_modified, s_dump_len);
    }
    return ok;
}

/* The reader never took the operation: say so. True when the page was redrawn. */
static bool start_failed(void)
{
    if (s_operation == OP_UL_CAPTURE) {
        stop_all();
        s_ul_capture = BOARD_NFC_DATA_ERROR;
        render();
        return true;
    }
    if (s_operation == OP_MAGIC_DETECT || s_operation == OP_MAGIC_CLONE) {
        s_magic_report.state = BOARD_NFC_MAGIC_ERROR;
        s_magic_ready = false;
        s_magic_result = true;
        stop_all();
        render();
        return true;
    }
    if (s_operation == OP_EMULATE) {
        memset(&s_content_request, 0, sizeof s_content_request);
    }
    int error_id;
    if (s_operation == OP_WRITE) {
        error_id = T_WRITE_ERR;
    } else if (s_operation == OP_EMULATE) {
        error_id = T_EMU_ERR;
    } else {
        error_id = T_READ_ERR;
    }
    s_op_text = T(error_id);
    s_op_done = true;
    s_op_color = NF_WARN;
    stop_all();
    return false;
}

static bool classic_poll(void)
{
    board_nfc_mfc_progress_t p = board_nfc_mfc_progress();
    if (p.state == BOARD_NFC_MFC_DONE) {
        finish_classic();
        return true;
    }
    if (p.state == BOARD_NFC_MFC_NOCARD || p.state == BOARD_NFC_MFC_ERROR ||
        p.state == BOARD_NFC_MFC_UNSUPPORTED) {
        s_op_text = T(p.state == BOARD_NFC_MFC_UNSUPPORTED ? T_MFC_UNSUPPORTED : T_READ_ERR);
        s_op_done = true;
        s_op_color = NF_WARN;
        stop_all();
    } else {
        static char progress[128];
        if (s_recovery && p.phase == 2) {
            snprintf(progress, sizeof progress, T(T_RECOVERY_COMPUTE), (int)p.key_index);
        } else if (s_recovery && p.phase == 1) {
            snprintf(progress, sizeof progress, "%s", T(T_RECOVERY_COLLECT));
        } else if (s_recovery && p.phase == 3) {
            snprintf(progress, sizeof progress, "%s", T(T_RECOVERY_VERIFY));
        } else {
            snprintf(progress, sizeof progress, T(T_MFC_SECTORS),
                p.cur_sector < p.sectors ? p.cur_sector + 1 : p.sectors, p.sectors);
        }
        s_op_text = progress;
        if (p.phase == 2) {
            s_op_percent = p.key_index;
        } else if (p.sectors) {
            s_op_percent = p.cur_sector * 100 / p.sectors;
        } else {
            s_op_percent = 0;
        }
    }
    return false;
}

static bool magic_poll(void)
{
    board_nfc_magic_progress_t p = board_nfc_magic_progress();
    s_op_percent = p.percent;
    if (p.state == BOARD_NFC_MAGIC_READY) {
        s_magic_report = p;
        stop_all();
        s_magic_ready = true;
        s_magic_result = false;
        render();
        return true;
    }
    if (p.state == BOARD_NFC_MAGIC_DONE || p.state == BOARD_NFC_MAGIC_PARTIAL ||
        p.state == BOARD_NFC_MAGIC_ERROR || p.state == BOARD_NFC_MAGIC_UNSUPPORTED) {
        s_magic_report = p;
        stop_all();
        s_magic_ready = false;
        s_magic_result = true;
        render();
        return true;
    }
    int phase_id;
    if (p.state == BOARD_NFC_MAGIC_READING_KEYS) {
        phase_id = T_MAGIC_TARGET_KEYS;
    } else if (p.state == BOARD_NFC_MAGIC_WRITING) {
        phase_id = T_MAGIC_CLONING;
    } else {
        phase_id = T_MAGIC_DETECTING;
    }
    s_op_text = T(phase_id);
    return false;
}

static bool ul_capture_poll(void)
{
    board_nfc_data_state_t state = board_nfc_ultralight_reader_status();
    if (state == BOARD_NFC_DATA_DONE || state == BOARD_NFC_DATA_ERROR) {
        if (state == BOARD_NFC_DATA_DONE && !board_nfc_ultralight_reader_result(s_ul_key)) {
            state = BOARD_NFC_DATA_ERROR;
        }
        stop_all();
        s_ul_capture = state;
        render();
        return true;
    }
    return false;
}

static bool ultralight_poll(void)
{
    unsigned percent = 0;
    board_nfc_data_state_t state = board_nfc_ultralight_status(&percent);
    s_op_percent = percent;
    s_ul_report = board_nfc_ultralight_progress();
    if (state == BOARD_NFC_DATA_DONE) {
        if (board_nfc_ultralight_result(&s_tag, s_dump, sizeof s_dump, &s_dump_len)) {
            s_saved = false;
            s_have_tag = true;
            identify_file();
            stop_all();
            go(RESULT);
            return true;
        }
        state = BOARD_NFC_DATA_ERROR;
    }
    if (state == BOARD_NFC_DATA_ERROR) {
        s_op_done = true;
        s_op_text = T(T_READ_ERR);
        s_op_color = NF_WARN;
        stop_all();
    } else if (s_ul_report.searching) {
        static char searching[128];
        snprintf(searching, sizeof searching, T(T_UL_DICT_PROGRESS), s_ul_report.keys_tried,
            s_ul_report.keys_total);
        s_op_text = searching;
    } else {
        s_op_text = T(s_ul_unlock_read && !percent ? T_UL_ORIGINAL : T_READING);
    }
    return false;
}

/* NFC-V and FeliCa reads. */
static bool data_poll(void)
{
    const bool felica = s_operation == OP_FELICA;
    unsigned percent = 0;
    board_nfc_data_state_t state = felica ? board_nfc_felica_status(&percent) : board_nfc_v_status(&percent);
    s_op_percent = percent;
    if (state == BOARD_NFC_DATA_DONE) {
        bool ok = felica ? board_nfc_felica_result(&s_tag, s_dump, sizeof s_dump, &s_dump_len)
                         : board_nfc_v_result(&s_tag, s_dump, sizeof s_dump, &s_dump_len);
        if (ok) {
            s_saved = false;
            s_have_tag = true;
            identify_file();
            stop_all();
            go(RESULT);
            return true;
        }
        state = BOARD_NFC_DATA_ERROR;
    }
    if (state == BOARD_NFC_DATA_ERROR) {
        s_op_done = true;
        s_op_text = T(T_READ_ERR);
        s_op_color = NF_WARN;
        stop_all();
    } else {
        s_op_text = T(felica && !percent ? T_FELICA_HOLD : T_READING);
    }
    return false;
}

static bool desfire_write_poll(void)
{
    unsigned percent = 0;
    board_nfc_data_state_t state = board_nfc_type4_status(&percent);
    s_op_percent = percent;
    if (state == BOARD_NFC_DATA_DONE || state == BOARD_NFC_DATA_ERROR) {
        bool ok = state == BOARD_NFC_DATA_DONE;
        s_op_done = true;
        s_op_text = T(ok ? T_DESFIRE_WRITE_DONE : T_DESFIRE_WRITE_ERROR);
        s_op_color = ok ? NF_GREEN : NF_WARN;
        if (ok) {
            os_haptic_click();
        }
        stop_all();
        render();
        return true;
    }
    if (percent) {
        s_op_text = T(T_DESFIRE_WRITE_BUSY);
    }
    return false;
}

static bool type4_poll(void)
{
    unsigned percent = 0;
    board_nfc_data_state_t state = board_nfc_type4_status(&percent);
    s_op_percent = percent;
    if (state == BOARD_NFC_DATA_DONE) {
        if (board_nfc_type4_result(&s_tag, s_dump, sizeof s_dump, &s_dump_len, &s_passport)) {
            s_saved = false;
            s_have_tag = true;
            identify_file();
            stop_all();
            go(s_passport.surname[0] ? PASSPORT : RESULT);
            return true;
        }
        state = BOARD_NFC_DATA_ERROR;
    }
    if (state == BOARD_NFC_DATA_ERROR) {
        s_op_done = true;
        s_op_text = T(T_READ_ERR);
        s_op_color = NF_WARN;
        stop_all();
    } else {
        s_op_text = T(T_READING);
    }
    return false;
}

static bool sync_poll(void)
{
    int percent = 0;
    board_nfc_wr_state_t state = board_nfc_write_status(&percent);
    s_op_percent = percent;
    if (state == BOARD_NFC_WR_DONE || state == BOARD_NFC_WR_ERROR || state == BOARD_NFC_WR_PARTIAL ||
        state == BOARD_NFC_WR_MISMATCH) {
        bool ok = state == BOARD_NFC_WR_DONE;
        board_nfc_stop();
        if (ok && s_sync_update) {
            char path[128];
            card_path(path, sizeof path);
            uint8_t *capture = malloc(s_dump_len);
            ok = capture && board_nfc_classic_sync_result(capture, s_dump_len) &&
                 nfc_shadow_save(path, &s_tag, capture, s_dump_len);
            free(capture);
            if (ok) {
                sync_refresh(true);
            }
        }
        if (ok) {
            if (s_sync_update) {
                s_sync_notice = T_SYNC_UPDATED;
            } else {
                s_sync_notice = T_SYNC_WRITTEN;
            }
        } else if (state == BOARD_NFC_WR_MISMATCH) {
            s_sync_notice = T_SYNC_WRONG;
        } else if (state == BOARD_NFC_WR_PARTIAL) {
            s_sync_notice = T_WRITE_PARTIAL;
        } else if (state == BOARD_NFC_WR_DONE) {
            s_sync_notice = T_SYNC_SAVE_ERROR;
        } else {
            s_sync_notice = T_SYNC_FAILED;
        }
        s_op_done = true;
        s_op_text = T(s_sync_notice);
        s_op_color = ok ? NF_GREEN : NF_WARN;
        if (ok) {
            os_haptic_click();
        }
        stop_all();
        render();
        return true;
    }
    int sync_id;
    if (percent) {
        if (s_sync_update) {
            sync_id = T_READING;
        } else {
            sync_id = T_SYNC_WRITING;
        }
    } else {
        sync_id = T_SYNC_HOLD;
    }
    s_op_text = T(sync_id);
    return false;
}

static void write_poll(void)
{
    int percent = 0;
    board_nfc_wr_state_t st = board_nfc_write_status(&percent);
    s_op_percent = percent;
    switch (st) {
    case BOARD_NFC_WR_WAIT:
        s_op_text = T(s_tag.type == BOARD_NFC_T_ST25TB ? T_ST25TB_WRITE_HOLD : T_WRITE_HOLD);
        break;
    case BOARD_NFC_WR_MISMATCH:
        s_op_text = T(T_WRITE_MISMATCH);
        s_op_color = NF_WARN;
        break;
    case BOARD_NFC_WR_WRITING: {
        static char progress[64];
        snprintf(progress, sizeof progress, T(T_WRITING), percent);
        s_op_text = progress;
        s_op_color = NF_MUTED;
        break;
    }
    case BOARD_NFC_WR_DONE:
        s_op_text = T(T_WRITE_DONE);
        s_op_percent = 100;
        s_op_color = NF_GREEN;
        s_op_done = true;
        os_haptic_click();
        break;
    case BOARD_NFC_WR_LOCKED:
        s_op_text = T(T_WRITE_LOCKED);
        s_op_color = NF_WARN;
        s_op_done = true;
        break;
    case BOARD_NFC_WR_PARTIAL:
        s_op_text = T(T_WRITE_PARTIAL);
        s_op_color = NF_WARN;
        s_op_done = true;
        break;
    case BOARD_NFC_WR_ERROR:
        s_op_text = T(T_WRITE_ERR);
        s_op_color = NF_WARN;
        s_op_done = true;
        break;
    default:
        break;
    }
    if (s_op_done) {
        stop_all();
    }
}

static void emulate_poll(void)
{
    switch (board_nfc_emulate_status()) {
    case BOARD_NFC_EMU_WAIT:
        s_op_text = T(T_EMU_HINT);
        break;
    case BOARD_NFC_EMU_ACTIVE:
        s_op_text = T(T_EMU_ACTIVE);
        s_op_color = NF_GREEN;
        break;
    case BOARD_NFC_EMU_ERROR:
        s_op_text = T(T_EMU_ERR);
        s_op_color = NF_WARN;
        s_op_done = true;
        stop_all();
        break;
    default:
        break;
    }
}

static void op_status_paint(void)
{
    if (s_status && s_op_text &&
        (s_page == CLASSIC || s_page == WRITE || s_page == EMULATE || s_page == MAGIC)) {
        if (strcmp(lv_label_get_text(s_status), s_op_text) != 0) {
            lv_label_set_text(s_status, s_op_text);
        }
        lv_obj_set_style_text_color(s_status, lv_color_hex(s_op_color), 0);
    }
    if (s_progress) {
        lv_bar_set_value(s_progress, s_op_percent, LV_ANIM_OFF);
    }
}

/* The running operation's progress. True when it finished and redrew the page. */
static bool op_poll(void)
{
    switch (s_operation) {
    case OP_CLASSIC:
        return classic_poll();
    case OP_MAGIC_DETECT:
    case OP_MAGIC_CLONE:
        return magic_poll();
    case OP_UL_CAPTURE:
        return ul_capture_poll();
    case OP_ULTRALIGHT:
        return ultralight_poll();
    case OP_V:
    case OP_FELICA:
        return data_poll();
    case OP_DESFIRE_WRITE:
        return desfire_write_poll();
    case OP_TYPE4:
        return type4_poll();
    case OP_SYNC:
        return sync_poll();
    case OP_WRITE:
        write_poll();
        return false;
    case OP_EMULATE:
        emulate_poll();
        return false;
    default:
        return false;
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if (s_operation == OP_NONE && !s_sync_modal && sync_snapshot_ready()) {
        render();
        return;
    }
    if (s_relayout) {
        render();
        if (s_read_modal) {
            render_read_mode();
        }
        return;
    }
    if (s_page == READ) {
        read_poll();
    }
    if (s_start_pending) {
        const bool ok = start_try();
        if (ok) {
            s_start_pending = false;
            memset(&s_v_keys, 0, sizeof s_v_keys);
        } else if (lv_tick_elaps(s_start_at) < 2500 || start_failed()) {
            return;
        }
    }
    if (lv_tick_elaps(s_last_op) < 150) {
        return;
    }
    s_last_op = lv_tick_get();
    if (op_poll()) {
        return;
    }
    op_status_paint();
}
static bool on_back(void)
{
    if (s_sync_modal) {
        sync_close(NULL);
        return true;
    }
    if (s_read_modal) {
        os_modal_close();
        return true;
    }
    if (s_page == CONTENT_KEY) {
        content_cancel(NULL);
        return true;
    }
    if (s_page == UL_KEY) {
        ultralight_key_cancel(NULL);
        return true;
    }
    if (s_page == UL_UNLOCK) {
        ul_unlock_back(NULL);
        return true;
    }
    if (s_page == UL_READER) {
        ul_reader_exit(NULL);
        return true;
    }
    if (s_page == MAGIC) {
        magic_exit(NULL);
        return true;
    }
    if (s_page == V_KEY) {
        v_cancel(NULL);
        return true;
    }
    if (s_page == NAME) {
        name_cancel(NULL);
        return true;
    }
    if (s_page == WRITE || s_page == EMULATE || s_page == CLASSIC) {
        return_cb(NULL);
        return true;
    }
    if (s_page == MEMORY || s_page == TECH || s_page == TRANSIT) {
        detail_back(NULL);
        return true;
    }
    if (s_page == PASSPORT) {
        passport_done(NULL);
        return true;
    }
    if (s_page == FILE_VIEW || s_page == DELETE_CARD) {
        go(SAVED);
        return true;
    }
    if (s_page == DICTIONARY) {
        read_tab(NULL);
        return true;
    }
    if (s_page == RESULT) {
        another_cb(NULL);
        return true;
    }
    return false;
}
static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_have_tag = s_saved = s_stopped = false;
    s_operation = OP_NONE;
    s_field = false;
    s_read_mode = BOARD_NFC_READ_AUTO;
    s_read_modal = s_read_waiting = false;
    s_magic_password_field = NULL;
    s_magic_ready = s_magic_result = false;
    s_name_field = NULL;
    s_alias[0] = s_filename[0] = 0;
    s_dump_len = 0;
    s_transit = (nfc_transit_t){0};
    s_card_profile = (nfc_card_profile_t){0};
    s_sync_notice = s_sync_op_title = 0;
    s_sync_shadow = s_sync_modified = s_sync_modal = false;
    s_ul_unlock_read = false;
    s_ul_capture = BOARD_NFC_DATA_IDLE;
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    go(READ);
    s_timer = lv_timer_create(tick, 50, NULL);
}
static void on_destroy(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    nfc_dict_ui_close();
    if (s_sync_modal || s_read_modal) {
        os_modal_close();
    }
    passport_forget();
    memory_clear();
    v_forget();
    memset(s_v_fields, 0, sizeof s_v_fields);
    memset(&s_v_keys, 0, sizeof s_v_keys);
    content_forget();
    s_content_aid_field = s_content_key_field = s_content_extra_field = s_content_number_field =
        s_content_file_field = s_content_offset_field = s_content_payload_field = s_content_pin_field =
            s_content_ref_field = NULL;
    memset(&s_content_request, 0, sizeof s_content_request);
    os_input_hide();
    stop_all();
    wake(false);
    s_ul_key_field = NULL;
    memset(s_ul_key, 0, sizeof s_ul_key);
    memset(s_ul_key_text, 0, sizeof s_ul_key_text);
    s_magic_password_field = NULL;
    memset(s_magic_password, 0, 4);
    memset(s_magic_password_text, 0, sizeof s_magic_password_text);
    s_root = s_name_field = s_status = s_progress = NULL;
}
static const char *name(void)
{
    return T(T_NAME);
}
static const os_app_t NFC_APP = {
    .id = "nfc",
    .name = name,
    .icon = AETHER_SYM_NFC,
    .color = NF_ACCENT,
    .needs_sd = true,
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    .needs_keyboard = false,
#else
    .needs_keyboard = true,
#endif
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
void app_nfc_register(void)
{
#ifdef AETHER_SIM
    static os_app_t app;
    app = NFC_APP;
    if (board_info()->target == BOARD_TARGET_T_DISPLAY_P4_AIR) {
        app.needs_keyboard = false;
    }
    os_app_register(&app);
#else
    os_app_register(&NFC_APP);
#endif
}
