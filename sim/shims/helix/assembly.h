/*
 * Helix's fixed-point primitives, in portable C, for the host.
 *
 * This is a REPLACEMENT for libhelix-mp3/real/assembly.h, put earlier on the
 * include path for the simulator build only. The vendored file knows x86-on-
 * Windows, ARM_ADS, 32-bit ARM GCC, RISC-V and Xtensa, and ends in
 * `#error Unsupported platform` -- which is every Mac and every Linux box. The
 * board's own build is untouched: it takes the __riscv branch as it always did.
 *
 * Only the arithmetic is replaced, not the decoder. mp3dec.c, huffman.c,
 * imdct.c and the rest are compiled from the same vendored sources the P4 runs,
 * so what plays here is the same decoder, doing the same rounding, and a file
 * that decodes on this machine decodes on the board.
 *
 * Every one of these is the plain meaning of the assembly it stands in for:
 * MULSHIFT32 is the top half of a 32x32 multiply, MADD64 a 64-bit accumulate.
 * Written on `long long` so the compiler picks the one instruction that does
 * it, which on arm64 and x86-64 it does.
 */
#ifndef _ASSEMBLY_H
#define _ASSEMBLY_H

#include <stdint.h>

typedef long long Word64;

/* The high 32 bits of x*y, which is the fixed-point multiply the whole decoder
 * is built on: Q31 x Q31 -> Q30, discarding the low word. */
static __inline int MULSHIFT32(int x, int y)
{
    return (int)(((long long)x * (long long)y) >> 32);
}

static __inline int FASTABS(int x)
{
    int sign = x >> (sizeof(int) * 8 - 1);
    x ^= sign;
    x -= sign;
    return x;
}

/* Leading zeros, with CLZ(0) == 32. __builtin_clz is undefined at zero, hence
 * the guard rather than a bare builtin -- the decoder does call it with 0. */
static __inline int CLZ(int x)
{
    if (x == 0) {
        return (int)(sizeof(int) * 8);
    }
    return __builtin_clz((unsigned int)x);
}

static __inline Word64 MADD64(Word64 sum, int a, int b)
{
    return sum + ((long long)a * (long long)b);
}

static __inline Word64 SHL64(Word64 x, int n)
{
    return x << n;
}

static __inline Word64 SAR64(Word64 x, int n)
{
    return x >> n;
}

#endif /* _ASSEMBLY_H */
