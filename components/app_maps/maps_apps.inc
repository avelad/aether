/*
 * The points apps from the card put on the map (os_map.h): a layer for each
 * app, read when Maps opens. Included by app_maps.c.
 *
 * A point is keyed like an aircraft, by a string in s_focus_id: "app:" and
 * the hash of the app's id and the point's, which says the same after the app
 * has been open and put its points again.
 */

#define APP_KEY       "app:"
#define APP_HITS_MAX  (2 * OS_MAP_POINTS_MAX)
#define APP_NAMES_MAX 40 /* drawn at once; more is a blot */
#define APP_HIDDEN_MAX  16
#define APP_ICON_ZOOM   9 /* further out a point is a dot with no name */
#define APP_FIT_ZOOM    15
#define APP_POINT_ZOOM  13

typedef struct {
    int32_t x, y;
    uint16_t layer, point;
} app_hit_t;

static os_map_layer_t *s_app_layers;
static size_t s_app_layer_n;
static lv_obj_t **s_app_counts;   /* the sheet's second line, one per layer */
static lv_obj_t *s_apps;          /* the canvas they are drawn on */
EXT_RAM_BSS_ATTR static app_hit_t s_phit[APP_HITS_MAX];
static size_t s_phit_n;
/* The layers switched off, by the hash of the app's id: like the other
 * switches, for as long as the system runs. */
static uint32_t s_app_hidden[APP_HIDDEN_MAX];
/* The app that opened Maps: Back returns to it. */
static char s_from_app[sizeof((os_map_layer_t *)0)->app];

static uint64_t app_hash(const char *app, const char *id)
{
    uint64_t h = 0xcbf29ce484222325ull; /* FNV-1a */
    for (int part = 0; part < 2; part++) {
        for (const char *p = part ? id : app;; p++) {
            h = (h ^ (uint8_t)*p) * 0x100000001b3ull;
            if (!*p) {
                break;
            }
        }
    }
    return h;
}

static void app_key(const os_map_layer_t *l, const os_map_point_t *p, char *out, size_t cap)
{
    snprintf(out, cap, APP_KEY "%016llx", (unsigned long long)app_hash(l->app, p->id));
}

static bool app_key_is(const char *key)
{
    return strncmp(key, APP_KEY, sizeof APP_KEY - 1) == 0;
}

/* The point a focus key names, or NULL: not one, or no longer there. */
static const os_map_point_t *app_focus(const char *key, const os_map_layer_t **layer)
{
    if (!app_key_is(key)) {
        return NULL;
    }
    const uint64_t want = strtoull(key + sizeof APP_KEY - 1, NULL, 16);
    for (size_t i = 0; i < s_app_layer_n; i++) {
        const os_map_layer_t *l = &s_app_layers[i];
        for (size_t j = 0; j < l->count; j++) {
            if (app_hash(l->app, l->points[j].id) == want) {
                if (layer) {
                    *layer = l;
                }
                return &l->points[j];
            }
        }
    }
    return NULL;
}

/* --- the switches ---------------------------------------------------------- */

static uint32_t app_hide_id(const os_map_layer_t *l)
{
    const uint32_t h = (uint32_t)app_hash(l->app, "");
    return h ? h : 1;
}

static bool app_shown(const os_map_layer_t *l)
{
    for (int i = 0; i < APP_HIDDEN_MAX; i++) {
        if (s_app_hidden[i] == app_hide_id(l)) {
            return false;
        }
    }
    return true;
}

static void app_show(const os_map_layer_t *l, bool on)
{
    int empty = -1;
    for (int i = 0; i < APP_HIDDEN_MAX; i++) {
        if (s_app_hidden[i] == app_hide_id(l)) {
            s_app_hidden[i] = 0;
        }
        if (!s_app_hidden[i]) {
            empty = i;
        }
    }
    if (!on && empty >= 0) {
        s_app_hidden[empty] = app_hide_id(l);
    }
}

/* "hace 4 min" for a time heard, "" when it is not known or not past: the
 * clock may not be set. */
static void app_age(int64_t heard, char *out, size_t cap)
{
    const int64_t now = os_time_now();
    out[0] = '\0';
    if (os_time_is_set() && heard > 0 && now >= heard) {
        const int64_t age = now - heard;
        svc_mesh_fmt_age(out, cap, age > UINT32_MAX ? UINT32_MAX : (uint32_t)age);
    }
}

static void app_counts_paint(void)
{
    for (size_t i = 0; s_app_counts && i < s_app_layer_n; i++) {
        const os_map_layer_t *l = &s_app_layers[i];
        char count[48];
        char age[40];
        snprintf(count, sizeof count, T(M_WITH_POSITION), (unsigned)l->count);
        app_age(l->newest, age, sizeof age);
        lv_label_set_text_fmt(s_app_counts[i], "%s%s%s", count, age[0] ? " \xC2\xB7 " : "", age);
    }
}

/* --- drawing ---------------------------------------------------------------- */

static const char *app_icon(os_map_symbol_t s)
{
    switch (s) {
    case OS_MAP_ANTENNA: return AETHER_SYM_NODES;
    case OS_MAP_PERSON: return AETHER_SYM_PERSON;
    case OS_MAP_CAR: return AETHER_SYM_CAR;
    case OS_MAP_BOAT: return AETHER_SYM_BOAT;
    case OS_MAP_AIRCRAFT: return AETHER_SYM_AIRPLANE;
    case OS_MAP_HOUSE: return AETHER_SYM_HOME;
    case OS_MAP_WEATHER: return AETHER_SYM_CLOUD;
    case OS_MAP_FLAG: return AETHER_SYM_FLAG;
    case OS_MAP_WARNING: return AETHER_SYM_WARNING;
    default: return NULL;
    }
}

static void app_name_draw(lv_layer_t *layer, const char *name, const lv_area_t *at)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = &aether_font_20;
    d.text = name;
    d.text_local = 1;
    d.align = LV_TEXT_ALIGN_CENTER;
    /* Tiles are light and the ground without them is dark: dark text with a
     * light edge reads on both. */
    static const int8_t edge[][2] = {{-2, 0}, {2, 0}, {0, -2}, {0, 2}, {0, 0}};
    for (size_t i = 0; i < sizeof edge / sizeof edge[0]; i++) {
        lv_area_t a = *at;
        lv_area_move(&a, edge[i][0], edge[i][1]);
        d.color = i + 1 < sizeof edge / sizeof edge[0] ? lv_color_white() : lv_color_hex(0x0d1117);
        lv_draw_label(layer, &d, &a);
    }
}

typedef struct {
    lv_area_t a[APP_NAMES_MAX];
    int n;
} app_names_t;

/* Which squares of the canvas an icon stands in. A point beside a taken one
 * is a dot: icons that cover each other say nothing, dots show how many there
 * are, and zooming in sets them apart. */
#define APP_CELL_PX 44
#define APP_CELLS   32 /* 1408 px, more than either side of either panel */
typedef struct {
    uint32_t row[APP_CELLS];
} app_cells_t;

static bool app_cell_take(app_cells_t *c, int32_t x, int32_t y)
{
    const int32_t cx = LV_CLAMP(0, (x + APP_CELL_PX) / APP_CELL_PX, APP_CELLS - 1);
    const int32_t cy = LV_CLAMP(0, (y + 2 * APP_CELL_PX) / APP_CELL_PX, APP_CELLS - 1);
    const uint32_t near = (uint32_t)(7ull << cx >> 1);
    for (int32_t r = LV_MAX(cy - 1, 0); r <= LV_MIN(cy + 1, APP_CELLS - 1); r++) {
        if (c->row[r] & near) {
            return false;
        }
    }
    c->row[cy] |= 1u << cx;
    return true;
}

static void app_point_draw(lv_layer_t *layer, const os_map_layer_t *l, const os_map_point_t *p, int32_t x, int32_t y,
    bool dot, bool selected, app_names_t *names)
{
    const uint32_t color = p->color ? p->color : l->color;
    const char *icon = dot ? NULL : app_icon(p->symbol);
    int32_t r = dot ? 7 : 10;
    if (icon) {
        r = 21;
    }
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_opa = LV_OPA_COVER;
    if (selected) {
        r += 3;
        d.bg_color = lv_color_white();
        const lv_area_t ring = {x - r - 5, y - r - 5, x + r + 5, y + r + 5};
        lv_draw_rect(layer, &d, &ring);
    }
    d.bg_color = lv_color_hex(color);
    d.border_color = lv_color_hex(0x0d1117);
    d.border_width = icon ? 3 : 2;
    d.border_opa = LV_OPA_COVER;
    const lv_area_t disc = {x - r, y - r, x + r, y + r};
    lv_draw_rect(layer, &d, &disc);
    if (icon) {
        lv_draw_label_dsc_t t;
        lv_draw_label_dsc_init(&t);
        t.font = &aether_icons_28;
        t.text = icon;
        t.align = LV_TEXT_ALIGN_CENTER;
        t.color = lv_color_hex(lv_color_brightness(lv_color_hex(color)) > 110 ? 0x0d1117 : 0xffffff);
        const int32_t h = aether_icons_28.line_height;
        const lv_area_t at = {x - 20, y - h / 2, x + 20, y - h / 2 + h - 1};
        lv_draw_label(layer, &t, &at);
    }
    if (dot || !p->name[0]) {
        return;
    }
    lv_point_t size;
    lv_text_get_size(&size, p->name, &aether_font_20, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const lv_area_t at = {x - size.x / 2 - 4, y + r + 4, x + size.x / 2 + 4, y + r + 4 + size.y};
    /* A name over another name is neither: the first drawn keeps the place. */
    for (int i = 0; !selected && i < names->n; i++) {
        if (at.x1 <= names->a[i].x2 && at.x2 >= names->a[i].x1 && at.y1 <= names->a[i].y2 && at.y2 >= names->a[i].y1) {
            return;
        }
    }
    if (names->n < APP_NAMES_MAX) {
        names->a[names->n++] = at;
    } else if (!selected) {
        return;
    }
    app_name_draw(layer, p->name, &at);
}

/* Where the points of the layers that are on land on the canvas, into s_phit;
 * the one the card is about goes in `focus`. */
static void app_points_place(const maps_view_t *view, const lv_area_t *a, const os_map_point_t *about, app_hit_t *focus)
{
    const double cx = lon_to_tilex(view->lon, view->zoom);
    const double cy = lat_to_tiley(view->lat, view->zoom);
    const int32_t vw = lv_area_get_width(a);
    const int32_t vh = lv_area_get_height(a);
    s_phit_n = 0;
    for (size_t i = 0; i < s_app_layer_n; i++) {
        const os_map_layer_t *l = &s_app_layers[i];
        for (size_t j = 0; app_shown(l) && j < l->count && s_phit_n < APP_HITS_MAX; j++) {
            const os_map_point_t *p = &l->points[j];
            const double mx = (lon_to_tilex(p->lon, view->zoom) - cx) * view->edge + vw / 2.0;
            const double my = (lat_to_tiley(p->lat, view->zoom) - cy) * view->edge + vh / 2.0;
            if (mx < -40 || my < -60 || mx > vw + 40 || my > vh + 40) {
                continue;
            }
            const app_hit_t h = {
                a->x1 + (int32_t)lround(mx), a->y1 + (int32_t)lround(my), (uint16_t)i, (uint16_t)j};
            s_phit[s_phit_n++] = h;
            if (p == about) {
                *focus = h;
            }
        }
    }
}

static void draw_apps(lv_event_t *ev)
{
    const maps_view_t *view = &s_presented;
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(ev), &a);
    const os_map_point_t *about = app_focus(s_focus_id, NULL);
    app_hit_t focus = {.x = INT32_MIN};
    app_points_place(view, &a, about, &focus);

    static uint32_t dots[APP_HITS_MAX / 32]; /* LVGL's task only */
    memset(dots, 0, sizeof dots);
    app_cells_t cells = {0};
    app_names_t names = {.n = 0};
    const bool seen = focus.x != INT32_MIN;
    if (seen) {
        (void)app_cell_take(&cells, focus.x - a.x1, focus.y - a.y1);
    }
    /* The dots, then the icons over them, then the one the card is about. */
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < s_phit_n; i++) {
            const app_hit_t *h = &s_phit[i];
            const os_map_layer_t *l = &s_app_layers[h->layer];
            const os_map_point_t *p = &l->points[h->point];
            if (p == about) {
                continue;
            }
            if (pass == 0 && (view->zoom < APP_ICON_ZOOM || !app_cell_take(&cells, h->x - a.x1, h->y - a.y1))) {
                dots[i / 32] |= 1u << (i % 32);
            }
            const bool dot = (dots[i / 32] >> (i % 32)) & 1u;
            if (dot == (pass == 0)) {
                app_point_draw(layer, l, p, h->x, h->y, dot, false, &names);
            }
        }
    }
    if (seen) {
        app_point_draw(layer, &s_app_layers[focus.layer], about, focus.x, focus.y, view->zoom < APP_ICON_ZOOM, true,
            &names);
    }
}

/* --- the card --------------------------------------------------------------- */

static void card_update_app(void)
{
    const os_map_layer_t *l = NULL;
    const os_map_point_t *p = app_focus(s_focus_id, &l);
    if (!p || !app_shown(l)) {
        card_hide();
        return;
    }
    lv_obj_set_hidden(s_card, false);
    lv_obj_move_foreground(s_card);
    lv_label_set_text(s_card_title, p->name[0] ? p->name : p->id);

    char away[48] = "";
    gnss_state_t me;
    svc_gnss_state(&me);
    if (svc_gnss_enabled() && me.valid) {
        const int32_t la = (int32_t)llround(me.lat * 1e7);
        const int32_t lo = (int32_t)llround(me.lon * 1e7);
        const int32_t pa = (int32_t)llround(p->lat * 1e7);
        const int32_t po = (int32_t)llround(p->lon * 1e7);
        const uint32_t m = mesh_position_distance_m(la, lo, pa, po);
        char far[24];
        svc_mesh_fmt_distance(far, sizeof far, m);
        snprintf(away, sizeof away, "%s%s%s", far, m ? " " : "",
            m ? mesh_position_compass8(mesh_position_bearing_deg(la, lo, pa, po)) : "");
    }
    lv_label_set_text_fmt(s_card_sub, "%s%s%s", p->kind, p->kind[0] && away[0] ? " \xC2\xB7 " : "", away);

    char age[40];
    char heard[80] = "";
    app_age(p->heard, age, sizeof age);
    if (age[0]) {
        snprintf(heard, sizeof heard, T(M_APP_HEARD), age);
    }
    lv_label_set_text_fmt(s_card_trk, "%s%s%s", heard, heard[0] && p->via[0] ? " \xC2\xB7 " : "", p->via);
    lv_obj_set_style_text_color(s_card_trk, lv_color_hex(0xaab6c4), 0);
    lv_label_set_text(s_card_rssi, p->detail);
    lv_obj_set_hidden(s_card_rssi, !p->detail[0]);
    lv_label_set_text_fmt(lv_obj_get_child(s_card_go, 0), T(M_VIEW_APP), l->name);
}

/* The card's button: the app, on this point. */
static bool app_detail_open(void)
{
    const os_map_layer_t *l = NULL;
    const os_map_point_t *p = app_focus(s_focus_id, &l);
    return p && os_map_layers_open_app(l->app, p->id);
}

/* --- opening and closing ----------------------------------------------------- */

/* Reads the layers, and what an app asked to see. Before the camera is set:
 * coming back to the point the card was about restores the view it had. */
static bool apps_open(void)
{
    s_app_layer_n = os_map_layers_load(&s_app_layers);
    char id[sizeof((os_map_point_t *)0)->id];
    s_from_app[0] = '\0';
    char app[sizeof s_from_app];
    if (!os_map_layers_wanted(app, sizeof app, id, sizeof id)) {
        return false;
    }
    snprintf(s_from_app, sizeof s_from_app, "%s", app);
    const os_map_layer_t *l = NULL;
    for (size_t i = 0; i < s_app_layer_n; i++) {
        if (!strcmp(s_app_layers[i].app, app)) {
            l = &s_app_layers[i];
        }
    }
    if (!l) {
        return false;
    }
    app_show(l, true);
    for (size_t j = 0; id[0] && j < l->count; j++) {
        const os_map_point_t *p = &l->points[j];
        if (strcmp(p->id, id) != 0) {
            continue;
        }
        char key[sizeof s_focus_id];
        app_key(l, p, key, sizeof key);
        if (s_return.valid && !strcmp(key, s_return.id)) {
            s_return.restoring = true;
        } else {
            app_maps_focus(p->lat, p->lon, key);
            s_zoom = LV_MAX(s_zoom, APP_POINT_ZOOM);
        }
        return false;
    }
    return true;
}

/* All the points of the app that asked, in view. */
static void apps_fit(void)
{
    double south = 90;
    double north = -90;
    double west = 180;
    double east = -180;
    for (size_t i = 0; i < s_app_layer_n; i++) {
        const os_map_layer_t *l = &s_app_layers[i];
        for (size_t j = 0; !strcmp(l->app, s_from_app) && j < l->count; j++) {
            south = fmin(south, l->points[j].lat);
            north = fmax(north, l->points[j].lat);
            west = fmin(west, l->points[j].lon);
            east = fmax(east, l->points[j].lon);
        }
    }
    if (south <= north) {
        bounds_fit(south, north, west, east, APP_FIT_ZOOM);
        s_followed = true;
    }
}

static void apps_close(void)
{
    os_map_layers_free(s_app_layers, s_app_layer_n);
    s_app_layers = NULL;
    s_app_layer_n = 0;
    lv_free(s_app_counts);
    s_app_counts = NULL;
    s_apps = NULL;
    s_phit_n = 0;
}
