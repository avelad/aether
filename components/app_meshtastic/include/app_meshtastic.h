#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void app_meshtastic_register(void);
#ifdef AETHER_SIM
/* Simulator tests only: type into the waypoint editor's name field. */
void app_meshtastic_sim_editor_name(const char *name);
/* ...and open its destination list (the button's label is not unique on screen). */
void app_meshtastic_sim_editor_dest(void);
#endif
#ifdef __cplusplus
}
#endif
