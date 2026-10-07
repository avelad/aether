#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NETDISC_TYPE_MAX 32
#define NETDISC_XML_MAX 16384
/* Transport-independent parsers shared by the board and the live simulator. */
typedef struct { char service[24]; char proto[5]; } netdisc_type_t;
typedef struct { char location[256]; char usn[192]; char type[128]; } netdisc_ssdp_t;
typedef struct { char friendly[64]; char manufacturer[64]; char model[64]; } netdisc_device_t;
size_t netdisc_nbstat_query(uint16_t id, uint8_t *out, size_t capacity);
bool netdisc_nbstat_answer(const uint8_t *packet, size_t size, uint16_t id,
                           char *name, size_t capacity);
size_t netdisc_types_query(uint16_t id, uint8_t *out, size_t capacity);
unsigned netdisc_types_answer(const uint8_t *packet, size_t size, uint16_t id,
                              netdisc_type_t *types, unsigned count, unsigned capacity);
bool netdisc_ssdp_answer(const char *packet, size_t size, netdisc_ssdp_t *out);
/* Only numeric HTTP URLs on the responding host; no redirects or credentials. */
bool netdisc_description_url(const char *url, const char *peer, uint16_t *port);
bool netdisc_device_xml(const char *xml, size_t size, netdisc_device_t *out);
