// The Apps and Files tabs: the catalogue, and what is on the card of the
// device the page is connected to (../device.js; docs/FILE-SERVICE.md §7).
//
// Text from a manifest is someone else's: it goes in with textContent, never
// as markup.

import { t, applyStatic, LANG } from "./i18n.js";
import { FileSvcError, Cancelled, S, ACCESS, sha256 } from "./filesvc.js";
import * as device from "../device.js";
import * as aeapp from "./aeapp.js";
import { renderFiles } from "./files.js";
import { renderArchive } from "./archive.js";

const $ = (id) => document.getElementById(id);
const hasSerial = "serial" in navigator;

let catalog = null; // until catalog.json answers
let catalogError = null;
let dev = null;    // device.dev.link while Aether is connected: {svc, info, installed: Map(id -> entry), …}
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

// The rate of the transfer on screen, counted from its own start: a new
// operation, or one that went back to 0, starts the clock again.
const rate = { what: "", at: 0 };

function progress(what, n, total) {
  $("sProg").hidden = false;
  $("sProgWhat").textContent = what;
  const now = performance.now();
  if (what !== rate.what || !n) Object.assign(rate, { what, at: now });
  const secs = (now - rate.at) / 1000;
  const speed = n && secs >= 1 ? ` · ${size(n / secs)}/s` : "";
  const pct = total ? Math.round((n / total) * 100) : 0;
  $("sProgPct").textContent = total ? `${size(n)} / ${size(total)} · ${pct}%${speed}` : "";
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

/** Runs `fn` at once, beside the queue, for a read that must not wait behind
 * a long operation (a folder listing during a copy); draws again when done. */
async function now(fn) {
  if (!dev) return;
  try {
    await fn();
  } catch (e) {
    failed(e);
  } finally {
    render();
  }
}

// The copy that Cancel stops: an AbortController while one runs.
let cancelling = null;

/** An abort signal for the copy about to run, and Cancel on the progress line. */
function cancellable() {
  cancelling = new AbortController();
  $("sProgCancel").hidden = false;
  $("sProgCancel").disabled = false;
  return cancelling.signal;
}

$("sProgCancel").addEventListener("click", () => {
  cancelling?.abort();
  $("sProgCancel").disabled = true; // until the device has let go of the copy
});

function failed(e) {
  if (e instanceof Cancelled) {
    banner("info", t("prog.cancelled"));
    return;
  }
  log(String(e?.message ?? e));
  if (dev?.info && e instanceof FileSvcError && (e.status === S.ACCESS || e.status === S.LOCKED)) {
    dev.info.access = ACCESS.NONE;
    banner("err", e.status === S.LOCKED ? t("device.locked") : t("device.noAccess"));
  } else {
    banner("err", t("prog.failed", e?.message ?? e));
  }
}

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
      failed(e);
    } finally {
      busy = --pending > 0;
      cancelling = null;
      $("sProgCancel").hidden = true;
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
  if (fit === "old") return { note: t("card.oldApi"), warn: true };
  if (fit === "api") return { note: t("card.needsApi", app.api), warn: true };
  if (fit === "caps") return { note: t("card.needsCaps"), warn: true };
  if (fit === "board") return { note: t("card.unsupported"), warn: true };
  const have = dev.installed.get(app.id);
  if (have && aeapp.compareVersions(have.version, app.version) >= 0) return { note: t("card.installed"), ok: true };
  return { action: have ? t("card.update", app.version) : t("card.install") };
}

const NET_ICONS = {
  internet: "M12 2a10 10 0 1 0 0 20 10 10 0 0 0 0-20M2 12h20M12 2c3 3 4 6.500 4 10s-1 7-4 10c-3-3-4-6.500-4-10s1-7 4-10",
  lan: "M9 3h6v5H9zM3 16h6v5H3zM15 16h6v5h-6zM12 8v4M6 16v-4h12v4",
  server: "M14 4h5v16h-5M3 12h11M10 8l4 4-4 4",
};

function netIcon(cap) {
  const NS = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(NS, "svg");
  svg.setAttribute("viewBox", "0 0 24 24");
  svg.setAttribute("aria-hidden", "true");
  const path = document.createElementNS(NS, "path");
  path.setAttribute("d", NET_ICONS[cap]);
  svg.append(path);
  return svg;
}

/** One row a capability: its icon, what it is and what it means. */
function netRows(caps, fresh = []) {
  const box = el("div", "netrows");
  for (const cap of caps) {
    const row = el("div", `netrow${cap === "server" ? " guests" : ""}`);
    const words = el("div", "what");
    words.append(el("b", "", t(`net.${cap}`)), el("span", "", t(`net.${cap}Hint`)));
    row.append(netIcon(cap), words);
    if (fresh.includes(cap)) row.append(el("span", "new", t("net.new")));
    box.append(row);
  }
  return box;
}

const netOpen = new Set(); // the apps whose network line is unfolded: a redraw keeps it

/** The card's line about the network, which unfolds; null for an app without. */
function netLine(app) {
  const caps = aeapp.netCaps(app);
  if (!caps.length) return null;
  const box = el("details", "net");
  box.open = netOpen.has(app.id);
  box.addEventListener("toggle", () => (box.open ? netOpen.add(app.id) : netOpen.delete(app.id)));
  const line = el("summary", "", `${t("net.line")} `);
  caps.forEach((cap, i) => {
    if (i) line.append(", ");
    line.append(el("span", cap === "server" ? "guests" : "", t(`net.${cap}Short`)));
  });
  box.append(line, el("div", "nethead", t("net.can")), netRows(caps, aeapp.newNetCaps(app, dev?.installed?.get(app.id))));
  return box;
}

/** Asks before an update that may do more than the installed version; true to go on. */
function askNew(app) {
  const have = dev?.installed?.get(app.id);
  const fresh = aeapp.newNetCaps(app, have);
  if (!fresh.length) return Promise.resolve(true);
  return new Promise((resolve) => {
    const d = el("dialog", "asknew");
    const head = el("h3", "", t("net.askTitle", aeapp.localized(app.name, LANG) || app.id, app.version));
    head.id = "askNewTitle";
    d.setAttribute("aria-labelledby", head.id);
    d.append(head, netRows(fresh));
    const had = aeapp.netCaps(have);
    if (had.length) d.append(el("p", "", t("net.askHad", had.map((c) => t(`net.${c}Short`)).join(", "))));
    const foot = el("div", "afoot");
    const no = el("button", "btn sm ghost", t("ar.cancel"));
    const yes = el("button", "btn sm", t("upd.one"));
    no.addEventListener("click", () => d.close());
    yes.addEventListener("click", () => d.close("yes"));
    foot.append(no, yes);
    d.append(foot);
    d.addEventListener("close", () => {
      d.remove();
      resolve(d.returnValue === "yes");
    });
    $("storeView").append(d);
    d.showModal();
  });
}

/** Installs what `run` installs, once the person agrees to what `app` newly asks. */
async function agreed(app, run) {
  if (await askNew(app)) await run();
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
  // Its page on the site: an app of this repository has one named after its id.
  if (catalog?.apps.includes(app)) {
    const more = el("a", "more", t("card.more"));
    more.href = `../docs/apps/${app.id.toUpperCase()}.html`;
    body.append(more);
  }
  const net = netLine(app);
  if (net) body.append(net);
  const foot = el("div", "foot2");
  if (app.category) foot.append(el("span", "chip cat", shelfName(app.category)));
  const caps = new Set(dev?.info?.caps ?? []);
  const other = (list) => (list ?? []).filter((c) => !aeapp.NET_CAPS.includes(c));
  for (const r of other(app.requires)) foot.append(el("span", dev && !caps.has(r) ? "chip miss" : "chip", r));
  const uses = other(app.uses);
  if (uses.length) foot.append(el("span", "chip", t("card.uses", uses.join(", "))));
  foot.append(el("span", "spacer"));
  const v = verdict(app);
  if (v.action) foot.append(button(v.action, "", onInstall));
  else foot.append(el("span", `state${v.ok ? " ok" : v.warn ? " warn" : ""}`, v.note));
  body.append(foot);
  c.append(body);
  return c;
}

// --- the device ---------------------------------------------------------------

/** Asks for access on the device's screen. */
export async function allow() {
  banner("", "");
  $("asking").hidden = !!dev?.ble; // nothing to answer on the device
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
  const signal = cancellable();
  await dev.svc.write(`apps/${id}.aeapp`, bytes, (n, total) => progress(t("prog.installing", name), n, total), signal);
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

/** A file, or a folder and everything in it: FAT deletes a folder only once
 * it is empty (FILE-SERVICE.md §4). */
async function removeTree(path, dir) {
  if (dir) for (const c of await dev.svc.list(path)) await removeTree(`${path}/${c.name}`, c.dir);
  await dev.svc.remove(path);
}

/** A package, or a development directory with everything in it. Its data
 * in appdata/ stays, as the device's Store leaves it unless asked. */
async function remove(entry) {
  const name = aeapp.localized(entry.name, LANG) || entry.id;
  if (!confirm(t(entry.dir ? "installed.removeDevAsk" : "installed.removeAsk", name))) return;
  await task(async () => {
    progress(t("prog.removing", name));
    await removeTree(entry.path, entry.dir);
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
  out.append(catalogCard(app, url, () => agreed(app, () => task(() => install(m.id, bytes)))));
  if (verified === false) out.append(el("div", "warnbox", t("file.badSig")));
  else if (verified === null) out.append(el("div", "warnbox", t("file.noVerify")));
  else if (!(catalog?.trusted ?? []).includes(pkg.signer)) out.append(el("div", "warnbox", t("file.unsigned", pkg.signer.slice(0, 16))));
}

// --- drawing ------------------------------------------------------------------

function renderInstalled() {
  const granted = dev?.info?.access === ACCESS.GRANTED;
  $("secInstalled").hidden = !granted;
  $("refresh").disabled = busy;
  $("catN").textContent = granted ? "2" : "1";
  $("fileN").textContent = granted ? "3" : "2";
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
      row.append(button(t("card.update", fromCat.version), "", () => agreed(fromCat, () => installFromCatalog(fromCat))));
    }
    row.append(button(t("installed.remove"), "danger", () => remove(e)));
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
  for (const app of catalog.apps.filter((a) => shelf === "all" || a.category === shelf)) grid.append(catalogCard(app, app.icon, () => agreed(app, () => installFromCatalog(app))));
  note.textContent = catalogError ? t("catalog.failed", catalogError) : t("catalog.empty");
}

/** What the Files view needs from here. */
const filesCtx = {
  dev: () => dev,
  task: (fn) => task(fn),
  now: (fn) => now(fn),
  cancellable,
  progress, banner, el, button, size,
  render: () => render(),
};

function render() {
  appsListener();
  $("viewApps").hidden = view !== "apps";
  $("viewFiles").hidden = view !== "files";
  $("viewArchive").hidden = view !== "archive";
  if (view === "files") renderFiles(filesCtx, $("files"));
  if (view === "archive") renderArchive(filesCtx, $("archive"));
  renderInstalled();
  renderCatalog();
  fileCard();
}

// --- start --------------------------------------------------------------------

applyStatic($("storeView"));
$("sUnsupported").hidden = hasSerial || "bluetooth" in navigator;
$("allow").addEventListener("click", allow);
$("refresh").addEventListener("click", () => task(loadInstalled));
/** Shows "apps", "archive" or "files" (shell.js owns the tabs). */
export function setView(v) {
  const back = (view === "files" || view === "archive") && v === "apps";
  view = v;
  // The Files view may have changed apps/: read it again on the way back.
  if (back && dev?.info?.access === ACCESS.GRANTED) task(loadInstalled);
  else render();
}

export const isBusy = () => busy;

let appsListener = () => {};
/** Calls `fn` when what can be updated may have changed. */
export function onApps(fn) {
  appsListener = fn;
}

/** The catalogue's apps the connected device has an older version of. Those
 * that ask for more than the installed version (`asking`) are the person's to
 * update one by one; "Update everything" takes the others. */
export function appUpdates(asking = false) {
  if (dev?.info?.access !== ACCESS.GRANTED || !catalog) return [];
  return catalog.apps.filter((a) => {
    const have = dev.installed.get(a.id);
    return have && !have.dir && aeapp.compareVersions(have.version, a.version) < 0 && aeapp.fits(a, dev.info) === "ok" &&
      (aeapp.newNetCaps(a, have).length > 0) === asking;
  });
}

/** An app's name in the page's language. */
export const nameOf = (app) => aeapp.localized(app.name, LANG) || app.id;

/** Updates every app appUpdates() names, one after another. */
export async function updateApps() {
  for (const app of appUpdates()) await installFromCatalog(app);
}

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
// The connection is the page's: follow it.
device.onChange(() => {
  const link = device.dev.link;
  const fresh = link && link !== dev;
  dev = link;
  if (fresh && dev.info.access === ACCESS.GRANTED) task(loadInstalled);
  // Over Bluetooth the device asks nothing: having its connection screen open
  // is the consent (FILE-SERVICE.md §2), so access is taken at once.
  else if (fresh && dev.ble) allow();
  else render();
});
device.setLog(log);

render();
loadCatalog();
