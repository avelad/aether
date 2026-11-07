# DESFire authentication and Type-4 content vectors

The protocol reference is libfreefare at
[`c2b0cfa4b9fb0e4be88604f00b7a2405618d5abc`](https://github.com/nfc-tools/libfreefare/tree/c2b0cfa4b9fb0e4be88604f00b7a2405618d5abc):
the complete `authenticate()` and `read_data()` functions in
`libfreefare/mifare_desfire.c`, session-key construction in
`mifare_desfire_key.c`, and CBC/CMAC/CRC processing in
`mifare_desfire_crypto.c`. These functions distinguish legacy DES/2K3DES
authentication from ISO 3K3DES and AES EV1 authentication. The adapter uses
mbedtls primitives, bounded allocations, cancellation and operation-local keys.

`nfc-desfire-auth.h` contains fixed wire transcripts for all four key types and
plain, MACed and encrypted reads. The target exercises each transcript and
additional AuthenticateISO transcripts with eight-byte nonces for DES/2K3DES.
Inputs are:

- authentication key: ascending bytes from `00`, of length 8/16/24/16;
- reader challenge: ascending bytes from `00`, of length 8/8/16/16;
- card challenge: ascending bytes from `10`, of the same challenge length;
- key number: zero;
- read command: `BD 01 00 00 00 04 00 00`;
- file bytes: `DE AD BE EF`.

`test/host/generate_nfc_desfire_vectors.py` generates the fixed headers using
OpenSSL ECB operations and explicit CBC chaining; it imports no Aether code.
Legacy authentication sends CBC with the DES decryption primitive and resets
the IV between authentication messages. ISO/AES retain CBC chaining through
the mutual challenge. Session keys use the reference's exact RndA/RndB slices.
Encrypted legacy replies carry CRC-A over data; ISO/AES replies carry the
DESFire CRC32 over data plus status. Padding and reply MACs are independently
constructed. Regenerate from the repository root with:

```sh
python3 test/host/generate_nfc_desfire_vectors.py
```

The CMAC tests also use the empty, one-block and forty-byte examples from
[NIST SP 800-38B](https://csrc.nist.gov/pubs/sp/800/38/b/upd1/final), with AES key
`2B7E151628AED2A6ABF7158809CF4F3C`. They are known answers, not a round trip.

`nfc-desfire-protected.h` describes a complete AES-authenticated application:
directory/settings/version reads maintain the chained CMAC IV, a four-byte
encrypted file changes that IV, and a following protected empty file is
retained as read. Tests alter a metadata CMAC, authenticate with a corrupted
card token, and exercise a closed PICC directory with direct selection of the
explicitly provided AID. No failed integrity check publishes file plaintext.
The native file tests also reject malformed read markers and check that supplied
authentication keys are absent from saved documents.

`nfc-desfire-ev2.h` uses [NXP MF2DL(H)x0](https://www.nxp.com/docs/en/data-sheet/MF2DLHX0.pdf)
§9.1 for AuthenticateEV2First, session keys, command counters and Full mode.
The fixed transaction ID is `11 22 33 44`. The encrypted pre-read returns
`DE AD BE EF` from offset 2, and the verified write replaces those four
bytes with `AA BB CC DD`. Independent tests reject bad range, cancellation,
and an altered response after the write.
The NonFirst transcript switches to a second key after two protected commands.
Its next encrypted read uses the original transaction ID and the retained
counter with the new session keys. The target also rejects NonFirst outside
an authenticated EV2 session and clears authentication on a bad token.

Type-4 tests use NXP
[AN11004](https://www.nxp.com/docs/en/application-note/AN11004.pdf) for NDEF
selection and capability-container fields. Selected ISO-file tests use the
FCI/FCP mapping in the complete `iso7816_process_fci_nested()` function in
[OpenSC](https://github.com/OpenSC/OpenSC/blob/master/src/libopensc/iso7816.c)
and the file-control tags in
[ETSI TS 102 222](https://www.etsi.org/deliver/etsi_ts/102200_102299/102222/13.00.00_60/ts_102222v130000p.pdf):
`80` file size, `82` descriptor and `62`/`64`/`6F` templates. Independent
transcripts cover Type-4A/B NDEF, explicit AID/file selection, transparent and
record files, EOF, invalid TLV lengths and cancellation. Native Type-4B
fixtures retain UID/PUPI and ATQB application/protocol information.

ISO-DEP transcripts follow RFAL's PCD and PICC state machines. A chained
command receives R-ACK with the current block number. An accepted fragment
advances the shared number, including during a chained reply before the next
command. Transcripts also cover retransmission and WTX.
Host checks establish wire logic and integrity handling. They do not establish
physical card timing, protected-card interoperability or RF range.
