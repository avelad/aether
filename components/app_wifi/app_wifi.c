/*
 * app_wifi — four views of one dataset (PHASE5-ANALYSIS §10.2).
 *
 * AP list · channel overlap · signal over time · channel rating. They are four
 * because they are four genuinely different questions, and folding them into
 * tabs beside Bluetooth was the conclusion §10 threw out.
 *
 * 2.4 GHz only, and the app says so rather than implying the band list is
 * complete: the C6 has no other radio, so there is no 5 GHz graph and 80, 160
 * and 320 MHz can never be observed here (§10.1). HT40 is the ceiling.
 *
 * The channel graph and the time graph are the first screens in this OS that
 * genuinely prefer landscape — thirteen channels across an axis is cramped in
 * 540 px. They work in both, as APP-PATTERN §5 requires, and invite the turn.
 */
#include "app_wifi.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "scan_metrics.h"
#include "svc_scan.h"

/* ------------------------------------------------------------------ i18n */

enum {
    T_NAME, T_TAB_LIST, T_TAB_CHAN, T_TAB_TIME, T_TAB_RATE,
    T_COUNT_FMT, T_BAND, T_OTHERBAND, T_HIDDEN, T_EMPTY,
    T_BEST, T_CHANNEL, T_LOAD, T_APS, T_WIDTH_NOTE, T_NO_5G,
    T_WINDOW, T_NOW, T_SECURITY, T_OPEN_WARN,
    T_STR_COUNT,
};

static const char *const STR[OS_LANG_COUNT][T_STR_COUNT] = {
    [OS_LANG_EN] = {
        [T_NAME] = "Wi-Fi", [T_TAB_LIST] = "Networks", [T_TAB_CHAN] = "Channels", [T_TAB_TIME] = "Time", [T_TAB_RATE] = "Rating",
        [T_COUNT_FMT] = "%d networks", [T_BAND] = "2.4 GHz", [T_OTHERBAND] = "%lu on 5 GHz, not shown",
        [T_HIDDEN] = "hidden", [T_EMPTY] = "Nothing on the air",
        [T_BEST] = "Best channels", [T_CHANNEL] = "channel", [T_LOAD] = "load", [T_APS] = "APs",
        [T_WIDTH_NOTE] = "HT40 is drawn wide. 80/160/320 MHz do not exist in 2.4 GHz.",
        [T_NO_5G] = "This board is 2.4 GHz only, so there is no 5 GHz view.",
        [T_WINDOW] = "last 2 min", [T_NOW] = "now", [T_SECURITY] = "Security", [T_OPEN_WARN] = "open network",
    },
    [OS_LANG_ES] = {
        [T_NAME] = "Wi-Fi", [T_TAB_LIST] = "Redes", [T_TAB_CHAN] = "Canales", [T_TAB_TIME] = "Tiempo", [T_TAB_RATE] = "Valoración",
        [T_COUNT_FMT] = "%d redes", [T_BAND] = "2,4 GHz", [T_OTHERBAND] = "%lu en 5 GHz, no mostradas",
        [T_HIDDEN] = "oculta", [T_EMPTY] = "Nada en el aire",
        [T_BEST] = "Mejores canales", [T_CHANNEL] = "canal", [T_LOAD] = "ocupación", [T_APS] = "APs",
        [T_WIDTH_NOTE] = "HT40 se dibuja ancho. 80/160/320 MHz no existen en 2,4 GHz.",
        [T_NO_5G] = "Esta placa es solo 2,4 GHz, así que no hay vista de 5 GHz.",
        [T_WINDOW] = "últimos 2 min", [T_NOW] = "ahora", [T_SECURITY] = "Seguridad", [T_OPEN_WARN] = "red abierta",
    },
    [OS_LANG_FR] = {
        [T_NAME] = "Wi-Fi", [T_TAB_LIST] = "Réseaux", [T_TAB_CHAN] = "Canaux", [T_TAB_TIME] = "Temps", [T_TAB_RATE] = "Évaluation",
        [T_COUNT_FMT] = "%d réseaux", [T_BAND] = "2,4 GHz", [T_OTHERBAND] = "%lu en 5 GHz, non affichés",
        [T_HIDDEN] = "masqué", [T_EMPTY] = "Rien sur les ondes",
        [T_BEST] = "Meilleurs canaux", [T_CHANNEL] = "canal", [T_LOAD] = "occupation", [T_APS] = "PA",
        [T_WIDTH_NOTE] = "HT40 est dessiné large. 80/160/320 MHz n'existent pas en 2,4 GHz.",
        [T_NO_5G] = "Cette carte est uniquement 2,4 GHz, donc pas de vue 5 GHz.",
        [T_WINDOW] = "2 dernières min", [T_NOW] = "maintenant", [T_SECURITY] = "Sécurité", [T_OPEN_WARN] = "réseau ouvert",
    },
    [OS_LANG_DE] = {
        [T_NAME] = "WLAN", [T_TAB_LIST] = "Netzwerke", [T_TAB_CHAN] = "Kanäle", [T_TAB_TIME] = "Zeit", [T_TAB_RATE] = "Bewertung",
        [T_COUNT_FMT] = "%d Netzwerke", [T_BAND] = "2,4 GHz", [T_OTHERBAND] = "%lu auf 5 GHz, nicht gezeigt",
        [T_HIDDEN] = "versteckt", [T_EMPTY] = "Nichts auf dem Äther",
        [T_BEST] = "Beste Kanäle", [T_CHANNEL] = "Kanal", [T_LOAD] = "Auslastung", [T_APS] = "APs",
        [T_WIDTH_NOTE] = "HT40 wird breit gezeichnet. 80/160/320 MHz gibt es in 2,4 GHz nicht.",
        [T_NO_5G] = "Dieses Board kann nur 2,4 GHz, daher gibt es keine 5-GHz-Ansicht.",
        [T_WINDOW] = "letzte 2 Min", [T_NOW] = "jetzt", [T_SECURITY] = "Sicherheit", [T_OPEN_WARN] = "offenes Netz",
    },
    [OS_LANG_IT] = {
        [T_NAME] = "Wi-Fi", [T_TAB_LIST] = "Reti", [T_TAB_CHAN] = "Canali", [T_TAB_TIME] = "Tempo", [T_TAB_RATE] = "Valutazione",
        [T_COUNT_FMT] = "%d reti", [T_BAND] = "2,4 GHz", [T_OTHERBAND] = "%lu su 5 GHz, non mostrate",
        [T_HIDDEN] = "nascosta", [T_EMPTY] = "Niente in onda",
        [T_BEST] = "Canali migliori", [T_CHANNEL] = "canale", [T_LOAD] = "occupazione", [T_APS] = "AP",
        [T_WIDTH_NOTE] = "HT40 è disegnato largo. 80/160/320 MHz non esistono in 2,4 GHz.",
        [T_NO_5G] = "Questa scheda è solo 2,4 GHz, quindi non c'è vista a 5 GHz.",
        [T_WINDOW] = "ultimi 2 min", [T_NOW] = "adesso", [T_SECURITY] = "Sicurezza", [T_OPEN_WARN] = "rete aperta",
    },
    [OS_LANG_PT] = {
        [T_NAME] = "Wi-Fi", [T_TAB_LIST] = "Redes", [T_TAB_CHAN] = "Canais", [T_TAB_TIME] = "Tempo", [T_TAB_RATE] = "Avaliação",
        [T_COUNT_FMT] = "%d redes", [T_BAND] = "2,4 GHz", [T_OTHERBAND] = "%lu em 5 GHz, não mostradas",
        [T_HIDDEN] = "oculta", [T_EMPTY] = "Nada no ar",
        [T_BEST] = "Melhores canais", [T_CHANNEL] = "canal", [T_LOAD] = "ocupação", [T_APS] = "APs",
        [T_WIDTH_NOTE] = "HT40 é desenhado largo. 80/160/320 MHz não existem em 2,4 GHz.",
        [T_NO_5G] = "Esta placa é apenas 2,4 GHz, por isso não há vista de 5 GHz.",
        [T_WINDOW] = "últimos 2 min", [T_NOW] = "agora", [T_SECURITY] = "Segurança", [T_OPEN_WARN] = "rede aberta",
    },
};

static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *wifi_name(void) { return T(T_NAME); }

/* ----------------------------------------------------------------- state */

typedef enum { VIEW_LIST = 0, VIEW_CHAN, VIEW_TIME, VIEW_RATE, VIEW_COUNT } view_t;

static lv_obj_t   *s_root;
static lv_obj_t   *s_body;
static lv_obj_t   *s_count;
static lv_obj_t   *s_band;
static lv_obj_t   *s_tabs[VIEW_COUNT];
static lv_timer_t *s_tick;
static view_t      s_view = VIEW_LIST;
static bool        s_was_wide;

/* One colour per network, assigned by table position so a given AP keeps its
 * colour between the channel graph and the time graph. Without that the two
 * graphs cannot be read together. */
static const uint32_t SERIES[] = {
    0x4c8dff, 0xe5484d, 0x3fb950, 0xf0b849,
    0x8ab4f8, 0xc084fc, 0x2dd4bf, 0xfb923c,
};
static uint32_t series_color(size_t i) { return SERIES[i % (sizeof SERIES / sizeof *SERIES)]; }

static void build_body(void);

/* ------------------------------------------------------------ formatting */


/* --------------------------------------------------------------- helpers */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *small_label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    return l;
}

/* The same label, pinned to the right of its column. lv_obj_set_style_flex_
 * cross_place(LV_FLEX_ALIGN_END) was supposed to do this and did not — the
 * numbers sat some 40 px short of the edge, left-aligned inside their own
 * column, in both scanner lists. Full width plus an explicit text-align does
 * not depend on the layout engine agreeing. */
static lv_obj_t *right_label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *l = small_label(parent, text, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    return l;
}

static void footnote(lv_obj_t *parent, const char *text)
{
    lv_obj_t *n = lv_obj_create(parent);
    lv_obj_set_width(n, LV_PCT(100));
    lv_obj_set_height(n, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(n, lv_color_hex(0x1c2128), LV_PART_MAIN);
    lv_obj_set_style_border_width(n, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(n, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(n, 10, LV_PART_MAIN);
    lv_obj_remove_flag(n, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = lv_label_create(n);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(0x8a949e), LV_PART_MAIN);
}

/* ------------------------------------------------------------ view: list */

static void view_list(lv_obj_t *parent)
{
    const scan_net_table_t *t = svc_scan_networks();
    if (t->n == 0) { footnote(parent, T(T_EMPTY)); return; }

    for (size_t i = 0; i < t->n; i++) {
        const scan_net_t *w = &t->e[i];

        lv_obj_t *row = plain(parent);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x1b2028), LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                              LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

        lv_obj_t *left = plain(row);
        lv_obj_set_height(left, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(left, 1);
        lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);

        lv_obj_t *ssid = lv_label_create(left);
        lv_label_set_text(ssid, w->hidden ? T(T_HIDDEN) : w->ssid);
        lv_obj_set_style_text_color(ssid,
            lv_color_hex(w->hidden ? 0x8a949e : 0xffffff), LV_PART_MAIN);
        lv_label_set_long_mode(ssid, LV_LABEL_LONG_DOT);
        lv_obj_set_width(ssid, LV_PCT(100));
        /* A colour swatch matching the graphs, so a row can be found in them. */
        lv_obj_set_style_border_side(ssid, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
        lv_obj_set_style_border_width(ssid, 3, LV_PART_MAIN);
        lv_obj_set_style_border_color(ssid, lv_color_hex(series_color(i)), LV_PART_MAIN);
        lv_obj_set_style_pad_left(ssid, 8, LV_PART_MAIN);

        char buf[80], phy[24];
        scan_phy_str(phy, sizeof phy, w->phy, w->sec);
        /* No separator when there is nothing to separate: most sources report
         * no PHY flags at all, which left every row ending in a bare "·". */
        if (phy[0]) snprintf(buf, sizeof buf, "%s · %s",
                             scan_auth_name((scan_auth_t)w->auth), phy);
        else        snprintf(buf, sizeof buf, "%s",
                             scan_auth_name((scan_auth_t)w->auth));
        lv_obj_t *meta = small_label(left, buf, 0x8a949e);
        lv_obj_set_style_pad_top(meta, 3, LV_PART_MAIN);
        lv_obj_set_style_pad_left(meta, 11, LV_PART_MAIN);

        /* An open network is the one thing a user must see at a glance. OWE is
         * deliberately not counted as open — no password, but every client
         * still gets an encrypted link. */
        if (scan_auth_is_open((scan_auth_t)w->auth)) {
            lv_obj_t *warn = small_label(left, T(T_OPEN_WARN), 0xf0b849);
            lv_obj_set_style_pad_top(warn, 3, LV_PART_MAIN);
            lv_obj_set_style_pad_left(warn, 11, LV_PART_MAIN);
        }

        lv_obj_t *right = plain(row);
        lv_obj_set_size(right, 104, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);

        snprintf(buf, sizeof buf, "%d dBm", (int)(w->rssi.value - 0.5f));
        right_label(right, buf, w->rssi.value > -60.0f ? 0x3fb950 : 0xe6edf3);
        snprintf(buf, sizeof buf, "%s %d", T(T_CHANNEL), w->channel);
        lv_obj_t *ch = right_label(right, buf, 0x6b7480);
        lv_obj_set_style_pad_top(ch, 3, LV_PART_MAIN);
    }
}

/* ---------------------------------------------------- view: channel graph */

/* The overlapping-parabola view. Each AP is an arc as wide as the spectrum it
 * actually occupies, so an HT40 network visibly reaches a channel further than
 * a 20 MHz one — which is the interference nobody can explain without a
 * picture. */
static void draw_channels(lv_event_t *ev)
{
    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    const int32_t x0 = a.x1 + 34, x1 = a.x2 - 8;
    const int32_t y0 = a.y1 + 18, y1 = a.y2 - 26;
    const int32_t w = x1 - x0, h = y1 - y0;
    if (w < 40 || h < 40) return;

    /* dBm -> y. -30 at the top, -95 at the baseline. */
    const int top = -30, bot = -95;
    #define YOF(dbm) (y1 - (int32_t)(((float)((dbm) - bot) / (float)(top - bot)) * (float)h))
    /* channel -> x. The domain runs from -1.5 to 15.5, not 0 to 14: a 22 MHz
     * channel is 2.2 channels wide and a bonded block 4.4, so channel 1's lower
     * skirt reaches -1.2 and channel 13's upper one reaches 15.2. Mapping only
     * 0..14 clipped both of them flat against the axis. */
    #define XOF(chf) (x0 + (int32_t)(((float)(chf) + 1.5f) / 17.0f * (float)w))

    lv_draw_line_dsc_t grid;
    lv_draw_line_dsc_init(&grid);
    grid.color = lv_color_hex(0x21262d);
    grid.width = 1;
    for (int d = -40; d >= -90; d -= 10) {
        grid.p1.x = (float)x0; grid.p1.y = (float)YOF(d);
        grid.p2.x = (float)x1; grid.p2.y = (float)YOF(d);
        lv_draw_line(layer, &grid);

        lv_draw_label_dsc_t lab;
        lv_draw_label_dsc_init(&lab);
        lab.text = NULL;
        static char tmp[8];
        snprintf(tmp, sizeof tmp, "%d", d);
        lab.text = tmp;
        lab.font = &aether_font_16;
        lab.color = lv_color_hex(0x6b7480);
        lv_area_t la = { a.x1, YOF(d) - 10, a.x1 + 30, YOF(d) + 8 };
        lv_draw_label(layer, &lab, &la);
    }

    /* baseline + channel ticks */
    grid.color = lv_color_hex(0x484f58);
    grid.width = 2;
    grid.p1.x = (float)x0; grid.p1.y = (float)y1;
    grid.p2.x = (float)x1; grid.p2.y = (float)y1;
    lv_draw_line(layer, &grid);

    for (int ch = 1; ch <= 13; ch += 2) {
        lv_draw_label_dsc_t lab;
        lv_draw_label_dsc_init(&lab);
        static char tmp[4];
        snprintf(tmp, sizeof tmp, "%d", ch);
        lab.text = tmp;
        lab.font = &aether_font_16;
        lab.color = lv_color_hex(0x8a949e);
        lab.align = LV_TEXT_ALIGN_CENTER;
        lv_area_t la = { XOF(ch) - 12, y1 + 4, XOF(ch) + 12, y1 + 22 };
        lv_draw_label(layer, &lab, &la);
    }

    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n; i++) {
        const scan_net_t *n = &t->e[i];
        if (scan_chan_center_mhz(n->channel) == 0) continue;

        /* Half-width in channel units: 22 MHz is 2.2 channels, a bonded 44 MHz
         * block is 4.4, and the block's centre shifts to the secondary's side. */
        float centre = (float)n->channel;
        float half   = 2.2f;
        if (n->sec == SCAN_SEC_ABOVE) { centre += 2.0f; half = 4.4f; }
        else if (n->sec == SCAN_SEC_BELOW) { centre -= 2.0f; half = 4.4f; }

        int32_t peak_y = YOF((int)n->rssi.value);
        if (peak_y < y0) peak_y = y0;
        if (peak_y > y1) peak_y = y1;

        lv_draw_line_dsc_t arc;
        lv_draw_line_dsc_init(&arc);
        arc.color = lv_color_hex(series_color(i));
        arc.width = 2;
        arc.round_start = arc.round_end = 1;

        /* A parabola sampled in segments: LVGL has no filled-curve primitive
         * and a polyline of a dozen points is indistinguishable at this size. */
        const int SEG = 16;
        float prev_x = 0, prev_y = 0;
        for (int s = 0; s <= SEG; s++) {
            float f = (float)s / (float)SEG;               /* 0..1 */
            float off = (f * 2.0f - 1.0f);                 /* -1..1 */
            float chf = centre + off * half;
            float k = 1.0f - off * off;                    /* parabola */
            float px = (float)XOF(chf);
            float py = (float)y1 - k * (float)(y1 - peak_y);
            if (s > 0) {
                arc.p1.x = prev_x; arc.p1.y = prev_y;
                arc.p2.x = px;     arc.p2.y = py;
                lv_draw_line(layer, &arc);
            }
            prev_x = px; prev_y = py;
        }

        if (!n->hidden && n->ssid[0]) {
            lv_draw_label_dsc_t lab;
            lv_draw_label_dsc_init(&lab);
            lab.text = n->ssid;
            lab.font = &aether_font_16;
            lab.color = lv_color_hex(series_color(i));
            lab.align = LV_TEXT_ALIGN_CENTER;
            /* Stagger by series so a stack of routers on one channel does not
             * print every name on top of the others. Real air does this; the
             * tidy synthetic room never did. */
            int32_t lift = 20 + (int32_t)(i % 3) * 17;
            lv_area_t la = { XOF(centre) - 70, peak_y - lift, XOF(centre) + 70, peak_y - lift + 18 };
            lv_draw_label(layer, &lab, &la);
        }
    }
    #undef YOF
    #undef XOF
}

static void view_channels(lv_obj_t *parent)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);

    lv_obj_t *cv = plain(parent);
    lv_obj_set_width(cv, LV_PCT(100));
    lv_obj_set_height(cv, wide ? 300 : 380);
    lv_obj_add_event_cb(cv, draw_channels, LV_EVENT_DRAW_MAIN, NULL);

    footnote(parent, T(T_WIDTH_NOTE));
    footnote(parent, T(T_NO_5G));
}

/* ------------------------------------------------------- view: time graph */

static void draw_time(lv_event_t *ev)
{
    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    const int32_t x0 = a.x1 + 34, x1 = a.x2 - 8;
    const int32_t y0 = a.y1 + 10, y1 = a.y2 - 22;
    const int32_t w = x1 - x0, h = y1 - y0;
    if (w < 40 || h < 40) return;

    const int top = -30, bot = -95;
    #define YOF(dbm) (y1 - (int32_t)(((float)((dbm) - bot) / (float)(top - bot)) * (float)h))

    lv_draw_line_dsc_t grid;
    lv_draw_line_dsc_init(&grid);
    grid.color = lv_color_hex(0x21262d);
    grid.width = 1;
    for (int d = -40; d >= -90; d -= 10) {
        grid.p1.x = (float)x0; grid.p1.y = (float)YOF(d);
        grid.p2.x = (float)x1; grid.p2.y = (float)YOF(d);
        lv_draw_line(layer, &grid);

        lv_draw_label_dsc_t lab;
        lv_draw_label_dsc_init(&lab);
        static char tmp[8];
        snprintf(tmp, sizeof tmp, "%d", d);
        lab.text = tmp;
        lab.font = &aether_font_16;
        lab.color = lv_color_hex(0x6b7480);
        lv_area_t la = { a.x1, YOF(d) - 10, a.x1 + 30, YOF(d) + 8 };
        lv_draw_label(layer, &lab, &la);
    }

    const scan_net_table_t *t = svc_scan_networks();
    int8_t hist[SCAN_HIST_LEN];
    for (size_t i = 0; i < t->n; i++) {
        size_t n = scan_net_history(&t->e[i], hist, SCAN_HIST_LEN);
        if (n < 2) continue;

        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_hex(series_color(i));
        line.width = 2;
        line.round_start = line.round_end = 1;

        for (size_t s = 1; s < n; s++) {
            line.p1.x = (float)(x0 + (int32_t)((float)(s - 1) / (float)(n - 1) * (float)w));
            line.p1.y = (float)YOF(hist[s - 1]);
            line.p2.x = (float)(x0 + (int32_t)((float)s / (float)(n - 1) * (float)w));
            line.p2.y = (float)YOF(hist[s]);
            lv_draw_line(layer, &line);
        }
    }
    #undef YOF
}

static void view_time(lv_obj_t *parent)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);

    lv_obj_t *cv = plain(parent);
    lv_obj_set_width(cv, LV_PCT(100));
    lv_obj_set_height(cv, wide ? 280 : 340);
    lv_obj_add_event_cb(cv, draw_time, LV_EVENT_DRAW_MAIN, NULL);

    lv_obj_t *axis = plain(parent);
    lv_obj_set_width(axis, LV_PCT(100));
    lv_obj_set_height(axis, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(axis, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(axis, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(axis, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    small_label(axis, T(T_WINDOW), 0x6b7480);
    small_label(axis, T(T_NOW), 0x6b7480);

    /* The legend is what makes two graphs one dataset: same colour, same AP. */
    const scan_net_table_t *t = svc_scan_networks();
    lv_obj_t *legend = plain(parent);
    lv_obj_set_width(legend, LV_PCT(100));
    lv_obj_set_height(legend, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(legend, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(legend, LV_FLEX_FLOW_ROW_WRAP);
    for (size_t i = 0; i < t->n; i++) {
        lv_obj_t *chip = small_label(legend,
            t->e[i].hidden ? T(T_HIDDEN) : t->e[i].ssid, series_color(i));
        lv_obj_set_style_pad_hor(chip, 6, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(chip, 3, LV_PART_MAIN);
    }
}

/* ------------------------------------------------------- view: rating */

static void view_rating(lv_obj_t *parent)
{
    const scan_net_table_t *t = svc_scan_networks();

    /* scan_metrics wants only what the crowding maths needs. */
    scan_ap_t aps[SCAN_NET_MAX];
    size_t n = 0;
    for (size_t i = 0; i < t->n && n < SCAN_NET_MAX; i++) {
        aps[n].channel  = (int8_t)t->e[i].channel;
        aps[n].rssi     = (int8_t)t->e[i].rssi.value;
        aps[n].sec      = t->e[i].sec;
        n++;
    }

    int rank[13];
    /* Europe: channels 12 and 13 are legal here. A regulatory question the app
     * answers, not scan_metrics. */
    size_t ranked = scan_channel_rank(aps, n, true, rank, 13);

    char buf[96];
    snprintf(buf, sizeof buf, "%s: %d, %d, %d", T(T_BEST),
             ranked > 0 ? rank[0] : 0, ranked > 1 ? rank[1] : 0,
             ranked > 2 ? rank[2] : 0);
    lv_obj_t *best = lv_obj_create(parent);
    lv_obj_set_width(best, LV_PCT(100));
    lv_obj_set_height(best, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(best, lv_color_hex(0x12261a), LV_PART_MAIN);
    lv_obj_set_style_border_width(best, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(best, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(best, 12, LV_PART_MAIN);
    lv_obj_remove_flag(best, LV_OBJ_FLAG_SCROLLABLE);
    small_label(best, buf, 0x3fb950);

    /* Header row. */
    lv_obj_t *hdr = plain(parent);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(hdr, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_top(hdr, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    small_label(hdr, T(T_CHANNEL), 0x8a949e);
    small_label(hdr, T(T_LOAD), 0x8a949e);

    /* The bar is RELATIVE to this scan, not absolute dBm — and that is not a
     * cosmetic choice. One loud HT40 access point raises the floor across nine
     * channels at once, so on an absolute scale every channel in a normal flat
     * lands between 78 % and 88 % and the bar says nothing at all. Normalising
     * between the quietest and busiest channel present is what makes the
     * difference legible. The dBm is printed beside it so the absolute level is
     * not lost. */
    float lo = 0.0f, hi = -200.0f;
    for (size_t r = 0; r < ranked; r++) {
        float d = scan_channel_noise_dbm(aps, n, rank[r]);
        if (r == 0 || d < lo) lo = d;
        if (d > hi) hi = d;
    }
    float span = hi - lo;
    if (span < 1.0f) span = 1.0f;      /* every channel equal: all bars minimal */

    for (size_t r = 0; r < ranked; r++) {
        int ch = rank[r];
        float noise = scan_channel_noise_dbm(aps, n, ch);

        int pct = (int)(((noise - lo) / span) * 94.0f) + 6;
        if (pct < 6) pct = 6;
        if (pct > 100) pct = 100;

        uint32_t col = pct < 30 ? 0x3fb950 : pct < 55 ? 0x8bc34a
                     : pct < 80 ? 0xf0b849 : 0xe5484d;

        lv_obj_t *row = plain(parent);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 7, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        snprintf(buf, sizeof buf, "%2d", ch);
        lv_obj_t *cl = small_label(row, buf, 0xffffff);
        lv_obj_set_width(cl, 34);

        lv_obj_t *track = lv_obj_create(row);
        lv_obj_set_height(track, 14);
        lv_obj_set_flex_grow(track, 1);
        lv_obj_set_style_bg_color(track, lv_color_hex(0x232a34), LV_PART_MAIN);
        lv_obj_set_style_border_width(track, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(track, 4, LV_PART_MAIN);
        lv_obj_set_style_pad_all(track, 0, LV_PART_MAIN);
        lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *fill = lv_obj_create(track);
        lv_obj_set_size(fill, LV_PCT(pct), LV_PCT(100));
        lv_obj_align(fill, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_set_style_bg_color(fill, lv_color_hex(col), LV_PART_MAIN);
        lv_obj_set_style_border_width(fill, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(fill, 4, LV_PART_MAIN);
        lv_obj_remove_flag(fill, LV_OBJ_FLAG_SCROLLABLE);

        /* How many APs actually sit on this channel, which is the number a
         * plain counter would have shown — and which is deliberately NOT what
         * the bar is measuring. */
        int here = 0;
        for (size_t i = 0; i < n; i++) if (aps[i].channel == ch) here++;
        snprintf(buf, sizeof buf, "%d dBm · %d", (int)(noise - 0.5f), here);
        lv_obj_t *cnt = right_label(row, buf, 0x6b7480);
        lv_obj_set_width(cnt, 104);
        lv_obj_set_style_pad_left(cnt, 8, LV_PART_MAIN);
    }
}

/* ----------------------------------------------------------------- tabs */

static void tab_clicked(lv_event_t *ev)
{
    view_t v = (view_t)(intptr_t)lv_event_get_user_data(ev);
    if (v == s_view) return;
    s_view = v;
    os_haptic_tick();
    build_body();
}

static void style_tabs(void)
{
    for (int i = 0; i < VIEW_COUNT; i++) {
        if (!s_tabs[i]) continue;
        lv_obj_t *l = lv_obj_get_child(s_tabs[i], 0);
        lv_obj_set_style_text_color(l,
            lv_color_hex(i == (int)s_view ? 0x4c8dff : 0x6b7480), LV_PART_MAIN);
        lv_obj_set_style_border_side(s_tabs[i], LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_tabs[i], i == (int)s_view ? 3 : 0, LV_PART_MAIN);
        lv_obj_set_style_border_color(s_tabs[i], lv_color_hex(0x4c8dff), LV_PART_MAIN);
    }
}

static void build_body(void)
{
    if (!s_body) return;
    /* The AP list is long enough to scroll and is rebuilt on every tick, so
     * without this the view snapped back to the top every two seconds — the
     * same complaint app_ble's list earned. The graphs redraw from a canvas
     * callback and are unaffected. */
    int32_t keep = lv_obj_get_scroll_y(s_body);
    lv_obj_clean(s_body);
    style_tabs();

    switch (s_view) {
    case VIEW_CHAN: view_channels(s_body); break;
    case VIEW_TIME: view_time(s_body);     break;
    case VIEW_RATE: view_rating(s_body);   break;
    case VIEW_LIST:
    default:        view_list(s_body);     break;
    }
    if (keep > 0) {
        lv_obj_update_layout(s_body);
        lv_obj_scroll_to_y(s_body, keep, LV_ANIM_OFF);
    }
}

static void refresh(void)
{
    svc_scan_poll(lv_tick_get());
    svc_scan_sort_networks(SCAN_SORT_SIGNAL);
    if (s_count) {
        char buf[48];
        snprintf(buf, sizeof buf, T(T_COUNT_FMT), (int)svc_scan_networks()->n);
        lv_label_set_text(s_count, buf);
    }
    if (s_band) {
        uint32_t other = svc_scan_other_band();
        char buf[80];
        if (other) {
            char tail[48];
            snprintf(tail, sizeof tail, T(T_OTHERBAND), (unsigned long)other);
            snprintf(buf, sizeof buf, "%s · %s", T(T_BAND), tail);
        } else {
            snprintf(buf, sizeof buf, "%s", T(T_BAND));
        }
        lv_label_set_text(s_band, buf);
    }
    build_body();
}

static void tick_cb(lv_timer_t *t) { LV_UNUSED(t); refresh(); }

/* ---------------------------------------------------------------- build */

static void build_face(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);

    lv_obj_t *bar = plain(root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_EVENLY,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    static const int TAB_STR[VIEW_COUNT] = { T_TAB_LIST, T_TAB_CHAN, T_TAB_TIME, T_TAB_RATE };
    for (int i = 0; i < VIEW_COUNT; i++) {
        lv_obj_t *b = lv_button_create(bar);
        lv_obj_set_height(b, 40);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(b, 2, LV_PART_MAIN);
        lv_obj_add_event_cb(b, tab_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, T(TAB_STR[i]));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_center(l);
        s_tabs[i] = b;
    }

    lv_obj_t *sub = plain(root);
    lv_obj_set_width(sub, LV_PCT(100));
    lv_obj_set_height(sub, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(sub, lv_color_hex(0x12161c), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sub, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(sub, 7, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(sub, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(sub, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sub, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_count = small_label(sub, "", 0x8a949e);
    /* The band is stated, not implied — and so is what was left out of it. */
    s_band = small_label(sub, T(T_BAND), 0x8a949e);

    s_body = lv_obj_create(root);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_body, 8, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);

    /* refresh(), not build_body(): the tables are empty until something polls
     * them, so building straight away opened the app on "nothing on the air"
     * and left it there until the two-second timer came round. */
    refresh();
}

static void on_resize(lv_event_t *ev)
{
    LV_UNUSED(ev);
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_root) return;
    s_was_wide = wide;
    lv_obj_clean(s_root);
    s_body = NULL; s_count = NULL; s_band = NULL;
    memset(s_tabs, 0, sizeof s_tabs);
    build_face(s_root);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_was_wide = lv_display_get_horizontal_resolution(NULL) >
                 lv_display_get_vertical_resolution(NULL);
    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);

    if (s_tick) lv_timer_delete(s_tick);
    /* Two seconds: the graphs are the point, and redrawing thirteen parabolas
     * every second buys nothing a scan sweep can actually deliver. */
    s_tick = lv_timer_create(tick_cb, 2000, NULL);
}

static void on_destroy(void)
{
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    s_root = NULL; s_body = NULL; s_count = NULL; s_band = NULL;
    memset(s_tabs, 0, sizeof s_tabs);
}

static void on_resume(void) { refresh(); }

static const os_app_t WIFI_APP = {
    .id         = "wifi",
    .name       = wifi_name,
    .icon       = AETHER_SYM_WIFI,
    .color      = 0x30d158,
    /* Either C6 mode lists networks: promiscuous capture in sniffer mode,
     * a station scan in hosted mode. */
    .needs_radio = OS_RADIO_RID | OS_RADIO_WIFI,
    .on_create  = on_create,
    .on_destroy = on_destroy,
    .on_resume  = on_resume,
};

void app_wifi_register(void) { os_app_register(&WIFI_APP); }
