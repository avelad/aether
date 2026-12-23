/* Geodesic circle vertices projected through the map's camera. All drawing
 * uses LVGL primitives; clipping keeps large offscreen zones inexpensive. */
#define AREA_VERTICES 64

static int area_polygon(
    const mesh_wp_t *w, bool box, const maps_view_t *view, const lv_area_t *a, lv_point_precise_t *points)
{
    const double z = (double)(1 << view->zoom);
    const double ppt = view->edge;
    const double cx = lon_to_tilex(view->lon, view->zoom);
    const double cy = lat_to_tiley(view->lat, view->zoom);
    const double centre_lon = box ? ((double)w->box.west + w->box.east) / 2e7 : w->lon / 1e7;
    const double x0 = remainder(lon_to_tilex(centre_lon, view->zoom) - cx, z) * ppt;
    const double phi = w->lat / 1e7 * M_PI / 180;
    const double lambda = w->lon / 1e7 * M_PI / 180;
    const double d = w->radius_m / 6371000.0;
    const int n = box ? 4 : AREA_VERTICES;
    for (int i = 0; i < n; i++) {
        double lat;
        double lon;
        if (box) {
            lon = (i == 0 || i == 3 ? w->box.west : w->box.east) / 1e7;
            lat = (i < 2 ? w->box.south : w->box.north) / 1e7;
        } else {
            const double theta = 2 * M_PI * i / n;
            const double p = asin(fmax(-1, fmin(1, sin(phi) * cos(d) + cos(phi) * sin(d) * cos(theta))));
            lat = p * 180 / M_PI;
            lon = (lambda + atan2(sin(theta) * sin(d) * cos(phi), cos(d) - sin(phi) * sin(p))) * 180 / M_PI;
        }
        lat = fmax(-85.0511, fmin(85.0511, lat));
        const double delta = box ? lon - centre_lon : remainder(lon - centre_lon, 360);
        points[i].x = (float)(a->x1 + lv_area_get_width(a) / 2.0 + x0 + delta / 360 * z * ppt);
        points[i].y =
            (float)(a->y1 + lv_area_get_height(a) / 2.0 + (lat_to_tiley(lat, view->zoom) - cy) * ppt);
    }
    return n;
}

static int area_clip(lv_point_precise_t *p, int n, const lv_area_t *a)
{
    lv_point_precise_t temp[AREA_VERTICES + 8];
    const float edges[] = {(float)a->x1, (float)a->x2, (float)a->y1, (float)a->y2};
    for (int edge = 0; edge < 4 && n; edge++) {
        int count = 0;
        for (int i = 0; i < n; i++) {
            const lv_point_precise_t from = p[i];
            const lv_point_precise_t to = p[(i + 1) % n];
            const float f = edge < 2 ? from.x : from.y;
            const float t = edge < 2 ? to.x : to.y;
            const bool fin = edge % 2 ? f <= edges[edge] : f >= edges[edge];
            const bool tin = edge % 2 ? t <= edges[edge] : t >= edges[edge];
            if (fin && count < AREA_VERTICES + 8) {
                temp[count++] = from;
            }
            if (fin != tin && count < AREA_VERTICES + 8) {
                const float ratio = (edges[edge] - f) / (t - f);
                temp[count++] =
                    (lv_point_precise_t){from.x + ratio * (to.x - from.x), from.y + ratio * (to.y - from.y)};
            }
        }
        n = count;
        memcpy(p, temp, sizeof *p * (size_t)n);
    }
    return n;
}

static void area_draw(
    lv_layer_t *layer, const lv_area_t *a, const maps_view_t *view, const mesh_wp_t *w, bool selected)
{
    if (!mesh_wp_geometry_valid(w)) {
        return;
    }
    for (int box = 0; box < 2; box++) {
        if (box ? !w->has_box : !w->radius_m) {
            continue;
        }
        lv_point_precise_t points[AREA_VERTICES + 8];
        const int count = area_polygon(w, box, view, a, points);
        lv_draw_line_dsc_t border;
        lv_draw_line_dsc_init(&border);
        border.color = lv_color_hex(selected ? 0xc8beff : WP_PURPLE);
        border.width = selected ? 5 : 3;
        border.round_start = border.round_end = 1;
        /* Draw original edges: a clipped viewport edge is not a zone border. */
        for (int i = 0; i < count; i++) {
            border.p1 = points[i];
            border.p2 = points[(i + 1) % count];
            /* Clip each segment before handing large coordinates to LVGL. */
            double lo = 0;
            double hi = 1;
            const double dx = border.p2.x - border.p1.x;
            const double dy = border.p2.y - border.p1.y;
            const double p[] = {-dx, dx, -dy, dy};
            const double q[] = {
                border.p1.x - a->x1, a->x2 - border.p1.x, border.p1.y - a->y1, a->y2 - border.p1.y};
            bool visible = true;
            for (int e = 0; e < 4; e++) {
                if (p[e] == 0) {
                    if (q[e] < 0) {
                        visible = false;
                    }
                    continue;
                }
                const double r = q[e] / p[e];
                if (p[e] < 0) {
                    lo = fmax(lo, r);
                } else {
                    hi = fmin(hi, r);
                }
            }
            if (!visible || lo > hi) {
                continue;
            }
            const lv_point_precise_t start = border.p1;
            border.p1 = (lv_point_precise_t){(float)(start.x + lo * dx), (float)(start.y + lo * dy)};
            border.p2 = (lv_point_precise_t){(float)(start.x + hi * dx), (float)(start.y + hi * dy)};
            lv_draw_line(layer, &border);
        }
        const int clipped = area_clip(points, count, a);
        lv_draw_triangle_dsc_t fill;
        lv_draw_triangle_dsc_init(&fill);
        fill.color = lv_color_hex(WP_PURPLE);
        fill.opa = selected ? 40 : 24;
        for (int i = 1; i + 1 < clipped; i++) {
            fill.p[0] = points[0];
            fill.p[1] = points[i];
            fill.p[2] = points[i + 1];
            lv_draw_triangle(layer, &fill);
        }
    }
}

static void area_fit(const mesh_wp_t *w)
{
    double south = w->lat / 1e7;
    double north = south;
    double west = w->lon / 1e7;
    double east = west;
    if (w->radius_m) {
        const double dy = w->radius_m / 111195.0;
        const double dx = dy / fmax(0.0001, fabs(cos(south * M_PI / 180)));
        south -= dy;
        north += dy;
        west -= dx;
        east += dx;
    }
    if (w->has_box) {
        south = w->box_only ? w->box.south / 1e7 : fmin(south, w->box.south / 1e7);
        north = w->box_only ? w->box.north / 1e7 : fmax(north, w->box.north / 1e7);
        west = w->box_only ? w->box.west / 1e7 : fmin(west, w->box.west / 1e7);
        east = w->box_only ? w->box.east / 1e7 : fmax(east, w->box.east / 1e7);
    }
    bounds_fit(south, north, west, east, 18);
}

/* Centres and zooms, no closer than max_zoom, so that a box fits in the part
 * of the map the card leaves free. */
static void bounds_fit(double south, double north, double west, double east, int max_zoom)
{
    s_lat = fmax(-85.0511, fmin(85.0511, (south + north) / 2));
    s_lon = remainder((west + east) / 2, 360);
    lv_area_t space = {
        0, 0, lv_display_get_horizontal_resolution(NULL) - 1, lv_display_get_vertical_resolution(NULL) - 161};
    if (s_stage) {
        lv_obj_get_coords(s_stage, &space);
    }
    lv_area_t visible = space;
    if (s_card && !lv_obj_is_hidden(s_card)) {
        lv_obj_update_layout(s_card);
        lv_area_t card;
        lv_obj_get_coords(s_card, &card);
        if (lv_area_get_width(&space) > lv_area_get_height(&space)) {
            visible.x1 = card.x2 + 32;
        } else {
            visible.y2 = card.y1 - 32;
        }
    }
    const int width = lv_area_get_width(&visible);
    const int height = lv_area_get_height(&visible);
    for (int zoom = max_zoom; zoom >= 1; zoom--) {
        const double dx = (east - west) / 360 * (1 << zoom) * TILE_PX;
        const double dy =
            fabs(lat_to_tiley(fmin(85.0511, north), zoom) - lat_to_tiley(fmax(-85.0511, south), zoom)) *
            TILE_PX;
        if ((dx < width * 0.75 && dy < height * 0.75) || zoom == 1) {
            s_zoom = zoom;
            s_edge = TILE_PX;
            break;
        }
    }
    if (s_stage) {
        place_geo_at(s_lat, s_lon, (visible.x1 + visible.x2) / 2, (visible.y1 + visible.y2) / 2);
    }
}

/* A border has a fingertip-wide target; the interior retains ordinary panning. */
static void area_hits(const lv_point_t *tap)
{
    if (!s_show_wp || !s_wp) {
        return;
    }
    lv_area_t a;
    lv_obj_get_coords(s_wp, &a);
    for (int i = 0; i < mesh_wps_count(); i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (!mesh_wp_has_area(w) || !mesh_wp_geometry_valid(w) || !mesh_wp_active(w, (uint32_t)time(NULL))) {
            continue;
        }
        bool exists = false;
        for (size_t j = 0; j < s_whit_n; j++) {
            if (s_whit[j].id == w->id) {
                exists = true;
            }
        }
        if (exists) {
            continue;
        }
        double best = OS_TOUCH_FLOOR * OS_TOUCH_FLOOR / 4.0;
        lv_point_precise_t nearest = {0, 0};
        bool hit = false;
        for (int box = 0; box < 2; box++) {
            if (box ? !w->has_box : !w->radius_m) {
                continue;
            }
            lv_point_precise_t points[AREA_VERTICES + 8];
            const int n = area_polygon(w, box, &s_presented, &a, points);
            for (int j = 0; j < n; j++) {
                const lv_point_precise_t f = points[j];
                const lv_point_precise_t t = points[(j + 1) % n];
                const double dx = t.x - f.x;
                const double dy = t.y - f.y;
                const double length = dx * dx + dy * dy;
                const double u =
                    length ? fmax(0, fmin(1, ((tap->x - f.x) * dx + (tap->y - f.y) * dy) / length)) : 0;
                const double x = f.x + u * dx;
                const double y = f.y + u * dy;
                const double dist = (tap->x - x) * (tap->x - x) + (tap->y - y) * (tap->y - y);
                if (dist <= best) {
                    best = dist;
                    nearest = (lv_point_precise_t){(float)x, (float)y};
                    hit = true;
                }
            }
        }
        if (hit && s_whit_n < MESH_WPS_MAX) {
            s_whit[s_whit_n++] = (wp_hit_t){(int32_t)lround(nearest.x), (int32_t)lround(nearest.y), w->id};
        }
    }
}
