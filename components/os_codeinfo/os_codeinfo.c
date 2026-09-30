#include "os_codeinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_maps.h"
#include "lvgl.h"
#include "os_clipboard.h"
#include "os_core.h"
#include "os_i18n.h"
#include "mesh_config.h"
#include "mesh_url.h"
#include "svc_mesh.h"
#include "svc_net.h"
#include "net_creds.h"
#include <time.h>
#include "os_notes_import.h"
#include "app_contacts.h"
#include "vcard.h"

typedef enum {
    K_WIFI, K_GEO, K_URL, K_TEL, K_SMS, K_CONTACT, K_EVENT, K_TEXT, K_MESH,
    K_UNKNOWN
} kind_t;

#define S(en, es, fr, de, it, pt) {[OS_LANG_EN]=en,[OS_LANG_ES]=es,[OS_LANG_FR]=fr,\
                                   [OS_LANG_DE]=de,[OS_LANG_IT]=it,[OS_LANG_PT]=pt}

static const char *const KIND[10][OS_LANG_COUNT] = {
    S("Wi-Fi network", "Red Wi-Fi", "Réseau Wi-Fi", "WLAN-Netz", "Rete Wi-Fi", "Rede Wi-Fi"),
    S("Location", "Ubicación", "Position", "Standort", "Posizione", "Localização"),
    S("Link", "Enlace", "Lien", "Link", "Collegamento", "Ligação"),
    S("Phone", "Teléfono", "Téléphone", "Telefon", "Telefono", "Telefone"),
    S("Message", "Mensaje", "Message", "Nachricht", "Messaggio", "Mensagem"),
    S("Contact", "Contacto", "Contact", "Kontakt", "Contatto", "Contacto"),
    S("Event", "Evento", "Événement", "Termin", "Evento", "Evento"),
    S("Text", "Texto", "Texte", "Text", "Testo", "Texto"),
    S("Meshtastic channel", "Canal Meshtastic", "Canal Meshtastic",
      "Meshtastic-Kanal", "Canale Meshtastic", "Canal Meshtastic"),
    S("Not recognised", "Sin reconocer", "Non reconnu", "Nicht erkannt",
      "Non riconosciuto", "Não reconhecido"),
};
static const char *const T_COPY[OS_LANG_COUNT] =
    S("Copy", "Copiar", "Copier", "Kopieren", "Copia", "Copiar");
static const char *const T_COPY_PASS[OS_LANG_COUNT] =
    S("Copy the password", "Copiar la contraseña", "Copier le mot de passe",
      "Passwort kopieren", "Copia la password", "Copiar a palavra-passe");
static const char *const T_SHOW_PASS[OS_LANG_COUNT] =
    S("Show the password", "Ver la contraseña", "Voir le mot de passe",
      "Passwort anzeigen", "Mostra la password", "Ver a palavra-passe");
static const char *const T_MAPS[OS_LANG_COUNT] =
    S("Open in Maps", "Ver en Mapas", "Ouvrir dans Cartes", "In Karten öffnen",
      "Apri in Mappe", "Abrir em Mapas");
static const char *const T_NOTE[OS_LANG_COUNT] =
    S("Save as a note", "Guardar como nota", "Enregistrer en note",
      "Als Notiz sichern", "Salva come nota", "Guardar como nota");
/* THIS USED TO BE A DISABLED BUTTON READING "not available yet", from before
 * there was a radio behind svc_net. There is one now. */
static const char *const T_JOIN[OS_LANG_COUNT] =
    S("Join this network", "Unirse a esta red", "Rejoindre ce réseau",
      "Diesem Netz beitreten", "Unisciti a questa rete", "Juntar-se a esta rede");
static const char *const T_JOIN_NOSSID[OS_LANG_COUNT] =
    S("This code names no network", "Este código no nombra ninguna red",
      "Ce code ne nomme aucun réseau", "Dieser Code nennt kein Netz",
      "Questo codice non nomina alcuna rete", "Este código não nomeia nenhuma rede");
static const char *const T_MESH_JOIN[OS_LANG_COUNT] =
    S("Join this channel", "Unirse a este canal", "Rejoindre ce canal",
      "Diesem Kanal beitreten", "Unisciti a questo canale", "Juntar-se a este canal");
static const char *const T_MESH_REPLACE[OS_LANG_COUNT] =
    S("Replaces every channel and the radio settings",
      "Sustituye todos los canales y los ajustes de radio",
      "Remplace tous les canaux et les réglages radio",
      "Ersetzt alle Kanäle und die Funkeinstellungen",
      "Sostituisce tutti i canali e le impostazioni radio",
      "Substitui todos os canais e as definições de rádio");
static const char *const T_MESH_ADD[OS_LANG_COUNT] =
    S("Adds channels; your radio settings stay",
      "Añade canales; tus ajustes de radio se quedan",
      "Ajoute des canaux ; vos réglages radio restent",
      "Fügt Kanäle hinzu; deine Funkeinstellungen bleiben",
      "Aggiunge canali; le tue impostazioni radio restano",
      "Adiciona canais; as tuas definições de rádio ficam");
static const char *const T_MESH_KEY[OS_LANG_COUNT] =
    S("This code carries the key. Whoever scans it can read the channel.",
      "Este código lleva la clave. Quien lo escanee puede leer el canal.",
      "Ce code contient la clé. Quiconque le scanne peut lire le canal.",
      "Dieser Code enthält den Schlüssel. Wer ihn scannt, liest den Kanal mit.",
      "Questo codice contiene la chiave. Chi lo scansiona può leggere il canale.",
      "Este código leva a chave. Quem o ler consegue ler o canal.");
static const char *const T_MESH_CHANS[OS_LANG_COUNT] =
    S("Channels", "Canales", "Canaux", "Kanäle", "Canali", "Canais");
static const char *const T_MESH_MODE[OS_LANG_COUNT] =
    S("What it does", "Qué hace", "Ce qu'il fait", "Was er tut",
      "Cosa fa", "O que faz");
static const char *const T_MESH_FREQ[OS_LANG_COUNT] =
    S("Explicit frequency", "Frecuencia explícita", "Fréquence explicite",
      "Explizite Frequenz", "Frequenza esplicita", "Frequência explícita");
static const char *const T_NO_BROWSER[OS_LANG_COUNT] =
    S("Open — there is no browser", "Abrir — no hay navegador",
      "Ouvrir — pas de navigateur", "Öffnen — kein Browser",
      "Apri — nessun browser", "Abrir — sem navegador");
static const char *const T_NO_PHONE[OS_LANG_COUNT] =
    S("Call — no telephony", "Llamar — sin telefonía", "Appeler — pas de téléphonie",
      "Anrufen — keine Telefonie", "Chiama — nessuna telefonia", "Ligar — sem telefonia");
/* It used to be off, reading "no address book", from before Contacts existed.
 * It opens Contacts' editor filled in; nothing is kept until Save there. */
static const char *const T_SAVE_CONTACT[OS_LANG_COUNT] =
    S("Save to Contacts", "Guardar en Contactos", "Enregistrer dans Contacts",
      "In Kontakten speichern", "Salva in Contatti", "Guardar em Contactos");
static const char *const T_NOTHING_RAN[OS_LANG_COUNT] =
    S("Nothing has been run. A code only describes something; what to do with it "
      "is yours to decide.",
      "Nada se ha ejecutado. Un código solo describe algo; lo que se haga con él "
      "lo decides tú.",
      "Rien n'a été exécuté. Un code décrit seulement quelque chose ; ce qu'on en "
      "fait, c'est vous qui le décidez.",
      "Es wurde nichts ausgeführt. Ein Code beschreibt nur etwas; was damit "
      "geschieht, entscheiden Sie.",
      "Non è stato eseguito nulla. Un codice descrive soltanto qualcosa; cosa "
      "farne lo decidi tu.",
      "Nada foi executado. Um código apenas descreve algo; o que fazer com ele "
      "decide você.");
static const char *const T_HOST[OS_LANG_COUNT] =
    S("SERVER", "SERVIDOR", "SERVEUR", "SERVER", "SERVER", "SERVIDOR");
static const char *const T_ADDR[OS_LANG_COUNT] =
    S("FULL ADDRESS", "DIRECCIÓN COMPLETA", "ADRESSE COMPLÈTE",
      "VOLLSTÄNDIGE ADRESSE", "INDIRIZZO COMPLETO", "ENDEREÇO COMPLETO");
static const char *const T_RAW[OS_LANG_COUNT] =
    S("RAW CONTENT", "CONTENIDO EN BRUTO", "CONTENU BRUT", "ROHINHALT",
      "CONTENUTO GREZZO", "CONTEÚDO EM BRUTO");
static const char *const T_NAME[OS_LANG_COUNT] =
    S("NAME", "NOMBRE", "NOM", "NAME", "NOME", "NOME");
static const char *const T_SECURITY[OS_LANG_COUNT] =
    S("SECURITY", "SEGURIDAD", "SÉCURITÉ", "SICHERHEIT", "SICUREZZA", "SEGURANÇA");
static const char *const T_PASSWORD[OS_LANG_COUNT] =
    S("PASSWORD", "CONTRASEÑA", "MOT DE PASSE", "PASSWORT", "PASSWORD", "PALAVRA-PASSE");
static const char *const T_LAT[OS_LANG_COUNT] =
    S("LATITUDE", "LATITUD", "LATITUDE", "BREITE", "LATITUDINE", "LATITUDE");
static const char *const T_LON[OS_LANG_COUNT] =
    S("LONGITUDE", "LONGITUD", "LONGITUDE", "LÄNGE", "LONGITUDINE", "LONGITUDE");
static const char *const T_NUMBER[OS_LANG_COUNT] =
    S("NUMBER", "NÚMERO", "NUMÉRO", "NUMMER", "NUMERO", "NÚMERO");
static const char *const T_EMAIL[OS_LANG_COUNT] =
    S("EMAIL", "EMAIL", "E-MAIL", "E-MAIL", "EMAIL", "EMAIL");
static const char *const T_ORG[OS_LANG_COUNT] =
    S("ORGANISATION", "ORGANIZACIÓN", "ORGANISATION", "ORGANISATION",
      "ORGANIZZAZIONE", "ORGANIZAÇÃO");

static const char *pick(const char *const t[])
{
    const char *s = t[os_i18n_lang()];
    return s ? s : t[OS_LANG_EN];
}

static char *s_payload;
static bool  s_pass_shown;

static bool starts(const char *s, const char *p)
{
    size_t n = strlen(p);
    return strncasecmp(s, p, n) == 0;
}

static kind_t classify(const char *p)
{
    if (!p || !*p) return K_UNKNOWN;
    if (starts(p, "WIFI:"))    return K_WIFI;
    if (starts(p, "geo:"))     return K_GEO;
    /* Before K_URL, because a channel link IS a URL and calling it "Link" would
     * hide the only thing about it that matters. */
    if (strstr(p, "meshtastic.org/e/#") != NULL) return K_MESH;
    if (starts(p, "http://") || starts(p, "https://")) return K_URL;
    if (starts(p, "tel:"))     return K_TEL;
    if (starts(p, "sms:") || starts(p, "smsto:")) return K_SMS;
    if (starts(p, "MECARD:") || starts(p, "BEGIN:VCARD")) return K_CONTACT;
    if (starts(p, "BEGIN:VEVENT")) return K_EVENT;
    /* Anything that is only printable text is text; anything else is a format
     * we do not know, and saying so is better than calling it text. */
    for (const unsigned char *q = (const unsigned char *)p; *q; q++)
        if (*q < 0x20 && *q != '\n' && *q != '\t') return K_UNKNOWN;
    return K_TEXT;
}

const char *os_codeinfo_kind(const char *payload)
{
    kind_t k = classify(payload);
    return k == K_UNKNOWN ? NULL : pick(KIND[k]);
}

/* Pull `key:` out of a WIFI: or MECARD: payload, honouring the backslash the
 * formats use to escape their own separators. */
static void field(const char *p, const char *key, char *out, size_t cap)
{
    out[0] = '\0';
    const char *s = p;
    size_t kl = strlen(key);
    while (*s) {
        if (strncasecmp(s, key, kl) == 0) {
            s += kl;
            size_t n = 0;
            while (*s && *s != ';' && n + 1 < cap) {
                if (*s == '\\' && s[1]) s++;
                out[n++] = *s++;
            }
            out[n] = '\0';
            return;
        }
        if (*s == '\\' && s[1]) s++;
        s++;
    }
}

/* --- the screen ----------------------------------------------------------- */

static lv_obj_t *s_pass_val;
static char      s_pass[128];

static void key_row(lv_obj_t *card, const char *k, const char *v, lv_obj_t **val_out)
{
    lv_obj_t *kl = lv_label_create(card);
    lv_label_set_text(kl, k);
    lv_obj_set_style_text_color(kl, lv_color_hex(0x6e7681), LV_PART_MAIN);
    lv_obj_set_style_pad_top(kl, 8, LV_PART_MAIN);
    lv_obj_t *vl = lv_label_create(card);
    lv_label_set_text(vl, v);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(vl, LV_PCT(100));
    lv_obj_set_style_text_color(vl, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    if (val_out) *val_out = vl;
}

static lv_obj_t *card_of(lv_obj_t *root)
{
    lv_obj_t *c = lv_obj_create(root);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_clickable(c, false);
    return c;
}

static void copy_cb(lv_event_t *e) { os_clipboard_set(lv_event_get_user_data(e)); }

static void maps_cb(lv_event_t *e)
{
    (void)e;
    double lat = 0, lon = 0;
    if (sscanf(s_payload + 4, "%lf,%lf", &lat, &lon) == 2)
        app_maps_focus(lat, lon, NULL);
}

/* Joining is the one action here that changes the device, so it is spelled out.
 *
 * ADD mode touches only the channel slots. REPLACE mode is what the sender
 * meant by handing over a whole configuration, and it takes the radio settings
 * with it — which is why the row above says which one arrived before the button
 * is pressed.
 *
 * A channel arriving with a preset we cannot run (the two 500 kHz ones cannot
 * fit EU868) keeps OUR preset rather than storing a setting the radio would
 * silently ignore. */
/* Joining is one call, and deliberately not spelled out here.
 *
 * This used to carry its own slot-filling loop. mesh_url_join() now holds the
 * same rules in the component that owns them, where they are host-tested: add
 * mode never touches slot 0 or the radio settings, a channel whose name we
 * already have is updated rather than duplicated, and a full list refuses
 * instead of evicting somebody. Two copies of that would drift, and the copy
 * that drifted would be the one nothing tests.
 */
static void mesh_join_cb(lv_event_t *e)
{
    (void)e;
    mesh_url_t u;
    if (!mesh_url_decode(s_payload, &u)) return;

    mesh_config_t cfg;
    mesh_config_load(&cfg);
    if (!mesh_url_join(&u, &cfg, NULL)) return;   /* nothing placed; stay put */
    if (!mesh_config_save(&cfg)) return;
    svc_mesh_reconfigure();
    os_view_pop();
}

/* JOINING FROM A CODE IS THE SAME JOIN AS FROM SETTINGS, deliberately: the
 * password is remembered the same way, svc_net_wifi_join() switches the radio
 * on through os_radio_set() so Remote ID goes off in the one place that owns
 * that rule, and the phases are the ones the Settings screen shows.
 *
 * The cost is stated ON the button's own note rather than behind a warning
 * screen. Settings has a screen for it because you arrive there having decided
 * to join something; here you arrive having pointed a camera at a sticker, and
 * a second full-screen interstitial between the code and the answer is how
 * people learn to tap through warnings. */
static void wifi_join_cb(lv_event_t *e)
{
    (void)e;
    char ssid[NET_SSID_MAX];
    field(s_payload, "S:", ssid, sizeof ssid);
    if (ssid[0] == '\0') return;

    /* Remembered on the ATTEMPT, like the Settings form, and for the same
     * reason: a join that fails because the network is out of range must not
     * cost somebody the password they just scanned. */
    net_creds_load();
    net_creds_put(ssid, s_pass, "", "", (uint32_t)time(NULL));
    net_creds_save();

    svc_net_wifi_join(ssid, s_pass);
    os_view_pop();
}

static void note_cb(lv_event_t *e)
{
    (void)e;
    os_notes_import(s_payload);
}

static void contact_cb(lv_event_t *e)
{
    (void)e;
    app_contacts_create_from(s_payload);
}

static void showpass_cb(lv_event_t *e)
{
    (void)e;
    s_pass_shown = !s_pass_shown;
    if (s_pass_val) lv_label_set_text(s_pass_val, s_pass_shown ? s_pass : "•••••••••••");
}

static lv_obj_t *action(lv_obj_t *root, const char *text, bool on,
                        lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(root);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? 0x21262d : 0x161b22), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_opa(b, on ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
    if (on && cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    else lv_obj_set_clickable(b, false);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xe6edf3 : 0x8b949e), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    /* os_core hands out NON-scrollable roots -- make_view_root() removes the
     * flag -- so a screen that lays itself out on one directly simply loses
     * whatever does not fit. This one grew a join button and a warning under
     * it, and in landscape there are 568 pixels of height for all of it.
     *
     * The very same two lines are in settings_detail_root(), under the very
     * same note. Two screens have now hit it; the third will too. */
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    kind_t k = classify(s_payload);

    lv_obj_t *badge = lv_label_create(root);
    lv_label_set_text(badge, pick(KIND[k]));
    lv_obj_set_style_bg_color(badge, lv_color_hex(k == K_UNKNOWN ? 0x241f12 : 0x12233d),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_color(badge, lv_color_hex(k == K_UNKNOWN ? 0xf0b429 : 0x4c8dff),
                                LV_PART_MAIN);
    lv_obj_set_style_radius(badge, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(badge, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(badge, 4, LV_PART_MAIN);

    lv_obj_t *c = card_of(root);
    s_pass_val = NULL;
    s_pass[0] = '\0';
    s_pass_shown = false;

    char a[192], b[192];
    switch (k) {
    case K_WIFI:
        field(s_payload, "S:", a, sizeof a);
        key_row(c, pick(T_NAME), a, NULL);
        field(s_payload, "T:", b, sizeof b);
        key_row(c, pick(T_SECURITY), b[0] ? b : "—", NULL);
        field(s_payload, "P:", s_pass, sizeof s_pass);
        if (s_pass[0]) key_row(c, pick(T_PASSWORD), "•••••••••••", &s_pass_val);
        break;
    case K_GEO: {
        double lat = 0, lon = 0;
        sscanf(s_payload + 4, "%lf,%lf", &lat, &lon);
        snprintf(a, sizeof a, "%.6f", lat);
        key_row(c, pick(T_LAT), a, NULL);
        snprintf(b, sizeof b, "%.6f", lon);
        key_row(c, pick(T_LON), b, NULL);
        break;
    }
    case K_URL: {
        /* The host on its own line and in colour, because it is the only part
         * that says where this actually goes -- and a code cannot be read by
         * eye, so it is the only defence against one stuck over another. */
        const char *p = strstr(s_payload, "//");
        p = p ? p + 2 : s_payload;
        size_t n = strcspn(p, "/?#");
        if (n >= sizeof a) n = sizeof a - 1;
        memcpy(a, p, n);
        a[n] = '\0';
        lv_obj_t *hv;
        key_row(c, pick(T_HOST), a, &hv);
        lv_obj_set_style_text_color(hv, lv_color_hex(0xf0b429), LV_PART_MAIN);
        key_row(c, pick(T_ADDR), s_payload, NULL);
        break;
    }
    case K_TEL:
    case K_SMS:
        key_row(c, pick(T_NUMBER), s_payload + (k == K_TEL ? 4 : 4), NULL);
        break;
    case K_MESH: {
        mesh_url_t u;
        if (mesh_url_decode(s_payload, &u)) {
            /* Name every channel it carries, because "a channel" and "eight
             * channels plus my radio configuration" are very different things
             * to agree to and the link looks identical either way. */
            a[0] = '\0';
            for (int i = 0; i < u.channel_count; i++) {
                const char *nm = mesh_channel_effective_name(&u.channels[i]);
                snprintf(a + strlen(a), sizeof a - strlen(a), "%s%s",
                         i ? ", " : "", nm[0] ? nm : "?");
            }
            key_row(c, pick(T_MESH_CHANS), a, NULL);
            key_row(c, pick(T_MESH_MODE),
                    pick(u.add_only ? T_MESH_ADD : T_MESH_REPLACE), NULL);
            if (!u.add_only && u.has_lora && u.override_freq_mhz > 0.0f) {
                char freq[32];
                snprintf(freq, sizeof freq, "%.5f MHz", (double)u.override_freq_mhz);
                key_row(c, pick(T_MESH_FREQ), freq, NULL);
            }
            /* The thing a channel QR does not look like it does. Whoever holds
             * this code holds the key, so it belongs on the screen where the
             * code is, not in a manual — and it is as true of a code we are
             * showing as of one we just read. */
            lv_obj_t *warn = lv_label_create(c);
            lv_label_set_text(warn, pick(T_MESH_KEY));
            lv_label_set_long_mode(warn, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_set_width(warn, LV_PCT(100));
            lv_obj_set_style_text_color(warn, lv_color_hex(0xe8590c), LV_PART_MAIN);
        } else {
            key_row(c, pick(T_RAW), s_payload, NULL);
        }
        break;
    }
    case K_CONTACT: {
        /* Read with the address book's own parser, so what this screen shows
         * is exactly what Contacts would be handed -- and a MECARD's
         * "Family,Given" reads as a name rather than as a comma. */
        vcard_t v;
        bool ok = starts(s_payload, "MECARD:")
                      ? vcard_parse_mecard(s_payload, &v)
                      : vcard_parse(s_payload, strlen(s_payload), &v, 1, NULL) == 1;
        if (!ok) { key_row(c, pick(T_RAW), s_payload, NULL); break; }
        char disp[VCARD_NAME_MAX * 2];
        vcard_display_name(&v, disp, sizeof disp);
        key_row(c, pick(T_NAME), disp, NULL);
        for (int i = 0; i < v.ntel; i++) key_row(c, pick(T_NUMBER), v.tel[i].value, NULL);
        for (int i = 0; i < v.nemail; i++) key_row(c, pick(T_EMAIL), v.email[i].value, NULL);
        if (v.org[0]) key_row(c, pick(T_ORG), v.org, NULL);
        break;
    }
    default:
        key_row(c, pick(T_RAW), s_payload, NULL);
        break;
    }

    /* What this device can honestly do, and what it cannot with the reason
     * written on the button -- a touch screen has no hover to hide it in. */
    if (k == K_WIFI) {
        if (s_pass[0]) {
            action(root, pick(T_SHOW_PASS), true, showpass_cb, NULL);
            action(root, pick(T_COPY_PASS), true, copy_cb, s_pass);
        }
        char ssid[NET_SSID_MAX];
        field(s_payload, "S:", ssid, sizeof ssid);
        const bool joinable = ssid[0] != '\0' && svc_net_wifi_available();
        action(root, pick(joinable ? T_JOIN : T_JOIN_NOSSID), joinable,
               wifi_join_cb, NULL);
    } else if (k == K_GEO) {
        action(root, pick(T_MAPS), true, maps_cb, NULL);
        action(root, pick(T_COPY), true, copy_cb, s_payload);
    } else if (k == K_URL) {
        action(root, pick(T_COPY), true, copy_cb, s_payload);
        action(root, pick(T_NO_BROWSER), false, NULL, NULL);
    } else if (k == K_TEL || k == K_SMS) {
        action(root, pick(T_COPY), true, copy_cb, s_payload);
        action(root, pick(T_NO_PHONE), false, NULL, NULL);
    } else if (k == K_MESH) {
        mesh_url_t probe;
        action(root, pick(T_MESH_JOIN), mesh_url_decode(s_payload, &probe),
               mesh_join_cb, NULL);
        action(root, pick(T_COPY), true, copy_cb, s_payload);
    } else if (k == K_CONTACT) {
        vcard_t probe;
        bool named = starts(s_payload, "MECARD:")
                         ? vcard_parse_mecard(s_payload, &probe)
                         : vcard_parse(s_payload, strlen(s_payload), &probe, 1, NULL) == 1;
        if (named) {
            /* The same test Contacts applies: a card with nothing to call the
             * person by would open an editor that cannot save. */
            char who[VCARD_NAME_MAX * 2];
            vcard_display_name(&probe, who, sizeof who);
            named = who[0] != '\0';
        }
        action(root, pick(T_SAVE_CONTACT), named, contact_cb, NULL);
        action(root, pick(T_COPY), true, copy_cb, s_payload);
        action(root, pick(T_NOTE), true, note_cb, NULL);
    } else {
        action(root, pick(T_COPY), true, copy_cb, s_payload);
        action(root, pick(T_NOTE), true, note_cb, NULL);
    }

    lv_obj_t *note = lv_label_create(root);
    lv_label_set_text(note, pick(T_NOTHING_RAN));
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_text_color(note, lv_color_hex(0x484f58), LV_PART_MAIN);
    lv_obj_set_style_pad_top(note, 10, LV_PART_MAIN);
}

static void on_destroy(void)
{
    free(s_payload);
    s_payload = NULL;
    s_pass_val = NULL;
    memset(s_pass, 0, sizeof s_pass);
}

void os_codeinfo_show(const char *payload)
{
    if (!payload) return;
    free(s_payload);
    s_payload = strdup(payload);

    static os_view_t v;
    v.on_create = on_create;
    v.on_destroy = on_destroy;
    os_view_push(&v);
}
