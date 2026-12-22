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
//
// Or, instead of a port, Bluetooth (connectBle): the device's management
// peripheral, open while "Connect over Bluetooth" is on its screen. The same
// file service runs over two GATT characteristics; `dev.port` stays null and
// `dev.link.ble` is set, so nothing here offers it to the flasher.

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
  if (d.ble) {
    d.svc.close();
    try { d.ble.gatt.disconnect(); } catch { /* already gone */ }
    return;
  }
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
  dev.viaBle = false;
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
  if (dev.state === "aether" && d && !d.ble && d.rate !== BASE_BAUD) d.svc.hello().catch(() => {});
}, 10000);

/** Lets go of the link, leaving the line where the next client starts. */
async function detach() {
  attempt++;
  const d = dev.link;
  dev.link = null;
  if (!d) return;
  if (!d.ble && d.rate !== BASE_BAUD && d.info) await d.svc.baud(BASE_BAUD).catch(() => {});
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

// How long the notice stays readable before the port is taken.
const NOTICE_MS = 4000;

/** Before a write by the ROM loader on `port`: the device says on its screen
 * that it will go dark. One that cannot say it is written all the same. */
export async function warn(port) {
  if (!holds(port) || dev.state !== "aether") return;
  try {
    await dev.link.svc.notice();
    await new Promise((r) => setTimeout(r, NOTICE_MS));
  } catch (e) {
    logFn(String(e?.message ?? e));
  }
}

/**
 * The device is restarting into a system it installed itself. The port stays
 * open at its rate, which the device keeps for that start: reopening it would
 * reset a V1 before the new system is confirmed, and its bootloader would go
 * back to the old one. Over Bluetooth the link goes with the restart.
 */
export async function restarted() {
  const d = dev.link;
  if (!d) return;
  if (d.ble) return disconnect();
  const mine = ++attempt;
  set("connecting");
  // Not a word until it is down: a frame heard now would undo the kept rate.
  await new Promise((r) => setTimeout(r, 3000));
  const info = await helloWithin(d, 90000);
  if (mine !== attempt || dev.link !== d) return;
  if (info) {
    d.info = info;
    set("aether");
    return;
  }
  // Confirmed long ago if it runs at all, so the port may be reopened.
  await swap();
  await attach(d.port, 90000);
}

// --- Bluetooth ------------------------------------------------------------------

// COPROCESSOR §7.4: one service, RX written by the page, TX notified back.
export const BLE_SERVICE = "a3e10001-6b9c-4f2e-9a51-7d3c2f0e8b41";
const BLE_RX = "a3e10002-6b9c-4f2e-9a51-7d3c2f0e8b41";
const BLE_TX = "a3e10003-6b9c-4f2e-9a51-7d3c2f0e8b41";
// Until HELLO says the link's ATT MTU, writes go with response, up to 512
// bytes (the browser splits a long one). Then they go WITHOUT response in
// slices of MTU - 3, many to a connection event: that is the speed. The
// device buffers what its link has not taken, and it cannot overflow, because
// the file service keeps at most three requests in flight.
const BLE_CHUNK = 512;

export const hasBle = !!navigator.bluetooth;

async function bleWriter(rx, mode) {
  let chain = Promise.resolve();
  return (bytes) => {
    chain = chain.then(async () => {
      const step = mode.slice || BLE_CHUNK; // 0 until HELLO says the MTU
      for (let off = 0; off < bytes.length; off += step) {
        const part = bytes.subarray(off, off + step);
        for (let tries = 0; ; tries++) {
          try {
            if (mode.slice) await rx.writeValueWithoutResponse(part);
            else await rx.writeValueWithResponse(part);
            break;
          } catch (e) {
            if (tries >= 20) throw e;
            await new Promise((r) => setTimeout(r, 50));
          }
        }
      }
    });
    return chain;
  };
}

/** Asks the person for an Aether nearby and connects to it over Bluetooth. */
export async function connectBle() {
  let device;
  try {
    device = await navigator.bluetooth.requestDevice({ filters: [{ services: [BLE_SERVICE] }] });
  } catch {
    return; // the chooser was closed
  }
  await detach();
  const mine = ++attempt;
  dev.port = null;
  dev.newerProto = 0;
  dev.viaBle = true; // the header's hint while connecting
  set("connecting");
  let d;
  try {
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(BLE_SERVICE);
    const rx = await service.getCharacteristic(BLE_RX);
    const tx = await service.getCharacteristic(BLE_TX);
    // Subscribing needs the encrypted link: the first time, this is where
    // the system asks for the six digits shown on the device.
    await tx.startNotifications();
    d = { port: null, ble: device, rate: 0, writer: null, reader: null, svc: null, info: null, installed: new Map() };
    d.bleMode = { slice: 0 };
    d.svc = new FileSvc(await bleWriter(rx, d.bleMode), { log: logFn });
    tx.addEventListener("characteristicvaluechanged", (e) => {
      const v = e.target.value;
      d.svc.feed(new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
    });
    device.addEventListener("gattserverdisconnected", () => {
      d.svc.close();
      if (dev.link === d) {
        dev.link = null;
        set("none", "Bluetooth");
      }
    });
    dev.link = d;
  } catch (e) {
    try { device.gatt.disconnect(); } catch { /* not connected */ }
    if (mine === attempt) set("none", e.message);
    return;
  }
  // The first time, the person is typing the pairing code meanwhile.
  const info = await helloWithin(d, 90000);
  if (mine !== attempt) return;
  if (!info || info.proto > PROTO) {
    dev.link = null;
    device.gatt.disconnect();
    dev.newerProto = info ? info.proto : 0;
    set("silent");
    return;
  }
  d.info = info;
  if (info.mtu > 23) d.bleMode.slice = info.mtu - 3;
  logFn(`HELLO ${JSON.stringify(info)} over Bluetooth`);
  set("aether");
}

navigator.serial?.addEventListener("disconnect", (e) => {
  if (holds(e.target) && dev.state !== "lent") disconnect();
});
