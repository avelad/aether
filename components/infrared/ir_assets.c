/* The universal libraries' pinned manifest: see tools/gen-infrared-assets.py. */
#include "infrared_engine.h"
#include <stdio.h>
#include "infrared_assets.inc"

bool ir_universal_url(size_t index, char *out, size_t capacity)
{
    return index < IR_UNIVERSAL_COUNT &&
           snprintf(out, capacity, IR_UNIVERSAL_BASE_URL "%s.ir", ir_universal_assets[index].name) <
               (int)capacity;
}
