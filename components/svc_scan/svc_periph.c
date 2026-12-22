#include "svc_periph.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "coproc.h"
#include "nvs.h"
#include "os_svc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "svc_scan.h"
#else
#include <time.h>
#endif

/* What a session keeps in flight is the file service's window: three 4 KB
 * requests and their framing each way, with room to spare. */
#define STREAM_BYTES (32 * 1024)
#define SEND_CHUNK   1024

static svc_periph_state_t s_st;
static uint32_t s_gen;
static svc_periph_bond_t s_bonds[RID_LINK_BOND_MAX];
static int s_nbonds = -1;
static char s_name[RID_LINK_PERIPH_NAME_MAX + 1];

/* The screen's requests, for the link's owner. */
static bool s_want_start, s_want_stop;
#ifdef ESP_PLATFORM
static bool s_want_list, s_want_forget;
static bool s_forget_all;
static rid_link_bond_t s_forget;
#endif

static uint32_t now_ms(void)
{
#ifdef ESP_PLATFORM
    return (uint32_t)(esp_timer_get_time() / 1000);
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
#endif
}

#ifdef ESP_PLATFORM
static const char *TAG = "periph";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()   portENTER_CRITICAL(&s_lock)
#define UNLOCK() portEXIT_CRITICAL(&s_lock)
static StreamBufferHandle_t s_rx; /* peer -> file service */
static StreamBufferHandle_t s_tx; /* file service -> peer */
#else
#define LOCK()
#define UNLOCK()
#endif

static void changed(void)
{
    s_gen++;
}

/* ------------------------------------------------------------ peer names */
#ifdef ESP_PLATFORM

/* NVS: namespace "periph", key the address as hex (type + 6 bytes, 14
 * characters, inside NVS's 15), value the device name. The bonds themselves
 * live on the co-processor; this is only what to call them. */
#define NAMES_NS "periph"

static void name_key(const rid_link_bond_t *b, char key[16])
{
    snprintf(key, 16, "%02x%02x%02x%02x%02x%02x%02x", b->type, b->addr[0], b->addr[1], b->addr[2], b->addr[3],
        b->addr[4], b->addr[5]);
}

static void name_load(svc_periph_bond_t *e)
{
    e->name[0] = '\0';
    nvs_handle_t h;
    if (nvs_open(NAMES_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    char key[16];
    name_key(&e->b, key);
    size_t len = sizeof e->name;
    if (nvs_get_str(h, key, e->name, &len) != ESP_OK) {
        e->name[0] = '\0';
    }
    nvs_close(h);
}

static void name_store(const rid_link_bond_t *b, const char *name)
{
    nvs_handle_t h;
    if (nvs_open(NAMES_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    char key[16];
    name_key(b, key);
    if (name) {
        nvs_set_str(h, key, name);
    } else {
        nvs_erase_key(h, key);
    }
    nvs_commit(h);
    nvs_close(h);
}

static void names_clear(void)
{
    nvs_handle_t h;
    if (nvs_open(NAMES_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}
#endif

/* ------------------------------------------------------------ from the link */

#ifdef ESP_PLATFORM
static void on_state(const rid_link_periph_t *p)
{
    LOCK();
    const uint8_t was = s_st.p.state;
    s_st.p = *p;
    s_st.unsupported = false;
    if (p->state == RID_LINK_PERIPH_ADVERTISING && was != RID_LINK_PERIPH_ADVERTISING) {
        s_st.started_ms = now_ms();
    }
    changed();
    UNLOCK();
    if (p->state != RID_LINK_PERIPH_SECURE) {
        /* A session's bytes do not outlive it: the next one starts clean. */
        xStreamBufferReset(s_rx);
        xStreamBufferReset(s_tx);
    }
    /* Never our own name: a co-processor that predates the peer's name
     * still carries ours in a SECURE record (rid_link.h). */
    if (p->state == RID_LINK_PERIPH_SECURE && p->name[0] && strcmp(p->name, s_name) != 0) {
        const rid_link_bond_t b = {.type = p->addr_type, .addr = {p->addr[0], p->addr[1], p->addr[2], p->addr[3],
                                                              p->addr[4], p->addr[5]}};
        name_store(&b, p->name);
    }
    if (p->state == RID_LINK_PERIPH_SECURE || p->state == RID_LINK_PERIPH_OFF) {
        LOCK();
        s_want_list = true; /* a pairing may have added a peer */
        UNLOCK();
    }
    ESP_LOGI(TAG, "state %u (why %u)", p->state, p->why);
}

static void on_data(const uint8_t *data, size_t len)
{
    if (xStreamBufferSend(s_rx, data, len, 0) != len) {
        ESP_LOGE(TAG, "file service behind: %u bytes lost", (unsigned)len);
    }
}
#endif

void svc_periph_init(void)
{
#ifdef ESP_PLATFORM
    if (s_rx) {
        return;
    }
    s_rx = xStreamBufferCreateWithCaps(STREAM_BYTES, 1, MALLOC_CAP_SPIRAM);
    s_tx = xStreamBufferCreateWithCaps(STREAM_BYTES, 1, MALLOC_CAP_SPIRAM);
    if (!s_rx || !s_tx) {
        ESP_LOGE(TAG, "no memory for the tunnel");
        return;
    }
    coproc_on_periph(on_state, on_data);
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BASE);
    snprintf(s_name, sizeof s_name, "Aether %02X%02X", mac[4], mac[5]);
#else
    snprintf(s_name, sizeof s_name, "Aether 3F2A");
#endif
}

const char *svc_periph_name(void)
{
    return s_name;
}

/* ------------------------------------------------------------ the screen */

#ifndef ESP_PLATFORM
/* The simulator has no co-processor: AETHER_SIM_PERIPH picks the state the
 * screen shows (advertising, passkey, secure, off, unsupported), and
 * AETHER_SIM_BONDS how many peers are remembered. */
static void sim_state(void)
{
    const char *e = getenv("AETHER_SIM_PERIPH");
    memset(&s_st, 0, sizeof s_st);
    snprintf(s_st.p.name, sizeof s_st.p.name, "%s", s_name);
    s_st.started_ms = now_ms() - 28000;
    if (!e || strcmp(e, "advertising") == 0) {
        s_st.p.state = RID_LINK_PERIPH_ADVERTISING;
    } else if (strcmp(e, "passkey") == 0) {
        s_st.p.state = RID_LINK_PERIPH_PASSKEY;
        s_st.p.passkey = 482917;
    } else if (strcmp(e, "secure") == 0) {
        s_st.p.state = RID_LINK_PERIPH_SECURE;
        snprintf(s_st.p.name, sizeof s_st.p.name, "MacBook de Ana"); /* the peer's, once SECURE */
    } else if (strcmp(e, "unsupported") == 0) {
        s_st.unsupported = true;
    } else {
        s_st.p.state = RID_LINK_PERIPH_OFF;
        s_st.p.why = RID_LINK_PERIPH_WHY_TIMEOUT;
    }
    changed();
}
#endif

void svc_periph_open(void)
{
#ifdef ESP_PLATFORM
    /* The co-processor cannot tell: its BLE stack also runs for Remote ID,
     * which only listens, with Bluetooth switched off. */
    if (!os_radio_on(OS_RADIO_BT)) {
        return;
    }
    LOCK();
    s_want_start = true;
    s_want_stop = false;
    UNLOCK();
#else
    sim_state();
#endif
}

void svc_periph_close(void)
{
    LOCK();
    s_want_start = false;
    s_want_stop = true;
    UNLOCK();
}

uint32_t svc_periph_get(svc_periph_state_t *out)
{
    LOCK();
    *out = s_st;
    const uint32_t g = s_gen;
    UNLOCK();
    const uint32_t gone = (now_ms() - out->started_ms) / 1000;
    out->left_s = gone >= SVC_PERIPH_VISIBLE_S ? 0 : SVC_PERIPH_VISIBLE_S - gone;
    return g;
}

bool svc_periph_secure(void)
{
    return s_st.p.state == RID_LINK_PERIPH_SECURE;
}

/* ------------------------------------------------------------ remembered peers */

void svc_periph_bonds_refresh(void)
{
#ifdef ESP_PLATFORM
    LOCK();
    s_want_list = true;
    UNLOCK();
#else
    const char *e = getenv("AETHER_SIM_BONDS");
    s_nbonds = e ? atoi(e) : 0;
    if (s_nbonds > RID_LINK_BOND_MAX) {
        s_nbonds = RID_LINK_BOND_MAX;
    }
    static const char *const NAMES[] = {"MacBook de Ana", "Pixel 8", ""};
    for (int i = 0; i < s_nbonds; i++) {
        s_bonds[i].b = (rid_link_bond_t){1, {0xc4, 0x1d, 0x7e, 0x20, (uint8_t)(0x10 * i), (uint8_t)(0x3a + i)}};
        snprintf(s_bonds[i].name, sizeof s_bonds[i].name, "%s", NAMES[i % 3]);
    }
    changed();
#endif
}

int svc_periph_bonds(svc_periph_bond_t *out, int cap)
{
    LOCK();
    int n = s_nbonds;
    if (n > cap) {
        n = cap;
    }
    if (n > 0) {
        memcpy(out, s_bonds, (size_t)n * sizeof *out);
    }
    UNLOCK();
    return n;
}

void svc_periph_forget(const rid_link_bond_t *b)
{
#ifdef ESP_PLATFORM
    LOCK();
    s_want_forget = true;
    s_forget_all = b == NULL;
    if (b) {
        s_forget = *b;
    }
    UNLOCK();
#else
    if (!b) {
        s_nbonds = 0;
    } else {
        for (int i = 0; i < s_nbonds; i++) {
            if (memcmp(&s_bonds[i].b, b, sizeof *b) == 0) {
                memmove(&s_bonds[i], &s_bonds[i + 1], (size_t)(s_nbonds - i - 1) * sizeof s_bonds[0]);
                s_nbonds--;
                break;
            }
        }
    }
    changed();
#endif
}

/* ------------------------------------------------------------ the tunnel */

size_t svc_periph_read(uint8_t *buf, size_t cap, int timeout_ms)
{
#ifdef ESP_PLATFORM
    if (!s_rx) {
        vTaskDelay(pdMS_TO_TICKS(timeout_ms));
        return 0;
    }
    return xStreamBufferReceive(s_rx, buf, cap, pdMS_TO_TICKS(timeout_ms));
#else
    (void)buf;
    (void)cap;
    (void)timeout_ms;
    return 0;
#endif
}

void svc_periph_write(const uint8_t *buf, size_t n)
{
#ifdef ESP_PLATFORM
    /* Blocks while the link is behind, which is the back-pressure the file
     * service wants; gives up after a while on a session that went away. */
    while (n && s_tx && svc_periph_secure()) {
        const size_t sent = xStreamBufferSend(s_tx, buf, n, pdMS_TO_TICKS(2000));
        if (sent == 0) {
            ESP_LOGW(TAG, "the link is not taking bytes: dropping the answer");
            return;
        }
        buf += sent;
        n -= sent;
    }
#else
    (void)buf;
    (void)n;
#endif
}

/* ------------------------------------------------------------ the link's owner */

bool svc_periph_hurry(void)
{
    return s_st.p.state == RID_LINK_PERIPH_SECURE;
}

#ifdef ESP_PLATFORM
static void do_start(void)
{
    uint8_t arg[2 + RID_LINK_PERIPH_NAME_MAX];
    const size_t n = strnlen(s_name, RID_LINK_PERIPH_NAME_MAX);
    arg[0] = (uint8_t)(SVC_PERIPH_VISIBLE_S & 0xff);
    arg[1] = (uint8_t)(SVC_PERIPH_VISIBLE_S >> 8);
    memcpy(arg + 2, s_name, n);
    if (!coproc_periph_request(RID_LINK_REQ_PERIPH_START, arg, 2 + n, NULL, NULL)) {
        /* A refusal reports OFF with its reason through on_state; no answer
         * at all is a co-processor that predates the peripheral. */
        LOCK();
        if (s_st.p.state == RID_LINK_PERIPH_OFF && s_st.p.why == RID_LINK_PERIPH_WHY_NONE) {
            s_st.unsupported = true;
            changed();
        }
        UNLOCK();
    }
}

static void do_list(void)
{
    uint8_t out[1 + 7 * RID_LINK_BOND_MAX];
    size_t n = sizeof out;
    rid_link_bond_t b[RID_LINK_BOND_MAX];
    int got = -1;
    if (coproc_periph_request(RID_LINK_REQ_BOND_LIST, NULL, 0, out, &n)) {
        got = rid_link_bonds_decode(out, n, b, RID_LINK_BOND_MAX);
    }
    static svc_periph_bond_t e[RID_LINK_BOND_MAX]; /* the link owner only */
    for (int i = 0; i < got; i++) {
        e[i].b = b[i];
        name_load(&e[i]);
    }
    LOCK();
    if (got >= 0) {
        memcpy(s_bonds, e, (size_t)got * sizeof e[0]);
        s_nbonds = got;
    } else if (s_nbonds < 0) {
        s_nbonds = 0;
    }
    changed();
    UNLOCK();
}
#endif

void svc_periph_link_pending(void)
{
#ifdef ESP_PLATFORM
    LOCK();
    const bool stop = s_want_stop;
    const bool start = s_want_start;
    const bool list = s_want_list;
    const bool forget = s_want_forget;
    const bool all = s_forget_all;
    const rid_link_bond_t which = s_forget;
    s_want_stop = s_want_start = s_want_list = s_want_forget = false;
    UNLOCK();

    if (stop) {
        coproc_periph_request(RID_LINK_REQ_PERIPH_STOP, NULL, 0, NULL, NULL);
    }
    if (start) {
        do_start();
    }
    if (forget) {
        uint8_t arg[7] = {which.type};
        memcpy(arg + 1, which.addr, 6);
        if (coproc_periph_request(RID_LINK_REQ_BOND_FORGET, all ? NULL : arg, all ? 0 : sizeof arg, NULL, NULL)) {
            if (all) {
                names_clear();
            } else {
                name_store(&which, NULL);
            }
        }
    }
    if (list || forget) {
        do_list();
    }

    /* The answers, in slices the far side forwards as notifications. */
    uint8_t chunk[SEND_CHUNK];
    size_t n;
    while (s_tx && (n = xStreamBufferReceive(s_tx, chunk, sizeof chunk, 0)) > 0) {
        if (!coproc_periph_send(chunk, n)) {
            ESP_LOGE(TAG, "%u bytes for the peer did not leave", (unsigned)n);
            break;
        }
    }
#endif
}
