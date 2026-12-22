// The microSD file service's client (docs/FILE-SERVICE.md): frames, requests
// and the file operations built on them. No DOM and no WebSerial here, so the
// same module runs in the store page and under `node --test`; the page hands
// it a function that writes bytes and feeds it what the port reads.

export const PROTO = 1;
export const DATA_MAX = 4096;
const WINDOW = 3; // data requests in flight while writing: the device buffers 16 KB

/** How much of an image INSTALL_BEGIN carries: its headers (fw_image.h). */
const IMAGE_HEAD = 416;

/** Every link starts at this rate; BAUD moves it (docs/FILE-SERVICE.md §2). */
export const BASE_BAUD = 115200;
export const BAUD_NEXT_START = 0x01;

export const T = {
  HELLO: 0x01, ACCESS: 0x02,
  LIST: 0x10, STAT: 0x11, READ: 0x12, PUT_BEGIN: 0x13, PUT_DATA: 0x14, PUT_END: 0x15,
  DELETE: 0x16, MKDIR: 0x17, RENAME: 0x18, HASH: 0x19, BAUD: 0x1a,
  INSTALL_BEGIN: 0x20, INSTALL_DATA: 0x21, INSTALL_END: 0x22, NOTICE: 0x23,
  RESPONSE: 0x80,
};

export const S = {
  OK: 0, ACCESS: 1, NOTFOUND: 2, EXISTS: 3, IO: 4, REQUEST: 5, NOCARD: 6, HASH: 7,
  NOTEMPTY: 8, STATE: 9, LOCKED: 10, DENIED: 11, UNKNOWN: 12,
  IMAGE: 13, SPACE: 14, POWER: 15, BUSY: 16,
};
const STATUS_NAMES = Object.fromEntries(Object.entries(S).map(([k, v]) => [v, k.toLowerCase()]));

export const ACCESS = { NONE: 0, ASKING: 1, GRANTED: 2 };

/** Thrown by read() and write() when their `signal` was aborted. */
export class Cancelled extends Error {
  constructor() {
    super("cancelled");
  }
}

export class FileSvcError extends Error {
  constructor(status, what = "") {
    const name = STATUS_NAMES[status] ?? `status ${status}`;
    super(what ? `${what}: ${name}` : name);
    this.status = status;
  }
}

// --- CRC-32 (ISO-HDLC, as zlib) and COBS ------------------------------------

const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();

export function crc32(bytes) {
  let c = 0xffffffff;
  for (const b of bytes) c = CRC_TABLE[(c ^ b) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

export function cobsEncode(data) {
  const out = new Uint8Array(data.length + Math.ceil(data.length / 254) + 1);
  let o = 1, codeAt = 0, code = 1;
  for (let i = 0; i < data.length; i++) {
    if (data[i] === 0) {
      out[codeAt] = code;
      codeAt = o++;
      code = 1;
      continue;
    }
    out[o++] = data[i];
    if (++code === 0xff) {
      out[codeAt] = code;
      code = 1;
      if (i + 1 === data.length) return out.slice(0, o); // a full block ends the input
      codeAt = o++;
    }
  }
  out[codeAt] = code;
  return out.slice(0, o);
}

export function cobsDecode(data) {
  const out = new Uint8Array(data.length);
  let i = 0, o = 0;
  while (i < data.length) {
    const code = data[i++];
    if (code === 0 || i + code - 1 > data.length) return null;
    for (let k = 1; k < code; k++) {
      if (data[i] === 0) return null;
      out[o++] = data[i++];
    }
    if (code !== 0xff && i < data.length) out[o++] = 0;
  }
  return out.slice(0, o);
}

// --- frames -------------------------------------------------------------------

export function frame(type, seq, payload = new Uint8Array(0)) {
  const body = new Uint8Array(4 + payload.length + 4);
  body.set([0x41, 0x46, type, seq]); // "AF"
  body.set(payload, 4);
  new DataView(body.buffer).setUint32(4 + payload.length, crc32(body.subarray(0, 4 + payload.length)), true);
  const enc = cobsEncode(body);
  const out = new Uint8Array(enc.length + 2);
  out.set(enc, 1);
  return out; // 0x00, COBS(body), 0x00
}

/** {type, seq, payload} of one block between zeros, or null if it is not a frame. */
export function unframe(block) {
  const body = cobsDecode(block);
  if (!body || body.length < 8 || body[0] !== 0x41 || body[1] !== 0x46) return null;
  const crc = new DataView(body.buffer, body.byteOffset).getUint32(body.length - 4, true);
  if (crc !== crc32(body.subarray(0, body.length - 4))) return null;
  return { type: body[2], seq: body[3], payload: body.subarray(4, body.length - 4) };
}

// --- payloads -----------------------------------------------------------------

const enc = new TextEncoder();
const dec = new TextDecoder();

class Out {
  constructor() { this.parts = []; }
  u8(v) { this.parts.push(Uint8Array.of(v)); return this; }
  u16(v) { const b = new Uint8Array(2); new DataView(b.buffer).setUint16(0, v, true); this.parts.push(b); return this; }
  u32(v) { const b = new Uint8Array(4); new DataView(b.buffer).setUint32(0, v, true); this.parts.push(b); return this; }
  bytes(b) { this.parts.push(b); return this; }
  path(p) {
    const b = enc.encode(p);
    if (b.length > 200) throw new Error(`${p}: path too long`);
    return this.u8(b.length).bytes(b);
  }
  done() {
    const out = new Uint8Array(this.parts.reduce((n, p) => n + p.length, 0));
    let o = 0;
    for (const p of this.parts) { out.set(p, o); o += p.length; }
    return out;
  }
}

export async function sha256(bytes) {
  return new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
}

const sameBytes = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);

// --- the client ---------------------------------------------------------------

export class FileSvc {
  /**
   * @param {(bytes: Uint8Array) => Promise<void>} write  sends bytes to the device
   * @param {{log?: (line: string) => void}} [opts]  log gets the console text between frames
   */
  constructor(write, opts = {}) {
    this.out = write; // not `write`: that is the file operation below
    this.log = opts.log ?? null;
    this.buf = [];
    this.seq = 0;
    this.waiting = new Map(); // seq -> {type, resolve, reject, timer}
  }

  /** Bytes read from the port. */
  feed(chunk) {
    for (const b of chunk) {
      if (b !== 0) {
        this.buf.push(b);
        continue;
      }
      if (!this.buf.length) continue;
      const block = Uint8Array.from(this.buf);
      this.buf = [];
      const f = unframe(block);
      if (f) this.#answer(f);
      else if (this.log) {
        for (const line of dec.decode(block).split(/\r?\n/)) if (line.trim()) this.log(line);
      }
    }
  }

  /** Fails whatever is waiting: the port closed. */
  close(reason = new Error("disconnected")) {
    for (const w of this.waiting.values()) {
      clearTimeout(w.timer);
      w.reject(reason);
    }
    this.waiting.clear();
  }

  #answer(f) {
    const w = this.waiting.get(f.seq);
    if (!w || f.type !== (w.type | T.RESPONSE) || !f.payload.length) return;
    this.waiting.delete(f.seq);
    clearTimeout(w.timer);
    w.resolve({ status: f.payload[0], body: f.payload.subarray(1) });
  }

  /** Sends a request; resolves with {status, body} when its answer comes. */
  send(type, payload, timeoutMs = 10000) {
    do this.seq = (this.seq + 1) & 0xff; while (this.waiting.has(this.seq));
    const seq = this.seq;
    const p = new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.waiting.delete(seq);
        reject(new Error(`no answer to request 0x${type.toString(16)}`));
      }, timeoutMs);
      this.waiting.set(seq, { type, resolve, reject, timer });
    });
    this.out(frame(type, seq, payload)).catch((e) => {
      const w = this.waiting.get(seq);
      if (w) { this.waiting.delete(seq); clearTimeout(w.timer); w.reject(e); }
    });
    return p;
  }

  async call(type, payload = new Uint8Array(0), what = "", timeoutMs = 10000) {
    const r = await this.send(type, payload, timeoutMs);
    if (r.status !== S.OK) throw new FileSvcError(r.status, what);
    return r.body;
  }

  /** What the device is: {proto, dataMax, access, board, version, api, caps, card}. */
  async hello(timeoutMs = 1500) {
    const r = await this.call(T.HELLO, undefined, "", timeoutMs);
    const v = new DataView(r.buffer, r.byteOffset, r.length);
    let info = {};
    try { info = JSON.parse(dec.decode(r.subarray(5)) || "{}"); } catch { /* an older device: facts only */ }
    return { ...info, proto: v.getUint16(0, true), dataMax: v.getUint16(2, true), access: r[4] };
  }

  /** Asks on the device's screen; resolves once the person allows it. */
  async access() {
    await this.call(T.ACCESS, undefined, "access", 75000);
  }

  async list(path = "") {
    const entries = [];
    for (let start = 0; ;) {
      const r = await this.call(T.LIST, new Out().path(path).u32(start).done(), path || "/");
      const v = new DataView(r.buffer, r.byteOffset, r.length);
      const more = r[0], count = v.getUint16(1, true);
      let i = 3;
      for (let k = 0; k < count; k++) {
        const nlen = r[i + 9];
        entries.push({
          name: dec.decode(r.subarray(i + 10, i + 10 + nlen)),
          dir: (r[i] & 1) === 1, size: v.getUint32(i + 1, true), mtime: v.getUint32(i + 5, true),
        });
        i += 10 + nlen;
      }
      start += count;
      if (!more) return entries;
    }
  }

  /** {dir, size, mtime}, or null if there is nothing there. */
  async stat(path) {
    try {
      const r = await this.call(T.STAT, new Out().path(path).done(), path);
      const v = new DataView(r.buffer, r.byteOffset, r.length);
      return { dir: (r[0] & 1) === 1, size: v.getUint32(1, true), mtime: v.getUint32(5, true) };
    } catch (e) {
      if (e.status === S.NOTFOUND) return null;
      throw e;
    }
  }

  /** `len` bytes from `offset` (fewer at the end of the file). */
  async readAt(path, offset, len) {
    const out = new Uint8Array(len);
    let n = 0;
    while (n < len) {
      const r = await this.call(T.READ, new Out().path(path).u32(offset + n).u16(Math.min(DATA_MAX, len - n)).done(), path);
      if (!r.length) break;
      out.set(r, n);
      n += r.length;
    }
    return out.subarray(0, n);
  }

  /** The whole file, checked against the device's SHA-256 of it. */
  /** Reads `path` whole. Aborting `signal` stops it between chunks. */
  async read(path, progress, signal) {
    const st = await this.stat(path);
    if (!st || st.dir) throw new FileSvcError(S.NOTFOUND, path);
    const data = new Uint8Array(st.size);
    for (let off = 0; off < st.size;) {
      if (signal?.aborted) throw new Cancelled();
      const r = await this.call(T.READ, new Out().path(path).u32(off).u16(Math.min(DATA_MAX, st.size - off)).done(), path);
      if (!r.length) throw new FileSvcError(S.IO, path);
      data.set(r, off);
      off += r.length;
      progress?.(off, st.size);
    }
    if (!sameBytes(await this.hash(path), await sha256(data))) throw new FileSvcError(S.HASH, path);
    return data;
  }

  /** Writes `data` to `path`: as path.part, renamed once its SHA-256 matches.
   * Aborting `signal` stops sending; a PUT_END before the last byte makes the
   * device discard path.part, so the card keeps what it had. */
  async write(path, data, progress, signal) {
    await this.call(T.PUT_BEGIN, new Out().path(path).u32(data.length).done(), path);
    // Answered STATE when cancelled: the device discards path.part.
    await this.#stream(T.PUT_DATA, data, path, progress, signal, () => this.call(T.PUT_END, new Uint8Array(32), path));
    await this.call(T.PUT_END, await sha256(data), path, 30000);
    progress?.(data.length, data.length);
  }

  /** Sends `data` as `type` requests (u32 offset, bytes), WINDOW in flight.
   * Aborting `signal` stops sending and calls `cancel`, then throws. */
  async #stream(type, data, what, progress, signal, cancel, timeoutMs = 10000) {
    const pending = [];
    let off = 0, acked = 0;
    while (off < data.length || pending.length) {
      if (signal?.aborted) {
        await Promise.allSettled(pending.map((q) => q.answer));
        await cancel().catch(() => {});
        throw new Cancelled();
      }
      while (off < data.length && pending.length < WINDOW && !signal?.aborted) {
        const chunk = data.subarray(off, off + DATA_MAX);
        pending.push({ answer: this.send(type, new Out().u32(off).bytes(chunk).done(), timeoutMs), n: chunk.length });
        off += chunk.length;
      }
      const { answer, n } = pending.shift();
      let r;
      try {
        r = await answer;
      } catch (e) {
        await Promise.allSettled(pending.map((q) => q.answer));
        throw e;
      }
      if (r.status !== S.OK) {
        await Promise.allSettled(pending.map((q) => q.answer));
        throw new FileSvcError(r.status, what);
      }
      acked += n;
      progress?.(acked, data.length);
    }
  }

  /** Installs the system image `data`: the device asks the person, writes it
   * into its other slot as it arrives and restarts into it soon after this
   * resolves. `begun` is called when the person has accepted. Aborting
   * `signal` leaves the running system as it was. */
  async install(data, { begun, progress, signal } = {}) {
    await this.call(T.INSTALL_BEGIN, new Out().u32(data.length).bytes(data.subarray(0, IMAGE_HEAD)).done(), "install", 75000);
    begun?.();
    const cancel = () => this.call(T.INSTALL_END, undefined, "install");
    if (signal?.aborted) {
      await cancel().catch(() => {});
      throw new Cancelled();
    }
    await this.#stream(T.INSTALL_DATA, data, "install", progress, signal, cancel, 20000);
    await this.call(T.INSTALL_END, undefined, "install", 60000);
  }

  /** Puts "about to be installed, the screen will go off" on the device, just
   * before the ROM loader takes the chip. */
  async notice() {
    await this.call(T.NOTICE, undefined, "notice", 2000);
  }

  async remove(path) {
    await this.call(T.DELETE, new Out().path(path).done(), path);
  }

  /** Makes `path` and any parent it lacks. */
  async mkdir(path) {
    const parts = path.split("/");
    for (let i = 1; i <= parts.length; i++) {
      await this.call(T.MKDIR, new Out().path(parts.slice(0, i).join("/")).done(), path);
    }
  }

  async rename(from, to) {
    await this.call(T.RENAME, new Out().path(from).path(to).done(), from);
  }

  async hash(path) {
    return this.call(T.HASH, new Out().path(path).done(), path, 60000);
  }

  /** Asks the device to change its line rate once this answer is out; with
   * BAUD_NEXT_START it also listens at it from its next start. */
  async baud(rate, flags = 0) {
    return this.call(T.BAUD, new Out().u32(rate).u8(flags).done(), `${rate} baud`, 3000);
  }
}
