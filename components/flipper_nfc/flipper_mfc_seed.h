#pragma once
#include <nfc/protocols/mf_classic/mf_classic.h>
/* Start a dictionary sweep with the observed identity/type and no assumed
 * keys or read blocks. Seed and observed are separate allocated instances. */
void flipper_mfc_seed(MfClassicData *seed, const MfClassicData *observed);
