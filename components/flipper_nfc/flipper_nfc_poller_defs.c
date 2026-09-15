/* Trimmed replacement for lib/nfc/protocols/nfc_poller_defs.c.
 *
 * Upstream's table registers all twelve protocol pollers; this port compiles
 * only the ISO14443-3A + MIFARE Classic chain so far, so only those two vtables
 * exist to reference. nfc_poller_alloc(NfcProtocolMfClassic) walks MfClassic ->
 * Iso14443_3a via the (verbatim) protocol tree, and both entries below are
 * populated; every other index stays NULL and is never dereferenced. Add a line
 * here as each protocol's poller is brought into the build. The vendored
 * nfc_poller_defs.c is excluded from SRCS in favour of this file. */
#include <nfc/protocols/nfc_poller_defs.h>

#include <nfc/protocols/iso14443_3a/iso14443_3a_poller_defs.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_defs.h>

const NfcPollerBase* const nfc_pollers_api[NfcProtocolNum] = {
    [NfcProtocolIso14443_3a] = &nfc_poller_iso14443_3a,
    [NfcProtocolMfClassic] = &mf_classic_poller,
    /* Other protocols not yet ported. */
};
