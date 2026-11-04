# Ultralight reference vectors

`test_nfc_ultralight.c` uses independently listed geometry, public memory limits,
physical sector addresses and authentication bytes. Expected values are not
produced by Aether's profile helpers or by a serializer round trip.

Primary references:

- NXP [MF0ICU1](https://www.nxp.com/docs/en/data-sheet/MF0ICU1.pdf), memory organization:
  16 pages, user pages 4–15.
- NXP [NTAG203](https://www.digikey.com/htmldatasheets/production/3566373/0/0/1/ntag203.pdf), §8.5: 42 pages, user pages 4–39,
  dynamic locks at 40 and the counter at 41.
- NXP [MF0ICU2](https://www.nxp.com/docs/en/data-sheet/MF0ICU2.pdf), §7.5:
  48 pages, user pages 4–39, locks/counter/authentication at 40–43,
  write-only 3DES key at 44–47.
- NXP [MF0ULX1](https://www.nxp.com/docs/en/data-sheet/MF0ULX1.pdf), memory organization
  and GET_VERSION: EV1 totals 20/41, user ranges 4–15/4–35.
- NXP [NTAG213/215/216](https://www.nxp.com/docs/en/data-sheet/NTAG213_215_216.pdf):
  totals 45/135/231, user ranges 4–39/4–129/4–225.
- NXP NT3H1101/NT3H1201, §8.3 (manufacturer data sheet
  [distribution copy](https://www.farnell.com/datasheets/1854529.pdf)):
  888/1904 user bytes; original I2C 1K user pages 04h–E1h in sector 0;
  2K user pages from sector 0/04h through sector 1/DFh. Configuration
  E8h/E9h is in sector 0/1 respectively; session registers are sector 3/F8h/F9h.
- NXP [NT3H2111/NT3H2211](https://www.nxp.com/docs/en/data-sheet/NT3H2111_2211.pdf),
  §8.3.1 and §8.3.9: Plus user pages 04h–E1h in sector 0; Plus 2K also
  has all 256 pages of sector 1. Sector 0/E2h–E9h and ECh/EDh are not
  user restoration destinations. The native compact arrays contain 236/492 pages.

The I2C tests exercise every valid native listener address against the explicit
physical-to-compact conversion, including configuration, session registers and
Plus 2K sector 1/E5h (user data, not the sector 0 password). They also send real
READ commands through the native listener. The real native poller is stepped
through public and authenticated reads of all twelve models. Public reads never
attempt a password; the C classification challenge is not a key guess. Hidden
secret pages keep a capture partial, while a full user area can still be restored.

The 3DES transcript is generated independently with OpenSSL `enc -des-ede-cbc
-nopad`, key `000102030405060708090a0b0c0d0e0f`, RndA `0001020304050607`,
RndB `1011121314151617`, using the MF0ICU2 mutual-authentication CBC chaining:

- encrypted RndB, zero IV: `970bb3c1a7b10ae6`;
- encrypted RndA + rotated RndB, IV = encrypted RndB:
  `82ea82cbac23d6abf24940fad5baecbc`;
- encrypted rotated RndA, IV = preceding ciphertext's final block:
  `419c0bea9dee32f4`.

The test's card returns these fixed bytes and checks the emitted second message;
Aether/mbedtls must authenticate and preserve all sixteen key bytes. Restoration
checks the independent user ranges, sector selection, read-back, partial failure,
source geometry, selection NAK rejection before any write and cancellation. ASan/UBSan cover page and buffer boundaries.
These checks do not establish on-air timing or card-specific lock behavior.

## Official Ultralight C dictionary

The verbatim asset comes from Flipper firmware
[`7f0b6e1c14431708cfde75ae1ba13df59e868041`](https://github.com/flipperdevices/flipperzero-firmware/blob/7f0b6e1c14431708cfde75ae1ba13df59e868041/applications/main/nfc/resources/nfc/assets/mf_ultralight_c_dict.nfc).
It contains 48 keys. Its SHA-256 is
`ab1a9ef938753aba653a884b09ba299e623baa91179768d97957615848694909`.
The host test embeds the original bytes with contiguous linker start/end labels
and checks their hash independently in the Python runner.

The fixed OpenSSL key above is candidate seven in that asset. The scripted
card rejects every other authentication token; it does not derive expected
messages from Aether's crypto. A two-key user file places the same valid key
second and must stop before consulting the system dictionary. Exhaustion must
try exactly 48 keys and retain only pages 0–3 on the read-protected card.
A read failure at page ten after successful authentication must retain ten
pages, not a complete 48-page dump. Additional cases cover changed UID,
cancellation between authentication messages, non-C rejection and user-file
limits. The existing six-byte Classic dictionary suite runs as a regression.
