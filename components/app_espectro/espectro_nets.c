/*
 * Espectro's Wi-Fi layer: the 2.4 GHz networks svc_scan holds, drawn over
 * whichever 2.4 GHz plot is up -- the occupancy one (nRF24 or LR2021) and the
 * LR2021's dBm one.
 *
 * THE NETWORKS ARE A SECOND MEASUREMENT, AND THEY LOOK LIKE ONE. Beacons the
 * co-processor heard, through another antenna, are not the plot's
 * measurement, so they never share its axis: brackets in a lane of their own
 * above the plot, a faint wash behind the bars, and the telemetry naming who
 * covers the channel being read. A network listed over a busy channel is a
 * suspect, not a proof; a hump with nothing over it is the interesting case
 * (an oven, a video sender, Zigbee).
 *
 * THIS APP NEVER ASKS FOR A SCAN. The station's survey (svc_net_wifi_scan) is
 * an ACTIVE one -- probe requests on every channel, from a radio centimetres
 * from the receiver -- so asking for it would paint the board's own
 * transmissions across the very band being measured. It reads whatever the
 * table already holds: Remote ID's passive survey fills it, and so does
 * Settings' list.
 *
 * Channels here are 2400 MHz + n, 1 MHz each: the nRF24's RF_CH, and the
 * LR2021's 2.4 GHz steps.
 */
#include "espectro_priv.h"

#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "os_i18n.h"
#include "os_palette.h"
#include "scan_table.h"
#include "svc_net.h"
#include "svc_scan.h"

#include "app_espectro_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define NB_MAX  16
#define NB_ROWS 2
#define CH_MAX  125

typedef struct {
    int16_t lo, hi;               /* channels, inclusive, clipped to 0..125    */
    char tag[8];               /* "6", or "6+10" for a bonded pair          */
    uint8_t count;
    int8_t best;                 /* dBm, the strongest network in the block   */
    int8_t row;                  /* lane row, -1 when there was no room       */
    char ssid[SCAN_SSID_MAX];  /* the strongest one's, "" when hidden       */
} net_block_t;

static net_block_t s_nb[NB_MAX];
static int s_nnb;
static bool s_on = true;

bool esp_nets_on(void)
{
    return s_on;
}
void esp_nets_set(bool on)
{
    s_on = on;
    esp_nets_collect();
}
bool esp_nets_lane(void)
{
    return s_on && s_nnb > 0;
}
void esp_nets_forget(void)
{
    s_nnb = 0;
}

/* One bracket per distinct stretch of band (edges), carrying how many
 * networks share it and the strongest of them. Twenty networks on channel 6
 * are one fact about channel 6, and twenty overlapping brackets would be none. */
/* The 2.4 GHz channels a network occupies, inclusive: a block 2402-2422 MHz
 * is channels 2..22, exactly the band the fixed W1 guide draws. */
static bool net_channels(const scan_net_t *w, int *lo, int *hi)
{
    if (w->band != SCAN_BAND_2G4 && scan_band_from_channel(w->channel) != SCAN_BAND_2G4) {
        return false;
    }
    if (!scan_net_edges_mhz(w->channel, SCAN_BAND_2G4, w->sec, w->width_mhz, lo, hi)) {
        return false;
    }
    *lo -= 2400;
    *hi -= 2400;
    if (*lo < 0) {
        *lo = 0;
    }
    if (*hi > CH_MAX) {
        *hi = CH_MAX;
    }
    return *hi >= *lo;
}

/* The block for channels lo..hi, added (tagged after `w`) when it is new;
 * NULL when the table is full. */
static net_block_t *block_for(const scan_net_t *w, int lo, int hi)
{
    for (int k = 0; k < s_nnb; k++) {
        if (s_nb[k].lo == lo && s_nb[k].hi == hi) {
            return &s_nb[k];
        }
    }
    if (s_nnb == NB_MAX) {
        return NULL;
    }
    net_block_t *b = &s_nb[s_nnb++];
    memset(b, 0, sizeof *b);
    b->lo = (int16_t)lo;
    b->hi = (int16_t)hi;
    b->best = -127;
    int bonded = 0;
    if (hi - lo > 30) {
        bonded = w->sec == SCAN_SEC_ABOVE ? w->channel + 4 : w->channel - 4;
    }
    if (bonded > 0) {
        snprintf(b->tag, sizeof b->tag, "%u+%d", (unsigned)w->channel, bonded);
    } else {
        snprintf(b->tag, sizeof b->tag, "%u", (unsigned)w->channel);
    }
    return b;
}

/* Rows by POSITION, not by strength: placing the strongest first would
 * reshuffle the lane every time two networks traded a decibel, and the
 * label under a finger would move. Left to right, first row with room. */
static void blocks_layout(void)
{
    for (int i = 1; i < s_nnb; i++) {
        const net_block_t key = s_nb[i];
        int j = i - 1;
        while (j >= 0 && (s_nb[j].lo > key.lo || (s_nb[j].lo == key.lo && s_nb[j].hi > key.hi))) {
            s_nb[j + 1] = s_nb[j];
            j--;
        }
        s_nb[j + 1] = key;
    }
    int row_end[NB_ROWS];
    for (int r = 0; r < NB_ROWS; r++) {
        row_end[r] = -1000;
    }
    for (int i = 0; i < s_nnb; i++) {
        s_nb[i].row = -1;
        for (int r = 0; r < NB_ROWS; r++) {
            if (s_nb[i].lo > row_end[r]) {
                s_nb[i].row = (int8_t)r;
                row_end[r] = s_nb[i].hi;
                break;
            }
        }
    }
}

void esp_nets_collect(void)
{
    s_nnb = 0;
    if (!s_on) {
        return;
    }
    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n; i++) {
        const scan_net_t *w = &t->e[i];
        int lo;
        int hi;
        if (!net_channels(w, &lo, &hi)) {
            continue;
        }
        const int8_t rssi = (int8_t)w->rssi.value;
        net_block_t *b = block_for(w, lo, hi);
        if (!b) {
            continue;
        }
        if (b->count < 255) {
            b->count++;
        }
        if (rssi > b->best) {
            b->best = rssi;
            snprintf(b->ssid, sizeof b->ssid, "%s", w->hidden ? "" : w->ssid);
        }
    }
    blocks_layout();
}

void esp_nets_draw(lv_layer_t *layer, const esp_nets_axis_t *ax, int cursor, bool wash)
{
    if (!esp_nets_lane()) {
        return;
    }
    const int32_t lane_y = ax->py1 - ESP_NETS_LANE_H;
    for (int i = 0; i < s_nnb; i++) {
        const net_block_t *b = &s_nb[i];
        if (b->hi < ax->lo || b->lo > ax->hi) {
            continue;
        }
        const int lo = b->lo < ax->lo ? ax->lo : b->lo;
        const int hi = b->hi > ax->hi ? ax->hi : b->hi;
        const int32_t x1 = ax->x_of(ax->ctx, lo);
        const int32_t x2 = ax->x_of(ax->ctx, hi + 1) - 1;
        /* A faint wash per block behind the bars, so where several overlap
         * the band darkens with them; none over a waterfall, whose colours
         * are the measurement and must not be tinted. */
        if (wash) {
            esp_fill(layer, x1, ax->py1, x2, ax->py2, C_ACCENT, 14);
        }
        if (b->row < 0) {
            continue;
        }

        const bool hot = cursor >= b->lo && cursor <= b->hi;
        const uint32_t line = hot ? ESP_C_NET_HOT : C_ACCENT;
        const int32_t y = lane_y + b->row * ESP_NETS_LANE_ROW + 4;
        esp_fill(layer, x1, y, x2, y + 1, line, LV_OPA_COVER);
        esp_fill(layer, x1, y, x1 + 1, y + 20, line, LV_OPA_COVER);
        esp_fill(layer, x2 - 1, y, x2, y + 20, line, LV_OPA_COVER);

        /* As much of "channel · networks · strongest" as the bracket holds.
         * Measured by count rather than by glyph: 9 px is this face's widest
         * digit at 16. */
        char lab[32];
        const int32_t room = x2 - x1 - 12;
        snprintf(lab, sizeof lab, "%s · %u · %d", b->tag, (unsigned)b->count, (int)b->best);
        if ((int32_t)strlen(lab) * 9 > room) {
            snprintf(lab, sizeof lab, "%s · %u", b->tag, (unsigned)b->count);
        }
        if ((int32_t)strlen(lab) * 9 > room) {
            snprintf(lab, sizeof lab, "%s", b->tag);
        }
        if ((int32_t)strlen(lab) * 9 <= room + 12) {
            esp_draw_text(
                layer, lab, x1 + 6, y + 1, hot ? OS_C_WHITE : ESP_C_NET, &aether_font_16, LV_TEXT_ALIGN_LEFT);
        }
    }
}

/* Who covers channel `ch`: the strongest network over it and how many more.
 * The empty answers are kept apart, because they mean different things: no
 * receiver at all, one held by the network the device is on, a receiver that has heard nothing on 2.4 GHz, and networks
 * that exist but not over this channel. */
void esp_nets_text(int ch, char *out, size_t cap)
{
    int count = 0;
    int best = -128;
    net_status_t net;
    const net_block_t *top = NULL;
    for (int i = 0; i < s_nnb; i++) {
        const net_block_t *b = &s_nb[i];
        if (ch < b->lo || ch > b->hi) {
            continue;
        }
        count += b->count;
        if (b->best > best) {
            best = b->best;
            top = b;
        }
    }
    if (top) {
        const char *name = top->ssid[0] ? top->ssid : T(T_HIDDEN);
        if (count > 1) {
            snprintf(out, cap, "%s  %d dBm  +%d", name, best, count - 1);
        } else {
            snprintf(out, cap, "%s  %d dBm", name, best);
        }
    } else if (!s_nnb && svc_net_wifi_status(&net) && net.connected) {
        /* The receiver is there and stays on the network's channel. A survey
         * asked for from here would leave it, and be in the measurement. */
        snprintf(out, cap, "%s", T(T_NETS_JOINED));
    } else if (!svc_scan_running() || svc_scan_source() == SCAN_SOURCE_NONE) {
        snprintf(out, cap, "%s", T(T_NETS_NORX));
    } else if (s_nnb == 0) {
        snprintf(out, cap, "%s", T(T_NETS_NONE));
    } else {
        snprintf(out, cap, "—");
    }
}
