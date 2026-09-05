/*
 * net_creds — the Wi-Fi passwords this device has been told.
 *
 * ============================================================================
 *  THESE ARE STORED IN PLAIN TEXT. THAT IS A KNOWN DEBT, NOT AN OVERSIGHT.
 *
 *  Anyone who can read the flash can read these. On a device that has not
 *  shipped, that is an accepted trade for having the feature — and the screen
 *  where a password is typed says so, because somebody typing their home Wi-Fi
 *  key is entitled to know.
 *
 *  THEY ARE IN NVS NOW, AND STILL NOT ENCRYPTED, and the two halves of that
 *  sentence were separated deliberately. Encrypted NVS is a Kconfig option plus
 *  ONE eFuse key block — and an eFuse is a one-time bit inside the SoC, so
 *  burning it is a decision that cannot be taken back. It is deferred; see
 *  PHASE5-WIFI-JOIN §1.3 for the four options and what each one actually costs.
 *
 *  What moving here bought, ahead of that decision: when the answer comes, it
 *  is a rebuild. In a LittleFS file it would have been a data migration on a
 *  device somebody is already using.
 *
 *  WHAT MUST HAPPEN WHEN THE DECISION IS TAKEN: CONFIG_NVS_ENCRYPTION, the HMAC
 *  key-protection scheme, and delete this block. Until then the note stays on
 *  screen.
 * ============================================================================
 *
 * Not the card: a network you joined is not data you carry between devices, and
 * a password on a microSD travels to whatever reads that card next.
 *
 * Enterprise networks keep an identity and a username as well. They are not
 * more secret than the password, but they are equally personal, and splitting
 * them across two stores would mean two things to encrypt later.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "svc_net.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A flat's worth of networks. More than anyone types by hand, and small enough
 * that the whole file is one read. */
#define NET_CREDS_MAX   16
#define NET_IDENT_MAX   64
/* Where they USED to live. Kept so net_creds_load() can find a device that
 * predates the move, take them into NVS and delete the file. */
#define NET_CREDS_PATH  "/store/wifi.txt"

typedef struct {
    char     ssid[NET_SSID_MAX];
    char     password[NET_PASS_MAX];
    /* Enterprise only; empty otherwise. */
    char     identity[NET_IDENT_MAX];
    char     username[NET_IDENT_MAX];
    uint32_t saved_at_s;
    /* OFF UNLESS SOMEBODY TICKED THE BOX. See net_creds_set_auto(). */
    bool     autoconnect;
} net_cred_t;

void  net_creds_clear(void);
int   net_creds_count(void);
const net_cred_t *net_creds_at(int index);

/* Look one up by SSID, or NULL. This is what makes rejoining not mean retyping
 * — which is the whole point of storing them.
 *
 * REMEMBERING THE PASSWORD AND REMEMBERING TO CONNECT ARE DIFFERENT PROMISES,
 * and they are still separate: this one is kept for every saved network, the
 * other only for the ones that asked. §1.2 forbade reconnecting automatically
 * at all, and that was right while it was the only setting available — a device
 * that silently rejoins is a device that silently takes Remote ID off the air.
 * It is now a per-network choice, made on the screen where the password is
 * typed, defaulting to off. See net_creds_set_auto(). */
const net_cred_t *net_creds_find(const char *ssid);

/* Remember a network. Replaces an existing entry for the same SSID rather than
 * adding a second — a password that changed is the same network. The table
 * evicts the oldest when full. */
bool net_creds_put(const char *ssid, const char *password,
                   const char *identity, const char *username, uint32_t now_s);

/* Forget one. Returns false when there was nothing to forget. */
bool net_creds_forget(const char *ssid);

/* --- rejoining without being asked ---------------------------------------
 *
 * ONLY WHEN THE WI-FI TOGGLE IS SWITCHED ON, and never on its own. Joining a
 * network stops the aircraft receiver (ARCHITECTURE §8.1), so a device that
 * reconnects whenever a familiar network is in range is a device that goes deaf
 * without telling anyone. Tying it to the toggle means the person who switches
 * Wi-Fi on is the person who accepted that cost, at the moment they accepted
 * it — and with Remote ID on, the toggle cannot be on at all, so this never
 * fires behind it.
 *
 * Off by default, including for every network saved before this existed: an
 * absent field parses as off, which is the answer that surprises nobody. */
bool net_creds_set_auto(const char *ssid, bool on);
bool net_creds_auto(const char *ssid);

/* Text form and back, pure so the format is host-testable with no filesystem.
 * Tab-separated: a Wi-Fi password may contain spaces, and frequently does. */
size_t net_creds_format(char *out, size_t cap);
int    net_creds_parse(const char *text, int *bad);

bool net_creds_load(void);
bool net_creds_save(void);

#ifdef __cplusplus
}
#endif
