/* Known answers from RFC 1002/6763 layouts and UPnP Device Architecture,
 * constructed independently of the production query writers. */
#include "discovery_wire.h"
#include "svc_netscan.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t nb_query[] = {0x12, 0x34, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 32, 'C', 'K', 'A', 'A', 'A', 'A',
    'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A',
    'A', 'A', 'A', 'A', 'A', 0, 0, 0x21, 0, 1};
static const uint8_t nb_response[] = {0x12, 0x34, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0, 32, 'C', 'K', 'A', 'A',
    'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A', 'A',
    'A', 'A', 'A', 'A', 'A', 'A', 'A', 0, 0, 0x21, 0, 1, 0, 0, 0, 0, 0, 101, 3, 'W', 'O', 'R', 'K', 'G', 'R',
    'O', 'U', 'P', ' ', ' ', ' ', ' ', ' ', ' ', 0, 0x84, 0, 'F', 'I', 'L', 'E', 'S', ' ', ' ', ' ', ' ', ' ',
    ' ', ' ', ' ', ' ', ' ', 0x20, 0x04, 0, 'D', 'E', 'S', 'K', 'T', 'O', 'P', ' ', ' ', ' ', ' ', ' ', ' ',
    ' ', ' ', 0, 0x04, 0,
    /* RFC 1002 statistics (46 bytes); unit ID is deliberately zero. */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

static void test_nbstat(void)
{
    uint8_t query[128], changed[sizeof nb_response + sizeof nb_query];
    char name[64];
    assert(netdisc_nbstat_query(0x1234, query, sizeof query) == sizeof nb_query);
    assert(!memcmp(query, nb_query, sizeof nb_query));
    assert(!netdisc_nbstat_query(0x1234, query, 49));
    assert(netdisc_nbstat_answer(nb_response, sizeof nb_response, 0x1234, name, sizeof name));
    assert(!strcmp(name, "DESKTOP"));
    assert(!netdisc_nbstat_answer(nb_response, sizeof nb_response, 0x9999, name, sizeof name));
    for (size_t n = 0; n < sizeof nb_response; ++n) {
        assert(!netdisc_nbstat_answer(nb_response, n, 0x1234, name, sizeof name));
    }
    memcpy(changed, nb_response, sizeof nb_response);
    changed[55] = 0xff; /* number of names must fit the record */
    assert(!netdisc_nbstat_answer(changed, sizeof nb_response, 0x1234, name, sizeof name));
    memcpy(changed, nb_response, sizeof nb_response);
    changed[56 + 2 * 18 + 16] = 0x84; /* workstation group => file-server fallback */
    assert(netdisc_nbstat_answer(changed, sizeof nb_response, 0x1234, name, sizeof name));
    assert(!strcmp(name, "FILES"));
    changed[56 + 18 + 16] = 0x84;
    assert(!netdisc_nbstat_answer(changed, sizeof nb_response, 0x1234, name, sizeof name));
    assert(!netdisc_nbstat_answer(nb_response, sizeof nb_response, 0x1234, name, 3));
    /* Question echo + compressed owner, a different valid server shape. */
    memcpy(changed, nb_query, sizeof nb_query);
    changed[2] = 0x84;
    changed[7] = 1;
    changed[50] = 0xc0;
    changed[51] = 0x0c;
    memcpy(changed + 52, nb_response + 46, sizeof nb_response - 46);
    size_t n = 52 + sizeof nb_response - 46;
    assert(netdisc_nbstat_answer(changed, n, 0x1234, name, sizeof name));
    assert(!strcmp(name, "DESKTOP"));
    changed[51] = 50; /* pointer cycle */
    assert(!netdisc_nbstat_answer(changed, n, 0x1234, name, sizeof name));
}

static const uint8_t types_response[] = {0x12, 0x34, 0x84, 0, 0, 1, 0, 3, 0, 0, 0, 0, 9, '_', 's', 'e', 'r',
    'v', 'i', 'c', 'e', 's', 7, '_', 'd', 'n', 's', '-', 's', 'd', 4, '_', 'u', 'd', 'p', 5, 'l', 'o', 'c',
    'a', 'l', 0, 0, 12, 0, 1, 0xc0, 12, 0, 12, 0, 1, 0, 0, 0, 120, 0, 21, 8, '_', 'e', 'x', 'a', 'm', 'p',
    'l', 'e', 4, '_', 't', 'c', 'p', 5, 'l', 'o', 'c', 'a', 'l', 0, 0xc0, 12, 0, 12, 0, 1, 0, 0, 0, 120, 0,
    21, 8, '_', 'e', 'x', 'a', 'm', 'p', 'l', 'e', 4, '_', 'u', 'd', 'p', 5, 'l', 'o', 'c', 'a', 'l', 0, 0xc0,
    12, 0, 12, 0, 1, 0, 0, 0, 120, 0, 21, 8, '_', 'e', 'x', 'a', 'm', 'p', 'l', 'e', 4, '_', 't', 'c', 'p', 5,
    'l', 'o', 'c', 'a', 'l', 0};
static void test_types(void)
{
    netdisc_type_t out[32];
    uint8_t query[128];
    assert(netdisc_types_query(0x1234, query, sizeof query) == 46);
    assert(!memcmp(query, types_response, 2));
    assert(!memcmp(query + 12, types_response + 12, 34));
    unsigned n = netdisc_types_answer(types_response, sizeof types_response, 0x1234, out, 0, 32);
    assert(n == 2);
    assert(!strcmp(out[0].service, "_example"));
    assert(!strcmp(out[0].proto, "_tcp"));
    assert(!strcmp(out[1].proto, "_udp"));
    assert(netdisc_types_answer(types_response, sizeof types_response, 0x1234, out, n, 32) == 2);
    assert(netdisc_types_answer(types_response, sizeof types_response, 99, out, 0, 32) == 0);
    for (size_t len = 0; len < sizeof types_response; ++len) {
        assert(netdisc_types_answer(types_response, len, 0x1234, out, 0, 32) <= 2);
    }
}

static void test_ssdp(void)
{
    const char reply[] =
        "HTTP/1.1 200 OK\r\nLoCaTiOn: http://192.0.2.40:8200/root.xml\r\nUSN: "
        "uuid:server::upnp:rootdevice\r\nST: upnp:rootdevice\r\n\r\n";
    netdisc_ssdp_t out;
    uint16_t port;
    assert(netdisc_ssdp_answer(reply, sizeof reply - 1, &out));
    assert(!strcmp(out.usn, "uuid:server::upnp:rootdevice"));
    assert(netdisc_description_url(out.location, "192.0.2.40", &port) && port == 8200);
    const char *bad[] = {"http://192.0.2.41/root.xml", "http://192.0.2.40.evil/root.xml",
        "http://192.0.2.40@evil/root.xml", "https://192.0.2.40/root.xml", "http://192.0.2.40:0/root.xml",
        "http://192.0.2.40:65536/root.xml", "http://192.0.2.40/root.xml#fragment",
        "http://192.0.2.40/\r\nInjected"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        assert(!netdisc_description_url(bad[i], "192.0.2.40", &port));
    }
    for (size_t n = 0; n < sizeof reply - 2; ++n) {
        assert(!netdisc_ssdp_answer(reply, n, &out));
    }
    const char duplicate[] = "HTTP/1.1 200 OK\r\nLOCATION: a\r\nLOCATION: b\r\nUSN: c\r\nST: d\r\n\r\n";
    assert(!netdisc_ssdp_answer(duplicate, sizeof duplicate - 1, &out));
    const char xml[] =
        "<?xml version=\"1.0\"?><root xmlns=\"urn:schemas-upnp-org:device-1-0\"><device>"
        "<friendlyName>  NAS &amp; salón </friendlyName><manufacturer>Example</manufacturer>"
        "<modelName>M1</modelName><deviceList><device><friendlyName>Wrong child</friendlyName></device>"
        "</deviceList></device></root>";
    netdisc_device_t device;
    assert(netdisc_device_xml(xml, sizeof xml - 1, &device));
    assert(!strcmp(device.friendly, "NAS & salón"));
    assert(!strcmp(device.model, "M1"));
    for (size_t n = 1; n < sizeof xml - 1; ++n) {
        assert(!netdisc_device_xml(xml, n, &device));
    }
    const char dtd[] = "<!DOCTYPE root SYSTEM \"http://evil\"><root><device/></root>";
    assert(!netdisc_device_xml(dtd, sizeof dtd - 1, &device));
}

static void test_results(void)
{
    netscan_host_t h = {0};
    netscan_set_name(&h, "DESKTOP", NETSCAN_NAME_NETBIOS);
    netscan_set_name(&h, "desktop.local", NETSCAN_NAME_MDNS);
    netscan_set_name(&h, "desktop.test", NETSCAN_NAME_DNS);
    netscan_set_name(&h, "WRONG", NETSCAN_NAME_NETBIOS);
    assert(!strcmp(h.name, "desktop.test") && h.name_source == NETSCAN_NAME_DNS);
    static netscan_snapshot_t d;
    netscan_service_t s = {.source = NETSCAN_SERVICE_MDNS};
    strcpy(s.instance, "Example");
    strcpy(s.type, "_example._tcp");
    netscan_merge_service(&d, &s);
    netscan_merge_service(&d, &s);
    assert(d.service_count == 1);
    strcpy(s.type, "_example._udp");
    netscan_merge_service(&d, &s);
    assert(d.service_count == 2);
    for (unsigned i = 2; i < NETSCAN_SERVICE_MAX + 1; ++i) {
        snprintf(s.instance, sizeof s.instance, "Service %u", i);
        netscan_merge_service(&d, &s);
    }
    assert(d.service_count == NETSCAN_SERVICE_MAX && d.services_truncated);
}
int main(void)
{
    test_nbstat();
    test_types();
    test_ssdp();
    test_results();
    puts("discovery: independent NetBIOS/DNS-SD/UPnP vectors, malformed inputs and result precedence passed");
}
