# Classic listener known-answer frames

The listener test uses an independent Crypto1 implementation:
[nfc-tools/mfoc crypto1.c](https://github.com/nfc-tools/mfoc/blob/master/src/crypto1.c)
and its `crapto1.h`. SHA-256:

- crypto1.c: `0013a477986567c2412e248d4c0bf7925ef561404065783cdfcb4ce1fc627e42`
- crapto1.h: `0b7486e70ebcb0cb1f644e479dbeeb92a3ec6dbd35d585ca35cc37671743ba6b`

Inputs: key A `FFFFFFFFFFFF`, CUID `11223344`, card nonce `01020304`, reader
nonce `AABBCCDD`. CRC-A uses initial value `6363`, reflected polynomial `8408`.
Encrypted parity is odd plaintext parity XOR the filter output after each byte;
its packing is least-significant bit first. Parity clocks no additional cipher
bits. All frames below share one authentication session.

| Frame | Ciphertext | Packed encrypted parity |
|---|---|---|
| Reader nonce | `2d8bed05` | `05` |
| Reader response | `9b142eb2` | `0e` |
| Card response | `9a4261fc` | `06` |
| READ block 1 + CRC | `fc9179f2` | `01` |
| Block bytes 00..0f + CRC | `a4a8fa1088aabae62de538e8fd0effcb3626` | `bc2a02` |
| WRITE block 1 + CRC | `b88cf5d4` | `02` |
| ACK, four bits | `0b` | none |
| Block bytes f0..ff + CRC | `0a60f742b341da83e2e397aa23199c0aee08` | `66d800` |
| ACK, four bits | `0f` | none |

The test runs these frames against the actual vendored Classic listener for
Mini, 1K and 4K. The signal test independently compares RMT edges with the PICC
Manchester diagram: SOF one, LSB-first data and parity, four fc/16 pulses in the
selected half of each 128/fc bit. It checks cumulative timing at 80 MHz and an
idle-low ending. These host checks do not establish RF timing or reception by
a physical reader.

The 4K case uses sector 39, block 254 (trailer 255), with the same key/nonce
inputs. Its encrypted READ is `fc6e01fd` (parity `01`) and WRITE is `b8738ddb`
(parity `02`); encrypted data/ACK responses are identical because frame lengths
and the clocked keystream are unchanged. This exercises the high sector beyond
the 32-sector/four-block boundary.
