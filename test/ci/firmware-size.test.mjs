// tools/ci/firmware-size.mjs. The partition entries are written from ESP-IDF's
// documented binary format and the figures worked out by hand.
import assert from "node:assert/strict";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { test } from "node:test";

import { measure, report, slotSize } from "../../tools/ci/firmware-size.mjs";

// Magic, type, subtype, offset, size; then 16 bytes of label and 4 of flags.
const entry = (head) => Buffer.concat([Buffer.from(head.replaceAll(" ", ""), "hex"), Buffer.alloc(20)]);
const NVS = entry("aa50 01 02 00900000 00000200");
const OTA_0 = entry("aa50 00 10 00000300 00007c00"); // 0x7C0000 = 7.75 MiB
const OTA_1 = entry("aa50 00 11 00007f00 00007c00");
const SMALL = entry("aa50 00 11 00007f00 00001000"); // 0x100000 = 1 MiB
const END = Buffer.alloc(64, 0xff);

test("the slot is the app partition, and the smallest of them", () => {
  assert.equal(slotSize(Buffer.concat([NVS, OTA_0, OTA_1, END])), 8126464);
  assert.equal(slotSize(Buffer.concat([NVS, OTA_0, SMALL, END])), 1048576);
  assert.throws(() => slotSize(Buffer.concat([NVS, END])), /no app partition/);
});

test("sizes, free space and a board that did not build", () => {
  const text = report([{ name: "V1", size: 7 * 1048576, slot: 8126464 }, { name: "V2" }], "0123456789abcdef");
  assert.match(text, /\*\*Firmware size\*\* · 01234567\n/);
  assert.match(text, /^\| V1 \| 7\.00 MiB \| 7\.75 MiB \| 768 KiB \(9\.7 %\) \|$/m);
  assert.match(text, /^\| V2 \| not built \| \| \|$/m);
  assert.doesNotMatch(text, /⚠️/);
});

test("under 6 % free is flagged, 6 % is not", () => {
  assert.match(report([{ name: "C6", size: 941, slot: 1000 }]), /⚠️ 0 KiB \(5\.9 %\)/);
  assert.doesNotMatch(report([{ name: "C6", size: 940, slot: 1000 }]), /⚠️/);
});

test("images are found in the artifacts, V1 not mistaken for V2", () => {
  const root = mkdtempSync(path.join(tmpdir(), "fwsize-"));
  try {
    const dir = path.join(root, "firmware-v2", "t_display_p4_v2");
    mkdirSync(dir, { recursive: true });
    writeFileSync(path.join(dir, "aether.bin"), Buffer.alloc(1234));
    writeFileSync(path.join(dir, "partition-table.bin"), Buffer.concat([NVS, OTA_0, OTA_1, END]));
    assert.deepEqual(measure(root), [
      { name: "V1" },
      { name: "V2", size: 1234, slot: 8126464 },
      { name: "AIR" },
      { name: "C6" },
      { name: "C5" },
    ]);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});
