/* Oregon v3 alone: it defines a static helper of the same name as Oregon v2's
 * (sn_vendor_ws.c). */
#include <stdlib.h>

/* Flipper's malloc returns zeroed memory and these decoders count on it: their
 * alloc()s fill in only some fields (AGENTS.md, Sub-GHz). */
#undef malloc /* the firmware tracks an app's calloc too */
#define malloc(n) calloc(1, (n))

#include "../../../libraries/flipper-weather-station/protocols/oregon3.c"
