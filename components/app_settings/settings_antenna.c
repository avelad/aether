/*
 * Settings › Antennas — which antenna the LoRa radio uses, and what that
 * means. V1 only: its SKY13453 picks between the antenna on the board and the
 * MMCX socket (board.h, "THE SKY13453 SELECTS AN ANTENNA, NOT A RADIO"). V2
 * and the AIR have no selector, so they have no such section and none of this
 * is compiled for them (CMakeLists.txt); the simulator builds it and shows it
 * only for V1.
 *
 * On the LR2021 SKU ADS-B, Espectro, Sub-GHz and any app from the card that
 * asks for the LR2021 (Walkie, for one) use the same antenna as Meshtastic, so
 * the choice lives on its own and Meshtastic links here.
 *
 * External stays a session choice: board_lora_set_antenna() is not persisted
 * and every boot lands on the internal antenna.
 */
#include "settings_internal.h"

#if SETTINGS_HAS_ANTENNA_SELECTOR

#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "board.h"
#include "os_core.h"
#include "os_appload.h"
#include "os_metrics.h"

static lv_obj_t *s_int, *s_ext;

bool settings_antenna_present(void)
{
#ifdef AETHER_SIM
    /* The simulator models every board; only V1 has the selector. */
    return board_info()->target == BOARD_TARGET_T_DISPLAY_P4;
#else
    return true;
#endif
}

const char *settings_antenna_status(void)
{
    return board_lora_antenna() == BOARD_ANT_EXTERNAL ? settings_d(D_MESH_ANT_EXT)
                                                      : settings_d(D_MESH_ANT_INT);
}

static void paint(void)
{
    if (!s_int || !s_ext) {
        return;
    }
    const bool ext = board_lora_antenna() == BOARD_ANT_EXTERNAL;
    lv_obj_set_style_bg_color(s_int, lv_color_hex(ext ? 0x21262d : 0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ext, lv_color_hex(ext ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
}

static void pick_cb(lv_event_t *e)
{
    board_lora_set_antenna((board_lora_ant_t)(intptr_t)lv_event_get_user_data(e));
    paint();
}

static lv_obj_t *chip(lv_obj_t *bar, const char *text, board_lora_ant_t which)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_width(b, 0);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_radius(b, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)which);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

/* A built-in app on this antenna. Sub-GHz only while it is the LoRa chip that
 * serves it; Air traffic is on every board, and only its LR2021 half is here. */
static bool builtin_on_antenna(const char *id)
{
    static const char *const LR[] = {"meshtastic", "traffic", "espectro", "subghz"};
    for (size_t i = 0; i < sizeof LR / sizeof LR[0]; i++) {
        if (strcmp(id, LR[i]) == 0) {
            if (!strcmp(id, "subghz")) {
                return board_subghz_radio() == BOARD_SUBGHZ_RADIO_LR2021 ||
                       board_subghz_radio() == BOARD_SUBGHZ_RADIO_SX1262;
            }
            if (!strcmp(id, "traffic")) {
                return board_lora_air868_available();
            }
            return true;
        }
    }
    return false;
}

/* An app from the card is on this antenna when its manifest asks for the
 * LR2021, the walkie engine, the FM radio or the on-chip FFT, which always use the LoRa
 * radio; or LoRa, a packet radio, wM-Bus or level runs on a board whose LoRa
 * chip is the LR2021. Installed or not is the card's business, so nothing here
 * names one. */
static bool card_app_on_antenna(const os_app_t *app)
{
    return os_appload_requires(app, "lr2021") || os_appload_requires(app, "walkie") ||
           os_appload_requires(app, "fft") || os_appload_requires(app, "fm") ||
           ((os_appload_requires(app, "lora") || os_appload_requires(app, "radio") ||
                os_appload_requires(app, "wmbus") || os_appload_requires(app, "pulses")) &&
               board_lora_kind() == BOARD_LORA_LR2021);
}

/* The apps on this antenna, by their own localized names, in Home's
 * registration order: the built-in ones, then the card's. */
static void users_text(char *out, size_t cap)
{
    size_t k = 0;
    out[0] = '\0';
    for (int i = 0; i < os_app_count(); i++) {
        const os_app_t *app = os_app_at(i);
        if (!os_app_hardware_present(app) || !(builtin_on_antenna(app->id) || card_app_on_antenna(app))) {
            continue;
        }
        k += (size_t)snprintf(out + k, cap > k ? cap - k : 0, "%s%s", k ? " \xC2\xB7 " : "", os_app_name(app));
        if (k >= cap) {
            break;
        }
    }
}

static void gone_cb(lv_event_t *e)
{
    (void)e;
    s_int = s_ext = NULL;
}

void settings_antenna_detail(lv_obj_t *root)
{
    const bool lr2021 = board_lora_kind() == BOARD_LORA_LR2021;
    lv_obj_add_event_cb(root, gone_cb, LV_EVENT_DELETE, NULL);

    char head[64];
    snprintf(head, sizeof head, "%s \xC2\xB7 %s", settings_d(D_ANT_RADIO), lr2021 ? "LR2021" : "SX1262");
    lv_obj_t *c = settings_detail_root(root, settings_page_name(settings_antenna_detail));
    settings_group_head(root, head);
    /* settings_detail_root made the first card; the head belongs above it. */

    lv_obj_t *bar = lv_obj_create(c);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(bar, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    s_int = chip(bar, settings_d(D_MESH_ANT_INT), BOARD_ANT_INTERNAL);
    s_ext = chip(bar, settings_d(D_MESH_ANT_EXT), BOARD_ANT_EXTERNAL);
    paint();

    if (lr2021) {
        char users[160];
        users_text(users, sizeof users);
        /* Stacked, the name over the list: five app names do not fit beside it. */
        lv_obj_t *ur = settings_stacked(c, settings_d(D_ANT_USERS));
        lv_obj_t *users_label = lv_label_create(ur);
        lv_label_set_text(users_label, users);
        lv_obj_set_width(users_label, LV_PCT(100));
        lv_label_set_long_mode(users_label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_color(users_label, lv_color_hex(0x7d8590), LV_PART_MAIN);
    }

    /* Said before the switch is touched: what goes out through the socket. */
    lv_obj_t *warn = settings_note_create(root);
    lv_label_set_text(warn, settings_d(lr2021 ? D_ANT_WARN_LR : D_ANT_WARN_SX));
    lv_label_set_long_mode(warn, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(warn, LV_PCT(100));
    lv_obj_set_style_text_font(warn, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(warn, lv_color_hex(0xe3902b), LV_PART_MAIN);
    lv_obj_set_style_bg_color(warn, lv_color_hex(0x2b2412), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(warn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(warn, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(warn, 16, LV_PART_MAIN);

    settings_hint(root, settings_d(lr2021 ? D_ANT_NOTE_LR : D_ANT_NOTE_SX));
}

#endif /* SETTINGS_HAS_ANTENNA_SELECTOR */
