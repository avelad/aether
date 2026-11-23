/* Pollers driven by the port: ISO14443-3A parents Classic and ISO14443-4A.
 * The Classic seam adds bounded nested logging around the native state machine.
 * Other protocol models are available for native files, without RF pollers. */
#include <nfc/protocols/nfc_poller_defs.h>

#include <nfc/protocols/iso14443_3a/iso14443_3a_poller_defs.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_defs.h>
#include "flipper_mfc_recovery.h"
#include <nfc/protocols/mf_ultralight/mf_ultralight_poller_defs.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_poller_defs.h>

const NfcPollerBase *const nfc_pollers_api[NfcProtocolNum] = {
    [NfcProtocolIso14443_3a] = &nfc_poller_iso14443_3a,
    [NfcProtocolIso14443_4a] = &nfc_poller_iso14443_4a,
    [NfcProtocolMfClassic] = &flipper_mfc_recovery_poller,
    [NfcProtocolMfUltralight] = &mf_ultralight_poller,
};
