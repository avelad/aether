/*
 * net_creds — the Wi-Fi passwords this device has been told.
 *
 * ============================================================================
 *  THESE ARE STORED IN PLAIN TEXT. THAT IS A KNOWN DEBT, NOT AN OVERSIGHT.
 *
 *  PHASE5-WIFI-JOIN §1.1 made encrypted NVS the prerequisite for keeping a
 *  password, and it is not built: CONFIG_NVS_ENCRYPTION needs one of two
 *  key-protection schemes and both burn eFuses irreversibly, which needs a
 *  board on a desk and a person's decision (ARCHITECTURE §7.8).
 *
 *  So anyone who can read the flash can read these. On a device that has not
 *  shipped, with no user data on it, that is an acceptable trade for having the
 *  feature — and the screen where a password is typed says so, because somebody
 *  typing their home Wi-Fi key is entitled to know.
 *
 *  WHAT MUST HAPPEN WHEN THE BOARD ARRIVES: turn on NVS encryption, move this
 *  file into it, and delete this block. Until then the note stays on screen.
 * ============================================================================
 *
 * Storage is `os_store` — the internal LittleFS partition — and not the card,
 * because a network you joined is not data you carry between devices, and a
 * password on a microSD travels to whatever reads that card next.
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
#define NET_CREDS_PATH  "/store/wifi.txt"

typedef struct {
    char     ssid[NET_SSID_MAX];
    char     password[NET_PASS_MAX];
    /* Enterprise only; empty otherwise. */
    char     identity[NET_IDENT_MAX];
    char     username[NET_IDENT_MAX];
    uint32_t saved_at_s;
} net_cred_t;

void  net_creds_clear(void);
int   net_creds_count(void);
const net_cred_t *net_creds_at(int index);

/* Look one up by SSID, or NULL. This is what makes rejoining not mean retyping
 * — which is the whole point of storing them, since §1.2 forbids reconnecting
 * automatically. Remembering the password and remembering to connect are
 * different promises, and only the first one is kept. */
const net_cred_t *net_creds_find(const char *ssid);

/* Remember a network. Replaces an existing entry for the same SSID rather than
 * adding a second — a password that changed is the same network. The table
 * evicts the oldest when full. */
bool net_creds_put(const char *ssid, const char *password,
                   const char *identity, const char *username, uint32_t now_s);

/* Forget one. Returns false when there was nothing to forget. */
bool net_creds_forget(const char *ssid);

/* Text form and back, pure so the format is host-testable with no filesystem.
 * Tab-separated: a Wi-Fi password may contain spaces, and frequently does. */
size_t net_creds_format(char *out, size_t cap);
int    net_creds_parse(const char *text, int *bad);

bool net_creds_load(void);
bool net_creds_save(void);

#ifdef __cplusplus
}
#endif
