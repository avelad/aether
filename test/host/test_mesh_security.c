#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mesh_security.h"
#include "mesh_pkc.h"
#include "mesh_config.h"
#include "mesh_profiles.h"
#include "mesh_nodedb.h"
#include "mesh_msgs.h"
#include "mesh_crypt.h"
#include "mesh_url.h"
#include "mesh_security_vectors.h"

/* This suite exercises invitation bytes, not a hardware radio. */
bool board_lora_prepare_region(uint8_t region)
{
    return region != 0;
}
bool board_lora_supports_frequency(uint32_t hz, uint32_t bw)
{
    return hz && bw;
}
bool board_lora_supports_bandwidth(uint32_t hz, uint32_t bw)
{
    return hz && bw;
}

static bool fail_identity_save;
static unsigned identity_saves;
static mesh_config_t saved_identity;
bool mesh_config_save(mesh_config_t *cfg)
{
    identity_saves++;
    if (fail_identity_save) {
        return false;
    }
    saved_identity = *cfg;
    return true;
}

static void identity_storage(void)
{
    mesh_config_t cfg, before;
    mesh_config_defaults(&cfg, 0x10203040);
    cfg.has_pkc_key = true;
    memcpy(cfg.pkc_private, V_PRIVATE, 32);
    before = cfg;
    fail_identity_save = true;
    assert(!mesh_config_ensure_identity(&cfg));
    assert(!memcmp(&cfg, &before, sizeof cfg));
    fail_identity_save = false;
    assert(mesh_config_ensure_identity(&cfg));
    assert(cfg.node_num == V_NODE && saved_identity.node_num == V_NODE);
    assert(cfg.previous_node_num == 0x10203040 && !memcmp(cfg.pkc_private, V_PRIVATE, 32));
    unsigned writes = identity_saves;
    assert(mesh_config_ensure_identity(&cfg));
    assert(identity_saves == writes);
    mesh_config_defaults(&cfg, 0);
    before = cfg;
    /* The host test intentionally has no entropy source for new keys. */
    assert(!mesh_config_ensure_identity(&cfg));
    assert(!memcmp(&cfg, &before, sizeof cfg));
}

static void signing(void)
{
    mesh_header_t h = {
        .from = V_NODE, .id = 0x12345678, .to = MESH_NODE_BROADCAST, .hop_start = 3, .hop_limit = 3};
    mesh_data_t d = {.portnum = 1,
        .payload = V_PAYLOAD,
        .payload_len = sizeof V_PAYLOAD,
        .request_id = 0x99887766,
        .reply_id = 0x44332211,
        .emoji = 1,
        .has_bitfield = true,
        .bitfield = 3,
        .want_response = true,
        .signature = V_SIGNATURE,
        .signature_len = 64};
    uint8_t signature[64];
    assert(mesh_sign(V_PRIVATE, &h, &d, V_RANDOM, signature));
    assert(!memcmp(signature, V_SIGNATURE, 64));
    assert(mesh_verify(V_PUBLIC, &h, &d));
    /* RFC 8032 requires S < L: adding L must not produce a second valid encoding. */
    const uint8_t order[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde,
        0xf9, 0xde, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
    uint8_t malleable[64];
    memcpy(malleable, V_SIGNATURE, 64);
    unsigned carry = 0;
    for (size_t i = 0; i < 32; i++) {
        unsigned sum = malleable[32 + i] + order[i] + carry;
        malleable[32 + i] = (uint8_t)sum;
        carry = sum >> 8;
    }
    d.signature = malleable;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.signature = V_SIGNATURE;
    uint8_t weak[32] = {0};
    assert(!mesh_verify(weak, &h, &d));
    weak[0] = 1;
    assert(!mesh_verify(weak, &h, &d));

    h.to--;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    h.to++;
    h.from--;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    h.from++;
    h.id--;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    h.id++;
    d.portnum++;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.portnum--;
    d.request_id++;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.request_id--;
    d.reply_id++;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.reply_id--;
    d.emoji = 0;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.emoji = 1;
    d.bitfield = 1;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.bitfield = 3;
    d.has_bitfield = false;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.has_bitfield = true;
    d.want_response = false;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.want_response = true;
    d.payload_len--;
    assert(!mesh_verify(V_PUBLIC, &h, &d));
    d.payload_len++;
    h.hop_limit = 1;
    h.next_hop = 55;
    h.relay_node = 22;
    assert(mesh_verify(V_PUBLIC, &h, &d));
    uint8_t wire[255];
    size_t n = mesh_data_encode(&d, wire, sizeof wire);
    assert(n);
    mesh_data_t parsed;
    assert(mesh_data_decode(wire, n, &parsed));
    assert(mesh_verify(V_PUBLIC, &h, &parsed));
    wire[n - 1] ^= 1;
    assert(mesh_data_decode(wire, n, &parsed));
    assert(!mesh_verify(V_PUBLIC, &h, &parsed));
    const uint8_t malformed[] = {0x52, 1, 0};
    assert(!mesh_data_decode(malformed, sizeof malformed, &parsed));
    assert(!mesh_should_sign(MESH_SIGNATURE_COMPATIBLE, false, &h, &d));
    assert(mesh_should_sign(MESH_SIGNATURE_BALANCED, false, &h, &d));
    assert(!mesh_should_sign(MESH_SIGNATURE_BALANCED, true, &h, &d));
    assert(mesh_signature_required(MESH_SIGNATURE_STRICT, false, false, 1));
    assert(!mesh_signature_required(MESH_SIGNATURE_STRICT, true, false, 1));
    assert(!mesh_signature_required(MESH_SIGNATURE_STRICT, false, true, 1));
    assert(!mesh_signature_required(MESH_SIGNATURE_STRICT, false, false, 70));
    assert(!mesh_signature_required(MESH_SIGNATURE_STRICT, false, false, 5));
    assert(!mesh_signature_required(MESH_SIGNATURE_STRICT, false, false, 12));
}

static void aead(void)
{
    const uint32_t from = V_NODE, to = MESH_NODE_BROADCAST, id = 0x12345678;
    uint8_t out[255], plain[255];
    assert(mesh_crypt_ccm(true, V_CHANNEL_KEY, 16, from, to, id, V_PLAIN, sizeof V_PLAIN, out, sizeof out));
    assert(!memcmp(out, V_CHANNEL_CCM, sizeof V_CHANNEL_CCM));
    assert(mesh_crypt_ccm(
        false, V_CHANNEL_KEY, 16, from, to, id, V_CHANNEL_CCM, sizeof V_CHANNEL_CCM, plain, sizeof plain));
    assert(!memcmp(plain, V_PLAIN, sizeof V_PLAIN));
    assert(
        mesh_crypt_ccm(true, V_CHANNEL_KEY256, 32, from, to, id, V_PLAIN, sizeof V_PLAIN, out, sizeof out));
    assert(!memcmp(out, V_CHANNEL_CCM256, sizeof V_CHANNEL_CCM256));
    assert(!mesh_crypt_ccm(false, V_CHANNEL_KEY, 16, from, to - 1, id, V_CHANNEL_CCM, sizeof V_CHANNEL_CCM,
        plain, sizeof plain));
    assert(!mesh_crypt_ccm(false, V_CHANNEL_KEY, 16, from - 1, to, id, V_CHANNEL_CCM, sizeof V_CHANNEL_CCM,
        plain, sizeof plain));
    memcpy(out, V_CHANNEL_CCM, sizeof V_CHANNEL_CCM);
    out[1] ^= 1;
    assert(!mesh_crypt_ccm(
        false, V_CHANNEL_KEY, 16, from, to, id, out, sizeof V_CHANNEL_CCM, plain, sizeof plain));
    mesh_channel_t ch = {.enabled = true, .psk_len = 16, .use_aead = true, .preset_name = "LongFast"};
    memcpy(ch.psk, V_CHANNEL_KEY, 16);
    assert(mesh_channel_prepare(&ch));
    const uint8_t expected_hash = mesh_channel_hash("LongFast", V_CHANNEL_KEY, 16) ^ 0xAE;
    assert(ch.hash == expected_hash);
    mesh_header_t h = {.from = from, .to = to, .id = id};
    mesh_data_t d = {.portnum = 1, .payload = (const uint8_t *)"Hello", .payload_len = 5};
    size_t n = mesh_msg_build(&ch, &h, &d, out, sizeof out);
    assert(n == 16 + sizeof V_CHANNEL_CCM);
    assert(!memcmp(out + 16, V_CHANNEL_CCM, sizeof V_CHANNEL_CCM));
    mesh_msg_t msg;
    assert(mesh_msg_parse(out, n, &ch, 1, plain, sizeof plain, &msg));
    ch.use_aead = false;
    assert(mesh_channel_prepare(&ch));
    assert(!mesh_msg_parse(out, n, &ch, 1, plain, sizeof plain, &msg));
    memset(&ch, 0, sizeof ch);
    ch.enabled = true;
    ch.use_aead = true;
    assert(!mesh_channel_prepare(&ch));
}

static void proofs(void)
{
    uint8_t routing[255];
    memcpy(routing, V_ROUTING, sizeof V_ROUTING);
    size_t n = sizeof V_ROUTING;
    assert(mesh_ack_attach(V_SHARED, V_ACK_FROM, V_NODE, 0x12345678, routing, &n, sizeof routing));
    assert(n == sizeof V_ROUTING_PROVEN && !memcmp(routing, V_ROUTING_PROVEN, n));
    assert(mesh_ack_verify(V_SHARED, V_ACK_FROM, V_NODE, 0x12345678, routing, n) == MESH_ACK_VALID);
    assert(mesh_ack_verify(NULL, V_ACK_FROM, V_NODE, 0x12345678, routing, n) == MESH_ACK_NO_KEY);
    assert(mesh_ack_verify(V_SHARED, V_ACK_FROM, V_NODE, 0x12345679, routing, n) == MESH_ACK_INVALID);
    assert(mesh_ack_verify(V_SHARED, V_ACK_FROM + 1, V_NODE, 0x12345678, routing, n) == MESH_ACK_INVALID);
    assert(mesh_ack_verify(V_SHARED, V_ACK_FROM, V_NODE, 0x12345678, V_ROUTING, sizeof V_ROUTING) ==
           MESH_ACK_ABSENT);
    routing[n - 1] ^= 1;
    assert(mesh_ack_verify(V_SHARED, V_ACK_FROM, V_NODE, 0x12345678, routing, n) == MESH_ACK_INVALID);
    routing[n - 1] ^= 1;
    memcpy(routing + n, routing + n - 10, 10);
    assert(mesh_ack_verify(V_SHARED, V_ACK_FROM, V_NODE, 0x12345678, routing, n + 10) == MESH_ACK_INVALID);
    /* Move the proof before the unknown field; the exact remaining bytes stay unchanged. */
    memcpy(routing, V_ROUTING_PROVEN, 2);
    memcpy(routing + 2, V_ROUTING_PROVEN + sizeof V_ROUTING, 10);
    memcpy(routing + 12, V_ROUTING + 2, sizeof V_ROUTING - 2);
    assert(mesh_ack_verify(V_SHARED, V_ACK_FROM, V_NODE, 0x12345678, routing, n) == MESH_ACK_VALID);
}

static void configuration(void)
{
    assert(mesh_node_id(V_PUBLIC) == V_NODE);
    mesh_config_t cfg, loaded;
    mesh_config_defaults(&cfg, 0x10203040);
    cfg.has_pkc_key = true;
    memcpy(cfg.pkc_private, V_PRIVATE, 32);
    assert(mesh_config_adopt_identity(&cfg, V_PUBLIC));
    assert(cfg.node_num == V_NODE);
    assert(cfg.previous_node_num == 0x10203040 && !memcmp(cfg.pkc_private, V_PRIVATE, 32));
    assert(!strcmp(cfg.short_name, "558c"));
    assert(mesh_config_adopt_identity(&cfg, V_PUBLIC));
    assert(cfg.previous_node_num == 0x10203040);
    cfg.signature_policy = MESH_SIGNATURE_STRICT;
    cfg.channels[0].use_aead = true;
    mesh_config_reprepare(&cfg);
    char text[8192];
    mesh_config_t names;
    assert(mesh_config_parse("long = 12345678901234567890123ñ\n", &names, NULL));
    assert(strlen(names.long_name) == 23 && !strcmp(names.long_name, "12345678901234567890123"));
    assert(mesh_config_parse("long = 12345678901234567890🧭\n", &names, NULL));
    assert(strlen(names.long_name) == 24 && !strcmp(names.long_name, "12345678901234567890🧭"));
    mesh_nodedb_clear();
    mesh_nodedb_heard(V_NODE, 1800000000, -80, 3, 0);
    mesh_nodedb_set_user(V_NODE, "123456789012345678901🧭", "VP", 0);
    assert(!strcmp(mesh_nodedb_find(V_NODE)->long_name, "123456789012345678901"));
    assert(mesh_config_format(&cfg, text, sizeof text));
    assert(mesh_config_parse(text, &loaded, NULL));
    assert(loaded.signature_policy == 2 && loaded.channels[0].use_aead);
    char link[MESH_URL_MAX];
    assert(mesh_url_encode(&cfg, false, link, sizeof link));
    mesh_url_t u;
    assert(mesh_url_decode(link, &u) && u.channels[0].use_aead);
    /* Literal ChannelSet: PSK alias 1, name Private, use_aead field 8. */
    assert(mesh_url_decode("https://meshtastic.org/e/#Cg4SAQEaB1ByaXZhdGVAAQ?add=true", &u) &&
           u.channels[0].use_aead);
    assert(!mesh_url_decode("https://meshtastic.org/e/#CgJAAQ?add=true", &u));
    mesh_profiles_clear();
    mesh_config_t other = cfg;
    snprintf(other.preset, sizeof other.preset, "MediumFast");
    mesh_config_reprepare(&other);
    assert(mesh_profiles_switch(&cfg, &other));
    assert(mesh_profiles_format(text, sizeof text));
    assert(mesh_profiles_parse(text));
    mesh_config_t restored;
    assert(mesh_profiles_activate(mesh_config_profile_id(&cfg), &other, &restored));
    assert(mesh_profiles_switch(&other, &restored) && restored.channels[0].use_aead);

    /* Published default and cleartext have the same privacy ceiling. */
    assert(mesh_channel_position_precision(&cfg.channels[0], 32) == 15);
    cfg.channels[0].psk_len = 0;
    assert(mesh_channel_position_precision(&cfg.channels[0], 32) == 15);
    cfg.channels[0].psk_len = 32;
    memset(cfg.channels[0].psk, 0x42, 32);
    assert(mesh_channel_position_precision(&cfg.channels[0], 32) == 32);
    mesh_nodedb_clear();
    mesh_nodedb_heard(V_NODE, 1800000000, -80, 3, 0);
    mesh_nodedb_set_pkc(V_NODE, V_PUBLIC);
    assert(mesh_nodedb_set_signer(V_NODE));
    assert(mesh_nodedb_format(text, sizeof text));
    assert(mesh_nodedb_parse(text, NULL) == 1 && mesh_nodedb_find(V_NODE)->xeddsa_signer);
    mesh_msgs_clear();
    mesh_conv_t conv = {.dm = true, .node = V_ACK_FROM};
    mesh_hist_t *m = mesh_msgs_add_tx(&conv, 0x12345678, 1800000000, "au:1:1 literal");
    assert(m);
    assert(mesh_msgs_set_ack_proof(m->id, MESH_ACK_VALID));
    assert(mesh_msgs_format(text, sizeof text));
    mesh_msgs_parse(text, NULL);
    m = mesh_msgs_at(0);
    assert(m && m->ack_proof == MESH_ACK_VALID && !strcmp(m->text, "au:1:1 literal"));
}

int main(void)
{
    identity_storage();
    signing();
    aead();
    proofs();
    configuration();
    puts(
        "mesh security: independent OpenSSL signatures/CCM, HMAC, identity, tampering, policy and "
        "persistence passed");
    return 0;
}
