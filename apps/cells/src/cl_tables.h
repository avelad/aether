/* The 3GPP tables the decoders read, from the numbers in the specifications. */
#pragma once
#include <stdint.h>

/* TS 38.212 table 5.3.1.2-1, the polar reliability order. */
extern const uint16_t CL_POLQ[1024];
/* TS 38.212 table 5.3.1.1-1, the input interleaver. */
extern const uint8_t CL_POLIL[164];
/* TS 38.212 table 5.4.1.1-1, the sub-block interleaver. */
extern const uint8_t CL_POLSB[32];
/* TS 38.212 table 5.3.2-3, base graph 2: 8 lifting sets of 42 x 52 shifts, 65535 for none. */
extern const uint16_t CL_BG2[17472];
/* TS 36.212 table 5.1.3-3: turbo block sizes. */
extern const uint16_t CL_CB[188];
/* the same table: f1. */
extern const uint16_t CL_F1[188];
/* the same table: f2. */
extern const uint16_t CL_F2[188];
/* TS 36.213 table 7.1.7.2.1-1, N_PRB 2 and 3 for I_TBS 0 to 26. */
extern const uint16_t CL_TBS3[54];
/* TS 36.212 table 5.1.4-2, the convolutional sub-block interleaver. */
extern const uint8_t CL_CPERM[32];
/* TS 36.212 table 5.1.4-1, the turbo sub-block interleaver. */
extern const uint8_t CL_TPERM[32];
/* TS 38.214 table 5.1.3.2-1, transport block sizes. */
extern const uint16_t CL_NTBS[93];
/* TS 38.214 table 5.1.3.1-1, code rate x 1024 of MCS 0 to 9. */
extern const uint16_t CL_NMCS[10];
/* TS 38.212 table 7.1.1-1, the PBCH payload interleaver. */
extern const uint8_t CL_POLG[32];
/* TS 36.213 table 7.1.7.2.3-1, DCI 1C sizes. */
extern const uint16_t CL_T1C[32];
