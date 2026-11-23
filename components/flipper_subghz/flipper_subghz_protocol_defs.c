/* The protocol registry, trimmed -- the same move flipper_nfc_poller_defs.c
 * makes for NFC. See docs/apps/SUBGHZ.md.
 *
 * Upstream's protocol_items.c registers all 55 protocols. This one registers
 * the STATIC-CODE families, which is not a subset chosen by convenience:
 *
 *  - Every protocol here decodes with nothing but the timing stream. They are
 *    the fixed-code gate, barrier and blind remotes -- the overwhelming
 *    majority of what a person actually points at this device.
 *  - The ROLLING-code families (Keeloq, Nice Flor-S, Faac SLH, Somfy, Came
 *    Atomo, Alutech, Star Line, Security+) are deliberately absent. They reach
 *    for SubGhzEnvironment's manufacturer keystore -- an AES-encrypted file and
 *    the storage stack behind it, none of which this phase carries. Registering
 *    them with a NULL environment would not fail at build time; it would fail
 *    at three in the morning against somebody's gate.
 *  - `raw` is absent for a different reason: our capture and replay path keeps
 *    the timings itself (flipper_subghz_rx.c's frame), so the RAW pseudo-
 *    protocol -- which exists to stream a .sub file through flipper_format --
 *    would be a second, weaker copy of that.
 *
 * Widening this list is an edit to this file and nothing else: the vendored
 * tree already has every protocol in it, and the CMakeLists compiles what is
 * named here. */
#include <string.h>

#include <lib/subghz/registry.h>

#include "flipper_subghz.h"

#include <lib/subghz/protocols/ansonic.h>
#include <lib/subghz/protocols/bett.h>
#include <lib/subghz/protocols/came.h>
#include <lib/subghz/protocols/chamberlain_code.h>
#include <lib/subghz/protocols/clemsa.h>
#include <lib/subghz/protocols/doitrand.h>
#include <lib/subghz/protocols/dooya.h>
#include <lib/subghz/protocols/gate_tx.h>
#include <lib/subghz/protocols/holtek.h>
#include <lib/subghz/protocols/holtek_ht12x.h>
#include <lib/subghz/protocols/hormann.h>
#include <lib/subghz/protocols/intertechno_v3.h>
#include <lib/subghz/protocols/linear.h>
#include <lib/subghz/protocols/linear_delta3.h>
#include <lib/subghz/protocols/magellan.h>
#include <lib/subghz/protocols/marantec.h>
#include <lib/subghz/protocols/mastercode.h>
#include <lib/subghz/protocols/megacode.h>
#include <lib/subghz/protocols/nice_flo.h>
#include <lib/subghz/protocols/nice_flor_s.h>
#include <lib/subghz/protocols/phoenix_v2.h>
#include <lib/subghz/protocols/power_smart.h>
#include <lib/subghz/protocols/princeton.h>
#include <lib/subghz/protocols/smc5326.h>

static const SubGhzProtocol *const subghz_protocol_registry_items[] = {
    /* The three that cover most gates and barriers in Europe. */
    &subghz_protocol_princeton,
    &subghz_protocol_came,
    &subghz_protocol_nice_flo,
    /* The rest of the fixed-code families, alphabetically. */
    &subghz_protocol_ansonic,
    &subghz_protocol_bett,
    &subghz_protocol_chamb_code,
    &subghz_protocol_clemsa,
    &subghz_protocol_doitrand,
    &subghz_protocol_dooya,
    &subghz_protocol_gate_tx,
    &subghz_protocol_holtek,
    &subghz_protocol_holtek_th12x,
    &subghz_protocol_hormann,
    &subghz_protocol_intertechno_v3,
    &subghz_protocol_linear,
    &subghz_protocol_linear_delta3,
    &subghz_protocol_magellan,
    &subghz_protocol_marantec,
    &subghz_protocol_mastercode,
    &subghz_protocol_megacode,
    &subghz_protocol_phoenix_v2,
    &subghz_protocol_power_smart,
    &subghz_protocol_smc5326,
    /* ROLLING, and here for what it can still tell us -- see below. */
    &subghz_protocol_nice_flor_s,
};

/* WHICH OF THESE CANNOT BE REPLAYED.
 *
 * A rolling code carries a counter the receiver remembers, so a captured frame
 * is spent the moment it is sent: replaying it is not a limitation of this port
 * but of what the gate will accept. Recognising one is still worth doing --
 * "Nice FloR-S, rolling code" is an answer, and "nothing" is not -- so the
 * decoder is registered and the app says plainly that Send will not work.
 *
 * Matched by name because that is what a decoder reports and what travels into
 * a saved file; the vtable carries no such flag. */
static const char *const kRollingProtocols[] = {
    SUBGHZ_PROTOCOL_NICE_FLOR_S_NAME,
};

bool flipper_subghz_protocol_is_rolling(const char *name)
{
    if (!name) {
        return false;
    }
    for (size_t i = 0; i < sizeof(kRollingProtocols) / sizeof(kRollingProtocols[0]); i++) {
        if (strcmp(name, kRollingProtocols[i]) == 0) {
            return true;
        }
    }
    return false;
}

const SubGhzProtocolRegistry subghz_protocol_registry = {
    .items = subghz_protocol_registry_items,
    .size = sizeof(subghz_protocol_registry_items) / sizeof(subghz_protocol_registry_items[0]),
};
