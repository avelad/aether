/*
 * The TPMS Reader's engine and decoders (libraries/flipper-tpms), verbatim.
 * Plain C: the engine groups runs into chips, finds a sync word and hands the
 * bits to every protocol of that chip rate. Its Flipper wrappers are not used.
 */
#include <stdlib.h>

/* As in sn_vendor_ws.c: Flipper's malloc zeroes. */
#undef malloc /* the firmware tracks an app's calloc too */
#define malloc(n) calloc(1, (n))

// NOLINTBEGIN(bugprone-suspicious-include): one unit of verbatim files, as the comment above says
#include "../../../libraries/flipper-tpms/protocols/tpms_bits.c"
#include "../../../libraries/flipper-tpms/protocols/tpms_engine.c"
#include "../../../libraries/flipper-tpms/protocols/tpms_protocols.c"
#include "../../../libraries/flipper-tpms/protocols/tpms_decoders_ook.c"
#include "../../../libraries/flipper-tpms/protocols/tpms_decoders_fsk_eu.c"
#include "../../../libraries/flipper-tpms/protocols/tpms_decoders_fsk_asia.c"
// NOLINTEND(bugprone-suspicious-include)
