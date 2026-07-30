#include "os_svc.h"

#include "nvs.h"

bool os_svc_enabled(const char *key, bool dflt)
{
    nvs_handle_t h;
    int32_t v = 0;
    bool on = dflt;
    if (nvs_open("svc", NVS_READONLY, &h) == ESP_OK) {
        /* Untouched must mean `dflt`, not off — hence the return code rather
         * than a zero-initialised out-parameter. */
        if (nvs_get_i32(h, key, &v) == ESP_OK) on = (v != 0);
        nvs_close(h);
    }
    return on;
}

void os_svc_set_enabled(const char *key, bool on)
{
    nvs_handle_t h;
    if (nvs_open("svc", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, key, on ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* --- radios --------------------------------------------------------- */

static const char *radio_key(os_radio_t r)
{
    switch (r) {
    case OS_RADIO_RID:  return OS_SVC_RID;
    case OS_RADIO_WIFI: return "wifi";
    case OS_RADIO_BT:   return "bt";
    case OS_RADIO_MESH: return OS_SVC_MESH;
    }
    return NULL;
}

static bool radio_dflt(os_radio_t r)
{
    /* Only Remote ID starts on. Wi-Fi wants credentials, Bluetooth wants a
     * reason, and Meshtastic has no implementation behind it yet. */
    return r == OS_RADIO_RID ? OS_SVC_RID_DFLT : false;
}

bool os_radio_on(os_radio_t r)
{
    const char *k = radio_key(r);
    return k ? os_svc_enabled(k, radio_dflt(r)) : false;
}

bool os_radio_any(uint32_t mask)
{
    static const os_radio_t ALL[] = {OS_RADIO_RID, OS_RADIO_WIFI,
                                     OS_RADIO_BT, OS_RADIO_MESH};
    for (unsigned i = 0; i < sizeof ALL / sizeof ALL[0]; i++)
        if ((mask & (uint32_t)ALL[i]) && os_radio_on(ALL[i])) return true;
    return false;
}

void os_radio_set(os_radio_t r, bool on)
{
    const char *k = radio_key(r);
    if (!k) return;
    os_svc_set_enabled(k, on);
    if (!on) return;

    /* The C6 runs one mode. Switching a radio on therefore switches off
     * whatever needs the other mode — enforced here rather than in each caller,
     * because "the tile I did not touch went out" has to be one rule in one
     * place, not three copies free to drift.
     *
     * Wi-Fi and Bluetooth are both hosted mode, so they coexist. Remote ID is
     * sniffer mode and excludes both. Meshtastic is a different chip entirely
     * and excludes nothing. */
    if (r == OS_RADIO_RID) {
        os_svc_set_enabled(radio_key(OS_RADIO_WIFI), false);
        os_svc_set_enabled(radio_key(OS_RADIO_BT), false);
    } else if ((uint32_t)r & OS_RADIO_HOSTED) {
        os_svc_set_enabled(OS_SVC_RID, false);
    }
}

bool os_airplane(void) { return os_svc_enabled("airplane", false); }

void os_airplane_set(bool on)
{
    os_svc_set_enabled("airplane", on);
    if (!on) return;
    /* Every transmitter, and ONLY the transmitters: the whole C6, and LoRa.
     * GNSS keeps running because it receives and emits nothing — which is what
     * iOS and Android do, and what makes the mode useful on a plane at all,
     * since Maps and Compass are exactly what you want up there. Ethernet is a
     * cable.
     *
     * Turning airplane mode back OFF restores nothing. A mode whose exit
     * silently powers radios up again is one that transmits without being
     * asked. */
    os_svc_set_enabled(OS_SVC_RID, false);
    os_svc_set_enabled(radio_key(OS_RADIO_WIFI), false);
    os_svc_set_enabled(radio_key(OS_RADIO_BT), false);
    os_svc_set_enabled(OS_SVC_MESH, false);
}
