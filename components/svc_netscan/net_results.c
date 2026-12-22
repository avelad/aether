#include "svc_netscan.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

void netscan_set_name(netscan_host_t *h, const char *name, netscan_name_source_t source)
{
    if (!name || !name[0] || source <= NETSCAN_NAME_NONE || source > NETSCAN_NAME_DNS ||
        strlen(name) >= sizeof h->name) {
        return;
    }
    if (!h->name[0] || source > h->name_source) {
        snprintf(h->name, sizeof h->name, "%s", name);
        h->name_source = source;
    }
}

void netscan_merge_service(netscan_snapshot_t *snapshot, const netscan_service_t *s)
{
    for (unsigned i = 0; i < snapshot->service_count; ++i) {
        netscan_service_t *old = &snapshot->services[i];
        bool equal = old->source == s->source &&
                     (s->source == NETSCAN_SERVICE_SSDP
                             ? !strcmp(old->identity, s->identity)
                             : (!strcasecmp(old->type, s->type) && !strcasecmp(old->instance, s->instance)));
        if (equal) {
            *old = *s;
            return;
        }
    }
    if (snapshot->service_count == NETSCAN_SERVICE_MAX) {
        snapshot->services_truncated = true;
        return;
    }
    snapshot->services[snapshot->service_count++] = *s;
}
