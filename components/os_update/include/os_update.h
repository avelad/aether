/*
 * os_update — installing firmware, for both chips.
 *
 * WHAT THIS OWNS: the whole of "change the firmware" that does not need a
 * cable. The Updates app is its face; this is the part that must keep working
 * when nobody is looking at that face -- an install the person walked away
 * from, and the co-processor sync on the boot after a system update.
 *
 * THREE WAYS TO INSTALL, TWO KINDS OF FILE. A system image (the P4's) carries the
 * co-processor image it was built with (main/CMakeLists, EMBED_FILES), so it IS
 * the combined update: install it, reboot, and the sync below brings the
 * co-processor into step. "System only" is the same file with the carried
 * co-processor left alone; "co-processor only" is a C6/C5 image. Both of those
 * PIN the co-processor, so the next boot's sync does not quietly undo them.
 * What a file is comes from its own header (fw_image.h), never from its name.
 *
 * ONE WORKER AT A TIME, and it owns the co-processor link while it runs. The
 * link is borrowed from svc_scan, not taken: two tasks pumping one bus both
 * lose.
 *
 * THE CURTAIN IS THIS COMPONENT'S. os_busy is raised for every write, by a
 * timer that belongs to the LVGL timer list rather than to a screen, so it
 * outlives the app and is lowered when the write is over.
 *
 * Calls marked (LVGL) are for the LVGL task; everything else is a query.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fw_image.h"
#include "fw_release.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Where the card is searched: this folder, then the card's root, where a
 * file dropped at the top of the card is found too. */
#define OS_UPDATE_DIR "/sdcard/update"

/* Below this, on battery alone, nothing is written. On a cable (with or
 * without a pack) there is no minimum. */
#define OS_UPDATE_MIN_BATTERY 50

/* Boot, from app_main, before the shell: the co-processor image this system
 * carries. NULL/0 when it carries none (the simulator). */
void os_update_init(const uint8_t *carried, size_t len);

/* (LVGL) Once the shell is up: confirm this image to the bootloader, then bring
 * the co-processor into step with the image it carries unless the person has
 * pinned it. Raises the curtain only if something is actually written. */
void os_update_boot(void);

/* (LVGL) A co-processor radio has just been switched on. If the boot sync was
 * deferred because none was (airplane mode, or every radio off), it runs now. */
void os_update_radio_on(void);

/* (any task but LVGL's) The co-processor is about to be powered with no radio
 * switched on: an I/Q session or a sweep. Runs the sync if the boot left it
 * deferred and returns when it is over, or as soon as *stop. Takes no lock:
 * the LVGL task may be waiting for the caller to end. */
void os_update_before_coproc(const volatile bool *stop);

/* (LVGL) Starts what os_update_before_coproc() asked for. */
void os_update_poll(void);

/* --- what is running ----------------------------------------------------- */

typedef struct {
    fw_info_t info;          /* this system, as its own header describes it   */
    char slot[20];      /* "ota_0" -- room for a whole partition label    */
    fw_host_t host;          /* this board, for fw_image_compatible()          */
} os_update_running_t;

void os_update_running(os_update_running_t *out);

typedef enum {
    OS_UPD_CP_UNKNOWN = 0,
    OS_UPD_CP_CONNECTING,
    OS_UPD_CP_READY,
    OS_UPD_CP_ABSENT,
    /* V1 only: the C6 enumerates and never answers, and the stage register
     * says it is not our firmware -- LILYGO's ESP-AT slave, as shipped. The P4
     * cannot replace it; coproc/README.md is the one-time USB-TTL flash. */
    OS_UPD_CP_FOREIGN,
} os_update_cp_state_t;

typedef struct {
    os_update_cp_state_t state;
    char version[64];        /* as reported, without the "@slot" suffix       */
    char slot[20];
    bool sha_known;          /* the chip answered RID_LINK_REQ_APP_SHA         */
    bool matches_carried;    /* it runs exactly the image this system carries */
    bool pinned;             /* the person chose a co-processor by hand       */
} os_update_coproc_t;

/* (LVGL) Ask the co-processor what it runs, on the worker. False if the worker
 * is busy -- ask again later, the answer arrives through os_update_coproc().
 * The link is handed back once it has answered: borrowed, it stops Wi-Fi. */
bool os_update_probe(void);
void os_update_coproc(os_update_coproc_t *out);

/* (LVGL) The app is closing: give the link back, now or when the worker ends. */
void os_update_release(void);

/* --- what is on the card -------------------------------------------------- */

typedef enum {
    OS_UPD_AGE_UNKNOWN = 0,
    OS_UPD_AGE_OLDER,
    OS_UPD_AGE_SAME,
    OS_UPD_AGE_NEWER,
} os_update_age_t;

typedef struct {
    char path[160];
    char name[64];
    long size;
    fw_info_t info;
    bool compatible;
    os_update_age_t age;     /* against what it would replace, when knowable */
} os_update_file_t;

/* Reads a few hundred bytes of every .bin in OS_UPDATE_DIR and the card root.
 * Files that are not ESP images are skipped; the rest are returned, compatible
 * first, newest first. Returns the count. */
int os_update_scan(os_update_file_t *out, int max);

/* One file anywhere, described as the scan would. False when it is not an ESP
 * image. */
bool os_update_file_at(const char *path, os_update_file_t *out);

/* --- from the Internet (os_update_net.c) -----------------------------------
 *
 * Every release carries update.txt (fw_release.h); the newest one is at
 * OS_UPDATE_RELEASES "/latest/download/update.txt", which GitHub redirects to
 * the asset of the release marked latest. The system image for this board is
 * DOWNLOADED TO THE CARD, into OS_UPDATE_DIR, checked against the manifest's
 * SHA-256 and then installed exactly as a file copied there by hand would be:
 * the same header checks, the same verification, the same confirmation. The
 * copy stays on the card, so a failed install can be retried offline.
 *
 * Only the system image is offered. It carries its co-processor, and a
 * release that changed only the co-processor still rebuilt every system
 * image around it, so the system is always the combined update. */
#ifndef OS_UPDATE_RELEASES
#define OS_UPDATE_RELEASES "https://github.com/avelad/aether/releases"
#endif

typedef enum {
    OS_UPD_NET_IDLE = 0,     /* not asked yet                                  */
    OS_UPD_NET_CHECKING,
    OS_UPD_NET_FOUND,        /* `rel` is the newest release's entry for us     */
    OS_UPD_NET_DOWNLOADING,
    OS_UPD_NET_READY,        /* on the card and checked: `file` installs it    */
    OS_UPD_NET_FAILED,
} os_update_net_state_t;

typedef enum {
    OS_UPD_NET_OK = 0,
    OS_UPD_NET_E_OFFLINE,    /* no network                                     */
    OS_UPD_NET_E_HTTP,       /* the server, or the way to it                   */
    OS_UPD_NET_E_FORMAT,     /* a manifest this firmware cannot read           */
    OS_UPD_NET_E_NONE,       /* the release has nothing for this board         */
    OS_UPD_NET_E_CARD,       /* no card, or it would not take the file         */
    OS_UPD_NET_E_CORRUPT,    /* the download is not what the manifest says     */
    OS_UPD_NET_E_CANCELLED,
} os_update_net_err_t;

typedef struct {
    os_update_net_state_t state;
    os_update_net_err_t err;
    fw_release_t rel;     /* FOUND onwards                            */
    os_update_age_t age;     /* rel against the running system           */
    long bytes;   /* DOWNLOADING: so far                      */
    os_update_file_t file;    /* READY                                    */
} os_update_net_t;

/* Whether a network is up to ask. */
bool os_update_net_online(void);
/* (LVGL) Fetch the newest manifest. False while a check or download runs. */
bool os_update_net_check(void);
/* (LVGL) Download what the last check found, again after a failed attempt.
 * False when no check found anything. */
bool os_update_net_download(void);
/* (LVGL) Stop a download; the partial file is removed. */
void os_update_net_cancel(void);
void os_update_net(os_update_net_t *out);

/* --- installing ------------------------------------------------------------ */

typedef struct {
    bool ok;                 /* allowed to write now                           */
    bool external;           /* on a cable                                     */
    int percent;            /* battery, -1 when there is none or no gauge     */
} os_update_power_t;

void os_update_power(os_update_power_t *out);

typedef enum {
    OS_UPD_IDLE = 0,
    OS_UPD_VERIFY,           /* hashing the file                               */
    OS_UPD_WRITE,            /* writing a slot, or pushing to the far chip     */
    OS_UPD_RESTART,          /* the system is written; the device reboots      */
    OS_UPD_DONE,
    OS_UPD_FAILED,
} os_update_phase_t;

typedef enum {
    OS_UPD_OP_NONE = 0,
    OS_UPD_OP_SYSTEM,
    OS_UPD_OP_COPROC,
    OS_UPD_OP_SYNC,          /* the boot-time co-processor sync                */
} os_update_op_t;

typedef enum {
    OS_UPD_OK = 0,
    OS_UPD_E_POWER,          /* on battery, below the minimum                 */
    OS_UPD_E_INCOMPATIBLE,
    OS_UPD_E_READ,           /* the card                                       */
    OS_UPD_E_CORRUPT,        /* the hash does not match: a damaged copy        */
    OS_UPD_E_WRITE,          /* the flash, or the far chip refused it          */
    OS_UPD_E_LINK,           /* no co-processor to talk to                     */
    OS_UPD_E_BUSY,
    OS_UPD_E_SPACE,          /* larger than the slot                           */
} os_update_err_t;

typedef struct {
    os_update_op_t op;
    os_update_phase_t phase;
    int pct;   /* 0..100 within the phase                        */
    os_update_err_t err;
} os_update_status_t;

/* (LVGL) Start installing `f`. `keep_coproc` applies to a system image: write
 * only the system and pin the co-processor that is there. A system install
 * ends in a restart; a co-processor install ends in OS_UPD_DONE. */
os_update_err_t os_update_install(const os_update_file_t *f, bool keep_coproc);

/* A system image that arrives in pieces from a computer or a phone (the file
 * service, docs/FILE-SERVICE.md §4), written straight into the other slot: no
 * card involved. It is always the combined install. The caller has asked the
 * person, and its task does the writing: check, begin, write in order, then
 * end or abort. */
typedef enum {
    OS_UPD_VIA_CARD = 0,
    OS_UPD_VIA_USB,
    OS_UPD_VIA_BLUETOOTH,
} os_update_via_t;

/* The largest image an install can take; 0 when there is no slot. */
uint32_t os_update_slot_size(void);

/* Whether an image that starts with `head` (FW_IMAGE_HEAD_BYTES of it) and is
 * `size` long may be installed now. Fills `info` when it is an image. */
os_update_err_t os_update_stream_check(const uint8_t *head, size_t n, uint32_t size, fw_info_t *info);

/* (under os_ui_lock) Raises the curtain and opens the slot. `via` picks what
 * the warning says: over Bluetooth there is no cable to leave connected. */
os_update_err_t os_update_stream_begin(const fw_info_t *info, uint32_t size, os_update_via_t via);

/* The next bytes. After an error, abort. */
os_update_err_t os_update_stream_write(const uint8_t *buf, size_t n);

/* Drops the install; the running system stays the one that boots. */
void os_update_stream_abort(os_update_err_t why);

/* The last byte is in: validates the image and restarts into it 1.5 s after
 * returning OS_UPD_OK. An error has already ended the install. */
os_update_err_t os_update_stream_end(void);

void os_update_status(os_update_status_t *out);
bool os_update_busy(void);

/* "4,6 MB" / "961 KB", with the current language's decimal separator. */
void os_update_fmt_size(long bytes, char *out, size_t cap);

/* The chip's marketing name, "ESP32-C6". */
const char *os_update_chip_name(uint16_t chip);

#ifdef __cplusplus
}
#endif
