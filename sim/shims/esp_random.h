/* esp_random for the host.
 *
 * The device fills these bytes from the hardware RNG, which is seeded by the
 * radio and is genuinely unpredictable. Here they come from arc4random_buf —
 * a real CSPRNG, not a rand() loop, because what asks for them is
 * mesh_pkc.c generating a Curve25519 private key. A weak fake would produce a
 * key that looks fine on screen, encrypts, decrypts, and is guessable; the
 * simulator would show nothing wrong. There is no plausible reason to want a
 * reproducible key here, so the safe primitive is also the simpler one.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

static inline void esp_fill_random(void *buf, size_t len)
{
    arc4random_buf(buf, len);
}

/* An app from the card (built with tools/apps/build-app.py, which defines
 * AETHER_APP_API_MAJOR) imports esp_random from the API, as on the device;
 * the simulator exports it (appload_sim.c). Everything else inlines it. */
#ifdef AETHER_APP_API_MAJOR
uint32_t esp_random(void);
#else
static inline uint32_t esp_random(void)
{
    uint32_t v;
    arc4random_buf(&v, sizeof v);
    return v;
}
#endif
