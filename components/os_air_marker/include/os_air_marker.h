/* Shared aircraft classification, colours and drawing for Maps and Air traffic. */
#pragma once

#include "adsb_table.h"
#include "lvgl.h"
#include "rid_table.h"
#include "svc_air.h"

typedef enum {
    AIR_MARK_UNKNOWN,
    AIR_MARK_PLANE,
    AIR_MARK_HELI,
    AIR_MARK_DRONE,
    AIR_MARK_GLIDER,
    AIR_MARK_PARAGLIDER,
    AIR_MARK_HANG_GLIDER,
    AIR_MARK_BALLOON,
    AIR_MARK_PARACHUTE,
} air_mark_t;

enum {
    AIR_MARK_SIZE = 24,
    AIR_MARK_NO_TRACK = -1
};
#define AIR_MARK_RID_COLOUR 0xe5484d

air_mark_t air_mark_adsb(uint8_t category);
air_mark_t air_mark_868(const svc_air_aircraft_t *aircraft);
air_mark_t air_mark_rid(const rid_aircraft_t *aircraft);

uint32_t air_mark_adsb_colour(const adsb_aircraft_t *aircraft);
uint32_t air_mark_868_colour(uint8_t proto);

/* Draw an upright silhouette centred at (x, y). Use AIR_MARK_NO_TRACK to
 * suppress the pointer. The native 24 px masks are shared by both apps. */
void air_mark_draw(lv_layer_t *layer, int32_t x, int32_t y, int32_t size, air_mark_t mark, double track_deg,
    uint32_t colour, bool selected);
