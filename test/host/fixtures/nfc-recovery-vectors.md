# Classic key-recovery vectors

The expected keys and keystreams come from nfc-tools/mfoc's `src/crypto1.c`,
not the recovery implementation. Source SHA256:
`0013a477986567c2412e248d4c0bf7925ef561404065783cdfcb4ce1fc627e42`.
Reference: <https://github.com/nfc-tools/mfoc>.

For each nonce, create a fresh Crypto1 state from the 48-bit key, then call
`crypto1_word(state, CUID ^ Nt, 0)` to obtain the 32-bit keystream.
CUID is `11223344`, Nt0 is `01020304`, Nt1 is `05060708`.

| Key | KS0 | KS1 |
|---|---|---|
| A0A1A2A3A4A5 | 7075D0D0 | 5059B189 |
| FFFFFFFFFFFF | FF1F337F | FF3766F4 |

The recovery core is adapted from noproto/FlipperMfkey's GPL-3.0 low-memory
state search at `9928b2ee117f0ed6e5e202f7c06f8ce5797382fa`,
`fap_withnested/mfkey.c`. Expected results are independent of that core.

The same independent mfoc source gives these PRNG answers for input `01020304`:

| Steps | Output |
|---|---|
| 0 | 01020304 |
| 1 | 00810182 |
| 16 | 0304A3BD |
| 64 | 20F8ED56 |
| 128 | 69BECD0B |
| 65535 | D38B0304 |

The port checks both direct jumps and a sequential scan through 65535 steps.

Calibration uses three consecutive known-answer nonces at steps 0, 64 and 128,
with RF and nonce decryption mocked. The expected distance window is 61–67;
missing samples must fail after three attempts, and a static sequence is detected.
