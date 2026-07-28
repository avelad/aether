/*
 * app_ble — what is transmitting around you, without transmitting back.
 *
 * PHASE5-ANALYSIS §11.10 fixes the scope: everything here listens. Passive
 * scanning, identification from the advertisement, sorting, filters. The GATT
 * screens are deliberately absent — they transmit, they stop Remote ID hearing
 * anything, and the link has no request/response class yet.
 *
 * Every value on screen is labelled with where it came from, because the whole
 * analysis turned on that distinction: an advertisement NAMES a service without
 * yielding a byte of it.
 */
#include "app_ble.h"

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
    T_NAME, T_COUNT_FMT, T_PASSIVE, T_ACTIVE, T_EMPTY, T_EMPTY_HINT,
    T_SORT, T_BY_SIGNAL, T_BY_NAME, T_BY_SEEN, T_CANCEL,
    T_NOSOURCE, T_DETAIL, T_IDENT, T_SIGNAL, T_DISTANCE, T_APPROX,
    T_ADDRESS, T_ADDR_OPAQUE, T_ADDR_PUBLIC, T_ADDR_STATIC, T_ADDR_RESOLVABLE, T_ADDR_NONRESOLV,
    T_CONNECTABLE, T_YES, T_NO, T_SIGHTINGS, T_LAST_SEEN, T_FIRST_SEEN,
    T_UNNAMED, T_SECONDS_AGO, T_TX_REF, T_TX_GUESS, T_NO_GATT,
    T_STR_COUNT,
};

static const char *const STR[OS_LANG_COUNT][T_STR_COUNT] = {
    [OS_LANG_EN] = {
        "Bluetooth", "%d devices", "passive", "active", "Nothing yet",
        "Battery-powered sensors advertise every few seconds. Give it time.",
        "Sort by", "Signal strength", "Name", "Last seen", "Cancel",
        "No source — start sim/bridge to use this Mac's radios",
        "Detail", "Identification", "Signal", "Distance", "estimate only",
        "Address", "host identifier, not an address", "public", "random static", "random resolvable", "random non-resolvable",
        "Connectable", "yes", "no", "Sightings", "Last seen", "First seen",
        "unnamed", "%lu s ago", "reference power", "assumed",
        "Reading its model or firmware would need a connection.",
    },
    [OS_LANG_ES] = {
        "Bluetooth", "%d aparatos", "pasivo", "activo", "Nada todavía",
        "Los sensores de pila se anuncian cada varios segundos. Dale tiempo.",
        "Ordenar por", "Intensidad de señal", "Nombre", "Último avistamiento", "Cancelar",
        "Sin fuente — arranca sim/bridge para usar las radios de este Mac",
        "Detalle", "Identificación", "Señal", "Distancia", "solo estimación",
        "Dirección", "identificador del anfitrión, no una dirección", "pública", "aleatoria estática", "aleatoria resoluble", "aleatoria no resoluble",
        "Conectable", "sí", "no", "Avistamientos", "Visto por última vez", "Visto por primera vez",
        "sin nombre", "hace %lu s", "potencia de referencia", "supuesta",
        "Leer su modelo o firmware exigiría conectarse.",
    },
    [OS_LANG_FR] = {
        "Bluetooth", "%d appareils", "passif", "actif", "Rien pour l'instant",
        "Les capteurs sur pile s'annoncent toutes les quelques secondes. Patientez.",
        "Trier par", "Intensité du signal", "Nom", "Vu en dernier", "Annuler",
        "Aucune source — lancez sim/bridge pour utiliser les radios de ce Mac",
        "Détail", "Identification", "Signal", "Distance", "estimation seulement",
        "Adresse", "identifiant de l'hôte, pas une adresse", "publique", "aléatoire statique", "aléatoire résoluble", "aléatoire non résoluble",
        "Connectable", "oui", "non", "Observations", "Vu en dernier", "Vu en premier",
        "sans nom", "il y a %lu s", "puissance de référence", "supposée",
        "Lire son modèle ou son micrologiciel exigerait une connexion.",
    },
    [OS_LANG_DE] = {
        "Bluetooth", "%d Geräte", "passiv", "aktiv", "Noch nichts",
        "Batteriesensoren senden nur alle paar Sekunden. Etwas Geduld.",
        "Sortieren nach", "Signalstärke", "Name", "Zuletzt gesehen", "Abbrechen",
        "Keine Quelle — sim/bridge starten, um die Funkmodule dieses Macs zu nutzen",
        "Details", "Erkennung", "Signal", "Entfernung", "nur geschätzt",
        "Adresse", "Host-Kennung, keine Adresse", "öffentlich", "zufällig statisch", "zufällig auflösbar", "zufällig nicht auflösbar",
        "Verbindbar", "ja", "nein", "Sichtungen", "Zuletzt gesehen", "Zuerst gesehen",
        "ohne Namen", "vor %lu s", "Referenzleistung", "angenommen",
        "Modell oder Firmware zu lesen erfordert eine Verbindung.",
    },
    [OS_LANG_IT] = {
        "Bluetooth", "%d dispositivi", "passivo", "attivo", "Ancora nulla",
        "I sensori a batteria si annunciano ogni pochi secondi. Dai tempo.",
        "Ordina per", "Intensità del segnale", "Nome", "Visto l'ultima volta", "Annulla",
        "Nessuna sorgente — avvia sim/bridge per usare le radio di questo Mac",
        "Dettaglio", "Identificazione", "Segnale", "Distanza", "solo stima",
        "Indirizzo", "identificatore dell'host, non un indirizzo", "pubblico", "casuale statico", "casuale risolvibile", "casuale non risolvibile",
        "Connettibile", "sì", "no", "Avvistamenti", "Visto l'ultima volta", "Visto la prima volta",
        "senza nome", "%lu s fa", "potenza di riferimento", "presunta",
        "Leggere modello o firmware richiederebbe una connessione.",
    },
    [OS_LANG_PT] = {
        "Bluetooth", "%d aparelhos", "passivo", "ativo", "Ainda nada",
        "Os sensores a pilha anunciam-se de poucos em poucos segundos. Dê tempo.",
        "Ordenar por", "Intensidade do sinal", "Nome", "Visto pela última vez", "Cancelar",
        "Sem fonte — inicia sim/bridge para usar os rádios deste Mac",
        "Detalhe", "Identificação", "Sinal", "Distância", "apenas estimativa",
        "Endereço", "identificador do anfitrião, não um endereço", "público", "aleatório estático", "aleatório resolúvel", "aleatório não resolúvel",
        "Conectável", "sim", "não", "Avistamentos", "Visto pela última vez", "Visto pela primeira vez",
        "sem nome", "há %lu s", "potência de referência", "assumida",
        "Ler o modelo ou o firmware exigiria uma ligação.",
    },
};

static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *ble_name(void) { return T(T_NAME); }

/* ----------------------------------------------------------------- state */

static lv_obj_t  *s_root;
static lv_obj_t  *s_list;
static lv_obj_t  *s_count;
static lv_obj_t  *s_nosrc;
static lv_obj_t  *s_sheet;          /* sort sheet, lives on the top layer */
static lv_timer_t *s_tick;
static scan_sort_t s_sort = SCAN_SORT_SIGNAL;
static bool       s_was_wide;

/* The device the detail view is showing. An index would be wrong: the table is
 * re-sorted and aged under the detail view, so the row moves. The address is
 * the identity. */
static uint8_t    s_detail_addr[6];

static void build_list(lv_obj_t *parent);

/* ----------------------------------------------------------- formatting */

static const char *addr_type_str(uint8_t t)
{
    switch (t) {
    case SCAN_ADDR_RANDOM_STATIC:         return T(T_ADDR_STATIC);
    case SCAN_ADDR_RANDOM_RESOLVABLE:     return T(T_ADDR_RESOLVABLE);
    case SCAN_ADDR_RANDOM_NONRESOLVABLE:  return T(T_ADDR_NONRESOLV);
    case SCAN_ADDR_OPAQUE:                return T(T_ADDR_OPAQUE);
    case SCAN_ADDR_PUBLIC:
    default:                              return T(T_ADDR_PUBLIC);
    }
}

static void fmt_addr(char *out, size_t cap, const uint8_t a[6])
{
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
}

/* The decimal separator follows the language, as everywhere else in this OS. */
static char dec_sep(void) { return os_i18n_lang() == OS_LANG_EN ? '.' : ','; }

static void fmt_distance(char *out, size_t cap, const scan_dev_t *d)
{
    int tx = d->has_tx_ref ? d->tx_ref : -59;
    float m = scan_distance_m((int)d->rssi.value, tx, SCAN_PLE_INDOOR);
    if (m < 10.0f) {
        int whole = (int)m, frac = (int)((m - (float)whole) * 10.0f + 0.5f);
        if (frac > 9) { whole++; frac = 0; }
        snprintf(out, cap, "%d%c%d m", whole, dec_sep(), frac);
    } else {
        snprintf(out, cap, "%d m", (int)(m + 0.5f));
    }
}

/* A colour for signal strength, so the list reads at a glance rather than
 * needing every number parsed. */
static uint32_t rssi_color(float rssi)
{
    if (rssi > -55.0f) return 0x3fb950;
    if (rssi > -75.0f) return 0xe6edf3;
    return 0x8a949e;
}

/* ------------------------------------------------------------- detail */

static lv_obj_t *kv_row(lv_obj_t *parent, const char *k, const char *v, uint32_t color)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *kl = lv_label_create(row);
    lv_label_set_text(kl, k);
    lv_obj_set_style_text_color(kl, lv_color_hex(0x8a949e), LV_PART_MAIN);

    lv_obj_t *vl = lv_label_create(row);
    lv_label_set_text(vl, v);
    lv_obj_set_style_text_color(vl, lv_color_hex(color), LV_PART_MAIN);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(vl, 1);
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    return row;
}

static lv_obj_t *group(lv_obj_t *parent, const char *title)
{
    if (title) {
        lv_obj_t *h = lv_label_create(parent);
        lv_label_set_text(h, title);
        lv_obj_set_style_text_color(h, lv_color_hex(0x6b7480), LV_PART_MAIN);
        lv_obj_set_style_pad_left(h, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_top(h, 10, LV_PART_MAIN);
    }
    lv_obj_t *g = lv_obj_create(parent);
    lv_obj_set_width(g, LV_PCT(100));
    lv_obj_set_height(g, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(g, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(g, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(g, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(g, 4, LV_PART_MAIN);
    lv_obj_remove_flag(g, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_COLUMN);
    return g;
}

static void note(lv_obj_t *parent, const char *text, uint32_t bg, uint32_t fg)
{
    lv_obj_t *n = lv_obj_create(parent);
    lv_obj_set_width(n, LV_PCT(100));
    lv_obj_set_height(n, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(n, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_border_width(n, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(n, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(n, 12, LV_PART_MAIN);
    lv_obj_remove_flag(n, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *l = lv_label_create(n);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
}

static void detail_create(lv_obj_t *root)
{
    /* Roots do not scroll unless asked, and this one is far taller than the
     * 392 px landscape leaves. APP-PATTERN §5. */
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);

    const scan_dev_table_t *t = svc_scan_devices();
    const scan_dev_t *d = NULL;
    for (size_t i = 0; i < t->n; i++)
        if (memcmp(t->e[i].addr, s_detail_addr, 6) == 0) { d = &t->e[i]; break; }

    if (!d) {
        /* It aged out while the detail view was open. Say so rather than
         * showing a frozen copy of what it used to be. */
        note(root, T(T_EMPTY), 0x1c2128, 0x8a949e);
        return;
    }

    char buf[96], addr[24];
    fmt_addr(addr, sizeof addr, d->addr);

    lv_obj_t *title = lv_label_create(root);
    lv_label_set_text(title, d->has_name ? d->name : addr);
    lv_obj_set_style_text_font(title, &aether_display_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title, LV_PCT(100));

    lv_obj_t *sub = lv_label_create(root);
    snprintf(buf, sizeof buf, "%s · %s", addr, addr_type_str(d->addr_type));
    lv_label_set_text(sub, buf);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x6b7480), LV_PART_MAIN);

    /* --- identification: everything here came from the advertisement --- */
    lv_obj_t *g = group(root, T(T_IDENT));
    kv_row(g, T(T_IDENT), ble_kind_name(d->kind), 0xe6edf3);
    kv_row(g, T(T_CONNECTABLE), d->connectable ? T(T_YES) : T(T_NO),
           d->connectable ? 0x3fb950 : 0x6b7480);
    kv_row(g, T(T_ADDRESS), addr_type_str(d->addr_type), 0xe6edf3);

    /* --- signal --- */
    g = group(root, T(T_SIGNAL));
    snprintf(buf, sizeof buf, "%d dBm", (int)(d->rssi.value - 0.5f));
    kv_row(g, T(T_SIGNAL), buf, rssi_color(d->rssi.value));
    fmt_distance(buf, sizeof buf, d);
    kv_row(g, T(T_DISTANCE), buf, 0xe6edf3);
    kv_row(g, T(T_TX_REF),
           d->has_tx_ref ? "beacon" : T(T_TX_GUESS),
           d->has_tx_ref ? 0x3fb950 : 0xf0b849);

    /* --- sightings --- */
    g = group(root, NULL);
    snprintf(buf, sizeof buf, "%lu", (unsigned long)d->sightings);
    kv_row(g, T(T_SIGHTINGS), buf, 0xe6edf3);

    note(root, T(T_APPROX), 0x2b2412, 0xd9c18a);
    note(root, T(T_NO_GATT), 0x1c2128, 0x8a949e);
}

static const os_view_t DETAIL_VIEW = {
    .title = NULL,          /* set at push time, already localized */
    .on_create = detail_create,
};

static void row_clicked(lv_event_t *ev)
{
    const uint8_t *addr = lv_event_get_user_data(ev);
    memcpy(s_detail_addr, addr, 6);
    os_haptic_tick();
    os_view_t v = DETAIL_VIEW;
    v.title = T(T_DETAIL);
    os_view_push(&v);
}

/* ------------------------------------------------------------- sort sheet */

static void sheet_close(void)
{
    if (s_sheet) { lv_obj_delete(s_sheet); s_sheet = NULL; }
}

static void sheet_pick(lv_event_t *ev)
{
    s_sort = (scan_sort_t)(intptr_t)lv_event_get_user_data(ev);
    sheet_close();
    os_haptic_tick();
    if (s_list) { lv_obj_clean(s_list); build_list(s_list); }
}

static void sheet_item(lv_obj_t *parent, const char *text, scan_sort_t how, bool sel)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, 52);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(b, lv_color_hex(0x262d37), LV_PART_MAIN);
    lv_obj_add_event_cb(b, sheet_pick, LV_EVENT_CLICKED, (void *)(intptr_t)how);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(sel ? 0xffffff : 0x4c8dff), LV_PART_MAIN);
    lv_obj_center(l);
}

static void sheet_cancel(lv_event_t *ev)
{
    LV_UNUSED(ev);
    sheet_close();
}

static void sort_open(lv_event_t *ev)
{
    LV_UNUSED(ev);
    if (s_sheet) return;

    s_sheet = lv_obj_create(lv_layer_top());
    /* The layer-top trap, APP-PATTERN §3: nothing parented here inherits the
     * theme font, so "Último avistamiento" would come out as boxes. */
    lv_obj_set_style_text_font(s_sheet, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_size(s_sheet, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_sheet, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_sheet, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_sheet, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_sheet, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_sheet, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_sheet, sheet_cancel, LV_EVENT_CLICKED, NULL);

    lv_obj_t *card = lv_obj_create(s_sheet);
    lv_obj_set_width(card, LV_PCT(92));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, -12);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1c2128), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 0, LV_PART_MAIN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, T(T_SORT));
    lv_obj_set_style_text_color(h, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_pad_all(h, 12, LV_PART_MAIN);
    lv_obj_set_style_align(h, LV_ALIGN_CENTER, LV_PART_MAIN);

    sheet_item(card, T(T_BY_SIGNAL), SCAN_SORT_SIGNAL,    s_sort == SCAN_SORT_SIGNAL);
    sheet_item(card, T(T_BY_NAME),   SCAN_SORT_NAME,      s_sort == SCAN_SORT_NAME);
    sheet_item(card, T(T_BY_SEEN),   SCAN_SORT_LAST_SEEN, s_sort == SCAN_SORT_LAST_SEEN);

    lv_obj_t *c = lv_button_create(card);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, 52);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(c, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(c, sheet_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(c);
    lv_label_set_text(cl, T(T_CANCEL));
    lv_obj_set_style_text_color(cl, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_center(cl);
}

/* ---------------------------------------------------------------- list */

/* Addresses are stored per row so the click handler identifies the device by
 * address rather than by list index, which the next sort invalidates. */
static uint8_t s_row_addr[SCAN_DEV_MAX][6];

static void build_list(lv_obj_t *parent)
{
    const scan_dev_table_t *t = svc_scan_devices();

    if (t->n == 0) {
        lv_obj_t *box = lv_obj_create(parent);
        lv_obj_set_width(box, LV_PCT(100));
        lv_obj_set_height(box, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(box, 24, LV_PART_MAIN);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);

        lv_obj_t *a = lv_label_create(box);
        lv_label_set_text(a, T(T_EMPTY));
        lv_obj_set_style_text_color(a, lv_color_hex(0x8a949e), LV_PART_MAIN);
        lv_obj_t *b = lv_label_create(box);
        lv_label_set_text(b, T(T_EMPTY_HINT));
        lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_style_text_color(b, lv_color_hex(0x6b7480), LV_PART_MAIN);
        lv_obj_set_style_pad_top(b, 10, LV_PART_MAIN);
        return;
    }

    for (size_t i = 0; i < t->n && i < SCAN_DEV_MAX; i++) {
        const scan_dev_t *d = &t->e[i];
        memcpy(s_row_addr[i], d->addr, 6);

        lv_obj_t *row = lv_obj_create(parent);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x1b2028), LV_PART_MAIN);
        lv_obj_set_style_radius(row, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        /* START on the cross axis, not CENTER. The two columns have different
         * heights — a row with an identification tag is two lines on the left
         * and two on the right, a row without one is one and two — and
         * centering each independently put the name of every unidentified
         * device BELOW its own signal reading. */
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                              LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, s_row_addr[i]);

        lv_obj_t *left = lv_obj_create(row);
        lv_obj_set_height(left, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(left, 1);
        lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(left, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(left, 0, LV_PART_MAIN);
        lv_obj_remove_flag(left, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);

        char addr[24];
        fmt_addr(addr, sizeof addr, d->addr);
        lv_obj_t *nm = lv_label_create(left);
        lv_label_set_text(nm, d->has_name ? d->name : addr);
        lv_obj_set_style_text_color(nm, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_set_width(nm, LV_PCT(100));

        if (d->kind != BLE_KIND_UNKNOWN) {
            lv_obj_t *tag = lv_label_create(left);
            lv_label_set_text(tag, ble_kind_name(d->kind));
            lv_obj_set_style_text_color(tag, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
            lv_obj_set_style_pad_top(tag, 3, LV_PART_MAIN);
        }

        lv_obj_t *right = lv_obj_create(row);
        lv_obj_set_size(right, 108, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
        lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_flex_cross_place(right, LV_FLEX_ALIGN_END, LV_PART_MAIN);

        char buf[32];
        snprintf(buf, sizeof buf, "%d dBm", (int)(d->rssi.value - 0.5f));
        lv_obj_t *db = lv_label_create(right);
        lv_label_set_text(db, buf);
        lv_obj_set_style_text_color(db, lv_color_hex(rssi_color(d->rssi.value)), LV_PART_MAIN);

        fmt_distance(buf, sizeof buf, d);
        lv_obj_t *ds = lv_label_create(right);
        lv_label_set_text(ds, buf);
        lv_obj_set_style_text_color(ds, lv_color_hex(0x6b7480), LV_PART_MAIN);
        lv_obj_set_style_pad_top(ds, 3, LV_PART_MAIN);
    }
}

static void refresh(void)
{
    if (!s_list) return;
    svc_scan_poll(lv_tick_get());
    svc_scan_sort_devices(s_sort);

    char buf[48];
    snprintf(buf, sizeof buf, T(T_COUNT_FMT), (int)svc_scan_devices()->n);
    if (s_count) {
        char line[80];
        snprintf(line, sizeof line, "%s · %s", buf,
                 svc_scan_active() ? T(T_ACTIVE) : T(T_PASSIVE));
        lv_label_set_text(s_count, line);
    }

    if (s_nosrc) {
        if (svc_scan_source() == SCAN_SOURCE_NONE) lv_obj_remove_flag(s_nosrc, LV_OBJ_FLAG_HIDDEN);
        else                                       lv_obj_add_flag(s_nosrc, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_clean(s_list);
    build_list(s_list);
}

static void tick_cb(lv_timer_t *t) { LV_UNUSED(t); refresh(); }

/* ---------------------------------------------------------------- build */

static void build_face(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);

    /* Built always, shown only when nothing is feeding the tables — refresh()
     * decides. Deciding here instead meant asking before the first poll had
     * run, so the banner claimed there was no source while the list underneath
     * it filled with devices. */
    {
        lv_obj_t *warn = lv_obj_create(root);
        s_nosrc = warn;
        lv_obj_set_width(warn, LV_PCT(100));
        lv_obj_set_height(warn, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(warn, lv_color_hex(0x2b2412), LV_PART_MAIN);
        lv_obj_set_style_border_width(warn, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(warn, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(warn, 8, LV_PART_MAIN);
        lv_obj_remove_flag(warn, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *wl = lv_label_create(warn);
        lv_label_set_text(wl, T(T_NOSOURCE));
        lv_label_set_long_mode(wl, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(wl, LV_PCT(100));
        lv_obj_set_style_text_color(wl, lv_color_hex(0xf0b849), LV_PART_MAIN);
        lv_obj_add_flag(warn, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x12161c), LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(bar, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(bar, 12, LV_PART_MAIN);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_count = lv_label_create(bar);
    lv_label_set_text(s_count, "");
    lv_obj_set_style_text_color(s_count, lv_color_hex(0x8a949e), LV_PART_MAIN);

    lv_obj_t *sb = lv_button_create(bar);
    lv_obj_set_height(sb, 32);
    lv_obj_set_style_bg_opa(sb, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(sb, 6, LV_PART_MAIN);
    lv_obj_add_event_cb(sb, sort_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(sb);
    lv_label_set_text(sl, T(T_SORT));
    lv_obj_set_style_text_color(sl, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(sl);

    s_list = lv_obj_create(root);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);

    refresh();
}

static void on_resize(lv_event_t *ev)
{
    LV_UNUSED(ev);
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_root) return;
    s_was_wide = wide;
    sheet_close();
    lv_obj_clean(s_root);
    s_list = NULL; s_count = NULL; s_nosrc = NULL;
    build_face(s_root);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_was_wide = lv_display_get_horizontal_resolution(NULL) >
                 lv_display_get_vertical_resolution(NULL);
    svc_scan_start();
    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);

    if (s_tick) lv_timer_delete(s_tick);
    s_tick = lv_timer_create(tick_cb, 1000, NULL);
}

static void on_destroy(void)
{
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    sheet_close();          /* the top layer outlives the app root */
    svc_scan_stop();
    s_root = NULL; s_list = NULL; s_count = NULL; s_nosrc = NULL;
}

/* Coming back from the detail view: os_view_pop does not re-run on_create, so
 * the list would otherwise show whatever it held when the detail was pushed. */
static void on_resume(void) { refresh(); }

static const os_app_t BLE_APP = {
    .id         = "ble",
    .name       = ble_name,
    .icon       = AETHER_SYM_BLE,
    .color      = 0x4c8dff,
    .on_create  = on_create,
    .on_destroy = on_destroy,
    .on_resume  = on_resume,
};

void app_ble_register(void) { os_app_register(&BLE_APP); }
