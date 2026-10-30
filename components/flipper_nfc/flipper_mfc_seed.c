#include "flipper_mfc_seed.h"
#include <assert.h>
#include <string.h>
void flipper_mfc_seed(MfClassicData *seed, const MfClassicData *observed)
{
    assert(seed && observed && seed != observed && seed->iso14443_3a_data);
    Iso14443_3aData *iso = seed->iso14443_3a_data;
    memset(seed, 0, sizeof *seed);
    seed->iso14443_3a_data = iso;
    iso14443_3a_copy(iso, observed->iso14443_3a_data);
    seed->type = observed->type;
}
