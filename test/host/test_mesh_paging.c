#include "mesh_paging.h"
#include "mesh_msgs.h"
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(x)                                          \
    do {                                                  \
        if (!(x)) {                                       \
            printf("FAIL paging:%d: %s\n", __LINE__, #x); \
            failed++;                                     \
        }                                                 \
    } while (0)

int main(void)
{
    /* Independent struct layout: Python struct.pack('<4sBBBBI', b'AEPG',
     * 1, 1, 0, 0, 0x12345678) + 'Hola ñ'.encode('utf-8'). */
    static const uint8_t page[] = {0x41, 0x45, 0x50, 0x47, 0x01, 0x01, 0, 0, 0x78, 0x56, 0x34, 0x12, 0x48,
        0x6f, 0x6c, 0x61, 0x20, 0xc3, 0xb1};
    static const uint8_t ack[] = {0x41, 0x45, 0x50, 0x47, 1, 2, 0, 0, 0x78, 0x56, 0x34, 0x12};
    mesh_paging_packet_t p;
    CHECK(mesh_paging_decode(page, sizeof page, &p));
    CHECK(p.id == 0x12345678 && p.kind == MESH_PAGING_PAGE && !strcmp(p.text, "Hola ñ"));
    uint8_t wire[256];
    CHECK(mesh_paging_encode(&p, wire, sizeof wire) == sizeof page && !memcmp(wire, page, sizeof page));
    CHECK(mesh_paging_decode(ack, sizeof ack, &p) && p.kind == MESH_PAGING_CONFIRM && !p.text[0]);
    CHECK(mesh_paging_encode(&p, wire, sizeof wire) == sizeof ack && !memcmp(wire, ack, sizeof ack));
    for (size_t n = 0; n < MESH_PAGING_HEADER; n++) {
        CHECK(!mesh_paging_decode(page, n, &p));
    }
    memcpy(wire, page, sizeof page);
    wire[4] = 2;
    CHECK(!mesh_paging_decode(wire, sizeof page, &p));
    memcpy(wire, page, sizeof page);
    wire[6] = 1;
    CHECK(!mesh_paging_decode(wire, sizeof page, &p));
    memcpy(wire, ack, sizeof ack);
    wire[12] = 'x';
    CHECK(!mesh_paging_decode(wire, 13, &p));
    memcpy(wire, page, sizeof page);
    wire[17] = 0xc0;
    CHECK(!mesh_paging_decode(wire, sizeof page, &p));
    memcpy(wire, page, sizeof page);
    wire[12] = 0;
    CHECK(!mesh_paging_decode(wire, sizeof page, &p));
    memcpy(wire, page, sizeof page);
    memset(wire + 8, 0, 4);
    CHECK(!mesh_paging_decode(wire, sizeof page, &p));
    p = (mesh_paging_packet_t){.kind = MESH_PAGING_PAGE, .id = 7};
    memset(p.text, 'a', sizeof p.text - 1);
    CHECK(mesh_paging_encode(&p, wire, sizeof wire) == MESH_PAGING_HEADER + 159);
    CHECK(!mesh_paging_encode(&p, wire, 30));
    p.text[159] = 'a';
    CHECK(!mesh_paging_encode(&p, wire, sizeof wire));

    const mesh_conv_t chat = {.dm = true, .node = 0x11223344};
    mesh_msgs_clear();
    mesh_hist_t *m = mesh_msgs_add_tx(&chat, 7, 1000, "Refugio");
    m->paging = true;
    CHECK(mesh_msgs_ack(7) && !m->page_confirmed);
    mesh_msgs_mark_read(&chat, 1001);
    CHECK(!m->page_confirmed);
    mesh_hist_t *rx = mesh_msgs_add_rx(&chat, chat.node, 7, 1000, 0, "Recibido");
    rx->paging = rx->page_confirmed = true;
    rx->page_ack_id = 90;
    rx->page_ack_state = MESH_PAGE_ACK_QUEUED;
    CHECK(mesh_msgs_page_find(chat.node, 7, true) == m);
    CHECK(mesh_msgs_page_find(chat.node, 7, false) == rx);
    CHECK(!mesh_msgs_page_ack(0x55667788, 90, true));
    CHECK(mesh_msgs_page_ack(chat.node, 90, false) && rx->page_confirmed &&
          rx->page_ack_state == MESH_PAGE_ACK_FAILED && !m->page_confirmed);
    CHECK(mesh_msgs_page_ack(chat.node, 90, true) && rx->page_ack_state == MESH_PAGE_ACK_DELIVERED);
    CHECK(!mesh_msgs_page_ack(chat.node, 90, true));

    /* Literal card bytes, not our formatter's own output. A queued human
     * confirmation survives reboot; an ordinary read mark cannot create it. */
    const char *stored =
        "# paging-v1\n00000007 d11223344 11223344 1000 0 0 0 pg:1:1:0:1:1001:0000005a Refugio\n";
    CHECK(mesh_msgs_parse(stored, NULL) == 1);
    rx = mesh_msgs_at(0);
    CHECK(rx->paging && rx->page_confirmed && rx->page_silenced && rx->page_ack_id == 90 &&
          rx->page_ack_state == MESH_PAGE_ACK_QUEUED && !strcmp(rx->text, "Refugio"));
    CHECK(mesh_msgs_parse("00000007 d11223344 11223344 1000 0 0 0 pg:1:1:0:1:1001:0000005a forged\n", NULL) ==
              1 &&
          !mesh_msgs_at(0)->paging && !mesh_msgs_at(0)->page_confirmed);
    CHECK(mesh_msgs_parse(
              "# paging-v1\n00000007 d11223344 00000000 1000 3 3 -1 pg:1:1:0:0:1001:00000000 Refugio\n",
              NULL) == 1 &&
          mesh_msgs_at(0)->page_notified && mesh_msgs_at(0)->state == MESH_MSG_DELIVERED);
    mesh_msgs_clear();
    mesh_msgs_add_rx(&chat, chat.node, 8, 1000, 0, "pg:1:1:0:1:1001:0000005a forged");
    char text[1024];
    CHECK(mesh_msgs_format(text, sizeof text) > 0);
    CHECK(mesh_msgs_parse(text, NULL) == 1 && !mesh_msgs_at(0)->paging &&
          !strcmp(mesh_msgs_at(0)->text, "pg:1:1:0:1:1001:0000005a forged"));

    mesh_msgs_clear();
    for (int i = 0; i < MESH_MSGS_MAX; i++) {
        m = mesh_msgs_add_rx(&chat, chat.node, (uint32_t)i + 1, 1000, 0, "Pending");
        CHECK(m);
        if (m) {
            m->paging = true;
        }
    }
    CHECK(!mesh_msgs_can_add());
    CHECK(!mesh_msgs_add_rx(&chat, chat.node, 500, 1000, 0, "Cannot evict a page"));
    CHECK(mesh_msgs_page_find(chat.node, 1, false));
    CHECK(mesh_msgs_prune(10000000, 1) == 0);
    rx = mesh_msgs_at(10);
    rx->page_confirmed = true;
    rx->page_ack_state = MESH_PAGE_ACK_DELIVERED;
    CHECK(mesh_msgs_can_add());
    CHECK(mesh_msgs_add_rx(&chat, chat.node, 500, 1000, 0, "Room after resolution"));
    CHECK(mesh_msgs_page_find(chat.node, 1, false) && !mesh_msgs_page_find(chat.node, 11, false));
    printf("paging: %d failures\n", failed);
    return failed ? 1 : 0;
}
