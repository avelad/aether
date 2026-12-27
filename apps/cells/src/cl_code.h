/*
 * Channel codes of the broadcast channels. Soft bits are positive for 0;
 * decoded bits are one a byte.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* 5G PBCH and PDCCH: K bits with their CRC24C, out without it. dci_crc: the
 * PDCCH's CRC, started at ones and masked with SI-RNTI. */
bool cl_polar_msg(const float *e, int E, int K, bool dci_crc, uint8_t *out);
/* 5G PDSCH: A bits and a CRC16, base graph 2, lifting size Z, ny soft bits
 * of the B = A + 16. The iterations it took, 0 when the CRC never passed. */
int cl_ldpc(const float *y, int ny, int B, int A, int Z, uint8_t *out);
/* 4G PBCH and PDCCH: `size` bits and a CRC16. Returns the CRC's difference
 * with the one received (the mask: RNTI or antenna ports), -1 for all zeros. */
int cl_conv_msg(const float *e, int E, int size, uint8_t *b);
/* The code under it: K bits from E soft ones, their check bits still in them.
 * False when all came out zero. */
#define CL_CONV_MAX  704 /* NB-IoT's longest system message, with its CRC24A */
#define CL_CONV_TURN 96
bool cl_conv(const float *e, int E, int K, uint8_t *b);

/* 4G PDSCH. The largest system message is 2216 bits. */
#define CL_TURBO_MAX 2244
void cl_turbo_soft(const float *e, int E, int K, int rv, float (*acc)[CL_TURBO_MAX]);
int cl_turbo(float (*d)[CL_TURBO_MAX], int A, int K, uint8_t *out);
