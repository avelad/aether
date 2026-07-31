/*
 * app_remoteid — the aircraft broadcasting Remote ID around you.
 *
 * ASTM F3411 obliges an aircraft to say who and where it is, in the clear, to
 * anyone listening. This shows what it said, in the six groups the standard
 * splits it into, and nothing it did not say: an absent field reads as absent
 * rather than as zero, because 0,0 is a real place in the Atlantic.
 *
 * Aircraft are keyed by UAS ID, not by transmitter address (rid_table.h). They
 * are also deliberately absent from app_ble: a drone 60 m up is not a gadget in
 * a Bluetooth list, and the same advertisement must not be counted twice.
 */
#include "app_remoteid.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "app_maps.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "rid_table.h"
#include "svc_scan.h"

/* ------------------------------------------------------------------ i18n */

enum {
    T_NAME, T_COUNT_FMT, T_COUNT_ONE, T_WITH_POS, T_WITH_POS_ONE, T_NO_POS,
    T_EMPTY, T_EMPTY_HINT, T_MAP, T_DETAIL,
    T_G_IDENT, T_G_CLASS, T_G_POS, T_G_ACC,
    T_G_SELFID, T_G_OPERATOR, T_G_RX, T_UATYPE,
    T_IDTYPE, T_TECH, T_SIGNAL, T_SEEN,
    T_AGO_FMT, T_CLASSIF, T_CATEGORY, T_CLASS,
    T_STATUS, T_LAT, T_LON, T_ALT_BARO,
    T_ALT_GEO, T_HEIGHT, T_HEIGHT_REF, T_SPEED_H,
    T_SPEED_V, T_DIRECTION, T_ACC_H, T_ACC_V,
    T_ACC_BARO, T_ACC_SPEED, T_ACC_TIME, T_DESC_TYPE,
    T_DESC, T_OP_ID, T_OP_LOC, T_OP_LAT,
    T_OP_LON, T_OP_ALT, T_OP_TIME, T_OP_AREA,
    T_TECHS_SEEN, T_CHANNEL, T_FIRST_SEEN, T_MSGS,
    T_UNKNOWN, T_UNDECLARED, T_NEW_AIRCRAFT, T_UA_0,
    T_UA_1, T_UA_2, T_UA_3, T_UA_4,
    T_UA_5, T_UA_6, T_UA_7, T_UA_8,
    T_UA_9, T_UA_10, T_UA_11, T_UA_12,
    T_UA_13, T_UA_14, T_UA_15, T_IDT_0,
    T_IDT_1, T_IDT_2, T_IDT_3, T_IDT_4,
    T_ST_0, T_ST_1, T_ST_2, T_ST_3,
    T_ST_4, T_HR_0, T_HR_1, T_CAT_0,
    T_CAT_1, T_CAT_2, T_CAT_3, T_DT_0,
    T_DT_1, T_DT_2, T_OL_0, T_OL_1,
    T_OL_2,
    T_STR_COUNT,
};

static const char *const STR[OS_LANG_COUNT][T_STR_COUNT] = {
    [OS_LANG_EN] = {
        [T_NAME] = "Remote ID",
        [T_COUNT_FMT] = "%d aircraft",
        [T_COUNT_ONE] = "1 aircraft",
        [T_WITH_POS] = "%d with position",
        [T_WITH_POS_ONE] = "1 with position",
        [T_NO_POS] = "no position yet",
        [T_EMPTY] = "No aircraft",
        [T_EMPTY_HINT] = "Remote ID is only broadcast while an aircraft is powered on and nearby.",
        [T_MAP] = "Map",
        [T_DETAIL] = "Aircraft",
        [T_G_IDENT] = "Identification",
        [T_G_CLASS] = "Classification",
        [T_G_POS] = "Position and movement",
        [T_G_ACC] = "Accuracy",
        [T_G_SELFID] = "Self ID",
        [T_G_OPERATOR] = "Operator",
        [T_G_RX] = "Reception",
        [T_UATYPE] = "Aircraft type",
        [T_IDTYPE] = "ID type",
        [T_TECH] = "Technology",
        [T_SIGNAL] = "Signal",
        [T_SEEN] = "Last seen",
        [T_AGO_FMT] = "%lu s ago",
        [T_CLASSIF] = "Classification",
        [T_CATEGORY] = "Category",
        [T_CLASS] = "Class",
        [T_STATUS] = "Flight status",
        [T_LAT] = "Latitude",
        [T_LON] = "Longitude",
        [T_ALT_BARO] = "Barometric altitude",
        [T_ALT_GEO] = "Geodetic altitude",
        [T_HEIGHT] = "Height (AGL)",
        [T_HEIGHT_REF] = "Height reference",
        [T_SPEED_H] = "Horizontal speed",
        [T_SPEED_V] = "Vertical speed",
        [T_DIRECTION] = "Heading",
        [T_ACC_H] = "Horizontal",
        [T_ACC_V] = "Vertical",
        [T_ACC_BARO] = "Barometric",
        [T_ACC_SPEED] = "Speed",
        [T_ACC_TIME] = "Timestamp",
        [T_DESC_TYPE] = "Description type",
        [T_DESC] = "Description",
        [T_OP_ID] = "Operator ID",
        [T_OP_LOC] = "Location type",
        [T_OP_LAT] = "Operator latitude",
        [T_OP_LON] = "Operator longitude",
        [T_OP_ALT] = "Operator altitude",
        [T_OP_TIME] = "Message time",
        [T_OP_AREA] = "Operation area",
        [T_TECHS_SEEN] = "Technologies seen",
        [T_CHANNEL] = "Channel",
        [T_FIRST_SEEN] = "First seen",
        [T_MSGS] = "Messages",
        [T_UNKNOWN] = "unknown",
        [T_UNDECLARED] = "not declared",
        [T_NEW_AIRCRAFT] = "New aircraft",
        [T_UA_0] = "None/undeclared",
        [T_UA_1] = "Aeroplane",
        [T_UA_2] = "Helicopter/Multirotor",
        [T_UA_3] = "Gyroplane",
        [T_UA_4] = "Hybrid lift",
        [T_UA_5] = "Ornithopter",
        [T_UA_6] = "Glider",
        [T_UA_7] = "Kite",
        [T_UA_8] = "Free balloon",
        [T_UA_9] = "Captive balloon",
        [T_UA_10] = "Airship",
        [T_UA_11] = "Parachute",
        [T_UA_12] = "Rocket",
        [T_UA_13] = "Tethered powered",
        [T_UA_14] = "Ground obstacle",
        [T_UA_15] = "Other",
        [T_IDT_0] = "None",
        [T_IDT_1] = "Serial number",
        [T_IDT_2] = "CAA registration",
        [T_IDT_3] = "UTM assigned UUID",
        [T_IDT_4] = "Session ID",
        [T_ST_0] = "Undeclared",
        [T_ST_1] = "On ground",
        [T_ST_2] = "Airborne",
        [T_ST_3] = "Emergency",
        [T_ST_4] = "System failure",
        [T_HR_0] = "Above take-off",
        [T_HR_1] = "Above ground",
        [T_CAT_0] = "Undeclared",
        [T_CAT_1] = "Open",
        [T_CAT_2] = "Specific",
        [T_CAT_3] = "Certified",
        [T_DT_0] = "Text",
        [T_DT_1] = "Emergency",
        [T_DT_2] = "Extended status",
        [T_OL_0] = "Take-off",
        [T_OL_1] = "Live GNSS",
        [T_OL_2] = "Fixed",
    },
    [OS_LANG_ES] = {
        [T_NAME] = "Remote ID",
        [T_COUNT_FMT] = "%d aeronaves",
        [T_COUNT_ONE] = "1 aeronave",
        [T_WITH_POS] = "%d con posición",
        [T_WITH_POS_ONE] = "1 con posición",
        [T_NO_POS] = "sin posición todavía",
        [T_EMPTY] = "Ninguna aeronave",
        [T_EMPTY_HINT] = "Remote ID solo se emite mientras una aeronave está encendida y cerca.",
        [T_MAP] = "Mapa",
        [T_DETAIL] = "Aeronave",
        [T_G_IDENT] = "Identificación",
        [T_G_CLASS] = "Clasificación",
        [T_G_POS] = "Posición y movimiento",
        [T_G_ACC] = "Precisión",
        [T_G_SELFID] = "Self ID",
        [T_G_OPERATOR] = "Operador",
        [T_G_RX] = "Recepción",
        [T_UATYPE] = "Tipo de aeronave",
        [T_IDTYPE] = "Tipo de ID",
        [T_TECH] = "Tecnología",
        [T_SIGNAL] = "Señal",
        [T_SEEN] = "Visto por última vez",
        [T_AGO_FMT] = "hace %lu s",
        [T_CLASSIF] = "Clasificación",
        [T_CATEGORY] = "Categoría",
        [T_CLASS] = "Clase",
        [T_STATUS] = "Estado de vuelo",
        [T_LAT] = "Latitud",
        [T_LON] = "Longitud",
        [T_ALT_BARO] = "Altitud barométrica",
        [T_ALT_GEO] = "Altitud geodésica",
        [T_HEIGHT] = "Altura (AGL)",
        [T_HEIGHT_REF] = "Referencia de altura",
        [T_SPEED_H] = "Vel. horizontal",
        [T_SPEED_V] = "Vel. vertical",
        [T_DIRECTION] = "Rumbo",
        [T_ACC_H] = "Horizontal",
        [T_ACC_V] = "Vertical",
        [T_ACC_BARO] = "Barométrica",
        [T_ACC_SPEED] = "Velocidad",
        [T_ACC_TIME] = "Tiempo",
        [T_DESC_TYPE] = "Tipo de descripción",
        [T_DESC] = "Descripción",
        [T_OP_ID] = "ID operador",
        [T_OP_LOC] = "Tipo de ubicación",
        [T_OP_LAT] = "Latitud del operador",
        [T_OP_LON] = "Longitud del operador",
        [T_OP_ALT] = "Altitud del operador",
        [T_OP_TIME] = "Hora del mensaje",
        [T_OP_AREA] = "Zona de operación",
        [T_TECHS_SEEN] = "Tecnologías vistas",
        [T_CHANNEL] = "Canal",
        [T_FIRST_SEEN] = "Visto por primera vez",
        [T_MSGS] = "Mensajes",
        [T_UNKNOWN] = "desconocido",
        [T_UNDECLARED] = "no declarada",
        [T_NEW_AIRCRAFT] = "Nueva aeronave",
        [T_UA_0] = "Ninguno/no declarado",
        [T_UA_1] = "Avión",
        [T_UA_2] = "Helicóptero/Multirotor",
        [T_UA_3] = "Girocóptero",
        [T_UA_4] = "Sustentación híbrida",
        [T_UA_5] = "Ornitóptero",
        [T_UA_6] = "Planeador",
        [T_UA_7] = "Cometa",
        [T_UA_8] = "Globo libre",
        [T_UA_9] = "Globo cautivo",
        [T_UA_10] = "Dirigible",
        [T_UA_11] = "Paracaídas",
        [T_UA_12] = "Cohete",
        [T_UA_13] = "Cautivo motorizado",
        [T_UA_14] = "Obstáculo en tierra",
        [T_UA_15] = "Otro",
        [T_IDT_0] = "Ninguno",
        [T_IDT_1] = "Número de serie",
        [T_IDT_2] = "Registro CAA",
        [T_IDT_3] = "UUID asignado por UTM",
        [T_IDT_4] = "ID de sesión",
        [T_ST_0] = "No declarado",
        [T_ST_1] = "En tierra",
        [T_ST_2] = "En vuelo",
        [T_ST_3] = "Emergencia",
        [T_ST_4] = "Fallo del sistema",
        [T_HR_0] = "Sobre el despegue",
        [T_HR_1] = "Sobre el suelo",
        [T_CAT_0] = "No declarada",
        [T_CAT_1] = "Abierta",
        [T_CAT_2] = "Específica",
        [T_CAT_3] = "Certificada",
        [T_DT_0] = "Texto",
        [T_DT_1] = "Emergencia",
        [T_DT_2] = "Estado extendido",
        [T_OL_0] = "Despegue",
        [T_OL_1] = "GNSS en vivo",
        [T_OL_2] = "Fija",
    },
    [OS_LANG_FR] = {
        [T_NAME] = "Remote ID",
        [T_COUNT_FMT] = "%d aéronefs",
        [T_COUNT_ONE] = "1 aéronef",
        [T_WITH_POS] = "%d avec position",
        [T_WITH_POS_ONE] = "1 avec position",
        [T_NO_POS] = "pas encore de position",
        [T_EMPTY] = "Aucun aéronef",
        [T_EMPTY_HINT] = "Le Remote ID n'est émis que si un aéronef est allumé et proche.",
        [T_MAP] = "Carte",
        [T_DETAIL] = "Aéronef",
        [T_G_IDENT] = "Identification",
        [T_G_CLASS] = "Classification",
        [T_G_POS] = "Position et mouvement",
        [T_G_ACC] = "Précision",
        [T_G_SELFID] = "Self ID",
        [T_G_OPERATOR] = "Opérateur",
        [T_G_RX] = "Réception",
        [T_UATYPE] = "Type d'aéronef",
        [T_IDTYPE] = "Type d'ID",
        [T_TECH] = "Technologie",
        [T_SIGNAL] = "Signal",
        [T_SEEN] = "Vu en dernier",
        [T_AGO_FMT] = "il y a %lu s",
        [T_CLASSIF] = "Classification",
        [T_CATEGORY] = "Catégorie",
        [T_CLASS] = "Classe",
        [T_STATUS] = "État de vol",
        [T_LAT] = "Latitude",
        [T_LON] = "Longitude",
        [T_ALT_BARO] = "Altitude barométrique",
        [T_ALT_GEO] = "Altitude géodésique",
        [T_HEIGHT] = "Hauteur (AGL)",
        [T_HEIGHT_REF] = "Référence de hauteur",
        [T_SPEED_H] = "Vitesse horizontale",
        [T_SPEED_V] = "Vitesse verticale",
        [T_DIRECTION] = "Cap",
        [T_ACC_H] = "Horizontale",
        [T_ACC_V] = "Verticale",
        [T_ACC_BARO] = "Barométrique",
        [T_ACC_SPEED] = "Vitesse",
        [T_ACC_TIME] = "Horodatage",
        [T_DESC_TYPE] = "Type de description",
        [T_DESC] = "Description",
        [T_OP_ID] = "ID opérateur",
        [T_OP_LOC] = "Type de position",
        [T_OP_LAT] = "Latitude opérateur",
        [T_OP_LON] = "Longitude opérateur",
        [T_OP_ALT] = "Altitude opérateur",
        [T_OP_TIME] = "Heure du message",
        [T_OP_AREA] = "Zone d'opération",
        [T_TECHS_SEEN] = "Technologies vues",
        [T_CHANNEL] = "Canal",
        [T_FIRST_SEEN] = "Vu en premier",
        [T_MSGS] = "Messages",
        [T_UNKNOWN] = "inconnu",
        [T_UNDECLARED] = "non déclarée",
        [T_NEW_AIRCRAFT] = "Nouvel aéronef",
        [T_UA_0] = "Aucun/non déclaré",
        [T_UA_1] = "Avion",
        [T_UA_2] = "Hélicoptère/Multirotor",
        [T_UA_3] = "Gyroplane",
        [T_UA_4] = "Portance hybride",
        [T_UA_5] = "Ornithoptère",
        [T_UA_6] = "Planeur",
        [T_UA_7] = "Cerf-volant",
        [T_UA_8] = "Ballon libre",
        [T_UA_9] = "Ballon captif",
        [T_UA_10] = "Dirigeable",
        [T_UA_11] = "Parachute",
        [T_UA_12] = "Fusée",
        [T_UA_13] = "Captif motorisé",
        [T_UA_14] = "Obstacle au sol",
        [T_UA_15] = "Autre",
        [T_IDT_0] = "Aucun",
        [T_IDT_1] = "Numéro de série",
        [T_IDT_2] = "Immatriculation AAC",
        [T_IDT_3] = "UUID attribué par UTM",
        [T_IDT_4] = "ID de session",
        [T_ST_0] = "Non déclaré",
        [T_ST_1] = "Au sol",
        [T_ST_2] = "En vol",
        [T_ST_3] = "Urgence",
        [T_ST_4] = "Panne système",
        [T_HR_0] = "Au-dessus du décollage",
        [T_HR_1] = "Au-dessus du sol",
        [T_CAT_0] = "Non déclarée",
        [T_CAT_1] = "Ouverte",
        [T_CAT_2] = "Spécifique",
        [T_CAT_3] = "Certifiée",
        [T_DT_0] = "Texte",
        [T_DT_1] = "Urgence",
        [T_DT_2] = "État étendu",
        [T_OL_0] = "Décollage",
        [T_OL_1] = "GNSS en direct",
        [T_OL_2] = "Fixe",
    },
    [OS_LANG_DE] = {
        [T_NAME] = "Remote ID",
        [T_COUNT_FMT] = "%d Luftfahrzeuge",
        [T_COUNT_ONE] = "1 Luftfahrzeug",
        [T_WITH_POS] = "%d mit Position",
        [T_WITH_POS_ONE] = "1 mit Position",
        [T_NO_POS] = "noch keine Position",
        [T_EMPTY] = "Keine Luftfahrzeuge",
        [T_EMPTY_HINT] = "Remote ID wird nur gesendet, solange ein Luftfahrzeug eingeschaltet und in der Nähe ist.",
        [T_MAP] = "Karte",
        [T_DETAIL] = "Luftfahrzeug",
        [T_G_IDENT] = "Erkennung",
        [T_G_CLASS] = "Klassifizierung",
        [T_G_POS] = "Position und Bewegung",
        [T_G_ACC] = "Genauigkeit",
        [T_G_SELFID] = "Self ID",
        [T_G_OPERATOR] = "Betreiber",
        [T_G_RX] = "Empfang",
        [T_UATYPE] = "Luftfahrzeugtyp",
        [T_IDTYPE] = "ID-Typ",
        [T_TECH] = "Technologie",
        [T_SIGNAL] = "Signal",
        [T_SEEN] = "Zuletzt gesehen",
        [T_AGO_FMT] = "vor %lu s",
        [T_CLASSIF] = "Klassifizierung",
        [T_CATEGORY] = "Kategorie",
        [T_CLASS] = "Klasse",
        [T_STATUS] = "Flugstatus",
        [T_LAT] = "Breitengrad",
        [T_LON] = "Längengrad",
        [T_ALT_BARO] = "Barometrische Höhe",
        [T_ALT_GEO] = "Geodätische Höhe",
        [T_HEIGHT] = "Höhe (AGL)",
        [T_HEIGHT_REF] = "Höhenreferenz",
        [T_SPEED_H] = "Horizontalgeschwindigkeit",
        [T_SPEED_V] = "Vertikalgeschwindigkeit",
        [T_DIRECTION] = "Kurs",
        [T_ACC_H] = "Horizontal",
        [T_ACC_V] = "Vertikal",
        [T_ACC_BARO] = "Barometrisch",
        [T_ACC_SPEED] = "Geschwindigkeit",
        [T_ACC_TIME] = "Zeitstempel",
        [T_DESC_TYPE] = "Beschreibungstyp",
        [T_DESC] = "Beschreibung",
        [T_OP_ID] = "Betreiber-ID",
        [T_OP_LOC] = "Standorttyp",
        [T_OP_LAT] = "Betreiber-Breitengrad",
        [T_OP_LON] = "Betreiber-Längengrad",
        [T_OP_ALT] = "Betreiber-Höhe",
        [T_OP_TIME] = "Nachrichtenzeit",
        [T_OP_AREA] = "Einsatzgebiet",
        [T_TECHS_SEEN] = "Gesehene Technologien",
        [T_CHANNEL] = "Kanal",
        [T_FIRST_SEEN] = "Zuerst gesehen",
        [T_MSGS] = "Nachrichten",
        [T_UNKNOWN] = "unbekannt",
        [T_UNDECLARED] = "nicht angegeben",
        [T_NEW_AIRCRAFT] = "Neues Luftfahrzeug",
        [T_UA_0] = "Keiner/nicht angegeben",
        [T_UA_1] = "Flugzeug",
        [T_UA_2] = "Hubschrauber/Multicopter",
        [T_UA_3] = "Gyrokopter",
        [T_UA_4] = "Hybridauftrieb",
        [T_UA_5] = "Ornithopter",
        [T_UA_6] = "Segelflugzeug",
        [T_UA_7] = "Drachen",
        [T_UA_8] = "Freiballon",
        [T_UA_9] = "Fesselballon",
        [T_UA_10] = "Luftschiff",
        [T_UA_11] = "Fallschirm",
        [T_UA_12] = "Rakete",
        [T_UA_13] = "Angebunden motorisiert",
        [T_UA_14] = "Bodenhindernis",
        [T_UA_15] = "Andere",
        [T_IDT_0] = "Keiner",
        [T_IDT_1] = "Seriennummer",
        [T_IDT_2] = "CAA-Registrierung",
        [T_IDT_3] = "UTM-zugewiesene UUID",
        [T_IDT_4] = "Sitzungs-ID",
        [T_ST_0] = "Nicht angegeben",
        [T_ST_1] = "Am Boden",
        [T_ST_2] = "In der Luft",
        [T_ST_3] = "Notfall",
        [T_ST_4] = "Systemausfall",
        [T_HR_0] = "Über Startpunkt",
        [T_HR_1] = "Über Grund",
        [T_CAT_0] = "Nicht angegeben",
        [T_CAT_1] = "Offen",
        [T_CAT_2] = "Speziell",
        [T_CAT_3] = "Zertifiziert",
        [T_DT_0] = "Text",
        [T_DT_1] = "Notfall",
        [T_DT_2] = "Erweiterter Status",
        [T_OL_0] = "Startpunkt",
        [T_OL_1] = "Live-GNSS",
        [T_OL_2] = "Fest",
    },
    [OS_LANG_IT] = {
        [T_NAME] = "Remote ID",
        [T_COUNT_FMT] = "%d aeromobili",
        [T_COUNT_ONE] = "1 aeromobile",
        [T_WITH_POS] = "%d con posizione",
        [T_WITH_POS_ONE] = "1 con posizione",
        [T_NO_POS] = "ancora senza posizione",
        [T_EMPTY] = "Nessun aeromobile",
        [T_EMPTY_HINT] = "Il Remote ID si trasmette solo mentre un aeromobile è acceso e vicino.",
        [T_MAP] = "Mappa",
        [T_DETAIL] = "Aeromobile",
        [T_G_IDENT] = "Identificazione",
        [T_G_CLASS] = "Classificazione",
        [T_G_POS] = "Posizione e movimento",
        [T_G_ACC] = "Precisione",
        [T_G_SELFID] = "Self ID",
        [T_G_OPERATOR] = "Operatore",
        [T_G_RX] = "Ricezione",
        [T_UATYPE] = "Tipo di aeromobile",
        [T_IDTYPE] = "Tipo di ID",
        [T_TECH] = "Tecnologia",
        [T_SIGNAL] = "Segnale",
        [T_SEEN] = "Visto l'ultima volta",
        [T_AGO_FMT] = "%lu s fa",
        [T_CLASSIF] = "Classificazione",
        [T_CATEGORY] = "Categoria",
        [T_CLASS] = "Classe",
        [T_STATUS] = "Stato di volo",
        [T_LAT] = "Latitudine",
        [T_LON] = "Longitudine",
        [T_ALT_BARO] = "Altitudine barometrica",
        [T_ALT_GEO] = "Altitudine geodetica",
        [T_HEIGHT] = "Altezza (AGL)",
        [T_HEIGHT_REF] = "Riferimento altezza",
        [T_SPEED_H] = "Vel. orizzontale",
        [T_SPEED_V] = "Vel. verticale",
        [T_DIRECTION] = "Rotta",
        [T_ACC_H] = "Orizzontale",
        [T_ACC_V] = "Verticale",
        [T_ACC_BARO] = "Barometrica",
        [T_ACC_SPEED] = "Velocità",
        [T_ACC_TIME] = "Tempo",
        [T_DESC_TYPE] = "Tipo di descrizione",
        [T_DESC] = "Descrizione",
        [T_OP_ID] = "ID operatore",
        [T_OP_LOC] = "Tipo di posizione",
        [T_OP_LAT] = "Latitudine operatore",
        [T_OP_LON] = "Longitudine operatore",
        [T_OP_ALT] = "Altitudine operatore",
        [T_OP_TIME] = "Ora del messaggio",
        [T_OP_AREA] = "Area di operazione",
        [T_TECHS_SEEN] = "Tecnologie viste",
        [T_CHANNEL] = "Canale",
        [T_FIRST_SEEN] = "Visto la prima volta",
        [T_MSGS] = "Messaggi",
        [T_UNKNOWN] = "sconosciuto",
        [T_UNDECLARED] = "non dichiarata",
        [T_NEW_AIRCRAFT] = "Nuovo aeromobile",
        [T_UA_0] = "Nessuno/non dichiarato",
        [T_UA_1] = "Aeroplano",
        [T_UA_2] = "Elicottero/Multirotore",
        [T_UA_3] = "Girocottero",
        [T_UA_4] = "Portanza ibrida",
        [T_UA_5] = "Ornitottero",
        [T_UA_6] = "Aliante",
        [T_UA_7] = "Aquilone",
        [T_UA_8] = "Pallone libero",
        [T_UA_9] = "Pallone frenato",
        [T_UA_10] = "Dirigibile",
        [T_UA_11] = "Paracadute",
        [T_UA_12] = "Razzo",
        [T_UA_13] = "Vincolato motorizzato",
        [T_UA_14] = "Ostacolo a terra",
        [T_UA_15] = "Altro",
        [T_IDT_0] = "Nessuno",
        [T_IDT_1] = "Numero di serie",
        [T_IDT_2] = "Registrazione CAA",
        [T_IDT_3] = "UUID assegnato da UTM",
        [T_IDT_4] = "ID di sessione",
        [T_ST_0] = "Non dichiarato",
        [T_ST_1] = "A terra",
        [T_ST_2] = "In volo",
        [T_ST_3] = "Emergenza",
        [T_ST_4] = "Guasto di sistema",
        [T_HR_0] = "Sopra il decollo",
        [T_HR_1] = "Sopra il suolo",
        [T_CAT_0] = "Non dichiarata",
        [T_CAT_1] = "Aperta",
        [T_CAT_2] = "Specifica",
        [T_CAT_3] = "Certificata",
        [T_DT_0] = "Testo",
        [T_DT_1] = "Emergenza",
        [T_DT_2] = "Stato esteso",
        [T_OL_0] = "Decollo",
        [T_OL_1] = "GNSS dal vivo",
        [T_OL_2] = "Fissa",
    },
    [OS_LANG_PT] = {
        [T_NAME] = "Remote ID",
        [T_COUNT_FMT] = "%d aeronaves",
        [T_COUNT_ONE] = "1 aeronave",
        [T_WITH_POS] = "%d com posição",
        [T_WITH_POS_ONE] = "1 com posição",
        [T_NO_POS] = "ainda sem posição",
        [T_EMPTY] = "Nenhuma aeronave",
        [T_EMPTY_HINT] = "O Remote ID só é emitido enquanto uma aeronave está ligada e perto.",
        [T_MAP] = "Mapa",
        [T_DETAIL] = "Aeronave",
        [T_G_IDENT] = "Identificação",
        [T_G_CLASS] = "Classificação",
        [T_G_POS] = "Posição e movimento",
        [T_G_ACC] = "Precisão",
        [T_G_SELFID] = "Self ID",
        [T_G_OPERATOR] = "Operador",
        [T_G_RX] = "Receção",
        [T_UATYPE] = "Tipo de aeronave",
        [T_IDTYPE] = "Tipo de ID",
        [T_TECH] = "Tecnologia",
        [T_SIGNAL] = "Sinal",
        [T_SEEN] = "Visto pela última vez",
        [T_AGO_FMT] = "há %lu s",
        [T_CLASSIF] = "Classificação",
        [T_CATEGORY] = "Categoria",
        [T_CLASS] = "Classe",
        [T_STATUS] = "Estado de voo",
        [T_LAT] = "Latitude",
        [T_LON] = "Longitude",
        [T_ALT_BARO] = "Altitude barométrica",
        [T_ALT_GEO] = "Altitude geodésica",
        [T_HEIGHT] = "Altura (AGL)",
        [T_HEIGHT_REF] = "Referência de altura",
        [T_SPEED_H] = "Vel. horizontal",
        [T_SPEED_V] = "Vel. vertical",
        [T_DIRECTION] = "Rumo",
        [T_ACC_H] = "Horizontal",
        [T_ACC_V] = "Vertical",
        [T_ACC_BARO] = "Barométrica",
        [T_ACC_SPEED] = "Velocidade",
        [T_ACC_TIME] = "Tempo",
        [T_DESC_TYPE] = "Tipo de descrição",
        [T_DESC] = "Descrição",
        [T_OP_ID] = "ID operador",
        [T_OP_LOC] = "Tipo de localização",
        [T_OP_LAT] = "Latitude do operador",
        [T_OP_LON] = "Longitude do operador",
        [T_OP_ALT] = "Altitude do operador",
        [T_OP_TIME] = "Hora da mensagem",
        [T_OP_AREA] = "Zona de operação",
        [T_TECHS_SEEN] = "Tecnologias vistas",
        [T_CHANNEL] = "Canal",
        [T_FIRST_SEEN] = "Visto pela primeira vez",
        [T_MSGS] = "Mensagens",
        [T_UNKNOWN] = "desconhecido",
        [T_UNDECLARED] = "não declarada",
        [T_NEW_AIRCRAFT] = "Nova aeronave",
        [T_UA_0] = "Nenhum/não declarado",
        [T_UA_1] = "Avião",
        [T_UA_2] = "Helicóptero/Multirrotor",
        [T_UA_3] = "Girocóptero",
        [T_UA_4] = "Sustentação híbrida",
        [T_UA_5] = "Ornitóptero",
        [T_UA_6] = "Planador",
        [T_UA_7] = "Papagaio",
        [T_UA_8] = "Balão livre",
        [T_UA_9] = "Balão cativo",
        [T_UA_10] = "Dirigível",
        [T_UA_11] = "Paraquedas",
        [T_UA_12] = "Foguete",
        [T_UA_13] = "Cativo motorizado",
        [T_UA_14] = "Obstáculo no solo",
        [T_UA_15] = "Outro",
        [T_IDT_0] = "Nenhum",
        [T_IDT_1] = "Número de série",
        [T_IDT_2] = "Registo CAA",
        [T_IDT_3] = "UUID atribuído por UTM",
        [T_IDT_4] = "ID de sessão",
        [T_ST_0] = "Não declarado",
        [T_ST_1] = "Em terra",
        [T_ST_2] = "Em voo",
        [T_ST_3] = "Emergência",
        [T_ST_4] = "Falha do sistema",
        [T_HR_0] = "Sobre a descolagem",
        [T_HR_1] = "Sobre o solo",
        [T_CAT_0] = "Não declarada",
        [T_CAT_1] = "Aberta",
        [T_CAT_2] = "Específica",
        [T_CAT_3] = "Certificada",
        [T_DT_0] = "Texto",
        [T_DT_1] = "Emergência",
        [T_DT_2] = "Estado alargado",
        [T_OL_0] = "Descolagem",
        [T_OL_1] = "GNSS ao vivo",
        [T_OL_2] = "Fixa",
    },
};

static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *rid_name(void) { return T(T_NAME); }

/* Render an ODID enum, refusing to invent a value it does not have. Every one
 * of these arrives from a stranger's transmitter, so a value outside the
 * standard is possible and must read as unknown rather than index off the end
 * of the table. */
static const char *enum_str(int base, int count, int v)
{
    if (v < 0 || v >= count) return T(T_UNKNOWN);
    return T(base + v);
}
static const char *ua_type_str(int v)   { return enum_str(T_UA_0, 16, v); }
static const char *id_type_str(int v)   { return enum_str(T_IDT_0, 5, v); }
static const char *status_str(int v)    { return enum_str(T_ST_0, 5, v); }
static const char *height_ref_str(int v){ return enum_str(T_HR_0, 2, v); }
static const char *category_str(int v)  { return enum_str(T_CAT_0, 4, v); }
static const char *desc_type_str(int v) { return enum_str(T_DT_0, 3, v); }
static const char *op_loc_str(int v)    { return enum_str(T_OL_0, 3, v); }

/* ----------------------------------------------------------------- state */

static lv_obj_t   *s_root, *s_list, *s_count;
static lv_timer_t *s_tick;
static bool        s_was_wide;
static char        s_detail_id[ODID_ID_SIZE + 1];

/* One row per aircraft, reconciled rather than rebuilt — the same rule app_ble
 * had to learn: destroying rows under a finger loses both the tap and the
 * scroll position. */
typedef struct {
    char      uas_id[ODID_ID_SIZE + 1];
    lv_obj_t *row, *title, *tags, *right_top, *right_bot;
    bool      live;
} rrow_t;
static rrow_t  s_rows[RID_MAX];
static size_t  s_row_n;
static lv_obj_t *s_empty;

static char dec_sep(void) { return os_i18n_lang() == OS_LANG_EN ? '.' : ','; }

/* A coordinate with the language's own decimal mark. printf gives a period
 * whatever the locale, and the rest of this OS uses a comma in five of six
 * languages. */
static void fmt_coord(char *out, size_t cap, double v)
{
    snprintf(out, cap, "%.6f", v);
    if (dec_sep() != '.') for (char *p = out; *p; p++) if (*p == '.') *p = dec_sep();
}
static void fmt_1dp(char *out, size_t cap, double v, const char *unit)
{
    snprintf(out, cap, "%.1f %s", v, unit);
    if (dec_sep() != '.') for (char *p = out; *p; p++) if (*p == '.') *p = dec_sep();
}

/* The accuracy enums are ranges, not numbers, and the standard's ladder is not
 * uniform. Rendering them from a table keeps "< 3 m" out of the translations —
 * a metre is a metre in all six languages. */
static const char *horiz_acc_str(int v)
{
    static const char *const M[] = {"", "< 18,5 km", "< 7,4 km", "< 3,7 km", "< 1,85 km",
        "< 926 m", "< 555 m", "< 185 m", "< 92 m", "< 30 m", "< 10 m", "< 3 m", "< 1 m"};
    return (v > 0 && v < 13) ? M[v] : "—";
}
static const char *vert_acc_str(int v)
{
    static const char *const M[] = {"", "< 150 m", "< 45 m", "< 25 m", "< 10 m", "< 3 m", "< 1 m"};
    return (v > 0 && v < 7) ? M[v] : "—";
}
static const char *speed_acc_str(int v)
{
    static const char *const M[] = {"", "< 10 m/s", "< 3 m/s", "< 1 m/s", "< 0,3 m/s"};
    return (v > 0 && v < 5) ? M[v] : "—";
}
static const char *time_acc_str(int v)
{
    static char b[16];
    if (v <= 0 || v > 15) return "—";
    snprintf(b, sizeof b, "< %d%c%d s", v / 10, dec_sep(), v % 10);
    return b;
}

/* ---------------------------------------------------------- small pieces */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    /* lv_obj_create hands out CLICKABLE by default, and a clickable child eats
     * the press its parent wanted. app_ble lost most of its taps to this. */
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *group(lv_obj_t *parent, const char *title)
{
    lv_obj_t *h = lv_label_create(parent);
    lv_label_set_text(h, title);
    lv_obj_set_style_text_color(h, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_pad_left(h, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_top(h, 10, LV_PART_MAIN);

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

static lv_obj_t *kv(lv_obj_t *parent, const char *k, const char *v, uint32_t color)
{
    lv_obj_t *row = plain(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *kl = lv_label_create(row);
    lv_label_set_text(kl, k);
    lv_obj_set_style_text_color(kl, lv_color_hex(0x8a949e), LV_PART_MAIN);

    lv_obj_t *vl = lv_label_create(row);
    lv_label_set_text(vl, v);
    lv_obj_set_style_text_color(vl, lv_color_hex(color), LV_PART_MAIN);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(vl, 1);
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    return vl;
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

/* --------------------------------------------------------------- detail */

static lv_obj_t *s_detail_root;
static void detail_build(lv_obj_t *root);
static uint8_t detail_shape(const rid_aircraft_t *a);

static double s_map_lat, s_map_lon;

/* The detail is live: an aircraft in flight changes every second, and a screen
 * that froze at the moment it was opened would be quietly wrong. Rebuilding it
 * each tick would throw away the scroll position — the complaint app_ble's list
 * already earned — so the labels that change are kept and their text replaced.
 *
 * Only the values that a Location message moves are here. The identity, the
 * classification and the operator do not change while an aircraft is in the
 * air. */
static lv_obj_t *s_v_status, *s_v_lat, *s_v_lon, *s_v_baro, *s_v_geo,
                *s_v_height, *s_v_sh, *s_v_sv, *s_v_dir, *s_v_rssi,
                *s_v_msgs, *s_v_seen;
static lv_timer_t *s_detail_tick;
static uint8_t     s_detail_shape;   /* which groups were built */

static void map_open(lv_event_t *ev)
{
    LV_UNUSED(ev);
    os_haptic_tick();
    app_maps_focus(s_map_lat, s_map_lon, s_detail_id);
    os_app_open("maps");
}

static void detail_build(lv_obj_t *root)
{
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 4, LV_PART_MAIN);

    const rid_table_t *t = svc_scan_aircraft();
    const rid_aircraft_t *a = NULL;
    for (size_t i = 0; i < t->n; i++) {
        char key[ODID_ID_SIZE + 1];
        rid_key(&t->e[i], key, sizeof key);
        if (strcmp(key, s_detail_id) == 0) { a = &t->e[i]; break; }
    }

    if (!a) {
        /* It aged out while the detail was open. Say so rather than freezing a
         * copy of what it used to be. */
        note(root, T(T_EMPTY), 0x1c2128, 0x8a949e);
        return;
    }

    char buf[96];
    lv_obj_t *title = lv_label_create(root);
    if (a->uas_id[0]) {
        lv_label_set_text(title, a->uas_id);
    } else {
        /* Same rule as the list: an aircraft heard only through a Location
         * message has no identity yet, and its address is more use than the
         * word "unknown". The two screens disagreed until this was fixed. */
        snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X",
                 a->addr[0], a->addr[1], a->addr[2], a->addr[3], a->addr[4], a->addr[5]);
        lv_label_set_text(title, buf);
    }
    lv_obj_set_style_text_font(title, &aether_display_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title, LV_PCT(100));

    if (a->has_addr) {
        snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X · %lu %s",
                 a->addr[0], a->addr[1], a->addr[2], a->addr[3], a->addr[4], a->addr[5],
                 (unsigned long)a->msg_count, T(T_MSGS));
        lv_obj_t *sub = lv_label_create(root);
        lv_label_set_text(sub, buf);
        lv_obj_set_style_text_color(sub, lv_color_hex(0x6b7480), LV_PART_MAIN);
    }

    const ODID_UAS_Data *o = &a->odid;

    /* --- identification --- */
    lv_obj_t *g = group(root, T(T_G_IDENT));
    if (o->BasicIDValid[0]) {
        kv(g, T(T_UATYPE), ua_type_str(o->BasicID[0].UAType), 0xe6edf3);
        kv(g, T(T_IDTYPE), id_type_str(o->BasicID[0].IDType), 0xe6edf3);
    }
    kv(g, T(T_TECH), odid_tech_name((odid_tech_t)a->tech), 0xc4b5fd);
    snprintf(buf, sizeof buf, "%d dBm", a->rssi);
    s_v_rssi = kv(g, T(T_SIGNAL), buf, a->rssi > -60 ? 0x3fb950 : 0xe6edf3);

    /* --- classification, only when the aircraft declared one --- */
    if (o->SystemValid && o->System.ClassificationType == ODID_CLASSIFICATION_TYPE_EU) {
        g = group(root, T(T_G_CLASS));
        kv(g, T(T_CLASSIF), "EU", 0xe6edf3);
        kv(g, T(T_CATEGORY), category_str(o->System.CategoryEU), 0xe6edf3);
        if (o->System.ClassEU > 0) {
            snprintf(buf, sizeof buf, "%s %d", T(T_CLASS), o->System.ClassEU - 1);
            kv(g, T(T_CLASS), buf, 0xe6edf3);
        }
    }

    /* --- position and movement --- */
    if (o->LocationValid) {
        g = group(root, T(T_G_POS));
        s_v_status = kv(g, T(T_STATUS), status_str(o->Location.Status),
           o->Location.Status == ODID_STATUS_AIRBORNE ? 0x7ee2a0 :
           o->Location.Status == ODID_STATUS_EMERGENCY ? 0xff9d9d : 0xe6edf3);
        fmt_coord(buf, sizeof buf, o->Location.Latitude);  s_v_lat = kv(g, T(T_LAT), buf, 0xe6edf3);
        fmt_coord(buf, sizeof buf, o->Location.Longitude); s_v_lon = kv(g, T(T_LON), buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.AltitudeBaro, "m"); s_v_baro = kv(g, T(T_ALT_BARO), buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.AltitudeGeo, "m");  s_v_geo = kv(g, T(T_ALT_GEO), buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.Height, "m");       s_v_height = kv(g, T(T_HEIGHT), buf, 0xe6edf3);
        kv(g, T(T_HEIGHT_REF), height_ref_str(o->Location.HeightType), 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.SpeedHorizontal, "m/s"); s_v_sh = kv(g, T(T_SPEED_H), buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.SpeedVertical, "m/s");   s_v_sv = kv(g, T(T_SPEED_V), buf, 0xe6edf3);
        snprintf(buf, sizeof buf, "%d°", (int)(o->Location.Direction + 0.5f));
        s_v_dir = kv(g, T(T_DIRECTION), buf, 0xe6edf3);

        /* --- accuracy --- */
        g = group(root, T(T_G_ACC));
        kv(g, T(T_ACC_H), horiz_acc_str(o->Location.HorizAccuracy), 0xe6edf3);
        kv(g, T(T_ACC_V), vert_acc_str(o->Location.VertAccuracy), 0xe6edf3);
        kv(g, T(T_ACC_BARO), vert_acc_str(o->Location.BaroAccuracy), 0xe6edf3);
        kv(g, T(T_ACC_SPEED), speed_acc_str(o->Location.SpeedAccuracy), 0xe6edf3);
        kv(g, T(T_ACC_TIME), time_acc_str(o->Location.TSAccuracy), 0xe6edf3);
    }

    /* --- self id --- */
    if (o->SelfIDValid) {
        g = group(root, T(T_G_SELFID));
        kv(g, T(T_DESC_TYPE), desc_type_str(o->SelfID.DescType), 0xe6edf3);
        kv(g, T(T_DESC), o->SelfID.Desc, 0xe6edf3);
    }

    /* --- operator --- */
    if (o->OperatorIDValid || o->SystemValid) {
        g = group(root, T(T_G_OPERATOR));
        if (o->OperatorIDValid) kv(g, T(T_OP_ID), o->OperatorID.OperatorId, 0xe6edf3);
        if (o->SystemValid) {
            kv(g, T(T_OP_LOC), op_loc_str(o->System.OperatorLocationType), 0xe6edf3);
            fmt_coord(buf, sizeof buf, o->System.OperatorLatitude);
            kv(g, T(T_OP_LAT), buf, 0xe6edf3);
            fmt_coord(buf, sizeof buf, o->System.OperatorLongitude);
            kv(g, T(T_OP_LON), buf, 0xe6edf3);
            fmt_1dp(buf, sizeof buf, o->System.OperatorAltitudeGeo, "m");
            kv(g, T(T_OP_ALT), buf, 0xe6edf3);
            if (o->System.AreaCount > 1) {
                snprintf(buf, sizeof buf, "%u", (unsigned)o->System.AreaCount);
                kv(g, T(T_OP_AREA), buf, 0xe6edf3);
            } else {
                kv(g, T(T_OP_AREA), T(T_UNDECLARED), 0x6b7480);
            }
        }
    }

    /* --- reception: what we know because we heard it, not because it said so */
    g = group(root, T(T_G_RX));
    buf[0] = '\0';
    for (int i = 0; i < ODID_TECH_COUNT; i++) {
        if (!(a->tech_seen & (1u << i))) continue;
        if (buf[0]) strncat(buf, ", ", sizeof buf - strlen(buf) - 1);
        strncat(buf, odid_tech_name((odid_tech_t)i), sizeof buf - strlen(buf) - 1);
    }
    kv(g, T(T_TECHS_SEEN), buf[0] ? buf : T(T_UNKNOWN), 0xe6edf3);
    if (a->channel) {
        snprintf(buf, sizeof buf, "%u", (unsigned)a->channel);
        kv(g, T(T_CHANNEL), buf, 0xe6edf3);
    }
    snprintf(buf, sizeof buf, "%lu", (unsigned long)a->msg_count);
    s_v_msgs = kv(g, T(T_MSGS), buf, 0xe6edf3);

    /* Handing the aircraft to Maps rather than drawing a second map here: the
     * one that exists already has the tiles, the pan and the zoom. Offered only
     * when there is a position to centre on. */
    if (rid_has_position(a)) {
        static double s_go_lat, s_go_lon;
        s_go_lat = o->Location.Latitude;
        s_go_lon = o->Location.Longitude;
        lv_obj_t *b = lv_button_create(root);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_height(b, 50);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x1f3b63), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, map_open, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bl = lv_label_create(b);
        lv_label_set_text(bl, T(T_MAP));
        lv_obj_set_style_text_color(bl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
        lv_obj_center(bl);
        s_map_lat = s_go_lat;
        s_map_lon = s_go_lon;
    }

    s_detail_shape = detail_shape(a);
}


/* Which groups a build produced. If the SHAPE changes — the first Location
 * arrives and a whole section appears — the values cannot simply be replaced
 * and the view is rebuilt, keeping the scroll offset. That is rare; a moving
 * aircraft is every second. */
static uint8_t detail_shape(const rid_aircraft_t *a)
{
    const ODID_UAS_Data *o = &a->odid;
    return (uint8_t)((o->BasicIDValid[0] ? 1 : 0) | (o->LocationValid ? 2 : 0) |
                     (o->SelfIDValid ? 4 : 0) | (o->SystemValid ? 8 : 0) |
                     (o->OperatorIDValid ? 16 : 0));
}

static const rid_aircraft_t *detail_find(void)
{
    const rid_table_t *t = svc_scan_aircraft();
    for (size_t i = 0; i < t->n; i++) {
        char key[ODID_ID_SIZE + 1];
        rid_key(&t->e[i], key, sizeof key);
        if (strcmp(key, s_detail_id) == 0) return &t->e[i];
    }
    return NULL;
}

static void detail_tick(lv_timer_t *t)
{
    LV_UNUSED(t);
    svc_scan_poll(lv_tick_get());

    lv_obj_t *root = s_detail_root;
    if (!root) return;
    const rid_aircraft_t *a = detail_find();
    if (!a) return;                       /* it aged out; the view stays as it was */

    if (detail_shape(a) != s_detail_shape) {
        int32_t keep = lv_obj_get_scroll_y(root);
        lv_obj_clean(root);
        detail_build(root);
        lv_obj_update_layout(root);
        lv_obj_scroll_to_y(root, keep, LV_ANIM_OFF);
        return;
    }

    char buf[64];
    const ODID_UAS_Data *o = &a->odid;
    if (s_v_rssi) {
        snprintf(buf, sizeof buf, "%d dBm", a->rssi);
        lv_label_set_text(s_v_rssi, buf);
        lv_obj_set_style_text_color(s_v_rssi,
            lv_color_hex(a->rssi > -60 ? 0x3fb950 : 0xe6edf3), LV_PART_MAIN);
    }
    if (s_v_msgs) {
        snprintf(buf, sizeof buf, "%lu", (unsigned long)a->msg_count);
        lv_label_set_text(s_v_msgs, buf);
    }
    if (!o->LocationValid) return;

    if (s_v_status) lv_label_set_text(s_v_status, status_str(o->Location.Status));
    if (s_v_lat) { fmt_coord(buf, sizeof buf, o->Location.Latitude);  lv_label_set_text(s_v_lat, buf); }
    if (s_v_lon) { fmt_coord(buf, sizeof buf, o->Location.Longitude); lv_label_set_text(s_v_lon, buf); }
    if (s_v_baro)   { fmt_1dp(buf, sizeof buf, o->Location.AltitudeBaro, "m");     lv_label_set_text(s_v_baro, buf); }
    if (s_v_geo)    { fmt_1dp(buf, sizeof buf, o->Location.AltitudeGeo, "m");      lv_label_set_text(s_v_geo, buf); }
    if (s_v_height) { fmt_1dp(buf, sizeof buf, o->Location.Height, "m");           lv_label_set_text(s_v_height, buf); }
    if (s_v_sh)     { fmt_1dp(buf, sizeof buf, o->Location.SpeedHorizontal, "m/s");lv_label_set_text(s_v_sh, buf); }
    if (s_v_sv)     { fmt_1dp(buf, sizeof buf, o->Location.SpeedVertical, "m/s");  lv_label_set_text(s_v_sv, buf); }
    if (s_v_dir) {
        snprintf(buf, sizeof buf, "%d°", (int)(o->Location.Direction + 0.5f));
        lv_label_set_text(s_v_dir, buf);
    }
}

static void detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    detail_build(root);
    if (s_detail_tick) lv_timer_delete(s_detail_tick);
    s_detail_tick = lv_timer_create(detail_tick, 1000, NULL);
}

static void detail_destroy(void)
{
    if (s_detail_tick) { lv_timer_delete(s_detail_tick); s_detail_tick = NULL; }
    s_detail_root = NULL;
    s_v_status = s_v_lat = s_v_lon = s_v_baro = s_v_geo = s_v_height =
        s_v_sh = s_v_sv = s_v_dir = s_v_rssi = s_v_msgs = s_v_seen = NULL;
}

static void row_clicked(lv_event_t *ev)
{
    const char *id = lv_event_get_user_data(ev);
    snprintf(s_detail_id, sizeof s_detail_id, "%s", id);
    os_haptic_tick();
    os_view_t v = { .title = T(T_DETAIL),
                    .on_create = detail_create,
                    .on_destroy = detail_destroy };
    os_view_push(&v);
}

/* ----------------------------------------------------------------- list */

static rrow_t *rrow_find(const char *id)
{
    for (size_t i = 0; i < s_row_n; i++)
        if (strcmp(s_rows[i].uas_id, id) == 0) return &s_rows[i];
    return NULL;
}

static void rrow_build(rrow_t *r, lv_obj_t *parent)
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
    lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, r->uas_id);

    lv_obj_t *left = plain(row);
    lv_obj_set_height(left, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);

    r->title = lv_label_create(left);
    lv_obj_set_style_text_color(r->title, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_long_mode(r->title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(r->title, LV_PCT(100));

    r->tags = lv_label_create(left);
    lv_obj_set_style_text_color(r->tags, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_set_style_pad_top(r->tags, 3, LV_PART_MAIN);
    lv_label_set_long_mode(r->tags, LV_LABEL_LONG_DOT);
    lv_obj_set_width(r->tags, LV_PCT(100));

    lv_obj_t *right = plain(row);
    lv_obj_set_size(right, 116, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);

    r->right_top = lv_label_create(right);
    lv_obj_set_width(r->right_top, LV_PCT(100));
    lv_obj_set_style_text_align(r->right_top, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    r->right_bot = lv_label_create(right);
    lv_obj_set_width(r->right_bot, LV_PCT(100));
    lv_obj_set_style_text_align(r->right_bot, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_color(r->right_bot, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_pad_top(r->right_bot, 3, LV_PART_MAIN);
}

static void rrow_paint(rrow_t *r, const rid_aircraft_t *a, uint32_t now)
{
    char buf[128];
    if (a->uas_id[0]) {
        lv_label_set_text(r->title, a->uas_id);
        lv_obj_set_style_text_color(r->title, lv_color_hex(0xffffff), LV_PART_MAIN);
    } else {
        /* Heard, located perhaps, but it has not said who it is yet. Showing
         * the address is honest; showing nothing would hide an aircraft that
         * is demonstrably in the air. */
        snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X",
                 a->addr[0], a->addr[1], a->addr[2], a->addr[3], a->addr[4], a->addr[5]);
        lv_label_set_text(r->title, buf);
        lv_obj_set_style_text_color(r->title, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    }

    const ODID_UAS_Data *o = &a->odid;
    if (rid_has_position(a)) {
        char alt[24], spd[24];
        fmt_1dp(alt, sizeof alt, o->Location.Height, "m");
        fmt_1dp(spd, sizeof spd, o->Location.SpeedHorizontal, "m/s");
        snprintf(buf, sizeof buf, "%s · %s · %s · %s",
                 odid_tech_name((odid_tech_t)a->tech),
                 status_str(o->Location.Status), alt, spd);
        lv_obj_set_style_text_color(r->tags, lv_color_hex(0x8a949e), LV_PART_MAIN);
    } else {
        /* An aircraft heard but not yet located is a real and common state —
         * Basic ID arrives before Location — and saying so beats an empty row
         * or a fabricated 0,0. */
        snprintf(buf, sizeof buf, "%s · %s",
                 odid_tech_name((odid_tech_t)a->tech), T(T_NO_POS));
        lv_obj_set_style_text_color(r->tags, lv_color_hex(0xf0b849), LV_PART_MAIN);
    }
    lv_label_set_text(r->tags, buf);

    snprintf(buf, sizeof buf, "%d dBm", a->rssi);
    lv_label_set_text(r->right_top, buf);
    lv_obj_set_style_text_color(r->right_top,
        lv_color_hex(a->rssi > -60 ? 0x3fb950 : 0xe6edf3), LV_PART_MAIN);

    snprintf(buf, sizeof buf, T(T_AGO_FMT),
             (unsigned long)((uint32_t)(now - a->last_seen_ms) / 1000u));
    lv_label_set_text(r->right_bot, buf);
}

static void empty_show(lv_obj_t *parent, bool show)
{
    if (show && !s_empty) {
        s_empty = plain(parent);
        lv_obj_set_width(s_empty, LV_PCT(100));
        lv_obj_set_height(s_empty, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(s_empty, 24, LV_PART_MAIN);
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

static void sync_list(uint32_t now)
{
    const rid_table_t *t = svc_scan_aircraft();
    empty_show(s_list, t->n == 0);

    for (size_t i = 0; i < s_row_n; i++) s_rows[i].live = false;

    for (size_t i = 0; i < t->n; i++) {
        const rid_aircraft_t *a = &t->e[i];
        /* Keyed the way the table is: by UAS ID when it has one, by address
         * until then. An aircraft first heard through a Location message has no
         * identity yet — Location does not carry one — and skipping it left the
         * header counting an aircraft the list refused to show. */
        char key[ODID_ID_SIZE + 1];
        rid_key(a, key, sizeof key);

        rrow_t *r = rrow_find(key);
        if (!r && s_row_n < RID_MAX) {
            r = &s_rows[s_row_n++];
            memset(r, 0, sizeof *r);
            snprintf(r->uas_id, sizeof r->uas_id, "%s", key);
            rrow_build(r, s_list);
        }
        if (!r) continue;
        r->live = true;
        rrow_paint(r, a, now);
    }

    for (size_t i = 0; i < s_row_n; ) {
        if (s_rows[i].live) { i++; continue; }
        lv_obj_delete(s_rows[i].row);
        s_rows[i] = s_rows[--s_row_n];
    }
}

static void rows_reset(void) { s_row_n = 0; s_empty = NULL; }

static void refresh(void)
{
    if (!s_list) return;
    uint32_t now = lv_tick_get();
    svc_scan_poll(now);

    const rid_table_t *t = svc_scan_aircraft();
    size_t located = 0;
    for (size_t i = 0; i < t->n; i++) if (rid_has_position(&t->e[i])) located++;

    if (s_count) {
        char a[48], b[48], line[112];
        /* "1 aeronaves" does not agree, in five of the six languages. */
        if (t->n == 1) snprintf(a, sizeof a, "%s", T(T_COUNT_ONE));
        else           snprintf(a, sizeof a, T(T_COUNT_FMT), (int)t->n);
        if (located == 1) snprintf(b, sizeof b, "%s", T(T_WITH_POS_ONE));
        else              snprintf(b, sizeof b, T(T_WITH_POS), (int)located);
        snprintf(line, sizeof line, "%s · %s", a, b);
        lv_label_set_text(s_count, line);
    }
    sync_list(now);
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
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x12161c), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(bar, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(bar, 12, LV_PART_MAIN);
    s_count = lv_label_create(bar);
    lv_label_set_text(s_count, "");
    lv_obj_set_style_text_color(s_count, lv_color_hex(0x8a949e), LV_PART_MAIN);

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
    detail_destroy();
    rows_reset();
    s_root = NULL; s_list = NULL; s_count = NULL;
}

static void on_resume(void) { refresh(); }

static const os_app_t REMOTEID_APP = {
    .id         = "remoteid",
    .name       = rid_name,
    .icon       = AETHER_SYM_REMOTEID,
    .color      = 0xe5484d,
    .needs_radio = OS_RADIO_RID,
    .on_create  = on_create,
    .on_destroy = on_destroy,
    .on_resume  = on_resume,
};

/* The map's card asks for this: open Remote ID on the aircraft the card is
 * about. Same path a list row takes, so the detail arrives live and complete
 * rather than as a second, thinner copy of itself. */
static void show_detail(const char *key)
{
    if (!key || !key[0]) return;
    snprintf(s_detail_id, sizeof s_detail_id, "%s", key);
    os_app_open("remoteid");
    /* It can refuse: the app is gated on the Remote ID toggle. Pushing the
     * detail anyway would stack it on whatever app is still in front. */
    if (strcmp(os_app_current(), "remoteid") != 0) return;
    os_view_t v = { .title = T(T_DETAIL),
                    .on_create = detail_create,
                    .on_destroy = detail_destroy };
    os_view_push(&v);
}

/* Announced by the OS, not by this app: the whole value of the notification is
 * that it fires while Remote ID is CLOSED. The string is ours because os_core
 * has no string table; the timing is os_core's because it owns the tick. */
static void announce(const char *key)
{
    os_notify_post("remoteid", OS_NOTE_ALERT, T(T_NEW_AIRCRAFT), key);
}

void app_remoteid_register(void)
{
    os_app_register(&REMOTEID_APP);
    app_maps_set_detail_handler(show_detail);
    os_core_set_aircraft_notifier(announce);
}
