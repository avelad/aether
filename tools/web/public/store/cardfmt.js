// The card's radio files, read and written in the browser: Sub-GHz .sub,
// infrared .ir, NFC .nfc (all in Flipper Zero's text format), the remote
// index both radios keep (library.tsv) and the NFC key dictionaries
// (docs/FILE-SERVICE.md §7). No DOM here: archive.js draws, this checks.
//
// Every rule mirrors the firmware's, so a file the page writes is one the
// device reads: components/subghz_library (the index), components/infrared
// ir_file.c and ir_codec.c (.ir), components/flipper_nfc flipper_keys_dict.c
// (dictionaries). A file the page cannot read whole is shown, never
// rewritten.

const enc = new TextEncoder();
const bytesOf = (s) => enc.encode(s).length;

// --- Flipper's text format: "Key: value" lines, "#" comments --------------------

/** The lines of a Flipper text file, each {key, value} or {text} (comments,
 * blanks), kept in order so that a file can be written back as it was
 * except for the values changed. */
export function ffParse(text) {
  const lines = text.replace(/\r\n/g, "\n").split("\n");
  if (lines.at(-1) === "") lines.pop();
  return lines.map((line) => {
    const m = /^([^:#][^:]*):[ \t]?(.*)$/.exec(line);
    return m ? { key: m[1], value: m[2].replace(/\s+$/, "") } : { text: line };
  });
}

export const ffGet = (lines, key) => lines.find((l) => l.key === key)?.value;

export function ffText(lines) {
  return lines.map((l) => (l.key !== undefined ? `${l.key}: ${l.value}` : l.text)).join("\n") + "\n";
}

/** "04 A3 2F" -> [4, 0xa3, 0x2f] ("??" -> null where `unknown` allows it); null if malformed. */
export function hexBytes(s, unknown = false) {
  const parts = s.trim().split(/\s+/).filter(Boolean);
  const out = [];
  for (const p of parts) {
    if (unknown && p === "??") out.push(null);
    else if (/^[0-9a-fA-F]{2}$/.test(p)) out.push(parseInt(p, 16));
    else return null;
  }
  return out;
}

export const hexText = (bytes) => bytes.map((b) => (b === null ? "??" : b.toString(16).toUpperCase().padStart(2, "0"))).join(" ");

/** The type a file says it is, by its first line, never by its name. */
export function kindOf(text) {
  const first = text.split("\n", 1)[0].replace(/\r$/, "");
  if (first === "Filetype: Flipper SubGhz Key File" || first === "Filetype: Flipper SubGhz RAW File") return "sub";
  if (first === "Filetype: IR signals file" || first === "Filetype: IR library file") return "ir";
  if (first === "Filetype: Flipper NFC device") return "nfc";
  return null;
}

// --- Sub-GHz .sub ------------------------------------------------------------------

/** The short name of a .sub preset, as the device shows it (flipper_subghz_file.c). */
export function presetLabel(preset = "") {
  if (preset.includes("Ook270")) return "AM270";
  if (preset.includes("Ook650")) return "AM650";
  if (preset.includes("2FSKDev238")) return "FM238";
  if (preset.includes("2FSKDev476")) return "FM476";
  return preset.replace(/^FuriHalSubGhzPreset/, "");
}

/** A .sub: {raw, frequency (Hz), preset, protocol, bits, key (bytes), te, timings} or null. */
export function parseSub(text) {
  if (kindOf(text) !== "sub") return null;
  const lines = ffParse(text);
  const frequency = Number(ffGet(lines, "Frequency"));
  const protocol = ffGet(lines, "Protocol") ?? "";
  const raw = protocol === "RAW";
  const out = {
    raw, protocol, frequency: Number.isFinite(frequency) ? frequency : null,
    preset: ffGet(lines, "Preset") ?? "",
    bits: ffGet(lines, "Bit") !== undefined ? Number(ffGet(lines, "Bit")) : null,
    key: ffGet(lines, "Key") !== undefined ? hexBytes(ffGet(lines, "Key")) : null,
    te: ffGet(lines, "TE") !== undefined ? Number(ffGet(lines, "TE")) : null,
    timings: [],
  };
  if (raw) {
    for (const l of lines) {
      if (l.key !== "RAW_Data") continue;
      for (const v of l.value.split(/\s+/)) if (v && Number.isFinite(Number(v))) out.timings.push(Number(v));
    }
  }
  return out;
}

/** The key's significant bytes: as many as its bit count needs, from the end. */
export function subKeyText(sub) {
  if (!sub?.key) return "";
  const n = sub.bits ? Math.min(sub.key.length, Math.ceil(sub.bits / 8)) : sub.key.length;
  return hexText(sub.key.slice(sub.key.length - n));
}

// --- the remote index: library.tsv ------------------------------------------------

export const LIB = { REMOTES: 32, BUTTONS: 128, REMOTE_NAME: 64, BUTTON_NAME: 32, FILE_NAME: 40 };
const LIB_HEADER = "Aether SubGHz Library\t1\n";

/** subghz_library.c name_valid: under `cap` bytes, no control character, not only spaces. */
export function libNameOk(name, cap) {
  if (typeof name !== "string" || !name || bytesOf(name) >= cap) return false;
  if (/[\x00-\x1f\x7f]/.test(name)) return false;
  return /[^ ]/.test(name);
}

/** sg_library_file_name_valid. */
export function libFileOk(file) {
  return libNameOk(file, LIB.FILE_NAME) && file !== "." && file !== ".." && !/[/\\:*?"<>|]/.test(file);
}

/** library.tsv as sg_library_load reads it: {remotes:[{id, favorite, name}], buttons:[{remote, name, file}]}.
 * Throws on anything the device would refuse, so a broken index is reported, never rewritten. */
export function parseLibrary(text) {
  const lib = { remotes: [], buttons: [] };
  if (!text.startsWith(LIB_HEADER)) throw new Error("header");
  const body = text.slice(LIB_HEADER.length);
  if (body && !body.endsWith("\n")) throw new Error("unterminated line");
  for (const line of body ? body.slice(0, -1).split("\n") : []) {
    const f = line.split("\t");
    if (f.length !== 4) throw new Error(`fields: ${line}`);
    if (!/^[0-9]+$/.test(f[1]) || Number(f[1]) === 0 || Number(f[1]) > 0xffffffff) throw new Error(`id: ${line}`);
    const id = Number(f[1]);
    if (f[0] === "M") {
      if (lib.remotes.some((r) => r.id === id) || lib.remotes.length === LIB.REMOTES ||
          (f[2] !== "0" && f[2] !== "1") || !libNameOk(f[3], LIB.REMOTE_NAME)) throw new Error(`remote: ${line}`);
      lib.remotes.push({ id, favorite: f[2] === "1", name: f[3] });
    } else if (f[0] === "B") {
      addButton(lib, id, f[2], f[3]); // throws as sg_library_add_button refuses
    } else {
      throw new Error(`record: ${line}`);
    }
  }
  return lib;
}

/** sg_library_save: the header, every remote, then every button. */
export function libraryText(lib) {
  let s = LIB_HEADER;
  for (const r of lib.remotes) {
    if (!r.id || !libNameOk(r.name, LIB.REMOTE_NAME)) throw new Error(`remote: ${r.name}`);
    s += `M\t${r.id}\t${r.favorite ? 1 : 0}\t${r.name}\n`;
  }
  for (const b of lib.buttons) {
    if (!libNameOk(b.name, LIB.BUTTON_NAME) || !libFileOk(b.file)) throw new Error(`button: ${b.name}`);
    s += `B\t${b.remote}\t${b.name}\t${b.file}\n`;
  }
  return s;
}

const remoteOf = (lib, id) => lib.remotes.find((r) => r.id === id);

/** sg_library_add_remote: the lowest free id. */
export function addRemote(lib, name) {
  if (lib.remotes.length === LIB.REMOTES) throw new Error("limit");
  if (!libNameOk(name, LIB.REMOTE_NAME)) throw new Error("name");
  let id = 1;
  while (remoteOf(lib, id)) id++;
  lib.remotes.push({ id, favorite: false, name });
  return id;
}

export function renameRemote(lib, id, name) {
  const r = remoteOf(lib, id);
  if (!r) throw new Error("missing");
  if (!libNameOk(name, LIB.REMOTE_NAME)) throw new Error("name");
  r.name = name;
}

export function setFavorite(lib, id, favorite) {
  const r = remoteOf(lib, id);
  if (!r) throw new Error("missing");
  r.favorite = !!favorite;
}

/** sg_library_add_button: a known remote, room left, a valid name not already on it, a valid file. */
export function addButton(lib, remote, name, file) {
  if (!remoteOf(lib, remote)) throw new Error("missing");
  if (lib.buttons.length === LIB.BUTTONS) throw new Error("limit");
  if (!libNameOk(name, LIB.BUTTON_NAME) || !libFileOk(file)) throw new Error("name");
  if (lib.buttons.some((b) => b.remote === remote && b.name === name)) throw new Error("taken");
  lib.buttons.push({ remote, name, file });
}

/** sg_library_rename_button: the name is unique on its remote. */
export function renameButton(lib, index, name) {
  const b = lib.buttons[index];
  if (!b) throw new Error("missing");
  if (!libNameOk(name, LIB.BUTTON_NAME)) throw new Error("name");
  if (lib.buttons.some((o, i) => i !== index && o.remote === b.remote && o.name === name)) throw new Error("taken");
  b.name = name;
}

/** A button to another remote, keeping its name, which must be free there. */
export function moveButton(lib, index, remote) {
  const b = lib.buttons[index];
  if (!b || !remoteOf(lib, remote)) throw new Error("missing");
  if (lib.buttons.some((o, i) => i !== index && o.remote === remote && o.name === b.name)) throw new Error("taken");
  b.remote = remote;
}

export function removeButton(lib, index) {
  if (!lib.buttons[index]) throw new Error("missing");
  lib.buttons.splice(index, 1);
}

/** sg_library_remove_remote: its buttons go with it; their files stay on the card. */
export function removeRemote(lib, id) {
  lib.buttons = lib.buttons.filter((b) => b.remote !== id);
  lib.remotes = lib.remotes.filter((r) => r.id !== id);
}

// --- infrared .ir --------------------------------------------------------------------

/** Each protocol's address and command widths in bits (libraries/flipper-infrared). */
export const IR_PROTOCOLS = {
  NEC: [8, 8], NECext: [16, 16], NEC42: [13, 8], NEC42ext: [26, 16], Samsung32: [8, 8],
  RC6: [8, 8], RC5: [5, 6], RC5X: [5, 7], SIRC: [5, 7], SIRC15: [8, 7], SIRC20: [13, 7],
  Kaseikyo: [26, 10], RCA: [4, 8], Pioneer: [8, 8],
};
export const IR = { NAME: 64, TIMINGS: 4096, BUTTONS: 128, FILES: 64 };
const IR_FIELDS = ["type", "protocol", "address", "command", "frequency", "duty_cycle", "data"];

/** ir_file.c name_valid: under 64 bytes, no control character (spaces alone are allowed). */
export const irNameOk = (name) => typeof name === "string" && !!name && bytesOf(name) < IR.NAME && !/[\x00-\x1f\x7f]/.test(name);

/** "07 07 00 00", little-endian, as hex32 reads it; null if malformed. */
function hex32(s) {
  const m = /^([0-9a-fA-F]{2})\s+([0-9a-fA-F]{2})\s+([0-9a-fA-F]{2})\s+([0-9a-fA-F]{2})$/.exec(s);
  if (!m) return null;
  return (parseInt(m[1], 16) | (parseInt(m[2], 16) << 8) | (parseInt(m[3], 16) << 16) | (parseInt(m[4], 16) << 24)) >>> 0;
}

const hex32Text = (n) => [0, 8, 16, 24].map((s) => ((n >>> s) & 255).toString(16).toUpperCase().padStart(2, "0")).join(" ");

/** ir_signal_valid. */
export function irSignalOk(s) {
  if (!irNameOk(s.name)) return false;
  if (s.raw) {
    return s.timings.length > 0 && s.timings.length <= IR.TIMINGS && s.timings.every((t) => Number.isInteger(t) && t > 0 && t <= 1e6) &&
      s.frequency >= 10000 && s.frequency <= 1e6 && Number.isFinite(s.duty) && s.duty > 0 && s.duty <= 1;
  }
  const w = IR_PROTOCOLS[s.protocol];
  if (!w) return false;
  const fits = (v, bits) => Number.isInteger(v) && v >= 0 && (bits === 32 || v < 2 ** bits);
  return fits(s.address, w[0]) && fits(s.command, w[1]);
}

/** An .ir file: {library, signals:[{name, raw, protocol, address, command, frequency, duty, timings}]}.
 * Throws where ir_reader_next fails: a file the device rejects is not edited. */
export function parseIr(text) {
  const lines = text.replace(/\r\n/g, "\n").split("\n").map((l) => l.replace(/\s+$/, ""));
  if (lines[0] !== "Filetype: IR signals file" && lines[0] !== "Filetype: IR library file") throw new Error("filetype");
  if (lines[1] !== "Version: 1") throw new Error("version");
  const signals = [];
  let cur = null;
  let seen = new Set();
  const finish = () => {
    if (!cur) return;
    const need = cur.raw ? ["type", "frequency", "duty_cycle", "data"] : ["type", "protocol", "address", "command"];
    if (seen.size !== need.length || !need.every((k) => seen.has(k)) || !irSignalOk(cur)) throw new Error(`signal: ${cur.name}`);
    signals.push(cur);
  };
  for (const line of lines.slice(2)) {
    if (!line || line.startsWith("#")) continue;
    const m = /^([a-z_]+):[ \t]*(.*)$/.exec(line);
    if (!m) throw new Error(`line: ${line}`);
    const [, key, v] = m;
    if (key === "name") {
      finish();
      if (!irNameOk(v)) throw new Error(`name: ${v}`);
      cur = { name: v, raw: false, protocol: "", address: 0, command: 0, frequency: 0, duty: 0, timings: [] };
      seen = new Set();
      continue;
    }
    if (!cur || !IR_FIELDS.includes(key) || seen.has(key)) throw new Error(`field: ${line}`);
    seen.add(key);
    if (key === "type") {
      if (v !== "raw" && v !== "parsed") throw new Error(`type: ${v}`);
      cur.raw = v === "raw";
    } else if (key === "protocol") cur.protocol = v;
    else if (key === "address" || key === "command") {
      const n = hex32(v);
      if (n === null) throw new Error(`${key}: ${v}`);
      cur[key] = n;
    } else if (key === "frequency") {
      if (!/^[0-9]+$/.test(v)) throw new Error(`frequency: ${v}`);
      cur.frequency = Number(v);
    } else if (key === "duty_cycle") {
      cur.duty = Number(v);
      if (!v || !Number.isFinite(cur.duty)) throw new Error(`duty_cycle: ${v}`);
    } else {
      cur.timings = v.split(/\s+/).filter(Boolean).map((x) => (/^[0-9]+$/.test(x) ? Number(x) : NaN));
    }
  }
  finish();
  return { library: lines[0] === "Filetype: IR library file", signals };
}

/** An .ir written the way ir_file_save writes one signal, for any number of them. */
export function irText(file) {
  if (!file.signals.length || file.signals.length > IR.BUTTONS) throw new Error("count");
  let s = `Filetype: ${file.library ? "IR library file" : "IR signals file"}\nVersion: 1\n`;
  for (const sig of file.signals) {
    if (!irSignalOk(sig)) throw new Error(`signal: ${sig.name}`);
    s += `#\nname: ${sig.name}\ntype: ${sig.raw ? "raw" : "parsed"}\n`;
    if (sig.raw) s += `frequency: ${sig.frequency}\nduty_cycle: ${sig.duty.toFixed(6)}\ndata: ${sig.timings.join(" ")}\n`;
    else s += `protocol: ${sig.protocol}\naddress: ${hex32Text(sig.address)}\ncommand: ${hex32Text(sig.command)}\n`;
  }
  return s;
}

/** An address or command as the person types and reads it: the bytes its width needs, low first. */
export function irFieldText(value, bits) {
  const n = Math.max(1, Math.ceil(bits / 8));
  return hex32Text(value).split(" ").slice(0, n).join(" ");
}

/** The inverse of irFieldText; null if malformed or wider than `bits`. */
export function irFieldParse(text, bits) {
  const parts = text.trim().split(/\s+/).filter(Boolean);
  if (!parts.length || parts.length > 4 || !parts.every((p) => /^[0-9a-fA-F]{1,2}$/.test(p))) return null;
  const v = parts.reduce((acc, p, i) => acc + parseInt(p, 16) * 2 ** (8 * i), 0);
  return bits === 32 || v < 2 ** bits ? v : null;
}

// --- NFC .nfc ------------------------------------------------------------------------

/** What an .nfc says about its card: {version, type, uid, atqa, sak, classic, ultralight, blocks|pages}. */
export function parseNfc(text) {
  if (kindOf(text) !== "nfc") return null;
  const lines = ffParse(text);
  const type = ffGet(lines, "Device type") ?? "";
  const uid = hexBytes(ffGet(lines, "UID") ?? "") ?? [];
  const out = {
    lines, type, uid,
    version: Number(ffGet(lines, "Version")),
    atqa: hexBytes(ffGet(lines, "ATQA") ?? "") ?? [],
    sak: hexBytes(ffGet(lines, "SAK") ?? "") ?? [],
    classic: type === "Mifare Classic",
    ultralight: /^(NTAG|Mifare Ultralight)/.test(type),
    classicType: ffGet(lines, "Mifare Classic type") ?? "",
    rows: [], // {index, bytes (null = unknown byte), line}
  };
  const prefix = out.classic ? "Block " : out.ultralight ? "Page " : null;
  if (prefix) {
    lines.forEach((l, line) => {
      if (l.key?.startsWith(prefix) && /^\d+$/.test(l.key.slice(prefix.length))) {
        const bytes = hexBytes(l.value, out.classic);
        if (bytes) out.rows.push({ index: Number(l.key.slice(prefix.length)), bytes, line });
      }
    });
  }
  return out;
}

// A card's display name is a sidecar beside it, `<card>.nfc.name`: bare UTF-8,
// no line break or NUL, under NFC_NAME_CAP (129) bytes. An empty one means no
// name. While a save is under way only `<card>.nfc.name.bak` may exist, and
// the device reads that (components/app_nfc/nfc_name.c).
export const NAME_SUFFIX = ".name";
const NAME_CAP = 129;
export const NAME_CHARS = 32; // what the app's name field takes (lv_textarea_set_max_length)

/** The name a `.name` sidecar holds, "" for none, or null when nfc_name_load would refuse it. */
export function parseCardName(bytes) {
  if (bytes.length >= NAME_CAP || bytes.some((b) => b === 0 || b === 10 || b === 13)) return null;
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(bytes);
  } catch {
    return null;
  }
}

/** A name as the app saves it: trimmed of ASCII spaces, then checked. Throws "long" or "char". */
export function cardNameBytes(name) {
  const text = name.replace(/^ +| +$/g, "");
  if (/[\0\r\n]/.test(text)) throw new Error("char");
  const bytes = new TextEncoder().encode(text);
  if ([...text].length > NAME_CHARS || bytes.length >= NAME_CAP) throw new Error("long");
  return bytes;
}

/** Which Classic blocks are sector trailers: the last of each sector (4 blocks to 32, then 16). */
export const isTrailer = (block) => (block < 128 ? block % 4 === 3 : (block - 128) % 16 === 15);

/** Whether a trailer's access bytes 6..8 hold each condition bit beside its inverse (MF1S50 §8.7). */
export function accessBitsOk(b6, b7, b8) {
  const c1 = b7 >> 4, c2 = b8 & 15, c3 = b8 >> 4;
  return (b6 & 15) === (~c1 & 15) && (b6 >> 4) === (~c2 & 15) && (b7 & 15) === (~c3 & 15);
}

const xor = (bytes) => bytes.reduce((a, b) => a ^ b, 0);

/** The UID the person may change, by type: Classic (4 or 7 bytes, in block 0),
 * Ultralight/NTAG (7, in pages 0..2), or the generic ISO 14443-3A record. */
export function uidEditable(nfc) {
  if (nfc.classic) return nfc.uid.length === 4 || nfc.uid.length === 7;
  if (nfc.ultralight) return nfc.uid.length === 7;
  return nfc.type === "ISO14443-3A" && [4, 7, 10].includes(nfc.uid.length);
}

/** The file's lines with a new UID and, where the card stores it, its copy in
 * memory with the check bytes recomputed: BCC = XOR of the bytes it covers
 * (ISO/IEC 14443-3), the cascade tag 0x88 counted in a 7-byte UID's first. */
export function withUid(nfc, uid) {
  if (!uidEditable(nfc) || uid.length !== nfc.uid.length || uid.some((b) => b === null)) throw new Error("uid");
  const lines = nfc.lines.map((l) => ({ ...l }));
  const set = (key, bytes) => {
    const l = lines.find((x) => x.key === key);
    if (!l) throw new Error(`missing ${key}`);
    l.value = hexText(bytes);
  };
  const row = (prefix, i) => hexBytes(lines.find((x) => x.key === `${prefix}${i}`)?.value ?? "", true);
  set("UID", uid);
  if (nfc.classic) {
    const b0 = row("Block ", 0);
    if (!b0 || b0.length !== 16) throw new Error("block 0");
    uid.forEach((b, i) => (b0[i] = b));
    if (uid.length === 4) b0[4] = xor(uid);
    set("Block 0", b0);
  } else if (nfc.ultralight) {
    const p = [0, 1, 2].map((i) => row("Page ", i));
    if (p.some((x) => !x || x.length !== 4)) throw new Error("pages");
    p[0] = [uid[0], uid[1], uid[2], 0x88 ^ xor(uid.slice(0, 3))];
    p[1] = uid.slice(3, 7);
    p[2][0] = xor(uid.slice(3, 7));
    p.forEach((x, i) => set(`Page ${i}`, x));
  }
  return lines;
}

/** The file's lines with one block or page changed. Block 0 and pages 0..2
 * hold the UID and change only through withUid; a Classic trailer keeps
 * valid access bits, or all three unknown. */
export function withRow(nfc, index, bytes) {
  if (nfc.classic) {
    if (index === 0) throw new Error("uid row");
    if (bytes.length !== 16) throw new Error("length");
    if (isTrailer(index)) {
      const a = bytes.slice(6, 9);
      const unknown = a.filter((b) => b === null).length;
      if (unknown && unknown !== 3) throw new Error("access");
      if (!unknown && !accessBitsOk(...a)) throw new Error("access");
    }
  } else if (nfc.ultralight) {
    if (index < 3) throw new Error("uid row");
    if (bytes.length !== 4 || bytes.some((b) => b === null)) throw new Error("length");
  } else {
    throw new Error("type");
  }
  const key = `${nfc.classic ? "Block" : "Page"} ${index}`;
  const lines = nfc.lines.map((l) => ({ ...l }));
  const l = lines.find((x) => x.key === key);
  if (!l) throw new Error("missing");
  l.value = hexText(bytes);
  return lines;
}

// --- NFC key dictionaries ----------------------------------------------------------

export const DICT = { classic: { file: "nfc/keys.txt", size: 6, limit: 512 }, ultralightC: { file: "nfc/mf_ultralight_c_dict_user.nfc", size: 16, limit: Infinity } };

/** flipper_keys_dict.c parse: one key a line, hex pairs with optional spaces and
 * a trailing "#" comment; keys.txt also takes a key at the very start of a
 * longer line. null for a line that holds no key. */
export function dictKey(line, size, classic) {
  const nib = /^[0-9a-fA-F]$/;
  if (classic && line.length >= 2 * size) {
    const head = line.slice(0, 2 * size);
    if ([...head].every((c) => nib.test(c))) return head.toUpperCase();
  }
  let p = line.replace(/^\s+/, "");
  if (!p || p.startsWith("#")) return null;
  let key = "";
  for (let i = 0; i < size; i++) {
    p = p.replace(/^\s+/, "");
    if (!nib.test(p[0] ?? "") || !nib.test(p[1] ?? "")) return null;
    key += p.slice(0, 2);
    p = p.slice(2);
  }
  p = p.replace(/^\s+/, "");
  return !p || p.startsWith("#") ? key.toUpperCase() : null;
}

/** The keys of a dictionary file, in order, each with the line it is on. */
export function dictKeys(text, kind) {
  const d = DICT[kind];
  const out = [];
  text.split("\n").forEach((line, i) => {
    const k = dictKey(line.replace(/\r$/, ""), d.size, kind === "classic");
    if (k) out.push({ key: k, line: i });
  });
  return out;
}

/** The dictionary with `key` added at the end, written as the device writes it: uppercase hex, one line. */
export function dictAdd(text, kind, key) {
  const d = DICT[kind];
  const k = key.replace(/\s+/g, "").toUpperCase();
  if (!new RegExp(`^[0-9A-F]{${2 * d.size}}$`).test(k)) throw new Error("key");
  const have = dictKeys(text, kind);
  if (have.some((h) => h.key === k)) throw new Error("duplicate");
  if (have.length >= d.limit) throw new Error("limit");
  return `${text}${text && !text.endsWith("\n") ? "\n" : ""}${k}\n`;
}

/** The dictionary without the lines that hold `key`; everything else as it was. */
export function dictRemove(text, kind, key) {
  const drop = new Set(dictKeys(text, kind).filter((h) => h.key === key).map((h) => h.line));
  const lines = text.split("\n");
  return lines.filter((_, i) => !drop.has(i)).join("\n");
}
