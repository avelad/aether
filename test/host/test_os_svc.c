/* os_svc — the radio policy everything now hangs off, and it had no test.
 *
 * Which apps open, what the control centre shows, whether the scanner runs at
 * all: every one of those reads this. The rules are the hardware's, not ours —
 * the co-processor runs one mode — so the failure to guard against is a rule
 * quietly changing, not a crash.
 */
#include <stdio.h>
#include <string.h>

#include <stdbool.h>

/* THE RAILS, AS THE HOST CAN SEE THEM.
 *
 * os_svc now calls into board to cut the co-processor and sleep LoRa, which is
 * what makes airplane mode true of the hardware rather than true of NVS. These
 * record what they were told so the rule can be asserted here — fast, and
 * without a simulator. */
static int g_coproc_calls, g_lora_calls;
static bool g_coproc_on = true, g_lora_asleep;

bool board_coproc_power(bool on)
{
    g_coproc_on = on;
    g_coproc_calls++;
    return true;
}
bool board_lora_sleep(bool sleep)
{
    g_lora_asleep = sleep;
    g_lora_calls++;
    return true;
}

/* What the owner registry asks of the LR2021: kept for the app on screen. */
static bool g_lora_reserved;
static int g_reserve_calls;
void board_lora_reserve(bool on)
{
    g_lora_reserved = on;
    g_reserve_calls++;
}

#include "os_svc.h"
#include "nvs.h"
#include "nvs_flash.h"

static int fails;
#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static void reset(void)
{
    nvs_handle_t h;
    if (nvs_open("svc", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void test_defaults(void)
{
    printf("An untouched device listens for aircraft and nothing else\n");
    reset();
    CHECK(os_radio_on(OS_RADIO_RID),
        "Remote ID defaults ON — it is receive-only, "
        "and a handheld silently not listening is worse");
    CHECK(!os_radio_on(OS_RADIO_WIFI), "Wi-Fi off: it wants credentials");
    CHECK(!os_radio_on(OS_RADIO_BT), "Bluetooth off: it wants a reason");
    CHECK(!os_radio_on(OS_RADIO_MESH), "Meshtastic off: nothing implements it yet");
    CHECK(!os_airplane(), "not in airplane mode");
}

static void test_unset_is_not_off(void)
{
    printf("NVS cannot tell \"never set\" from \"set to 0\" — this must\n");
    reset();
    CHECK(os_radio_on(OS_RADIO_RID), "unset reads as the default, ON");
    os_radio_set(OS_RADIO_RID, false);
    CHECK(!os_radio_on(OS_RADIO_RID), "explicitly off reads as off");
    /* The bug this guards: reading with a zero-initialised out-parameter makes
     * both cases look identical, and a factory-fresh device silently stops
     * listening for aircraft. */
}

static void test_c6_is_one_chip(void)
{
    printf("The co-processor runs one mode, so the toggles exclude each other\n");
    reset();
    CHECK(os_radio_on(OS_RADIO_RID), "starts with Remote ID");

    os_radio_set(OS_RADIO_WIFI, true);
    CHECK(os_radio_on(OS_RADIO_WIFI), "Wi-Fi on");
    CHECK(!os_radio_on(OS_RADIO_RID), "...and Remote ID went out with it");

    os_radio_set(OS_RADIO_BT, true);
    CHECK(os_radio_on(OS_RADIO_BT) && os_radio_on(OS_RADIO_WIFI),
        "Wi-Fi and Bluetooth coexist — both are hosted mode");

    os_radio_set(OS_RADIO_RID, true);
    CHECK(os_radio_on(OS_RADIO_RID), "Remote ID back on");
    CHECK(!os_radio_on(OS_RADIO_WIFI) && !os_radio_on(OS_RADIO_BT), "...and it put BOTH hosted radios out");
}

static void test_mesh_is_a_different_chip(void)
{
    printf("Meshtastic is LoRa on its own chip and excludes nothing\n");
    reset();
    os_radio_set(OS_RADIO_MESH, true);
    CHECK(os_radio_on(OS_RADIO_MESH) && os_radio_on(OS_RADIO_RID), "runs beside Remote ID");
    os_radio_set(OS_RADIO_WIFI, true);
    CHECK(os_radio_on(OS_RADIO_MESH), "and beside Wi-Fi");
    CHECK(!g_lora_asleep, "enabling Meshtastic wakes LoRa");
    os_radio_set(OS_RADIO_MESH, false);
    CHECK(g_lora_asleep, "disabling Meshtastic sleeps LoRa immediately");
}

static void test_airplane(void)
{
    printf("Airplane mode stops every transmitter and nothing else\n");
    reset();
    os_radio_set(OS_RADIO_MESH, true);
    os_airplane_set(true);
    CHECK(os_airplane(), "set");
    CHECK(!os_radio_on(OS_RADIO_RID) && !os_radio_on(OS_RADIO_WIFI) && !os_radio_on(OS_RADIO_BT) &&
              !os_radio_on(OS_RADIO_MESH),
        "all four are out, LoRa included — it transmits");

    /* iOS and Android both allow this, and remember it. */
    os_radio_set(OS_RADIO_WIFI, true);
    CHECK(os_radio_on(OS_RADIO_WIFI), "one radio can be switched back on by hand");
    CHECK(os_airplane(), "...and airplane mode stays set");

    /* Leaving it must restore NOTHING. A mode whose exit silently powers radios
     * up is one that transmits without being asked. */
    os_airplane_set(false);
    CHECK(!os_airplane(), "cleared");
    CHECK(!os_radio_on(OS_RADIO_RID) && !os_radio_on(OS_RADIO_MESH), "leaving it restores nothing");
    CHECK(os_radio_on(OS_RADIO_WIFI), "what you switched on by hand is still on");
}

static void test_any_mask(void)
{
    printf("An app that accepts several radios opens on any of them\n");
    reset();
    os_radio_set(OS_RADIO_RID, false);
    CHECK(!os_radio_any(OS_RADIO_RID | OS_RADIO_BT), "nothing on: the BLE app stays shut");
    os_radio_set(OS_RADIO_BT, true);
    CHECK(os_radio_any(OS_RADIO_RID | OS_RADIO_BT), "Bluetooth alone opens it — the mask is ANY, not ALL");
    CHECK(!os_radio_any(OS_RADIO_MESH), "and does not open on a radio it did not ask for");
    CHECK(!os_radio_any(0), "an empty mask matches nothing");
}

/* Airplane mode against the hardware, not against the preference. */
static void test_airplane_cuts_the_rails(void)
{
    reset();
    g_coproc_on = true;
    g_lora_asleep = false;
    g_coproc_calls = g_lora_calls = 0;

    os_radio_apply();          /* as startup does, from a known-nothing state */
    os_radio_set(OS_RADIO_RID, true);
    CHECK(g_coproc_on, "a radio on powers the co-processor");

    os_airplane_set(true);
    CHECK(!g_coproc_on, "airplane mode cuts the co-processor rail");
    CHECK(g_lora_asleep, "...and sleeps LoRa rather than cutting it");

    /* THE RAIL IS NOT FREE TO CYCLE: powering the co-processor down and up
     * reboots it and drops the link, so a settings screen that writes the same
     * preference twice must not bounce it. */
    int before = g_coproc_calls;
    os_airplane_set(true);
    CHECK(g_coproc_calls == before, "setting the same mode twice does not cycle the rail");

    os_radio_set(OS_RADIO_WIFI, true);
    CHECK(g_coproc_on, "asking for Wi-Fi powers it again");
    CHECK(g_lora_asleep, "...and does not wake LoRa, which was not asked for");
}

/* The app on screen comes first: a foreground claim on the LR2021 reserves
 * it, a background one (ADS-B) does not, and the reservation lasts until the
 * LAST foreground claim goes -- including the shell's sweep when an app
 * closes without saying so. */
static void test_chip_owners(void)
{
    os_chip_use_t u[OS_CHIP_USES_MAX];
    CHECK(os_chip_uses(u, OS_CHIP_USES_MAX) == 0, "nobody holds anything at boot");

    os_chip_claim(OS_CHIP_LORA, "adsb", true);
    CHECK(!g_lora_reserved, "a background claim does not reserve the LR2021");
    CHECK(os_chip_foreground(OS_CHIP_LORA) == NULL, "...and is not the foreground holder");

    os_chip_claim(OS_CHIP_LORA, "walkie", false);
    CHECK(g_lora_reserved, "an app's claim reserves the LR2021");
    CHECK(os_chip_foreground(OS_CHIP_LORA) && !strcmp(os_chip_foreground(OS_CHIP_LORA), "walkie"),
        "the app is the foreground holder");

    const int calls = g_reserve_calls;
    os_chip_claim(OS_CHIP_LORA, "walkie", false);
    CHECK(g_reserve_calls == calls, "claiming again does not reserve again");
    CHECK(os_chip_uses(u, OS_CHIP_USES_MAX) == 2, "one entry a claim, not one a call");

    os_chip_claim(OS_CHIP_CC1101, "subghz", false);
    os_chip_set_tx("walkie", true);
    const int n = os_chip_uses(u, OS_CHIP_USES_MAX);
    CHECK(n == 3 && !strcmp(u[0].owner, "adsb") && !strcmp(u[1].owner, "walkie") &&
              !strcmp(u[2].owner, "subghz"),
        "claims are listed oldest first");
    CHECK(n == 3 && u[1].tx && !u[0].tx && !u[2].tx, "only the transmitter is marked");

    os_chip_release(OS_CHIP_LORA, "walkie");
    CHECK(!g_lora_reserved, "releasing the app's claim frees the LR2021 for ADS-B");

    os_chip_claim(OS_CHIP_LORA, "espectro", false);
    CHECK(g_lora_reserved, "another app reserves it again");
    os_chip_release_foreground();
    CHECK(!g_lora_reserved, "the shell's sweep on app close frees it");
    CHECK(os_chip_uses(u, OS_CHIP_USES_MAX) == 1 && !strcmp(u[0].owner, "adsb"),
        "...and keeps the background claim");

    const uint32_t rev = os_chip_revision();
    os_chip_release(OS_CHIP_NFC, "nfc");
    CHECK(os_chip_revision() == rev, "releasing what was never claimed changes nothing");
    os_chip_release(OS_CHIP_LORA, "adsb");
    CHECK(os_chip_uses(u, OS_CHIP_USES_MAX) == 0, "everything released");
}

int main(void)
{
    printf("os_svc host tests\n");
    nvs_flash_init();
    test_defaults();
    test_unset_is_not_off();
    test_c6_is_one_chip();
    test_mesh_is_a_different_chip();
    test_airplane();
    test_airplane_cuts_the_rails();
    test_any_mask();
    test_chip_owners();
    reset();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("os_svc: all pass\n");
    return 0;
}
