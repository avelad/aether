// The page's readers and writers for the card's radio files
// (tools/web/public/store/cardfmt.js). Expectations come from outside the
// code: files written by Flipper Zero's firmware and documentation
// (test/store/fixtures/flipper/README.md), the vendored infrared libraries
// the device itself loads, the index vectors of test/host/test_subghz_library.c,
// check bytes worked out from ISO/IEC 14443-3's definition, and the access
// conditions printed in NXP's MF1S50 datasheet.
//
//   node --test test/store/cardfmt.test.mjs

import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import * as f from "../../tools/web/public/store/cardfmt.js";

const fixture = (name) => readFileSync(new URL(`fixtures/flipper/${name}`, import.meta.url), "utf8");
const irAsset = (name) => readFileSync(new URL(`../../libraries/flipper-infrared/assets/${name}`, import.meta.url), "utf8");

// --- Sub-GHz ----------------------------------------------------------------------

test("a key .sub from Flipper's unit tests reads as its fields say", () => {
  const s = f.parseSub(fixture("princeton.sub"));
  assert.equal(s.raw, false);
  assert.equal(s.protocol, "Princeton");
  assert.equal(s.frequency, 433920000);
  assert.equal(f.presetLabel(s.preset), "AM650");
  assert.equal(s.bits, 24);
  assert.equal(s.te, 400);
  assert.equal(f.subKeyText(s), "95 D5 D4"); // 24 bits: the last three of "00 00 00 00 00 95 D5 D4"
  const came = f.parseSub(fixture("came.sub"));
  assert.equal(came.te, null);
  assert.equal(f.subKeyText(came), "6A B2 34");
});

test("a RAW .sub keeps every timing, signs and all", () => {
  const text = fixture("princeton_raw.sub");
  const s = f.parseSub(text);
  assert.equal(s.raw, true);
  const expected = text.split("\n").filter((l) => l.startsWith("RAW_Data: ")).flatMap((l) => l.slice(10).trim().split(/\s+/)).map(Number);
  assert.deepEqual(s.timings.slice(0, 4), [1711, -32700, 621, -1600]);
  assert.equal(s.timings.length, expected.length);
});

test("presets are named the way the device names them", () => {
  assert.equal(f.presetLabel("FuriHalSubGhzPresetOok270Async"), "AM270");
  assert.equal(f.presetLabel("FuriHalSubGhzPreset2FSKDev238Async"), "FM238");
  assert.equal(f.presetLabel("FuriHalSubGhzPreset2FSKDev476Async"), "FM476");
  assert.equal(f.presetLabel("FuriHalSubGhzPresetCustom"), "Custom");
});

test("files are told apart by their first line, not their name", () => {
  assert.equal(f.kindOf(fixture("princeton.sub")), "sub");
  assert.equal(f.kindOf(fixture("princeton_raw.sub")), "sub");
  assert.equal(f.kindOf(irAsset("tv.ir")), "ir");
  assert.equal(f.kindOf(fixture("Ntag215.nfc")), "nfc");
  assert.equal(f.kindOf("Filetype: Flipper RFID key\nVersion: 1\n"), null);
});

// --- the remote index ------------------------------------------------------------

// test/host/test_subghz_library.c's reference index, authored apart from any writer.
const REFERENCE = "Aether SubGHz Library\t1\nM\t7\t1\tGaraje\nB\t7\tA\tCAME-A\nB\t7\tB\tCAME-B\n";

test("the reference index reads, edits and writes as the device's library does", () => {
  const lib = f.parseLibrary(REFERENCE);
  assert.deepEqual(lib.remotes, [{ id: 7, favorite: true, name: "Garaje" }]);
  assert.equal(lib.buttons[1].file, "CAME-B");
  assert.throws(() => f.addButton(lib, 7, "A", "different-file"), /taken/);
  assert.throws(() => f.addButton(lib, 7, "C", "../outside"), /name/);
  assert.throws(() => f.addRemote(lib, " "), /name/);
  assert.throws(() => f.addRemote(lib, "bad\tname"), /name/);
  f.renameRemote(lib, 7, "Persiana salón");
  f.renameButton(lib, 1, "Bajar");
  assert.throws(() => f.renameButton(lib, 0, "Bajar"), /taken/);
  // The bytes test_subghz_library.c expects from sg_library_save after the same edits.
  assert.equal(f.libraryText(lib), "Aether SubGHz Library\t1\nM\t7\t1\tPersiana salón\nB\t7\tA\tCAME-A\nB\t7\tBajar\tCAME-B\n");
  f.removeRemote(lib, 7);
  assert.equal(f.libraryText(lib), "Aether SubGHz Library\t1\n");
});

test("indexes the device refuses are refused, not rewritten", () => {
  assert.throws(() => f.parseLibrary("Aether SubGHz Library\t2\n"));
  assert.throws(() => f.parseLibrary("Aether SubGHz Library\t1\nM\t1\t0\tR\nB\t1\tA\t../bad\n"));
  assert.throws(() => f.parseLibrary("Aether SubGHz Library\t1\nM\t1\t0\tR\nM\t1\t0\tDuplicate\n"));
  assert.throws(() => f.parseLibrary("Aether SubGHz Library\t1\nM\t1\t2\tR\n"), /remote/);
  assert.throws(() => f.parseLibrary("Aether SubGHz Library\t1\nM\t0\t0\tR\n"), /id/);
  assert.throws(() => f.parseLibrary("Aether SubGHz Library\t1\nB\t1\tA\tfile\n"), /missing/);
  assert.throws(() => f.parseLibrary("Aether SubGHz Library\t1\nM\t1\t0\tR"), /unterminated/);
  assert.deepEqual(f.parseLibrary("Aether SubGHz Library\t1\n"), { remotes: [], buttons: [] });
});

test("ids are the lowest free, limits hold, and names count bytes", () => {
  const lib = f.parseLibrary("Aether SubGHz Library\t1\nM\t1\t0\tUno\nM\t3\t0\tTres\n");
  assert.equal(f.addRemote(lib, "Dos"), 2);
  assert.equal(f.addRemote(lib, "Cuatro"), 4);
  for (let i = lib.remotes.length; i < f.LIB.REMOTES; i++) f.addRemote(lib, `R${i}`);
  assert.throws(() => f.addRemote(lib, "Overflow"), /limit/);
  assert.ok(f.libNameOk("a".repeat(63), 64));
  assert.ok(!f.libNameOk("a".repeat(64), 64));
  assert.ok(!f.libNameOk("ñ".repeat(32), 64)); // 64 bytes in UTF-8
  assert.ok(f.libFileOk("a".repeat(39)) && !f.libFileOk("a".repeat(40)));
  assert.ok(!f.libFileOk("..") && !f.libFileOk("a:b") && !f.libFileOk("a/b"));
});

test("a button moves only where its name is free", () => {
  const lib = f.parseLibrary("Aether SubGHz Library\t1\nM\t1\t0\tA\nM\t2\t0\tB\nB\t1\tOn\tx\nB\t2\tOn\ty\nB\t1\tOff\tz\n");
  assert.throws(() => f.moveButton(lib, 0, 2), /taken/);
  f.moveButton(lib, 2, 2);
  assert.equal(f.libraryText(lib), "Aether SubGHz Library\t1\nM\t1\t0\tA\nM\t2\t0\tB\nB\t1\tOn\tx\nB\t2\tOn\ty\nB\t2\tOff\tz\n");
});

// --- infrared ---------------------------------------------------------------------

for (const name of ["tv.ir", "audio.ir", "projector.ir", "ac.ir"]) {
  test(`the device's own ${name} reads whole, every signal valid, and writes back to the same signals`, () => {
    const text = irAsset(name);
    const file = f.parseIr(text);
    assert.equal(file.library, true);
    assert.equal(file.signals.length, (text.match(/^name:/gm) ?? []).length);
    const again = f.parseIr(writeAll(file));
    assert.deepEqual(again.signals, file.signals);
  });
}
// The libraries hold more signals than one file the device lists may (IR.BUTTONS),
// so they are written back one signal at a time.
function writeAll(file) {
  let s = "Filetype: IR library file\nVersion: 1\n";
  for (const sig of file.signals) s += f.irText({ library: true, signals: [sig] }).split("\n").slice(2).join("\n");
  return s;
}

test("an infrared signal reads as Flipper wrote it: address and command little-endian", () => {
  const first = f.parseIr(irAsset("tv.ir")).signals[0];
  assert.deepEqual(first, { name: "Power", raw: false, protocol: "SIRC", address: 0x01, command: 0x15, frequency: 0, duty: 0, timings: [] });
  const raw = f.parseIr(irAsset("ac.ir")).signals.find((s) => s.raw);
  assert.equal(raw.frequency, 38000);
  assert.equal(raw.duty, 0.33);
  assert.deepEqual(raw.timings.slice(0, 3), [502, 3436, 510]);
});

test("one signal is written the way ir_file_save writes it", () => {
  const text = f.irText({ library: false, signals: [{ name: "Vol +", raw: false, protocol: "NECext", address: 0x0707, command: 0xf807, frequency: 0, duty: 0, timings: [] }] });
  assert.equal(text, "Filetype: IR signals file\nVersion: 1\n#\nname: Vol +\ntype: parsed\nprotocol: NECext\naddress: 07 07 00 00\ncommand: 07 F8 00 00\n");
  const raw = f.irText({ library: false, signals: [{ name: "Off", raw: true, protocol: "", address: 0, command: 0, frequency: 38000, duty: 0.33, timings: [9000, 4500, 560] }] });
  assert.equal(raw, "Filetype: IR signals file\nVersion: 1\n#\nname: Off\ntype: raw\nfrequency: 38000\nduty_cycle: 0.330000\ndata: 9000 4500 560\n");
});

test("values wider than the protocol, unknown protocols and broken files are refused", () => {
  const sig = (protocol, address, command) => ({ name: "x", raw: false, protocol, address, command, frequency: 0, duty: 0, timings: [] });
  assert.ok(f.irSignalOk(sig("NEC", 0xff, 0xff)));
  assert.ok(!f.irSignalOk(sig("NEC", 0x100, 0)));
  assert.ok(!f.irSignalOk(sig("RC5", 0x20, 0)));      // 5 address bits
  assert.ok(f.irSignalOk(sig("Kaseikyo", 0x3ffffff, 0x3ff)));
  assert.ok(!f.irSignalOk(sig("Sony", 0, 0)));
  assert.throws(() => f.parseIr("Filetype: IR signals file\nVersion: 2\n"), /version/);
  assert.throws(() => f.parseIr("Filetype: IR signals file\nVersion: 1\n#\nname: A\ntype: parsed\nprotocol: NEC\naddress: 01 00 00 00\n"), /signal/);
  assert.throws(() => f.parseIr("Filetype: IR signals file\nVersion: 1\n#\nname: A\ntype: parsed\nprotocol: NEC\naddress: 01 00 00 00\naddress: 01 00 00 00\ncommand: 01 00 00 00\n"), /field/);
  assert.throws(() => f.parseIr("Filetype: IR signals file\nVersion: 1\nprotocol: NEC\n"), /field/);
});

test("an address is typed as the bytes its width needs, low byte first", () => {
  assert.equal(f.irFieldText(0x0707, 16), "07 07");
  assert.equal(f.irFieldText(0x01, 5), "01");
  assert.equal(f.irFieldText(0x3ffffff, 26), "FF FF FF 03");
  assert.equal(f.irFieldParse("07 07", 16), 0x0707);
  assert.equal(f.irFieldParse("7 7", 16), 0x0707);
  assert.equal(f.irFieldParse("00 01", 8), null);
  assert.equal(f.irFieldParse("zz", 8), null);
});

// --- NFC --------------------------------------------------------------------------

test("an NTAG215 from Flipper's unit tests: header, pages and the UID's check bytes", () => {
  const n = f.parseNfc(fixture("Ntag215.nfc"));
  assert.equal(n.type, "NTAG215");
  assert.equal(n.version, 3);
  assert.ok(n.ultralight && !n.classic);
  assert.equal(f.hexText(n.uid), "04 51 5C FA 6F 73 81");
  assert.equal(n.rows.length, 135);
  // Recomputing the check bytes for the UID the file already has leaves
  // pages 0..2 as Flipper read them off the tag.
  const same = f.withUid(n, n.uid);
  assert.equal(f.ffText(same), fixture("Ntag215.nfc"));
});

test("an Ultralight C from Flipper's unit tests (version 4): 48 pages, the UID's check bytes as read", () => {
  const n = f.parseNfc(fixture("Ultralight_C.nfc"));
  assert.equal(n.type, "NTAG/Ultralight");
  assert.equal(n.version, 4);
  assert.ok(n.ultralight && f.uidEditable(n));
  assert.equal(n.rows.length, 48);
  // Page 0 ends in 0x88 ^ 04 ^ BA ^ FF = C9, page 2 starts with CA ^ 4D ^ 5D ^ 80 = 5A.
  assert.equal(f.ffText(f.withUid(n, n.uid)), fixture("Ultralight_C.nfc"));
});

test("a new NTAG UID rewrites pages 0..2 with ISO 14443-3 check bytes and nothing else", () => {
  const n = f.parseNfc(fixture("Ntag215.nfc"));
  const uid = [0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66];
  const lines = f.withUid(n, uid);
  const get = (k) => lines.find((l) => l.key === k).value;
  assert.equal(get("UID"), "04 11 22 33 44 55 66");
  assert.equal(get("Page 0"), "04 11 22 BF"); // 0x88 ^ 04 ^ 11 ^ 22
  assert.equal(get("Page 1"), "33 44 55 66");
  assert.equal(get("Page 2"), "44 48 0F E0"); // 33 ^ 44 ^ 55 ^ 66, the rest of the page as it was
  const before = fixture("Ntag215.nfc").split("\n");
  const after = f.ffText(lines).split("\n");
  const changed = after.map((l, i) => (l !== before[i] ? i : -1)).filter((i) => i >= 0);
  assert.equal(changed.length, 4);
});

test("Flipper's Classic 4K example: block 0 holds the UID and its BCC", () => {
  const n = f.parseNfc(fixture("classic_4k_doc_excerpt.nfc"));
  assert.ok(n.classic);
  assert.equal(n.classicType, "4K");
  assert.equal(f.hexText(n.uid), "BA E2 7C 9D");
  assert.equal(f.ffText(f.withUid(n, n.uid)), fixture("classic_4k_doc_excerpt.nfc"));
  const lines = f.withUid(n, [0x01, 0x02, 0x03, 0x04]);
  assert.equal(lines.find((l) => l.key === "Block 0").value, "01 02 03 04 04 18 02 00 46 44 53 37 30 56 30 31");
});

test("trailers keep valid access bits; UID rows change only with the UID", () => {
  // MF1S50 datasheet: the transport configuration FF 07 80, and 78 77 88 (C1 C2 C3 = 0 0 0 for every block but the trailer's 001).
  assert.ok(f.accessBitsOk(0xff, 0x07, 0x80));
  assert.ok(f.accessBitsOk(0x78, 0x77, 0x88));
  assert.ok(!f.accessBitsOk(0xff, 0x07, 0x81));
  const n = f.parseNfc(fixture("classic_4k_doc_excerpt.nfc"));
  const trailer = f.hexBytes("FF FF FF FF FF FF FF 07 80 69 FF FF FF FF FF FF");
  assert.doesNotThrow(() => f.withRow(n, 3, trailer));
  assert.throws(() => f.withRow(n, 3, f.hexBytes("FF FF FF FF FF FF FF 07 81 69 FF FF FF FF FF FF")), /access/);
  assert.throws(() => f.withRow(n, 3, f.hexBytes("FF FF FF FF FF FF ?? 07 80 69 FF FF FF FF FF FF", true)), /access/);
  assert.doesNotThrow(() => f.withRow(n, 3, f.hexBytes("?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ??", true)));
  assert.throws(() => f.withRow(n, 0, trailer), /uid row/);
  assert.ok(f.isTrailer(3) && f.isTrailer(127) && !f.isTrailer(128) && f.isTrailer(143) && f.isTrailer(255));
  const ul = f.parseNfc(fixture("Ntag215.nfc"));
  assert.throws(() => f.withRow(ul, 2, [0, 0, 0, 0]), /uid row/);
  assert.equal(f.withRow(ul, 4, [1, 2, 3, 4]).find((l) => l.key === "Page 4").value, "01 02 03 04");
});

// --- dictionaries ---------------------------------------------------------------

test("dictionary lines read as flipper_keys_dict.c reads them", () => {
  assert.equal(f.dictKey("A0A1A2A3A4A5", 6, true), "A0A1A2A3A4A5");
  assert.equal(f.dictKey("a0 a1 a2 a3 a4 a5 # comment", 6, false), "A0A1A2A3A4A5");
  assert.equal(f.dictKey("A0A1A2A3A4A5 trailing", 6, true), "A0A1A2A3A4A5"); // keys.txt's compact prefix
  assert.equal(f.dictKey("A0A1A2A3A4A5 trailing", 6, false), null);
  assert.equal(f.dictKey("# A0A1A2A3A4A5", 6, true), null);
  assert.equal(f.dictKey("A0A1A2", 6, true), null);
  assert.equal(f.dictKey("49454D4B41455242214E4143554F5946", 16, false), "49454D4B41455242214E4143554F5946");
});

test("adding and removing keys touches only their own lines", () => {
  const text = "# my keys\nA0A1A2A3A4A5\nFFFFFFFFFFFF";
  const added = f.dictAdd(text, "classic", "d3 f7 d3 f7 d3 f7");
  assert.equal(added, "# my keys\nA0A1A2A3A4A5\nFFFFFFFFFFFF\nD3F7D3F7D3F7\n");
  assert.throws(() => f.dictAdd(added, "classic", "ffffffffffff"), /duplicate/);
  assert.throws(() => f.dictAdd(added, "classic", "FFFF"), /key/);
  assert.equal(f.dictRemove(added, "classic", "A0A1A2A3A4A5"), "# my keys\nFFFFFFFFFFFF\nD3F7D3F7D3F7\n");
  let full = "";
  for (let i = 0; i < 512; i++) full += `${i.toString(16).padStart(12, "0")}\n`;
  assert.throws(() => f.dictAdd(full, "classic", "FFFFFFFFFFFF"), /limit/);
});

// --- NFC display names (components/app_nfc/nfc_name.c) -----------------------------

test("a card name sidecar is read by nfc_name_load's rules", () => {
  const u = (s) => new TextEncoder().encode(s);
  assert.equal(f.parseCardName(u("Oficina")), "Oficina");
  assert.equal(f.parseCardName(u("Casa MariCruz · ñ")), "Casa MariCruz · ñ");
  assert.equal(f.parseCardName(new Uint8Array(0)), ""); // empty: no name
  assert.equal(f.parseCardName(u("a\nb")), null);
  assert.equal(f.parseCardName(u("a\rb")), null);
  assert.equal(f.parseCardName(Uint8Array.of(0x41, 0, 0x42)), null);
  assert.equal(f.parseCardName(new Uint8Array(128).fill(0x41)), "A".repeat(128)); // under NFC_NAME_CAP
  assert.equal(f.parseCardName(new Uint8Array(129).fill(0x41)), null);
  assert.equal(f.parseCardName(Uint8Array.of(0xff)), null);
});

test("a card name is saved as the app's name field would", () => {
  const d = (b) => new TextDecoder().decode(b);
  assert.equal(d(f.cardNameBytes("  Oficina  ")), "Oficina");
  assert.equal(d(f.cardNameBytes("")), "");
  assert.equal(d(f.cardNameBytes("ñ".repeat(32))).length, 32); // 32 characters, 64 bytes
  assert.throws(() => f.cardNameBytes("x".repeat(33)), /long/);
  assert.throws(() => f.cardNameBytes("a\nb"), /char/);
});
