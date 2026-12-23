#include "mesh_discovery.h"
#include "mesh_presets.h"
#include "mesh_utf8.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

bool mesh_discovery_radio(const mesh_config_t *cfg, mesh_radio_cfg_t *out)
{
    if (!cfg || !out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    out->region = cfg->region ? cfg->region : MESH_REGION_EU_868;
    out->freq_hz = mesh_config_frequency_hz(cfg);
    out->bandwidth_hz = mesh_config_bandwidth_hz(cfg);
    out->spread_factor = mesh_config_spread_factor(cfg);
    out->coding_rate = mesh_config_coding_rate(cfg);
    out->preamble_len = out->region == MESH_REGION_LORA_24 ? 12 : 16;
    out->sync_word = 0x2b;
    out->boosted_rx_gain = true;
    return out->spread_factor >= 5 && out->spread_factor <= 12 && out->coding_rate >= 5 &&
           out->coding_rate <= 8 && mesh_region_channel_fits(out->region, out->bandwidth_hz, out->freq_hz);
}

bool mesh_discovery_dwell_valid(uint32_t seconds)
{
    return seconds == 60 || seconds == 300 || seconds == 600 || seconds == 900;
}

static void add(mesh_discovery_t *d, const mesh_config_t *cfg, mesh_discovery_kind_t kind,
    mesh_discovery_supports_t supports)
{
    if (d->count == MESH_DISCOVERY_MAX) {
        return;
    }
    mesh_radio_cfg_t radio;
    if (!mesh_discovery_radio(cfg, &radio) || (supports && !supports(&radio))) {
        return;
    }
    for (unsigned i = 0; i < d->count; i++) {
        const mesh_discovery_entry_t *e = &d->entries[i];
        if (e->target.radio.freq_hz != radio.freq_hz || e->target.radio.bandwidth_hz != radio.bandwidth_hz ||
            e->target.radio.spread_factor != radio.spread_factor ||
            e->target.radio.coding_rate != radio.coding_rate) {
            continue;
        }
        bool same = true;
        for (unsigned c = 0; c < MESH_CHANNEL_SLOTS; c++) {
            const mesh_channel_t *a = &e->config.channels[c];
            const mesh_channel_t *b = &cfg->channels[c];
            if (a->enabled != b->enabled ||
                (a->enabled && (a->use_aead != b->use_aead || !mesh_channel_same(a, b)))) {
                same = false;
            }
        }
        if (same) {
            return;
        }
    }
    mesh_discovery_entry_t *e = &d->entries[d->count++];
    e->config = *cfg;
    /* A scan never needs identity secrets or sharing permissions. */
    e->config.node_num = e->config.previous_node_num = 0;
    e->config.has_pkc_key = false;
    memset(e->config.pkc_private, 0, sizeof e->config.pkc_private);
    e->config.position_enabled = e->config.telemetry_enabled = e->config.beacon_enabled = false;
    memset(e->config.beacon_binding, 0, sizeof e->config.beacon_binding);
    for (unsigned c = 0; c < MESH_CHANNEL_SLOTS; c++) {
        e->config.channels[c].position_precision = 0;
    }
    mesh_config_reprepare(&e->config);
    e->target.radio = radio;
    e->target.kind = kind;
    e->target.profile = mesh_config_profile_id(cfg);
    mesh_utf8_copy(e->target.name, sizeof e->target.name, mesh_config_display_name(cfg));
    if (!cfg->use_preset && !cfg->community_profile[0]) {
        snprintf(e->target.name, sizeof e->target.name, "Custom");
    }
    e->target.selected = kind == MESH_DISCOVERY_CURRENT ||
                         (kind == MESH_DISCOVERY_PRESET &&
                             (!strcmp(cfg->preset, "LongFast") || !strcmp(cfg->preset, "MediumFast")));
}

void mesh_discovery_catalog(mesh_discovery_t *out, const mesh_config_t *home,
    const mesh_config_t *const *saved, unsigned saved_count, mesh_discovery_supports_t supports)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    if (!home) {
        return;
    }
    out->our_node = home->node_num;
    out->home_profile = mesh_config_profile_id(home);
    add(out, home, MESH_DISCOVERY_CURRENT, supports);
    mesh_config_t cfg;
    for (size_t i = 0; i < mesh_preset_count; i++) {
        if (!mesh_region_preset_allowed(home->region, &mesh_presets[i])) {
            continue;
        }
        mesh_config_defaults(&cfg, 0);
        cfg.region = home->region;
        snprintf(cfg.preset, sizeof cfg.preset, "%s", mesh_presets[i].name);
        mesh_config_default_primary(&cfg, &cfg.channels[0]);
        mesh_config_reprepare(&cfg);
        add(out, &cfg, MESH_DISCOVERY_PRESET, supports);
    }
    for (size_t i = 0; i < mesh_community_profile_count; i++) {
        if (mesh_community_profiles[i].region != home->region) {
            continue;
        }
        /* The active community profile is one choice, represented by its
         * exact local RF/channel configuration rather than its template. */
        if (out->count && out->entries[0].target.kind == MESH_DISCOVERY_CURRENT &&
            !strcmp(home->community_profile, mesh_community_profiles[i].name)) {
            continue;
        }
        mesh_config_defaults(&cfg, 0);
        if (mesh_config_apply_community(&cfg, mesh_community_profiles[i].name)) {
            add(out, &cfg, MESH_DISCOVERY_COMMUNITY, supports);
        }
    }
    for (unsigned i = 0; saved && i < saved_count; i++) {
        if (!saved[i] || saved[i]->region != home->region) {
            continue;
        }
        cfg = *saved[i];
        if (!cfg.channels[0].enabled) {
            mesh_config_default_primary(&cfg, &cfg.channels[0]);
        }
        mesh_config_reprepare(&cfg);
        add(out, &cfg, MESH_DISCOVERY_SAVED, supports);
    }
}

bool mesh_discovery_receive(
    mesh_discovery_t *d, unsigned index, const uint8_t *frame, size_t len, int rssi, float snr)
{
    if (!d || index >= d->count || !isfinite(snr)) {
        return false;
    }
    mesh_discovery_entry_t *e = &d->entries[index];
    if (!e->result.started || e->result.complete || e->result.failed) {
        return false;
    }
    uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
    mesh_msg_t msg;
    if (!mesh_msg_parse(frame, len, e->config.channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) ||
        !msg.header.from || msg.header.from == UINT32_MAX || msg.header.from == d->our_node ||
        !msg.header.id || !msg.data.portnum || msg.data.payload_len > 233) {
        return false;
    }
    if (msg.data.portnum == MESH_PORT_NODEINFO) {
        mesh_user_t user;
        if (!mesh_user_decode(msg.data.payload, msg.data.payload_len, &user)) {
            return false;
        }
    }
    for (unsigned i = 0; i < e->seen_count; i++) {
        if (e->seen[i].from == msg.header.from && e->seen[i].id == msg.header.id) {
            e->result.duplicates++;
            return false;
        }
    }
    e->seen[e->seen_next].from = msg.header.from;
    e->seen[e->seen_next].id = msg.header.id;
    e->seen_next = (uint16_t)((e->seen_next + 1) % MESH_DISCOVERY_SEEN);
    if (e->seen_count < MESH_DISCOVERY_SEEN) {
        e->seen_count++;
    } else {
        e->result.limited = true;
    }
    e->result.packets++;
    bool known = false;
    for (unsigned i = 0; i < e->result.nodes; i++) {
        if (e->nodes[i] == msg.header.from) {
            known = true;
        }
    }
    if (!known) {
        if (e->result.nodes < MESH_DISCOVERY_NODES) {
            e->nodes[e->result.nodes++] = msg.header.from;
        } else {
            e->result.limited = true;
        }
    }
    if (rssi > 0) {
        rssi = 0;
    }
    if (rssi < -200) {
        rssi = -200;
    }
    if (snr > 64) {
        snr = 64;
    }
    if (snr < -64) {
        snr = -64;
    }
    e->rssi[e->sample_next] = (int16_t)rssi;
    e->snr[e->sample_next] = (int16_t)lroundf(snr * 4);
    e->sample_next = (uint16_t)((e->sample_next + 1) % MESH_DISCOVERY_SAMPLES);
    if (e->result.samples < MESH_DISCOVERY_SAMPLES) {
        e->result.samples++;
    }
    return true;
}

static int16_t median(const int16_t *values, unsigned count)
{
    if (!count) {
        return 0;
    }
    int16_t sorted[MESH_DISCOVERY_SAMPLES];
    memcpy(sorted, values, count * sizeof *sorted);
    for (unsigned i = 1; i < count; i++) {
        const int16_t v = sorted[i];
        unsigned j = i;
        while (j && sorted[j - 1] > v) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = v;
    }
    return count & 1 ? sorted[count / 2] : (int16_t)(((int)sorted[count / 2 - 1] + sorted[count / 2]) / 2);
}
void mesh_discovery_result(const mesh_discovery_entry_t *e, mesh_discovery_result_t *out)
{
    if (!e || !out) {
        return;
    }
    *out = e->result;
    out->median_rssi = median(e->rssi, out->samples);
    out->median_snr_x4 = median(e->snr, out->samples);
}
static bool better(const mesh_discovery_entry_t *a, const mesh_discovery_entry_t *b)
{
    if (a->result.started != b->result.started) {
        return a->result.started;
    }
    if (a->result.nodes != b->result.nodes) {
        return a->result.nodes > b->result.nodes;
    }
    if (a->result.packets != b->result.packets) {
        return a->result.packets > b->result.packets;
    }
    mesh_discovery_result_t ar;
    mesh_discovery_result_t br;
    mesh_discovery_result(a, &ar);
    mesh_discovery_result(b, &br);
    if (ar.median_snr_x4 != br.median_snr_x4) {
        return ar.median_snr_x4 > br.median_snr_x4;
    }
    return ar.median_rssi > br.median_rssi;
}
unsigned mesh_discovery_rank(const mesh_discovery_t *scan, uint8_t out[MESH_DISCOVERY_MAX])
{
    if (!scan || !out) {
        return 0;
    }
    for (unsigned i = 0; i < scan->count; i++) {
        unsigned j = i;
        while (j && better(&scan->entries[i], &scan->entries[out[j - 1]])) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = (uint8_t)i;
    }
    return scan->count;
}
bool mesh_discovery_config(const mesh_discovery_entry_t *e, const mesh_config_t *latest, mesh_config_t *out)
{
    if (!e || !latest || !out || e->target.kind == MESH_DISCOVERY_CURRENT || !e->result.packets ||
        e->target.radio.region != latest->region) {
        return false;
    }
    const mesh_config_t *c = &e->config;
    *out = *latest;
    out->region = c->region;
    out->use_preset = c->use_preset;
    memcpy(out->preset, c->preset, sizeof out->preset);
    memcpy(out->community_profile, c->community_profile, sizeof out->community_profile);
    out->bandwidth_hz = c->bandwidth_hz;
    out->spread_factor = c->spread_factor;
    out->coding_rate = c->coding_rate;
    out->slot = c->slot;
    out->override_freq_hz = c->override_freq_hz;
    memcpy(out->channels, c->channels, sizeof out->channels);
    out->position_enabled = out->telemetry_enabled = out->beacon_enabled = false;
    memset(out->beacon_binding, 0, sizeof out->beacon_binding);
    for (unsigned i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        out->channels[i].position_precision = 0;
    }
    mesh_config_reprepare(out);
    return mesh_config_frequency_hz(out) == e->target.radio.freq_hz;
}
