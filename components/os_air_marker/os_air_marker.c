#include "os_air_marker.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "aircraft_markers.inc"

uint32_t air_mark_868_colour(uint8_t proto)
{
    static const uint32_t colours[SVC_AIR_PROTO_COUNT] = {0xf0b849, 0x56d4c4, 0xa39cff};
    return colours[proto < SVC_AIR_PROTO_COUNT ? proto : SVC_AIR_FLARM];
}

/* ADS-B colours follow three altitude bands. */
uint32_t air_mark_adsb_colour(const adsb_aircraft_t *ac)
{
    if (!ac->has_alt) return 0x98a5b4;
    return ac->alt_ft < 10000 ? 0xf0a030 : ac->alt_ft <= 30000 ? 0x3fc1b0 : 0x8f8cff;
}
/* CS-ACNS Issue 4, Appendix H: aircraft emitter categories (sets A and B).
 * B4 covers ultralights, hang gliders and paragliders, so it stays generic. */
air_mark_t air_mark_adsb(uint8_t category)
{
    if (category >= 0xA1 && category <= 0xA6) return AIR_MARK_PLANE;
    switch (category) {
    case 0xA7: return AIR_MARK_HELI;
    case 0xB1: return AIR_MARK_GLIDER;
    case 0xB2: return AIR_MARK_BALLOON;
    case 0xB3: return AIR_MARK_PARACHUTE;
    case 0xB6: return AIR_MARK_DRONE;
    default:   return AIR_MARK_UNKNOWN;
    }
}

air_mark_t air_mark_868(const svc_air_aircraft_t *ac)
{
    /* FANET Tracking Type 1 and ADS-L 4 SRD860 Issue 2 G.1.3. */
    static const air_mark_t fanet[] = {
        AIR_MARK_UNKNOWN, AIR_MARK_PARAGLIDER, AIR_MARK_HANG_GLIDER, AIR_MARK_BALLOON,
        AIR_MARK_GLIDER, AIR_MARK_PLANE, AIR_MARK_HELI, AIR_MARK_DRONE,
    };
    static const air_mark_t adsl[] = {
        [1] = AIR_MARK_PLANE, [2] = AIR_MARK_PLANE, [3] = AIR_MARK_HELI,
        [4] = AIR_MARK_GLIDER, [5] = AIR_MARK_BALLOON, [7] = AIR_MARK_PARAGLIDER,
        [8] = AIR_MARK_PARACHUTE, [10] = AIR_MARK_HELI, [11] = AIR_MARK_DRONE,
        [12] = AIR_MARK_DRONE, [13] = AIR_MARK_DRONE, [14] = AIR_MARK_PLANE,
        [15] = AIR_MARK_HELI, [16] = AIR_MARK_HANG_GLIDER, [17] = AIR_MARK_PARAGLIDER,
    };
    const uint8_t category = ac->aircraft_category;
    if (ac->proto == SVC_AIR_FANET && category < sizeof fanet / sizeof *fanet) return fanet[category];
    if (ac->proto == SVC_AIR_ADSL && category < sizeof adsl / sizeof *adsl) return adsl[category];
    return AIR_MARK_UNKNOWN;
}

air_mark_t air_mark_rid(const rid_aircraft_t *ac)
{
    if (!ac->odid.BasicIDValid[0]) return AIR_MARK_UNKNOWN;
    switch (ac->odid.BasicID[0].UAType) {
    case ODID_UATYPE_AEROPLANE: return AIR_MARK_PLANE;
    /* The shared Remote ID category describes an unmanned rotorcraft. */
    case ODID_UATYPE_HELICOPTER_OR_MULTIROTOR: return AIR_MARK_DRONE;
    case ODID_UATYPE_GYROPLANE: return AIR_MARK_HELI;
    case ODID_UATYPE_GLIDER: return AIR_MARK_GLIDER;
    case ODID_UATYPE_FREE_BALLOON:
    case ODID_UATYPE_CAPTIVE_BALLOON:
    case ODID_UATYPE_AIRSHIP: return AIR_MARK_BALLOON;
    case ODID_UATYPE_FREE_FALL_PARACHUTE: return AIR_MARK_PARACHUTE;
    default: return AIR_MARK_UNKNOWN;
    }
}

/* Keep the silhouette upright and put direction outside it. A symmetric
 * drone or balloon remains readable, and an unknown track has no pointer. */
void air_mark_draw(lv_layer_t *layer, int32_t px, int32_t py, int32_t size, air_mark_t mark,
                   double track_deg, uint32_t colour, bool selected)
{
    const int32_t half = AIR_MARK_SIZE / 2;
    const int32_t radius = size / 2;
    if (selected) {
        lv_draw_rect_dsc_t ring;
        lv_draw_rect_dsc_init(&ring);
        ring.bg_opa = LV_OPA_TRANSP;
        ring.radius = LV_RADIUS_CIRCLE;
        ring.border_color = lv_color_white();
        ring.border_width = 2;
        ring.border_opa = LV_OPA_70;
        const int32_t r = radius + 4;
        const lv_area_t bounds = {px - r, py - r, px + r, py + r};
        lv_draw_rect(layer, &ring, &bounds);
    }
    if (track_deg >= MIN_DIR && track_deg <= MAX_DIR) {
        const double angle = track_deg * M_PI / 180.0;
        const double x = sin(angle), y = -cos(angle);
        const int32_t base = radius + (selected ? 5 : 1);
        lv_draw_triangle_dsc_t arrow;
        lv_draw_triangle_dsc_init(&arrow);
        for (int inset = 0; inset < 2; inset++) {
            const int32_t tip = base + 7 - inset;
            const int32_t tail = base + 2 * inset;
            const int32_t width = 4 - 2 * inset;
            arrow.color = inset ? lv_color_hex(0x161b22) : lv_color_white();
            arrow.p[0] = (lv_point_precise_t){lround(px + tip * x), lround(py + tip * y)};
            arrow.p[1] = (lv_point_precise_t){lround(px + tail * x - width * y), lround(py + tail * y + width * x)};
            arrow.p[2] = (lv_point_precise_t){lround(px + tail * x + width * y), lround(py + tail * y - width * x)};
            lv_draw_triangle(layer, &arrow);
        }
    }

    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.pivot = (lv_point_t){half, half};
    image.scale_x = image.scale_y = radius * LV_SCALE_NONE / half;
    const lv_area_t box = {px - half, py - half, px + half - 1, py + half - 1};
    image.recolor = lv_color_white();
    image.src = &AIR_MASKS[mark][0];
    lv_draw_image(layer, &image, &box);
    image.recolor = lv_color_hex(colour);
    image.src = &AIR_MASKS[mark][1];
    lv_draw_image(layer, &image, &box);
}
