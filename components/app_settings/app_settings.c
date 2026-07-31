/*
 * Settings — an iOS-style list of sections; tapping a row pushes a detail view
 * (os_view_push). This app owns its strings (the OS only supplies the language).
 */
#include "aether_font.h"
#include "app_settings.h"

#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>

#include "aether_icons.h"
#include "app_launcher.h"
#include "board.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_haptic.h"
#include "os_input.h"
#include "os_audio.h"
#include "os_lock.h"
#include "os_notify.h"
#include "os_power.h"
#include "os_setup.h"
#include "os_time.h"
#include "os_ui.h"
#include "svc_gnss.h"
#include "svc_net.h"
#include "svc_scan.h"
#include "svc_tiles.h"

enum {
    T_NAME, T_DISPLAY, T_BRIGHTNESS, T_SCREEN_OFF, T_ROTATION, T_AUTO,
    T_SOUND, T_POWER, T_HOME, T_HOME_BG, T_LANGUAGE, T_NOTIFS, T_ABOUT,
    T_LOCK, T_LOCK_EN, T_LOCK_PIN, T_SAVE, T_CLEAR,
    T_NETWORK, T_NET_CONN, T_NET_NA,
    T_PIN_HELP, T_PIN_BAD, T_PIN_OK,
    T_MODEL, T_SCREENRES, T_GATEWAY, T_NETMASK,
    T_DATETIME, T_RESET, T_STORAGE, T_GNSS, T_MAPS, T_SERVICES,
    T_S_WIFI, T_S_BT, T_S_RID, T_S_MESH, T_S_AIR, T_ON, T_OFF2, T_CONNECTIONS,
    T_BANNER, T_BANNER_OFF, T_BANNER_HELP, T_DEVNAME, T_DEVNAME_HELP, T_COUNT
};
static const char *const STR[OS_LANG_COUNT][T_COUNT] = {
    [OS_LANG_EN] = {"Settings", "Display", "Brightness", "Screen off", "Rotation",
                    "Auto", "Sound & haptics", "Power & battery", "Home & wallpaper",
                    "Background", "Language", "Notifications", "About",
                    "Lock screen", "Enable lock", "PIN (6 digits)", "Save", "Clear",
                    "Network", "Connected", "Not available",
                    "Enter a 6-digit PIN", "PIN must be 6 digits", "PIN saved",
                    "Model", "Screen", "Gateway", "Netmask",
                    "Date & time", "Factory reset", "Storage", "GNSS", "Maps", "Background services",
                    "Wi-Fi", "Bluetooth", "Remote ID", "Meshtastic", "Airplane mode", "On", "Off", "Connections",
                    "Banner", "Off", "A banner slides in at the top when a notification arrives. Tap it to open the app, swipe it left to dismiss.",
                    "Device name", "Also used as the hostname on the network."},
    [OS_LANG_ES] = {"Ajustes", "Pantalla", "Brillo", "Apagar pantalla", "Rotación",
                    "Auto", "Sonido y háptica", "Energía y batería", "Inicio y fondo",
                    "Fondo", "Idioma", "Notificaciones", "Acerca de",
                    "Bloqueo", "Activar bloqueo", "PIN (6 dígitos)", "Guardar", "Borrar",
                    "Red", "Conectado", "No disponible",
                    "Introduce un PIN de 6 dígitos", "El PIN debe tener 6 dígitos",
                    "PIN guardado", "Modelo", "Pantalla", "Puerta de enlace", "Máscara",
                    "Fecha y hora", "Restablecer de fábrica", "Almacenamiento", "GNSS", "Mapas", "Servicios en segundo plano",
                    "Wi-Fi", "Bluetooth", "Remote ID", "Meshtastic", "Modo avión", "Sí", "No", "Conexiones",
                    "Aviso emergente", "Desactivado", "Al llegar una notificación aparece un aviso arriba. Tócalo para abrir la app, deslízalo a la izquierda para descartarlo.",
                    "Nombre del dispositivo", "También se usa como nombre de host en la red."},
    [OS_LANG_FR] = {"Réglages", "Affichage", "Luminosité", "Extinction écran", "Rotation",
                    "Auto", "Son et vibreur", "Alimentation et batterie", "Accueil et fond",
                    "Fond", "Langue", "Notifications", "À propos",
                    "Écran de verrouillage", "Activer le verrouillage", "PIN (6 chiffres)",
                    "Enregistrer", "Effacer", "Réseau", "Connecté", "Non disponible",
                    "Saisissez un PIN à 6 chiffres", "Le PIN doit comporter 6 chiffres",
                    "PIN enregistré", "Modèle", "Écran", "Passerelle", "Masque",
                    "Date et heure", "Réinitialisation d'usine", "Stockage", "GNSS", "Cartes", "Services en arrière-plan",
                    "Wi-Fi", "Bluetooth", "Remote ID", "Meshtastic", "Mode avion", "Oui", "Non", "Connexions",
                    "Bannière", "Désactivé", "Une bannière apparaît en haut à l'arrivée d'une notification. Touchez-la pour ouvrir l'app, glissez vers la gauche pour l'écarter.",
                    "Nom de l'appareil", "Sert aussi de nom d'hôte sur le réseau."},
    [OS_LANG_DE] = {"Einstellungen", "Anzeige", "Helligkeit", "Bildschirm aus", "Drehung",
                    "Auto", "Ton und Haptik", "Energie und Akku", "Start und Hintergrund",
                    "Hintergrund", "Sprache", "Mitteilungen", "Über",
                    "Sperrbildschirm", "Sperre aktivieren", "PIN (6 Ziffern)", "Speichern",
                    "Löschen", "Netzwerk", "Verbunden", "Nicht verfügbar",
                    "6-stelligen PIN eingeben", "PIN muss 6 Ziffern haben", "PIN gespeichert",
                    "Modell", "Bildschirm", "Gateway", "Netzmaske",
                    "Datum und Uhrzeit", "Werkseinstellungen", "Speicher", "GNSS", "Karten", "Hintergrunddienste",
                    "WLAN", "Bluetooth", "Remote ID", "Meshtastic", "Flugmodus", "Ein", "Aus", "Verbindungen",
                    "Banner", "Aus", "Bei einer Benachrichtigung erscheint oben ein Banner. Tippen öffnet die App, nach links wischen blendet es aus.",
                    "Gerätename", "Wird auch als Hostname im Netzwerk verwendet."},
    [OS_LANG_IT] = {"Impostazioni", "Schermo", "Luminosità", "Spegnimento schermo",
                    "Rotazione", "Auto", "Suono e vibrazione", "Alimentazione e batteria",
                    "Home e sfondo", "Sfondo", "Lingua", "Notifiche", "Info",
                    "Schermata di blocco", "Attiva blocco", "PIN (6 cifre)", "Salva",
                    "Cancella", "Rete", "Connesso", "Non disponibile",
                    "Inserisci un PIN di 6 cifre", "Il PIN deve avere 6 cifre", "PIN salvato",
                    "Modello", "Schermo", "Gateway", "Maschera",
                    "Data e ora", "Ripristino di fabbrica", "Archiviazione", "GNSS", "Mappe", "Servizi in background",
                    "Wi-Fi", "Bluetooth", "Remote ID", "Meshtastic", "Modalità aereo", "Sì", "No", "Connessioni",
                    "Banner", "Disattivato", "All'arrivo di una notifica compare un banner in alto. Toccalo per aprire l'app, scorri a sinistra per chiuderlo.",
                    "Nome del dispositivo", "Usato anche come nome host in rete."},
    [OS_LANG_PT] = {"Definições", "Ecrã", "Brilho", "Desligar ecrã", "Rotação",
                    "Auto", "Som e vibração", "Energia e bateria", "Início e fundo",
                    "Fundo", "Idioma", "Notificações", "Acerca de",
                    "Ecrã de bloqueio", "Ativar bloqueio", "PIN (6 dígitos)", "Guardar",
                    "Limpar", "Rede", "Ligado", "Não disponível",
                    "Introduza um PIN de 6 dígitos", "O PIN deve ter 6 dígitos",
                    "PIN guardado", "Modelo", "Ecrã", "Gateway", "Máscara",
                    "Data e hora", "Restauro de fábrica", "Armazenamento", "GNSS", "Mapas", "Serviços em segundo plano",
                    "Wi-Fi", "Bluetooth", "Remote ID", "Meshtastic", "Modo avião", "Sim", "Não", "Ligações",
                    "Faixa", "Desativado", "Ao chegar uma notificação aparece uma faixa no topo. Toque para abrir a app, deslize para a esquerda para dispensar.",
                    "Nome do dispositivo", "Também usado como nome de anfitrião na rede."},
};

/* Detail-only strings for the new Date & time / Battery / Reset screens. */
enum {
    D_CLOCK24, D_TIMEZONE, D_DATEFMT, D_WEEKSTART, D_WK_AUTO, D_BAT_STATUS, D_CHARGING, D_DISCHARGING,
    D_FULL, D_LEVEL, D_HEALTH, D_CYCLES, D_TOFULL, D_TOEMPTY, D_LASTFULL,
    D_UNKNOWN, D_BAT_NA, D_RESET_WARN, D_RESET_BTN, D_RESET_CONFIRM,
    D_SD_NONE, D_SD_TOTAL, D_SD_USED, D_SD_FREE,
    D_GPS_EN, D_CONS, D_RATE, D_RESTART, D_HOT, D_WARM, D_COLD, D_GNSS_STATE,
    D_TILE_SRC, D_TILE_NONE, D_TILE_USED, D_TILE_HINT,
    D_VOLUME, D_RINGER, D_R_SOUND, D_R_VIB, D_R_SIL, D_HAPTIC, D_HAPTIC_KEYS,
    D_HAPTIC_STR, D_NO_HAPTIC, D_ROTLOCK, D_RID_BG, D_MESH_BG,
    D_WIFI, D_BT, D_AIRPLANE, D_RADIO_NOTE,
    D_WIFI_NOTE, D_BT_NOTE, D_RID_NOTE, D_MESH_NOTE,
    D_TRACKERS, D_TRACKERS_NOTE,
    D_SIGNAL, D_NOW, D_LAST60, D_NET, D_SECURITY, D_CHANNEL, D_BAND,
    D_PHY, D_BSSID, D_SEEN_SINCE, D_BEACONS, D_HIDDEN, D_OPEN_NET,
    D_JOIN_LATER,
    D_DL, D_DL_URL, D_DL_KEY, D_DL_STATS, D_DL_NOTE, D_CLEAR, D_CLEAR_OK, D_COUNT
};
static const char *const DSTR[OS_LANG_COUNT][D_COUNT] = {
    [OS_LANG_EN] = {"24-hour clock", "Time zone", "Date format", "First day of week", "Automatic", "Status",
                    "Charging", "On battery", "Full", "Charge", "Health", "Cycles",
                    "Time to full", "Time remaining", "Last charged", "Unknown",
                    "Battery not available",
                    "This erases all settings and data and restarts the device.",
                    "Erase all data", "Tap again to confirm",
                    "No microSD inserted", "Capacity", "Used", "Free",
                    "Use GPS", "Constellations", "Fix rate", "Restart receiver",
                    "Hot", "Warm", "Cold", "Receiver",
                    "Tile source", "No tiles on the card", "Tiles on card",
                    "Build a tile tree with tools/fetch-tiles.py and copy it to /sdcard/maps.",
                    "Volume", "Ringer", "Sound", "Vibrate", "Silent", "Haptics", "Vibrate on keypress",
                    "Strength", "No haptic actuator", "Rotation lock", "Remote ID", "Meshtastic",
                    "Wi-Fi", "Bluetooth", "Airplane mode", "Wi-Fi and Bluetooth share one co-processor with Remote ID, which runs one at a time — switching either on switches Remote ID off. Airplane mode stops every transmitter, including Meshtastic; GNSS and wired Ethernet keep working because neither transmits.",
                    "Joining a network needs the co-processor in Wi-Fi mode, which also stops Remote ID. Networks the receiver can hear appear here.", "Powers the Bluetooth radio so the Bluetooth app can list and connect to devices. Remote ID powers the same radio, so the app works with either one on.", "Listens for the identification aircraft are obliged to broadcast. Receive-only: it transmits nothing. On by default, and it shares a co-processor with Wi-Fi and Bluetooth.", "LoRa mesh messaging on its own radio, so it runs beside Remote ID or Wi-Fi. Region, channel and node settings arrive with the LoRa driver; only the switch is real so far.",
                    "Unwanted tracker alerts", "Warns when a findable tag has stayed with you across a real distance. It needs GNSS: without knowing whether you moved, being near a tag proves nothing. Receive-only.",
                    "Signal", "Now", "Last 60 s", "Network", "Security", "Channel", "Band", "PHY", "BSSID", "Heard for", "Beacons", "Hidden network", "Open — no password", "Joining a network needs the co-processor, which is not fitted yet. Everything above is what the receiver hears from here.",
                    "Download tiles", "Tile URL", "API key", "Queue / done / failed",
                    "Downloads must serve JPEG: there is no hardware PNG decoder, so a PNG download is rejected. PNG tiles already on the card are still drawn, in software and slowly. Downloading is off until you set a URL you are entitled to use.",
                    "Delete cached tiles", "Tap again to delete"},
    [OS_LANG_ES] = {"Reloj de 24 horas", "Zona horaria", "Formato de fecha", "Primer día de la semana", "Automático", "Estado",
                    "Cargando", "Con batería", "Cargada", "Carga", "Salud", "Ciclos",
                    "Tiempo para carga completa", "Tiempo restante", "Última carga",
                    "Desconocido", "Batería no disponible",
                    "Esto borra todos los ajustes y datos y reinicia el dispositivo.",
                    "Borrar todos los datos", "Toca de nuevo para confirmar",
                    "Sin microSD insertada", "Capacidad", "Usado", "Libre",
                    "Usar GPS", "Constelaciones", "Frecuencia de fix", "Reiniciar receptor",
                    "Caliente", "Templado", "Frío", "Receptor",
                    "Origen de teselas", "Sin teselas en la tarjeta", "Teselas en la tarjeta",
                    "Genera el árbol con tools/fetch-tiles.py y cópialo a /sdcard/maps.",
                    "Volumen", "Timbre", "Sonido", "Vibración", "Silencio", "Háptica", "Vibrar al teclear",
                    "Intensidad", "Sin actuador háptico", "Bloqueo de giro", "Remote ID", "Meshtastic",
                    "Wi-Fi", "Bluetooth", "Modo avión", "Wi-Fi y Bluetooth comparten un coprocesador con Remote ID, que ejecuta uno cada vez: encender cualquiera de los dos apaga Remote ID. El modo avión detiene todos los transmisores, incluido Meshtastic; el GNSS y la Ethernet por cable siguen porque no transmiten.",
                    "Unirse a una red requiere el coprocesador en modo Wi-Fi, lo que además detiene Remote ID. Las redes que el receptor oiga aparecen aquí.", "Enciende la radio Bluetooth para que la app Bluetooth pueda listar dispositivos y conectarse. Remote ID enciende la misma radio, así que la app funciona con cualquiera de los dos.", "Escucha la identificación que las aeronaves están obligadas a emitir. Solo recibe: no transmite nada. Activado por defecto, y comparte coprocesador con Wi-Fi y Bluetooth.", "Mensajería en malla LoRa con su propia radio, así que convive con Remote ID o Wi-Fi. La región, el canal y los ajustes de nodo llegan con el driver LoRa; por ahora solo el interruptor es real.",
                    "Avisos de rastreadores", "Avisa cuando una etiqueta localizable te ha acompañado a lo largo de una distancia real. Necesita GNSS: sin saber si te has movido, estar cerca de una etiqueta no prueba nada. Solo recibe.",
                    "Señal", "Ahora", "Últimos 60 s", "Red", "Seguridad", "Canal", "Banda", "PHY", "BSSID", "Escuchada durante", "Balizas", "Red oculta", "Abierta — sin contraseña", "Unirse a una red requiere el coprocesador, que todavía no está montado. Todo lo de arriba es lo que el receptor oye desde aquí.",
                    "Descargar teselas", "URL de teselas", "Clave API", "Cola / hechas / fallidas",
                    "Las descargas deben servir JPEG: no hay decodificador PNG por hardware, así que una descarga PNG se rechaza. Las teselas PNG que ya estén en la tarjeta sí se dibujan, por software y despacio. La descarga está apagada hasta que pongas una URL que tengas derecho a usar.",
                    "Borrar teselas en caché", "Toca de nuevo para borrar"},
    [OS_LANG_FR] = {"Horloge 24 heures", "Fuseau horaire", "Format de date", "Premier jour de la semaine", "Automatique", "État",
                    "En charge", "Sur batterie", "Chargée", "Charge", "Santé", "Cycles",
                    "Temps avant charge complète", "Temps restant", "Dernière charge",
                    "Inconnu", "Batterie non disponible",
                    "Ceci efface tous les réglages et données et redémarre l'appareil.",
                    "Effacer toutes les données", "Touchez à nouveau pour confirmer",
                    "Aucune microSD insérée", "Capacité", "Utilisé", "Libre",
                    "Utiliser le GPS", "Constellations", "Fréquence de fix", "Redémarrer le récepteur",
                    "À chaud", "Tiède", "À froid", "Récepteur",
                    "Source des tuiles", "Aucune tuile sur la carte", "Tuiles sur la carte",
                    "Générez l'arborescence avec tools/fetch-tiles.py et copiez-la dans /sdcard/maps.",
                    "Volume", "Sonnerie", "Son", "Vibreur", "Silencieux", "Retour haptique", "Vibrer à la frappe",
                    "Intensité", "Pas d'actionneur haptique", "Verrouillage de rotation", "Remote ID", "Meshtastic",
                    "Wi-Fi", "Bluetooth", "Mode avion", "Le Wi-Fi et le Bluetooth partagent un coprocesseur avec le Remote ID, qui n'en exécute qu'un à la fois : activer l'un coupe le Remote ID. Le mode avion arrête tous les émetteurs, Meshtastic compris ; le GNSS et l'Ethernet filaire continuent, car ni l'un ni l'autre n'émet.",
                    "Rejoindre un réseau exige le coprocesseur en mode Wi-Fi, ce qui arrête aussi le Remote ID. Les réseaux que le récepteur entend apparaissent ici.", "Alimente la radio Bluetooth pour que l'app Bluetooth puisse lister et se connecter. Le Remote ID alimente la même radio, donc l'app marche avec l'un ou l'autre.", "Écoute l'identification que les aéronefs sont tenus d'émettre. Réception seule : il n'émet rien. Activé par défaut, il partage un coprocesseur avec le Wi-Fi et le Bluetooth.", "Messagerie maillée LoRa sur sa propre radio : elle tourne à côté du Remote ID ou du Wi-Fi. Région, canal et réglages de nœud arriveront avec le pilote LoRa ; seul l'interrupteur est réel pour l'instant.",
                    "Alertes de traceurs indésirables", "Prévient quand une balise localisable vous a accompagné sur une distance réelle. Nécessite le GNSS : sans savoir si vous vous êtes déplacé, être près d'une balise ne prouve rien. Réception seule.",
                    "Signal", "Maintenant", "60 dernières s", "Réseau", "Sécurité", "Canal", "Bande", "PHY", "BSSID", "Entendu pendant", "Balises", "Réseau masqué", "Ouvert — sans mot de passe", "Rejoindre un réseau exige le coprocesseur, qui n'est pas encore monté. Tout ce qui précède est ce que le récepteur entend d'ici.",
                    "Télécharger les tuiles", "URL des tuiles", "Clé API", "File / faites / échouées",
                    "Les téléchargements doivent servir du JPEG : il n'y a pas de décodeur PNG matériel, donc un téléchargement PNG est rejeté. Les tuiles PNG déjà sur la carte sont tout de même affichées, en logiciel et lentement. Le téléchargement reste désactivé tant qu'aucune URL autorisée n'est fournie.",
                    "Supprimer les tuiles en cache", "Touchez à nouveau pour supprimer"},
    [OS_LANG_DE] = {"24-Stunden-Uhr", "Zeitzone", "Datumsformat", "Erster Wochentag", "Automatisch", "Status",
                    "Lädt", "Akkubetrieb", "Voll", "Ladung", "Zustand", "Zyklen",
                    "Zeit bis voll", "Restzeit", "Zuletzt geladen", "Unbekannt",
                    "Akku nicht verfügbar",
                    "Dies löscht alle Einstellungen und Daten und startet das Gerät neu.",
                    "Alle Daten löschen", "Zum Bestätigen erneut tippen",
                    "Keine microSD eingelegt", "Kapazität", "Belegt", "Frei",
                    "GPS verwenden", "Konstellationen", "Fix-Rate", "Empfänger neu starten",
                    "Warm", "Lau", "Kalt", "Empfänger",
                    "Kachelquelle", "Keine Kacheln auf der Karte", "Kacheln auf der Karte",
                    "Baum mit tools/fetch-tiles.py erzeugen und nach /sdcard/maps kopieren.",
                    "Lautstärke", "Klingelton", "Ton", "Vibration", "Lautlos", "Haptik", "Bei Tastendruck vibrieren",
                    "Stärke", "Kein haptischer Aktor", "Rotationssperre", "Remote ID", "Meshtastic",
                    "WLAN", "Bluetooth", "Flugmodus", "WLAN und Bluetooth teilen sich einen Co-Prozessor mit Remote ID, der immer nur eines ausführt — eines davon einzuschalten schaltet Remote ID aus. Der Flugmodus stoppt jeden Sender, auch Meshtastic; GNSS und kabelgebundenes Ethernet laufen weiter, weil beide nicht senden.",
                    "Einem Netz beizutreten erfordert den Co-Prozessor im WLAN-Modus, was auch Remote ID stoppt. Netze, die der Empfänger hört, erscheinen hier.", "Schaltet das Bluetooth-Funkmodul ein, damit die Bluetooth-App Geräte auflisten und sich verbinden kann. Remote ID versorgt dasselbe Funkmodul, die App läuft also mit einem von beiden.", "Hört die Kennung, die Luftfahrzeuge senden müssen. Nur Empfang: es sendet nichts. Standardmäßig an, und teilt sich einen Co-Prozessor mit WLAN und Bluetooth.", "LoRa-Mesh-Nachrichten auf eigenem Funkmodul, läuft also neben Remote ID oder WLAN. Region, Kanal und Node-Einstellungen kommen mit dem LoRa-Treiber; bislang ist nur der Schalter echt.",
                    "Warnungen vor fremden Trackern", "Warnt, wenn ein auffindbarer Tag Sie über eine echte Strecke begleitet hat. Braucht GNSS: ohne zu wissen, ob Sie sich bewegt haben, beweist Nähe nichts. Nur Empfang.",
                    "Signal", "Jetzt", "Letzte 60 s", "Netz", "Sicherheit", "Kanal", "Band", "PHY", "BSSID", "Gehört seit", "Beacons", "Verstecktes Netz", "Offen — ohne Passwort", "Einem Netz beizutreten erfordert den Co-Prozessor, der noch nicht verbaut ist. Alles oben ist, was der Empfänger von hier hört.",
                    "Kacheln herunterladen", "Kachel-URL", "API-Schlüssel", "Warteschlange / fertig / Fehler",
                    "Downloads müssen JPEG liefern: es gibt keinen PNG-Decoder in Hardware, daher wird ein PNG-Download abgelehnt. Bereits auf der Karte liegende PNG-Kacheln werden trotzdem gezeichnet, in Software und langsam. Der Download bleibt aus, bis eine zulässige URL eingetragen ist.",
                    "Zwischengespeicherte Kacheln löschen", "Zum Löschen erneut tippen"},
    [OS_LANG_IT] = {"Orologio 24 ore", "Fuso orario", "Formato data", "Primo giorno della settimana", "Automatico", "Stato",
                    "In carica", "A batteria", "Completa", "Carica", "Salute", "Cicli",
                    "Tempo alla carica completa", "Tempo rimanente", "Ultima carica",
                    "Sconosciuto", "Batteria non disponibile",
                    "Questo cancella tutte le impostazioni e i dati e riavvia il dispositivo.",
                    "Cancella tutti i dati", "Tocca di nuovo per confermare",
                    "Nessuna microSD inserita", "Capacità", "Usato", "Libero",
                    "Usa GPS", "Costellazioni", "Frequenza fix", "Riavvia ricevitore",
                    "A caldo", "Tiepido", "A freddo", "Ricevitore",
                    "Origine tessere", "Nessuna tessera sulla scheda", "Tessere sulla scheda",
                    "Genera l'albero con tools/fetch-tiles.py e copialo in /sdcard/maps.",
                    "Volume", "Suoneria", "Suono", "Vibrazione", "Silenzioso", "Feedback aptico", "Vibra alla digitazione",
                    "Intensità", "Nessun attuatore aptico", "Blocco rotazione", "Remote ID", "Meshtastic",
                    "Wi-Fi", "Bluetooth", "Modalità aereo", "Wi-Fi e Bluetooth condividono un coprocessore con Remote ID, che ne esegue uno alla volta: attivarne uno spegne Remote ID. La modalità aereo ferma ogni trasmettitore, Meshtastic compreso; GNSS ed Ethernet via cavo continuano perché non trasmettono.",
                    "Unirsi a una rete richiede il coprocessore in modalità Wi-Fi, il che ferma anche Remote ID. Le reti che il ricevitore sente compaiono qui.", "Accende la radio Bluetooth perché l'app Bluetooth possa elencare e connettersi. Remote ID accende la stessa radio, quindi l'app funziona con uno qualsiasi dei due.", "Ascolta l'identificazione che gli aeromobili sono obbligati a trasmettere. Solo ricezione: non trasmette nulla. Attivo per impostazione predefinita, condivide un coprocessore con Wi-Fi e Bluetooth.", "Messaggistica mesh LoRa su una radio propria, quindi convive con Remote ID o Wi-Fi. Regione, canale e impostazioni del nodo arriveranno col driver LoRa; per ora solo l'interruttore è reale.",
                    "Avvisi di tracker indesiderati", "Avverte quando un tag localizzabile ti ha accompagnato per una distanza reale. Richiede il GNSS: senza sapere se ti sei mosso, essere vicino a un tag non prova nulla. Solo ricezione.",
                    "Segnale", "Ora", "Ultimi 60 s", "Rete", "Sicurezza", "Canale", "Banda", "PHY", "BSSID", "Ascoltata per", "Beacon", "Rete nascosta", "Aperta — senza password", "Unirsi a una rete richiede il coprocessore, non ancora montato. Tutto quanto sopra è ciò che il ricevitore sente da qui.",
                    "Scarica tessere", "URL tessere", "Chiave API", "Coda / fatte / fallite",
                    "I download devono servire JPEG: non esiste un decodificatore PNG in hardware, quindi un download PNG viene rifiutato. Le tessere PNG già presenti sulla scheda vengono comunque disegnate, via software e lentamente. Il download resta spento finché non inserisci un URL che hai diritto di usare.",
                    "Elimina tessere in cache", "Tocca di nuovo per eliminare"},
    [OS_LANG_PT] = {"Relógio de 24 horas", "Fuso horário", "Formato de data",
                    "Primeiro dia da semana", "Automático", "Estado",
                    "A carregar", "Com bateria", "Completa", "Carga", "Saúde", "Ciclos",
                    "Tempo até completa", "Tempo restante", "Última carga", "Desconhecido",
                    "Bateria não disponível",
                    "Isto apaga todas as definições e dados e reinicia o dispositivo.",
                    "Apagar todos os dados", "Toque novamente para confirmar",
                    "Sem microSD inserida", "Capacidade", "Usado", "Livre",
                    "Usar GPS", "Constelações", "Frequência de fix", "Reiniciar recetor",
                    "A quente", "Morno", "A frio", "Recetor",
                    "Origem dos mosaicos", "Sem mosaicos no cartão", "Mosaicos no cartão",
                    "Gera a árvore com tools/fetch-tiles.py e copia para /sdcard/maps.",
                    "Volume", "Toque", "Som", "Vibração", "Silêncio", "Retorno tátil", "Vibrar ao escrever",
                    "Intensidade", "Sem atuador tátil", "Bloqueio de rotação", "Remote ID", "Meshtastic",
                    "Wi-Fi", "Bluetooth", "Modo avião", "O Wi-Fi e o Bluetooth partilham um coprocessador com o Remote ID, que executa um de cada vez — ligar qualquer um deles desliga o Remote ID. O modo avião para todos os transmissores, incluindo o Meshtastic; o GNSS e a Ethernet com fios continuam porque nenhum transmite.",
                    "Aderir a uma rede exige o coprocessador em modo Wi-Fi, o que também para o Remote ID. As redes que o recetor ouvir aparecem aqui.", "Liga a rádio Bluetooth para a app Bluetooth listar e ligar-se a dispositivos. O Remote ID liga a mesma rádio, por isso a app funciona com qualquer um.", "Escuta a identificação que as aeronaves são obrigadas a emitir. Só receção: não transmite nada. Ligado por omissão, e partilha um coprocessador com o Wi-Fi e o Bluetooth.", "Mensagens em malha LoRa numa rádio própria, por isso corre ao lado do Remote ID ou do Wi-Fi. Região, canal e definições de nó chegam com o controlador LoRa; para já só o interruptor é real.",
                    "Alertas de rastreadores", "Avisa quando uma etiqueta localizável o acompanhou ao longo de uma distância real. Precisa de GNSS: sem saber se se deslocou, estar perto de uma etiqueta não prova nada. Só receção.",
                    "Sinal", "Agora", "Últimos 60 s", "Rede", "Segurança", "Canal", "Banda", "PHY", "BSSID", "Ouvida durante", "Beacons", "Rede oculta", "Aberta — sem palavra-passe", "Aderir a uma rede exige o coprocessador, que ainda não está montado. Tudo o que está acima é o que o recetor ouve daqui.",
                    "Descarregar mosaicos", "URL dos mosaicos", "Chave API", "Fila / feitos / falhados",
                    "As descargas têm de servir JPEG: não há descodificador PNG por hardware, por isso uma descarga PNG é rejeitada. Os mosaicos PNG que já estejam no cartão continuam a ser desenhados, por software e devagar. A descarga fica desligada até indicares um URL que tenhas direito a usar.",
                    "Apagar mosaicos em cache", "Toca novamente para apagar"},
};
static const char *D(int id)
{
    const char *s = DSTR[os_i18n_lang()][id];
    return s ? s : DSTR[OS_LANG_EN][id];
}
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *settings_name(void) { return T(T_NAME); }

static const int ROT_VALUES[] = {-1, 0, 90, 180, 270};
#define ROT_COUNT ((int)(sizeof(ROT_VALUES) / sizeof(ROT_VALUES[0])))

static const uint32_t HOME_SWATCHES[] = {
    0x0e1116, 0x161b22, 0x14243a, 0x1a1030, 0x0d1f1a, 0x2a1420,
};
#define SWATCH_COUNT ((int)(sizeof(HOME_SWATCHES) / sizeof(HOME_SWATCHES[0])))

/* --- shared layout helpers --- */

static lv_obj_t *make_card(lv_obj_t *root)
{
    lv_obj_t *c = lv_obj_create(root);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(c, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(c, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 2, LV_PART_MAIN);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static lv_obj_t *ctl_row(lv_obj_t *card, const char *label)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, label);
    lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    return r;
}

static lv_obj_t *detail_root(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    /* os_core hands out non-scrollable roots, so set_scroll_dir alone did
     * nothing -- in portrait the content happened to fit and nobody noticed. */
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    return make_card(root);
}

static void join_labels(char *dst, size_t cap, const char *const *items, int n)
{
    dst[0] = '\0';
    for (int i = 0; i < n; i++) {
        strlcat(dst, items[i], cap);
        if (i + 1 < n) strlcat(dst, "\n", cap);
    }
}

/* --- control callbacks --- */

static void brightness_cb(lv_event_t *e)
{
    os_power_set_brightness((int)lv_slider_get_value(lv_event_get_target(e)));
}
static void timeout_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < OS_POWER_TIMEOUT_COUNT) os_power_set_screen_timeout(OS_POWER_TIMEOUTS[sel]);
}
static void rotation_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < ROT_COUNT) os_ui_set_rotation_mode(ROT_VALUES[sel]);
}
static void language_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((os_lang_t)sel != os_i18n_lang()) os_i18n_apply_restart((os_lang_t)sel);  /* reboots */
}
static void rotlock_cb(lv_event_t *e)
{
    bool want = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (want != os_ui_rotation_locked()) os_ui_toggle_rotation_lock();
}
static void swatch_cb(lv_event_t *e)
{
    lv_obj_t *dot = lv_event_get_target(e);
    uint32_t chosen = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    app_launcher_set_bg(chosen);

    /* The ring was only drawn when the screen was built, so tapping a swatch
     * changed nothing visible and the control read as dead. Move it now. */
    lv_obj_t *row = lv_obj_get_parent(dot);
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_obj_t *d = lv_obj_get_child(row, i);
        lv_obj_set_style_border_width(d, d == dot ? 2 : 0, LV_PART_MAIN);
    }
}

/* --- detail views --- */

/* ----------------------------------------------------------- mirroring
 *
 * Every tile and slider in the control centre has a twin on some Settings
 * screen, and the shade opens OVER that screen. So changing brightness, the
 * ringer, rotation lock, GPS or a background service from the shade left the
 * widget underneath showing the old value: two controls disagreeing about one
 * setting, with the stale one looking authoritative.
 *
 * A screen registers what it mirrors and one timer puts them right. Writing is
 * untouched — this only ever reads the truth and moves the widget to match.
 */
typedef enum { MIRROR_SWITCH, MIRROR_SLIDER, MIRROR_DROPDOWN } mirror_kind_t;

typedef struct {
    lv_obj_t     *obj;
    mirror_kind_t kind;
    int         (*read)(void);   /* the truth: 0/1, a slider value, or an index */
} mirror_t;

#define MIRROR_MAX 10
static mirror_t    s_mirror[MIRROR_MAX];
static int         s_mirror_n;
static lv_timer_t *s_mirror_timer;

static void mirror_apply(lv_timer_t *t)
{
    (void)t;
    for (int i = 0; i < s_mirror_n; i++) {
        lv_obj_t *o = s_mirror[i].obj;
        if (!o) continue;
        /* Never argue with a finger. A slider being dragged, or a dropdown with
         * its list open, is the user mid-decision. */
        if (lv_obj_has_state(o, LV_STATE_PRESSED)) continue;
        int v = s_mirror[i].read();
        switch (s_mirror[i].kind) {
        case MIRROR_SWITCH:
            /* add/remove_state emits no VALUE_CHANGED, so this cannot loop back
             * into the handler that writes the setting. */
            if (v) lv_obj_add_state(o, LV_STATE_CHECKED);
            else   lv_obj_remove_state(o, LV_STATE_CHECKED);
            break;
        case MIRROR_SLIDER:
            if (lv_slider_get_value(o) != v) lv_slider_set_value(o, v, LV_ANIM_OFF);
            break;
        case MIRROR_DROPDOWN:
            if (lv_dropdown_is_open(o)) continue;
            if ((int)lv_dropdown_get_selected(o) != v)
                lv_dropdown_set_selected(o, (uint32_t)v);
            break;
        }
    }
}

static void mirror_gone(lv_event_t *e)
{
    (void)e;
    if (s_mirror_timer) { lv_timer_delete(s_mirror_timer); s_mirror_timer = NULL; }
    s_mirror_n = 0;
}

/* Call once per detail screen, after its widgets exist. `parent` is the screen
 * whose deletion tears the mirroring down. */
static void mirror_start(lv_obj_t *parent)
{
    if (s_mirror_n == 0) return;
    mirror_apply(NULL);                    /* right from the first frame */
    s_mirror_timer = lv_timer_create(mirror_apply, 400, NULL);
    lv_obj_add_event_cb(parent, mirror_gone, LV_EVENT_DELETE, NULL);
}

static void mirror_add(lv_obj_t *obj, mirror_kind_t kind, int (*read)(void))
{
    if (s_mirror_n >= MIRROR_MAX) return;
    s_mirror[s_mirror_n++] = (mirror_t){obj, kind, read};
}

/* Readers. Each returns what the widget should be showing right now. */
static int rd_rid(void)    { return os_radio_on(OS_RADIO_RID); }
static int rd_mesh(void)   { return os_radio_on(OS_RADIO_MESH); }
static int rd_wifi(void)   { return os_radio_on(OS_RADIO_WIFI); }
static int rd_bt(void)     { return os_radio_on(OS_RADIO_BT); }
static int rd_air(void)    { return os_airplane(); }
static int rd_trk(void)    { return os_svc_enabled(OS_SVC_TRACKERS, OS_SVC_TRACKERS_DFLT); }
static int rd_bright(void) { return os_power_brightness(); }
static int rd_rotlock(void){ return os_ui_rotation_locked(); }
static int rd_volume(void) { return os_audio_volume(); }
static int rd_ringer(void) { return (int)os_audio_ringer(); }
static int rd_gps(void)    { return svc_gnss_enabled(); }

static void display_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    lv_obj_t *br = ctl_row(c, T(T_BRIGHTNESS));
    lv_obj_t *slider = lv_slider_create(br);
    lv_obj_set_width(slider, 150);
    lv_slider_set_range(slider, 5, 100);
    lv_slider_set_value(slider, os_power_brightness(), LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, brightness_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mirror_add(slider, MIRROR_SLIDER, rd_bright);

    lv_obj_t *to = ctl_row(c, T(T_SCREEN_OFF));
    lv_obj_t *dd = lv_dropdown_create(to);
    lv_obj_set_width(dd, 130);
    char opts[128];
    join_labels(opts, sizeof(opts), OS_POWER_TIMEOUT_LABELS, OS_POWER_TIMEOUT_COUNT);
    lv_dropdown_set_options(dd, opts);
    for (int i = 0; i < OS_POWER_TIMEOUT_COUNT; i++) {
        if (OS_POWER_TIMEOUTS[i] == os_power_screen_timeout()) { lv_dropdown_set_selected(dd, i); break; }
    }
    lv_obj_add_event_cb(dd, timeout_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *ro = ctl_row(c, T(T_ROTATION));
    lv_obj_t *rot = lv_dropdown_create(ro);
    lv_obj_set_width(rot, 130);
    char ropts[48];
    snprintf(ropts, sizeof(ropts), "%s\n0\n90\n180\n270", T(T_AUTO));
    lv_dropdown_set_options(rot, ropts);
    for (int i = 0; i < ROT_COUNT; i++) {
        if (ROT_VALUES[i] == os_ui_rotation_mode()) { lv_dropdown_set_selected(rot, i); break; }
    }
    lv_obj_add_event_cb(rot, rotation_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *lr = ctl_row(c, D(D_ROTLOCK));
    lv_obj_t *lsw = lv_switch_create(lr);
    lv_obj_add_event_cb(lsw, rotlock_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mirror_add(lsw, MIRROR_SWITCH, rd_rotlock);

    mirror_start(c);
}

static void home_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    lv_obj_t *r = ctl_row(c, T(T_HOME_BG));
    lv_obj_t *sw = lv_obj_create(r);
    lv_obj_set_size(sw, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(sw, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(sw, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(sw, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(sw, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
    /* Read it fresh every time this screen is built, so returning here shows
     * the colour actually in force rather than whatever was picked first. */
    uint32_t cur = app_launcher_bg();
    for (int i = 0; i < SWATCH_COUNT; i++) {
        lv_obj_t *dot = lv_obj_create(sw);
        lv_obj_set_size(dot, 28, 28);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(dot, lv_color_hex(HOME_SWATCHES[i]), LV_PART_MAIN);
        lv_obj_set_style_border_color(dot, lv_color_hex(0x58a6ff), LV_PART_MAIN);
        lv_obj_set_style_border_width(dot, HOME_SWATCHES[i] == cur ? 2 : 0, LV_PART_MAIN);
        lv_obj_add_event_cb(dot, swatch_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)HOME_SWATCHES[i]);
    }
}

static const int BANNER_SECS[] = {0, 3, 5, 8, 15};
#define BANNER_OPTS ((int)(sizeof(BANNER_SECS) / sizeof(BANNER_SECS[0])))

static void banner_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < BANNER_OPTS) os_notify_set_banner_seconds(BANNER_SECS[sel]);
}

static void notifs_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    lv_obj_t *r = ctl_row(c, T(T_BANNER));

    lv_obj_t *dd = lv_dropdown_create(r);
    lv_obj_set_width(dd, 150);
    /* "Off" first, then durations. Zero seconds is a real choice -- some people
     * want the shade and nothing popping over their work. */
    lv_dropdown_set_options(dd, T(T_BANNER_OFF));

    int cur = os_notify_banner_seconds();
    for (int i = 0; i < BANNER_OPTS; i++) {
        if (i > 0) {
            char o[16];
            snprintf(o, sizeof(o), "%d s", BANNER_SECS[i]);
            lv_dropdown_add_option(dd, o, (uint32_t)i);
        }
        if (BANNER_SECS[i] == cur) lv_dropdown_set_selected(dd, (uint32_t)i);
    }
    lv_obj_add_event_cb(dd, banner_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *help = lv_label_create(c);
    lv_label_set_text(help, T(T_BANNER_HELP));
    lv_label_set_long_mode(help, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(help, LV_PCT(100));
    lv_obj_set_style_text_color(help, lv_color_hex(0x7d8590), LV_PART_MAIN);
}

static void language_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    lv_obj_t *r = ctl_row(c, T(T_LANGUAGE));
    lv_obj_t *lang = lv_dropdown_create(r);
    lv_obj_set_width(lang, 150);
    char lopts[128];
    join_labels(lopts, sizeof(lopts), OS_LANG_LABELS, OS_LANG_COUNT);
    lv_dropdown_set_options(lang, lopts);
    lv_dropdown_set_selected(lang, (uint32_t)os_i18n_lang());
    lv_obj_add_event_cb(lang, language_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

static void info_row(lv_obj_t *c, const char *k, const char *v)
{
    lv_obj_t *r = ctl_row(c, k);
    lv_obj_t *val = lv_label_create(r);
    lv_label_set_text(val, v);
    lv_obj_set_style_text_color(val, lv_color_hex(0x7d8590), LV_PART_MAIN);
}
static lv_obj_t *s_name_ta;

static void name_save_cb(lv_event_t *e)
{
    if (!s_name_ta) return;
    const char *n = lv_textarea_get_text(s_name_ta);
    if (!n || !n[0]) return;
    os_setup_set_device_name(n);
    /* Confirm on the button itself: it is where the eye already is, and it
     * avoids a hint label three sections away from the field. */
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lbl) lv_label_set_text(lbl, T(T_PIN_OK));
}

/* Editing the name lives in About: it is this device's identity, next to the
 * model and the firmware, and it is also the network hostname. */
static void about_detail(lv_obj_t *root)
{
    const board_info_t *bi = board_info();
    lv_obj_t *c = detail_root(root);
    char line[48];

    lv_obj_t *nr = ctl_row(c, T(T_DEVNAME));
    s_name_ta = lv_textarea_create(nr);
    lv_obj_set_width(s_name_ta, 180);
    lv_textarea_set_one_line(s_name_ta, true);
    lv_textarea_set_max_length(s_name_ta, 24);
    lv_textarea_set_text(s_name_ta, os_setup_device_name());
    os_input_bind(s_name_ta);

    lv_obj_t *sv = lv_button_create(c);
    lv_obj_set_width(sv, LV_PCT(100));
    lv_obj_add_event_cb(sv, name_save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(sv);
    lv_label_set_text(sl, T(T_SAVE));
    lv_obj_center(sl);

    lv_obj_t *hn = lv_label_create(c);
    lv_label_set_text(hn, T(T_DEVNAME_HELP));
    lv_label_set_long_mode(hn, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hn, LV_PCT(100));
    lv_obj_set_style_text_color(hn, lv_color_hex(0x7d8590), LV_PART_MAIN);

    info_row(c, T(T_MODEL), bi->model);
    snprintf(line, sizeof(line), "%dx%d", bi->screen_w, bi->screen_h);
    info_row(c, T(T_SCREENRES), line);
    info_row(c, "microSD", bi->sd_mounted ? "mounted" : "-");
    info_row(c, "Firmware", "Aether (Phase 1)");
}

#define PIN_LEN 6

static lv_obj_t *s_pin_ta;
static lv_obj_t *s_pin_hint;

static void set_hint(int str_id, uint32_t color)
{
    if (!s_pin_hint) return;
    lv_label_set_text(s_pin_hint, T(str_id));
    lv_obj_set_style_text_color(s_pin_hint, lv_color_hex(color), LV_PART_MAIN);
}

static lv_obj_t *s_unlock_ta;
static lv_obj_t *s_unlock_box;
static lv_obj_t *s_lock_sw;

static void unlock_dismiss(void)
{
    if (s_unlock_box) { lv_obj_delete(s_unlock_box); s_unlock_box = NULL; }
    s_unlock_ta = NULL;
}

static void unlock_cancel_cb(lv_event_t *e)
{
    (void)e;
    if (s_lock_sw) lv_obj_add_state(s_lock_sw, LV_STATE_CHECKED);  /* stays on */
    unlock_dismiss();
}

static void unlock_ok_cb(lv_event_t *e)
{
    (void)e;
    if (!s_unlock_ta) return;
    if (!os_lock_check_pin(lv_textarea_get_text(s_unlock_ta))) {
        set_hint(T_PIN_BAD, 0xe5484d);
        lv_textarea_set_text(s_unlock_ta, "");
        return;
    }
    os_lock_set_enabled(false);
    unlock_dismiss();
}

/* Turning the lock OFF asks for the PIN first. Otherwise anyone holding the
 * unlocked device can simply switch the lock away, which makes it decorative. */
static void ask_pin_to_disable(lv_obj_t *parent)
{
    s_unlock_box = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_unlock_box, LV_PCT(86), LV_SIZE_CONTENT);
    lv_obj_center(s_unlock_box);
    lv_obj_set_style_bg_color(s_unlock_box, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_unlock_box, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_radius(s_unlock_box, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_unlock_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_unlock_box, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_unlock_box, 10, LV_PART_MAIN);
    (void)parent;

    lv_obj_t *q = lv_label_create(s_unlock_box);
    lv_label_set_text(q, T(T_LOCK_PIN));
    lv_obj_set_style_text_color(q, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    s_unlock_ta = lv_textarea_create(s_unlock_box);
    lv_obj_set_width(s_unlock_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_unlock_ta, true);
    lv_textarea_set_password_mode(s_unlock_ta, true);
    lv_textarea_set_max_length(s_unlock_ta, PIN_LEN);
    os_input_bind_number(s_unlock_ta);

    lv_obj_t *row = lv_obj_create(s_unlock_box);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *no = lv_button_create(row);
    lv_obj_add_event_cb(no, unlock_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *nl = lv_label_create(no);
    lv_label_set_text(nl, T(T_CLEAR));
    lv_obj_center(nl);

    lv_obj_t *ok = lv_button_create(row);
    lv_obj_add_event_cb(ok, unlock_ok_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ol = lv_label_create(ok);
    lv_label_set_text(ol, T(T_SAVE));
    lv_obj_center(ol);
}

static void lock_en_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool want = lv_obj_has_state(sw, LV_STATE_CHECKED);
    s_lock_sw = sw;

    if (!want && os_lock_has_pin()) { ask_pin_to_disable(sw); return; }
    os_lock_set_enabled(want);
}
static void pin_save_cb(lv_event_t *e)
{
    (void)e;
    if (!s_pin_ta) return;
    const char *pin = lv_textarea_get_text(s_pin_ta);
    if (strlen(pin) != PIN_LEN) {          /* enforce a fixed 6-digit PIN */
        set_hint(T_PIN_BAD, 0xe5484d);
        return;
    }
    os_lock_set_pin(pin);
    lv_textarea_set_text(s_pin_ta, "");
    set_hint(T_PIN_OK, 0x2f9e44);
}
static void pin_clear_cb(lv_event_t *e)
{
    (void)e;
    os_lock_set_pin("");
    if (s_pin_ta) lv_textarea_set_text(s_pin_ta, "");
    set_hint(T_PIN_HELP, 0x7d8590);
}
static void lock_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    lv_obj_t *er = ctl_row(c, T(T_LOCK_EN));
    lv_obj_t *sw = lv_switch_create(er);
    if (os_lock_enabled()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, lock_en_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *pl = lv_label_create(c);
    lv_label_set_text(pl, T(T_LOCK_PIN));
    lv_obj_set_style_text_color(pl, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_pad_top(pl, 8, LV_PART_MAIN);

    s_pin_ta = lv_textarea_create(c);
    lv_obj_set_width(s_pin_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_pin_ta, true);
    lv_textarea_set_password_mode(s_pin_ta, true);
    lv_textarea_set_accepted_chars(s_pin_ta, "0123456789");
    lv_textarea_set_max_length(s_pin_ta, PIN_LEN);
    os_input_bind_number(s_pin_ta);

    s_pin_hint = lv_label_create(c);
    lv_label_set_text(s_pin_hint, T(T_PIN_HELP));
    lv_obj_set_style_text_color(s_pin_hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_pin_hint, 6, LV_PART_MAIN);

    lv_obj_t *br = lv_obj_create(c);
    lv_obj_set_width(br, LV_PCT(100));
    lv_obj_set_height(br, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(br, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(br, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(br, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *save = lv_button_create(br);
    lv_obj_set_flex_grow(save, 1);
    lv_obj_add_event_cb(save, pin_save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(save));
    lv_label_set_text(lv_obj_get_child(save, 0), T(T_SAVE));
    lv_obj_t *clr = lv_button_create(br);
    lv_obj_set_flex_grow(clr, 1);
    lv_obj_add_event_cb(clr, pin_clear_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(clr));
    lv_label_set_text(lv_obj_get_child(clr, 0), T(T_CLEAR));
}


static void network_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    if (!svc_net_available()) {
        info_row(c, "Ethernet", T(T_NET_NA));
        return;
    }
    net_status_t st;
    svc_net_get(&st);
    info_row(c, "Ethernet", st.connected ? T(T_NET_CONN) : "...");
    info_row(c, "IP", st.connected ? st.ip : "-");
    info_row(c, T(T_GATEWAY), st.connected ? st.gw : "-");
    info_row(c, T(T_NETMASK), st.connected ? st.netmask : "-");
}

/* --- date & time detail --- */

static void clock24_cb(lv_event_t *e)
{
    os_time_set_24h(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void tz_cb(lv_event_t *e)
{
    int i = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    os_time_set_zone(os_time_zone_posix(i), os_time_zone_label(i));
}
static void datefmt_cb(lv_event_t *e)
{
    os_time_set_date_fmt((os_date_fmt_t)lv_dropdown_get_selected(lv_event_get_target(e)));
}
/* Automatic / Monday / Sunday -> the preference os_time stores (-1 / 0 / 6).
 *
 * A setting rather than a table keyed on the language, because the first day of
 * the week is a REGION rule: en-GB starts Monday and en-US Sunday, pt-PT Monday
 * and pt-BR Sunday. No language we ship can decide it alone. */
static void weekstart_cb(lv_event_t *e)
{
    static const int PREF[3] = {-1, 0, 6};
    uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i < 3) os_time_set_week_start(PREF[i]);
}
static void datetime_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    lv_obj_t *cr = ctl_row(c, D(D_CLOCK24));
    lv_obj_t *sw = lv_switch_create(cr);
    if (os_time_is_24h()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, clock24_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *tr = ctl_row(c, D(D_TIMEZONE));
    lv_obj_t *tz = lv_dropdown_create(tr);
    lv_obj_set_width(tz, 150);
    char zopts[512];
    zopts[0] = '\0';
    for (int i = 0; i < os_time_zone_count(); i++) {
        strlcat(zopts, os_time_zone_label(i), sizeof(zopts));
        if (i + 1 < os_time_zone_count()) strlcat(zopts, "\n", sizeof(zopts));
    }
    lv_dropdown_set_options(tz, zopts);
    for (int i = 0; i < os_time_zone_count(); i++) {
        if (strcmp(os_time_zone_label(i), os_time_tz_label()) == 0) {
            lv_dropdown_set_selected(tz, i);
            break;
        }
    }
    lv_obj_add_event_cb(tz, tz_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *dr = ctl_row(c, D(D_DATEFMT));
    lv_obj_t *df = lv_dropdown_create(dr);
    lv_obj_set_width(df, 150);
    lv_dropdown_set_options(df, "31/12/2026\n12/31/2026\n2026-12-31\n31 Dec 2026");
    lv_dropdown_set_selected(df, (uint32_t)os_time_date_fmt());
    lv_obj_add_event_cb(df, datefmt_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *wr = ctl_row(c, D(D_WEEKSTART));
    lv_obj_t *ws = lv_dropdown_create(wr);
    lv_obj_set_width(ws, 150);
    char wopts[160];
    /* The weekday names come from os_time, so they are already localized and
     * already agree with whatever the calendar draws in its header. They arrive
     * lower-case because that is how Spanish, French, Italian and Portuguese
     * write a weekday mid-sentence — but this is a menu entry, not a sentence,
     * so the first letter is raised. UTF-8 safe: every one of these starts with
     * an ASCII letter in all six languages. */
    char mon[24], sun[24];
    strlcpy(mon, os_time_weekday_name(0), sizeof(mon));
    strlcpy(sun, os_time_weekday_name(6), sizeof(sun));
    if (mon[0] >= 'a' && mon[0] <= 'z') mon[0] = (char)(mon[0] - 'a' + 'A');
    if (sun[0] >= 'a' && sun[0] <= 'z') sun[0] = (char)(sun[0] - 'a' + 'A');
    snprintf(wopts, sizeof(wopts), "%s\n%s\n%s", D(D_WK_AUTO), mon, sun);
    lv_dropdown_set_options(ws, wopts);
    int pref = os_time_week_start_pref();
    lv_dropdown_set_selected(ws, pref == 0 ? 1 : (pref == 6 ? 2 : 0));
    lv_obj_add_event_cb(ws, weekstart_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* --- battery detail --- */

static void fmt_minutes(int mins, char *out, size_t n)
{
    if (mins < 0) { strlcpy(out, "\xE2\x80\x94", n); return; }  /* em dash */
    if (mins < 60) snprintf(out, n, "%d min", mins);
    else snprintf(out, n, "%dh %02dm", mins / 60, mins % 60);
}

static int64_t battery_last_full(void)
{
    nvs_handle_t h;
    int64_t ts = 0;
    if (nvs_open("battery", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i64(h, "lastfull", &ts);
        nvs_close(h);
    }
    return ts;
}

static void battery_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    board_battery_t b;
    if (!board_battery_read(&b) || !b.present) {
        info_row(c, D(D_BAT_STATUS), D(D_BAT_NA));
        return;
    }

    char v[40];
    const char *status = b.full ? D(D_FULL) : (b.charging ? D(D_CHARGING) : D(D_DISCHARGING));
    info_row(c, D(D_BAT_STATUS), status);

    snprintf(v, sizeof(v), "%d%%", b.percent);
    info_row(c, D(D_LEVEL), v);

    fmt_minutes(b.minutes_left, v, sizeof(v));
    info_row(c, b.charging ? D(D_TOFULL) : D(D_TOEMPTY), v);

    if (b.health >= 0) { snprintf(v, sizeof(v), "%d%%", b.health); info_row(c, D(D_HEALTH), v); }
    if (b.cycles >= 0) { snprintf(v, sizeof(v), "%d", b.cycles);   info_row(c, D(D_CYCLES), v); }

    int64_t ts = battery_last_full();
    if (ts > 1700000000) {
        os_time_stamp((long long)ts, v, sizeof(v));  /* follows the chosen date format */
        info_row(c, D(D_LASTFULL), v);
    } else {
        info_row(c, D(D_LASTFULL), D(D_UNKNOWN));
    }
}

/* --- factory reset detail --- */

static void reset_do_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lv_obj_has_state(btn, LV_STATE_USER_1)) {   /* second tap: execute */
        nvs_flash_erase();
        esp_restart();
        return;
    }
    lv_obj_add_state(btn, LV_STATE_USER_1);          /* first tap: arm */
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xda3633), LV_PART_MAIN);
    lv_label_set_text(lbl, D(D_RESET_CONFIRM));
}
static void reset_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    lv_obj_t *warn = lv_label_create(c);
    lv_label_set_text(warn, D(D_RESET_WARN));
    lv_label_set_long_mode(warn, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(warn, LV_PCT(100));
    lv_obj_set_style_text_color(warn, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(warn, 8, LV_PART_MAIN);

    lv_obj_t *btn = lv_button_create(c);
    lv_obj_set_width(btn, LV_PCT(100));
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x8e2a2a), LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(btn, reset_do_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(btn);
    lv_label_set_text_fmt(bl, "%s  %s", LV_SYMBOL_TRASH, D(D_RESET_BTN));
    lv_obj_center(bl);
}

/* --- storage detail --- */

static void gb(uint64_t bytes, char *out, size_t n)
{
    double g = (double)bytes / (1024.0 * 1024.0 * 1024.0);
    if (g >= 1.0) snprintf(out, n, "%.1f GB", g);
    else snprintf(out, n, "%.0f MB", (double)bytes / (1024.0 * 1024.0));
}

static void storage_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    uint64_t total = 0, freeb = 0;
    if (!board_sd_usage(&total, &freeb)) {
        info_row(c, "microSD", D(D_SD_NONE));
        return;
    }
    char v[32];
    gb(total, v, sizeof(v));            info_row(c, D(D_SD_TOTAL), v);
    gb(total - freeb, v, sizeof(v));    info_row(c, D(D_SD_USED), v);
    gb(freeb, v, sizeof(v));            info_row(c, D(D_SD_FREE), v);

    lv_obj_t *bar = lv_bar_create(c);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 8);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x2f9e44), LV_PART_INDICATOR);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, total ? (int32_t)(((total - freeb) * 100) / total) : 0, LV_ANIM_OFF);
}

/* --- Sound & haptics ---
 * Everything the control centre offers lives here too, so Settings is a
 * complete surface rather than a subset. */

static void volume_cb(lv_event_t *e)
{
    os_audio_set_volume((int)lv_slider_get_value(lv_event_get_target(e)));
}
static void ringer_cb(lv_event_t *e)
{
    os_audio_set_ringer((os_ringer_t)lv_dropdown_get_selected(lv_event_get_target(e)));
}
static void haptic_en_cb(lv_event_t *e)
{
    os_haptic_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void haptic_keys_cb(lv_event_t *e)
{
    os_haptic_set_keys_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void haptic_str_cb(lv_event_t *e)
{
    os_haptic_set_strength((int)lv_slider_get_value(lv_event_get_target(e)));
    os_haptic_click();          /* feel the change you just made */
}

static void sound_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    lv_obj_t *vr = ctl_row(c, D(D_VOLUME));
    lv_obj_t *vol = lv_slider_create(vr);
    lv_obj_set_width(vol, 150);
    lv_slider_set_range(vol, 0, 100);
    lv_slider_set_value(vol, os_audio_volume(), LV_ANIM_OFF);
    lv_obj_add_event_cb(vol, volume_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mirror_add(vol, MIRROR_SLIDER, rd_volume);

    lv_obj_t *rr = ctl_row(c, D(D_RINGER));
    lv_obj_t *rd = lv_dropdown_create(rr);
    lv_obj_set_width(rd, 130);
    char opts[64];
    snprintf(opts, sizeof(opts), "%s\n%s\n%s", D(D_R_SOUND), D(D_R_VIB), D(D_R_SIL));
    lv_dropdown_set_options(rd, opts);
    lv_dropdown_set_selected(rd, (uint32_t)os_audio_ringer());
    lv_obj_add_event_cb(rd, ringer_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mirror_add(rd, MIRROR_DROPDOWN, rd_ringer);

    /* No early return here: the haptic rows are what is absent, not the rest of
     * the screen. It used to `return`, which quietly skipped everything added
     * below it — mirror_start() among them, so the volume and ringer stopped
     * following the control centre on any device without an actuator. */
    if (!os_haptic_available()) {
        info_row(c, D(D_HAPTIC), D(D_NO_HAPTIC));
        mirror_start(c);
        return;
    }

    lv_obj_t *hr = ctl_row(c, D(D_HAPTIC));
    lv_obj_t *hsw = lv_switch_create(hr);
    if (os_haptic_enabled()) lv_obj_add_state(hsw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(hsw, haptic_en_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *kr = ctl_row(c, D(D_HAPTIC_KEYS));
    lv_obj_t *ksw = lv_switch_create(kr);
    if (os_haptic_keys_enabled()) lv_obj_add_state(ksw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(ksw, haptic_keys_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *sr = ctl_row(c, D(D_HAPTIC_STR));
    lv_obj_t *str = lv_slider_create(sr);
    lv_obj_set_width(str, 150);
    lv_slider_set_range(str, 0, 100);
    lv_slider_set_value(str, os_haptic_strength(), LV_ANIM_OFF);
    lv_obj_add_event_cb(str, haptic_str_cb, LV_EVENT_VALUE_CHANGED, NULL);

    mirror_start(c);
}

/* --- background services (the control centre's other two toggles) --- */

/* One handler for the four radios. os_radio_set() owns the exclusion rule —
 * the C6 runs one mode — so the switch you did not touch moves on its own, and
 * the mirror timer is what makes it visible without rebuilding the screen. */
static void radio_cb(lv_event_t *e)
{
    os_radio_t r = (os_radio_t)(uintptr_t)lv_event_get_user_data(e);
    os_radio_set(r, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void trackers_cb(lv_event_t *e)
{
    os_svc_set_enabled(OS_SVC_TRACKERS,
                       lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void airplane_cb(lv_event_t *e)
{
    os_airplane_set(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

/* One screen per radio, the way a phone does it, instead of a single
 * "Background services" list. Each is now a place a radio's own settings can
 * grow into — Wi-Fi wants a network list and a password, Meshtastic wants a
 * region and a channel — which the one shared screen had nowhere to put. */

static void radio_switch(lv_obj_t *c, int label, os_radio_t r, int (*read)(void))
{
    lv_obj_t *row = ctl_row(c, D(label));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_add_event_cb(sw, radio_cb, LV_EVENT_VALUE_CHANGED,
                        (void *)(uintptr_t)r);
    mirror_add(sw, MIRROR_SWITCH, read);
}

static void radio_note(lv_obj_t *c, const char *text)
{
    lv_obj_t *n = lv_label_create(c);
    lv_label_set_text(n, text);
    lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(n, LV_PCT(100));
    lv_obj_set_style_text_color(n, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(n, 10, LV_PART_MAIN);
}

/* Signal as bars, because dBm is a logarithmic scale most people cannot place.
 * The thresholds are the usual Wi-Fi ones: -55 is excellent, -67 is the floor
 * for video, -75 is workable, -85 is barely there. */
static const char *wifi_bars(float dbm)
{
    if (dbm >= -55.0f) return AETHER_SYM_WIFI_4;
    if (dbm >= -67.0f) return AETHER_SYM_WIFI_3;
    if (dbm >= -75.0f) return AETHER_SYM_WIFI_2;
    if (dbm >= -85.0f) return AETHER_SYM_WIFI_1;
    return AETHER_SYM_WIFI_0;
}

/* One network: name, signal, and whether it will ask for a password.
 *
 * The padlock shows only when there IS one — an open network gets no icon
 * rather than an open padlock, so the eye can find the exceptions. It comes
 * from scan_auth_is_open(), which deliberately keeps OWE out of "open": OWE
 * takes no password but is encrypted, and calling it open would be a lie about
 * the traffic. */

/* ------------------------------------------------- one network, in detail
 *
 * Everything here comes from having LISTENED. The fields that only exist once
 * you are on the network — address, gateway, DNS — are deliberately absent
 * rather than shown as dashes: a column of dashes does not inform, it just
 * looks broken. They arrive with the section that can fill them.
 *
 * There is no "Join" button either. Joining needs the co-processor, which is
 * not fitted, and this codebase's own rule is that a control which cannot work
 * is worse than no control (os_ctrl's screenshot tile follows it too).
 */
static uint8_t s_net_bssid[6];

static const scan_net_t *net_selected(void)
{
    /* Looked up by BSSID every time rather than held as a pointer: the table
     * is re-sorted and aged under us, so a pointer taken at build time is a
     * different network a second later, or freed. */
    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n; i++)
        if (memcmp(t->e[i].bssid, s_net_bssid, 6) == 0) return &t->e[i];
    return NULL;
}

/* The last minute of signal, drawn rather than tabulated: the shape is the
 * point — whether it is steady, drifting or bouncing — and no three numbers
 * carry that. Scaled to its own min/max, so a flat weak trace still reads as
 * flat instead of as a line at the bottom. */
static void spark_draw(lv_event_t *ev)
{
    lv_obj_t *o = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    const scan_net_t *n = net_selected();
    if (!n) return;

    int8_t h[SCAN_HIST_LEN];
    size_t cnt = scan_net_history(n, h, SCAN_HIST_LEN);
    if (cnt < 2) return;

    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int32_t w = lv_area_get_width(&a), ht = lv_area_get_height(&a);

    int lo = h[0], hi = h[0];
    for (size_t i = 1; i < cnt; i++) {
        if (h[i] < lo) lo = h[i];
        if (h[i] > hi) hi = h[i];
    }
    if (hi - lo < 6) { int mid = (hi + lo) / 2; lo = mid - 3; hi = mid + 3; }

    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = lv_color_hex(0x58a6ff);
    l.width = 2;
    l.opa = LV_OPA_COVER;
    l.round_start = l.round_end = 1;
    for (size_t i = 1; i < cnt; i++) {
        float x0 = (float)(i - 1) * (float)w / (float)(cnt - 1);
        float x1 = (float)i       * (float)w / (float)(cnt - 1);
        float y0 = (float)ht - (float)(h[i-1] - lo) * (float)ht / (float)(hi - lo);
        float y1 = (float)ht - (float)(h[i]   - lo) * (float)ht / (float)(hi - lo);
        l.p1.x = (float)a.x1 + x0; l.p1.y = (float)a.y1 + y0;
        l.p2.x = (float)a.x1 + x1; l.p2.y = (float)a.y1 + y1;
        lv_draw_line(layer, &l);
    }
}

/* A small heading above a card, so "what the signal is doing" and "what the
 * network is" read as two answers rather than one list of nine rows. */
static void group_head(lv_obj_t *root, const char *text)
{
    lv_obj_t *h = lv_label_create(root);
    lv_label_set_text(h, text);
    lv_obj_set_style_text_color(h, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_left(h, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_top(h, 6, LV_PART_MAIN);
}

/* Seconds while that reads naturally, minutes once it does not. A network heard
 * for 2 400 s is one heard for 40 minutes, and only one of those is a fact
 * anybody can hold. */
static void duration_str(char *out, size_t cap, uint32_t secs)
{
    if (secs < 120) snprintf(out, cap, "%lu s", (unsigned long)secs);
    else            snprintf(out, cap, "%lu min", (unsigned long)(secs / 60));
}

static void net_info_create(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    const scan_net_t *n = net_selected();
    if (!n) { info_row(c, D(D_SIGNAL), "—"); return; }

    /* detail_root() hands back a card already made, so the first heading has to
     * be moved above it rather than added before it. */
    group_head(root, D(D_SIGNAL));
    lv_obj_move_to_index(lv_obj_get_child(root, lv_obj_get_child_count(root) - 1), 0);

    char buf[64];

    /* --- signal --- */
    lv_obj_t *r = ctl_row(c, D(D_NOW));
    snprintf(buf, sizeof buf, "%d dBm", (int)lroundf(n->rssi.value));
    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, buf);
    lv_obj_set_style_text_color(v, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_t *bars = lv_label_create(r);
    lv_label_set_text(bars, wifi_bars(n->rssi.value));
    lv_obj_set_style_text_font(bars, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(bars, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *sr = ctl_row(c, D(D_LAST60));
    lv_obj_t *sp = lv_obj_create(sr);
    lv_obj_set_size(sp, 170, 34);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(sp, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(sp, 0, LV_PART_MAIN);
    lv_obj_remove_flag(sp, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(sp, spark_draw, LV_EVENT_DRAW_MAIN, NULL);

    /* --- the network --- */
    group_head(root, D(D_NET));
    c = make_card(root);
    info_row(c, D(D_SECURITY), scan_auth_is_open((scan_auth_t)n->auth)
                               ? D(D_OPEN_NET) : scan_auth_name((scan_auth_t)n->auth));
    snprintf(buf, sizeof buf, "%u", n->channel);
    info_row(c, D(D_CHANNEL), buf);
    info_row(c, D(D_BAND), "2,4 GHz");
    scan_phy_str(buf, sizeof buf, n->phy, n->sec);
    info_row(c, D(D_PHY), buf[0] ? buf : "—");
    snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X",
             n->bssid[0], n->bssid[1], n->bssid[2],
             n->bssid[3], n->bssid[4], n->bssid[5]);
    info_row(c, D(D_BSSID), buf);
    duration_str(buf, sizeof buf, (lv_tick_get() - n->first_seen_ms) / 1000);
    info_row(c, D(D_SEEN_SINCE), buf);
    snprintf(buf, sizeof buf, "%lu", (unsigned long)n->sightings);
    info_row(c, D(D_BEACONS), buf);

    lv_obj_t *note = lv_label_create(root);
    lv_label_set_text(note, D(D_JOIN_LATER));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_text_color(note, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(note, 10, LV_PART_MAIN);
}

static void net_clicked(lv_event_t *e)
{
    const scan_net_t *n = lv_event_get_user_data(e);
    memcpy(s_net_bssid, n->bssid, 6);
    os_haptic_tick();
    /* The title is the SSID, so it has to be copied: os_view_push copies the
     * string, but the row it came from may be gone by the time we look again. */
    static char title[SCAN_SSID_MAX];
    snprintf(title, sizeof title, "%s", n->ssid[0] ? n->ssid : D(D_HIDDEN));
    os_view_t vw = { .title = title, .on_create = net_info_create };
    os_view_push(&vw);
}

static void net_row(lv_obj_t *card, const scan_net_t *n)
{
    lv_obj_t *r = ctl_row(card, n->ssid[0] ? n->ssid : D(D_HIDDEN));
    lv_obj_add_event_cb(r, net_clicked, LV_EVENT_CLICKED, (void *)n);

    /* The name takes the slack; everything after it sits in fixed columns.
     * ctl_row spaces its children apart, which is right for a label and one
     * control and wrong for a table — the readings came out ragged, each row's
     * dBm at its own x depending on how long the name was. */
    lv_obj_t *name = lv_obj_get_child(r, 0);
    lv_obj_set_flex_grow(name, 1);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);

    /* The padlock's column exists whether or not there is a padlock in it, so
     * an open network does not pull the whole row left. Open gets no icon
     * rather than an open padlock, so the eye can find the exceptions.
     * scan_auth_is_open() keeps OWE out of "open" on purpose: it takes no
     * password but is encrypted, and calling it open would be a lie about the
     * traffic. */
    lv_obj_t *lk = lv_label_create(r);
    lv_obj_set_width(lk, 22);
    lv_label_set_text(lk, scan_auth_is_open((scan_auth_t)n->auth)
                          ? "" : AETHER_SYM_LOCK);
    lv_obj_set_style_text_font(lk, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lk, lv_color_hex(0x8b949e), LV_PART_MAIN);

    char sig[16];
    snprintf(sig, sizeof sig, "%d dBm", (int)lroundf(n->rssi.value));
    lv_obj_t *db = lv_label_create(r);
    lv_obj_set_width(db, 76);
    lv_obj_set_style_text_align(db, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_text(db, sig);
    lv_obj_set_style_text_font(db, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(db, lv_color_hex(0x8b949e), LV_PART_MAIN);

    lv_obj_t *bars = lv_label_create(r);
    lv_obj_set_width(bars, 26);
    lv_obj_set_style_text_align(bars, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_text(bars, wifi_bars(n->rssi.value));
    lv_obj_set_style_text_font(bars, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(bars, lv_color_hex(0xe6edf3), LV_PART_MAIN);
}

static void wifi_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    radio_switch(c, D_WIFI, OS_RADIO_WIFI, rd_wifi);

    /* The networks around you, which the scanner already has whichever mode
     * the co-processor is in. Joining one needs credentials and the hosted
     * stack, neither of which exists yet — so this lists what is really there
     * and does not offer a button that would do nothing. */
    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n && i < 16; i++) net_row(c, &t->e[i]);
    radio_note(c, D(D_WIFI_NOTE));
    mirror_start(c);
}

static void bt_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    radio_switch(c, D_BT, OS_RADIO_BT, rd_bt);
    radio_note(c, D(D_BT_NOTE));

    /* The tracker watch lives here rather than in its own section: it is a
     * watch over the Bluetooth scan, and it is where somebody looking for
     * "why did my device warn me about a tag" would go. */
    lv_obj_t *c2 = make_card(root);
    lv_obj_t *row = ctl_row(c2, D(D_TRACKERS));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_add_event_cb(sw, trackers_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mirror_add(sw, MIRROR_SWITCH, rd_trk);
    radio_note(root, D(D_TRACKERS_NOTE));

    mirror_start(c);
}

static void rid_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    radio_switch(c, D_RID_BG, OS_RADIO_RID, rd_rid);
    radio_note(c, D(D_RID_NOTE));
    mirror_start(c);
}

static void mesh_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);
    radio_switch(c, D_MESH_BG, OS_RADIO_MESH, rd_mesh);
    radio_note(c, D(D_MESH_NOTE));
    mirror_start(c);
}

/* --- GNSS detail --- */

static void gps_en_cb(lv_event_t *e)
{
    svc_gnss_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void cons_cb(lv_event_t *e)
{
    svc_gnss_set_constellations((int)lv_dropdown_get_selected(lv_event_get_target(e)));
}
static const int RATES[] = {1, 2, 5};
static void rate_cb(lv_event_t *e)
{
    uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i < 3) svc_gnss_set_rate_hz(RATES[i]);
}
static void restart_cb(lv_event_t *e)
{
    svc_gnss_restart((int)(intptr_t)lv_event_get_user_data(e));
}

static void gnss_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    lv_obj_t *er = ctl_row(c, D(D_GPS_EN));
    lv_obj_t *sw = lv_switch_create(er);
    mirror_add(sw, MIRROR_SWITCH, rd_gps);
    if (svc_gnss_enabled()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, gps_en_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *cr = ctl_row(c, D(D_CONS));
    lv_obj_t *cd = lv_dropdown_create(cr);
    lv_obj_set_width(cd, 170);
    lv_dropdown_set_options(cd, "GPS\nGPS + GLONASS\nGPS + BeiDou\nGPS + GLONASS + BeiDou\n"
                                "GLONASS\nBeiDou\nBeiDou + GLONASS");
    lv_dropdown_set_selected(cd, (uint32_t)svc_gnss_constellations());
    lv_obj_add_event_cb(cd, cons_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *rr = ctl_row(c, D(D_RATE));
    lv_obj_t *rd = lv_dropdown_create(rr);
    lv_obj_set_width(rd, 100);
    lv_dropdown_set_options(rd, "1 Hz\n2 Hz\n5 Hz");
    for (int i = 0; i < 3; i++) {
        if (RATES[i] == svc_gnss_rate_hz()) { lv_dropdown_set_selected(rd, i); break; }
    }
    lv_obj_add_event_cb(rd, rate_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* Live readout — this doubles as the field diagnostic when a fix won't come. */
    gnss_state_t st;
    svc_gnss_state(&st);
    char v[48];
    snprintf(v, sizeof(v), "%s  ·  %d/%d %s",
             svc_gnss_running() ? "on" : "idle",
             st.sats_used, st.sats_in_view,
             st.fix == GNSS_FIX_3D ? "3D" : st.fix == GNSS_FIX_2D ? "2D" : "-");
    info_row(c, D(D_GNSS_STATE), v);

    lv_obj_t *lbl = lv_label_create(c);
    lv_label_set_text(lbl, D(D_RESTART));
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_pad_top(lbl, 8, LV_PART_MAIN);

    lv_obj_t *br = lv_obj_create(c);
    lv_obj_set_width(br, LV_PCT(100));
    lv_obj_set_height(br, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(br, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(br, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(br, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(br, LV_OBJ_FLAG_SCROLLABLE);

    static const int MODES[] = {0, 1, 2};
    const int LBL[] = {D_HOT, D_WARM, D_COLD};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = lv_button_create(br);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
        lv_obj_add_event_cb(b, restart_cb, LV_EVENT_CLICKED, (void *)(intptr_t)MODES[i]);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, D(LBL[i]));
        lv_obj_center(l);
    }

    mirror_start(c);
}

/* --- Maps detail --- */

#define MAPS_ROOT "/sdcard/maps"

/* Walk the tile tree once: how many tiles and how much card they take. */
static void tile_usage(const char *dir, int depth, int *count, uint64_t *bytes)
{
    if (depth > 3) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char sub[512];
        if (snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name) >= (int)sizeof(sub)) continue;
        struct stat st;
        if (stat(sub, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) tile_usage(sub, depth + 1, count, bytes);
        else { (*count)++; *bytes += (uint64_t)st.st_size; }
    }
    closedir(d);
}

static lv_obj_t *s_url_ta;
static lv_obj_t *s_key_ta;

static void dl_en_cb(lv_event_t *e)
{
    svc_tiles_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void url_done_cb(lv_event_t *e)
{
    svc_tiles_set_url(lv_textarea_get_text(lv_event_get_target(e)));
}
static void key_done_cb(lv_event_t *e)
{
    svc_tiles_set_apikey(lv_textarea_get_text(lv_event_get_target(e)));
}

/* Depth-first delete of the cached tree for the active source. */
static void rm_tree(const char *dir, int depth)
{
    if (depth > 4) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char sub[512];
        if (snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name) >= (int)sizeof(sub)) continue;
        struct stat st;
        if (stat(sub, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) rm_tree(sub, depth + 1);
        else remove(sub);
    }
    closedir(d);
    rmdir(dir);
}

static void clear_tiles_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    /* This can delete tiles the user put there by hand, so make it deliberate. */
    if (!lv_obj_has_state(btn, LV_STATE_USER_1)) {
        lv_obj_add_state(btn, LV_STATE_USER_1);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xda3633), LV_PART_MAIN);
        lv_label_set_text(lbl, D(D_CLEAR_OK));
        return;
    }
    char dir[320];
    snprintf(dir, sizeof(dir), "%s/%s", MAPS_ROOT, svc_tiles_source());
    rm_tree(dir, 0);
    os_view_pop();
}

static void maps_detail(lv_obj_t *root)
{
    lv_obj_t *c = detail_root(root);

    if (!board_sd_mounted()) { info_row(c, "microSD", D(D_SD_NONE)); return; }

    /* Sources are just the subdirectories of the tile root. */
    char sources[128] = {0};
    int nsrc = 0;
    DIR *d = opendir(MAPS_ROOT);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && nsrc < 6) {
            if (e->d_name[0] == '.') continue;
            char sub[320];
            snprintf(sub, sizeof(sub), "%s/%s", MAPS_ROOT, e->d_name);
            struct stat st;
            if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (nsrc) strlcat(sources, "\n", sizeof(sources));
            strlcat(sources, e->d_name, sizeof(sources));
            nsrc++;
        }
        closedir(d);
    }

    if (nsrc == 0) {
        info_row(c, D(D_TILE_SRC), D(D_TILE_NONE));
    } else {
        lv_obj_t *sr = ctl_row(c, D(D_TILE_SRC));
        lv_obj_t *dd = lv_dropdown_create(sr);
        lv_obj_set_width(dd, 150);
        lv_dropdown_set_options(dd, sources);
    }

    int count = 0;
    uint64_t bytes = 0;
    tile_usage(MAPS_ROOT, 0, &count, &bytes);
    char v[48];
    snprintf(v, sizeof(v), "%d  ·  %.1f MB", count, (double)bytes / (1024.0 * 1024.0));
    info_row(c, D(D_TILE_USED), v);

    /* --- downloads --- */

    lv_obj_t *dr = ctl_row(c, D(D_DL));
    lv_obj_t *dsw = lv_switch_create(dr);
    if (svc_tiles_enabled()) lv_obj_add_state(dsw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(dsw, dl_en_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *ul = lv_label_create(c);
    lv_label_set_text(ul, D(D_DL_URL));
    lv_obj_set_style_text_color(ul, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_pad_top(ul, 6, LV_PART_MAIN);

    s_url_ta = lv_textarea_create(c);
    lv_obj_set_width(s_url_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_url_ta, true);
    lv_textarea_set_placeholder_text(s_url_ta, "https://…/{z}/{x}/{y}.jpg");
    lv_textarea_set_text(s_url_ta, svc_tiles_url());
    lv_obj_add_event_cb(s_url_ta, url_done_cb, LV_EVENT_DEFOCUSED, NULL);
    os_input_bind(s_url_ta);

    lv_obj_t *kl = lv_label_create(c);
    lv_label_set_text(kl, D(D_DL_KEY));
    lv_obj_set_style_text_color(kl, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    s_key_ta = lv_textarea_create(c);
    lv_obj_set_width(s_key_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_key_ta, true);
    lv_textarea_set_placeholder_text(s_key_ta, "{apikey}");
    lv_textarea_set_text(s_key_ta, svc_tiles_apikey());
    lv_obj_add_event_cb(s_key_ta, key_done_cb, LV_EVENT_DEFOCUSED, NULL);
    os_input_bind(s_key_ta);

    tiles_stats_t ts;
    svc_tiles_stats(&ts);
    char sv[48];
    snprintf(sv, sizeof(sv), "%d / %d / %d", ts.pending, ts.done, ts.failed + ts.rejected);
    info_row(c, D(D_DL_STATS), sv);

    lv_obj_t *clr = lv_button_create(c);
    lv_obj_set_width(clr, LV_PCT(100));
    lv_obj_set_style_bg_color(clr, lv_color_hex(0x8e2a2a), LV_PART_MAIN);
    lv_obj_set_style_radius(clr, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(clr, clear_tiles_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(clr);
    lv_label_set_text_fmt(cl, "%s  %s", LV_SYMBOL_TRASH, D(D_CLEAR));
    lv_obj_center(cl);

    lv_obj_t *hint = lv_label_create(c);
    lv_label_set_text(hint, D(D_DL_NOTE));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_obj_set_style_text_color(hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(hint, 8, LV_PART_MAIN);
}

/* --- the section list --- */

typedef struct {
    int          title;
    const char  *icon;
    uint32_t     color;
    void       (*build)(lv_obj_t *root);
    /* Right-hand text, iOS-style: "Sí", "Sin conexión". NULL for a chevron
     * with nothing beside it. */
    const char *(*status)(void);
    /* A switch in the row itself instead of a drill-in, for the one setting
     * that is a plain on/off with nothing behind it. build must be NULL. */
    bool         inline_toggle;
} section_t;

static const char *st_onoff(bool on) { return on ? T(T_ON) : T(T_OFF2); }
static const char *st_wifi(void)  { return st_onoff(os_radio_on(OS_RADIO_WIFI)); }
static const char *st_bt(void)    { return st_onoff(os_radio_on(OS_RADIO_BT)); }
static const char *st_rid(void)   { return st_onoff(os_radio_on(OS_RADIO_RID)); }
static const char *st_mesh(void)  { return st_onoff(os_radio_on(OS_RADIO_MESH)); }
static const char *st_eth(void)
{
    if (!svc_net_available()) return T(T_NET_NA);
    net_status_t n; svc_net_get(&n);
    return n.connected ? T(T_NET_CONN) : T(T_OFF2);
}
static const char *st_gnss(void) { return st_onoff(svc_gnss_enabled()); }

/* Grouped the way a phone groups them: what the device is talking to first,
 * then the device itself, then the sensors, then the dangerous end. A single
 * flat list with "Background services" buried in it made the radios the
 * hardest thing to find and the most often wanted. */
static const section_t SECTIONS[] = {
    /* connections */
    {T_S_AIR,    AETHER_SYM_AIRPLANE,    0xe3902b, NULL,           NULL,     true},
    {T_S_WIFI,   AETHER_SYM_WIFI_ON,     0x1f6feb, wifi_detail,    st_wifi},
    {T_S_BT,     AETHER_SYM_BT_ON,       0x4c8dff, bt_detail,      st_bt},
    {T_S_RID,    AETHER_SYM_REMOTEID,    0x2f9e44, rid_detail,     st_rid},
    {T_S_MESH,   AETHER_SYM_MESH,        0x7048e8, mesh_detail,    st_mesh},
    {T_NETWORK,  AETHER_SYM_ETHERNET,    0x1f9e6e, network_detail, st_eth},
    /* the device */
    {T_DISPLAY,  AETHER_SYM_DISPLAY,     0xe3902b, display_detail},
    {T_DATETIME, AETHER_SYM_CLOCK,       0x1f6feb, datetime_detail},
    {T_SOUND,    AETHER_SYM_VOLUME,      0xe5484d, sound_detail},
    {T_POWER,    AETHER_SYM_BATTERY,     0x2f9e44, battery_detail},
    {T_HOME,     AETHER_SYM_WALLPAPER,   0x7048e8, home_detail},
    {T_LOCK,     AETHER_SYM_LOCK,        0xd29922, lock_detail},
    {T_LANGUAGE, AETHER_SYM_LANGUAGE,    0x1f6feb, language_detail},
    {T_NOTIFS,   AETHER_SYM_BELL,        0xe5484d, notifs_detail},
    {T_STORAGE,  AETHER_SYM_SDCARD,      0x1f9e6e, storage_detail},
    {T_GNSS,     AETHER_SYM_GPS,         0x1f6feb, gnss_detail,    st_gnss},
    {T_MAPS,     AETHER_SYM_MAPS,        0x2f9e44, maps_detail},
    {T_ABOUT,    AETHER_SYM_INFO,        0x7d8590, about_detail},
    {T_RESET,    AETHER_SYM_WARNING,     0xda3633, reset_detail},
};
#define SECTION_COUNT ((int)(sizeof(SECTIONS) / sizeof(SECTIONS[0])))

static void section_cb(lv_event_t *e)
{
    const section_t *s = (const section_t *)lv_event_get_user_data(e);
    os_view_t v = {.title = T(s->title), .on_create = s->build, .on_destroy = NULL};
    os_view_push(&v);
}

static void add_list_row(lv_obj_t *card, const section_t *s, bool last)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_radius(r, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, last ? 0 : 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 10, LV_PART_MAIN);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    /* A row carrying its own switch must not also drill in: the tap would do
     * two things at once. */
    if (!s->inline_toggle)
        lv_obj_add_event_cb(r, section_cb, LV_EVENT_CLICKED, (void *)s);

    lv_obj_t *icon = lv_obj_create(r);
    lv_obj_set_size(icon, 28, 28);
    lv_obj_set_style_radius(icon, 7, LV_PART_MAIN);
    lv_obj_set_style_bg_color(icon, lv_color_hex(s->color), LV_PART_MAIN);
    lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *sym = lv_label_create(icon);
    /* Every section icon comes from the Aether set now. Picking the face by
     * codepoint range did not work: LVGL's own symbols are FontAwesome mapped
     * into the same private-use block, so half the list drew blank squares. */
    lv_obj_set_style_text_font(sym, &aether_icons_20, LV_PART_MAIN);
    lv_label_set_text(sym, s->icon);
    lv_obj_set_style_text_color(sym, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(sym);

    lv_obj_t *label = lv_label_create(r);
    lv_label_set_text(label, T(s->title));
    lv_obj_set_style_text_color(label, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_flex_grow(label, 1);

    if (s->inline_toggle) {
        lv_obj_t *sw = lv_switch_create(r);
        lv_obj_add_event_cb(sw, airplane_cb, LV_EVENT_VALUE_CHANGED, NULL);
        mirror_add(sw, MIRROR_SWITCH, rd_air);
        return;                      /* no status text, no chevron */
    }

    if (s->status) {
        lv_obj_t *st = lv_label_create(r);
        lv_label_set_text(st, s->status());
        lv_obj_set_style_text_font(st, &aether_font_16, LV_PART_MAIN);
        lv_obj_set_style_text_color(st, lv_color_hex(0x8b949e), LV_PART_MAIN);
    }

    lv_obj_t *chev = lv_label_create(r);
    lv_label_set_text(chev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(chev, lv_color_hex(0x484f58), LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    /* The name chosen during first-boot setup, as the heading -- it is the one
     * place the user's own label for this device belongs, and until now it was
     * collected and never shown again. */
    lv_obj_t *dev = lv_label_create(root);
    lv_label_set_text(dev, os_setup_device_name());
    /* The user typed this on a keyboard with accents and a symbol page. */
    lv_obj_set_style_text_font(dev, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(dev, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_pad_left(dev, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(dev, 6, LV_PART_MAIN);

    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 14, LV_PART_MAIN);
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    lv_obj_t *card = make_card(root);
    for (int i = 0; i < SECTION_COUNT; i++) {
        add_list_row(card, &SECTIONS[i], i == SECTION_COUNT - 1);
    }
    /* The airplane switch lives on this list, so the list mirrors too — the
     * control centre opens straight over it. */
    mirror_start(root);
}

static const os_app_t SETTINGS_APP = {
    .id = "settings",
    .name = settings_name,
    .icon = AETHER_SYM_SETTINGS,
    .color = 0x8a949e,
    .on_create = on_create,
    .on_destroy = NULL,
};

void app_settings_register(void) { os_app_register(&SETTINGS_APP); }
