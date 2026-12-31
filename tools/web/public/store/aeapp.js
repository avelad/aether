// The .aeapp package, read (components/aeapp/include/aeapp.h is the format):
//
//   header   "AEAPP" 0x1A, u16 format (1), u32 entry count, u32 zero    16 bytes
//   entries  u16 name length, name, u32 size, data                     repeated
//   trailer  "AESIG" 0x1A, u16 format (1), public key[32], signature[64] 104 bytes
//
// The signature is Ed25519 over "AEAPP-SIG-v1" and the SHA-512 of every byte
// before the trailer. No DOM: the store page and tools/web/catalog.mjs both
// use it.

export const HEADER = 16;
export const TRAILER = 104;
const MAGIC = [0x41, 0x45, 0x41, 0x50, 0x50, 0x1a];
const SIG_MAGIC = [0x41, 0x45, 0x53, 0x49, 0x47, 0x1a];
const dec = new TextDecoder();
const hex = (b) => Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");

/**
 * The entries of a package, from as many leading bytes of it as the caller
 * has: those that end within `bytes` are returned whole. Throws if it is not
 * a package.
 */
export function entries(bytes, fileSize = bytes.length) {
  if (bytes.length < HEADER || !MAGIC.every((m, i) => bytes[i] === m)) throw new Error("not an .aeapp package");
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.length);
  if (v.getUint16(6, true) !== 1) throw new Error("a newer package format");
  const count = v.getUint32(8, true);
  const end = fileSize - TRAILER;
  const out = [];
  let o = HEADER;
  for (let i = 0; i < count; i++) {
    if (o + 2 > bytes.length) break;
    const nlen = v.getUint16(o, true);
    if (o + 2 + nlen + 4 > bytes.length) break;
    const name = dec.decode(bytes.subarray(o + 2, o + 2 + nlen));
    const size = v.getUint32(o + 2 + nlen, true);
    const offset = o + 2 + nlen + 4;
    if (offset + size > end) throw new Error("a damaged package");
    out.push({ name, offset, size, data: offset + size <= bytes.length ? bytes.subarray(offset, offset + size) : null });
    o = offset + size;
  }
  return out;
}

/** The manifest, from a package's leading bytes; null if they do not reach its end. */
export function manifest(bytes, fileSize = bytes.length) {
  const e = entries(bytes, fileSize).find((x) => x.name === "manifest.json");
  return e?.data ? JSON.parse(dec.decode(e.data)) : null;
}

/** Everything about a whole package: manifest, icon, signer and size. */
export function read(bytes) {
  const all = entries(bytes);
  const m = all.find((x) => x.name === "manifest.json");
  if (!m) throw new Error("the package has no manifest.json");
  const t = bytes.length - TRAILER;
  if (t < HEADER || !SIG_MAGIC.every((x, i) => bytes[t + i] === x)) throw new Error("a damaged package");
  return {
    manifest: JSON.parse(dec.decode(m.data)),
    icon: all.find((x) => x.name === "icon.png")?.data ?? null,
    signer: hex(bytes.subarray(t + 8, t + 40)),
    size: bytes.length,
  };
}

/**
 * Whether the signature covers these bytes, by the key in the trailer: true,
 * false, or null where this browser has no Ed25519. Which keys to trust is
 * the caller's question (the device has its own list).
 */
export async function verify(bytes) {
  const t = bytes.length - TRAILER;
  const subtle = globalThis.crypto?.subtle;
  if (!subtle) return null;
  let key;
  try {
    key = await subtle.importKey("raw", bytes.slice(t + 8, t + 40), { name: "Ed25519" }, false, ["verify"]);
  } catch {
    return null;
  }
  const digest = new Uint8Array(await subtle.digest("SHA-512", bytes.subarray(0, t)));
  const msg = new Uint8Array(12 + 64);
  msg.set(new TextEncoder().encode("AEAPP-SIG-v1"));
  msg.set(digest, 12);
  return subtle.verify({ name: "Ed25519" }, key, bytes.slice(t + 40, t + 104), msg);
}

/** The text for `lang` in a manifest's {"en": …, "es": …}, English if absent. */
export function localized(field, lang) {
  if (!field) return "";
  if (typeof field === "string") return field;
  return field[lang] ?? field.en ?? Object.values(field)[0] ?? "";
}

/** What the keyboard expansion alone brings: the rest a device has or never will. */
const EXPANSION = ["keyboard", "nrf24"];

/** Can this device open it? "ok", "api" (needs a newer Aether), "old" (made for
 *  an older major: it needs a version of its own), "caps" (it lacks an
 *  accessory) or "board" (hardware the board does not have). */
export function fits(m, device) {
  const [maj, min] = String(m.api ?? "1.0").split(".").map(Number);
  const [dmaj, dmin] = String(device.api ?? "0.0").split(".").map(Number);
  const newer = maj > dmaj || (maj === dmaj && min > dmin); // it may name what this one does not know
  const caps = new Set(device.caps ?? []);
  const lacks = (m.requires ?? []).filter((c) => !caps.has(c));
  if (!newer && lacks.some((c) => !EXPANSION.includes(c))) return "board";
  if (maj < dmaj) return "old";
  if (newer) return "api";
  return lacks.length ? "caps" : "ok";
}

/** What an app may do on the network, in the order it is told. */
export const NET_CAPS = ["internet", "lan", "server"];

/** The network capabilities manifest `m` names, in `requires` or in `uses`. */
export function netCaps(m) {
  const named = new Set([...(m?.requires ?? []), ...(m?.uses ?? [])]);
  return NET_CAPS.filter((c) => named.has(c));
}

/** Those `m` names and the installed manifest `have` does not; none without one. */
export function newNetCaps(m, have) {
  const had = new Set(netCaps(have));
  return have ? netCaps(m).filter((c) => !had.has(c)) : [];
}

/** -1, 0 or 1, for "1.2.10"-style versions. */
export function compareVersions(a, b) {
  const pa = String(a).split(/[.+-]/).map(Number), pb = String(b).split(/[.+-]/).map(Number);
  for (let i = 0; i < 3; i++) {
    const d = (pa[i] || 0) - (pb[i] || 0);
    if (d) return d < 0 ? -1 : 1;
  }
  return 0;
}
