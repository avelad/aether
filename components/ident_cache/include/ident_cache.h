/*
 * ident_cache — what a GATT walk found, kept so it never has to be done twice.
 *
 * PHASE5-ANALYSIS §11.9 replaced a proposed polling interval with this, and the
 * reasoning is worth keeping next to the code: the Device Information Service
 * holds model, manufacturer, serial, firmware and hardware revision, and **none
 * of them change for the life of the device**. Re-reading them on a timer costs
 * a connection every time — and a connection makes the co-processor leave the
 * Remote ID sniffer's channel schedule. Reading once and remembering costs
 * nothing after the first time.
 *
 * WHY THE KEY WORKS, which is the obvious objection. Caching by address looks
 * broken in a world of address randomisation. But §11.9.5 lines up which
 * devices do which:
 *
 *   phones and Apple accessories  rotate their address  AND refuse a GATT walk
 *   sensors, dev boards, smart-home kit  keep a public address  AND answer one
 *
 * The cache is valid precisely where GATT works. The devices that would break
 * the key are the ones that never let you fill it in.
 *
 * WHERE IT LIVES: `storage`, the LittleFS partition — not the microSD. A
 * scanner has to work with no card in it, and this is small: a few hundred
 * bytes per device, capped.
 *
 * ONE FIELD IS NOT IMMUTABLE. The battery level changes, and a cached battery
 * reading is a reading from whenever the walk happened. It is kept with its
 * timestamp and must be shown as an observation with a date on it, never as a
 * current value.
 *
 * Pure C on buffers: the format and the table are host-tested, and only the two
 * load/save calls at the bottom touch a filesystem.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Long enough for the strings a Device Information Service actually returns.
 * Shorter than GATT_VAL_LEN on purpose: this is what we keep for ever, and the
 * developer view's full tree is deliberately NOT cached — it is a debugging
 * artefact, not an identity. */
#define IDENT_STR_MAX   32

/* A flat's worth of sensors and dev boards, and no more. At about 170 bytes an
 * entry this is ~11 KB, which fits `storage` without argument. The table evicts
 * the least recently confirmed, because an identity nobody has re-seen in
 * months is the one least likely to be asked for. */
#define IDENT_MAX       64

#define IDENT_PATH      "/store/ble_ident.txt"

typedef struct {
    uint8_t  addr[6];
    char     manufacturer[IDENT_STR_MAX];
    char     model[IDENT_STR_MAX];
    char     serial[IDENT_STR_MAX];
    char     firmware[IDENT_STR_MAX];
    char     hardware[IDENT_STR_MAX];

    /* The mutable one. `battery_at_s` is when it was read, and the UI is
     * required to show that rather than pass it off as current. */
    bool     has_battery;
    uint8_t  battery;
    uint32_t battery_at_s;

    uint32_t walked_at_s;      /* when the walk that produced this happened */
    uint32_t confirmed_at_s;   /* last time we heard from this address at all */
} ident_t;

void  ident_cache_clear(void);
int   ident_cache_count(void);
ident_t *ident_cache_at(int index);

/* Look one up. NULL when we have never walked it — which is the answer for most
 * devices in a street and is not an error. */
ident_t *ident_cache_find(const uint8_t addr[6]);

/* Record a walk. Any field passed as NULL or "" is left alone rather than
 * blanked: a second walk that could not read the serial must not erase the
 * serial the first one got. Returns the entry, or NULL only if `addr` is NULL.
 *
 * `battery` is applied only when `has_battery` — a walk that did not read it
 * must not turn a known level into zero. */
ident_t *ident_cache_put(const uint8_t addr[6], uint32_t now_s,
                         const char *manufacturer, const char *model,
                         const char *serial, const char *firmware,
                         const char *hardware,
                         bool has_battery, uint8_t battery);

/* Note that this address is still around, without doing a walk. Keeps the
 * eviction order meaningful — a device seen every day should outlive one last
 * heard in March. No-op for an address we have never walked. */
void ident_cache_touch(const uint8_t addr[6], uint32_t now_s);

/* Forget one. Returns false when there was nothing to forget. The settings
 * screen needs this: a cached identity is the one thing here that persists
 * across reboots, so there has to be a way to drop it. */
bool ident_cache_forget(const uint8_t addr[6]);

/* Age of the cached battery reading, in seconds, or UINT32_MAX when there is
 * none. A clock that went backwards reports 0 rather than an enormous number,
 * the same rule the node list and the message store follow. */
uint32_t ident_battery_age_s(const ident_t *e, uint32_t now_s);

/* Text form and back. Pure, so the format is testable with no filesystem.
 * Unreadable lines are skipped and counted in `*bad`, never fatal. */
size_t ident_cache_format(char *out, size_t cap);
int    ident_cache_parse(const char *text, int *bad);

bool ident_cache_load(void);
bool ident_cache_save(void);

#ifdef __cplusplus
}
#endif
