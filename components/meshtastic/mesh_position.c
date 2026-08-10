#include "mesh_position.h"

int32_t mesh_position_truncate(int32_t coord, uint8_t precision)
{
    if (precision == 0) return 0;          /* nothing should be sent at all */
    if (precision >= 32) return coord;     /* exact, and the shift below would
                                            * be undefined at 32 */

    /* Through uint32 on purpose, exactly as upstream does: shifting a negative
     * signed value is implementation-defined, and southern/western coordinates
     * are negative. Two's complement makes the masking work out the same. */
    uint32_t bits = (uint32_t)coord;
    bits &= (uint32_t)(UINT32_MAX << (32u - precision));
    bits += (uint32_t)1u << (31u - precision);   /* the middle of the bucket */
    return (int32_t)bits;
}

uint64_t mesh_position_bucket_cm(uint8_t precision)
{
    if (precision == 0 || precision >= 32) return 0;

    /* 2^(32 - precision) units, at 1e-7 degrees each, at 111 320 m per degree:
     *   centimetres = 2^(32-p) * 11132000 / 10^7
     * Entirely in 64 bits: 2^31 * 11132000 is far past a 32-bit product. */
    const uint64_t units = (uint64_t)1u << (32u - precision);
    return (units * 11132000ull) / 10000000ull;
}
