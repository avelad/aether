#include "mesh_config.h"
#include "mesh_pkc.h"
#include <stdlib.h>
#include <string.h>

bool mesh_config_ensure_identity(mesh_config_t *cfg)
{
    if (!cfg) {
        return false;
    }
    mesh_config_t *next = malloc(sizeof *next);
    if (!next) {
        return false;
    }
    *next = *cfg;
    uint8_t pub[32];
    bool ok;
    if (next->has_pkc_key) {
        ok = mesh_pkc_public(next->pkc_private, pub);
    } else {
        ok = mesh_pkc_keypair(next->pkc_private, pub);
        next->has_pkc_key = ok;
    }
    ok = ok && mesh_config_adopt_identity(next, pub);
    if (ok && (!cfg->has_pkc_key || cfg->node_num != next->node_num)) {
        ok = mesh_config_save(next);
    }
    if (ok) {
        *cfg = *next;
    }
    memset(next, 0, sizeof *next);
    free(next);
    return ok;
}
