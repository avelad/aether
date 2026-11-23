#include "mesh_beacon.h"
#include "mesh_presets.h"
#include "mesh_utf8.h"
#include "mbedtls/sha256.h"
#include <string.h>

bool mesh_beacon_offer(const mesh_config_t *cfg, uint8_t channel, mesh_beacon_t *out)
{
    /* An absent offer_preset means the region's default preset, not the
     * receiver's current custom modem (mesh_beacon.proto at 8d0ed0c1). */
    if (!cfg || !out || !cfg->use_preset || channel >= MESH_CHANNEL_SLOTS ||
        !cfg->channels[channel].enabled || !cfg->channels[0].enabled ||
        cfg->channels[channel].psk_len > MESH_KEY_MAX) {
        return false;
    }
    memset(out, 0, sizeof *out);
    out->region = cfg->region ? cfg->region : MESH_REGION_EU_868;
    const uint32_t bw = mesh_config_bandwidth_hz(cfg);
    const uint32_t freq = mesh_config_frequency_hz(cfg);
    const uint32_t slots = mesh_region_slot_count((uint8_t)out->region, bw);
    if (!freq || !slots) {
        return false;
    }
    for (uint32_t slot = 1; slot <= slots && slot <= UINT8_MAX; slot++) {
        if (mesh_region_freq_hz((uint8_t)out->region, bw, (uint8_t)slot) == freq) {
            out->slot = slot;
            break;
        }
    }
    if (!out->slot) {
        return false;
    }
    if (cfg->use_preset) {
        const mesh_preset_t *preset = mesh_preset_by_name(cfg->preset);
        if (!preset || preset->modem_enum < 0 || !mesh_region_preset_allowed((uint8_t)out->region, preset)) {
            return false;
        }
        out->has_preset = true;
        out->preset = (uint32_t)preset->modem_enum;
    }
    out->has_channel = true;
    out->channel = cfg->channels[channel];
    mesh_utf8_copy(
        out->channel.name, sizeof out->channel.name, mesh_channel_effective_name(&cfg->channels[channel]));
    mesh_utf8_copy(out->message, MESH_BEACON_TX_MESSAGE_MAX, cfg->beacon_message);
    return true;
}

size_t mesh_beacon_encode(const mesh_beacon_t *b, uint8_t *out, size_t cap)
{
    if (!b || !out || !b->has_channel || !b->region || !b->slot || b->channel.psk_len > MESH_KEY_MAX ||
        !memchr(b->message, 0, MESH_BEACON_TX_MESSAGE_MAX) ||
        !memchr(b->channel.name, 0, sizeof b->channel.name)) {
        return 0;
    }
    uint8_t channel[64];
    mesh_pb_writer_t cw;
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&cw, channel, sizeof channel);
    if (b->channel.psk_len) {
        mesh_pb_put_bytes(&cw, 2, b->channel.psk, b->channel.psk_len);
    }
    if (b->channel.name[0]) {
        mesh_pb_put_bytes(&cw, 3, (const uint8_t *)b->channel.name, strlen(b->channel.name));
    }
    if (b->channel.use_aead) {
        mesh_pb_put_varint(&cw, 8, 1);
    }
    if (!mesh_pb_writer_ok(&cw)) {
        return 0;
    }
    mesh_pb_writer_init(&w, out, cap);
    if (b->message[0]) {
        mesh_pb_put_bytes(&w, 1, (const uint8_t *)b->message, strlen(b->message));
    }
    mesh_pb_put_bytes(&w, 2, channel, cw.len);
    mesh_pb_put_varint(&w, 3, b->region);
    if (b->has_preset) {
        mesh_pb_put_varint(&w, 4, b->preset); /* zero is a present LONG_FAST */
    }
    mesh_pb_put_varint(&w, 5, b->slot);
    return mesh_pb_writer_ok(&w) ? w.len : 0;
}

bool mesh_beacon_binding(const mesh_config_t *cfg, uint8_t channel, uint8_t out[32])
{
    mesh_beacon_t offer;
    if (!out || !mesh_beacon_offer(cfg, channel, &offer)) {
        return false;
    }
    offer.message[0] = '\0';
    uint8_t material[256];
    uint8_t encoded[128];
    const size_t len = mesh_beacon_encode(&offer, encoded, sizeof encoded);
    if (!len) {
        return false;
    }
    const mesh_channel_t *transport = &cfg->channels[0];
    if (transport->psk_len > MESH_KEY_MAX) {
        return false;
    }
    const char *name = mesh_channel_effective_name(transport);
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, material, sizeof material);
    mesh_pb_put_bytes(&w, 1, encoded, len);
    mesh_pb_put_bytes(&w, 2, transport->psk, transport->psk_len);
    mesh_pb_put_bytes(&w, 3, (const uint8_t *)name, strlen(name));
    mesh_pb_put_varint(&w, 4, transport->use_aead);
    mesh_pb_put_varint(&w, 5, mesh_config_frequency_hz(cfg));
    mesh_pb_put_varint(&w, 6, mesh_config_bandwidth_hz(cfg));
    mesh_pb_put_varint(&w, 7, mesh_config_spread_factor(cfg));
    mesh_pb_put_varint(&w, 8, mesh_config_coding_rate(cfg));
    mesh_pb_put_varint(&w, 9, channel);
    const bool ok = mesh_pb_writer_ok(&w) && mbedtls_sha256(material, w.len, out, 0) == 0;
    memset(material, 0, sizeof material);
    return ok;
}

bool mesh_beacon_authorize(mesh_config_t *cfg)
{
    return cfg && mesh_beacon_binding(cfg, cfg->beacon_channel, cfg->beacon_binding);
}

bool mesh_beacon_authorized(const mesh_config_t *cfg)
{
    uint8_t binding[32];
    return cfg && mesh_beacon_binding(cfg, cfg->beacon_channel, binding) &&
           memcmp(binding, cfg->beacon_binding, sizeof binding) == 0;
}
