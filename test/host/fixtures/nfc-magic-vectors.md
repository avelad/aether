# Magic cloning reference vectors

`test_nfc_magic.c` checks commands against the independent primary
[Proxmark3 magic-card notes](https://github.com/RfidResearchGroup/proxmark3/blob/master/doc/magic_cards_notes.md),
including Gen1's 7-bit `40`, Gen1A's subsequent `43`, Gen1B's single-command
backdoor, four-bit ACK, `A0`/data/READ verification and block 0 written last.

The GTU transcript checks `CF <password> CC` revision before `C6` configuration,
`CD <block> <16 bytes>` write, `CE <block>` read-back and `F0 <30 bytes>`
configuration. There is no permanent-fuse `F1` command. Four-byte Ultralight
pages are zero-padded to sixteen bytes, including the final page. Signature,
version, PWD/PACK slots and the final configuration are checked separately.

Generation coverage follows the official Flipper NFC Magic plugin at
[55328b486971e49078a955a7c086e4463fa6843b](https://github.com/flipperdevices/flipperzero-good-faps/tree/55328b486971e49078a955a7c086e4463fa6843b/nfc_magic/magic):
Gen1A/1B, Gen2/CUID, Gen4 GTU. The adapter uses explicit wire offsets and checked
lengths. Gen2's complete 9/13-byte ATS fingerprints exclude CRC; a Classic card
without one is only a possible Gen2 until writing proves block 0 is writable.

Classic ACL expectations come from NXP
[MF1S50YYX/V1](https://www.nxp.com/docs/en/data-sheet/MF1S50YYX_V1.pdf),
access-condition tables: transport `FF 07 80` makes Key B readable data,
so authentication must use Key A; `00 F0 FF` denies the required writes.
The transaction oracle checks both current keys, target identity, all block
contents, trailer/key handover, manufacturer write before sector 0's trailer,
and read-back failures. Missing target keys and locked ACLs refuse before any
write. Mini/1K/4K, full-source validity, invalid ACL complements, cancellation
and partial copies are covered. `test_nfc_magic_session.c` checks the actual session adapter: a swapped UID
is rejected before authentication or writing, an attempted first write is
tracked even when verification fails, and a fresh UID/ATQA/SAK check and
cancellation gate completion. Hardware generation detection, RF timing and
physical clone compatibility remain device checks.

Discovery tests check Gen1 UID matching and Gen4's exact default-password
revision-only command (no configuration query), a recognized Gen2 ATS and
inconclusive Classic fallback. Identification performs no block authentication
or writes. Simulator read scenarios check positive-only badges in normal
discovery and memory results, across both orientations and six languages.
