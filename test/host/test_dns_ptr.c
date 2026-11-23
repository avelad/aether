/* Known wire layouts from RFC 1035 sections 3.3.12, 3.5 and 4.1.4.
 * Expected names are independent of our query encoder. */
#include "dns_ptr.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const unsigned char query[] = {0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 2, '2', '8', 3, '1', '7', '8',
    3, '1', '6', '8', 3, '1', '9', '2', 7, 'i', 'n', '-', 'a', 'd', 'd', 'r', 4, 'a', 'r', 'p', 'a', 0, 0, 12,
    0, 1};
static const unsigned char response[] = {0x12, 0x34, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0, 2, '2', '8', 3, '1',
    '7', '8', 3, '1', '6', '8', 3, '1', '9', '2', 7, 'i', 'n', '-', 'a', 'd', 'd', 'r', 4, 'a', 'r', 'p', 'a',
    0, 0, 12, 0, 1, 0xc0, 0x0c, 0, 12, 0, 1, 0, 0, 0, 60, 0, 26, 14, 'n', 'i', 'n', 't', 'e', 'n', 'd', 'o',
    's', 'w', 'i', 't', 'c', 'h', 5, 'f', 'r', 'i', 't', 'z', 3, 'b', 'o', 'x', 0};

int main(void)
{
    unsigned char packet[512];
    char name[64];
    assert(netscan_ptr_query("192.168.178.28", 0x1234, packet, sizeof packet) == sizeof query);
    assert(!memcmp(packet, query, sizeof query));
    assert(!netscan_ptr_query("192.168.178.256", 1, packet, sizeof packet));
    assert(!netscan_ptr_query("192.168.178.28x", 1, packet, sizeof packet));
    assert(!netscan_ptr_query("192.168.178.28", 1, packet, sizeof query - 1));
    assert(netscan_ptr_answer(response, sizeof response, "192.168.178.28", 0x1234, name, sizeof name));
    assert(!strcmp(name, "nintendoswitch.fritz.box"));
    assert(!netscan_ptr_answer(response, sizeof response, "192.168.178.27", 0x1234, name, sizeof name));
    assert(!netscan_ptr_answer(response, sizeof response, "192.168.178.28", 0x5678, name, sizeof name));
    assert(!netscan_ptr_answer(response, sizeof response, "192.168.178.28", 0x1234, name, 8));
    for (size_t n = 0; n < sizeof response; ++n) {
        assert(!netscan_ptr_answer(response, n, "192.168.178.28", 0x1234, name, sizeof name));
    }
    memcpy(packet, response, sizeof response);
    packet[2] |= 2; /* TC: incomplete reply */
    assert(!netscan_ptr_answer(packet, sizeof response, "192.168.178.28", 0x1234, name, sizeof name));
    packet[2] = 0x81;
    packet[3] |= 3; /* NXDOMAIN */
    assert(!netscan_ptr_answer(packet, sizeof response, "192.168.178.28", 0x1234, name, sizeof name));
    memcpy(packet, response, sizeof response);
    size_t rr = sizeof query;
    packet[rr] = 0xc0;
    packet[rr + 1] = (unsigned char)rr; /* self-pointer */
    assert(!netscan_ptr_answer(packet, sizeof response, "192.168.178.28", 0x1234, name, sizeof name));
    packet[rr + 1] = 0xff; /* out-of-bounds pointer */
    assert(!netscan_ptr_answer(packet, sizeof response, "192.168.178.28", 0x1234, name, sizeof name));
    memcpy(packet, response, sizeof response);
    packet[rr + 11] = 25; /* RDLENGTH does not cover the full target */
    assert(!netscan_ptr_answer(packet, sizeof response, "192.168.178.28", 0x1234, name, sizeof name));
    /* A compressed PTR target: second answer reuses the first target. */
    memcpy(packet, response, sizeof response);
    packet[7] = 2;
    packet[rr + 3] = 5; /* first RR is CNAME, skip it */
    const unsigned char second[] = {0xc0, 0x0c, 0, 12, 0, 1, 0, 0, 0, 60, 0, 2, 0xc0, 0x39};
    memcpy(packet + sizeof response, second, sizeof second);
    assert(netscan_ptr_answer(
        packet, sizeof response + sizeof second, "192.168.178.28", 0x1234, name, sizeof name));
    assert(!strcmp(name, "nintendoswitch.fritz.box"));
    puts("dns_ptr: known-answer and malformed-packet tests passed");
}
