/*
 * Flipper's Weather Station protocols (libraries/flipper-weather-station),
 * verbatim, in one unit: each defines its own TAG, the rest of their names
 * are their own, but for Oregon v3's, which repeats one of v2's static
 * helpers and has a unit of its own (sn_vendor_ws_oregon3.c). The list the
 * app feeds is sn_decode.c's.
 */
#include <stdlib.h>

/* Flipper's malloc returns zeroed memory and these decoders count on it: their
 * alloc()s fill in only some fields (AGENTS.md, Sub-GHz). */
#undef malloc /* the firmware tracks an app's calloc too */
#define malloc(n) calloc(1, (n))

// NOLINTBEGIN(bugprone-suspicious-include): one unit of verbatim files, as the comment above says
#include "../../../libraries/flipper-weather-station/protocols/acurite_592txr.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/acurite_5n1.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/acurite_606tx.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/acurite_609txc.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/acurite_986.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/ambient_weather.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/auriol_ahfl.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/auriol_hg0601a.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/bl999.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/bresser_3ch.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/emos_e601x.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/gt_wt_02.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/gt_wt_03.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/infactory.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/kedsum_th.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/lacrosse_tx.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/lacrosse_tx141thbv2.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/nexus_th.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/oregon2.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/oregon_v1.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/solight_te44.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/thermopro_tx4.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/tx_8300.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/vauno_en8822c.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/wendox_w6726.c"
#undef TAG
#include "../../../libraries/flipper-weather-station/protocols/ws_generic.c"
#undef TAG
// NOLINTEND(bugprone-suspicious-include)
