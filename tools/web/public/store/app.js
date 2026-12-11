// The app store page: the catalogue, the device on the other end of a
// WebSerial port, and what is on its card (docs/FILE-SERVICE.md §7).
//
// Text from a manifest is someone else's: it goes in with textContent, never
// as markup.

import { t, applyStatic, LANG } from "./i18n.js";
import { FileSvc, FileSvcError, S, ACCESS, PROTO, sha256, BASE_BAUD, BAUD_NEXT_START } from "./filesvc.js";
import * as aeapp from "./aeapp.js";
import { renderFiles } from "./files.js";

const $ = (id) => document.getElementById(id);
const hasSerial = "serial" in navigator;

let catalog = null; // until catalog.json answers
let catalogError = null;
let dev = null;    // {port, reader, writer, svc, info, installed: Map(id -> entry)}
let busy = false;
let fileApp = null;
let shelf = "all";   // the category chip that is on
let view = "apps";   // "apps" or "files" // the package chosen from a file: {pkg, bytes, verified}

// --- little helpers -----------------------------------------------------------

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

function button(label, cls, onClick, disabled = false) {
  const b = el("button", `btn sm ${cls}`, label);
  b.disabled = disabled || busy;
  b.addEventListener("click", onClick);
  return b;
}

function size(n) {
  if (n >= 1 << 30) return `${(n / (1 << 30)).toFixed(1)} GB`;
  if (n >= 1 << 20) return `${(n / (1 << 20)).toFixed(1)} MB`;
  return `${Math.max(1, Math.round(n / 1024))} KB`;
}

function log(line) {
  const box = $("sLog");
  box.textContent += `${line}\n`;
  box.scrollTop = box.scrollHeight;
}

function progress(what, n, total) {
  $("sProg").hidden = false;
  $("sProgWhat").textContent = what;
  const pct = total ? Math.round((n / total) * 100) : 0;
  $("sProgPct").textContent = total ? `${size(n)} / ${size(total)} · ${pct}%` : "";
  $("sProgBar").style.width = `${total ? pct : 100}%`;
}

function banner(kind, text) {
  const b = $("devErr");
  b.className = `banner ${kind}`;
  b.textContent = text;
  b.hidden = !text;
}

function iconOf(app, iconUrl) {
  const box = el("div", "icon");
  const colour = /^#[0-9a-f]{6}$/i.test(app.color ?? "") ? app.color : "#4b5563";
  box.style.background = colour;
  if (iconUrl) {
    const img = el("img");
    img.alt = "";
    img.src = iconUrl;
    box.append(img);
  } else {
    box.textContent = (aeapp.localized(app.name, LANG) || app.id || "?").slice(0, 1).toUpperCase();
  }
  return box;
}

/**
 * Runs device operations one after another, in the order they were asked
 * for: one that comes while another runs (a drop onto a folder still being
 * read) waits its turn rather than being lost. The buttons are off meanwhile.
 */
let queue = Promise.resolve();
let pending = 0;

function task(fn) {
  if (!dev) return Promise.resolve();
  pending++;
  busy = true;
  render();
  queue = queue.then(async () => {
    if ($("devErr").classList.contains("err")) banner("", ""); // a new attempt: the last error is old news
    try {
      if (dev) await fn();
    } catch (e) {
      log(String(e?.message ?? e));
      if (dev?.info && e instanceof FileSvcError && (e.status === S.ACCESS || e.status === S.LOCKED)) {
        dev.info.access = ACCESS.NONE;
        banner("err", e.status === S.LOCKED ? t("device.locked") : t("device.noAccess"));
      } else {
        banner("err", t("prog.failed", e?.message ?? e));
      }
    } finally {
      busy = --pending > 0;
      $("sProg").hidden = true;
      render();
    }
  });
  return queue;
}

// --- the catalogue ------------------------------------------------------------

async function loadCatalog() {
  try {
    const r = await fetch("catalog.json", { cache: "no-store" });
    if (!r.ok) throw new Error(`${r.status} ${r.statusText}`);
    catalog = await r.json();
    $("catBadge").textContent = t("badge.apps", catalog.apps.length);
    $("catBadge").className = "badge ok";
  } catch (e) {
    catalog = { apps: [], trusted: [] };
    catalogError = e.message;
    $("catBadge").textContent = t("badge.noCatalog");
    $("catBadge").className = "badge bad";
  }
  render();
}

/** What a card says and offers for `app` on the connected device. */
function verdict(app) {
  if (dev?.info?.access !== ACCESS.GRANTED) return { note: t("card.connectFirst") };
  const fit = aeapp.fits(app, dev.info);
  if (fit === "api") return { note: t("card.needsApi", app.api), warn: true };
  if (fit === "caps") return { note: t("card.needsCaps"), warn: true };
  const have = dev.installed.get(app.id);
  if (have && aeapp.compareVersions(have.version, app.version) >= 0) return { note: t("card.installed"), ok: true };
  return { action: have ? t("card.update", app.version) : t("card.install") };
}

function catalogCard(app, iconUrl, onInstall) {
  const c = el("div", "card");
  c.append(iconOf(app, iconUrl));
  const body = el("div", "body");
  const top = el("div", "top");
  top.append(el("span", "name", aeapp.localized(app.name, LANG) || app.id), el("span", "ver", `v${app.version}`));
  body.append(top);
  const desc = aeapp.localized(app.description, LANG);
  if (desc) body.append(el("div", "desc", desc));
  const foot = el("div", "foot2");
  if (app.category) foot.append(el("span", "chip cat", shelfName(app.category)));
  const caps = new Set(dev?.info?.caps ?? []);
  for (const r of app.requires ?? []) foot.append(el("span", dev && !caps.has(r) ? "chip miss" : "chip", r));
  foot.append(el("span", "spacer"));
  const v = verdict(app);
  if (v.action) foot.append(button(v.action, "", onInstall));
  else foot.append(el("span", `state${v.ok ? " ok" : v.warn ? " warn" : ""}`, v.note));
  body.append(foot);
  c.append(body);
  return c;
}

// --- the device ---------------------------------------------------------------

// The line rate. WebSerial changes speed only by closing and reopening the
// port, and on V1 reopening it resets the board, so the page asks the device
// to listen at the new rate from its next start too (BAUD_NEXT_START), then
// reopens. One rate is tried per connection: one that does not answer is
// remembered here and the next connection tries the next one.
const FAST = [3000000, 921600];
const RATE_KEY = "aether.filesvc.badRates";
const badRates = () => { try { return JSON.parse(localStorage.getItem(RATE_KEY)) ?? []; } catch { return []; } };
const markBad = (r) => { try { localStorage.setItem(RATE_KEY, JSON.stringify([...badRates(), r])); } catch { /* private window */ } };

/** Opens `port` at `rate` and starts reading: a device record, still silent. */
async function openLink(port, rate) {
  await port.open({ baudRate: rate, bufferSize: 65536 });
  // RTS asserted holds a V1 in reset (its CH343 bridge drives EN).
  await port.setSignals({ dataTerminalReady: false, requestToSend: false }).catch(() => {});
  const writer = port.writable.getWriter();
  const d = { port, rate, writer, reader: null, svc: null, info: null, installed: new Map() };
  d.svc = new FileSvc((b) => writer.write(b), { log });
  readLoop(d);
  return d;
}

async function closeLink(d) {
  try { await d.reader?.cancel(); } catch { /* already gone */ }
  try { d.writer.releaseLock(); } catch { /* idem */ }
  try { await d.port.close(); } catch { /* idem */ }
}

/** HELLO until it answers or `ms` pass (a V1 restarts when its port opens). */
async function helloWithin(d, ms) {
  const until = Date.now() + ms;
  for (;;) {
    try {
      return await d.svc.hello();
    } catch (e) {
      if (dev !== d || Date.now() > until) return null;
    }
  }
}

async function connect() {
  banner("", "");
  let port;
  try {
    port = await navigator.serial.requestPort();
  } catch {
    return; // the person closed the chooser
  }
  try {
    dev = await openLink(port, BASE_BAUD);
  } catch (e) {
    banner("err", t("device.lost", e.message));
    return;
  }
  $("devTitle").textContent = t("device.connecting");
  $("devSub").textContent = t("device.connectingSub");
  $("connect").hidden = true;
  $("disconnect").hidden = false;

  let info = await helloWithin(dev, 30000);
  const rate = FAST.find((r) => info?.bauds?.includes(r) && !badRates().includes(r));
  if (info && rate) {
    try {
      await dev.svc.baud(rate, BAUD_NEXT_START);
      await closeLink(dev);
      dev = await openLink(port, rate);
      info = await helloWithin(dev, 20000);
      if (!info) {
        // That rate does not work here: back to the start rate, which the
        // device returns to by itself, and never this rate again.
        log(`${rate} baud: no answer, back to ${BASE_BAUD}`);
        markBad(rate);
        await closeLink(dev);
        dev = await openLink(port, BASE_BAUD);
        info = await helloWithin(dev, 40000);
      }
    } catch (e) {
      log(String(e?.message ?? e));
    }
  }
  if (!info) {
    banner("err", t("device.noAnswer"));
    await disconnect();
    return;
  }
  dev.info = info;
  log(`HELLO ${JSON.stringify(info)} at ${dev.rate} baud`);
  if (info.proto > PROTO) {
    banner("err", t("device.newerProto", info.proto));
    await disconnect();
    return;
  }
  render();
  if (info.access === ACCESS.GRANTED) await task(loadInstalled);
}

// Above the start rate the device goes back to it after 30 s without a frame:
// a page left open keeps the line in use.
setInterval(() => {
  if (dev?.info && dev.rate !== BASE_BAUD && !busy) dev.svc.hello().catch(() => {});
}, 10000);

async function readLoop(d) {
  try {
    d.reader = d.port.readable.getReader();
    for (;;) {
      const { value, done } = await d.reader.read();
      if (done) break;
      d.svc.feed(value);
    }
  } catch (e) {
    if (dev === d) {
      banner("err", t("device.lost", e.message));
      log(String(e.message));
    }
  } finally {
    d.svc.close();
    if (dev === d) {
      dev = null;
      render();
    }
  }
}

async function disconnect() {
  const d = dev;
  dev = null;
  if (!d) return;
  // Leave the line where the next client starts.
  if (d.rate !== BASE_BAUD && d.info) await d.svc.baud(BASE_BAUD).catch(() => {});
  await closeLink(d);
  render();
}

async function allow() {
  banner("", "");
  $("asking").hidden = false;
  try {
    await task(async () => {
      try {
        await dev.svc.access();
      } catch (e) {
        if (e instanceof FileSvcError && e.status === S.DENIED) {
          banner("err", t("device.denied"));
          return;
        }
        throw e;
      }
      dev.info.access = ACCESS.GRANTED;
      await loadInstalled();
    });
  } finally {
    $("asking").hidden = true;
  }
}

/** What is in /apps: packages and development directories, by id. */
async function loadInstalled() {
  progress(t("prog.reading"));
  dev.info = { ...(await dev.svc.hello()), access: ACCESS.GRANTED };
  let list = [];
  try {
    list = await dev.svc.list("apps");
  } catch (e) {
    if (e.status !== S.NOTFOUND) throw e;
  }
  const found = new Map();
  for (const e of list) {
    const path = `apps/${e.name}`;
    try {
      if (!e.dir && e.name.endsWith(".aeapp")) {
        let m = aeapp.manifest(await dev.svc.readAt(path, 0, Math.min(e.size, 4096)), e.size);
        if (!m) m = aeapp.manifest(await dev.svc.readAt(path, 0, Math.min(e.size, 65536)), e.size);
        if (m) found.set(m.id, { ...m, path, size: e.size, dir: false });
      } else if (e.dir) {
        const raw = await dev.svc.readAt(`${path}/manifest.json`, 0, 16384);
        const m = JSON.parse(new TextDecoder().decode(raw));
        if (!found.has(m.id)) found.set(m.id, { ...m, path, size: 0, dir: true });
      }
    } catch (err) {
      log(`${path}: ${err.message}`);
    }
  }
  dev.installed = found;
}

async function install(id, bytes) {
  const name = aeapp.localized(dev.installed.get(id)?.name, LANG) || id;
  await dev.svc.mkdir("apps");
  await dev.svc.write(`apps/${id}.aeapp`, bytes, (n, total) => progress(t("prog.installing", name), n, total));
  await loadInstalled();
  banner("ok", t("prog.done", aeapp.localized(dev.installed.get(id)?.name, LANG) || id));
}

async function installFromCatalog(app) {
  await task(async () => {
    const name = aeapp.localized(app.name, LANG) || app.id;
    progress(t("prog.installing", name), 0, app.size);
    const r = await fetch(app.file, { cache: "no-store" });
    if (!r.ok) throw new Error(`${app.file}: ${r.status}`);
    const bytes = new Uint8Array(await r.arrayBuffer());
    const digest = Array.from(await sha256(bytes), (b) => b.toString(16).padStart(2, "0")).join("");
    if (app.sha256 && digest !== app.sha256) throw new Error(`${app.file}: SHA-256`);
    await install(app.id, bytes);
  });
}

async function remove(entry) {
  const name = aeapp.localized(entry.name, LANG) || entry.id;
  if (!confirm(t("installed.removeAsk", name))) return;
  await task(async () => {
    progress(t("prog.removing", name));
    await dev.svc.remove(entry.path);
    await loadInstalled();
    banner("ok", t("prog.removed", name));
  });
}

// --- a package from a file ----------------------------------------------------

async function chooseFile(file) {
  const out = $("fileOut");
  out.replaceChildren();
  fileApp = null;
  const bytes = new Uint8Array(await file.arrayBuffer());
  let pkg;
  try {
    pkg = aeapp.read(bytes);
  } catch (e) {
    out.append(el("div", "warnbox", `${file.name}: ${e.message}`));
    return;
  }
  fileApp = { pkg, bytes, verified: await aeapp.verify(bytes).catch(() => null) };
  render();
}

function fileCard() {
  const out = $("fileOut");
  out.replaceChildren();
  if (!fileApp) return;
  const { pkg, bytes, verified } = fileApp;
  const m = pkg.manifest;
  const app = { ...m, size: pkg.size };
  const url = pkg.icon ? URL.createObjectURL(new Blob([pkg.icon], { type: "image/png" })) : null;
  out.append(catalogCard(app, url, () => task(() => install(m.id, bytes))));
  if (verified === false) out.append(el("div", "warnbox", t("file.badSig")));
  else if (verified === null) out.append(el("div", "warnbox", t("file.noVerify")));
  else if (!(catalog?.trusted ?? []).includes(pkg.signer)) out.append(el("div", "warnbox", t("file.unsigned", pkg.signer.slice(0, 16))));
}

// --- drawing ------------------------------------------------------------------

function renderDevice() {
  const connected = !!dev;
  $("connect").hidden = connected || !hasSerial;
  $("disconnect").hidden = !connected;
  $("connect").disabled = busy;
  const info = dev?.info;
  $("allow").hidden = !info || info.access === ACCESS.GRANTED;
  $("allow").disabled = busy;
  if (!info) {
    if (!connected) {
      $("devTitle").textContent = t("device.none");
      $("devSub").textContent = t("device.noneSub");
    }
    return;
  }
  const board = { v1: "T-Display-P4 V1", v2: "T-Display-P4 V2", air: "T-Display-P4 AIR" }[info.board] ?? info.board ?? "Aether";
  $("devTitle").textContent = t("device.title", board, info.version ?? "?");
  const sub = $("devSub");
  sub.replaceChildren();
  const bits = [info.card === false ? t("device.noCard") : info.free !== undefined ? t("device.card", size(info.free), size(info.total)) : null,
    info.access === ACCESS.GRANTED ? t("device.access") : t("device.noAccess"), `API ${info.api ?? "?"}`, `${dev.rate >= 1e6 ? `${dev.rate / 1e6} M` : `${dev.rate / 1000} k`}baud`].filter(Boolean);
  sub.append(el("span", "", bits.join(" · ")));
}

function renderInstalled() {
  const granted = dev?.info?.access === ACCESS.GRANTED;
  $("secInstalled").hidden = !granted;
  $("refresh").disabled = busy;
  $("catN").textContent = granted ? "3" : "2";
  $("fileN").textContent = granted ? "4" : "3";
  if (!granted) return;
  const box = $("installed");
  box.replaceChildren();
  if (!dev.installed.size) {
    box.append(el("div", "empty", t("installed.empty")));
    return;
  }
  for (const e of [...dev.installed.values()].sort((a, b) => a.id.localeCompare(b.id))) {
    const fromCat = catalog?.apps.find((a) => a.id === e.id);
    const row = el("div", "row");
    row.append(iconOf(e, fromCat?.icon ?? null));
    const what = el("div", "what");
    what.append(el("b", "", aeapp.localized(e.name, LANG) || e.id));
    what.append(el("span", "g", e.dir ? `${e.id} · v${e.version} · ${t("installed.dev")}` : `${e.id} · v${e.version} · ${size(e.size)}`));
    row.append(what);
    if (fromCat && aeapp.compareVersions(e.version, fromCat.version) < 0 && aeapp.fits(fromCat, dev.info) === "ok") {
      row.append(button(t("card.update", fromCat.version), "", () => installFromCatalog(fromCat)));
    }
    if (!e.dir) row.append(button(t("installed.remove"), "danger", () => remove(e)));
    box.append(row);
  }
}

/** A category's name; one this page has no words for is shown as its id. */
function shelfName(id) {
  const key = `cat.${id}`;
  const s = t(key);
  return s === key ? id : s;
}

/** The chips: All, then each category with apps, in the catalogue's order. */
function renderShelves() {
  const box = $("cats");
  box.replaceChildren();
  const apps = catalog?.apps ?? [];
  const used = new Set(apps.map((a) => a.category).filter(Boolean));
  const order = [...(catalog?.categories ?? []).filter((c) => used.has(c)), ...[...used].filter((c) => !(catalog?.categories ?? []).includes(c)).sort()];
  box.hidden = order.length < 2;
  if (shelf !== "all" && !used.has(shelf)) shelf = "all";
  for (const id of ["all", ...order]) {
    const b = el("button", id === shelf ? "on" : "", id === "all" ? t("cat.all") : shelfName(id));
    b.append(el("span", "k", String(id === "all" ? apps.length : apps.filter((a) => a.category === id).length)));
    b.addEventListener("click", () => { shelf = id; render(); });
    box.append(b);
  }
}

function renderCatalog() {
  renderShelves();
  const grid = $("catalog");
  grid.replaceChildren();
  const note = $("catNote");
  note.hidden = !catalog || (catalog.apps.length > 0 && !catalogError);
  if (!catalog) return;
  for (const app of catalog.apps.filter((a) => shelf === "all" || a.category === shelf)) grid.append(catalogCard(app, app.icon, () => installFromCatalog(app)));
  note.textContent = catalogError ? t("catalog.failed", catalogError) : t("catalog.empty");
}

/** What the Files view needs from here. */
const filesCtx = {
  dev: () => dev,
  task: (fn) => task(fn),
  progress, banner, el, button, size,
};

function render() {
  $("viewApps").hidden = view !== "apps";
  $("viewFiles").hidden = view !== "files";
  if (view === "files") renderFiles(filesCtx, $("files"));
  renderDevice();
  renderInstalled();
  renderCatalog();
  fileCard();
}

// --- start --------------------------------------------------------------------

applyStatic($("storeView"));
$("sUnsupported").hidden = hasSerial;
$("connect").addEventListener("click", connect);
$("disconnect").addEventListener("click", disconnect);
$("allow").addEventListener("click", allow);
$("refresh").addEventListener("click", () => task(loadInstalled));
/** Shows "apps" or "files" (shell.js owns the tabs). */
export function setView(v) {
  const back = view === "files" && v === "apps";
  view = v;
  // The Files view may have changed apps/: read it again on the way back.
  if (back && dev?.info?.access === ACCESS.GRANTED) task(loadInstalled);
  else render();
}

/**
 * Hands the serial port over (to the flasher): null while something runs,
 * otherwise whether there was a device to disconnect.
 */
export async function release() {
  if (busy) return null;
  const had = !!dev;
  await disconnect();
  return had;
}

export const isBusy = () => busy;

const drop = $("sDrop");
drop.innerHTML = t("file.drop", `<a id="sPick">${t("file.choose")}</a>`);
$("sPick").addEventListener("click", () => $("sFileInput").click());
$("sFileInput").addEventListener("change", (e) => e.target.files[0] && chooseFile(e.target.files[0]));
drop.addEventListener("dragover", (e) => { e.preventDefault(); drop.classList.add("over"); });
drop.addEventListener("dragleave", () => drop.classList.remove("over"));
drop.addEventListener("drop", (e) => {
  e.preventDefault();
  drop.classList.remove("over");
  if (e.dataTransfer.files[0]) chooseFile(e.dataTransfer.files[0]);
});
navigator.serial?.addEventListener("disconnect", (e) => {
  if (dev && e.target === dev.port) disconnect();
});

render();
loadCatalog();
