/*
 * Shared inside app_settings only. Not a public API — nothing outside this
 * component may include it.
 *
 * app_settings.c had grown to 1 851 lines holding eighteen detail screens, two
 * string tables and the mirroring machinery. The connections group — the five
 * radios, the network list and the tracker watch — is the newest and most
 * self-contained third of it, so it moved out. This header is the seam.
 */
#pragma once

#include "lvgl.h"
#include "os_i18n.h"
#include "os_svc.h"

#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif

/* The LoRa antenna selector (the SKY13453) exists on V1 only, and so does
 * Settings › Antennas: V2 and the AIR compile none of it. The simulator keeps
 * it and shows it only when it models a V1 (settings_antenna_present()). */
#if defined(AETHER_SIM) || (defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
                               !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2))
#define SETTINGS_HAS_ANTENNA_SELECTOR 1
#else
#define SETTINGS_HAS_ANTENNA_SELECTOR 0
#endif

/* V1 can carry an SX1262 in place of the LR2021; it hears ADS-B alone, and
 * Air traffic's detail names it (settings_radios.c). The same boards as the
 * antenna selector: V2 and the AIR compile none of it. */
#define SETTINGS_HAS_SX1262 SETTINGS_HAS_ANTENNA_SELECTOR

/* The detail screens' string ids. Shared because both files draw rows from the
 * same table — settings_d() resolves them. */
enum {
    D_CLOCK24,
    D_TIMEZONE,
    D_DATEFMT,
    D_WEEKSTART,
    D_WK_AUTO,
    D_BAT_STATUS,
    D_CHARGING,
    D_DISCHARGING,
    D_FULL,
    D_LEVEL,
    D_HEALTH,
    D_CYCLES,
    D_TOFULL,
    D_TOEMPTY,
    D_LASTFULL,
    D_UNKNOWN,
    D_BAT_NA,
    D_RESET_WARN,
    D_RESET_BTN,
    D_RESET_CONFIRM,
    D_RESET_CANCEL,
    D_RESET_CONFIRM_WARN,
    D_RESET_DO,
    D_RESET_GROUP,
    D_RESET_KEEP,
    /* What the gauge reports beyond a percentage — the half that moves while
     * somebody is looking at it. */
    D_BAT_NOW,
    D_BAT_PACK,
    D_BAT_DRAW,
    D_BAT_IN,
    D_BAT_POWER,
    D_BAT_VOLT,
    D_BAT_TEMP,
    D_BAT_CAP,
    D_BAT_LEFT,
    D_BAT_TILL_FULL,
    /* Where the power comes from, which a percentage cannot say. */
    D_BAT_SOURCE,
    D_SRC_BATTERY,
    D_SRC_EXTERNAL,
    D_SRC_EXT_ONLY,
    D_BAT_NONE,
    D_BAT_ON_CABLE,
    /* The keyboard accessory. */
    D_KBD_PRESENT,
    D_KBD_ABSENT,
    D_KBD_BACKLIGHT,
    D_KBD_LEDS,
    D_KBD_NONE_NOTE,
    D_KBD_MODE,
    D_KBD_M_SCREEN,
    D_KBD_M_PHYS,
    D_KBD_M_BOTH,
    D_KBD_ROT,
    D_KBD_KEYS_NOTE,
    /* what the three indicator LEDs show, and the legend under the choice */
    D_KBD_L_RADIO,
    D_KBD_L_KEYS,
    D_KBD_L_OFF,
    D_KBD_L_CAPS,
    D_KBD_L_24,
    D_SD_NONE,
    D_SD_TOTAL,
    D_SD_USED,
    D_SD_FREE,
    /* the internal partition, and the broom for it */
    D_INTERNAL,
    D_INT_NOTE,
    D_INT_ITEMS,
    D_LOW,
    D_PRUNE,
    D_PRUNE_OLDER,
    D_P_1M,
    D_P_3M,
    D_P_6M,
    D_P_1Y,
    D_PRUNE_CHECK,
    D_PRUNE_N,
    D_PRUNE_NONE,
    D_PRUNE_DONE,
    D_PRUNE_KEEPS,
    D_GPS_EN,
    D_RESTART,
    D_HOT,
    D_WARM,
    D_COLD,
    D_FACTORY,
    D_GNSS_STATE,
    D_TILE_SRC,
    D_TILE_NONE,
    D_TILE_USED,
    D_VOLUME,
    D_RINGER,
    D_R_SOUND,
    D_R_SOUND_ONLY,
    D_R_VIB,
    D_R_SIL,
    D_HAPTIC,
    D_HAPTIC_KEYS,
    D_HAPTIC_STR,
    D_NO_HAPTIC,
    D_RID_BG,
    D_MESH_BG,
    D_WIFI,
    D_BT,
    D_WIFI_NOTE,
    D_BT_NOTE,
    D_RID_NOTE,
    D_MESH_NOTE,
    D_TRAFFIC_COPROC,
    D_TRAFFIC_LR,
    D_TRAFFIC_LR_NOTE,
    D_TRAFFIC_NONE,
    D_TRAFFIC_FSK,
    /* Meshtastic's own radio settings. The note ids above are the background
     * service; these are what the radio is configured with. */
    D_MESH_IDENTITY,
    D_MESH_RADIO,
    D_MESH_SHARE_RADIO,
    D_MESH_REGION,
    D_MESH_RF_NOTE,
    D_MESH_PRESET,
    D_MESH_COMMUNITY,
    D_MESH_COMMUNITY_TAG,
    D_MESH_PROFILE_KEEPS,
    D_MESH_NONE,
    D_MESH_HOPS,
    D_MESH_POWER,
    D_MESH_POWER_MAX,
    D_MESH_POWER_NOTE,
    D_MESH_TX_BLOCKED,
    D_MESH_AIRTIME,
    D_MESH_AIRTIME_OF,
    D_MESH_CHAN_USE,
    D_MESH_LAST_MIN,
    D_MESH_AIRTIME_NOTE,
    D_MESH_AIRTIME_HIGH,
    D_MESH_AIRTIME_SPENT,
    D_MESH_ALERTS,
    D_MESH_ALERT_DIRECT,
    D_MESH_ID,
    D_MESH_NOID,
    D_MESH_ANT_INT,
    D_MESH_ANT_EXT,
    D_MESH_CHAN_NEW,
    D_MESH_CHAN_NAME,
    D_MESH_CHAN_SAVE,
    D_MESH_CHAN_DELETE,
    D_MESH_CHAN_NEW_NOTE,
    D_MESH_LONG,
    D_MESH_SHORT,
    D_MESH_NAME_NOTE,
    D_MESH_SHORT_BAD,
    D_MESH_STATUS,
    D_MESH_STATUS_BYTES,
    D_MESH_STATUS_SENT,
    D_MESH_STATUS_SENT_ONLY,
    D_MESH_STATUS_FIRST,
    D_MESH_STATUS_SENDING,
    D_MESH_STATUS_OFF,
    D_MESH_SHARE,
    D_MESH_SHARE_ADD,
    D_MESH_SHARE_NOTE,
    D_MESH_CHANS,
    D_MESH_CHAN_PRIMARY,
    D_MESH_CHAN_EMPTY,
    D_MESH_CHAN_CLEAR,
    D_MESH_CHAN_PUBLIC,
    D_MESH_CHAN_PRIVATE,
    D_MESH_CHAN_HASH,
    D_MESH_CHAN_KEY,
    D_MESH_CHAN_SLOT,
    D_MESH_CHAN_PUBLIC_NOTE,
    D_MESH_CHAN_CLEAR_NOTE,
    D_MESH_CHAN_FORGET,
    D_MESH_CHAN_JOIN,
    D_MESH_CHAN_CREATE,
    D_MESH_CHAN_COUNT,
    D_MESH_CHAN_SECONDARY,
    D_MESH_CHAN_SCAN,
    D_MESH_CHAN_LINK,
    D_MESH_CHAN_PASTE,
    D_MESH_CHAN_PREVIEW,
    D_MESH_CHAN_INVALID,
    D_MESH_CHAN_FULL,
    D_MESH_CHAN_REMOVE,
    D_MESH_CHAN_REMOVE_TITLE,
    D_MESH_CHAN_REMOVE_NAMED,
    D_MESH_CHAN_REMOVE_NOTE,
    D_MESH_CHAN_CANCEL,
    D_MESH_CHAN_PRIMARY_NOTE,
    D_MESH_CHAN_SAVE_ERROR,
    D_MESH_CHAN_NAME_ERROR,
    D_MESH_CHAN_LINK_NOTE,
    D_SD_BREAKDOWN,
    D_SD_PHOTOS,
    D_SD_TILES,
    D_SD_RECS,
    D_SD_NOTES,
    D_SD_MUSIC,
    D_SD_MESH,
    D_SD_APPDATA,
    D_TRACKERS,
    D_TRACKERS_NOTE,
    D_VENDOR_DB,
    D_VENDOR_YES,
    D_VENDOR_NO,
    D_VENDOR_NOTE,
    D_RESTART_HINT,
    D_RESTART_HOT,
    D_RESTART_WARM,
    D_RESTART_COLD,
    D_RESTART_FACTORY,
    D_SIGNAL,
    D_NOW,
    D_LAST60,
    D_NET,
    D_SECURITY,
    D_CHANNEL,
    D_BAND,
    D_PHY,
    D_BSSID,
    D_SEEN_SINCE,
    D_BEACONS,
    D_HIDDEN,
    D_OPEN_NET,
    D_WJ_PASS,
    D_WJ_SHOW,
    D_WJ_JOIN,
    D_WJ_SWITCHING,
    D_WJ_ASSOC,
    D_WJ_DHCP,
    D_WJ_DONE,
    D_WJ_DISCONNECT,
    D_WJ_E_PASS,
    D_WJ_E_NOTFOUND,
    D_WJ_E_NOADDR,
    D_WJ_E_CAPTIVE,
    D_WJ_E_COPROC,
    D_WJ_E_OTHER,
    D_WJ_NOBACKEND,
    D_WJ_IDENT,
    D_WJ_USER,
    D_WJ_ENT_NOTE,
    D_WJ_FORGET,
    D_WJ_OWE,
    D_WJ_OPENNET,
    D_WJ_AUTO,
    D_WJ_AUTO_NOTE,
    D_WJ_AUTOJOIN,
    /* --- the Red section: Ethernet, Wi-Fi and what each of them has --- */
    D_ETH,
    D_ETH_NOTE,
    D_ETH_OFF_NOTE,
    D_NET_PRIORITY,
    D_IN_USE,
    D_STANDBY,
    D_LINK,
    D_NO_CABLE,
    D_DUPLEX_FULL,
    D_DUPLEX_HALF,
    D_IPADDR,
    D_NETMASK2,
    D_ROUTER,
    D_DNS,
    D_NO_CONN,
    D_OTHER_NETS,
    D_KNOWN_NETS,
    D_SAVED_NET,
    D_AUTOJOIN_SHORT,
    /* the Wi-Fi screen's card, the joined network's screen, hidden networks */
    D_WIFI_OFF,
    D_WIFI_OFF_SUB,
    D_PICK_NET,
    D_ETH_FIRST,
    D_AWAY,
    D_OPEN_SHORT,
    D_CONNECTION,
    D_SHARE_QR_NET,
    D_JOIN_HIDDEN,
    D_WH_NAME,
    D_WH_NAME_HINT,
    D_SEC_NONE,
    D_SEC_PSK,
    D_SEC_ENT,
    D_WH_E_NAME,
    D_WH_E_LONG,
    D_WH_E_USER,
    D_WH_NOTE,
    D_WJ_E_NOTFOUND_H,
    D_VDB_RATE,
    D_VDB_LEFT,
    D_VDB_GOT,
    D_OFF_STATE,
    D_ADDRESS,
    D_SHARE_NET,
    D_PASS_HINT,
    D_SHARE_QR,
    D_DL,
    D_DL_EXTENDED,
    D_DL_EXTENDED_NOTE,
    D_DL_URL,
    D_DL_KEY,
    D_DL_STATS,
    D_DL_NOTE,
    D_CLEAR,
    D_CLEAR_OK,
    /* "Connected" -- the Ethernet row. The co-processor firmware screen that
     * also used it moved to the Updates app (os_update). */
    D_CP_CONN,
    /* --- the vendor tables, built in settings_vendor.c --- */
    D_VDB,
    D_VDB_STATE,
    D_VDB_WHEN,
    D_VDB_OUI,
    D_VDB_SIG,
    D_VDB_SIZE,
    D_VDB_INSTALLED,
    D_VDB_ABSENT,
    D_VDB_NEVER,
    D_VDB_UNDATED,
    D_VDB_CHECKING,
    D_VDB_FETCH_OUI,
    D_VDB_FETCH_SIG,
    D_VDB_WRITING,
    D_VDB_DONE,
    D_VDB_CANCELLED,
    D_VDB_UPDATE,
    D_VDB_CANCEL,
    D_VDB_DELETE,
    D_VDB_DELETE_OK,
    D_VDB_NEED_NET,
    D_VDB_NOTE,
    D_VDB_E_OFFLINE,
    D_VDB_E_HTTP,
    D_VDB_E_FORMAT,
    D_VDB_E_SPACE,
    D_VDB_E_MEMORY,
    D_VDB_E_WRITE,
    /* --- the ADS-B aircraft database, settings_aircraft.c (LR2021 only) --- */
    D_ADB,
    D_ADB_FETCH,
    D_ADB_NOTE,
    D_ADB_E_CARD,
    D_ADB_OPS,
    D_ADB_FETCH_OPS,
    /* --- the LoRa antenna, settings_antenna.c (V1 only) --- */
    D_ANT_RADIO,
    D_ANT_USERS,
    D_ANT_WARN_SX,
    D_ANT_WARN_LR,
    D_ANT_NOTE_SX,
    D_ANT_NOTE_LR,
    D_MESH_AUTO_HOPS,
    D_MESH_CAD,
    D_MESH_CAD_AUTO,
    D_MESH_CONGESTION,
    D_MESH_HOPS_EFFECTIVE,
    D_MESH_HOPS_LEARNING,
    D_MESH_ROUTINE_NOTE,
    D_MESH_TX_EXPIRED,
    D_MESH_TX_FAILED,
    D_MESH_TX_READY,
    D_MESH_TX_STATE,
    D_MESH_TX_UTIL,
    D_MESH_TX_WAIT,
    D_BLE_AGAIN,
    D_BLE_BUSY,
    D_BLE_BUSY_BODY,
    D_BLE_CODE,
    D_BLE_CODE_BODY,
    D_BLE_CONNECT,
    D_BLE_CONNECTED,
    D_BLE_CONNECTED_BODY,
    D_BLE_CONNECTED_TO,
    D_BLE_CONNECTING,
    D_BLE_CONNECT_NOTE,
    D_BLE_EXPIRED,
    D_BLE_EXPIRED_BODY,
    D_BLE_FAILED,
    D_BLE_FAILED_BODY,
    D_BLE_FORGET,
    D_BLE_FORGET_ALL,
    D_BLE_FORGET_ALL_OK,
    D_BLE_FORGET_NOTE,
    D_BLE_FORGET_OK,
    D_BLE_LEFT,
    D_BLE_LOADING,
    D_BLE_NONE,
    D_BLE_NOREPLY,
    D_BLE_NOREPLY_BODY,
    D_BLE_OFF,
    D_BLE_OFF_BODY,
    D_BLE_RECEIVING,
    D_BLE_REMEMBERED,
    D_BLE_TITLE,
    D_BLE_UNNAMED,
    D_BLE_VISIBLE,
    D_BLE_VISIBLE_BODY,
    /* --- the file service's question on the cable, settings_filesvc.c --- */
    D_USB_ACCESS,
    D_USB_ASK,
    D_USB_ASK_NOTE,
    D_COUNT
};

/* --- the shell's layout vocabulary, so a screen looks like the others --- */

lv_obj_t *settings_card(lv_obj_t *root);
/* A screen's scrollable root, with its first card already made. */
lv_obj_t *settings_detail_root(lv_obj_t *root, const char *title);
/* A control too wide to share a line with its label: label above, control
 * full-width below, and room for a hint under that. */
lv_obj_t *settings_stacked(lv_obj_t *parent, const char *text);
/* The sentence under a control, saying what it is for. */
void settings_hint(lv_obj_t *parent, const char *text);

/* A row with a label on the left; the caller adds the control on the right. */
lv_obj_t *settings_row(lv_obj_t *parent, const char *text);
/* A row whose right-hand side is just text. */
void settings_info_row(lv_obj_t *card, const char *k, const char *v);
/* The same, handing back the value label so a screen can keep rewriting it.
 *
 * WHY A HANDLE AND NOT A REBUILD. An address, a link speed and a signal reading
 * all change while somebody is looking at them, and the obvious way to follow
 * that -- clear the card and build it again -- destroys whatever had the focus
 * and throws away the scroll position. Every live value on the network screens
 * is a label somebody wrote once and rewrites on a timer. */
lv_obj_t *settings_value_row(lv_obj_t *card, const char *k, const char *v);

/* A dropdown that behaves on this screen.
 *
 * lv_dropdown_create() alone has two faults here, both visible and both
 * LVGL's rather than ours:
 *
 *   - The arrow is drawn over the content area, so a value longer than the
 *     box runs UNDER it instead of being clipped before it.
 *   - lv_dropdown_open() sizes the open list to its content and aligns it to
 *     the dropdown's LEFT edge. It clamps vertically -- it will drop upwards
 *     when there is no room below -- and does nothing at all horizontally, so
 *     a wide list on a right-hand control runs off the side of the screen.
 *
 * Both are handled here, once, for every dropdown in Settings. `width` is the closed width; the open list sizes itself and is kept
 * on screen. */
lv_obj_t *settings_dropdown(lv_obj_t *parent, int32_t width);

/* Set a dropdown's options AND size the box to the longest of them.
 *
 * Use this instead of lv_dropdown_set_options() on this screen. A fixed width
 * cannot be right: the value has to fit in whichever language is loaded, and
 * German is not Spanish. Measuring is the only version of "wide enough" that
 * survives a translation. */
void settings_dropdown_options(lv_obj_t *dd, const char *opts);
/* A small heading above a card. */
lv_obj_t *settings_group_head(lv_obj_t *root, const char *text);
/* The detail-screen string table (DSTR). */
const char *settings_d(int id);

/* --- mirroring: keeping a screen honest while the shade is over it ---
 *
 * Every tile and slider in the control centre has a twin on some Settings
 * screen, and the shade opens OVER that screen. A widget that read its value
 * once sits there showing a stale position while the tile above says the
 * opposite. A screen registers what it mirrors; one timer puts them right.
 */
typedef enum {
    MIRROR_SWITCH,
    MIRROR_SLIDER,
    MIRROR_DROPDOWN,
    MIRROR_TEXT
} mirror_kind_t;

void settings_mirror_add(lv_obj_t *obj, mirror_kind_t kind, int (*read)(void));
/* A label that follows a string reader, for the status text on the settings
 * list -- which is the summary of the whole device and was drawn once. */
void settings_mirror_add_text(lv_obj_t *label, const char *(*read)(void));
/* Call once per screen, after its widgets exist. `parent`'s deletion tears the
 * mirroring down. */
void settings_mirror_start(lv_obj_t *parent);

/* --- the connections screens, built in settings_radios.c --- */

void settings_wifi_detail(lv_obj_t *root);
/* Red: the two transports and the co-processor, in settings_net.c. */
void settings_net_detail(lv_obj_t *root);
void settings_eth_detail(lv_obj_t *root);
/* Names a net_phy_t for a screen. Empty for NET_PHY_NONE, so a caller can test
 * it rather than printing "unknown". */
const char *settings_phy_name(uint8_t phy);
void settings_bt_detail(lv_obj_t *root);
/* Connect over Bluetooth and the remembered devices (settings_ble.c). */
void settings_ble_section(lv_obj_t *root);
void settings_traffic_detail(lv_obj_t *root);
/* An LR2021 choice in Settings' words (svc_air_lr_t; an int to keep svc_air.h out). */
const char *settings_traffic_lr_name(int lr);
void settings_mesh_detail(lv_obj_t *root);
void settings_airplane_cb(lv_event_t *e);
/* Readers the connections screens mirror against. */
int settings_rd_rid(void);
int settings_rd_wifi(void);
int settings_rd_bt(void);
int settings_rd_mesh(void);
int settings_rd_air(void);
int settings_rd_trk(void);

/* The card over USB, a group of the storage screen (settings_filesvc.c). */
void settings_filesvc_section(lv_obj_t *root);

/* --- the vendor tables, built in settings_vendor.c --- */
void settings_vendor_detail(lv_obj_t *root);
/* --- the ADS-B aircraft database, settings_aircraft.c --- */
void settings_aircraft_detail(lv_obj_t *root);
#if SETTINGS_HAS_ANTENNA_SELECTOR
/* --- the LoRa antenna, settings_antenna.c --- */
bool settings_antenna_present(void);
const char *settings_antenna_status(void);
void settings_antenna_detail(lv_obj_t *root);
#endif

void settings_control_detail(lv_obj_t *root);

/* Personal settings retain their controls and drafts across rotation. */
void settings_home_create(lv_obj_t *root, const char *title);
void settings_lock_create(lv_obj_t *root, const char *title);
void settings_gnss_create(lv_obj_t *root, const char *title);

/* Shared composition and local feedback for every Settings detail view. */
const char *settings_page_name(void (*build)(lv_obj_t *));
lv_obj_t *settings_page_parent(lv_obj_t *root);
lv_obj_t *settings_note_create(lv_obj_t *parent);
void settings_style_button(lv_obj_t *button);
void settings_feedback(lv_obj_t *origin, const char *text, bool error);
void settings_refresh(lv_obj_t *origin);

enum {
    Q_APPLY,
    Q_RESTART_NOTE,
    Q_SAVED,
    Q_NAME_SAVED,
    Q_ERROR,
    Q_DELETED,
    Q_BEHAVIOR,
    Q_PROVIDER,
    Q_CACHE,
    Q_CLOCK,
    Q_ALLOWED,
    Q_ALLOWED_NOTE,
    Q_MAP_NOTE,
    Q_MAP_ERROR,
    Q_MANAGE,
    Q_CALIBRATE,
    Q_COUNT
};
const char *settings_q(int id);

/* A second tap confirms; an unattended action disarms after five seconds. */
bool settings_confirm_action(lv_obj_t *button, const char *normal, const char *confirm);
void settings_confirm_reset(lv_obj_t *origin);

void settings_group_visible(lv_obj_t *card, bool visible);
