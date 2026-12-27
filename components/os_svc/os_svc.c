#include "os_svc.h"

#include "board.h"
#include "nvs.h"

#include <string.h>

bool os_svc_enabled(const char *key, bool dflt)
{
    nvs_handle_t h;
    int32_t v = 0;
    bool on = dflt;
    if (nvs_open("svc", NVS_READONLY, &h) == ESP_OK) {
        /* Untouched must mean `dflt`, not off — hence the return code rather
         * than a zero-initialised out-parameter. */
        if (nvs_get_i32(h, key, &v) == ESP_OK) {
            on = (v != 0);
        }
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

/* Radios an app has borrowed the air from: off now, and still on in NVS. */
static volatile uint32_t s_paused;

static const char *radio_key(os_radio_t r)
{
    switch (r) {
    case OS_RADIO_RID:
        return OS_SVC_RID;
    case OS_RADIO_WIFI:
        return "wifi";
    case OS_RADIO_BT:
        return "bt";
    case OS_RADIO_MESH:
        return OS_SVC_MESH;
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
    return k && !(s_paused & (uint32_t)r) ? os_svc_enabled(k, radio_dflt(r)) : false;
}

bool os_radio_any(uint32_t mask)
{
    static const os_radio_t ALL[] = {OS_RADIO_RID, OS_RADIO_WIFI, OS_RADIO_BT, OS_RADIO_MESH};
    for (unsigned i = 0; i < sizeof ALL / sizeof ALL[0]; i++) {
        if ((mask & (uint32_t)ALL[i]) && os_radio_on(ALL[i])) {
            return true;
        }
    }
    return false;
}

static volatile uint32_t s_unusable;

void os_radio_set_unusable(uint32_t mask)
{
    s_unusable = mask;
}
uint32_t os_radio_unusable(void)
{
    return s_unusable;
}
bool os_radio_usable(uint32_t mask)
{
    return os_radio_any(mask & ~s_unusable);
}

/* THE ONE PLACE THAT TOUCHES THE RAILS.
 *
 * Everything above this line is a preference in NVS; this is what makes the
 * preference true of the hardware. It is a single function on purpose: three
 * callers each remembering to cut power is three chances to forget, and the
 * one that forgets is the one that leaves a transmitter running inside a mode
 * called airplane.
 *
 * Called after every change rather than being folded into each branch, so the
 * rule is "the rails follow the preferences" and not a list of special cases.
 *
 * THE CO-PROCESSOR IS NOT FREE TO CYCLE. Cutting its rail reboots the chip, so
 * this only moves it when the answer actually changes -- os_svc_set_enabled()
 * is called on paths that often set what was already set. */
static int s_coproc_applied = -1;   /* -1 = never applied */
static int s_lora_applied = -1;
static void (*s_coproc_release)(void);

void os_svc_set_coproc_release(void (*release)(void))
{
    s_coproc_release = release;
}

static void rails_follow(void)
{
    const bool want_coproc = os_radio_any(OS_RADIO_C6);
    const bool want_lora = os_radio_on(OS_RADIO_MESH);

    if ((int)want_coproc != s_coproc_applied) {
        /* Off goes through whoever holds the link, when anybody can -- see
         * os_svc_set_coproc_release(). On is left to the link itself as well
         * in practice (coproc_start() power-cycles), but saying so here keeps
         * the rail honest for a reader of this function. */
        if (!want_coproc && s_coproc_release != NULL) {
            s_coproc_release();
        } else {
            board_coproc_power(want_coproc);
        }
        s_coproc_applied = want_coproc;
    }
    /* Sleep, not power: the radio keeps its configuration and comes back
     * without being reprogrammed. Airplane mode wants it silent, not gone. */
    if ((int)want_lora != s_lora_applied) {
        board_lora_sleep(!want_lora);
        s_lora_applied = want_lora;
    }
}

void os_radio_set(os_radio_t r, bool on)
{
    const char *k = radio_key(r);
    if (!k) {
        return;
    }
    s_paused &= ~(uint32_t)r;   /* a choice made by hand ends the loan */
    os_svc_set_enabled(k, on);
    if (!on) {
        rails_follow();
        return;
    }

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
    rails_follow();
}

void os_radio_pause(os_radio_t r)
{
    if (os_radio_on(r)) {
        s_paused |= (uint32_t)r;
        rails_follow();
    }
}

void os_radio_resume(void)
{
    if (s_paused) {
        s_paused = 0;
        rails_follow();
    }
}

bool os_airplane(void)
{
    return os_svc_enabled("airplane", false);
}

void os_airplane_set(bool on)
{
    os_svc_set_enabled("airplane", on);
    if (!on) {
        return;
    }
    /* Every transmitter, and ONLY the transmitters: the whole C6, and LoRa.
     * GNSS keeps running because it receives and emits nothing — which is what
     * iOS and Android do, and what makes the mode useful on a plane at all,
     * since Maps and Compass are exactly what you want up there. Ethernet is a
     * cable.
     *
     * Turning airplane mode back OFF restores nothing. A mode whose exit
     * silently powers radios up again is one that transmits without being
     * asked. */
    s_paused = 0;
    os_svc_set_enabled(OS_SVC_RID, false);
    os_svc_set_enabled(radio_key(OS_RADIO_WIFI), false);
    os_svc_set_enabled(radio_key(OS_RADIO_BT), false);
    os_svc_set_enabled(OS_SVC_MESH, false);

    /* AND CUT THE RAILS. Without this line the mode is a note to ourselves:
     * the C6 stays powered and transmitting whatever it was last asked for,
     * and only our own code politely stops talking to it. */
    rails_follow();
}

void os_radio_apply(void)
{
    /* AFTER A REBOOT NOTHING HAS BEEN APPLIED. The preferences survive in NVS
     * and the hardware does not: a device that was left in airplane mode comes
     * back with its co-processor powered, because power-on is the rail's
     * default and nobody had told it otherwise. rails_follow() only acts on a
     * CHANGE, so without this the first reconcile never happens.
     *
     * Forgetting what was applied is the whole point — it turns the next
     * rails_follow() into an unconditional write. */
    s_coproc_applied = -1;
    s_lora_applied = -1;
    rails_follow();
}

/* --- who has which chip ---------------------------------------------- */

static os_chip_use_t s_uses[OS_CHIP_USES_MAX];
static int s_uses_n;
static uint32_t s_chip_rev;

/* The LR2021 is reserved for as long as any foreground claim holds it. */
static void lora_reserve_follow(void)
{
    static int applied = -1;
    const bool want = os_chip_foreground(OS_CHIP_LORA) != NULL;
    if ((int)want == applied) {
        return;
    }
    board_lora_reserve(want);
    applied = want;
}

static int chip_find(os_chip_t chip, const char *owner)
{
    for (int i = 0; i < s_uses_n; i++) {
        if (s_uses[i].chip == chip && strcmp(s_uses[i].owner, owner) == 0) {
            return i;
        }
    }
    return -1;
}

static void chip_remove(int i)
{
    memmove(&s_uses[i], &s_uses[i + 1], (size_t)(s_uses_n - i - 1) * sizeof s_uses[0]);
    s_uses_n--;
    s_chip_rev++;
}

void os_chip_claim(os_chip_t chip, const char *owner, bool background)
{
    if (!owner || chip >= OS_CHIP_COUNT) {
        return;
    }
    int i = chip_find(chip, owner);
    if (i < 0) {
        if (s_uses_n == OS_CHIP_USES_MAX) {
            return;
        }
        i = s_uses_n++;
        s_uses[i] = (os_chip_use_t){.chip = chip, .owner = owner};
    } else if (s_uses[i].background == background) {
        return;
    }
    s_uses[i].background = background;
    s_chip_rev++;
    lora_reserve_follow();
}

void os_chip_release(os_chip_t chip, const char *owner)
{
    if (!owner) {
        return;
    }
    const int i = chip_find(chip, owner);
    if (i < 0) {
        return;
    }
    chip_remove(i);
    lora_reserve_follow();
}

void os_chip_release_foreground(void)
{
    for (int i = s_uses_n - 1; i >= 0; i--) {
        if (!s_uses[i].background) {
            chip_remove(i);
        }
    }
    lora_reserve_follow();
}

void os_chip_set_tx(const char *owner, bool tx)
{
    if (!owner) {
        return;
    }
    for (int i = 0; i < s_uses_n; i++) {
        if (strcmp(s_uses[i].owner, owner) != 0 || s_uses[i].tx == tx) {
            continue;
        }
        s_uses[i].tx = tx;
        s_chip_rev++;
    }
}

int os_chip_uses(os_chip_use_t *out, int max)
{
    const int n = s_uses_n < max ? s_uses_n : max;
    if (n > 0) {
        memcpy(out, s_uses, (size_t)n * sizeof s_uses[0]);
    }
    return n;
}

const char *os_chip_foreground(os_chip_t chip)
{
    for (int i = 0; i < s_uses_n; i++) {
        if (s_uses[i].chip == chip && !s_uses[i].background) {
            return s_uses[i].owner;
        }
    }
    return NULL;
}

uint32_t os_chip_revision(void)
{
    return s_chip_rev;
}
