/*
 * crypto1 — the MIFARE Classic stream cipher (Crypto1), in software.
 *
 * The ST25R3916 on the keyboard expansion is the same reader a Flipper Zero
 * uses, and like every non-NXP reader it has no Crypto1 in hardware: the cipher
 * is NXP's and proprietary, so to talk to a MIFARE Classic at all you run it
 * yourself, in software, on top of the reader's raw transceive. This is that
 * cipher.
 *
 * The algorithm is the one described in Garcia, de Koning Gans, Muijrers, van
 * Rossum, Verdult, Schreur and Jacobs, "Dismantling MIFARE Classic" (ESORICS
 * 2008): a 48-bit LFSR clocked through a 20-bit non-linear filter. The same
 * cipher every open reader (Proxmark, libnfc, Flipper) implements; the filter
 * sub-functions fa/fb/fc are the paper's, expressed here as their truth tables.
 *
 * State is split into odd- and even-indexed taps, the standard representation
 * that lets the filter read five contiguous nibbles rather than strided bits.
 *
 * Pure C, no hardware and no allocation: it builds for the device and for the
 * host, so the error-prone half of MIFARE support is proven on the Mac (see
 * test/test_crypto1.c) and only the RF timing is left for the board.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The cipher's 48 bits, odd taps in `odd` and even taps in `even`. Initialise
 * with crypto1_init(); never read the fields directly. */
typedef struct {
    uint32_t odd;
    uint32_t even;
} crypto1_state_t;

/* Load the 48-bit sector key (only the low 48 bits of `key` are used). */
void crypto1_init(crypto1_state_t *s, uint64_t key);

/* Clock the cipher once / eight times / thirty-two times, returning the
 * keystream bit(s) produced BEFORE the input is fed back in.
 *
 * `is_encrypted` selects what is mixed into the feedback: 0 when `in` is
 * plaintext the caller is about to send (the ciphertext is `in ^ return`), 1
 * when `in` is ciphertext just received (the plaintext is `in ^ return`, and
 * that plaintext is what feeds back). This is the whole reason one function
 * serves both directions. `crypto1_word` takes and returns its 32 bits in the
 * wire's most-significant-first order. */
uint8_t  crypto1_bit(crypto1_state_t *s, uint8_t in, int is_encrypted);
uint8_t  crypto1_byte(crypto1_state_t *s, uint8_t in, int is_encrypted);
uint32_t crypto1_word(crypto1_state_t *s, uint32_t in, int is_encrypted);

/* The next keystream bit WITHOUT clocking the cipher. MIFARE encrypts each
 * byte's parity bit with the keystream bit that will encrypt the following data
 * bit, so building a frame's parity needs to look at that bit before it is
 * consumed: the sent parity of a plaintext byte is crypto1_oddparity(byte) ^
 * crypto1_peek(s), taken right after the byte's eight clocks. */
uint8_t  crypto1_peek(const crypto1_state_t *s);

/* The tag's nonce PRNG: the 32-bit successor of `x` after `n` shifts of the
 * 16-bit LFSR behind it. In the authentication handshake the tag's answer is
 * crypto1_prng_successor(nt, 64) and the reader's is (nt, 96). */
uint32_t crypto1_prng_successor(uint32_t x, uint32_t n);

/* Odd parity of a byte (1 when the byte has an even number of set bits). MIFARE
 * sends nine bits per byte: the eight data bits and this parity bit XORed with
 * the keystream bit that follows them -- which is why parity cannot be left to
 * the reader and the frame must go out with parity generation disabled. */
uint8_t  crypto1_oddparity(uint8_t x);

#ifdef __cplusplus
}
#endif
