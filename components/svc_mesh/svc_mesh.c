#include "svc_mesh.h"

#include <string.h>

#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mesh_config.h"
#include <time.h>

#include "mesh_msg.h"
#include "mesh_msgs.h"
#include "mesh_nodedb.h"
#include "mesh_packet.h"
#include "mesh_phy.h"
#include "mesh_pkc.h"
#include "mesh_presets.h"
#include "esp_random.h"
#include "mesh_router.h"
#include "os_notify.h"
#include "os_svc.h"

static const char *TAG = "svc_mesh";

#define POLL_MS 500
#define SAVE_EVERY_TICKS (60000 / POLL_MS)   /* a minute */

/* Meshtastic's own RF constants, and neither is ours to choose.
 *
 * 0x2B is the LoRa sync word every Meshtastic node uses -- NOT LoRaWAN's 0x34,
 * and not the SX126x default of 0x12. The Semtech driver expands the byte into
 * the two register nibbles exactly as RadioLib does, which is what the stock
 * firmware calls, so this passes through unchanged. A wrong sync word is not a
 * degraded link: it is silence. */
#define MESH_SYNC_WORD   0x2B
#define MESH_PREAMBLE    16

static SemaphoreHandle_t s_lock;
static TaskHandle_t      s_task;
static bool              s_configured;
static mesh_router_t     s_router;
static mesh_radio_cfg_t  s_radio;
static char              s_preset[24];
static const char       *s_radio_name = "none";
static bool              s_want_reconfigure;

/* THE CHANNELS, CACHED. The receive path must never touch storage:
 * mesh_config_load() puts 4096 bytes of config text on the stack, which is what
 * crashed the supervisor task an hour ago, and doing it per packet would be
 * worse than that. Copied once when the radio is tuned, read-only after. */
static mesh_channel_t s_channels[MESH_CHANNEL_SLOTS];
static size_t         s_channel_n;

/* WRITTEN BY THE RADIO TASK, READ BY THE SCREEN, AND DELIBERATELY UNLOCKED.
 *
 * These used to be guarded by the same mutex the receive path holds, which made
 * the Settings screen visibly slow on a busy mesh -- the LVGL task blocked on a
 * radio -- and set up a deadlock waiting to happen: the UI takes the LVGL lock
 * and then the mesh lock, while a notification from the receive path takes the
 * mesh lock and then the LVGL lock. Opposite order, two tasks, one hang.
 *
 * There is exactly one writer for each of these and the reader is a display.
 * The worst a torn read can do is show a counter one behind for one frame. */
static volatile uint32_t s_heard, s_malformed, s_decoded;
static volatile int      s_last_rssi_v;
static volatile float    s_last_snr_v;
static volatile int64_t  s_last_heard_v;
static volatile bool s_dirty;

/* THE TRANSMIT QUEUE.
 *
 * Four slots, because a person cannot type faster than the radio can send and
 * anything deeper would only make a backlog somebody has to be told about. The
 * UI fills it, the radio task drains it -- a transmit blocks for the packet's
 * airtime and that must never happen on the task drawing the screen. */
#define TXQ_SLOTS 4

typedef struct {
    mesh_conv_t conv;
    uint32_t    id;
    char        text[MESH_TEXT_MAX];
    bool        nodeinfo;      /* an announcement rather than a text message */
    uint32_t    to;            /* 0 = broadcast */
    bool        want_response; /* "and tell me who YOU are" */
    /* AN ACKNOWLEDGEMENT WE OWE SOMEBODY. The other half of want_ack, and the
     * half this service went without: acks were decoded and never sent, so
     * every direct message anyone sent US stayed unacknowledged on their
     * screen for ever and was retried until they gave up. */
    bool        ack;
    uint32_t    ack_id;        /* the packet id being acknowledged */
    bool        ack_pkc;       /* it arrived sealed, so the reply is too */
} txq_item_t;

static txq_item_t s_txq[TXQ_SLOTS];
static int        s_txq_head, s_txq_count;
static uint32_t   s_node_num;

/* WHAT A TRANSMIT NEEDS, CACHED. tx_one() used to call mesh_config_load() on
 * every packet, which puts CONFIG_TEXT_MAX -- 4096 bytes -- on the stack of a
 * task that has already been shown to be sensitive to exactly that. Nothing in
 * here changes between packets, so it is read once when the radio is tuned. */
static uint8_t s_hop_limit;
/* OUR IDENTITY FOR DIRECT MESSAGES. The private half is read once here and
 * never leaves; the public half is derived rather than stored so the two can
 * never disagree. s_has_key false means every DM falls back to the channel
 * key -- which upstream now refuses, so it means DMs do not work at all. */
static bool    s_has_key;
static uint8_t s_pkc_priv[32];
static uint8_t s_pkc_pub[32];
static char    s_long_name[MESH_LONG_NAME_MAX];
static char    s_short_name[MESH_SHORT_NAME_MAX];   /* node list or history changed since the last save */

/* Defined with the rest of the transmit path further down; the receive path
 * needs it to answer a "who are you". */
static svc_mesh_tx_t txq_push(const txq_item_t *it);

/* WHO HAS ALREADY HAD OUR KEY THIS BOOT. Small on purpose: it is an
 * optimisation, not a record, and the cost of forgetting is one extra packet.
 * Oldest is evicted, so a long conversation with two people cannot push each
 * other out repeatedly. */
#define GREET_SLOTS 8
static uint32_t s_greeted[GREET_SLOTS];
static uint8_t  s_greet_next;

static bool greeted(uint32_t node)
{
    for (int i = 0; i < GREET_SLOTS; i++) if (s_greeted[i] == node) return true;
    return false;
}

static void greet_remember(uint32_t node)
{
    s_greeted[s_greet_next] = node;
    s_greet_next = (uint8_t)((s_greet_next + 1u) % GREET_SLOTS);
}

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

/* --- what arrives off the air --------------------------------------------- */

static void on_rx(const uint8_t *buf, size_t len, int rssi, float snr, void *user)
{
    (void)user;
    mesh_header_t h;

    s_last_rssi_v = rssi;
    s_last_snr_v = snr;
    s_last_heard_v = esp_timer_get_time();

    /* A packet the radio decoded cleanly can still be somebody else's network,
     * or our own coding rate being wrong. Counted apart rather than dropped
     * quietly: the two counts side by side are the first real diagnostic this
     * radio has ever been able to offer. */
    if (!mesh_header_unpack(buf, len, &h)) {
        s_malformed++;
        return;
    }
    s_heard++;

    /* The same sixteen bytes, arriving -- comparing the two is what found
     * the relay_node byte. */
    {
        char hex[64];
        for (int i = 0; i < 16 && i < (int)len; i++)
            snprintf(hex + i * 3, sizeof hex - i * 3, "%02x ", buf[i]);
        ESP_LOGD(TAG, "   RX hdr [%s] from=!%08x ch=%02x hop=%u/%u",
                 hex, (unsigned)h.from, h.channel, h.hop_limit, h.hop_start);
    }


    /* The router decides what this packet is to us -- ours, a repeat, or
     * something to relay. Relaying is not wired up yet; nothing transmits in
     * this tranche. */
    const mesh_rx_t verdict = mesh_router_rx(&s_router, &h);

    /* OUR OWN PACKET, REPEATED BY SOMEBODY. Nothing ever took a message out of
     * MESH_MSG_SENDING, so every message we sent said "sending, attempt 1" for
     * ever -- whether or not it had gone out.
     *
     * A broadcast is never acknowledged in this protocol, so there is no ack to
     * wait for. What there IS, and what means something, is hearing our own
     * packet come back through a relaying neighbour: it left the antenna and at
     * least one node thought it worth repeating. That is what this marks, and
     * it is the strongest claim the air can support. */
    if (verdict == MESH_RX_OURS) {
        if (mesh_msgs_ack(h.id)) s_dirty = true;
    }

    /* TEMPORARY PROBE -- REMOVE BEFORE THIS TRANCHE IS CALLED DONE.
     *
     * One line per packet, off the wire, so the decode can be checked against
     * what is actually flying rather than against a counter. Runs on the PHY's
     * receive task, never on the LVGL one. */
    /* THE PROBE IS GONE, THE INSTRUMENT STAYS.
     *
     * These four lines are how the receive path was proved against a real mesh
     * -- text "uhm" from !f6973ca4, a position that resolved to Caceres, and
     * three nodes naming themselves. At ESP_LOGD they compile out of a normal
     * build entirely, so a busy mesh costs nothing, and the next investigation
     * does not have to write them again. The user-facing readout is the six
     * live rows in Settings > Meshtastic, which need no console at all. */
    static const char *const VERDICT[] = { "dup", "ours", "accept", "relay" };

    /* Try the channels we hold keys for. Failing is the NORMAL outcome for
     * traffic on somebody else's channel -- mesh_msg.h says so in as many words
     * -- so it is counted, not complained about. */
    uint8_t    scratch[MESH_MAX_PAYLOAD_LEN];
    mesh_msg_t msg;

    /* A CHANNEL BYTE OF ZERO MEANS "SEALED TO A PERSON", and it is tried first
     * for the same reason upstream tries it first: no channel hashes to zero,
     * so there is nothing to confuse it with. Only for traffic addressed to
     * us -- a sealed message to somebody else is undecryptable by design, and
     * failing to open it is the correct outcome, not an error.
     *
     * Falls through to the channel path on failure, which is what carries a
     * node that has not learned our key yet. */
    bool decoded = false;
    if (h.channel == 0 && h.to == s_node_num && s_has_key) {
        uint8_t their_pub[32], shared[32];
        if (mesh_nodedb_pkc(h.from, their_pub) &&
            mesh_pkc_shared(s_pkc_priv, their_pub, shared)) {
            decoded = mesh_msg_parse_pkc(buf, len, shared, scratch,
                                         sizeof scratch, &msg);
            memset(shared, 0, sizeof shared);
        }
    }
    if (!decoded) decoded = mesh_msg_parse(buf, len, s_channels, s_channel_n,
                                           scratch, sizeof scratch, &msg);
    if (decoded) s_decoded++;

    /* LOGD, AND WORTH KNOWING WHY NOTHING PRINTS: CONFIG_LOG_MAXIMUM_LEVEL is
     * 3, so this is compiled out entirely rather than merely filtered. An
     * empty log is a fact about the build and not about the radio -- which
     * cost a wrong conclusion once already. */
    ESP_LOGD(TAG, "rx !%08x -> !%08x id %08x ch %02x hop %u/%u%s%s  %ub  "
                  "%d dBm SNR %.1f  %s  %s",
             (unsigned)h.from, (unsigned)h.to, (unsigned)h.id,
             h.channel, h.hop_limit, h.hop_start,
             h.want_ack ? " ack" : "", h.via_mqtt ? " mqtt" : "",
             (unsigned)(len - MESH_HEADER_LEN), rssi, (double)snr,
             verdict <= MESH_RX_RELAY ? VERDICT[verdict] : "?",
             decoded ? "DECRYPTED" : "sealed");
    /* THE NODE LIST LEARNS FROM EVERY PACKET, INCLUDING DUPLICATES.
     *
     * A repeat arriving through a nearer relay is better link information than
     * the original -- one of these was heard at -107 dBm and again at -27 -- so
     * the link fields take it. What must NOT be taken twice is the content, and
     * that is gated on the router's verdict below. */
    const uint32_t now_s = (uint32_t)time(NULL);
    const int hops = mesh_header_hops_away(&h);
    mesh_nodedb_heard(h.from, now_s, (int16_t)rssi, snr, hops);

    /* THE ACKNOWLEDGEMENT WE OWE THEM.
     *
     * want_ack has two halves and this service only had one: acks were decoded
     * so our own messages could leave SENDING, and none were ever sent, so
     * every direct message anybody sent US sat unacknowledged on their screen
     * and was retried until they gave up. On a T-Deck that is a message stuck
     * amber for ever.
     *
     * SENT FOR DUPLICATES TOO, deliberately. A duplicate means they did not
     * hear our first ack -- staying quiet because we have seen the content
     * before is exactly how a retry loop never ends. It is the cheapest packet
     * on the mesh and it is the one they are waiting for.
     *
     * Never for a broadcast: want_ack on one asks everybody in earshot to
     * answer at once. Never for a Routing packet: acknowledging an
     * acknowledgement does not terminate. */
    if (decoded && h.want_ack && h.to == s_node_num &&
        msg.data.portnum != MESH_PORT_ROUTING) {
        txq_item_t a;
        memset(&a, 0, sizeof a);
        a.ack = true;
        a.ack_id = h.id;
        a.to = h.from;
        a.id = esp_random();
        /* Sealed if theirs was. msg.channel is -1 exactly when the PKC path
         * opened it, and the channel it came in on is the one to answer on. */
        a.ack_pkc = (msg.channel < 0);
        a.conv.dm = true;
        a.conv.node = h.from;
        if (!a.ack_pkc && msg.channel >= 0) {
            a.conv.dm = false;
            a.conv.channel = (uint8_t)msg.channel;
        }
        txq_push(&a);
    }

    if (decoded && verdict != MESH_RX_DUPLICATE) {
        switch (msg.data.portnum) {
        case MESH_PORT_NODEINFO: {
            mesh_user_t u;
            if (mesh_user_decode(msg.data.payload, msg.data.payload_len, &u)) {
                mesh_nodedb_set_user(h.from, u.long_name, u.short_name, u.hw_model);

                /* THE PUBLIC KEY, WHICH WAS DECODED AND THROWN AWAY.
                 *
                 * mesh_user_decode() reads field 8 and nothing stored it, so
                 * every direct message said "we do not know their public key"
                 * and fell back to channel encryption -- readable by everyone
                 * on the channel. The warning was correct; what was missing was
                 * the reason for it to stop appearing. */
                if (u.public_key_len == 32) {
                    mesh_nodedb_set_pkc(h.from, u.public_key);
                }

                /* ANSWERING IS HALF THE MECHANISM. A node that asks who we are
                 * and gets nothing back keeps us as "!a0e1c2ca" for ever, and
                 * we would be the badly-behaved node on somebody else's screen.
                 * Addressed back to the asker rather than broadcast: they are
                 * the one who wants it. */
                if (msg.data.want_response) {
                    txq_item_t reply;
                    memset(&reply, 0, sizeof reply);
                    reply.nodeinfo = true;
                    reply.to = h.from;
                    reply.id = esp_random();
                    txq_push(&reply);
                }
                ESP_LOGD(TAG, "   node !%08x is \"%s\" (%s)",
                         (unsigned)h.from, u.long_name, u.short_name);
            }
            break;
        }
        case MESH_PORT_POSITION: {
            mesh_pos_t pos;
            if (mesh_pos_decode(msg.data.payload, msg.data.payload_len, &pos) &&
                pos.has_latlon) {
                mesh_nodedb_set_position(h.from, pos.latitude_i, pos.longitude_i,
                                         pos.has_altitude, pos.altitude_m);
                ESP_LOGD(TAG, "   pos !%08x %+.5f, %+.5f%s",
                         (unsigned)h.from, pos.latitude_i / 1e7,
                         pos.longitude_i / 1e7,
                         pos.has_altitude ? " (with altitude)" : "");
            }
            break;
        }
        case MESH_PORT_TEXT_MESSAGE: {
            /* Not NUL-terminated on the wire, and not necessarily printable
             * either -- it is bytes until proven otherwise. */
            char text[MESH_TEXT_MAX];
            size_t n = msg.data.payload_len;
            if (n >= sizeof text) n = sizeof text - 1;
            memcpy(text, msg.data.payload, n);
            text[n] = '\0';

            const bool dm = (h.to != MESH_NODE_BROADCAST);
            mesh_conv_t conv = {
                .dm = dm,
                .channel = dm ? 0 : (uint8_t)(msg.channel < 0 ? 0 : msg.channel),
                .node = dm ? h.from : 0,
            };
            mesh_msgs_add_rx(&conv, h.from, h.id, now_s, hops, text);

            /* THE NOTIFICATION, WHICH THIS PATH WENT WITHOUT.
             *
             * The receive path was called complete without it: the app already
             * read a notification reference and acted on it, and nothing ever
             * posted one, so the Phase 6 gate line "a message raises a
             * notification" was simply not met.
             *
             * POSTED OUTSIDE EVERY MESH LOCK, and that is not incidental.
             * os_notify_post_ref() takes the LVGL lock itself, and the screen
             * takes the LVGL lock and then reads from here -- so holding a mesh
             * lock across this call is two tasks taking two locks in opposite
             * orders, which is a hang rather than a slowdown.
             *
             * The reference is what the app already expects: 'd' for a direct
             * message, anything else for a channel. */
            char who[48], nm[48], ref[16];
            const mesh_node_t *sender = mesh_nodedb_find(h.from);
            if (sender != NULL) {
                snprintf(who, sizeof who, "%s", mesh_nodedb_name(sender, nm, sizeof nm));
            } else {
                snprintf(who, sizeof who, "!%08x", (unsigned)h.from);
            }

            /* THE TITLE IS THE CONVERSATION, NOT THE SPEAKER -- on a channel.
             *
             * Notifications now collapse to one per conversation, and a channel
             * where five people are talking would otherwise show the last one's
             * name over everybody's words. The channel is what the entry is
             * about; who said it belongs with what they said. A direct message
             * has only one possible speaker, so there the two are the same and
             * the sender stays the title. */
            char title[48], body[MESH_TEXT_MAX + 56];
            if (dm) {
                snprintf(ref, sizeof ref, "d%08x", (unsigned)h.from);
                snprintf(title, sizeof title, "%s", who);
                snprintf(body, sizeof body, "%s", text);
            } else {
                const int ci = (int)conv.channel;
                const char *cname = (ci >= 0 && ci < (int)s_channel_n)
                                        ? mesh_channel_effective_name(&s_channels[ci])
                                        : NULL;
                snprintf(ref, sizeof ref, "c%d", ci);
                snprintf(title, sizeof title, "%s", cname ? cname : "?");
                snprintf(body, sizeof body, "%s: %s", who, text);
            }
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, title, body, ref);
            ESP_LOGD(TAG, "   text from !%08x%s: \"%s\"",
                     (unsigned)h.from, dm ? " (direct)" : "", text);
            break;
        }
        case MESH_PORT_ROUTING: {
            /* THE OTHER HALF OF want_ack, AND THE REASON A DIRECT MESSAGE
             * NEVER STOPPED SAYING "SENDING".
             *
             * tx_one() clears a broadcast the moment the radio reports
             * TX_DONE, because nobody acknowledges a broadcast and that is the
             * most that can honestly be claimed about one. A direct message
             * asks for an acknowledgement, so it was deliberately left in
             * MESH_MSG_SENDING until one arrived -- and nothing here ever
             * looked for one. The spinner was correct about our knowledge and
             * wrong about the message.
             *
             * The acknowledgement is a Routing packet addressed back to us
             * whose Data.request_id is the id we sent. Not the packet id: that
             * one is the ack's own. */
            if (h.to != s_node_num) break;      /* somebody else's delivery */

            uint32_t err = 0;
            if (!mesh_routing_decode(msg.data.payload, msg.data.payload_len, &err))
                break;

            const uint32_t rid = msg.data.request_id;
            if (rid == 0) break;

            if (err == 0) {
                if (mesh_msgs_ack(rid)) s_dirty = true;
                ESP_LOGI(TAG, "ack for %08x from !%08x", (unsigned)rid,
                         (unsigned)h.from);
            } else {
                /* A refusal is information the sender is owed. Leaving it in
                 * SENDING until the retries run out would show a spinner for
                 * a message the mesh has already given up on. */
                if (mesh_msgs_nak(rid)) s_dirty = true;
                ESP_LOGW(TAG, "delivery failed for %08x, routing error %lu",
                         (unsigned)rid, (unsigned long)err);
            }
            break;
        }
        default:
            ESP_LOGD(TAG, "   port %lu, %ub payload, slot %d",
                     (unsigned long)msg.data.portnum,
                     (unsigned)msg.data.payload_len, msg.channel);
            break;
        }
        s_dirty = true;
    }
}

/* --- tuning --------------------------------------------------------------- */

/* Resolve what Settings holds into what the radio is told. Returns false when
 * the configuration names a preset that no longer exists, which is a state a
 * firmware update can produce and which must not silently become LongFast. */
static bool build_radio_cfg(void)
{
    mesh_config_t cfg;
    if (!mesh_config_load(&cfg)) mesh_config_defaults(&cfg, 0);

    const mesh_preset_t *p = mesh_preset_by_name(cfg.preset);
    if (!p) {
        ESP_LOGW(TAG, "unknown preset '%s'", cfg.preset);
        return false;
    }

    /* Through the shared resolver, so the frequency this tunes to is the one
     * Settings draws. See mesh_preset_slot() for the gap it still carries. */
    const uint8_t slot = mesh_preset_slot(p);

    s_radio.freq_hz        = mesh_preset_freq_hz(p->bandwidth_hz, slot);
    s_radio.bandwidth_hz   = p->bandwidth_hz;
    s_radio.spread_factor  = p->spread_factor;
    s_radio.coding_rate    = p->coding_rate;
    s_radio.preamble_len   = MESH_PREAMBLE;
    s_radio.sync_word      = MESH_SYNC_WORD;
    s_radio.boosted_rx_gain = true;
    s_radio.tx_power_dbm   = mesh_phy()->max_power_dbm();
    snprintf(s_preset, sizeof s_preset, "%s", p->name);

    /* Keys and hashes derived before the copy: the preset name is what an empty
     * channel name hashes as, so it has to reach every channel first. The
     * preset_name pointer is into the static preset table, so it survives. */
    mesh_config_reprepare(&cfg);
    s_channel_n = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (!cfg.channels[i].enabled) continue;
        s_channels[s_channel_n++] = cfg.channels[i];
    }
    ESP_LOGI(TAG, "%u channel(s) with keys", (unsigned)s_channel_n);

    /* THE KEY PAIR, MADE ONCE AND KEPT.
     *
     * Generated on the first boot that needs it and written straight back, so
     * the node number and the key stay together -- everyone else's node list
     * pairs them, and a device that re-derived on every boot would look like a
     * different person each time.
     *
     * A failing RNG is fatal to the attempt rather than silently producing a
     * key pair that looks fine and protects nothing. */
    if (!cfg.has_pkc_key) {
        uint8_t pub[32];
        if (mesh_pkc_keypair(cfg.pkc_private, pub)) {
            cfg.has_pkc_key = true;
            if (mesh_config_save(&cfg)) {
                ESP_LOGI(TAG, "generated this node's key pair");
            } else {
                /* Not saved means not ours: keeping it in RAM would publish a
                 * public key that dies at the next reboot, and every node that
                 * cached it would then send us mail we cannot open. */
                cfg.has_pkc_key = false;
                ESP_LOGW(TAG, "could not save the key pair, direct messages stay off");
            }
        } else {
            ESP_LOGW(TAG, "no random source for a key pair");
        }
    }
    /* RFC 7748 KNOWN-ANSWER TEST, KEPT, AND SILENT UNLESS IT FAILS.
     *
     * A round trip against ourselves proves nothing here -- both ends would
     * make the same mistake and agree perfectly. X25519 mixes byte orders
     * between mbedtls and the wire, and getting that wrong yields a shared
     * secret that is self-consistent and useless against anybody else -- which
     * is exactly the failure this had, in both directions, for a whole
     * afternoon. Pinned to the standard's own numbers instead. One scalar
     * multiplication per boot, and nothing on the console unless the answer
     * ever stops matching. */
    {
        static const uint8_t A_PRIV[32] = {
            0x77,0x07,0x6d,0x0a,0x73,0x18,0xa5,0x7d,0x3c,0x16,0xc1,0x72,0x51,0xb2,0x66,0x45,
            0xdf,0x4c,0x2f,0x87,0xeb,0xc0,0x99,0x2a,0xb1,0x77,0xfb,0xa5,0x1d,0xb9,0x2c,0x2a };
        static const uint8_t A_PUB[32] = {
            0x85,0x20,0xf0,0x09,0x89,0x30,0xa7,0x54,0x74,0x8b,0x7d,0xdc,0xb4,0x3e,0xf7,0x5a,
            0x0d,0xbf,0x3a,0x0d,0x26,0x38,0x1a,0xf4,0xeb,0xa4,0xa9,0x8e,0xaa,0x9b,0x4e,0x6a };
        uint8_t got[32];
        const bool ok = mesh_pkc_public(A_PRIV, got) &&
                        memcmp(got, A_PUB, 32) == 0;
        if (!ok) ESP_LOGE(TAG, "X25519 fails RFC 7748 — direct messages will not work");
    }

    s_has_key = cfg.has_pkc_key && mesh_pkc_public(cfg.pkc_private, s_pkc_pub);
    if (s_has_key) memcpy(s_pkc_priv, cfg.pkc_private, 32);
    else           memset(s_pkc_priv, 0, sizeof s_pkc_priv);

    s_node_num = cfg.node_num;
    s_hop_limit = cfg.hop_limit;
    snprintf(s_long_name, sizeof s_long_name, "%s", cfg.long_name);
    snprintf(s_short_name, sizeof s_short_name, "%s", cfg.short_name);
    mesh_router_init(&s_router, cfg.node_num, cfg.role);

    /* What we already knew, so a reboot does not empty the node list. */
    static bool loaded;
    if (!loaded) {
        loaded = true;
        mesh_nodedb_load((uint32_t)time(NULL));
        mesh_msgs_load((uint32_t)time(NULL));
        ESP_LOGI(TAG, "%d node(s), %d message(s) restored",
                 mesh_nodedb_count(), mesh_msgs_count());
    }
    return true;
}

static void radio_down(void)
{
    if (!s_configured) return;
    s_configured = false;
    s_radio_name = "none";
    ESP_LOGI(TAG, "radio off");
}

static bool radio_up(void)
{
    if (!build_radio_cfg()) return false;

    mesh_phy()->set_rx_handler(on_rx, NULL);
    if (!mesh_phy()->configure(&s_radio)) {
        ESP_LOGW(TAG, "radio would not configure");
        return false;
    }
    s_configured = true;
    /* Named from what came up rather than from the schematic. */
    s_radio_name = "SX1262";

    /* INTERNAL EVERY TIME THE RADIO COMES UP, and that is the safety rule, not
     * a default anybody may override in NVS. Transmitting into an empty MMCX
     * socket is what damages a PA, so a device that remembered "external" would
     * do exactly that the first time somebody unscrewed the antenna. Choosing
     * external is a session decision and it dies with the session. */
    board_lora_set_antenna(BOARD_ANT_INTERNAL);

    /* ANNOUNCE ONCE PER POWER-UP.
     *
     * An earlier tranche kept every transmission behind a tap, on the argument
     * that the person holding the device decides when it first speaks. Asked
     * for and overruled, and the reasoning holds: a mesh node that never says
     * who it is stays "!a0e1c2ca" on everybody else's screen for ever, and one
     * NodeInfo per boot is what every stock node does.
     *
     * Still gated on the mesh radio being switched on -- this only runs at all
     * once should_run() says so -- so a device with Meshtastic off is silent. */
    static bool announced;
    if (!announced) {
        announced = true;
        svc_mesh_announce();
    }

    /* NOT MEASURED HERE ANY MORE. This reported the high-water mark right after
     * radio_up() under a comment claiming it was "after the deepest call this
     * task makes" -- and it was not: the deepest call is a direct message being
     * sealed, which runs an X25519 exchange. The number it printed was 648
     * bytes of 8 KB, and the path it had not yet been down is the expensive
     * one. See tx_one(), which reports it where it is true. */
    ESP_LOGI(TAG, "listening: %s, %lu Hz, BW %lu, SF%u, CR4/%u",
             s_preset, (unsigned long)s_radio.freq_hz,
             (unsigned long)s_radio.bandwidth_hz,
             s_radio.spread_factor, s_radio.coding_rate);
    return true;
}

/* --- transmitting --------------------------------------------------------- */

/* The channel a conversation belongs to. A direct message still rides a
 * channel -- Meshtastic has no separate DM path in v1, the addressing is in the
 * header -- so both cases resolve to a channel we hold a key for. */
static const mesh_channel_t *conv_channel(const mesh_conv_t *conv)
{
    if (s_channel_n == 0) return NULL;
    if (conv->dm) return &s_channels[0];        /* the primary */
    const int slot = conv->channel;
    if (slot < 0 || (size_t)slot >= s_channel_n) return &s_channels[0];
    return &s_channels[slot];
}

/* Put one queued item on the air. Runs on the mesh task, never on the UI. */
static void tx_one(const txq_item_t *it)
{
    const mesh_channel_t *ch = conv_channel(&it->conv);
    if (ch == NULL) return;

    mesh_header_t h;
    memset(&h, 0, sizeof h);
    h.from = s_node_num;
    h.id = it->id;
    h.channel = ch->hash;

    h.hop_limit = s_hop_limit;
    h.hop_start = s_hop_limit;

    /* RELAY_NODE: THE ONE BYTE OURS DID NOT SET.
     *
     * Comparing sixteen transmitted header bytes against three captured off the
     * air, everything matched -- broadcast address, channel hash 0x20, the
     * flags byte decoding to the right hop counts -- except byte 15. Every real
     * packet carried a non-zero value there and every one of ours carried zero.
     *
     * It is the low byte of whoever put this hop on the air, which for a packet
     * we originate is ours. Zero means "unset", and a stock node reading that
     * has nothing to route by. This is the only difference between our packets
     * and the mesh's, so it is the first thing to correct -- whether it is the
     * whole reason the T-Deck stayed silent is a question the next test
     * answers, not this comment. */
    h.relay_node = (uint8_t)(s_node_num & 0xFFu);

    uint8_t payload[MESH_MAX_PAYLOAD_LEN];
    mesh_data_t d;
    memset(&d, 0, sizeof d);

    if (it->ack) {
        /* Routing with error_reason NONE. Proto3 does not serialise a zero, so
         * the Routing message is EMPTY and the whole content of the reply is
         * Data.request_id -- which is the id of their packet, not ours. */
        d.portnum = MESH_PORT_ROUTING;
        d.payload = NULL;
        d.payload_len = 0;
        d.request_id = it->ack_id;
        h.to = it->to;
        h.want_ack = false;         /* acknowledging an acknowledgement never ends */
    } else if (it->nodeinfo) {
        /* Our User message. Meshtastic's own field order, and the id is the
         * "!hex" string rather than the number -- that is what goes on the
         * wire and what every other node stores. */
        mesh_pb_writer_t w;
        mesh_pb_writer_init(&w, payload, sizeof payload);
        char id[16];
        snprintf(id, sizeof id, "!%08x", (unsigned)s_node_num);
        mesh_pb_put_bytes(&w, 1, (const uint8_t *)id, strlen(id));
        mesh_pb_put_bytes(&w, 2, (const uint8_t *)s_long_name, strlen(s_long_name));
        mesh_pb_put_bytes(&w, 3, (const uint8_t *)s_short_name, strlen(s_short_name));
        /* FIELD 8, WITHOUT WHICH NOBODY CAN WRITE TO US. Upstream will only
         * attempt a PKI decode when it holds a public key for BOTH ends, so a
         * node that never publishes one can send direct messages and never
         * receive a reply to them. */
        if (s_has_key) mesh_pb_put_bytes(&w, 8, s_pkc_pub, sizeof s_pkc_pub);
        if (!mesh_pb_writer_ok(&w)) return;

        d.portnum = MESH_PORT_NODEINFO;
        d.payload = payload;
        d.payload_len = w.len;
        /* want_response is the whole mechanism: there is no request packet in
         * this protocol, only "here is mine, now yours". */
        d.want_response = it->want_response;
        h.to = it->to ? it->to : MESH_NODE_BROADCAST;
        h.want_ack = false;
    } else {
        d.portnum = MESH_PORT_TEXT_MESSAGE;
        d.payload = (const uint8_t *)it->text;
        d.payload_len = strlen(it->text);
        h.to = it->conv.dm ? it->conv.node : MESH_NODE_BROADCAST;
        /* Only a direct message asks for an acknowledgement. A broadcast that
         * wanted one would ask everybody in earshot at once, which is how a
         * channel gets flooded by its own politeness. */
        h.want_ack = it->conv.dm;
    }

    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t n = 0;

    /* A DIRECT MESSAGE GOES TO THE PERSON, NOT THE CHANNEL -- and not because
     * it is nicer, but because upstream drops the alternative. A text message
     * that decrypts with a channel key and is addressed to that node hits
     * "Rejecting legacy DM" in Router.cpp and is thrown away; that is why
     * broadcasts arrived and every direct message vanished.
     *
     * Both halves are needed: our private key, and theirs from their NodeInfo.
     * A NodeInfo is never sent this way -- it is what CARRIES the public key,
     * so encrypting it to a key the other end has not got yet would be a
     * chicken and egg with no way in. */
    uint8_t their_pub[32];
    const bool pkc = s_has_key && !it->nodeinfo &&
                     (it->ack ? it->ack_pkc : it->conv.dm) &&
                     mesh_nodedb_pkc(h.to, their_pub);
    if (pkc) {
        uint8_t shared[32];
        if (mesh_pkc_shared(s_pkc_priv, their_pub, shared)) {
            n = mesh_msg_build_pkc(shared, &h, &d, esp_random(),
                                   frame, sizeof frame);
            memset(shared, 0, sizeof shared);
        }
        if (n == 0) ESP_LOGW(TAG, "tx: could not seal to !%08x", (unsigned)h.to);
    } else {
        n = mesh_msg_build(ch, &h, &d, frame, sizeof frame);
    }
    if (n == 0) {
        /* IT DOES NOT GO BACK IN THE QUEUE, AND IT DOES NOT DISAPPEAR EITHER.
         *
         * The caller popped this entry before calling; nothing here can put it
         * back, and there is no retry loop in this service. So a message that
         * would not build used to sit in MESH_MSG_SENDING for ever -- on
         * screen, indistinguishable from one still in flight, waiting for an
         * acknowledgement of something that never left the device.
         *
         * The one time this was seen it was not this code's fault at all: the
         * hardware AES accelerator could not allocate its DMA descriptors,
         * because the internal heap this device runs on was 97 % full (see
         * CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL in sdkconfig.defaults, now
         * fixed). That is exactly why saying so matters -- the failure was
         * transient, external and invisible, and the only trace of a lost
         * message was one warning in a log nobody reads.
         *
         * UNACKED is what the message list already draws for "we tried and it
         * did not land", and a person can send it again. An ack or a NodeInfo
         * has no record to mark: neither is a message anybody is waiting on. */
        if (!it->ack && !it->nodeinfo) mesh_msgs_nak(it->id);
        ESP_LOGW(TAG, "tx: would not build");
        return;
    }

    /* THE DEEPEST THIS TASK EVER GOES is the line above when `pkc` is set: an
     * X25519 exchange and an AES seal, on top of everything the caller is
     * already holding. Measured HERE, once, because a margin measured anywhere
     * shallower is a margin that has not met the case that overflows.
     *
     * Reported rather than asserted: a stack that is fine today and 200 bytes
     * short after a library update should show up in a boot log, not as a
     * reboot nobody can explain. */
#ifdef ESP_PLATFORM
    {
        static bool reported;
        if (!reported) {
            reported = true;
            ESP_LOGI(TAG, "stack headroom after a %s: %u bytes",
                     pkc ? "sealed send" : "send",
                     (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
        }
    }
#endif

    const bool ok = mesh_phy()->send(frame, n);
    ESP_LOGI(TAG, "tx %s id %08x to !%08x, %ub  %s",
             it->ack ? "ack" : it->nodeinfo ? "nodeinfo" : "text",
             (unsigned)it->id, (unsigned)h.to, (unsigned)n,
             ok ? "sent" : "REFUSED");


    /* The header we actually put on the air, beside the one
     * field that decides whether anybody can decrypt it. A stock node ignores
     * a packet whose channel hash it does not hold, and silence is what that
     * looks like from here. */
    {
        char hex[64];
        for (int i = 0; i < 16; i++) snprintf(hex + i * 3, sizeof hex - i * 3, "%02x ", frame[i]);
        ESP_LOGD(TAG, "   hdr [%s] from=!%08x ch=%02x hop=%u/%u",
                 hex, (unsigned)s_node_num, ch->hash, h.hop_limit, h.hop_start);
    }

    /* The router must know what we sent, or our own packet coming back through
     * a relaying neighbour looks like somebody else's and gets shown twice. */
    if (ok) mesh_router_sent(&s_router, &h);

    /* OUT OF "SENDING", BECAUSE NOTHING EVER TOOK IT OUT.
     *
     * A broadcast is not acknowledged by anybody -- that is what broadcast
     * means -- so a channel message sat in MESH_MSG_SENDING for ever waiting
     * for something that was never coming. Now that board_lora_send() waits for
     * TX_DONE, its true return means the packet left the antenna, and that is
     * the most anyone can honestly say about a broadcast. The thread labels it
     * "sent" rather than "delivered": one is a fact about our radio, the other
     * a claim about somebody else's.
     *
     * A DIRECT MESSAGE IS LEFT ALONE. It asked for an ack and deserves to show
     * as unacknowledged until one arrives -- claiming otherwise here would make
     * the acknowledgement model decorative. Wiring the routing ack is the next
     * piece of work, not something to paper over. */
    if (ok && !it->nodeinfo && !it->ack && h.to == MESH_NODE_BROADCAST) {
        mesh_msgs_ack(it->id);
        s_dirty = true;
    }
}

static svc_mesh_tx_t txq_push(const txq_item_t *it)
{
    if (!s_configured) return SVC_MESH_TX_NO_RADIO;
    if (mesh_phy()->airtime_ms() >= 360000u) return SVC_MESH_TX_DUTY_SPENT;
    lock();
    if (s_txq_count >= TXQ_SLOTS) { unlock(); return SVC_MESH_TX_BUSY; }
    s_txq[(s_txq_head + s_txq_count) % TXQ_SLOTS] = *it;
    s_txq_count++;
    unlock();
    return SVC_MESH_TX_OK;
}

svc_mesh_tx_t svc_mesh_send_text(const mesh_conv_t *conv, const char *text)
{
    if (conv == NULL || text == NULL || text[0] == '\0') return SVC_MESH_TX_TOO_LONG;
    if (strlen(text) >= MESH_TEXT_MAX) return SVC_MESH_TX_TOO_LONG;

    /* THEY CANNOT READ US UNTIL THEY HAVE OUR KEY, and one broadcast at boot
     * is a thin way to deliver it -- a node that was transmitting at that
     * moment, or powered on afterwards, never got it. Upstream only attempts a
     * PKI decode when it holds a public key for BOTH ends, so the message is
     * not merely unreadable, it is refused.
     *
     * So a direct message to somebody we have not greeted this session is
     * preceded by our NodeInfo, addressed to them and asking for theirs back.
     * That is the same exchange Meshtastic uses, it costs one small packet per
     * correspondent per boot, and the queue is FIFO so the key lands first.
     *
     * Bounded and self-healing: the list is small and forgetting somebody only
     * means greeting them again. */
    if (conv->dm && conv->node != 0 && !greeted(conv->node)) {
        txq_item_t hello;
        memset(&hello, 0, sizeof hello);
        hello.nodeinfo = true;
        hello.to = conv->node;
        hello.want_response = true;
        hello.id = esp_random();
        if (txq_push(&hello) == SVC_MESH_TX_OK) greet_remember(conv->node);
    }

    txq_item_t it;
    memset(&it, 0, sizeof it);
    it.conv = *conv;
    it.id = esp_random();
    snprintf(it.text, sizeof it.text, "%s", text);

    const svc_mesh_tx_t r = txq_push(&it);
    if (r != SVC_MESH_TX_OK) return r;

    /* In the history straight away, in SENDING. A message that only appeared
     * once the radio had finished would leave the thread blank for the whole
     * airtime, which reads as the app having lost it. */
    mesh_msgs_add_tx(conv, it.id, (uint32_t)time(NULL), text);
    s_dirty = true;
    return SVC_MESH_TX_OK;
}

void svc_mesh_touch(void)
{
    s_dirty = true;
}

svc_mesh_tx_t svc_mesh_announce(void)
{
    txq_item_t it;
    memset(&it, 0, sizeof it);
    it.nodeinfo = true;
    it.id = esp_random();
    return txq_push(&it);
}

svc_mesh_tx_t svc_mesh_request_nodeinfo(uint32_t node)
{
    txq_item_t it;
    memset(&it, 0, sizeof it);
    it.nodeinfo = true;
    it.want_response = true;
    it.to = node;
    it.id = esp_random();
    return txq_push(&it);
}

/* --- the supervisor ------------------------------------------------------- */

static bool should_run(void)
{
    return !os_airplane() && os_radio_on(OS_RADIO_MESH);
}

static void mesh_task(void *arg)
{
    (void)arg;
    int ticks = 0;
    for (;;) {
        const bool want = should_run();

        if (want && (!s_configured || s_want_reconfigure)) {
            s_want_reconfigure = false;
            radio_up();
        } else if (!want && s_configured) {
            radio_down();
        }

        /* Drain one packet per pass: the send blocks for its airtime, and a
         * loop that emptied the queue in one go would hold the supervisor for
         * seconds at a slow spreading factor. */
        if (s_configured && s_txq_count > 0) {
            lock();
            txq_item_t it = s_txq[s_txq_head];
            s_txq_head = (s_txq_head + 1) % TXQ_SLOTS;
            s_txq_count--;
            unlock();
            tx_one(&it);
        }

        /* SAVED FROM HERE, NOT FROM THE RECEIVE PATH. Writing flash inside the
         * radio callback would put a filesystem in the way of the next packet,
         * and a busy mesh would rewrite the same file several times a second.
         * A minute's worth of node list is a cheap thing to lose. */
        if (s_dirty && ++ticks >= SAVE_EVERY_TICKS) {
            ticks = 0;
            s_dirty = false;
            mesh_nodedb_save();
            mesh_msgs_save();
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void svc_mesh_start(void)
{
    if (s_task) return;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    /* EIGHT KILOBYTES, AND THE ARITHMETIC IS WHY.
     *
     * 4096 crashed on the first boot that reached it -- "Stack protection
     * fault ... in task mesh", the stack pointer 1076 bytes below its own
     * floor. build_radio_cfg() holds a mesh_config_t (1080 bytes) and calls
     * mesh_config_load(), which puts CONFIG_TEXT_MAX -- 4096 -- on the stack
     * and then calls mesh_config_parse() with another 256. That is 5432 before
     * anything FreeRTOS or the logger wants, on a 4096-byte stack.
     *
     * -Wframe-larger-than would not have caught it: no single frame here is
     * large, the depth is. What catches it is knowing what the callee costs,
     * which is why the number is written down rather than rounded up until it
     * stopped crashing. */
    /* Also below the UI: this one writes the node list to the SD card once a
     * minute and blocks for a packet's whole airtime when it transmits. */
    /* 12 KB, RAISED FROM 8. The old size left 648 bytes free measured after the
     * radio came up -- and that measurement was taken before this task had ever
     * sealed a direct message, which is an X25519 exchange deeper still. A task
     * that close to its limit does not report a problem; it corrupts whatever
     * is under it and the crash lands somewhere else entirely.
     *
     * Stacks are forced into internal RAM, so this used to be four kilobytes
     * that were hard to find. They are not any more: moving the ordinary heap
     * to PSRAM left 56 KB free where there had been 6.6 KB. */
    xTaskCreatePinnedToCore(mesh_task, "mesh", 12288, NULL, 3, &s_task, 1);
}

void svc_mesh_stop(void) { radio_down(); }

bool svc_mesh_running(void) { return s_configured; }

void svc_mesh_reconfigure(void) { s_want_reconfigure = true; }

void svc_mesh_stats(svc_mesh_stats_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->radio = s_radio_name;
    out->configured = s_configured;
    snprintf(out->preset, sizeof out->preset, "%s", s_preset);
    out->freq_hz       = s_radio.freq_hz;
    out->bandwidth_hz  = s_radio.bandwidth_hz;
    out->spread_factor = s_radio.spread_factor;
    out->coding_rate   = s_radio.coding_rate;
    out->tx_power_dbm  = s_radio.tx_power_dbm;
    out->heard         = s_heard;
    out->malformed     = s_malformed;
    out->last_rssi     = s_last_rssi_v;
    out->last_snr      = s_last_snr_v;
    out->last_heard_us = s_last_heard_v;
    out->airtime_ms    = mesh_phy()->airtime_ms();
}
