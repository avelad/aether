/* The vendored crypto's key-generation paths name an RNG; verification never
 * reaches them. On the device mesh_sign.cpp provides it. Abort if it is used. */
#include <cstdlib>

#include "RNG.h"

RNGClass CryptRNG;
RNGClass::RNGClass()
    : block{}, stream{}, credits(0), firstSave(0), initialized(0), trngPending(0), timer(0), timeout(0),
      noiseSources{}, count(0), trngPosn(0)
{
}
RNGClass::~RNGClass() = default;
void RNGClass::rand(uint8_t *, size_t)
{
    abort();
}
