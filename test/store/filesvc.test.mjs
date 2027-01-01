// The store's file-service client and package reader (tools/web/public/store/).
// Expectations come from outside the code: COBS from the examples in Cheshire
// and Baker's paper as Wikipedia tabulates them, CRC-32 from the CRC
// catalogue's check value, and packages signed here with node:crypto's own
// Ed25519, not with tools/apps/aeapp.py.
//
//   node --test test/store/filesvc.test.mjs

import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash, generateKeyPairSync, sign } from "node:crypto";
import { cobsDecode, cobsEncode, crc32, frame, unframe, FileSvc, Cancelled, T, S, DATA_MAX } from "../../tools/web/public/store/filesvc.js";
import * as aeapp from "../../tools/web/public/store/aeapp.js";

const u8 = (...a) => Uint8Array.from(a);
const range = (from, n) => Uint8Array.from({ length: n }, (_, i) => (from + i) & 0xff);
const cat = (...parts) => {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let o = 0;
  for (const p of parts) { out.set(p, o); o += p.length; }
  return out;
};

test("COBS: the reference examples, both ways", () => {
  const cases = [
    [u8(0x00), u8(0x01, 0x01)],
    [u8(0x00, 0x00), u8(0x01, 0x01, 0x01)],
    [u8(0x00, 0x11, 0x00), u8(0x01, 0x02, 0x11, 0x01)],
    [u8(0x11, 0x22, 0x00, 0x33), u8(0x03, 0x11, 0x22, 0x02, 0x33)],
    [u8(0x11, 0x22, 0x33, 0x44), u8(0x05, 0x11, 0x22, 0x33, 0x44)],
    [u8(0x11, 0x00, 0x00, 0x00), u8(0x02, 0x11, 0x01, 0x01, 0x01)],
    [range(1, 254), cat(u8(0xff), range(1, 254))],
    [cat(u8(0), range(1, 254)), cat(u8(0x01, 0xff), range(1, 254))],
    [range(1, 255), cat(u8(0xff), range(1, 254), u8(0x02, 0xff))],
    [cat(range(2, 254), u8(0)), cat(u8(0xff), range(2, 254), u8(0x01, 0x01))],
    [cat(range(3, 253), u8(0, 1)), cat(u8(0xfe), range(3, 253), u8(0x02, 0x01))],
  ];
  for (const [raw, enc] of cases) {
    assert.deepEqual(cobsEncode(raw), enc);
    assert.deepEqual(cobsDecode(enc), raw);
  }
  assert.equal(cobsDecode(u8(0x03, 0x11, 0x00, 0x22)), null, "a zero inside");
  assert.equal(cobsDecode(u8(0x05, 0x11)), null, "a short block");
});

test("CRC-32: the catalogue's check value", () => {
  assert.equal(crc32(new TextEncoder().encode("123456789")), 0xcbf43926);
  assert.equal(crc32(new Uint8Array(0)), 0);
});

test("frames: round trip, and a changed bit is refused", () => {
  const payload = range(0, DATA_MAX + 4);
  const f = frame(T.PUT_DATA, 7, payload);
  assert.equal(f[0], 0);
  assert.equal(f[f.length - 1], 0);
  const got = unframe(f.subarray(1, f.length - 1));
  assert.equal(got.type, T.PUT_DATA);
  assert.equal(got.seq, 7);
  assert.deepEqual(got.payload, payload);
  const bad = f.slice(1, f.length - 1);
  bad[5] ^= 1;
  assert.equal(unframe(bad), null);
});

/**
 * A device in memory: the protocol as docs/FILE-SERVICE.md gives it, written
 * from the document, with access granted. It answers in batches, as a serial
 * line delivers them, so pipelined replies arrive together.
 */
function fakeDevice({ refuse = 0 } = {}) {
  const files = new Map();
  const ended = []; // one entry per INSTALL_END: whether every byte was in
  let inst = null;
  let put = null;
  const dec = new TextDecoder();
  let svc;
  let buf = [];
  const path = (p, o) => [dec.decode(p.subarray(o + 1, o + 1 + p[o])), o + 1 + p[o]];
  const answer = (type, seq, status, body = new Uint8Array(0)) => frame(type | T.RESPONSE, seq, cat(u8(status), body));
  function handle(type, seq, p) {
    const v = new DataView(p.buffer, p.byteOffset, p.length);
    if (type === T.PUT_BEGIN) {
      const [name, o] = path(p, 0);
      put = { name, size: v.getUint32(o, true), data: [] };
      return answer(type, seq, S.OK);
    }
    if (type === T.PUT_DATA) {
      const off = v.getUint32(0, true);
      if (!put || off !== put.data.length) return answer(type, seq, S.STATE);
      put.data.push(...p.subarray(4));
      return answer(type, seq, S.OK);
    }
    if (type === T.PUT_END) {
      const data = Uint8Array.from(put.data);
      const ok = createHash("sha256").update(data).digest().equals(Buffer.from(p));
      if (ok) files.set(put.name, data);
      put = null;
      return answer(type, seq, ok ? S.OK : S.HASH);
    }
    if (type === T.INSTALL_BEGIN) {
      // §4: u32 size, then the image's first 416 bytes.
      if (p.length !== 4 + 416) return answer(type, seq, S.REQUEST);
      if (refuse) return answer(type, seq, refuse);
      inst = { size: v.getUint32(0, true), head: p.slice(4), data: [] };
      return answer(type, seq, S.OK);
    }
    if (type === T.INSTALL_DATA) {
      if (!inst || v.getUint32(0, true) !== inst.data.length) return answer(type, seq, S.STATE);
      inst.data.push(...p.subarray(4));
      return answer(type, seq, S.OK);
    }
    if (type === T.INSTALL_END) {
      const whole = !!inst && inst.data.length === inst.size;
      if (whole) files.set("(system)", Uint8Array.from(inst.data));
      ended.push(whole);
      inst = null;
      return answer(type, seq, whole ? S.OK : S.STATE);
    }
    if (type === T.STAT) {
      const [name] = path(p, 0);
      const f = files.get(name);
      if (!f) return answer(type, seq, S.NOTFOUND);
      const b = new Uint8Array(9);
      new DataView(b.buffer).setUint32(1, f.length, true);
      return answer(type, seq, S.OK, b);
    }
    if (type === T.READ) {
      const [name, o] = path(p, 0);
      const off = v.getUint32(o, true), len = v.getUint16(o + 4, true);
      return answer(type, seq, S.OK, files.get(name).subarray(off, off + len));
    }
    if (type === T.HASH) {
      const [name] = path(p, 0);
      return answer(type, seq, S.OK, new Uint8Array(createHash("sha256").update(files.get(name)).digest()));
    }
    return answer(type, seq, S.UNKNOWN);
  }
  let queued = [];
  const write = async (bytes) => {
    for (const b of bytes) {
      if (b) { buf.push(b); continue; }
      if (!buf.length) continue;
      const f = unframe(Uint8Array.from(buf));
      buf = [];
      if (f) queued.push(handle(f.type, f.seq, f.payload));
    }
    // Replies go out together, a moment later.
    setTimeout(() => {
      if (queued.length) svc.feed(cat(u8(0x49, 0x20, 0x6c, 0x6f, 0x67, 0x0a), ...queued)); // "I log\n" first
      queued = [];
    }, 1);
  };
  svc = new FileSvc(write);
  return { svc, files, ended };
}

test("write then read: the bytes on the device are the bytes sent", async () => {
  const { svc, files } = fakeDevice();
  const data = Uint8Array.from({ length: 3 * DATA_MAX + 123 }, (_, i) => (i * 31 + 7) & 0xff);
  const seen = [];
  await svc.write("apps/x.aeapp", data, (n) => seen.push(n));
  assert.deepEqual(files.get("apps/x.aeapp"), data);
  assert.equal(seen.at(-1), data.length);
  assert.deepEqual(await svc.read("apps/x.aeapp"), data);
});

const image = Uint8Array.from({ length: 5 * DATA_MAX + 77 }, (_, i) => (i * 13 + 5) & 0xff);

test("install: the system written is the image sent, after the person accepts", async () => {
  const { svc, files, ended } = fakeDevice();
  const seen = [];
  await svc.install(image, { begun: () => seen.push("begun"), progress: (n) => seen.push(n) });
  assert.deepEqual(files.get("(system)"), image);
  assert.equal(seen[0], "begun");
  assert.equal(seen.at(-1), image.length);
  assert.deepEqual(ended, [true]);
});

test("install: a refusal carries its status and sends nothing", async () => {
  const { svc, ended } = fakeDevice({ refuse: S.DENIED });
  await assert.rejects(svc.install(image, { begun: () => assert.fail("begun") }), (e) => e.status === S.DENIED);
  assert.deepEqual(ended, []);
});

test("install: cancelling ends it before the last byte", async () => {
  const { svc, files, ended } = fakeDevice();
  const stop = new AbortController();
  await assert.rejects(svc.install(image, { signal: stop.signal, progress: () => stop.abort() }), Cancelled);
  assert.deepEqual(ended, [false]);
  assert.equal(files.has("(system)"), false);
});

test("aeapp: a package signed with node:crypto reads and verifies", async () => {
  const { publicKey, privateKey } = generateKeyPairSync("ed25519");
  const enc = new TextEncoder();
  const entry = (name, data) => {
    const n = enc.encode(name);
    const h = new Uint8Array(2 + n.length + 4);
    const v = new DataView(h.buffer);
    v.setUint16(0, n.length, true);
    h.set(n, 2);
    v.setUint32(2 + n.length, data.length, true);
    return cat(h, data);
  };
  const manifest = { id: "demo", version: "1.2.3", api: "1.0", name: { en: "Demo" }, requires: ["lora"] };
  const head = new Uint8Array(16);
  head.set(enc.encode("AEAPP\x1a"));
  new DataView(head.buffer).setUint16(6, 1, true);
  new DataView(head.buffer).setUint32(8, 2, true);
  const body = cat(head, entry("manifest.json", enc.encode(JSON.stringify(manifest))), entry("app.elf", range(0, 500)));
  const msg = cat(enc.encode("AEAPP-SIG-v1"), createHash("sha512").update(body).digest());
  const key = publicKey.export({ format: "jwk" });
  const raw = Buffer.from(key.x, "base64url");
  const trailer = cat(enc.encode("AESIG\x1a"), u8(1, 0), raw, sign(null, msg, privateKey));
  const pkg = cat(body, trailer);

  const r = aeapp.read(pkg);
  assert.deepEqual(r.manifest, manifest);
  assert.equal(r.signer, raw.toString("hex"));
  assert.equal(await aeapp.verify(pkg), true);
  const bad = pkg.slice();
  bad[40] ^= 1;
  assert.equal(await aeapp.verify(bad), false);
  assert.deepEqual(aeapp.manifest(pkg.subarray(0, 120), pkg.length), manifest, "from the leading bytes");
  assert.equal(aeapp.fits(manifest, { api: "1.0", caps: ["lora"] }), "ok");
  assert.equal(aeapp.fits(manifest, { api: "1.0", caps: [] }), "board");
  assert.equal(aeapp.fits({ api: "1.0", requires: ["keyboard", "nrf24"] }, { api: "1.0", caps: ["lora"] }), "caps");
  // Hardware the board lacks comes before an old API, and after a newer one.
  assert.equal(aeapp.fits({ api: "1.0", requires: ["iq"] }, { api: "2.1", caps: ["iq24"] }), "board");
  assert.equal(aeapp.fits({ api: "2.1", requires: ["iq24"] }, { api: "2.0", caps: ["iq"] }), "api");
  assert.equal(aeapp.fits({ ...manifest, api: "1.1" }, { api: "1.0", caps: ["lora"] }), "api");
  assert.equal(aeapp.fits(manifest, { api: "2.0", caps: ["lora"] }), "old");
  assert.equal(aeapp.fits({ ...manifest, api: "2.0" }, { api: "1.9", caps: ["lora"] }), "api");
  assert.equal(aeapp.compareVersions("1.10.0", "1.9.9"), 1);
});

test("aeapp: what an update newly asks of the network", () => {
  const app = (requires, uses) => ({ requires, uses });
  assert.deepEqual(aeapp.netCaps(app(["server", "gps"], ["internet"])), ["internet", "server"]);
  assert.deepEqual(aeapp.netCaps(app(["audio"])), []);
  assert.deepEqual(aeapp.newNetCaps(app(["lan"], ["internet"]), app([], ["internet"])), ["lan"]);
  // From "uses" to "requires" is not news; nor is anything on a first install.
  assert.deepEqual(aeapp.newNetCaps(app(["internet"]), app([], ["internet"])), []);
  assert.deepEqual(aeapp.newNetCaps(app(["internet"]), undefined), []);
});
