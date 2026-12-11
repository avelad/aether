// The page's one connection to a device (docs/FILE-SERVICE.md §7). The
// person chooses the port once, in the bar at the top; the System, Apps and
// Files tabs all use it.
//
// A port has one owner at a time. Here it carries the file service; the
// flasher borrows it (lend) for a write, a backup or a probe, and gives it
// back (giveBack), after which the device is asked again what it is, since
// the flasher restarts it.
//
//   none        no port chosen
//   connecting  the port is open and the device has not answered yet
//   aether      Aether answered: `link` carries the file service
//   silent      the port is open but nothing answers: no Aether, or one
//               without the file service
//   lent        the flasher holds the port

import { FileSvc, PROTO, BASE_BAUD, BAUD_NEXT_START } from "./store/filesvc.js";

export const dev = {
  state: "none",
  port: null,
  link: null, // {port, rate, writer, reader, svc, info, installed}
  error: null, // why the last attempt ended, for the bar
  newerProto: 0,
};

const listeners = new Set();
let logFn = () => {};

/** Calls `fn` whenever `dev` changes. */
export function onChange(fn) {
  listeners.add(fn);
}

/** Where the connection's own log lines go (the page's log). */
export function setLog(fn) {
  logFn = fn;
}

function changed() {
  for (const fn of listeners) fn(dev);
}

function set(state, error = null) {
  dev.state = state;
  dev.error = error;
  changed();
}

// --- the link ------------------------------------------------------------------

// The line rate. WebSerial changes speed only by closing and reopening the
// port, and on V1 reopening it restarts the board, so the page asks the
// device to listen at the new rate from its next start too (BAUD_NEXT_START),
// then reopens. One rate is tried per connection: one that does not answer is
// remembered and the next connection tries the next one.
const FAST = [3000000, 921600];
const RATE_KEY = "aether.filesvc.badRates";
const badRates = () => { try { return JSON.parse(localStorage.getItem(RATE_KEY)) ?? []; } catch { return []; } };
const markBad = (r) => { try { localStorage.setItem(RATE_KEY, JSON.stringify([...badRates(), r])); } catch { /* private window */ } };

/** Opens `port` at `rate` and starts reading: a link, still silent. */
async function openLink(port, rate) {
  await port.open({ baudRate: rate, bufferSize: 65536 });
  // RTS asserted holds a V1 in reset (its CH343 bridge drives EN).
  await port.setSignals({ dataTerminalReady: false, requestToSend: false }).catch(() => {});
  const writer = port.writable.getWriter();
  const d = { port, rate, writer, reader: null, svc: null, info: null, installed: new Map() };
  d.svc = new FileSvc((b) => writer.write(b), { log: logFn });
  readLoop(d);
  return d;
}

async function closeLink(d) {
  if (!d) return;
  try { await d.reader?.cancel(); } catch { /* already gone */ }
  try { d.writer.releaseLock(); } catch { /* idem */ }
  try { await d.port.close(); } catch { /* idem */ }
}

async function readLoop(d) {
  try {
    d.reader = d.port.readable.getReader();
    for (;;) {
      const { value, done } = await d.reader.read();
      if (done) break;
      d.svc.feed(value);
    }
  } catch (e) {
    d.lostWhy = e.message;
    if (dev.link === d) logFn(String(e.message));
  } finally {
    d.svc.close();
    // The cable went, or the port failed under us.
    if (dev.link === d) {
      dev.link = null;
      dev.port = null;
      set("none", String(d.lostWhy ?? "lost"));
    }
  }
}

/** HELLO until it answers or `ms` pass (a V1 restarts when its port opens). */
async function helloWithin(d, ms) {
  const until = Date.now() + ms;
  for (;;) {
    try {
      return await d.svc.hello();
    } catch {
      if (dev.link !== d || Date.now() > until) return null;
    }
  }
}

/** Closes the link on purpose (its read loop must not call that a loss). */
async function swap() {
  const d = dev.link;
  dev.link = null;
  await closeLink(d);
}

let attempt = 0; // a newer attach makes an older one give up

/**
 * Opens `port`, waits up to `ms` for Aether to answer, and moves the line
 * rate. Ends in "aether" or "silent".
 */
async function attach(port, ms = 30000) {
  const mine = ++attempt;
  dev.port = port;
  dev.newerProto = 0;
  set("connecting");
  try {
    dev.link = await openLink(port, BASE_BAUD);
  } catch (e) {
    dev.port = null;
    set("none", e.message);
    return;
  }
  let info = await helloWithin(dev.link, ms);
  const rate = FAST.find((r) => info?.bauds?.includes(r) && !badRates().includes(r));
  if (info && rate && mine === attempt) {
    try {
      await dev.link.svc.baud(rate, BAUD_NEXT_START);
      await swap();
      dev.link = await openLink(port, rate);
      info = await helloWithin(dev.link, 20000);
      if (!info) {
        // That rate does not work here: back to the start rate, which the
        // device returns to by itself, and never this rate again.
        logFn(`${rate} baud: no answer, back to ${BASE_BAUD}`);
        markBad(rate);
        await swap();
        dev.link = await openLink(port, BASE_BAUD);
        info = await helloWithin(dev.link, 40000);
      }
    } catch (e) {
      logFn(String(e?.message ?? e));
    }
  }
  if (mine !== attempt) return;
  if (!info) {
    // Nothing that speaks the file service. The port stays chosen: the
    // System tab can install Aether on it.
    const d = dev.link;
    dev.link = null;
    await closeLink(d);
    set("silent");
    return;
  }
  if (info.proto > PROTO) {
    const d = dev.link;
    dev.link = null;
    await closeLink(d);
    dev.newerProto = info.proto;
    set("silent");
    return;
  }
  dev.link.info = info;
  logFn(`HELLO ${JSON.stringify(info)} at ${dev.link.rate} baud`);
  set("aether");
}

// Above the start rate the device goes back to it after 30 s without a
// frame: a page left open keeps the line in use.
setInterval(() => {
  const d = dev.link;
  if (dev.state === "aether" && d && d.rate !== BASE_BAUD) d.svc.hello().catch(() => {});
}, 10000);

/** Lets go of the link, leaving the line where the next client starts. */
async function detach() {
  attempt++;
  const d = dev.link;
  dev.link = null;
  if (!d) return;
  if (d.rate !== BASE_BAUD && d.info) await d.svc.baud(BASE_BAUD).catch(() => {});
  await closeLink(d);
}

// --- what the page calls -----------------------------------------------------------

/** Asks the person for a port and connects to it. */
export async function connect() {
  let port;
  try {
    port = await navigator.serial.requestPort();
  } catch {
    return; // the chooser was closed
  }
  await detach();
  await attach(port);
}

export async function disconnect() {
  await detach();
  dev.port = null;
  set("none");
}

/** Asks again what is on the chosen port (after "silent"). */
export async function retry() {
  if (dev.port && dev.state === "silent") await attach(dev.port);
}

/** Whether `port` is the one the page is connected to. */
export const holds = (port) => !!port && port === dev.port;

/**
 * The flasher is about to open `port`: if it is ours, close our side of it.
 * Returns whether it was.
 */
export async function lend(port) {
  if (!holds(port)) return false;
  await detach();
  set("lent");
  return true;
}

/**
 * The flasher is done with `port`. The device has restarted, possibly into
 * a new firmware that pushes its co-processor first, so it gets longer to
 * answer than a plain connection.
 */
export async function giveBack(port) {
  if (!holds(port) || dev.state !== "lent") return;
  await attach(port, 90000);
}

navigator.serial?.addEventListener("disconnect", (e) => {
  if (holds(e.target) && dev.state !== "lent") disconnect();
});
