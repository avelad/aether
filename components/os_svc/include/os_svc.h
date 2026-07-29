/*
 * os_svc — which background services the user allows to run.
 *
 * Two places switch these (Settings › Services and the control centre tile) and
 * both wrote straight to NVS through their own private copy of the same two
 * accessors. Nothing ever read them: the services ran regardless, so the
 * switches were decoration. This is the storage half of the supervisor that was
 * missing; os_core is the half that acts on it.
 *
 * It lives in its own component rather than in os_core because os_core already
 * depends on os_ctrl, and os_ctrl needs to read the flags — putting them in
 * os_core would close a dependency cycle.
 *
 * `dflt` is what an untouched device does, and it is a real question here: NVS
 * cannot tell "never set" from "set to 0" unless you look at the return code,
 * which the two old copies did not. Remote ID defaults ON — it is receive-only,
 * and a handheld that is silently not listening for aircraft is worse than one
 * that says it isn't.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool os_svc_enabled(const char *key, bool dflt);
void os_svc_set_enabled(const char *key, bool on);

#define OS_SVC_RID       "rid_bg"
#define OS_SVC_RID_DFLT  true
#define OS_SVC_MESH      "mesh_bg"
#define OS_SVC_MESH_DFLT false   /* Phase 6; nothing to run yet */

#ifdef __cplusplus
}
#endif
