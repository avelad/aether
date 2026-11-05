/* Flipper's umbrella headers expose this byte-order primitive to its SLIX
 * listener. Keep the portability definition local to that translation unit. */
#pragma once
#ifndef REVERSE_BYTES_U32
#define REVERSE_BYTES_U32(value) __builtin_bswap32(value)
#endif
