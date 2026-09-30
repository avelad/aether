/*
 * A whole frame, on the air and off again — the second half of M1's gate.
 *
 * The round trip here is not the point on its own; the pieces underneath are
 * each pinned to the firmware or to a published vector by their own tests. What
 * this file checks is the composition: that the header's channel hash comes
 * from the key actually used, that a receiver walks colliding hashes rather
 * than trusting the first, that a wrong key is rejected, and that decryption is
 * not done in place on a buffer another channel still needs.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_msg.h"

static int fails;

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                     \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
            fails++;                                                          \
        }                                                                     \
    } while (0)

static mesh_channel_t make_channel(const char *name, const uint8_t *psk, size_t n)
{
    mesh_channel_t ch;
    memset(&ch, 0, sizeof ch);
    ch.preset_name = "LongFast";        /* what an empty name resolves to */
    snprintf(ch.name, sizeof ch.name, "%s", name);
    memcpy(ch.psk, psk, n);
    ch.psk_len = n;
    ch.enabled = true;
    mesh_channel_prepare(&ch);
    return ch;
}

/* The gate: a text message goes out and comes back. */
static void test_text_round_trip(void)
{
    printf("frame: a text message, out and back\n");

    const uint8_t aq[] = {0x01};
    mesh_channel_t ch = make_channel("", aq, 1);      /* the default channel */
    CHECK(ch.key_len == 16, "default channel should be AES-128");

    const char *text = "Estoy en el collado, viento fuerte";
    mesh_header_t hdr = {
        .to = MESH_NODE_BROADCAST, .from = 0x336A1B2Cu, .id = 0x11223344u,
        .hop_limit = 3, .hop_start = 3, .want_ack = false,
    };
    mesh_data_t data = {
        .portnum = MESH_PORT_TEXT_MESSAGE,
        .payload = (const uint8_t *)text,
        .payload_len = strlen(text),
    };

    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t n = mesh_msg_build(&ch, &hdr, &data, frame, sizeof frame);
    CHECK(n > MESH_HEADER_LEN, "build produced nothing");

    /* The header must carry the hash of the key we encrypted under, whatever
     * the caller put in the struct. */
    CHECK(frame[13] == ch.hash, "header channel byte %02x != channel hash %02x",
          frame[13], ch.hash);

    /* And the text must NOT be readable in the frame. */
    CHECK(memmem(frame, n, "collado", 7) == NULL,
          "the message went out in the clear");

    uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
    mesh_msg_t got;
    CHECK(mesh_msg_parse(frame, n, &ch, 1, scratch, sizeof scratch, &got),
          "parse rejected a frame we just built");
    CHECK(got.channel == 0, "wrong channel index %d", got.channel);
    CHECK(got.header.from == 0x336A1B2Cu && got.header.id == 0x11223344u,
          "header did not survive");
    CHECK(got.header.hop_limit == 3 && got.header.hop_start == 3, "hops lost");
    CHECK(got.data.portnum == MESH_PORT_TEXT_MESSAGE, "portnum lost");
    CHECK(got.data.payload_len == strlen(text) &&
          memcmp(got.data.payload, text, strlen(text)) == 0,
          "the message did not survive the round trip");
}

/* The key is what decides, so a channel with the right hash and the wrong key
 * must be refused. */
static void test_wrong_key_rejected(void)
{
    printf("frame: a channel with the wrong key does not claim the frame\n");

    const uint8_t aq[] = {0x01};
    mesh_channel_t sender = make_channel("", aq, 1);

    const char *text = "coordenadas 40.4168 -3.7038 altitud 667 metros";
    mesh_header_t hdr = {.to = MESH_NODE_BROADCAST, .from = 7, .id = 99};
    mesh_data_t data = {.portnum = MESH_PORT_TEXT_MESSAGE,
                        .payload = (const uint8_t *)text,
                        .payload_len = strlen(text)};
    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t n = mesh_msg_build(&sender, &hdr, &data, frame, sizeof frame);
    CHECK(n > 0, "build failed");

    /* A receiver holding a different key. Force its hash to match so the
     * decrypt is actually attempted — otherwise the hint would skip it and the
     * test would prove nothing. */
    uint8_t other_psk[16];
    memset(other_psk, 0x77, sizeof other_psk);
    mesh_channel_t wrong = make_channel("", other_psk, sizeof other_psk);
    wrong.hash = sender.hash;

    uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
    mesh_msg_t got;
    CHECK(!mesh_msg_parse(frame, n, &wrong, 1, scratch, sizeof scratch, &got),
          "a channel with the wrong key accepted the frame");
    CHECK(got.channel == -1, "a rejected frame left a channel index behind");
    CHECK(got.data.payload_len == 0, "a rejected frame left a payload behind");
}

/* A frame captured off the air, byte for byte: a stock T-Deck (firmware
 * 2.7.26) sending "Aether fixture 1" on SFNarrow, received by the V1 on
 * 2026-09-30. The channel is named "SFNarrow" with the public default key, so
 * nothing here is secret. Round trips through our own writer cannot catch a
 * codec change that stays self-consistent; this can. */
static void test_captured_frame(void)
{
    printf("frame: one captured off the air decodes byte for byte\n");

    static const uint8_t air[] = {
        0xff, 0xff, 0xff, 0xff, 0x2b, 0x70, 0x18, 0x0f, 0x89, 0x1b, 0xa1, 0xbc,
        0x84, 0x20, 0x00, 0x2b, 0x0e, 0x89, 0xeb, 0xf2, 0xa9, 0x5b, 0x04, 0x69,
        0x01, 0x03, 0xff, 0x84, 0x3c, 0x83, 0x0e, 0xda, 0x13, 0x9b, 0x49, 0xb6,
        0x99, 0x88,
    };
    const uint8_t aq[] = {0x01};
    mesh_channel_t ch = make_channel("SFNarrow", aq, 1);
    CHECK(ch.hash == 0x20, "SFNarrow + default key should hash to 0x20, got 0x%02x", ch.hash);

    uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
    mesh_msg_t got;
    CHECK(mesh_msg_parse(air, sizeof air, &ch, 1, scratch, sizeof scratch, &got),
          "the captured frame did not decode");
    CHECK(got.channel == 0, "decoded on the wrong channel");
    CHECK(got.header.from == 0x0f18702bu && got.header.to == MESH_NODE_BROADCAST &&
          got.header.id == 0xbca11b89u, "header: from %08x to %08x id %08x",
          (unsigned)got.header.from, (unsigned)got.header.to, (unsigned)got.header.id);
    CHECK(got.header.hop_limit == 4 && got.header.hop_start == 4, "hops %u/%u",
          got.header.hop_limit, got.header.hop_start);
    CHECK(got.data.portnum == MESH_PORT_TEXT_MESSAGE, "port %u", (unsigned)got.data.portnum);
    CHECK(got.data.payload_len == 16 && !memcmp(got.data.payload, "Aether fixture 1", 16),
          "text %.*s", (int)got.data.payload_len, (const char *)got.data.payload);

    uint8_t other[16];
    memset(other, 0x77, sizeof other);
    mesh_channel_t wrong = make_channel("SFNarrow", other, sizeof other);
    wrong.hash = ch.hash;
    CHECK(!mesh_msg_parse(air, sizeof air, &wrong, 1, scratch, sizeof scratch, &got),
          "a wrong key accepted the captured frame");
}

/* Hashes collide by design — one byte, eight slots. The receiver must keep
 * trying, and must not have destroyed the ciphertext on the first attempt. */
static void test_hash_collision(void)
{
    printf("frame: a colliding hash does not stop the search\n");

    const uint8_t aq[] = {0x01};
    mesh_channel_t real = make_channel("", aq, 1);

    uint8_t decoy_psk[16];
    memset(decoy_psk, 0x33, sizeof decoy_psk);
    mesh_channel_t decoy = make_channel("", decoy_psk, sizeof decoy_psk);
    decoy.hash = real.hash;                /* forced collision */

    const char *text = "nos vemos en el refugio a las siete de la tarde";
    mesh_header_t hdr = {.to = MESH_NODE_BROADCAST, .from = 42, .id = 4242};
    mesh_data_t data = {.portnum = MESH_PORT_TEXT_MESSAGE,
                        .payload = (const uint8_t *)text,
                        .payload_len = strlen(text)};
    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t n = mesh_msg_build(&real, &hdr, &data, frame, sizeof frame);

    /* The decoy is tried FIRST and fails; the real channel must still work.
     * If the parser decrypted in place, the second attempt would see rubbish. */
    mesh_channel_t list[2] = {decoy, real};
    uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
    mesh_msg_t got;
    CHECK(mesh_msg_parse(frame, n, list, 2, scratch, sizeof scratch, &got),
          "the real channel was not reached past a colliding decoy");
    CHECK(got.channel == 1, "claimed by channel %d, expected 1", got.channel);
    CHECK(got.data.payload_len == strlen(text) &&
          memcmp(got.data.payload, text, strlen(text)) == 0,
          "the payload was corrupted by the failed first attempt");
}

static void test_sparse_slots(void)
{
    const uint8_t aq[] = {0x01};
    mesh_channel_t slots[MESH_CHANNEL_SLOTS] = {0};
    slots[0] = make_channel("Primary", aq, 1);
    slots[3] = make_channel("Group", aq, 1);
    const char *text = "slot three";
    mesh_header_t hdr = {.to = MESH_NODE_BROADCAST, .from = 42, .id = 44};
    mesh_data_t data = {.portnum = MESH_PORT_TEXT_MESSAGE,
                        .payload = (const uint8_t *)text, .payload_len = strlen(text)};
    uint8_t frame[MESH_MAX_LORA_LEN], scratch[MESH_MAX_PAYLOAD_LEN];
    const size_t n = mesh_msg_build(&slots[3], &hdr, &data, frame, sizeof frame);
    mesh_msg_t got;
    CHECK(n > 0 && mesh_msg_parse(frame, n, slots, MESH_CHANNEL_SLOTS,
                                  scratch, sizeof scratch, &got), "sparse slot did not decode");
    CHECK(got.channel == 3, "sparse slot became %d instead of 3", got.channel);
}

/* A disabled channel is not a channel. */
static void test_disabled_and_edges(void)
{
    printf("frame: disabled channels, short frames, tight buffers\n");

    const uint8_t aq[] = {0x01};
    mesh_channel_t ch = make_channel("", aq, 1);
    mesh_header_t hdr = {.to = MESH_NODE_BROADCAST, .from = 1, .id = 2};
    mesh_data_t data = {.portnum = MESH_PORT_TEXT_MESSAGE,
                        .payload = (const uint8_t *)"hola", .payload_len = 4};
    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t n = mesh_msg_build(&ch, &hdr, &data, frame, sizeof frame);

    uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
    mesh_msg_t got;

    mesh_channel_t off = ch;
    off.enabled = false;
    CHECK(!mesh_msg_parse(frame, n, &off, 1, scratch, sizeof scratch, &got),
          "a disabled channel claimed a frame");

    CHECK(!mesh_msg_parse(frame, MESH_HEADER_LEN - 1, &ch, 1, scratch,
                          sizeof scratch, &got),
          "a frame shorter than a header was parsed");

    /* Header and nothing else: legal, but there is no Data to return. */
    CHECK(!mesh_msg_parse(frame, MESH_HEADER_LEN, &ch, 1, scratch,
                          sizeof scratch, &got),
          "an empty frame produced a Data");

    /* Build into a buffer that cannot hold the result. */
    uint8_t tiny[MESH_HEADER_LEN + 2];
    CHECK(mesh_msg_build(&ch, &hdr, &data, tiny, sizeof tiny) == 0,
          "build overran a buffer it did not fit in");
    CHECK(mesh_msg_build(&ch, &hdr, &data, frame, MESH_HEADER_LEN - 1) == 0,
          "build accepted a buffer smaller than the header");

    /* A scratch buffer too small for the payload must refuse, not truncate. */
    CHECK(!mesh_msg_parse(frame, n, &ch, 1, scratch, 2, &got),
          "parse accepted a scratch buffer smaller than the payload");
}

/* A malformed PSK must leave the channel unusable, not half-configured with a
 * stale key and a fresh name. */
static void test_prepare_failure(void)
{
    printf("frame: a bad PSK disables the channel rather than half-setting it\n");

    /* First, the rule that decides the hash. An empty stored name is NOT
     * hashed empty: it resolves to the preset, exactly as Channels::getName()
     * does, and getting this wrong makes every default-channel message from
     * every other node look like a hash miss. */
    mesh_channel_t def;
    memset(&def, 0, sizeof def);
    def.preset_name = "LongFast";
    def.enabled = true;
    def.psk[0] = 0x01; def.psk_len = 1;
    mesh_channel_prepare(&def);
    CHECK(strcmp(mesh_channel_effective_name(&def), "LongFast") == 0,
          "an empty name should resolve to the preset, got \"%s\"",
          mesh_channel_effective_name(&def));
    CHECK(def.hash == mesh_channel_hash("LongFast", def.key, def.key_len),
          "the default channel hashed something other than its preset name");
    CHECK(def.hash != mesh_channel_hash("", def.key, def.key_len),
          "the default channel hashed the empty string");

    /* No preset and no name is a custom modem config, which the firmware calls
     * "Custom" and hashes as such. */
    mesh_channel_t custom;
    memset(&custom, 0, sizeof custom);
    custom.enabled = true;
    custom.psk[0] = 0x01; custom.psk_len = 1;
    mesh_channel_prepare(&custom);
    CHECK(strcmp(mesh_channel_effective_name(&custom), "Custom") == 0,
          "no name and no preset should be \"Custom\", got \"%s\"",
          mesh_channel_effective_name(&custom));

    /* A stored name always wins over the preset. */
    mesh_channel_t named = make_channel("SFNarrow", (const uint8_t[]){0x01}, 1);
    CHECK(strcmp(mesh_channel_effective_name(&named), "SFNarrow") == 0,
          "a stored name must win over the preset name");

    const uint8_t aq[] = {0x01};
    mesh_channel_t ch = make_channel("Ruta", aq, 1);
    CHECK(ch.enabled && ch.key_len == 16, "setup");
    const uint8_t old_hash = ch.hash;

    ch.psk_len = MESH_KEY_MAX + 1;             /* impossible length */
    CHECK(!mesh_channel_prepare(&ch), "an over-long PSK was accepted");
    CHECK(!ch.enabled, "a channel with a bad PSK stayed enabled");
    CHECK(ch.key_len == 0 && ch.hash == 0,
          "a bad PSK left a stale key or hash behind (was %02x)", old_hash);
}

int main(void)
{
    printf("mesh_msg: whole frames\n");
    test_text_round_trip();
    test_captured_frame();
    test_wrong_key_rejected();
    test_hash_collision();
    test_sparse_slots();
    test_disabled_and_edges();
    test_prepare_failure();

    if (fails) {
        printf("mesh_msg: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_msg: all checks passed\n");
    return 0;
}
