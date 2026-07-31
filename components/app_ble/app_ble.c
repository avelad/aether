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
#include "os_notify.h"
#include "scan_metrics.h"
#include "svc_gatt.h"
#include "svc_scan.h"

/* ------------------------------------------------------------------ i18n */

enum {
    T_NAME, T_COUNT_FMT, T_PASSIVE, T_ACTIVE, T_EMPTY, T_EMPTY_HINT,
    T_SORT, T_BY_SIGNAL, T_BY_NAME, T_BY_SEEN, T_CANCEL,
    T_DETAIL, T_IDENT, T_SIGNAL, T_DISTANCE, T_APPROX,
    T_ADDRESS, T_ADDR_OPAQUE, T_ADDR_PUBLIC, T_ADDR_STATIC, T_ADDR_RESOLVABLE, T_ADDR_NONRESOLV,
    T_CONNECTABLE, T_YES, T_NO, T_SIGHTINGS, T_LAST_SEEN, T_FIRST_SEEN,
    T_UNNAMED, T_SECONDS_AGO, T_TX_REF, T_TX_GUESS, T_NO_GATT,
    T_TRACKER_ALERT, T_TRACKER_BODY,
    T_CONNECT, T_CONFIRM_TITLE, T_CONFIRM_BODY, T_CONFIRM_RID, T_GO, T_BACK,
    T_CONNECTING, T_DISCOVERING, T_READING, T_OF, T_WALK, T_TREE, T_LIVE,
    T_DIS, T_MANUF, T_MODEL, T_SERIAL, T_FIRMWARE, T_HARDWARE, T_BATTERY,
    T_NOTHING_READ, T_FAIL, T_FAIL_AUTH, T_FAIL_CONN, T_FAIL_GONE, T_FAIL_DROP,
    T_NOPAIR, T_SERVICES, T_LEGEND, T_UPDATES, T_DISCONNECT, T_IMMUTABLE,
    T_STR_COUNT,
};

static const char *const STR[OS_LANG_COUNT][T_STR_COUNT] = {
    [OS_LANG_EN] = {
        [T_NAME] = "Bluetooth", [T_COUNT_FMT] = "%d devices", [T_PASSIVE] = "passive", [T_ACTIVE] = "active", [T_EMPTY] = "Nothing yet",
        [T_EMPTY_HINT] = "Battery-powered sensors advertise every few seconds. Give it time.",
        [T_SORT] = "Sort by", [T_BY_SIGNAL] = "Signal strength", [T_BY_NAME] = "Name", [T_BY_SEEN] = "Last seen", [T_CANCEL] = "Cancel",
        [T_DETAIL] = "Detail", [T_IDENT] = "Identification", [T_SIGNAL] = "Signal", [T_DISTANCE] = "Distance", [T_APPROX] = "estimate only",
        [T_ADDRESS] = "Address", [T_ADDR_OPAQUE] = "host identifier, not an address", [T_ADDR_PUBLIC] = "public", [T_ADDR_STATIC] = "random static", [T_ADDR_RESOLVABLE] = "random resolvable", [T_ADDR_NONRESOLV] = "random non-resolvable",
        [T_CONNECTABLE] = "Connectable", [T_YES] = "yes", [T_NO] = "no", [T_SIGHTINGS] = "Sightings", [T_LAST_SEEN] = "Last seen", [T_FIRST_SEEN] = "First seen",
        [T_UNNAMED] = "unnamed", [T_SECONDS_AGO] = "%lu s ago", [T_TX_REF] = "reference power", [T_TX_GUESS] = "assumed",
        [T_NO_GATT] = "Reading its model or firmware would need a connection.",
                    [T_TRACKER_ALERT] = "A tag has followed you", [T_TRACKER_BODY] = "It stayed in range while you moved. Trackers that rotate their address quickly are not caught this way.",
        [T_CONNECT] = "Connect and read",
        [T_CONFIRM_TITLE] = "Connect to this device",
        [T_CONFIRM_BODY] = "Connecting is an active step: the device will know you are there, and it may lose the connection it already has.",
        [T_CONFIRM_RID] = "Remote ID stops listening for as long as the link is up.",
        [T_GO] = "Connect",
        [T_BACK] = "Back",
        [T_CONNECTING] = "Connecting…",
        [T_DISCOVERING] = "Walking services…",
        [T_READING] = "Reading…",
        [T_OF] = "of",
        [T_WALK] = "Read",
        [T_TREE] = "GATT tree",
        [T_LIVE] = "Live",
        [T_DIS] = "Device Information",
        [T_MANUF] = "Manufacturer",
        [T_MODEL] = "Model",
        [T_SERIAL] = "Serial",
        [T_FIRMWARE] = "Firmware",
        [T_HARDWARE] = "Hardware",
        [T_BATTERY] = "Battery",
        [T_NOTHING_READ] = "It connected but offered nothing readable.",
        [T_FAIL] = "Could not read it",
        [T_FAIL_AUTH] = "The device requires pairing before it will give up its characteristics.",
        [T_FAIL_CONN] = "The device refused the connection or is not connectable.",
        [T_FAIL_GONE] = "It left range between the tap and the request.",
        [T_FAIL_DROP] = "The link dropped mid-walk.",
        [T_NOPAIR] = "This app does not pair with other people's devices.",
        [T_SERVICES] = "Services",
        [T_LEGEND] = "R read · W write · N notify",
        [T_UPDATES] = "updates",
        [T_DISCONNECT] = "Disconnect",
        [T_IMMUTABLE] = "Model, hardware and serial never change. Firmware only when you update the device.",
    },
    [OS_LANG_ES] = {
        [T_NAME] = "Bluetooth", [T_COUNT_FMT] = "%d aparatos", [T_PASSIVE] = "pasivo", [T_ACTIVE] = "activo", [T_EMPTY] = "Nada todavía",
        [T_EMPTY_HINT] = "Los sensores de pila se anuncian cada varios segundos. Dale tiempo.",
        [T_SORT] = "Ordenar por", [T_BY_SIGNAL] = "Intensidad de señal", [T_BY_NAME] = "Nombre", [T_BY_SEEN] = "Último avistamiento", [T_CANCEL] = "Cancelar",
        [T_DETAIL] = "Detalle", [T_IDENT] = "Identificación", [T_SIGNAL] = "Señal", [T_DISTANCE] = "Distancia", [T_APPROX] = "solo estimación",
        [T_ADDRESS] = "Dirección", [T_ADDR_OPAQUE] = "identificador del anfitrión, no una dirección", [T_ADDR_PUBLIC] = "pública", [T_ADDR_STATIC] = "aleatoria estática", [T_ADDR_RESOLVABLE] = "aleatoria resoluble", [T_ADDR_NONRESOLV] = "aleatoria no resoluble",
        [T_CONNECTABLE] = "Conectable", [T_YES] = "sí", [T_NO] = "no", [T_SIGHTINGS] = "Avistamientos", [T_LAST_SEEN] = "Visto por última vez", [T_FIRST_SEEN] = "Visto por primera vez",
        [T_UNNAMED] = "sin nombre", [T_SECONDS_AGO] = "hace %lu s", [T_TX_REF] = "potencia de referencia", [T_TX_GUESS] = "supuesta",
        [T_NO_GATT] = "Leer su modelo o firmware exigiría conectarse.",
                    [T_TRACKER_ALERT] = "Una etiqueta te ha seguido", [T_TRACKER_BODY] = "Ha permanecido a tu alcance mientras te movías. Los rastreadores que rotan su dirección deprisa no se detectan así.",
        [T_CONNECT] = "Conectar y leer",
        [T_CONFIRM_TITLE] = "Conectar a este aparato",
        [T_CONFIRM_BODY] = "Conectar es una acción activa: el aparato sabrá que estás ahí y puede perder la conexión que ya tenía.",
        [T_CONFIRM_RID] = "Remote ID deja de escuchar mientras dure el enlace.",
        [T_GO] = "Conectar",
        [T_BACK] = "Volver",
        [T_CONNECTING] = "Conectando…",
        [T_DISCOVERING] = "Recorriendo servicios…",
        [T_READING] = "Leyendo…",
        [T_OF] = "de",
        [T_WALK] = "Lectura",
        [T_TREE] = "Árbol GATT",
        [T_LIVE] = "En vivo",
        [T_DIS] = "Información del aparato",
        [T_MANUF] = "Fabricante",
        [T_MODEL] = "Modelo",
        [T_SERIAL] = "Serie",
        [T_FIRMWARE] = "Firmware",
        [T_HARDWARE] = "Hardware",
        [T_BATTERY] = "Batería",
        [T_NOTHING_READ] = "Conectó pero no ofreció nada legible.",
        [T_FAIL] = "No se pudo leer",
        [T_FAIL_AUTH] = "El aparato exige emparejamiento antes de entregar sus características.",
        [T_FAIL_CONN] = "El aparato rechazó la conexión o no es conectable.",
        [T_FAIL_GONE] = "Se salió del alcance entre el toque y la petición.",
        [T_FAIL_DROP] = "El enlace se cayó a mitad del recorrido.",
        [T_NOPAIR] = "Esta app no se empareja con aparatos ajenos.",
        [T_SERVICES] = "Servicios",
        [T_LEGEND] = "R lectura · W escritura · N notificación",
        [T_UPDATES] = "actualizaciones",
        [T_DISCONNECT] = "Desconectar",
        [T_IMMUTABLE] = "Modelo, hardware y serie no cambian nunca. El firmware solo si actualizas el aparato.",
    },
    [OS_LANG_FR] = {
        [T_NAME] = "Bluetooth", [T_COUNT_FMT] = "%d appareils", [T_PASSIVE] = "passif", [T_ACTIVE] = "actif", [T_EMPTY] = "Rien pour l'instant",
        [T_EMPTY_HINT] = "Les capteurs sur pile s'annoncent toutes les quelques secondes. Patientez.",
        [T_SORT] = "Trier par", [T_BY_SIGNAL] = "Intensité du signal", [T_BY_NAME] = "Nom", [T_BY_SEEN] = "Vu en dernier", [T_CANCEL] = "Annuler",
        [T_DETAIL] = "Détail", [T_IDENT] = "Identification", [T_SIGNAL] = "Signal", [T_DISTANCE] = "Distance", [T_APPROX] = "estimation seulement",
        [T_ADDRESS] = "Adresse", [T_ADDR_OPAQUE] = "identifiant de l'hôte, pas une adresse", [T_ADDR_PUBLIC] = "publique", [T_ADDR_STATIC] = "aléatoire statique", [T_ADDR_RESOLVABLE] = "aléatoire résoluble", [T_ADDR_NONRESOLV] = "aléatoire non résoluble",
        [T_CONNECTABLE] = "Connectable", [T_YES] = "oui", [T_NO] = "non", [T_SIGHTINGS] = "Observations", [T_LAST_SEEN] = "Vu en dernier", [T_FIRST_SEEN] = "Vu en premier",
        [T_UNNAMED] = "sans nom", [T_SECONDS_AGO] = "il y a %lu s", [T_TX_REF] = "puissance de référence", [T_TX_GUESS] = "supposée",
        [T_NO_GATT] = "Lire son modèle ou son micrologiciel exigerait une connexion.",
                    [T_TRACKER_ALERT] = "Une balise vous a suivi", [T_TRACKER_BODY] = "Elle est restée à portée pendant que vous vous déplaciez. Les traceurs qui changent vite d'adresse échappent à cette méthode.",
        [T_CONNECT] = "Connecter et lire",
        [T_CONFIRM_TITLE] = "Se connecter à cet appareil",
        [T_CONFIRM_BODY] = "Se connecter est une action active : l'appareil saura que vous êtes là et peut perdre la connexion qu'il avait déjà.",
        [T_CONFIRM_RID] = "Remote ID cesse d'écouter tant que le lien est ouvert.",
        [T_GO] = "Connecter",
        [T_BACK] = "Retour",
        [T_CONNECTING] = "Connexion…",
        [T_DISCOVERING] = "Parcours des services…",
        [T_READING] = "Lecture…",
        [T_OF] = "sur",
        [T_WALK] = "Lecture",
        [T_TREE] = "Arbre GATT",
        [T_LIVE] = "En direct",
        [T_DIS] = "Informations sur l'appareil",
        [T_MANUF] = "Fabricant",
        [T_MODEL] = "Modèle",
        [T_SERIAL] = "Série",
        [T_FIRMWARE] = "Micrologiciel",
        [T_HARDWARE] = "Matériel",
        [T_BATTERY] = "Batterie",
        [T_NOTHING_READ] = "Connecté mais rien de lisible.",
        [T_FAIL] = "Lecture impossible",
        [T_FAIL_AUTH] = "L'appareil exige un appairage avant de livrer ses caractéristiques.",
        [T_FAIL_CONN] = "L'appareil a refusé la connexion ou n'est pas connectable.",
        [T_FAIL_GONE] = "Il est sorti de portée entre le geste et la requête.",
        [T_FAIL_DROP] = "Le lien est tombé en cours de route.",
        [T_NOPAIR] = "Cette app ne s'appaire pas avec les appareils d'autrui.",
        [T_SERVICES] = "Services",
        [T_LEGEND] = "R lecture · W écriture · N notification",
        [T_UPDATES] = "mises à jour",
        [T_DISCONNECT] = "Déconnecter",
        [T_IMMUTABLE] = "Modèle, matériel et série ne changent jamais. Le micrologiciel seulement si vous mettez à jour.",
    },
    [OS_LANG_DE] = {
        [T_NAME] = "Bluetooth", [T_COUNT_FMT] = "%d Geräte", [T_PASSIVE] = "passiv", [T_ACTIVE] = "aktiv", [T_EMPTY] = "Noch nichts",
        [T_EMPTY_HINT] = "Batteriesensoren senden nur alle paar Sekunden. Etwas Geduld.",
        [T_SORT] = "Sortieren nach", [T_BY_SIGNAL] = "Signalstärke", [T_BY_NAME] = "Name", [T_BY_SEEN] = "Zuletzt gesehen", [T_CANCEL] = "Abbrechen",
        [T_DETAIL] = "Details", [T_IDENT] = "Erkennung", [T_SIGNAL] = "Signal", [T_DISTANCE] = "Entfernung", [T_APPROX] = "nur geschätzt",
        [T_ADDRESS] = "Adresse", [T_ADDR_OPAQUE] = "Host-Kennung, keine Adresse", [T_ADDR_PUBLIC] = "öffentlich", [T_ADDR_STATIC] = "zufällig statisch", [T_ADDR_RESOLVABLE] = "zufällig auflösbar", [T_ADDR_NONRESOLV] = "zufällig nicht auflösbar",
        [T_CONNECTABLE] = "Verbindbar", [T_YES] = "ja", [T_NO] = "nein", [T_SIGHTINGS] = "Sichtungen", [T_LAST_SEEN] = "Zuletzt gesehen", [T_FIRST_SEEN] = "Zuerst gesehen",
        [T_UNNAMED] = "ohne Namen", [T_SECONDS_AGO] = "vor %lu s", [T_TX_REF] = "Referenzleistung", [T_TX_GUESS] = "angenommen",
        [T_NO_GATT] = "Modell oder Firmware zu lesen erfordert eine Verbindung.",
                    [T_TRACKER_ALERT] = "Ein Tag ist Ihnen gefolgt", [T_TRACKER_BODY] = "Es blieb in Reichweite, während Sie sich bewegten. Tracker, die ihre Adresse schnell wechseln, werden so nicht erkannt.",
        [T_CONNECT] = "Verbinden und lesen",
        [T_CONFIRM_TITLE] = "Mit diesem Gerät verbinden",
        [T_CONFIRM_BODY] = "Verbinden ist ein aktiver Schritt: das Gerät weiß dann, dass Sie da sind, und kann seine bestehende Verbindung verlieren.",
        [T_CONFIRM_RID] = "Remote ID hört nicht mehr zu, solange die Verbindung steht.",
        [T_GO] = "Verbinden",
        [T_BACK] = "Zurück",
        [T_CONNECTING] = "Verbinde…",
        [T_DISCOVERING] = "Dienste werden durchlaufen…",
        [T_READING] = "Lese…",
        [T_OF] = "von",
        [T_WALK] = "Auslesen",
        [T_TREE] = "GATT-Baum",
        [T_LIVE] = "Live",
        [T_DIS] = "Geräteinformationen",
        [T_MANUF] = "Hersteller",
        [T_MODEL] = "Modell",
        [T_SERIAL] = "Seriennummer",
        [T_FIRMWARE] = "Firmware",
        [T_HARDWARE] = "Hardware",
        [T_BATTERY] = "Akku",
        [T_NOTHING_READ] = "Verbunden, aber nichts Lesbares angeboten.",
        [T_FAIL] = "Konnte nicht gelesen werden",
        [T_FAIL_AUTH] = "Das Gerät verlangt ein Pairing, bevor es seine Merkmale herausgibt.",
        [T_FAIL_CONN] = "Das Gerät hat die Verbindung abgelehnt oder ist nicht verbindbar.",
        [T_FAIL_GONE] = "Es war zwischen Tippen und Anfrage außer Reichweite.",
        [T_FAIL_DROP] = "Die Verbindung brach mittendrin ab.",
        [T_NOPAIR] = "Diese App koppelt sich nicht mit fremden Geräten.",
        [T_SERVICES] = "Dienste",
        [T_LEGEND] = "R lesen · W schreiben · N benachrichtigen",
        [T_UPDATES] = "Aktualisierungen",
        [T_DISCONNECT] = "Trennen",
        [T_IMMUTABLE] = "Modell, Hardware und Seriennummer ändern sich nie. Firmware nur bei einem Update.",
    },
    [OS_LANG_IT] = {
        [T_NAME] = "Bluetooth", [T_COUNT_FMT] = "%d dispositivi", [T_PASSIVE] = "passivo", [T_ACTIVE] = "attivo", [T_EMPTY] = "Ancora nulla",
        [T_EMPTY_HINT] = "I sensori a batteria si annunciano ogni pochi secondi. Dai tempo.",
        [T_SORT] = "Ordina per", [T_BY_SIGNAL] = "Intensità del segnale", [T_BY_NAME] = "Nome", [T_BY_SEEN] = "Visto l'ultima volta", [T_CANCEL] = "Annulla",
        [T_DETAIL] = "Dettaglio", [T_IDENT] = "Identificazione", [T_SIGNAL] = "Segnale", [T_DISTANCE] = "Distanza", [T_APPROX] = "solo stima",
        [T_ADDRESS] = "Indirizzo", [T_ADDR_OPAQUE] = "identificatore dell'host, non un indirizzo", [T_ADDR_PUBLIC] = "pubblico", [T_ADDR_STATIC] = "casuale statico", [T_ADDR_RESOLVABLE] = "casuale risolvibile", [T_ADDR_NONRESOLV] = "casuale non risolvibile",
        [T_CONNECTABLE] = "Connettibile", [T_YES] = "sì", [T_NO] = "no", [T_SIGHTINGS] = "Avvistamenti", [T_LAST_SEEN] = "Visto l'ultima volta", [T_FIRST_SEEN] = "Visto la prima volta",
        [T_UNNAMED] = "senza nome", [T_SECONDS_AGO] = "%lu s fa", [T_TX_REF] = "potenza di riferimento", [T_TX_GUESS] = "presunta",
        [T_NO_GATT] = "Leggere modello o firmware richiederebbe una connessione.",
                    [T_TRACKER_ALERT] = "Un tag ti ha seguito", [T_TRACKER_BODY] = "È rimasto a portata mentre ti muovevi. I tracker che ruotano rapidamente l'indirizzo non si rilevano così.",
        [T_CONNECT] = "Connetti e leggi",
        [T_CONFIRM_TITLE] = "Connettersi a questo dispositivo",
        [T_CONFIRM_BODY] = "Connettersi è un'azione attiva: il dispositivo saprà che sei lì e può perdere la connessione che aveva già.",
        [T_CONFIRM_RID] = "Remote ID smette di ascoltare finché il collegamento è aperto.",
        [T_GO] = "Connetti",
        [T_BACK] = "Indietro",
        [T_CONNECTING] = "Connessione…",
        [T_DISCOVERING] = "Percorrendo i servizi…",
        [T_READING] = "Lettura…",
        [T_OF] = "di",
        [T_WALK] = "Lettura",
        [T_TREE] = "Albero GATT",
        [T_LIVE] = "Dal vivo",
        [T_DIS] = "Informazioni sul dispositivo",
        [T_MANUF] = "Produttore",
        [T_MODEL] = "Modello",
        [T_SERIAL] = "Seriale",
        [T_FIRMWARE] = "Firmware",
        [T_HARDWARE] = "Hardware",
        [T_BATTERY] = "Batteria",
        [T_NOTHING_READ] = "Si è connesso ma non ha offerto nulla di leggibile.",
        [T_FAIL] = "Impossibile leggerlo",
        [T_FAIL_AUTH] = "Il dispositivo richiede l'associazione prima di cedere le sue caratteristiche.",
        [T_FAIL_CONN] = "Il dispositivo ha rifiutato la connessione o non è connettibile.",
        [T_FAIL_GONE] = "È uscito dalla portata tra il tocco e la richiesta.",
        [T_FAIL_DROP] = "Il collegamento è caduto a metà.",
        [T_NOPAIR] = "Questa app non si associa ai dispositivi altrui.",
        [T_SERVICES] = "Servizi",
        [T_LEGEND] = "R lettura · W scrittura · N notifica",
        [T_UPDATES] = "aggiornamenti",
        [T_DISCONNECT] = "Disconnetti",
        [T_IMMUTABLE] = "Modello, hardware e seriale non cambiano mai. Il firmware solo se aggiorni il dispositivo.",
    },
    [OS_LANG_PT] = {
        [T_NAME] = "Bluetooth", [T_COUNT_FMT] = "%d aparelhos", [T_PASSIVE] = "passivo", [T_ACTIVE] = "ativo", [T_EMPTY] = "Ainda nada",
        [T_EMPTY_HINT] = "Os sensores a pilha anunciam-se de poucos em poucos segundos. Dê tempo.",
        [T_SORT] = "Ordenar por", [T_BY_SIGNAL] = "Intensidade do sinal", [T_BY_NAME] = "Nome", [T_BY_SEEN] = "Visto pela última vez", [T_CANCEL] = "Cancelar",
        [T_DETAIL] = "Detalhe", [T_IDENT] = "Identificação", [T_SIGNAL] = "Sinal", [T_DISTANCE] = "Distância", [T_APPROX] = "apenas estimativa",
        [T_ADDRESS] = "Endereço", [T_ADDR_OPAQUE] = "identificador do anfitrião, não um endereço", [T_ADDR_PUBLIC] = "público", [T_ADDR_STATIC] = "aleatório estático", [T_ADDR_RESOLVABLE] = "aleatório resolúvel", [T_ADDR_NONRESOLV] = "aleatório não resolúvel",
        [T_CONNECTABLE] = "Conectável", [T_YES] = "sim", [T_NO] = "não", [T_SIGHTINGS] = "Avistamentos", [T_LAST_SEEN] = "Visto pela última vez", [T_FIRST_SEEN] = "Visto pela primeira vez",
        [T_UNNAMED] = "sem nome", [T_SECONDS_AGO] = "há %lu s", [T_TX_REF] = "potência de referência", [T_TX_GUESS] = "assumida",
        [T_NO_GATT] = "Ler o modelo ou o firmware exigiria uma ligação.",
                    [T_TRACKER_ALERT] = "Uma etiqueta seguiu-o", [T_TRACKER_BODY] = "Manteve-se ao seu alcance enquanto se deslocava. Rastreadores que rodam o endereço depressa não são apanhados assim.",
        [T_CONNECT] = "Ligar e ler",
        [T_CONFIRM_TITLE] = "Ligar a este aparelho",
        [T_CONFIRM_BODY] = "Ligar é uma ação ativa: o aparelho saberá que estás ali e pode perder a ligação que já tinha.",
        [T_CONFIRM_RID] = "O Remote ID deixa de ouvir enquanto a ligação estiver aberta.",
        [T_GO] = "Ligar",
        [T_BACK] = "Voltar",
        [T_CONNECTING] = "A ligar…",
        [T_DISCOVERING] = "A percorrer serviços…",
        [T_READING] = "A ler…",
        [T_OF] = "de",
        [T_WALK] = "Leitura",
        [T_TREE] = "Árvore GATT",
        [T_LIVE] = "Ao vivo",
        [T_DIS] = "Informação do aparelho",
        [T_MANUF] = "Fabricante",
        [T_MODEL] = "Modelo",
        [T_SERIAL] = "Série",
        [T_FIRMWARE] = "Firmware",
        [T_HARDWARE] = "Hardware",
        [T_BATTERY] = "Bateria",
        [T_NOTHING_READ] = "Ligou mas não ofereceu nada legível.",
        [T_FAIL] = "Não foi possível ler",
        [T_FAIL_AUTH] = "O aparelho exige emparelhamento antes de ceder as suas características.",
        [T_FAIL_CONN] = "O aparelho recusou a ligação ou não é conectável.",
        [T_FAIL_GONE] = "Saiu de alcance entre o toque e o pedido.",
        [T_FAIL_DROP] = "A ligação caiu a meio.",
        [T_NOPAIR] = "Esta app não se emparelha com aparelhos alheios.",
        [T_SERVICES] = "Serviços",
        [T_LEGEND] = "R leitura · W escrita · N notificação",
        [T_UPDATES] = "atualizações",
        [T_DISCONNECT] = "Desligar",
        [T_IMMUTABLE] = "Modelo, hardware e série nunca mudam. O firmware só se atualizares o aparelho.",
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
static lv_obj_t  *s_sheet;          /* sort sheet, lives on the top layer */
static lv_timer_t *s_tick;
static scan_sort_t s_sort = SCAN_SORT_SIGNAL;
static bool       s_was_wide;

/* The device the detail view is showing. An index would be wrong: the table is
 * re-sorted and aged under the detail view, so the row moves. The address is
 * the identity. */
static uint8_t    s_detail_addr[6];

static lv_obj_t   *s_confirm;       /* modal, lives on the top layer */
static lv_obj_t   *s_gatt_body;     /* the walk view's own container */
static lv_timer_t *s_gatt_tick;


static void sync_list(lv_obj_t *parent);
static void reorder_list(lv_obj_t *parent, uint32_t now_ms, bool force);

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


/* ==================================================================== GATT
 *
 * Everything below transmits. §11.2: on the board a connection makes the C6
 * leave the Remote ID sniffer's schedule, so nothing here ever starts on its
 * own — one device, one deliberate tap, and the confirmation says what it
 * costs before it happens.
 */

static void gatt_build(lv_obj_t *parent);

static void gatt_tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    svc_gatt_poll(lv_tick_get());
    if (s_gatt_body) { lv_obj_clean(s_gatt_body); gatt_build(s_gatt_body); }
}

/* --- the full discovered tree, the developer's view --------------------- */

static void tree_create(lv_obj_t *root)
{
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 2, LV_PART_MAIN);

    const gatt_result_t *g = svc_gatt_result();
    for (uint8_t si = 0; si < g->svc_count; si++) {
        lv_obj_t *sl = lv_label_create(root);
        lv_label_set_text(sl, g->svc[si].uuid);
        lv_obj_set_style_text_color(sl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
        lv_obj_set_style_pad_top(sl, 10, LV_PART_MAIN);
        lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(sl, LV_PCT(100));

        for (uint8_t ci = 0; ci < g->chr_count; ci++) {
            if (g->chr[ci].svc != si) continue;
            const gatt_chr_t *c = &g->chr[ci];
            char props[8] = {0};
            size_t at = 0;
            if (c->props & GATT_PROP_READ)   props[at++] = 'R';
            if (c->props & GATT_PROP_WRITE)  props[at++] = 'W';
            if (c->props & GATT_PROP_NOTIFY) props[at++] = 'N';

            char line[160];
            if (c->read_failed)
                snprintf(line, sizeof line, "   %s  %s  —", c->uuid, props);
            else if (c->has_value)
                snprintf(line, sizeof line, "   %s  %s  %s", c->uuid, props, c->value);
            else
                snprintf(line, sizeof line, "   %s  %s", c->uuid, props);

            lv_obj_t *cl = lv_label_create(root);
            lv_label_set_text(cl, line);
            lv_obj_set_style_text_color(cl,
                lv_color_hex(c->read_failed ? 0xe5484d : 0x8a949e), LV_PART_MAIN);
            lv_label_set_long_mode(cl, LV_LABEL_LONG_WRAP);
            lv_obj_set_width(cl, LV_PCT(100));
        }
    }
    note(root, T(T_LEGEND), 0x1c2128, 0x6b7480);
}

static void tree_open(lv_event_t *ev)
{
    LV_UNUSED(ev);
    os_haptic_tick();
    os_view_t v = { .title = T(T_TREE), .on_create = tree_create };
    os_view_push(&v);
}

/* --- live notify -------------------------------------------------------- */

static void live_start(lv_event_t *ev)
{
    const char *uuid = lv_event_get_user_data(ev);
    os_haptic_tick();
    svc_gatt_live(uuid);
}

static void gatt_stop(lv_event_t *ev)
{
    LV_UNUSED(ev);
    os_haptic_tick();
    svc_gatt_cancel();
}

/* --- the one view, rendered by state ------------------------------------ */

static void gatt_build(lv_obj_t *parent)
{
    const gatt_result_t *g = svc_gatt_result();
    char buf[160];

    switch (g->state) {
    case GATT_CONNECTING:
    case GATT_DISCOVERING:
    case GATT_READING: {
        lv_obj_t *l = lv_label_create(parent);
        lv_label_set_text(l, g->state == GATT_CONNECTING  ? T(T_CONNECTING)
                           : g->state == GATT_DISCOVERING ? T(T_DISCOVERING)
                                                          : T(T_READING));
        lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_set_style_pad_top(l, 24, LV_PART_MAIN);

        if (g->read_total) {
            snprintf(buf, sizeof buf, "%u %s %u",
                     (unsigned)g->read_done, T(T_OF), (unsigned)g->read_total);
            lv_obj_t *p2 = lv_label_create(parent);
            lv_label_set_text(p2, buf);
            lv_obj_set_style_text_color(p2, lv_color_hex(0x6b7480), LV_PART_MAIN);
        }
        if (g->svc_count) {
            snprintf(buf, sizeof buf, "%s: %u", T(T_SERVICES), (unsigned)g->svc_count);
            lv_obj_t *sc = lv_label_create(parent);
            lv_label_set_text(sc, buf);
            lv_obj_set_style_text_color(sc, lv_color_hex(0x6b7480), LV_PART_MAIN);
        }
        /* Remote ID is deaf right now and the screen says so, every second it
         * is true — not once in a dialog the user has already dismissed. */
        note(parent, T(T_CONFIRM_RID), 0x2b1416, 0xe3a5a7);

        lv_obj_t *b = lv_button_create(parent);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_height(b, 48);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x3a1416), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, gatt_stop, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bl = lv_label_create(b);
        lv_label_set_text(bl, T(T_CANCEL));
        lv_obj_set_style_text_color(bl, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        lv_obj_center(bl);
        break;
    }

    case GATT_DONE:
    case GATT_LIVE: {
        if (g->state == GATT_LIVE) {
            lv_obj_t *v = lv_label_create(parent);
            /* ASCII "--", not an em dash: U+2014 is not in aether_display_48's
             * range, so it fell back to the 16 px face and the placeholder came
             * out tiny beside the value it stands in for. APP-PATTERN §3. */
            lv_label_set_text(v, g->live_value[0] ? g->live_value : "--");
            lv_obj_set_style_text_font(v, &aether_display_48, LV_PART_MAIN);
            lv_obj_set_style_text_color(v, lv_color_hex(0xffffff), LV_PART_MAIN);
            lv_obj_set_style_pad_top(v, 12, LV_PART_MAIN);
            lv_obj_set_width(v, LV_PCT(100));
            lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
            snprintf(buf, sizeof buf, "%s · %lu %s",
                     g->live_uuid, (unsigned long)g->live_updates, T(T_UPDATES));
            lv_obj_t *u = lv_label_create(parent);
            lv_label_set_text(u, buf);
            lv_obj_set_style_text_color(u, lv_color_hex(0x6b7480), LV_PART_MAIN);
            lv_label_set_long_mode(u, LV_LABEL_LONG_WRAP);
            lv_obj_set_width(u, LV_PCT(100));
            note(parent, T(T_CONFIRM_RID), 0x2b1416, 0xe3a5a7);
        }

        bool any = g->manufacturer[0] || g->model[0] || g->serial[0] ||
                   g->firmware[0] || g->hardware[0] || g->has_battery;
        if (any) {
            lv_obj_t *grp = group(parent, T(T_DIS));
            if (g->manufacturer[0]) kv_row(grp, T(T_MANUF),    g->manufacturer, 0xe6edf3);
            if (g->model[0])        kv_row(grp, T(T_MODEL),    g->model,        0xe6edf3);
            if (g->firmware[0])     kv_row(grp, T(T_FIRMWARE), g->firmware,     0xe6edf3);
            if (g->hardware[0])     kv_row(grp, T(T_HARDWARE), g->hardware,     0xe6edf3);
            if (g->serial[0])       kv_row(grp, T(T_SERIAL),   g->serial,       0xe6edf3);
            if (g->has_battery) {
                snprintf(buf, sizeof buf, "%u %%", (unsigned)g->battery);
                kv_row(grp, T(T_BATTERY), buf, g->battery < 25 ? 0xf0b849 : 0x3fb950);
            }
        } else if (g->state == GATT_DONE) {
            note(parent, T(T_NOTHING_READ), 0x1c2128, 0x8a949e);
        }

        /* A device that answered some reads and refused others is the common
         * case §11.5 got wrong, so it gets said plainly rather than leaving
         * empty rows to be read as "this device has no model number". */
        if (g->auth_refused) {
            note(parent, T(T_FAIL_AUTH), 0x2b2412, 0xd9c18a);
            note(parent, T(T_NOPAIR), 0x1c2128, 0x8a949e);
        }

        lv_obj_t *grp2 = group(parent, NULL);
        snprintf(buf, sizeof buf, "%u", (unsigned)g->svc_count);
        kv_row(grp2, T(T_SERVICES), buf, 0xe6edf3);

        /* The live button only exists if something actually notifies. */
        if (g->state == GATT_DONE) {
            static char live_uuid[GATT_UUID_LEN];
            const gatt_chr_t *n = NULL;
            for (uint8_t i = 0; i < g->chr_count; i++)
                if (g->chr[i].props & GATT_PROP_NOTIFY) { n = &g->chr[i]; break; }
            if (n) {
                snprintf(live_uuid, sizeof live_uuid, "%s", n->uuid);
                lv_obj_t *b = lv_button_create(parent);
                lv_obj_set_width(b, LV_PCT(100));
                lv_obj_set_height(b, 48);
                lv_obj_set_style_bg_color(b, lv_color_hex(0x14361f), LV_PART_MAIN);
                lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
                lv_obj_add_event_cb(b, live_start, LV_EVENT_CLICKED, live_uuid);
                lv_obj_t *bl = lv_label_create(b);
                snprintf(buf, sizeof buf, "%s · %s", T(T_LIVE), n->uuid);
                lv_label_set_text(bl, buf);
                lv_label_set_long_mode(bl, LV_LABEL_LONG_DOT);
                lv_obj_set_width(bl, LV_PCT(94));
                lv_obj_set_style_text_color(bl, lv_color_hex(0x7ee2a0), LV_PART_MAIN);
                lv_obj_center(bl);
            }
        }

        lv_obj_t *tb = lv_button_create(parent);
        lv_obj_set_width(tb, LV_PCT(100));
        lv_obj_set_height(tb, 48);
        lv_obj_set_style_bg_color(tb, lv_color_hex(0x1f3b63), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(tb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(tb, tree_open, LV_EVENT_CLICKED, NULL);
        lv_obj_t *tl = lv_label_create(tb);
        lv_label_set_text(tl, T(T_TREE));
        lv_obj_set_style_text_color(tl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
        lv_obj_center(tl);

        if (g->state == GATT_LIVE) {
            lv_obj_t *b = lv_button_create(parent);
            lv_obj_set_width(b, LV_PCT(100));
            lv_obj_set_height(b, 48);
            lv_obj_set_style_bg_color(b, lv_color_hex(0x3a1416), LV_PART_MAIN);
            lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
            lv_obj_add_event_cb(b, gatt_stop, LV_EVENT_CLICKED, NULL);
            lv_obj_t *bl = lv_label_create(b);
            lv_label_set_text(bl, T(T_DISCONNECT));
            lv_obj_set_style_text_color(bl, lv_color_hex(0xff9d9d), LV_PART_MAIN);
            lv_obj_center(bl);
        } else {
            /* Why there is no refresh interval here, said once where someone
             * looking at a stale serial number will read it (§11.9.4). */
            note(parent, T(T_IMMUTABLE), 0x1c2128, 0x6b7480);
        }
        break;
    }

    case GATT_FAILED: {
        lv_obj_t *t = lv_label_create(parent);
        lv_label_set_text(t, T(T_FAIL));
        lv_obj_set_style_text_font(t, &aether_display_28, LV_PART_MAIN);
        lv_obj_set_style_text_color(t, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        lv_obj_set_style_pad_top(t, 20, LV_PART_MAIN);

        const char *why = g->err == GATT_ERR_AUTH    ? T(T_FAIL_AUTH)
                        : g->err == GATT_ERR_GONE    ? T(T_FAIL_GONE)
                        : g->err == GATT_ERR_DROPPED ? T(T_FAIL_DROP)
                                                     : T(T_FAIL_CONN);
        note(parent, why, 0x2b1416, 0xe3a5a7);
        if (g->err == GATT_ERR_AUTH) note(parent, T(T_NOPAIR), 0x1c2128, 0x8a949e);

        /* Whatever it did manage before refusing is kept, not thrown away. */
        if (g->svc_count) {
            lv_obj_t *grp = group(parent, NULL);
            snprintf(buf, sizeof buf, "%u", (unsigned)g->svc_count);
            kv_row(grp, T(T_SERVICES), buf, 0xe6edf3);
            lv_obj_t *tb = lv_button_create(parent);
            lv_obj_set_width(tb, LV_PCT(100));
            lv_obj_set_height(tb, 48);
            lv_obj_set_style_bg_color(tb, lv_color_hex(0x1f3b63), LV_PART_MAIN);
            lv_obj_set_style_shadow_width(tb, 0, LV_PART_MAIN);
            lv_obj_add_event_cb(tb, tree_open, LV_EVENT_CLICKED, NULL);
            lv_obj_t *tl = lv_label_create(tb);
            lv_label_set_text(tl, T(T_TREE));
            lv_obj_set_style_text_color(tl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
            lv_obj_center(tl);
        }
        if (g->err_text[0]) {
            lv_obj_t *e = lv_label_create(parent);
            lv_label_set_text(e, g->err_text);
            lv_label_set_long_mode(e, LV_LABEL_LONG_WRAP);
            lv_obj_set_width(e, LV_PCT(100));
            lv_obj_set_style_text_color(e, lv_color_hex(0x6b7480), LV_PART_MAIN);
        }
        break;
    }

    case GATT_CANCELLED:
    default:
        note(parent, T(T_NOTHING_READ), 0x1c2128, 0x8a949e);
        break;
    }
}

static void gatt_view_create(lv_obj_t *root)
{
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    s_gatt_body = root;
    gatt_build(root);

    if (s_gatt_tick) lv_timer_delete(s_gatt_tick);
    s_gatt_tick = lv_timer_create(gatt_tick_cb, 400, NULL);
}

static void gatt_view_destroy(void)
{
    if (s_gatt_tick) { lv_timer_delete(s_gatt_tick); s_gatt_tick = NULL; }
    s_gatt_body = NULL;
    /* Leaving the screen drops the link. The one thing that must never happen
     * is a connection outliving the view that asked for it. */
    svc_gatt_cancel();
}

/* --- the confirmation, which is the whole ethical surface --------------- */

static void confirm_close(void)
{
    if (s_confirm) { lv_obj_delete(s_confirm); s_confirm = NULL; }
}

static void confirm_dismiss(lv_event_t *ev) { LV_UNUSED(ev); confirm_close(); }

static void confirm_go(lv_event_t *ev)
{
    LV_UNUSED(ev);
    confirm_close();
    os_haptic_click();
    svc_gatt_request(s_detail_addr);
    os_view_t v = { .title = T(T_WALK),
                    .on_create = gatt_view_create,
                    .on_destroy = gatt_view_destroy };
    os_view_push(&v);
}

static void confirm_open(lv_event_t *ev)
{
    LV_UNUSED(ev);
    if (s_confirm || svc_gatt_busy()) return;

    s_confirm = lv_obj_create(lv_layer_top());
    /* APP-PATTERN §3: the top layer does not inherit the theme font, and this
     * modal is nothing but prose in six languages. */
    lv_obj_set_style_text_font(s_confirm, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_size(s_confirm, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_confirm, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_confirm, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_confirm, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_confirm, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_confirm, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_confirm, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_confirm, confirm_dismiss, LV_EVENT_CLICKED, NULL);

    lv_obj_t *card = lv_obj_create(s_confirm);
    lv_obj_set_width(card, LV_PCT(88));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1c2128), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 18, LV_PART_MAIN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 10, LV_PART_MAIN);

    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, T(T_CONFIRM_TITLE));
    lv_obj_set_style_text_color(h, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(h, LV_PCT(100));

    lv_obj_t *b1 = lv_label_create(card);
    lv_label_set_text(b1, T(T_CONFIRM_BODY));
    lv_label_set_long_mode(b1, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(b1, LV_PCT(100));
    lv_obj_set_style_text_color(b1, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    note(card, T(T_CONFIRM_RID), 0x2b2412, 0xd9c18a);

    lv_obj_t *go = lv_button_create(card);
    lv_obj_set_width(go, LV_PCT(100));
    lv_obj_set_height(go, 48);
    lv_obj_set_style_bg_color(go, lv_color_hex(0x1f3b63), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(go, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(go, confirm_go, LV_EVENT_CLICKED, NULL);
    lv_obj_t *gl = lv_label_create(go);
    lv_label_set_text(gl, T(T_GO));
    lv_obj_set_style_text_color(gl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
    lv_obj_center(gl);

    lv_obj_t *no = lv_button_create(card);
    lv_obj_set_width(no, LV_PCT(100));
    lv_obj_set_height(no, 48);
    lv_obj_set_style_bg_opa(no, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(no, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(no, confirm_dismiss, LV_EVENT_CLICKED, NULL);
    lv_obj_t *nl = lv_label_create(no);
    lv_label_set_text(nl, T(T_CANCEL));
    lv_obj_set_style_text_color(nl, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_center(nl);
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

    /* Offered only when the device says it is connectable AND this build can
     * actually do it. On the board svc_gatt_available() is false until the link
     * carries the request class, and a button that cannot work is worse than no
     * button. */
    if (d->connectable && svc_gatt_available()) {
        lv_obj_t *b = lv_button_create(root);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_height(b, 50);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x1f3b63), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, confirm_open, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bl = lv_label_create(b);
        lv_label_set_text(bl, T(T_CONNECT));
        lv_obj_set_style_text_color(bl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
        lv_obj_center(bl);
    } else {
        note(root, T(T_NO_GATT), 0x1c2128, 0x8a949e);
    }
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
    if (s_list) {
        svc_scan_sort_devices(s_sort);
        sync_list(s_list);
        reorder_list(s_list, lv_tick_get(), true);
        lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
    }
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

/* One entry per live row. The list is RECONCILED against the table, never
 * rebuilt: destroying and recreating every row each second deleted whichever
 * object a finger happened to be resting on, so most taps never became clicks,
 * and it threw away the scroll position on every tick. Values change
 * constantly; the objects showing them must not. */
typedef struct {
    uint8_t   addr[6];
    lv_obj_t *row, *name, *tag, *db, *dist;
    bool      live;
} row_t;
static row_t    s_rows[SCAN_DEV_MAX];
static size_t   s_row_n;
static lv_obj_t *s_empty;
static uint32_t  s_last_reorder_ms;
static bool      s_need_reorder;   /* the first pass must sort, whatever the clock says */

/* Fill in one row's labels from the table entry. Text only — nothing is
 * created, moved or destroyed here, which is the whole point. */
static void row_paint(row_t *r, const scan_dev_t *d)
{
    char buf[48], addr[24];
    fmt_addr(addr, sizeof addr, d->addr);
    lv_label_set_text(r->name, d->has_name ? d->name : addr);

    if (d->kind != BLE_KIND_UNKNOWN) {
        lv_label_set_text(r->tag, ble_kind_name(d->kind));
        lv_obj_remove_flag(r->tag, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(r->tag, LV_OBJ_FLAG_HIDDEN);
    }

    snprintf(buf, sizeof buf, "%d dBm", (int)(d->rssi.value - 0.5f));
    lv_label_set_text(r->db, buf);
    lv_obj_set_style_text_color(r->db, lv_color_hex(rssi_color(d->rssi.value)), LV_PART_MAIN);

    fmt_distance(buf, sizeof buf, d);
    lv_label_set_text(r->dist, buf);
}

static void row_build(row_t *r, lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    r->row = row;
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
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, r->addr);

    lv_obj_t *left = lv_obj_create(row);
    lv_obj_set_height(left, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(left, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(left, 0, LV_PART_MAIN);
    lv_obj_remove_flag(left, LV_OBJ_FLAG_SCROLLABLE);
    /* A clickable child would swallow the press and do nothing with it. The
     * row is the target; its columns are decoration. */
    lv_obj_remove_flag(left, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);

    r->name = lv_label_create(left);
    lv_obj_set_style_text_color(r->name, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(r->name, LV_PCT(100));

    r->tag = lv_label_create(left);
    lv_obj_set_style_text_color(r->tag, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
    lv_obj_set_style_pad_top(r->tag, 3, LV_PART_MAIN);

    lv_obj_t *right = lv_obj_create(row);
    lv_obj_set_size(right, 116, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);

    /* Full width plus a right text-align, rather than trusting the flex
     * cross-axis placement: the numbers were sitting some 40 px short of the
     * edge, left-aligned inside their own column. */
    r->db = lv_label_create(right);
    lv_obj_set_width(r->db, LV_PCT(100));
    lv_obj_set_style_text_align(r->db, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    r->dist = lv_label_create(right);
    lv_obj_set_width(r->dist, LV_PCT(100));
    lv_obj_set_style_text_align(r->dist, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_color(r->dist, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_pad_top(r->dist, 3, LV_PART_MAIN);
}

static row_t *row_find(const uint8_t addr[6])
{
    for (size_t i = 0; i < s_row_n; i++)
        if (memcmp(s_rows[i].addr, addr, 6) == 0) return &s_rows[i];
    return NULL;
}

static void empty_show(lv_obj_t *parent, bool show)
{
    if (show && !s_empty) {
        s_empty = lv_obj_create(parent);
        lv_obj_set_width(s_empty, LV_PCT(100));
        lv_obj_set_height(s_empty, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(s_empty, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_empty, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(s_empty, 24, LV_PART_MAIN);
        lv_obj_remove_flag(s_empty, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(s_empty, LV_FLEX_FLOW_COLUMN);

        lv_obj_t *a = lv_label_create(s_empty);
        lv_label_set_text(a, T(T_EMPTY));
        lv_obj_set_style_text_color(a, lv_color_hex(0x8a949e), LV_PART_MAIN);
        lv_obj_t *b = lv_label_create(s_empty);
        lv_label_set_text(b, T(T_EMPTY_HINT));
        lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_style_text_color(b, lv_color_hex(0x6b7480), LV_PART_MAIN);
        lv_obj_set_style_pad_top(b, 10, LV_PART_MAIN);
    } else if (!show && s_empty) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }
}

/* Reconcile the rows against the table: update what is there, create what
 * arrived, delete what left. Nothing else is touched. */
static void sync_list(lv_obj_t *parent)
{
    const scan_dev_table_t *t = svc_scan_devices();
    empty_show(parent, t->n == 0);

    for (size_t i = 0; i < s_row_n; i++) s_rows[i].live = false;

    for (size_t i = 0; i < t->n && i < SCAN_DEV_MAX; i++) {
        const scan_dev_t *d = &t->e[i];
        row_t *r = row_find(d->addr);
        if (!r && s_row_n < SCAN_DEV_MAX) {
            r = &s_rows[s_row_n++];
            memset(r, 0, sizeof *r);
            memcpy(r->addr, d->addr, 6);
            row_build(r, parent);
        }
        if (!r) continue;
        r->live = true;
        row_paint(r, d);
    }

    for (size_t i = 0; i < s_row_n; ) {
        if (s_rows[i].live) { i++; continue; }
        lv_obj_delete(s_rows[i].row);
        s_rows[i] = s_rows[--s_row_n];
    }
}

/* Put the rows into table order WITHOUT destroying them, so a press in flight
 * survives and the scroll offset can be restored.
 *
 * Held off to once every few seconds: sorted by signal, a live list would
 * otherwise reshuffle under the finger on every tick as RSSI wanders a dB. */
#define REORDER_EVERY_MS 5000

static void reorder_list(lv_obj_t *parent, uint32_t now_ms, bool force)
{
    /* s_last_reorder_ms starts at zero, so at app open — when the tick is still
     * under five seconds — the throttle would swallow the very first sort and
     * the list would come up in arrival order. */
    if (s_need_reorder) { force = true; s_need_reorder = false; }
    if (!force && (uint32_t)(now_ms - s_last_reorder_ms) < REORDER_EVERY_MS) return;

    const scan_dev_table_t *t = svc_scan_devices();

    /* If the order already matches there is nothing to do — the common case,
     * and skipping it keeps the scroll perfectly still. */
    bool same = true;
    for (size_t i = 0; i < t->n && i < s_row_n; i++) {
        lv_obj_t *at = lv_obj_get_child(parent, (int32_t)i);
        row_t *r = row_find(t->e[i].addr);
        if (!r || r->row != at) { same = false; break; }
    }
    if (same) { s_last_reorder_ms = now_ms; return; }

    int32_t keep = lv_obj_get_scroll_y(parent);
    for (size_t i = 0; i < t->n && i < s_row_n; i++) {
        row_t *r = row_find(t->e[i].addr);
        if (r) lv_obj_move_to_index(r->row, (int32_t)i);
    }
    lv_obj_scroll_to_y(parent, keep, LV_ANIM_OFF);
    s_last_reorder_ms = now_ms;
}

static void rows_reset(void)
{
    s_row_n = 0;
    s_empty = NULL;
    s_last_reorder_ms = 0;
    s_need_reorder = true;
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

    uint32_t now = lv_tick_get();
    sync_list(s_list);
    reorder_list(s_list, now, false);
}

static void tick_cb(lv_timer_t *t) { LV_UNUSED(t); refresh(); }

/* ---------------------------------------------------------------- build */

static void build_face(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);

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

    rows_reset();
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
    s_list = NULL; s_count = NULL;
    rows_reset();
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
    s_tick = lv_timer_create(tick_cb, 1000, NULL);
}

static void on_destroy(void)
{
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    sheet_close();          /* the top layer outlives the app root */
    confirm_close();
    if (s_gatt_tick) { lv_timer_delete(s_gatt_tick); s_gatt_tick = NULL; }
    svc_gatt_cancel();      /* never let a link outlive the app */
    rows_reset();
    s_root = NULL; s_list = NULL; s_count = NULL;
}

/* Coming back from the detail view: os_view_pop does not re-run on_create, so
 * the list would otherwise show whatever it held when the detail was pushed. */
static void on_resume(void) { refresh(); }

static const os_app_t BLE_APP = {
    .id         = "ble",
    .name       = ble_name,
    .icon       = AETHER_SYM_BLE,
    .color      = 0x4c8dff,
    /* Advertisements arrive whichever mode has the Bluetooth radio powered.
     * GATT needs hosted mode specifically, and asks for it when you press it. */
    .needs_radio = OS_RADIO_RID | OS_RADIO_BT,
    .on_create  = on_create,
    .on_destroy = on_destroy,
    .on_resume  = on_resume,
};

/* The alert is the feature, not a screen — PHASE5-ANALYSIS §9.5. It has to
 * arrive with the app closed, so the OS raises it and this only supplies the
 * words. The body carries the limitation on screen rather than in a document:
 * a tracker that rotates its address every few minutes is not caught, and a
 * detector implying otherwise is worse than none. */
static void tracker_alert(const uint8_t addr[6])
{
    char body[160];
    snprintf(body, sizeof body, "%02X:%02X:%02X:%02X:%02X:%02X\n%s",
             addr[0], addr[1], addr[2], addr[3], addr[4], addr[5],
             T(T_TRACKER_BODY));
    os_notify_post("ble", OS_NOTE_WARN, T(T_TRACKER_ALERT), body);
}

void app_ble_register(void)
{
    os_app_register(&BLE_APP);
    os_core_set_tracker_notifier(tracker_alert);
}
