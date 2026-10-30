/*
 * Messages, and whether they arrived.
 *
 * M4's gate is one sentence — "a message with no ack is visibly
 * unacknowledged" — and it lives in the state machine below, so that is what
 * most of this file is about.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_msgs.h"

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

static const mesh_conv_t CH0 = {.dm = false, .channel = 0};
static const mesh_conv_t CH1 = {.dm = false, .channel = 1};
static const mesh_conv_t DM  = {.dm = true,  .node = 0x5A111D02u};

/* THE GATE. */
static void test_ack_states(void)
{
    printf("msgs: three outgoing states, because \"sent\" would be a lie\n");
    mesh_msgs_clear();

    mesh_hist_t *m = mesh_msgs_add_tx(&CH0, 0x1111u, 1000, "Yo subo a las 8");
    CHECK(m != NULL && m->state == MESH_MSG_SENDING, "ours starts as SENDING");
    CHECK(m->tries == 1, "the first attempt counts as a try, got %u", m->tries);

    CHECK(mesh_msgs_retried(0x1111u, 3) == 2, "second attempt");
    CHECK(m->state == MESH_MSG_SENDING, "still trying at attempt 2 of 3");

    CHECK(mesh_msgs_ack(0x1111u), "the ack was not matched");
    CHECK(m->state == MESH_MSG_DELIVERED, "an acked message must say delivered");

    /* A duplicate ack is ordinary mesh noise. It must not be an error and must
     * not make anything flicker. */
    CHECK(!mesh_msgs_ack(0x1111u), "a duplicate ack should report nothing to do");
    CHECK(m->state == MESH_MSG_DELIVERED, "a duplicate ack changed the state");

    /* And the one the gate is really about: retries run out. */
    mesh_hist_t *dead = mesh_msgs_add_tx(&CH0, 0x2222u, 1000, "Nos vemos arriba");
    mesh_msgs_retried(0x2222u, 3);
    CHECK(dead->state == MESH_MSG_SENDING, "still trying at 2 of 3");
    CHECK(mesh_msgs_retried(0x2222u, 3) == 3, "third attempt");
    CHECK(dead->state == MESH_MSG_UNACKED,
          "after the last attempt it must read as unacknowledged, not as a "
          "spinner that never stops");

    /* A late ack must not resurrect it: the screen already said it failed. */
    CHECK(!mesh_msgs_ack(0x2222u), "a late ack should not be accepted");
    CHECK(dead->state == MESH_MSG_UNACKED, "a late ack flipped the state back");
}

/* An ack is for OUR message. Somebody else's packet carrying the same id must
 * not be turned into a delivery report. */
static void test_ack_only_ours(void)
{
    printf("msgs: an ack only settles our own message\n");
    mesh_msgs_clear();

    mesh_msgs_add_rx(&CH0, 0x9999u, 0x3333u, 1000, 2, "hola");
    CHECK(!mesh_msgs_ack(0x3333u), "an ack matched somebody else's message");
    CHECK(mesh_msgs_at(0)->state == MESH_MSG_RECEIVED, "a received message changed state");
}

static void test_conversations(void)
{
    printf("msgs: channels and directs are separate threads\n");
    mesh_msgs_clear();

    mesh_msgs_add_rx(&CH0, 0xAAu, 1, 1000, 1, "canal cero");
    mesh_msgs_add_rx(&CH1, 0xAAu, 2, 1001, 1, "canal uno");
    mesh_msgs_add_rx(&DM,  0xAAu, 3, 1002, 5, "directo");
    CHECK(mesh_msgs_count() == 3, "count");

    CHECK(mesh_msgs_unread(&CH0) == 1, "channel 0 unread");
    CHECK(mesh_msgs_unread(&DM) == 1, "the direct unread");

    /* Opening one clears only that one. */
    mesh_msgs_mark_read(&CH0, 2000);
    CHECK(mesh_msgs_unread(&CH0) == 0, "opening did not clear the unread count");
    CHECK(mesh_msgs_unread(&CH1) == 1, "opening one conversation cleared another");

    /* Our own message is not unread to us. */
    mesh_msgs_add_tx(&CH0, 0xBBu, 3000, "mio");
    CHECK(mesh_msgs_unread(&CH0) == 0, "our own message counted as unread");

    /* Forgetting a conversation removes its messages and read mark only. */
    mesh_msgs_mark_read(&CH1, 4000);
    const uint32_t rev_before_forget = mesh_msgs_revision();
    CHECK(mesh_msgs_forget(&CH1) == 1, "forget should have removed one");
    CHECK(mesh_msgs_revision() != rev_before_forget, "forget must refresh conversation lists");
    const uint32_t rev_after_forget = mesh_msgs_revision();
    CHECK(mesh_msgs_forget(&CH1) == 0, "forgetting twice removes nothing");
    CHECK(mesh_msgs_revision() == rev_after_forget, "empty forget must not refresh lists");
    CHECK(mesh_msgs_count() == 3, "forget removed the wrong number");
    CHECK(mesh_msgs_unread(&DM) == 1, "forgetting a channel touched the direct");
    char saved[4096];
    CHECK(mesh_msgs_format(saved, sizeof saved) > 0, "forgotten history formats");
    CHECK(strstr(saved, "r c1 ") == NULL, "forget retained channel read mark");
    mesh_msgs_add_rx(&CH1, 0xAAu, 0xCCu, 3000, 1, "new channel");
    CHECK(mesh_msgs_unread(&CH1) == 1, "reused slot inherited old read mark");
}

static void test_ring(void)
{
    printf("msgs: a full history drops the oldest, not the newest\n");
    mesh_msgs_clear();
    for (uint32_t i = 0; i < MESH_MSGS_MAX + 10; i++) {
        char t[32];
        snprintf(t, sizeof t, "m%u", i);
        mesh_msgs_add_rx(&CH0, 0xAAu, i, 1000 + i, 1, t);
    }
    CHECK(mesh_msgs_count() == MESH_MSGS_MAX, "count is %d", mesh_msgs_count());
    CHECK(strcmp(mesh_msgs_at(0)->text, "m10") == 0,
          "the oldest survivor should be m10, got \"%s\"", mesh_msgs_at(0)->text);
    CHECK(mesh_msgs_at(MESH_MSGS_MAX - 1)->id == MESH_MSGS_MAX + 9,
          "the newest message was dropped instead of the oldest");
}

static void test_prune(void)
{
    printf("msgs: a month old and gone, unless the clock lied\n");
    mesh_msgs_clear();
    const uint32_t now = 100u * 24u * 3600u, day = 24u * 3600u;

    mesh_msgs_add_rx(&CH0, 0xAAu, 1, now - 2 * day,  1, "reciente");
    mesh_msgs_add_rx(&CH0, 0xAAu, 2, now - 40 * day, 1, "antiguo");
    CHECK(mesh_msgs_prune(now, MESH_MSG_STALE_S) == 1, "should have removed one");
    CHECK(mesh_msgs_count() == 1 && strcmp(mesh_msgs_at(0)->text, "reciente") == 0,
          "the wrong message was removed");

    /* Same trap as the node list, same answer: touch nothing. */
    mesh_msgs_clear();
    mesh_msgs_add_rx(&CH0, 0xAAu, 1, 5000000, 1, "futuro");
    CHECK(mesh_msgs_prune(1000, MESH_MSG_STALE_S) == 0,
          "a backwards clock emptied the history");
    CHECK(mesh_msgs_prune(999999999u, 0) == 0, "a cutoff of 0 must forget nothing");
}

/* The card. */
static void test_round_trip(void)
{
    printf("msgs: history survives a reboot, newlines and emoji included\n");
    mesh_msgs_clear();

    mesh_msgs_add_rx(&CH0, 0x5A111D02u, 0x11u, 1000, 2, "AGILA \xF0\x9F\x9A\x90 dice hola");
    /* A message with a newline in it. The keyboard has a newline key, so this
     * is not hypothetical, and a raw newline would split one message into two —
     * the second of which would fail to parse and vanish. */
    mesh_msgs_add_rx(&DM, 0x99u, 0x12u, 1001, 5, "linea uno\nlinea dos\\fin");
    mesh_hist_t *tx = mesh_msgs_add_tx(&CH0, 0x13u, 1002, "vale 👍");
    mesh_msgs_ack(0x13u);
    CHECK(tx->state == MESH_MSG_DELIVERED, "setup");

    char text[65536];
    const size_t n = mesh_msgs_format(text, sizeof text);
    CHECK(n > 0, "format produced nothing");

    int bad = -1;
    CHECK(mesh_msgs_parse(text, &bad) == 3, "expected 3 back");
    CHECK(bad == 0, "%d lines of our own output did not parse", bad);

    CHECK(strcmp(mesh_msgs_at(0)->text, "AGILA \xF0\x9F\x9A\x90 dice hola") == 0,
          "emoji did not survive: \"%s\"", mesh_msgs_at(0)->text);
    CHECK(strcmp(mesh_msgs_at(1)->text, "linea uno\nlinea dos\\fin") == 0,
          "the newline or the backslash did not survive: \"%s\"",
          mesh_msgs_at(1)->text);
    CHECK(mesh_msgs_at(1)->conv.dm, "the direct came back as a channel");
    CHECK(mesh_msgs_at(1)->conv.node == DM.node,
          "the direct's node came back as %08x, expected %08x",
          mesh_msgs_at(1)->conv.node, DM.node);
    CHECK(!mesh_msgs_at(0)->conv.dm && mesh_msgs_at(0)->conv.channel == 0,
          "the channel message came back as a direct");
    CHECK(mesh_msgs_at(2)->state == MESH_MSG_DELIVERED, "the delivered state was lost");
}

/* Nothing is retrying a message that was in flight when the device switched
 * off, so reloading it as SENDING would show a spinner that can never finish. */
static void test_sending_does_not_survive(void)
{
    printf("msgs: an in-flight message reloads as unacknowledged\n");
    mesh_msgs_clear();
    mesh_msgs_add_tx(&CH0, 0x77u, 1000, "en vuelo");

    char text[8192];
    mesh_msgs_format(text, sizeof text);
    mesh_msgs_parse(text, NULL);

    CHECK(mesh_msgs_at(0)->state == MESH_MSG_UNACKED,
          "a message left SENDING came back as SENDING — a spinner nothing "
          "will ever stop");
}

static void test_parse_hostile(void)
{
    printf("msgs: a hand-edited file loads what it can\n");
    const char *text =
        "# comment\n"
        "00000001 c0 000000aa 1000 0 1 2 bien\n"
        "nonsense\n"
        "00000002 x9 000000aa 1000 0 1 2 mala conversacion\n"
        "00000003 c0 000000aa 1000 9 1 2 estado imposible\n";
    int bad = -1;
    CHECK(mesh_msgs_parse(text, &bad) == 1, "expected 1 usable message");
    CHECK(bad == 3, "expected 3 rejected, got %d", bad);
    CHECK(strcmp(mesh_msgs_at(0)->text, "bien") == 0, "the good line was lost");
}

static void test_same_second_read(void)
{
    mesh_msgs_clear();
    mesh_msgs_add_rx(&CH0, 0xAA, 10, 1000, 0, "first");
    mesh_msgs_mark_read(&CH0, 1000);
    mesh_msgs_add_rx(&CH0, 0xAA, 11, 1000, 0, "second");
    CHECK(mesh_msgs_unread(&CH0) == 1, "same-second message was marked read");
    char text[8192];
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "format read marker");
    mesh_msgs_parse(text, NULL);
    CHECK(mesh_msgs_unread(&CH0) == 1, "same-second marker did not survive reload");
    mesh_msgs_mark_read(&CH0, 1000);
    CHECK(mesh_msgs_unread(&CH0) == 0, "opening did not advance within same second");
}

static void test_replies_and_reactions(void)
{
    mesh_msgs_clear();
    mesh_msgs_add_rx(&CH0, 0xAA, 0x1234, 1000, 0, "Original");
    mesh_msgs_mark_read(&CH0, 1000);
    mesh_hist_t *reply = mesh_msgs_add_rx_ref(&CH0, 0xBB, 0x1235, 1001, 0,
                                              "Respuesta", 0x1234, false);
    CHECK(reply && reply->reply_id == 0x1234, "reply id was lost on receive");
    mesh_msgs_add_rx_ref(&CH0, 0xCC, 0x1236, 1002, 0, "❤️", 0x1234, true);
    CHECK(mesh_msgs_unread(&CH0) == 1, "reaction counted as an unread message");
    CHECK(mesh_msgs_find(&CH0, 0x1234) != NULL, "quoted original not found");
    char text[8192];
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "format reply metadata");
    CHECK(mesh_msgs_parse(text, NULL) == 3, "reply/reaction round trip count");
    CHECK(mesh_msgs_at(1)->reply_id == 0x1234 && !mesh_msgs_at(1)->reaction,
          "reply metadata did not survive reload");
    CHECK(mesh_msgs_at(2)->reply_id == 0x1234 && mesh_msgs_at(2)->reaction,
          "reaction metadata did not survive reload");
    CHECK(mesh_msgs_unread(&CH0) == 1, "reaction changed unread count after reload");
}


static void test_shared_waypoint_link(void)
{
    printf("msgs: a shared waypoint is a link on the message, and text cannot forge one\n");
    mesh_msgs_clear();
    mesh_hist_t *m = mesh_msgs_add_tx(&DM, 0xA001u, 2000, "\xF0\x9F\x93\x8D Refugio");
    CHECK(m != NULL, "add");
    m->wp_id = 0x5001u;
    mesh_hist_t *r = mesh_msgs_add_rx(&DM, DM.node, 0xA002u, 2001, 1, "\xF0\x9F\x93\x8D Casa");
    r->wp_id = 0x5002u;
    /* Ordinary messages whose text imitates the tokens. */
    mesh_msgs_add_rx(&DM, DM.node, 0xA003u, 2002, 1, "wp:00000042 hola");
    mesh_msgs_add_rx(&DM, DM.node, 0xA004u, 2003, 1, "v2:00000001:1 hola");
    mesh_hist_t *both = mesh_msgs_add_rx_ref(&DM, DM.node, 0xA005u, 2004, 1, "wp:00000042 x", 0xA001u, false);
    CHECK(both != NULL, "reply add");

    static char text[16384];
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "format");
    CHECK(mesh_msgs_parse(text, NULL) == 5, "five messages back");
    CHECK(mesh_msgs_at(0)->wp_id == 0x5001u && mesh_msgs_at(0)->from == 0, "our shared link survived");
    CHECK(mesh_msgs_at(1)->wp_id == 0x5002u, "the received link survived");
    CHECK(mesh_msgs_at(2)->wp_id == 0 && !strcmp(mesh_msgs_at(2)->text, "wp:00000042 hola"),
          "text that looks like a link stays text, got wp %08x \"%s\"",
          (unsigned)mesh_msgs_at(2)->wp_id, mesh_msgs_at(2)->text);
    CHECK(mesh_msgs_at(3)->reply_id == 0 && !mesh_msgs_at(3)->reaction &&
          !strcmp(mesh_msgs_at(3)->text, "v2:00000001:1 hola"),
          "text that looks like reply metadata stays text");
    CHECK(mesh_msgs_at(4)->reply_id == 0xA001u && mesh_msgs_at(4)->wp_id == 0 &&
          !strcmp(mesh_msgs_at(4)->text, "wp:00000042 x"), "a reply that also imitates a link");
    /* A file written before the token existed still loads. */
    CHECK(mesh_msgs_parse("0000a001 d5a111d02 00000000 2000 1 1 -1 hola\n", NULL) == 1 &&
          mesh_msgs_at(0)->wp_id == 0, "old lines parse");
}

/* An alert is a mark on the message, written as "al:1" after the other tokens.
 * The expected line is spelled out, not produced by a round trip. */
static void test_alert_mark(void)
{
    printf("msgs: an alert is kept on the card, and text cannot forge one\n");
    mesh_msgs_clear();
    mesh_hist_t *a = mesh_msgs_add_rx(&CH0, 0x11111111u, 0xB001u, 3000, 1, "Fuego en el collado");
    CHECK(a != NULL, "add");
    a->alert = true;
    static char text[4096];
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "format");
    CHECK(strstr(text, "0000b001 c0 11111111 3000 0 0 1 al:1 Fuego en el collado\n") != NULL,
          "the alert line, got \"%s\"", text);

    CHECK(mesh_msgs_parse("0000b002 c0 11111111 3001 0 0 1 al:1 Bajad ya\n", NULL) == 1 &&
          mesh_msgs_at(0)->alert && !strcmp(mesh_msgs_at(0)->text, "Bajad ya"),
          "a stored alert loads as one, without its token");
    CHECK(mesh_msgs_parse("0000b003 c0 11111111 3002 0 0 1 hola\n", NULL) == 1 &&
          !mesh_msgs_at(0)->alert, "a line from before the token is not an alert");

    mesh_msgs_clear();
    mesh_msgs_add_rx(&CH0, 0x11111111u, 0xB004u, 3003, 1, "al:1 not an alert");
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "format imitation");
    CHECK(mesh_msgs_parse(text, NULL) == 1 && !mesh_msgs_at(0)->alert &&
          !strcmp(mesh_msgs_at(0)->text, "al:1 not an alert"),
          "text that looks like the token stays text");
}

/* Detection sensors. The texts are the firmware's own formats, verbatim from
 * DetectionSensorModule.cpp: "%s detected" and "%s state: %i". */
static void test_sensor(void)
{
    printf("msgs: a sensor's events and heartbeats\n");
    int v = -1;
    CHECK(mesh_sensor_classify("Motion detected", &v) == MESH_SENSOR_EVENT && v == -1,
          "an event");
    CHECK(mesh_sensor_classify("Motion state: 1", &v) == MESH_SENSOR_STATE && v == 1,
          "a heartbeat, active");
    CHECK(mesh_sensor_classify("Puerta cabaña state: 0", &v) == MESH_SENSOR_STATE && v == 0,
          "a heartbeat, clear, with a UTF-8 name");
    CHECK(mesh_sensor_classify("state: 1", NULL) == MESH_SENSOR_EVENT,
          "no name is not the firmware's heartbeat");
    CHECK(mesh_sensor_classify("Motion state: on", NULL) == MESH_SENSOR_EVENT &&
          mesh_sensor_classify("", NULL) == MESH_SENSOR_EVENT &&
          mesh_sensor_classify(NULL, NULL) == MESH_SENSOR_EVENT,
          "anything else is an event");

    mesh_msgs_clear();
    mesh_hist_t *e = mesh_msgs_add_rx(&CH0, 0x22222222u, 0xC001u, 4000, 0, "Motion detected");
    mesh_hist_t *h = mesh_msgs_add_rx(&CH0, 0x22222222u, 0xC002u, 4001, 0, "Motion state: 0");
    CHECK(e && h, "add");
    e->sensor = MESH_SENSOR_EVENT;
    h->sensor = MESH_SENSOR_STATE;
    CHECK(mesh_msgs_unread(&CH0) == 1, "a heartbeat is never unread, got %d",
          mesh_msgs_unread(&CH0));
    static char text[4096];
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "format");
    CHECK(strstr(text, "0000c001 c0 22222222 4000 0 0 0 sn:1 Motion detected\n") &&
          strstr(text, "0000c002 c0 22222222 4001 0 0 0 sn:2 Motion state: 0\n"),
          "the sensor lines, got \"%s\"", text);
    CHECK(mesh_msgs_parse("0000c003 c0 22222222 4002 0 0 0 al:1 sn:1 Motion detected\n", NULL) == 1 &&
          mesh_msgs_at(0)->alert && mesh_msgs_at(0)->sensor == MESH_SENSOR_EVENT &&
          !strcmp(mesh_msgs_at(0)->text, "Motion detected"), "an alerting event loads");

    mesh_msgs_clear();
    mesh_msgs_add_rx(&CH0, 0x22222222u, 0xC004u, 4003, 0, "sn:2 not a sensor");
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "format imitation");
    CHECK(mesh_msgs_parse(text, NULL) == 1 && mesh_msgs_at(0)->sensor == MESH_SENSOR_NONE &&
          !strcmp(mesh_msgs_at(0)->text, "sn:2 not a sensor"),
          "text that looks like the token stays text");
}

static void test_partial_read(void)
{
    const mesh_conv_t convs[] = {CH0, DM};
    for (unsigned c = 0; c < 2; c++) {
        const mesh_conv_t *conv = &convs[c];
        mesh_msgs_clear();
        for (uint32_t id = 1; id <= 50; id++)
            mesh_msgs_add_rx(conv, 0xAA, id, 1000, 0, "message");
        CHECK(mesh_msgs_unread(conv) == 50, "50 arrivals are unread");
        CHECK(mesh_msgs_mark_read_through(conv, 30, 0xAA), "advance through 30");
        CHECK(mesh_msgs_unread(conv) == 20, "30 of 50 leaves 20");
        CHECK(!mesh_msgs_mark_read_through(conv, 10, 0xAA), "scrolling back never rewinds");
        CHECK(!mesh_msgs_mark_read_through(conv, 40, 0xBB), "wrong sender cannot advance");
        static char saved[16384];
        CHECK(mesh_msgs_format(saved, sizeof saved) > 0, "save partial position");
        mesh_msgs_parse(saved, NULL);
        CHECK(mesh_msgs_unread(conv) == 20, "reload keeps 20 unread in same second");
        mesh_msgs_mark_read_through(conv, 50, 0xAA);
        CHECK(mesh_msgs_unread(conv) == 0, "reaching last message clears count");
    }
}

int main(void)
{
    printf("mesh_msgs: the history and its acknowledgements\n");
    test_alert_mark();
    test_sensor();
    test_ack_states();
    test_shared_waypoint_link();
    test_ack_only_ours();
    test_conversations();
    test_ring();
    test_prune();
    test_round_trip();
    test_sending_does_not_survive();
    test_parse_hostile();
    test_same_second_read();
    test_partial_read();
    test_replies_and_reactions();

    if (fails) { printf("mesh_msgs: %d FAILED\n", fails); return 1; }
    printf("mesh_msgs: all checks passed\n");
    return 0;
}
