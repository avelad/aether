/*
 * rid_link — the P4↔co-processor protocol.
 *
 * Two chips, one wire. The C6 listens (Remote ID, and everything else that
 * arrives on the same reception) and the P4 decides, draws and stores. This is
 * the only thing between them, so it has to carry more than aircraft from the
 * first line of code: retrofitting a message type into a shipped protocol means
 * flashing both chips in lockstep for ever after.
 *
 * FRAMING: COBS, then CRC16, delimited by a zero byte.
 *
 * SDIO is a packet channel and makes the framing redundant — COPROCESSOR §2
 * says so and keeps it anyway, because it stays compatible with the UART
 * reference implementation this protocol follows, and because the same framing
 * then works over a UART. A few bytes per frame is the whole cost.
 *
 * COBS (Consistent Overhead Byte Stuffing) removes every zero from the payload,
 * so a zero byte means "frame boundary" and nothing else. That is what lets a
 * receiver that joined halfway through, or one that just saw corruption,
 * resynchronise on the next boundary instead of guessing at lengths.
 *
 * WHAT IT CARRIES, and why all of it is here on day one:
 *
 *  - Remote ID containers, the reason the link exists.
 *  - BLE and Wi-Fi observations. SCANNERS §8 found these are the SAME
 *    reception filtered differently, not a second mode — so they are message
 *    types, decided "from the start" (§8.5) rather than bolted on.
 *  - Mode negotiation. §1.1's boot handshake needs a link that exists BEFORE a
 *    mode is chosen; a transport that appears after the choice cannot carry it.
 *  - A request/response class. Nothing uses it yet. GATT extraction
 *    is the known caller, and the link is C6→P4 telemetry only today,
 *    so the class is reserved now — that is the cheap moment.
 *
 * Everything here is pure C on buffers: no SDIO, no FreeRTOS, no board. The
 * transport plugs in above it, and this is host-tested without either chip.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* AN ETHERNET FRAME, BECAUSE THAT IS WHAT THIS CARRIES.
 *
 * An OpenDroneID pack plus an observation header fits in 250 bytes, but a
 * network interface does not: an 802.3 frame is 1514 bytes and one that has
 * to be cut in half is a fragmentation layer nobody wants to write or debug.
 *
 * AND BECAUSE IT IS FREE, WHICH WAS MEASURED. The link's downward direction is
 * limited by the PACKET rate, not the byte rate -- 1,173 frames a second at
 * 244-byte payloads, 1,443 at 64, so the throughput scaled almost exactly with
 * the payload: 286 KB/s, 169 KB/s, 92 KB/s. Every byte added to a frame is a
 * byte the link carries for nothing.
 *
 * 1536 = 1514 for the frame, 6 for this protocol's own header and CRC, and the
 * rest as round-number headroom.
 *
 * WHAT IT COSTS, and it is not nothing: a payload does not fit on a stack, so
 * the buffers below are static, one per direction per task. */
#define RID_LINK_PAYLOAD_MAX 1536

/* COBS adds one byte per 254, plus the leading code byte; then 2 for the CRC
 * and 1 for the delimiter. Sized so encoding can never fail for lack of room —
 * a framer that can fail on a valid payload is a framer with an untested path. */
#define RID_LINK_FRAME_MAX (RID_LINK_PAYLOAD_MAX + (RID_LINK_PAYLOAD_MAX / 254) + 5)

/* Bumped only when a change is not backward compatible. The P4 refuses a frame
 * from a C6 it cannot parse rather than reading fields at the wrong offsets:
 * two chips flashed at different times is the normal case, not the exception. */
/* 2: the header grew a byte and the length became sixteen bits.
 *
 * BOTH VERSIONS ARE ACCEPTED ON RECEIVE, and that is not politeness. The
 * co-processor cannot be reflashed except THROUGH this link -- only EN and
 * WakeUp reach it and neither is the GPIO9 boot strap -- so a parser that
 * refuses the other version turns a mismatched pair into a USB-TTL adapter and
 * two buttons. Only version 2 is sent; reading version 1 as well costs nothing
 * and keeps a device repairable. */
#define RID_LINK_VERSION    2
#define RID_LINK_VERSION_V1 1
#define RID_LINK_HDR_LEN_V1 4

typedef enum {
    /* --- C6 -> P4: what was heard ------------------------------------- */
    RID_LINK_MSG_ODID = 0x01,  /* OpenDroneID container bytes, verbatim */
    RID_LINK_MSG_BLE_OBS = 0x02,  /* one BLE device, already deduplicated */
    RID_LINK_MSG_WIFI_OBS = 0x03,  /* one Wi-Fi AP or station, likewise */

    /* --- C6 -> P4: what it is doing ----------------------------------- */
    RID_LINK_MSG_STATUS = 0x10,  /* mode, uptime, counters, drop count */
    RID_LINK_MSG_LOG = 0x11,  /* a line of the co-processor's own log */

    /* --- P4 -> C6: what to do ----------------------------------------- */
    RID_LINK_MSG_MODE_GET = 0x20,  /* the boot handshake, COPROCESSOR §1.1 */
    /* One byte of mode, and optionally a second: which ears to run, as a
     * RID_LINK_RADIO_* mask. The two cannot listen at the same time (see the
     * note on RID_LINK_RADIO_BLE), so telling the co-processor which ones are
     * actually wanted is what stops it spending four seconds in ten on a band
     * nothing is reading. A co-processor that predates the byte gets both. */
    RID_LINK_MSG_MODE_SET = 0x21,
    RID_LINK_MSG_PING = 0x22,  /* liveness, and the round-trip number */

    /* --- C6 -> P4: the answer to a GATT walk, in pieces ----------------
     *
     * NOT AN RSP, AND NOT BECAUSE OF SIZE ALONE. A walk produces a tree --
     * fourteen services, fifty-six characteristics, a value for each -- which
     * is some kilobytes against a 244-byte body, so it has to be streamed
     * whatever else is true. But the deciding reason is that it is also SLOW:
     * a connection, a discovery and a read per characteristic take seconds,
     * and a screen that shows nothing until all of it lands is a screen that
     * looks broken. The pieces arrive as they are found and the P4 draws them.
     *
     * Every piece carries the sequence number of the request that asked for
     * it. Without that a second walk silently inherits the first device's
     * model number -- see svc_gatt_seq(), which exists for exactly this. */
    RID_LINK_MSG_GATT = 0x04,

    /* --- C6 -> P4: filler, and nothing else ----------------------------
     *
     * The answer to "how fast is this link, really?", which traffic the radios
     * happen to produce cannot give. Sent as
     * fast as the send queue will take it for a bounded number of
     * milliseconds, in reply to RID_LINK_REQ_LINK_TEST. The body is
     * meaningless; only its size and arrival rate matter.
     *
     * esp-hosted has the same thing (their RawTP) and every throughput number
     * in their documentation comes from it. Every number in ours should come
     * from this. */
    RID_LINK_MSG_LINK_TEST = 0x05,

    /* --- BOTH WAYS: one Ethernet frame, verbatim ------------------------
     *
     * THIS IS THE ONLY MESSAGE THAT IS NOT TELEMETRY, and the whole reason the
     * payload was widened to 1536 bytes. The co-processor associates with the
     * access point and does nothing above layer 2: it hands the frames it
     * receives straight over and transmits the ones it is given. The IP stack
     * -- DHCP, DNS, TCP, every socket in the OS -- runs on the P4.
     *
     * That split is esp-hosted's, and it is the only one that works here.
     * Running lwIP on the co-processor would mean every app that wants a socket
     * has to ask another chip for one over a request/response link, and there
     * is no version of that which is not a second, worse socket API.
     *
     * The body is the 802.3 frame as it came off the air: destination, source,
     * ethertype, payload. No header of ours, because the frame already has
     * every field a bridge needs and rid_link already says how long it is. */
    RID_LINK_MSG_ETH = 0x06,

    /* --- C6 -> P4: what the station is doing ----------------------------
     *
     * Sent whenever it changes, never on a timer. Association is the only part
     * of joining that happens on the far chip -- the address comes from DHCP
     * on this side -- so this reports layer 2 only, and svc_net turns it into
     * the phases the join screen shows.
     *
     *   state(1)    rid_link_sta_state_t
     *   reason(1)   the radio's own reason code on a failure, else 0
     *   mac(6)      the station's MAC, so the P4's netif uses the right one
     *   rssi(1)     signed, meaningful when CONNECTED
     *   phymode(1)  rid_link_sta_phy_t -- what was actually negotiated
     *   channel(1)
     *   ssid        the rest of the body, no terminator
     *
     * THE HEADER GREW FROM NINE BYTES TO ELEVEN AND NOTHING NEEDS TO STRADDLE
     * THAT. A station record is only ever sent while the co-processor is in
     * WIFI_STA mode, and coproc_update() puts it in QUIET before pushing an
     * image -- so there is no moment at which a co-processor of one vintage is
     * sending these to a P4 of the other. Frames are a different matter and
     * that is why rid_link_hdr_t still reads both of its versions. */
    RID_LINK_MSG_STA = 0x07,

    /* --- C6 -> P4: the management peripheral's state -------------------
     *
     * THE ONE TIME THIS CHIP ADVERTISES. Everything else here is a receiver
     * (COPROCESSOR §7.4); this exists because a person opened "Connect over
     * Bluetooth" on the P4, and it stops when they leave that screen. Sent on
     * every change, never on a timer: rid_link_periph_t, below. */
    RID_LINK_MSG_PERIPH = 0x08,

    /* --- BOTH WAYS: the file service's bytes, through the peripheral ------
     *
     * A tunnel, not a protocol: the body is a slice of the same COBS byte
     * stream the file service reads from its serial port (FILE-SERVICE.md),
     * written by the phone or computer into the peripheral's RX
     * characteristic (C6 -> P4) or sent back as notifications (P4 -> C6).
     * The co-processor never looks inside, and forwards only while the
     * connection is encrypted. */
    RID_LINK_MSG_PERIPH_DATA = 0x09,

    /* --- either way: request/response ---------------------------------- */
    /* Reserved, unused, and deliberately allocated now. The link is one-way
     * telemetry today; GATT extraction is the known future caller and it needs
     * a correlated reply, which a telemetry stream cannot express. */
    RID_LINK_MSG_REQ = 0x30,
    RID_LINK_MSG_RSP = 0x31,
} rid_link_msg_t;

/* --- what a REQ carries -------------------------------------------------
 *
 * The request/response class was reserved with nothing using it. This is its
 * first caller, and it is the one that cannot wait: the P4 cannot put the
 * co-processor into download mode -- only EN and WakeUp reach it, and neither
 * is the GPIO9 boot strap -- so after a single manual flash, an update over
 * this link is the ONLY way the co-processor's firmware ever changes again.
 *
 * The opcode is the first byte of a REQ body; the rest is the opcode's own.
 * An RSP echoes the opcode and follows it with a status byte. */
typedef enum {
    RID_LINK_REQ_VERSION = 0x01,  /* -> version string in the RSP */
    RID_LINK_REQ_OTA_BEGIN = 0x02,  /* + uint32 total length, little-endian */
    RID_LINK_REQ_OTA_DATA = 0x03,  /* + image bytes */
    RID_LINK_REQ_OTA_END = 0x04,  /* + 32-byte SHA-256 of the whole image */
    /* -> the co-processor's most recent log line.
     *
     * RID_LINK_MSG_LOG pushes lines as they happen, which is the right shape
     * until the thing being diagnosed is a flood: a controller failing forty
     * times a second fills the send queue, every line after the eighth is
     * refused, and the one message that explains the failure is the one the
     * failure prevents from arriving. Pulling works when pushing cannot,
     * because a reply is sent on the request's own path. */
    RID_LINK_REQ_LOG_TAIL = 0x05,

    /* --- GATT, one device at a time -----------------------------------
     *
     * A CONNECTION TRANSMITS, and this chip is otherwise a receiver by design.
     * It also leaves the sniffer's channel hopping for as long as the link
     * is up. Nothing here is ever automatic,
     * ever a sweep, ever on a timer: one device, chosen by a person
     * (SCANNERS §11.9). The RSP says only whether the walk was
     * STARTED; what it finds arrives as RID_LINK_MSG_GATT.
     *
     * CONNECT: seq(1) + addr_type(1) + addr(6), address most significant byte
     *          first, the same order observations use.
     * LIVE:    seq(1) + the characteristic's UUID, as text
     * CANCEL:  seq(1) -- and a seq of 0 means "whatever is running" */
    RID_LINK_REQ_GATT_CONNECT = 0x06,
    RID_LINK_REQ_GATT_LIVE = 0x07,
    RID_LINK_REQ_GATT_CANCEL = 0x08,

    /* --- how fast is the link ------------------------------------------
     *
     * + uint16 milliseconds, big-endian. The RSP says only that the flood
     * STARTED; what it measures arrives as RID_LINK_MSG_LINK_TEST frames over
     * the window that follows, and the caller counts them.
     *
     * IT MONOPOLISES THE CHIP. The co-processor spins on its send queue for the
     * whole window, so nothing else it might have said gets out meanwhile. That
     * is the point -- a measurement sharing the bus is a measurement of
     * something else -- but it is why this is bounded by the request and never
     * free-running. */
    RID_LINK_REQ_LINK_TEST = 0x09,

    /* --- join a network, and leave it ----------------------------------
     *
     * CONNECT takes ssid_len(1) + ssid + pass_len(1) + pass. Lengths rather
     * than terminators because a WPA key is allowed to contain anything, and
     * because the SSID is 32 OCTETS and not a string -- it need not be UTF-8,
     * need not be printable, and need not be terminated.
     *
     * AN ENTERPRISE JOIN APPENDS ident_len(1) + identity + user_len(1) +
     * username, with user_len > 0; `pass` is then the EAP password, and an
     * empty identity means "use the username". Appended rather than a new
     * request so that either end may be the older one: a co-processor that
     * predates it reads the first two fields and ignores the rest (it tries a
     * personal join and fails, rather than refusing the request), and a P4
     * that predates it never sends the tail, which reads as a personal join.
     *
     * The RSP says only whether the attempt STARTED. Association takes seconds
     * and can fail in ways only the radio knows, so what happens next arrives
     * as RID_LINK_MSG_STA -- the same shape as the GATT walk, and for the same
     * reason.
     *
     * BOTH ARE REFUSED UNLESS THE MODE IS WIFI_STA. The Wi-Fi MAC cannot
     * survey and associate at once (ARCHITECTURE section 8.1) -- BLE is a
     * separate stack and keeps running -- and a request that quietly changed
     * mode would change what the chip listens to without anybody deciding to.
     * The P4 sets the mode; this only uses it. */
    RID_LINK_REQ_STA_CONNECT = 0x0A,
    RID_LINK_REQ_STA_DISCONNECT = 0x0B,

    /* "Tell me again what the station is doing." Answers with a fresh
     * RID_LINK_MSG_STA rather than in the RSP, so there is one shape of that
     * answer and not two. Asked once a second by a screen that is showing
     * signal strength -- which moves while somebody stands still, and is the
     * only field here that does. */
    RID_LINK_REQ_STA_STATUS = 0x0C,

    /* "What else is in earshot?" -- asked while ASSOCIATED, which is the only
     * time it is needed and the only time the sniffer cannot answer.
     *
     * The co-processor runs one radio: as a station it cannot go promiscuous,
     * so the survey that fills the network list stops the moment somebody
     * joins a network. A phone solves this with a station scan -- a brief
     * excursion off the working channel and back -- and so does this.
     *
     * The results come back as RID_LINK_MSG_WIFI_OBS, the same record the
     * sniffer emits, so they land in the same table through the same path and
     * no screen has to know which produced them. */
    RID_LINK_REQ_STA_SCAN = 0x0D,

    /* --- which image is actually running --------------------------------
     *
     * The SHA-256 of the co-processor's running app partition, 32 bytes in the
     * RSP. The P4 carries the image it wants the far chip to have and compares
     * this against a hash of its own copy, which is the only comparison that
     * is exact: RID_LINK_REQ_VERSION answers a git describe, and two different
     * builds of one dirty tree share it -- so a version check cannot see the
     * change you are in the middle of making.
     *
     * A co-processor older than this request answers BAD_REQ, and the P4 falls
     * back to the version string. That fallback is what lets an old image be
     * replaced by a new one that then supports the exact check. */
    RID_LINK_REQ_APP_SHA = 0x0E,

    /* --- the management peripheral (RID_LINK_MSG_PERIPH) -----------------
     *
     * START: + timeout in seconds (2, little-endian) + the name to advertise.
     * The co-processor advertises, connectable, until a connection, STOP or
     * the timeout; one connection at a time, encrypted and authenticated
     * (LE Secure Connections, a passkey this chip shows through the P4)
     * before any byte of the tunnel moves. STOP ends advertising and drops a
     * connection.
     *
     * BOND_LIST answers the identity addresses of the remembered peers:
     * count(1), then type(1) + address(6, most significant byte first) each.
     * BOND_FORGET takes one type + address, or nothing for all of them.
     *
     * A co-processor older than these says nothing (an unknown request is
     * not answered), so the P4 reads a timeout as "this one cannot". */
    RID_LINK_REQ_PERIPH_START = 0x0F,
    RID_LINK_REQ_PERIPH_STOP = 0x10,
    RID_LINK_REQ_BOND_LIST = 0x11,
    RID_LINK_REQ_BOND_FORGET = 0x12,

    /* --- baseband capture (RID_LINK_MODE_SDR) ----------------------------
     *
     * CAPTURE: + rid_link_sdr_req_t (RID_LINK_SDR_REQ_LEN bytes). The
     * co-processor tunes, waits for the synthesiser, copies up to
     * RID_LINK_SDR_SAMPLES_MAX I/Q pairs (RID_LINK_SDR_SAMPLES_LONG in the
     * long mode) into its own RAM in one burst, at once or at a time on its
     * clock, and answers rid_link_sdr_cap_t. READ: + offset(2) + count(2), samples of
     * that capture; the RSP carries them packed (rid_link_sdr_pack()), at
     * most RID_LINK_SDR_READ_MAX a request. A capture stays readable until
     * the next one.
     *
     * Refused (BAD_STATE) outside RID_LINK_MODE_SDR, and a co-processor
     * without the capability (RID_LINK_FEAT_SDR) answers nothing, like any
     * request it does not know. */
    RID_LINK_REQ_SDR_CAPTURE = 0x13,
    RID_LINK_REQ_SDR_READ = 0x14,
} rid_link_req_t;

/* What the management peripheral is doing. Protocol; do not renumber. */
typedef enum {
    RID_LINK_PERIPH_OFF = 0,          /* not advertising, nobody connected */
    RID_LINK_PERIPH_ADVERTISING = 1,  /* visible as `name` */
    RID_LINK_PERIPH_CONNECTED = 2,    /* a link, not yet encrypted */
    RID_LINK_PERIPH_PASSKEY = 3,      /* show `passkey`; the peer types it */
    RID_LINK_PERIPH_SECURE = 4,       /* encrypted: the tunnel moves */
} rid_link_periph_state_t;

/* Why it went OFF. Protocol; do not renumber. */
typedef enum {
    RID_LINK_PERIPH_WHY_NONE = 0,     /* STOP, or not yet started */
    RID_LINK_PERIPH_WHY_TIMEOUT = 1,  /* nobody connected in time */
    RID_LINK_PERIPH_WHY_PAIRING = 2,  /* pairing failed or was refused */
    RID_LINK_PERIPH_WHY_GONE = 3,     /* the peer disconnected */
    RID_LINK_PERIPH_WHY_RADIO = 4,    /* Bluetooth is not running here */
} rid_link_periph_why_t;

#define RID_LINK_PERIPH_NAME_MAX 29 /* what a legacy advertisement leaves */
#define RID_LINK_PERIPH_HDR      16
#define RID_LINK_BOND_MAX        16

/* RID_LINK_MSG_PERIPH:
 *
 *   state(1) why(1) addr_type(1) addr(6, MSB first) bonded(1)
 *   passkey(4, little-endian) mtu(2, little-endian) name(the rest, no terminator)
 *
 * `addr` is the peer's identity address once it is known (SECURE), else the
 * address it connected from. `bonded` says the peer was remembered before
 * this connection, so it needed no passkey. `name` is this device's own while
 * ADVERTISING; once SECURE it is the PEER's device name (its GAP Device Name,
 * read over the encrypted link), empty until read or when it has none, and a
 * second SECURE record carries it when it arrives. `mtu` is the connection's
 * ATT MTU (23 until the peers exchange one): a client writes at most mtu - 3
 * bytes without response, so the file service tells it (FILE-SERVICE.md §2). */
typedef struct {
    uint8_t state;   /* rid_link_periph_state_t */
    uint8_t why;     /* rid_link_periph_why_t */
    uint8_t addr_type;
    uint8_t addr[6];
    uint8_t bonded;
    uint32_t passkey;
    uint16_t mtu;
    char name[RID_LINK_PERIPH_NAME_MAX + 1];
} rid_link_periph_t;

size_t rid_link_periph_encode(const rid_link_periph_t *p, uint8_t *out, size_t cap);
bool rid_link_periph_decode(const uint8_t *in, size_t len, rid_link_periph_t *p);

/* One remembered peer, as BOND_LIST lists it. */
typedef struct {
    uint8_t type;
    uint8_t addr[6];
} rid_link_bond_t;

/* BOND_LIST's answer, both ways. decode returns how many it read, or -1 for a
 * body that does not say what it claims. */
size_t rid_link_bonds_encode(const rid_link_bond_t *b, size_t n, uint8_t *out, size_t cap);
int rid_link_bonds_decode(const uint8_t *in, size_t len, rid_link_bond_t *out, size_t cap);

/* What the station is doing. Protocol; do not renumber. */
typedef enum {
    RID_LINK_STA_DOWN = 0,  /* not trying, and not connected */
    RID_LINK_STA_ASSOCIATING = 1,
    RID_LINK_STA_CONNECTED = 2,  /* associated: frames now flow */
    RID_LINK_STA_FAILED = 3,  /* the attempt ended; `reason` says how */
} rid_link_sta_state_t;

/* THE RADIO'S OWN REASON CODES, NARROWED TO THE ONES THAT CHANGE THE ANSWER.
 *
 * esp_wifi reports about forty disconnect reasons and the join screen has four
 * things it can usefully say, so the translation happens on the chip that knows
 * the codes rather than in the UI. Anything unrecognised arrives as OTHER and
 * the screen says so honestly. */
typedef enum {
    RID_LINK_STA_ERR_NONE = 0,
    RID_LINK_STA_ERR_PASSWORD = 1,  /* handshake refused: the key is wrong */
    RID_LINK_STA_ERR_NOT_FOUND = 2,  /* no such network within earshot */
    RID_LINK_STA_ERR_TIMEOUT = 3,
    RID_LINK_STA_ERR_OTHER = 4,
} rid_link_sta_err_t;

/* WHAT THE RADIO ACTUALLY NEGOTIATED, and deliberately not a bit rate.
 *
 * esp_wifi_sta_get_negotiated_phymode() answers with the PHY mode and nothing
 * else. The number a phone shows beside a network is the rate of its last
 * frame, which comes from the MCS and changes several times a second; IDF does
 * not expose a station's MCS at all. So this carries the mode, the screen names
 * the mode, and neither invents a speed. */
typedef enum {
    RID_LINK_STA_PHY_NONE = 0,
    RID_LINK_STA_PHY_LR = 1,   /* Espressif's own long-range mode */
    RID_LINK_STA_PHY_11B = 2,
    RID_LINK_STA_PHY_11G = 3,
    RID_LINK_STA_PHY_11A = 4,
    RID_LINK_STA_PHY_HT20 = 5,   /* 802.11n, 20 MHz */
    RID_LINK_STA_PHY_HT40 = 6,   /* 802.11n, 40 MHz */
    RID_LINK_STA_PHY_HE20 = 7,   /* 802.11ax, 20 MHz */
    RID_LINK_STA_PHY_VHT20 = 8,   /* 802.11ac, 20 MHz */
} rid_link_sta_phy_t;

/* The longest key and Enterprise identity/username CONNECT carries. 64 is a
 * WPA2 key in hex; 127 is what esp_eap_client accepts. */
#define RID_LINK_STA_PASS_MAX  64
#define RID_LINK_STA_IDENT_MAX 127

#define RID_LINK_STA_HDR 11     /* state, reason, mac[6], rssi, phy, channel */

typedef struct {
    uint8_t state;
    uint8_t reason;
    uint8_t mac[6];
    int8_t rssi;
    uint8_t phy;                /* rid_link_sta_phy_t */
    uint8_t channel;
    uint8_t ssid_len;
    char ssid[33];
} rid_link_sta_t;

size_t rid_link_sta_encode(const rid_link_sta_t *s, uint8_t *out, size_t cap);
bool rid_link_sta_decode(const uint8_t *in, size_t len, rid_link_sta_t *s);

/* RID_LINK_REQ_STA_CONNECT's argument: which network, and how to prove it.
 *
 * The decoded fields POINT INTO THE BUFFER that was decoded; nothing is copied
 * and nothing is terminated. `user_len` > 0 is an Enterprise join -- see
 * RID_LINK_REQ_STA_CONNECT for the layout and why the tail is optional. */
typedef struct {
    const uint8_t *ssid;
    uint8_t ssid_len;   /* 1..32 octets */
    const uint8_t *pass;
    uint8_t pass_len;   /* key, or the EAP password */
    const uint8_t *ident;
    uint8_t ident_len;  /* Enterprise only */
    const uint8_t *user;
    uint8_t user_len;   /* Enterprise only; > 0 = Enterprise */
} rid_link_sta_join_t;

#define RID_LINK_STA_JOIN_MAX (1 + 32 + 1 + RID_LINK_STA_PASS_MAX + 2 * (1 + RID_LINK_STA_IDENT_MAX))

/* 0 when a field is out of range, the buffer too small, or an identity comes
 * without a username (which no supplicant can use). */
size_t rid_link_sta_join_encode(const rid_link_sta_join_t *j, uint8_t *out, size_t cap);
/* False for anything that does not add up -- including a tail that is there
 * but malformed, which is refused rather than read as a personal join: that
 * would offer the EAP password to a PSK network as its key. */
bool rid_link_sta_join_decode(const uint8_t *in, size_t len, rid_link_sta_join_t *j);

/* An 802.3 frame with its FCS stripped, which is what both radios hand over.
 * Asserted against the payload so widening one without the other cannot pass
 * silently. */
#define RID_LINK_ETH_MAX 1514

/* Status byte in an RSP. Protocol; do not renumber. */
typedef enum {
    RID_LINK_ST_OK = 0x00,
    RID_LINK_ST_BAD_STATE = 0x01,  /* begin/data/end out of order */
    RID_LINK_ST_TOO_BIG = 0x02,  /* larger than the slot */
    RID_LINK_ST_WRITE_FAIL = 0x03,
    RID_LINK_ST_VERIFY_FAIL = 0x04,  /* not a valid image, or the hash differs */
    /* The request was understood and could not be carried out -- a GATT walk
     * the radio would not start, a subscription to a characteristic that does
     * not notify. Distinct from BAD_STATE, which means the request itself was
     * malformed. */
    RID_LINK_ST_FAILED = 0x05,
} rid_link_status_code_t;

/* The co-processor's mode. An enumeration and not a boolean, because there is
 * more than one way for this chip to spend its single radio and only one of
 * them can be true at a time.
 *
 * There is no 802.15.4 capture mode (SCANNERS §8.3: a separate protocol on the
 * same front end, mutually exclusive with listening for aircraft). Mode 2 is
 * QUIET: what coproc_update() sends to stand every radio down before pushing an
 * image. A co-processor that does not know mode 2 treats it as "a mode I do not
 * have, so the radios are off", which is the same behaviour. */
typedef enum {
    RID_LINK_MODE_RID_SCAN = 0,  /* Remote ID + BLE + Wi-Fi observations */
    RID_LINK_MODE_WIFI_STA = 1,  /* normal Wi-Fi/BT via esp-hosted */
    RID_LINK_MODE_QUIET = 2,  /* nothing listening; the radio is idle */
    /* Baseband capture: Bluetooth and both Wi-Fi ears stand down, a minimal
     * Wi-Fi driver keeps the receive chain clocked, and the radio is tuned
     * only by RID_LINK_REQ_SDR_CAPTURE. A co-processor without
     * RID_LINK_FEAT_SDR answers it with the mode it stayed in. */
    RID_LINK_MODE_SDR = 3,
} rid_link_mode_t;

/* The header every frame carries, ahead of the message's own bytes. Packed by
 * hand rather than by a struct cast: the two chips are both little-endian today
 * and that is exactly the assumption that rots quietly.
 *
 *   version(1) type(1) seq(1) len(2, big-endian)
 *
 * FIVE BYTES, AND THE LENGTH IS SIXTEEN BITS. It was four with an eight-bit
 * length, which was right for a 250-byte payload and became a silent truncation
 * the moment the payload grew: 1530 was written as `(uint8_t)1530` = 250, the
 * CRC agreed with itself, and the receiver decoded a frame that claimed to be a
 * quarter of the size it was. The host test caught it on the first run, which
 * is the only reason this is a paragraph rather than an afternoon.
 *
 * Big-endian, like the CRC beside it, because a length on a wire is not a
 * machine word. */
#define RID_LINK_HDR_LEN 5

/* What a caller may actually hand rid_link_frame(). PAYLOAD_MAX is the size of
 * the whole encoded unit, header and CRC included, so a caller that trusts it
 * as a body limit overruns by six bytes -- and the framer answers that by
 * returning zero, which is indistinguishable from any other refusal. Chunk
 * against this. */
#define RID_LINK_BODY_MAX (RID_LINK_PAYLOAD_MAX - RID_LINK_HDR_LEN - 2)
_Static_assert(RID_LINK_ETH_MAX <= RID_LINK_BODY_MAX,
    "a full Ethernet frame must fit one rid_link body, undivided: "
    "the P4's netif hands whole frames down and cannot reassemble");

typedef struct {
    uint8_t version;
    uint8_t type;      /* rid_link_msg_t */
    uint8_t seq;       /* wraps; gaps mean the other side dropped frames */
    uint16_t len;      /* bytes of message body following the header */
} rid_link_hdr_t;

/* --- STATUS, and why the P4 must not assume which chip it is talking to ---
 *
 * ONE co-processor firmware is built for two chips (ARCHITECTURE §11): C6 on the
 * base board, C5 on AIR. The difference is a build target and a band table, not
 * a fork — but it IS a difference in what the device can hear, and one P4 image
 * runs on both boards.
 *
 * So the bands are reported, not compiled in. A P4 that assumed 2.4 GHz would
 * under-report an AIR; one that assumed dual-band would show a Wi-Fi survey with
 * a permanently empty 5 GHz half on the base board, which reads as "nothing is
 * transmitting there" rather than "this device cannot hear it". */
typedef enum {
    RID_LINK_CHIP_UNKNOWN = 0,
    RID_LINK_CHIP_C6 = 6,
    RID_LINK_CHIP_C5 = 5,
} rid_link_chip_t;

#define RID_LINK_BAND_2G4 0x01
#define RID_LINK_BAND_5G  0x02

/* Which ears are in service, as opposed to which mode was asked for. RID_SCAN
 * starts both and a failure in one does not cancel the other, so "the mode is
 * RID_SCAN" is not the same statement as "Wi-Fi is up".
 *
 * IN SERVICE IS NOT THE SAME AS HEARING RIGHT NOW. There is one 2.4 GHz path
 * on the co-processor and the two ears cannot both use it -- with a BLE scan
 * running, the coexistence arbiter gives a promiscuous Wi-Fi receiver nothing
 * at all -- so they take turns, and these bits say which ones are in the
 * rotation rather than which one holds the radio this instant. A bit that
 * flapped twice every ten seconds would tell nobody anything.
 *
 * The same mask travels the other way in MODE_SET, where it means "these are
 * the ears I want". */
#define RID_LINK_RADIO_BLE  0x01
#define RID_LINK_RADIO_WIFI 0x02

/* 16 is the SHORTEST record accepted, 24 is what this build emits. The two are
 * different numbers because the chips are flashed separately and a P4 meets a
 * C6 older than itself every time an update is pending — see the note in
 * rid_link_status_decode(). */
#define RID_LINK_STATUS_LEN 16
#define RID_LINK_STATUS_MAX 29

/* What this co-processor image can do beyond the scanner, the station and the
 * peripheral every image has. Byte 28 of STATUS; absent (zero) from an image
 * older than the byte. */
#define RID_LINK_FEAT_SDR 0x01
/* Bursts up to RID_LINK_SDR_SAMPLES_LONG in the long mode, bursts at a time
 * on the co-processor's clock (RID_LINK_SDR_AT), and the clock in every
 * rid_link_sdr_cap_t. */
#define RID_LINK_FEAT_SDR_LONG 0x02

typedef struct {
    uint8_t chip;        /* rid_link_chip_t */
    uint8_t mode;        /* rid_link_mode_t */
    uint8_t bands;       /* RID_LINK_BAND_* bitmask */
    uint8_t radios;      /* RID_LINK_RADIO_* — meaningless unless per_radio */

    uint32_t uptime_s;

    /* PER RADIO, because one pair of counters could not tell a working Wi-Fi
     * half from a missing one. They were the BLE observer's alone while the
     * field was called `heard`, and reading them as the whole co-processor is
     * how a Wi-Fi capture that forwarded nothing was reported as measured. */
    uint32_t ble_heard;
    /* Dropped by the co-processor's own dedupe and rate limit. COPROCESSOR
     * §8.2 makes that filtering mandatory — a busy street would swamp the link
     * otherwise — and a filter that never says how much it discarded is
     * indistinguishable from a quiet street. */
    uint32_t ble_dropped;
    uint32_t wifi_heard;
    uint32_t wifi_dropped;
    /* Frames the promiscuous callback was handed, before any of this
     * firmware's own filtering. It is the difference between a radio that
     * hears nothing and a parser that keeps nothing, and without it those two
     * are the same pair of zeroes -- which is exactly how a Wi-Fi capture that
     * had never once been handed a frame looked like a quiet band. */
    uint32_t wifi_frames;

    uint8_t features;    /* RID_LINK_FEAT_* */

    /* False when the record came from an image that only counted BLE: the
     * Wi-Fi counters and `radios` are then zero because nobody filled them,
     * which is not the same as zero because nothing was heard. */
    bool per_radio;
} rid_link_status_t;

/* Both hand-packed little-endian, like the header, and for the same reason: the
 * two chips agree today and a struct cast is how that stops being checked. */
size_t rid_link_status_encode(const rid_link_status_t *st, uint8_t *out, size_t cap);
bool rid_link_status_decode(const uint8_t *in, size_t len, rid_link_status_t *st);

/* --- baseband capture ----------------------------------------------------
 *
 * One capture is a burst of complex baseband samples, 10-bit signed I and Q,
 * copied by the radio into the co-processor's RAM. What a sample means is the
 * receiver's, not ours: the C6 delivers the spectrum mirrored (a carrier above
 * the centre arrives below it), and the P4 undoes that by taking I - jQ.
 *
 * The rates are the radio's own dump clocks; the filter is the I/Q filter's
 * capacitor code, which sets how much of the rate is usable (ESPECTRO §10).
 * Neither is a free number, so both travel as what the chip takes. */
#define RID_LINK_SDR_SAMPLES_MAX 4092u     /* 16 KiB of reserved RAM, less a guard */
/* THE LONG MODE. MODE_SET with RID_LINK_MODE_SDR and this bit in its second
 * byte, as the first MODE_SET after the co-processor boots: it keeps 64 KiB of
 * the capture bank to itself, and a burst may be up to RID_LINK_SDR_SAMPLES_LONG
 * (the engine's own limit, measured). Any other MODE_SET gives the extra 48 KiB
 * to the heap for good, so the long mode needs a power cycle before it. Without
 * RID_LINK_FEAT_SDR_LONG the bit is ignored. A C5 has only this one: it gives
 * back all 64 KiB, and refuses RID_LINK_MODE_SDR without the bit. */
#define RID_LINK_SDR_MODE_LONG 0x80u
#define RID_LINK_SDR_SAMPLES_LONG 16384u
/* The clock bursts are timed on: the co-processor's system timer, 16 MHz,
 * wrapping every 268 s. At 16 MS/s one tick is one sample. */
#define RID_LINK_SDR_CLOCK_HZ 16000000u
#define RID_LINK_SDR_MIN_KHZ 1850000u      /* C6: the LO divider's low end, measured */
#define RID_LINK_SDR_MAX_KHZ 2920000u      /* C6: the last LO that delivers anything */
/* The C5 has two stretches, and nothing between them (ESPECTRO §10.6). */
#define RID_LINK_SDR_C5_LO_MIN_KHZ 2095000u
#define RID_LINK_SDR_C5_LO_MAX_KHZ 2700000u
#define RID_LINK_SDR_C5_HI_MIN_KHZ 4720000u
#define RID_LINK_SDR_C5_HI_MAX_KHZ 6200000u

typedef enum {
    RID_LINK_SDR_RATE_80M = 0,
    RID_LINK_SDR_RATE_40M = 1,
    RID_LINK_SDR_RATE_16M = 2, /* the C6's alone */
    RID_LINK_SDR_RATE_20M = 3, /* the C5's alone */
} rid_link_sdr_rate_t;

#define RID_LINK_SDR_FILTER_CAL 0xFF  /* the code the PHY calibrated */
#define RID_LINK_SDR_FILTER_MAX 63
#define RID_LINK_SDR_GAIN_AGC   0xFF  /* the receiver's own AGC */

uint32_t rid_link_sdr_rate_hz(uint8_t rate);

typedef struct {
    uint32_t centre_khz;
    uint8_t rate;        /* rid_link_sdr_rate_t */
    uint8_t filter;      /* 0..RID_LINK_SDR_FILTER_MAX, or _CAL */
    uint8_t gain;        /* a receiver gain index, or _AGC */
    uint16_t n;          /* samples, 1..RID_LINK_SDR_SAMPLES_MAX (_LONG in the long mode) */
    uint8_t flags;       /* RID_LINK_SDR_AT */
    uint32_t at;         /* RID_LINK_SDR_AT: the trigger's time on the clock */
} rid_link_sdr_req_t;

/* Trigger the burst when the clock reads `at`, not as soon as it is tuned. A
 * time already past is not captured late: the answer has RID_LINK_SDR_MISSED
 * and no samples. One more than RID_LINK_SDR_AT_AHEAD_MAX ticks ahead is not
 * waited for either: RID_LINK_SDR_EARLY, so a request never holds the link
 * longer than that. Both answers carry the clock (`now`). */
#define RID_LINK_SDR_AT 0x01
#define RID_LINK_SDR_AT_AHEAD_MAX (RID_LINK_SDR_CLOCK_HZ / 2u)

/* 9 is the SHORTEST request accepted, as an older P4 sends it: flags and `at`
 * read as zero. An older co-processor reads the first 9 bytes of a longer one. */
#define RID_LINK_SDR_REQ_MIN 9
#define RID_LINK_SDR_REQ_LEN 14

size_t rid_link_sdr_req_encode(const rid_link_sdr_req_t *r, uint8_t *out, size_t cap);
/* False for a length, a rate or a count it does not know (above
 * RID_LINK_SDR_SAMPLES_LONG); the range of the frequency and whether the count
 * fits the mode are the co-processor's to judge. */
bool rid_link_sdr_req_decode(const uint8_t *in, size_t len, rid_link_sdr_req_t *r);

#define RID_LINK_SDR_DIVIDED  0x01  /* tuned through the 5/6 LO divider */
#define RID_LINK_SDR_COMPLETE 0x02  /* the radio said the copy finished */
#define RID_LINK_SDR_MISSED   0x04  /* RID_LINK_SDR_AT, already past: no burst */
#define RID_LINK_SDR_EARLY    0x08  /* RID_LINK_SDR_AT, too far ahead: no burst */

typedef struct {
    uint32_t lo_khz;     /* the frequency actually tuned */
    uint16_t n;          /* samples captured */
    uint8_t rate;
    uint8_t flags;       /* RID_LINK_SDR_DIVIDED | _COMPLETE */
    uint8_t gain_min;    /* the AGC's index over the burst: a burst whose */
    uint8_t gain_max;    /* two differ changed gain halfway through */
    uint16_t clipped;    /* samples at the converter's limit */
    uint16_t burst_us;   /* how long the copy took */
    uint8_t filter;      /* the code in force */
    uint32_t t_trig;     /* the clock when the burst was triggered */
    uint32_t now;        /* the clock when the answer was made */
} rid_link_sdr_cap_t;

/* 15 is the SHORTEST answer accepted, an older co-processor's: t_trig and now
 * read as zero. */
#define RID_LINK_SDR_CAP_MIN 15
#define RID_LINK_SDR_CAP_LEN 23

size_t rid_link_sdr_cap_encode(const rid_link_sdr_cap_t *c, uint8_t *out, size_t cap);
bool rid_link_sdr_cap_decode(const uint8_t *in, size_t len, rid_link_sdr_cap_t *c);

/* Two samples in five bytes: I0, Q0, I1, Q1 as 10-bit two's complement,
 * least significant bit first. An odd count leaves the last sample in three
 * bytes. 608 samples fill 1520 bytes, what a RSP has room for. */
#define RID_LINK_SDR_READ_MAX 608u
size_t rid_link_sdr_packed_len(size_t samples);
/* `iq` is I0, Q0, I1, Q1...; values outside -512..511 are clamped. */
size_t rid_link_sdr_pack(const int16_t *iq, size_t samples, uint8_t *out, size_t cap);
size_t rid_link_sdr_unpack(const uint8_t *in, size_t len, int16_t *iq, size_t max_samples);
_Static_assert((RID_LINK_SDR_READ_MAX * 5u) / 2u + 2u <= RID_LINK_BODY_MAX,
    "a READ's samples and the RSP's op and status must fit one body");

/* --- what the co-processor heard ----------------------------------------
 *
 * RAW ADVERTISEMENT BYTES, NOT A PARSED RECORD.
 *
 * ARCHITECTURE §8 has the sniffer "extract the OpenDroneID container bytes and
 * forward them". Held against what the P4 actually does with a sighting, that
 * costs more than it saves: svc_scan feeds the same raw advertisement to
 * odid_from_ble_ad() for the aircraft table AND to ble_adv_parse() for the
 * device table. Extracting on the co-processor would mean sending the same
 * advertisement twice, and would put a second copy of a host-tested parser on
 * the chip that is hardest to test.
 *
 * So the co-processor forwards what it heard and the P4 decides what it was.
 * What the co-processor DOES own is the filtering SCANNERS §8.2 makes
 * mandatory: one record per address, sent when the payload changes or the
 * rate limit lets it through. That needs no parsing -- a drone's payload
 * changes on every position update and flows, a static beacon repeats itself
 * and is dropped -- which is the whole reason this split works.
 *
 * ODID over Wi-Fi still arrives as RID_LINK_MSG_ODID: a Beacon is not an
 * advertisement and there is no second consumer for the rest of it. */
#define RID_LINK_BLE_OBS_HDR 10
/* AS BIG AS AN ADVERTISEMENT, NOT AS BIG AS A FRAME. A legacy advertisement
 * is 31 bytes and the extended ones this scanner forwards do not reach 229, so
 * deriving this from a 1.5 KB frame would inflate every record in the
 * observation ring by a kilobyte and a half to hold air. */
#define RID_LINK_BLE_ADV_MAX 229

#define RID_LINK_BLE_F_CONNECTABLE 0x01
#define RID_LINK_BLE_F_EXTENDED    0x02   /* extended advertising, not legacy */
#define RID_LINK_BLE_F_CODED       0x04   /* heard on the Coded PHY */

typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t rssi;
    uint8_t flags;                        /* RID_LINK_BLE_F_* */
    uint8_t adv_len;
    uint8_t adv[RID_LINK_BLE_ADV_MAX];
} rid_link_ble_obs_t;

/* Returns the encoded length, or 0 if it would not fit. `adv_len` longer than
 * RID_LINK_BLE_ADV_MAX is a refusal, not a truncation: half an advertisement
 * parses into a plausible-looking wrong answer. */
size_t rid_link_ble_obs_encode(const rid_link_ble_obs_t *o, uint8_t *out, size_t cap);
bool rid_link_ble_obs_decode(const uint8_t *in, size_t len, rid_link_ble_obs_t *o);

/* --- what it heard on Wi-Fi ---------------------------------------------
 *
 * PARSED, unlike the BLE side, and for the opposite reason. The P4 has no
 * Beacon parser: scan_net_observe() wants SSID, channel, band, security and
 * PHY already extracted, and the host bridge hands them over that way. A
 * Beacon is also several hundred bytes of information elements where an
 * advertisement is thirty -- forwarding them raw is the flood COPROCESSOR
 * §8.2 says the link must not carry.
 *
 * The co-processor walks those elements once and gets both answers out of the
 * one pass: the survey's fields, and the vendor element Remote ID rides in.
 * That is not a second parser, it is one loop recognising one more element. */
#define RID_LINK_SSID_MAX     32
#define RID_LINK_WIFI_OBS_HDR 16

/* Same numbering as the P4's scan_auth_t, asserted where they meet. Protocol;
 * do not renumber. */
typedef enum {
    RID_LINK_AUTH_OPEN = 0,
    RID_LINK_AUTH_WEP,
    RID_LINK_AUTH_WPA_PSK,
    RID_LINK_AUTH_WPA2_PSK,
    RID_LINK_AUTH_WPA_WPA2_PSK,
    RID_LINK_AUTH_ENTERPRISE,
    RID_LINK_AUTH_WPA3_PSK,
    RID_LINK_AUTH_WPA2_WPA3_PSK,
    RID_LINK_AUTH_WAPI_PSK,
    RID_LINK_AUTH_OWE,
    RID_LINK_AUTH_WPA3_ENT_192,
} rid_link_auth_t;

typedef struct {
    uint8_t bssid[6];
    int8_t rssi;
    uint8_t channel;         /* the 20 MHz primary */
    uint8_t band;            /* 0 unknown, 1 = 2.4 GHz, 2 = 5 GHz */
    uint8_t auth;            /* rid_link_auth_t */
    uint8_t phy;             /* the P4's SCAN_PHY_* bits */
    uint8_t sec;             /* HT40 secondary: 0 none, 1 above, 2 below */
    uint16_t width_mhz;       /* 20/40/80/160; 0 when the beacon did not say */
    bool hidden;          /* the beacon carried an empty SSID */
    uint8_t ssid_len;
    char ssid[RID_LINK_SSID_MAX];
} rid_link_wifi_obs_t;

size_t rid_link_wifi_obs_encode(const rid_link_wifi_obs_t *o, uint8_t *out, size_t cap);
bool rid_link_wifi_obs_decode(const uint8_t *in, size_t len, rid_link_wifi_obs_t *o);

/* --- an OpenDroneID container, however it arrived -----------------------
 *
 * The BLE path does not use this: an advertisement is small and the P4 has to
 * parse it for the device list anyway, so it forwards the whole thing. A
 * Beacon has no second consumer for the rest of it, which is what the message
 * table meant by "verbatim". */
#define RID_LINK_ODID_HDR 10
/* Nine messages of 25 bytes and the pack's own header byte -- what ASTM F3411
 * allows in one container. Fixed here rather than derived from the frame for the same reason as
 * the advertisement above. */
#define RID_LINK_ODID_MAX 235

typedef struct {
    uint8_t addr[6];
    int8_t rssi;
    uint8_t tech;             /* the P4's odid_tech_t */
    uint8_t channel;
    uint8_t len;
    uint8_t data[RID_LINK_ODID_MAX];
} rid_link_odid_t;

size_t rid_link_odid_encode(const rid_link_odid_t *o, uint8_t *out, size_t cap);
bool rid_link_odid_decode(const uint8_t *in, size_t len, rid_link_odid_t *o);

/* --- a piece of a GATT walk ---------------------------------------------
 *
 * One tagged record, small enough that any of them fits a frame with room to
 * spare. The kinds are deliberately flat rather than a nested encoding: the P4
 * is filling a fixed-size tree it already has (gatt_result_t), so what it needs
 * from the wire is "here is service 3", not a document to parse.
 *
 * THE TEXT FIELDS ARE NOT NUL-TERMINATED ON THE WIRE. `len` says how long they
 * are, because a stranger's device chooses these bytes and a terminator that
 * has to be trusted is a terminator that can be missing.
 */
#define RID_LINK_GATT_HDR 6        /* seq, kind, a, b, props, len */

/* Sized by the LARGEST thing that travels this way, which is the failure text
 * (GATT_TEXT_LEN, 64) rather than a value (GATT_VAL_LEN, 48) or a 128-bit UUID
 * (36 characters). One number for all of them: a per-kind maximum buys nothing
 * when the whole record still fits a frame six times over. */
#define RID_LINK_GATT_TEXT_MAX 64

typedef enum {
    RID_LINK_GATT_STATE = 1,   /* a = gatt_state_t, b = gatt_err_t, text = why */
    RID_LINK_GATT_SVC = 2,   /* a = index,        text = uuid                */
    RID_LINK_GATT_CHR = 3,   /* a = index, b = service index, props, text=uuid */
    RID_LINK_GATT_VAL = 4,   /* a = chr index, b = V_* flags, text = hex      */
    RID_LINK_GATT_LIVE = 5,   /* a = chr index, text = hex                     */
    RID_LINK_GATT_PROG = 6,   /* a = reads done, b = reads to do               */
} rid_link_gatt_kind_t;

/* HOW BIG THE TREE MAY BE, ON THE WIRE. The P4 fills fixed arrays it declared
 * long before this message existed (svc_gatt.h), and a co-processor that walked
 * past them would produce records nobody could store -- silently, since there
 * is no acknowledgement to refuse them with. So the caps are part of the
 * protocol and the sender stops here; the P4 asserts they still match its own
 * arrays, which is a build error rather than a truncated screen. */
#define RID_LINK_GATT_MAX_SVC 14
#define RID_LINK_GATT_MAX_CHR 56

/* VALUES TRAVEL AS HEX, NOT AS TEXT. The chip that read them does not know
 * whether a characteristic holds a model number or a battery percentage, and
 * guessing costs more than it saves: the P4 already decides that (decode_value)
 * for the simulator's source and gets the same bytes from both. Two characters
 * per byte, so this is what fits. */
#define RID_LINK_GATT_VAL_BYTES (RID_LINK_GATT_TEXT_MAX / 2)

/* WHAT A STATE NUMBER MEANS, DECIDED IN ONE PLACE.
 *
 * The P4 has these as gatt_state_t/gatt_err_t/GATT_PROP_* and the co-processor
 * has no business including that header -- it is a service header for a screen
 * this chip will never draw. But the two firmwares are flashed separately, so
 * "they happen to be in the same order" is a bug waiting for someone to insert
 * a state in the middle. rid_link is the one component both builds compile, so
 * the numbering lives here and each side static-asserts its own enum against
 * it. A renumbering then stops a build instead of relabelling a screen. */
typedef enum {
    RID_LINK_GATT_ST_IDLE = 0,
    RID_LINK_GATT_ST_CONNECTING,
    RID_LINK_GATT_ST_DISCOVERING,
    RID_LINK_GATT_ST_READING,
    RID_LINK_GATT_ST_DONE,
    RID_LINK_GATT_ST_LIVE,
    RID_LINK_GATT_ST_FAILED,
    RID_LINK_GATT_ST_CANCELLED,
} rid_link_gatt_state_t;

typedef enum {
    RID_LINK_GATT_ER_NONE = 0,
    RID_LINK_GATT_ER_GONE,
    RID_LINK_GATT_ER_CONNECT,
    RID_LINK_GATT_ER_TIMEOUT,
    RID_LINK_GATT_ER_DISCOVER,
    RID_LINK_GATT_ER_DROPPED,
    RID_LINK_GATT_ER_AUTH,
    RID_LINK_GATT_ER_OTHER,
} rid_link_gatt_err_t;

#define RID_LINK_GATT_PROP_READ   0x01
#define RID_LINK_GATT_PROP_WRITE  0x02
#define RID_LINK_GATT_PROP_NOTIFY 0x04

/* Flags for RID_LINK_GATT_VAL's `b`. */
#define RID_LINK_GATT_V_HAS    0x01   /* the read succeeded */
#define RID_LINK_GATT_V_FAILED 0x02   /* it advertised readable and then refused */
#define RID_LINK_GATT_V_AUTH   0x04   /* ...and the refusal was "pair with me first" */

/* Tagged, so svc_gatt.h can name it without dragging the protocol into a
 * service header the simulator also compiles. */
typedef struct rid_link_gatt_s {
    uint8_t seq;                        /* which walk this belongs to */
    uint8_t kind;                       /* rid_link_gatt_kind_t */
    uint8_t a, b;                       /* the kind's own two numbers */
    uint8_t props;                      /* CHR only: the P4's GATT_PROP_* bits */
    uint8_t len;                        /* bytes of text that follow */
    char text[RID_LINK_GATT_TEXT_MAX];
} rid_link_gatt_t;

size_t rid_link_gatt_encode(const rid_link_gatt_t *g, uint8_t *out, size_t cap);
bool rid_link_gatt_decode(const uint8_t *in, size_t len, rid_link_gatt_t *g);

/* --- CRC ---------------------------------------------------------------- */

/* CRC-16/CCITT-FALSE: init 0xFFFF, poly 0x1021, no reflection, no final xor.
 * Named exactly because "CRC16" alone describes at least nine incompatible
 * things, and the other chip's implementation has to match this one bit for
 * bit. */
uint16_t rid_link_crc16(const uint8_t *data, size_t len);

/* --- COBS --------------------------------------------------------------- */

/* Encode `len` bytes so the result contains no zero. Returns the encoded
 * length, or 0 if it would not fit in `cap`.
 *
 * The delimiter is NOT appended: framing owns that, so these two stay testable
 * against the reference implementation's vectors on their own. */
size_t rid_link_cobs_encode(const uint8_t *in, size_t len, uint8_t *out, size_t cap);

/* The inverse. Returns the decoded length, or 0 when the input is not valid
 * COBS — a code byte that runs past the end is the common corruption, and it
 * must be rejected rather than read off the end of the buffer. */
size_t rid_link_cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t cap);

/* --- Frames ------------------------------------------------------------- */

/* Build a whole frame: header + body, CRC appended, COBS applied, delimiter
 * added. Returns the frame length, or 0 if the body is too long or `cap` is too
 * small.
 *
 * `seq` is the caller's — the link layer above owns the counter, because it is
 * the thing that knows what a retransmission means. */
/* Build one frame. `scratch` is the caller's, at least RID_LINK_PAYLOAD_MAX
 * bytes, and is where the header, body and CRC are assembled before COBS
 * encodes them into `out`.
 *
 * NOT A LOCAL: at a 1.5 KB payload the buffer would land on whichever task
 * called -- NimBLE's host task, the Wi-Fi driver's, the main loop -- and
 * overflow its stack. Making it static instead would make this function
 * non-reentrant, which is the one property a shared, host-tested,
 * dependency-free framer should not give up. So the caller owns it: each has
 * exactly one, sized once, in a place it already controls. */
size_t rid_link_frame(uint8_t type, uint8_t seq, const uint8_t *body, size_t body_len, uint8_t *out,
    size_t cap, uint8_t *scratch, size_t scratch_cap);

/* --- Receiving ---------------------------------------------------------- */

/* Byte-at-a-time, because that is what arrives.
 *
 * A packet transport can hand whole frames over, but a byte stream cannot, and
 * writing the parser twice is how the two drift. The packet path just feeds the
 * bytes in a loop. */
typedef struct {
    uint8_t buf[RID_LINK_FRAME_MAX];
    size_t n;
    bool overrun;   /* the frame in progress went past the buffer */
    uint32_t bad_crc;   /* counters, because a link that degrades silently */
    uint32_t bad_cobs;  /* is the one nobody notices until it is dead */
    uint32_t bad_ver;
    uint32_t overruns;
    uint32_t frames;
} rid_link_rx_t;

void rid_link_rx_init(rid_link_rx_t *rx);

/* Feed one byte. Returns true when a complete, valid frame has just been
 * decoded, and fills `hdr` and `body`.
 *
 * `body` must have room for RID_LINK_PAYLOAD_MAX. A false return is the normal
 * case (mid-frame) and is not an error; the counters distinguish "still
 * arriving" from "arrived broken". */
bool rid_link_rx_byte(rid_link_rx_t *rx, uint8_t byte, rid_link_hdr_t *hdr, uint8_t *body);

/* THE SAME THING, A BLOCK AT A TIME -- and the one to use on a bulk read.
 *
 * Consumes as much of `in` as it can and returns how many bytes that was,
 * stopping at the end of the first frame it completes so the caller can deal
 * with it. Sets *got when `hdr` and `body` have been filled. A caller with a
 * whole SDIO read in hand loops:
 *
 *     for (size_t i = 0; i < n; ) {
 *         bool got = false;
 *         i += rid_link_rx_block(&rx, buf + i, n - i, &hdr, body, &got);
 *         if (got) handle(&hdr, body);
 *     }
 *
 * Byte for byte identical to feeding rid_link_rx_byte() in a loop -- both go
 * through one delimiter routine -- and test/host asserts exactly that. It
 * exists because the calls themselves were costing more than the decoding:
 * see the comment on the definition. */
size_t rid_link_rx_block(
    rid_link_rx_t *rx, const uint8_t *in, size_t len, rid_link_hdr_t *hdr, uint8_t *body, bool *got);

#ifdef __cplusplus
}
#endif
