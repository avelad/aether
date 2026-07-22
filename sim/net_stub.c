/* svc_net drives an Ethernet PHY that is not here. The apps still ask it
 * whether there is a network, and the honest answer in the simulator is no --
 * which usefully exercises the offline paths in Maps and the time sync. */
#include <string.h>

#include "svc_net.h"

bool svc_net_start(void) { return false; }
bool svc_net_available(void) { return false; }

void svc_net_get(net_status_t *out)
{
    if (out) memset(out, 0, sizeof *out);
}
