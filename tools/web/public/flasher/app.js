// The flasher page: board → image → device → options → write.
// See docs/BUILD-AND-FLASH.md § 2.5 (flow), § 2.6 (devices), § 2.7 (writing).

// The Flasher tab of the device page (../index.html, ../shell.js). Its
// fetches are relative to the page, so the same files work from
// `npm run web` (at "/") and from GitHub Pages (at "<base>device/").
import { ESPLoader, Transport } from "./vendor/esptool-js.js";
import "./vendor/spark-md5.js";
import { ROM_BAUD, makeLoader, connectSession, closeSession, readVerified, transferRates } from "./serial-session.js";
import { LANG, t, applyStatic } from "./i18n.js";

// MD5 is the stub protocol's integrity check, not a security signature.
const md5 = (bytes) => SparkMD5.ArrayBuffer.hash(
  bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength),
);

// esptool erases flash a sector at a time, so an offset that is not a multiple
// of this cannot be written at all.
const SECTOR = 0x1000;

const $ = (id) => document.getElementById(id);

// ── What a VID:PID tells us before we touch the chip ─────────────────────────
// This identifies the USB bridge, not the silicon behind it, so it ranks and
// filters — it never decides. The probe is what decides.
const USB_IDS = {
  "303a:1001": { kind: "native", what: "device.native.jtag" },
  "303a:1000": { kind: "native", what: "device.native.cdc" },
  "10c4:ea60": { kind: "adapter", what: "device.adapter.cp210x" },
  "1a86:7523": { kind: "adapter", what: "device.adapter.ch340" },
  "1a86:55d4": { kind: "adapter", what: "device.adapter.ch9102" },
  "0403:6001": { kind: "adapter", what: "device.adapter.ftdi" },
  "0403:6010": { kind: "adapter", what: "device.adapter.ftdi" },
  "0403:6015": { kind: "adapter", what: "device.adapter.ftdi" },
};

const CHIPS = ["ESP32-P4", "ESP32-C6", "ESP32-C5"];

const FLASH_PRESETS = [
  { id: "keep", label: null, flash: { size: "keep", mode: "keep", freq: "keep" } },
  { id: "16m", label: "16MB dio 80m", flash: { size: "16MB", mode: "dio", freq: "80m" } },
  { id: "4m", label: "4MB dio 80m", flash: { size: "4MB", mode: "dio", freq: "80m" } },
];

const hex4 = (n) => (n === undefined ? "????" : n.toString(16).padStart(4, "0"));
const kb = (n) => (n >= 1048576 ? `${(n / 1048576).toFixed(2)} MB` : `${Math.round(n / 1024)} KB`);

// WHERE THE MAIN IMAGES COME FROM, in the order they are looked for. On the
// documentation site the newest GitHub release is published beside the page
// (firmware/, by .github/workflows/docs.yml); `npm run web` serves the
// local build (dist/) and the /fetch proxy. Whichever answers first is the
// primary source; a URL and your own files are the secondary ones.
const ORIGINS = [
  { mode: "release", base: "firmware/" },
  { mode: "local", base: "dist/" },
];

const state = {
  manifest: null,
  mode: null, // "release" | "local"
  base: null, // where the manifest's paths resolve
  release: null, // update.json of the published release, when mode is "release"
  tab: "local",
  boardId: null,
  buildId: null, // an id inside whichever manifest the active tab is showing
  remote: null, // { manifest, base }
  urlError: null, // why the last URL could not be loaded; kept in state so a render shows it
  custom: null, // { label, chipIdx, presetIdx, parts: [{ name, data, offsetText }] }
  ports: [],
  selected: [],
  busy: false,
};

// The page's connection (../device.js) may hold a port this flasher is about
// to open: `before` takes it over and `after` hands it back. shell.js wires
// them; on their own they do nothing.
// Where the application goes in every P4 image set: ota_0 (partitions.csv).
const APP_OFFSET = 0x30000;

let hooks = { warn: async () => {}, before: async () => {}, after: async () => {}, held: () => false };

export function setHooks(h) {
  hooks = { ...hooks, ...h };
}

// ── Log ──────────────────────────────────────────────────────────────────────

function logLine(s) {
  const el = $("log");
  el.hidden = false;
  el.textContent += s;
  el.scrollTop = el.scrollHeight;
}

const terminal = {
  clean: () => { $("log").textContent = ""; },
  writeLine: (d) => logLine(`${d}\n`),
  write: (d) => logLine(d),
};

function el(tag, cls, html) {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (html !== undefined) n.innerHTML = html;
  return n;
}

// ── Sources ──────────────────────────────────────────────────────────────────
//
// Everything downstream of step 2 consumes one shape, so a local build, a build
// from a remote manifest and a pile of files the user dropped are the same
// thing from here on. The one difference that matters is `chip`: a manifest
// declares it and a mismatch is a refusal, while a loose file does not and a
// mismatch becomes a question (§ 2.6).

function sourceFromManifest(manifest, id, resolve) {
  const b = manifest.builds.find((x) => x.id === id);
  if (!b) return null;
  return {
    label: b.label,
    chip: b.chip,
    useStub: b.useStub,
    flash: b.flash,
    parts: b.parts.map((p) => ({
      name: p.path.split("/").pop(),
      address: p.offset,
      size: p.size,
      url: resolve(p.path),
    })),
  };
}

function sourceFromCustom(c) {
  return {
    label: c.label,
    chip: c.chipIdx > 0 ? CHIPS[c.chipIdx - 1] : null,
    useStub: true,
    flash: FLASH_PRESETS[c.presetIdx].flash,
    parts: c.parts.map((p) => ({
      name: p.name,
      address: parseOffset(p.offsetText),
      size: p.data.length,
      data: p.data,
    })),
  };
}

function activeManifest() {
  if (state.tab === "local") {
    return { manifest: state.manifest, resolve: (path) => `${state.base}${path}` };
  }
  if (state.tab === "url" && state.remote) return state.remote;
  return null;
}

function source() {
  const am = activeManifest();
  if (am && state.buildId) return sourceFromManifest(am.manifest, state.buildId, am.resolve);
  if (state.tab !== "local" && state.custom) return sourceFromCustom(state.custom);
  return null;
}

function parseOffset(text) {
  const s = String(text ?? "").trim();
  if (s === "") return null;
  const n = /^0[xX][0-9a-fA-F]+$/.test(s) ? Number.parseInt(s, 16)
    : /^[0-9]+$/.test(s) ? Number.parseInt(s, 10)
      : NaN;
  return Number.isFinite(n) && n >= 0 ? n : NaN;
}

/** Everything wrong with the custom source, in the user's language. */
function customErrors() {
  const c = state.custom;
  if (!c || c.parts.length === 0) return [];
  const out = [];
  const placed = [];
  for (const p of c.parts) {
    const off = parseOffset(p.offsetText);
    if (off === null) { out.push(t("err.offsetRequired", p.name)); continue; }
    if (Number.isNaN(off)) { out.push(t("err.offsetInvalid", p.name, p.offsetText)); continue; }
    if (off % SECTOR !== 0) { out.push(t("err.offsetAlign", `0x${off.toString(16)}`)); continue; }
    placed.push({ name: p.name, from: off, to: off + p.data.length });
  }
  placed.sort((a, b) => a.from - b.from);
  for (let i = 1; i < placed.length; i++) {
    if (placed[i].from < placed[i - 1].to) out.push(t("err.overlap", placed[i - 1].name, placed[i].name));
  }
  return out;
}

/** A custom source is only writable once every offset it needs is sound. */
function ready() {
  const s = source();
  if (!s || s.parts.length === 0) return false;
  if (state.custom && !state.remote) return customErrors().length === 0;
  return true;
}

// ── Serial ports ─────────────────────────────────────────────────────────────

function describe(port) {
  const info = port.getInfo?.() ?? {};
  const key = `${hex4(info.usbVendorId)}:${hex4(info.usbProductId)}`;
  const hit = USB_IDS[key];
  const guess = hit
    ? { kind: hit.kind, what: t(hit.what) }
    : { kind: "unknown", what: t("device.serial", key) };
  return { key, vid: info.usbVendorId, pid: info.usbProductId, guess };
}

function trackPort(port) {
  if (state.ports.some((r) => r.port === port)) return null;
  const rec = { port, ...describe(port), chip: null, status: "unknown" };
  state.ports.push(rec);
  return rec;
}

async function refreshPorts() {
  for (const port of await navigator.serial.getPorts()) trackPort(port);
  render();
  // The board's own USB answers in well under a second, so it is identified
  // without being asked. A UART adapter in front of a co-processor that is not
  // in download mode cannot answer at all — that one waits for a click.
  for (const rec of state.ports) {
    if (rec.status === "unknown" && rec.guess.kind === "native" && !hooks.held(rec.port)) await probe(rec);
  }
}

/** Lists `port` among the devices (the one the page connected to). */
export function track(port) {
  trackPort(port);
  render();
}

/**
 * Connect far enough to read the chip magic, then hard-reset back out of
 * download mode so a board that was running the app goes on running it.
 */
async function probe(rec) {
  if (state.busy || rec.status === "probing") return;
  state.busy = true;
  rec.status = "probing";
  render();

  let transport = null;
  try {
    await hooks.before(rec.port);
    transport = new Transport(rec.port, false);
    const loader = makeLoader(ESPLoader, transport, ROM_BAUD, terminal);
    // esptool-js picks the reset strategy itself: UsbJtagSerialReset whenever
    // the PID is 0x1001, which is exactly this board's own USB and exactly the
    // sequence a hand-rolled DTR/RTS attempt gets wrong.
    await loader.detectChip();
    rec.chip = loader.chip.CHIP_NAME;
    rec.status = "known";
    await loader.after("hard_reset");
  } catch (e) {
    rec.status = "silent";
    rec.error = String(e.message ?? e);
    logLine(`\n${t("device.silentLog", rec.key, rec.error)}\n`);
  } finally {
    try { await transport?.disconnect(); } catch { /* never opened */ }
    state.busy = false;
    render();
    await hooks.after(rec.port);
  }
}

async function addPort() {
  try {
    const port = await navigator.serial.requestPort();
    const rec = trackPort(port);
    render();
    if (rec && rec.guess.kind === "native") await probe(rec);
  } catch {
    // The user closed Chrome's picker. Nothing to say.
  }
}

// ── Selection ────────────────────────────────────────────────────────────────

const safeKey = (rec) => rec.key.replace(/[^a-zA-Z0-9]/g, "_");

const board = () => state.manifest?.boards.find((b) => b.id === state.boardId) ?? null;

function compatible(rec) {
  const s = source();
  if (!s) return false;
  // A source with no declared chip cannot rule any device out; § 2.6 turns that
  // into a confirmation at write time instead.
  if (s.chip === null) return true;
  return rec.chip === null || rec.chip === s.chip;
}

function selectedPorts() {
  return state.selected.filter((r) => state.ports.includes(r) && compatible(r));
}

function isSelected(rec) {
  return state.selected.includes(rec);
}

function togglePort(rec) {
  if (state.busy) return;
  const idx = state.selected.indexOf(rec);
  if (idx >= 0) {
    state.selected.splice(idx, 1);
  } else {
    state.selected.push(rec);
  }
  render();
}

function selectTab(tab) {
  state.tab = tab;
  state.buildId = null;
  state.custom = null;
  state.remote = null;
  state.urlError = null;
  state.selected = [];
  render();
}

function selectBoard(id) {
  state.boardId = id;
  state.buildId = null;
  state.selected = [];
  try {
    if (id) localStorage.setItem("aether.board", id);
    else localStorage.removeItem("aether.board");
  } catch { /* private window */ }
  render();
}

function selectBuild(id) {
  state.buildId = id;
  state.custom = null;
  state.selected = state.selected.filter(compatible);
  render();
}

/**
 * Every board here is an ESP32-P4, so the application image cannot be told
 * apart by probing and step 1 is genuinely needed. The co-processor does not
 * settle it either: V2 and AIR both carry an ESP32-C5, so seeing a C5 narrows
 * the board to one of two and names neither, so this returns what it actually knows:
 *
 *   { kind: "one",  board }          exactly one board has that co-processor
 *   { kind: "many", boards, chip }   several do — say so, do not guess
 *   null                             the chip matches the chosen board, or
 *                                    no co-processor is on the bus at all
 *
 * Offering a "Switch to …" button in the `many` case would be picking one of
 * two at random and dressing it as a detection.
 */
function boardMismatch() {
  const boards = state.manifest?.boards ?? [];
  const picked = board();
  if (!picked) return null;

  // Only a co-processor identifies anything; the P4 says "ESP32-P4" on every
  // board in the list.
  const seen = state.ports.find((r) => r.chip && boards.some((b) => b.coproc === r.chip));
  if (!seen) return null;
  if (seen.chip === picked.coproc) return null;

  const candidates = boards.filter((b) => b.coproc === seen.chip && b.id !== picked.id);
  if (candidates.length === 0) return null;
  if (candidates.length === 1) return { kind: "one", board: candidates[0], chip: seen.chip };
  return { kind: "many", boards: candidates, chip: seen.chip };
}

// ── Step 2 ───────────────────────────────────────────────────────────────────

/** The primary source's name: the release and its version, or the local build. */
function primaryLabel() {
  if (state.mode !== "release") return t("tab.local");
  return state.release?.version ? t("tab.releaseVersion", state.release.version) : t("tab.release");
}

// The coproc README: the docs site's page next to the flasher, or the local
// server's copy.
const coprocDoc = () => (state.mode === "release" ? "../coproc/README.html" : "/doc/coproc");

// A URL needs the local server's proxy to get past CORS; from a static page it
// is fetched directly and works only where the host allows it.
const viaProxy = (url) => (state.mode === "local" ? `/fetch?url=${encodeURIComponent(url)}` : url);

function renderTabs() {
  const host = $("tabs");
  host.textContent = "";
  // The primary source is the tab; the other two are links beside it, there
  // for the person who came with a file of their own.
  const main = el("button", `tab${state.tab === "local" ? " on" : ""}`, primaryLabel());
  main.onclick = () => selectTab("local");
  host.appendChild(main);
  host.appendChild(el("span", "spacer"));
  host.appendChild(el("span", "others", t("tab.others")));
  for (const id of ["url", "files"]) {
    const b = el("button", `tab minor${state.tab === id ? " on" : ""}`, t(`tab.${id}`));
    b.onclick = () => selectTab(id);
    host.appendChild(b);
  }
  $("paneLocal").hidden = state.tab !== "local";
  $("paneUrl").hidden = state.tab !== "url";
  $("paneFiles").hidden = state.tab !== "files";
}

function imageCard(im, label) {
  const app = im.parts[im.parts.length - 1];
  const card = el("button", `card${state.buildId === im.id ? " sel" : ""}`);
  card.innerHTML =
    `<div class="top"><span class="name">${label}</span>` +
    `<span class="chip">${im.chip}</span></div>` +
    (im.role
      ? `<div class="sub">${t(im.role === "app" ? "image.app.sub" : "image.coproc.sub")}</div>`
      : "") +
    `<div class="meta">${app.path.split("/").pop()} · ${kb(app.size)} · ` +
    `${t("image.parts", im.parts.length)}<br>` +
    `flash ${im.flash.size} ${im.flash.mode} ${im.flash.freq}</div>` +
    (im.connection === "uart"
      ? `<div class="warn">${t("image.uartWarn")} ` +
        `<a href="${coprocDoc()}" target="_blank" rel="noreferrer">${t("image.how")}</a></div>`
      : "");
  card.onclick = () => selectBuild(im.id);
  return card;
}

function renderLocalPane() {
  const b = board();
  const host = $("imageCards");
  host.textContent = "";
  if (!b) return;
  for (const id of b.builds) {
    const im = state.manifest.builds.find((x) => x.id === id);
    if (!im) continue;
    const option = el("div", "image-option");
    option.appendChild(imageCard(im, im.label));
    // The card copy is the application image alone, for both roles. A system
    // image carries its co-processor, so it is the combined update; the
    // co-processor's own image is the "co-processor only" one. The device
    // identifies either by its header (Updates app), so the name is only for
    // the person. `ota` is absent from manifests collected before it existed.
    const otaPath = im.ota?.path;
    if (otaPath && im.parts.some((part) => part.path === otaPath)) {
      const ota = el("div", "ota");
      const download = el("a", "btn ghost");
      download.textContent = t(im.role === "app" ? "image.otaDownload.app" : "image.otaDownload.coproc");
      download.href = `${state.base}${otaPath}`;
      download.download = im.ota.filename ?? otaPath.split("/").pop();
      ota.appendChild(download);
      const instructions = el("p", "sub");
      instructions.textContent = t("image.otaInstructions");
      ota.appendChild(instructions);
      option.appendChild(ota);
    }
    host.appendChild(option);
  }
}

/** A remote manifest brings its own grouping, so ours is not imposed on it. */
function renderRemote(host) {
  const { manifest } = state.remote;
  const labelOf = (im) => {
    const bd = manifest.boards?.find((x) => x.id === im.board);
    return bd ? `${im.label} · ${bd.label}` : im.label;
  };
  const head = el("div", "picked");
  head.style.marginTop = "14px";
  const when = manifest.generatedAt ? new Date(manifest.generatedAt).toLocaleDateString(LANG) : "";
  head.innerHTML =
    `<span class="tick">●</span><b>${state.remote.name}</b>` +
    `<span class="dim">${t("remote.summary", manifest.builds.length, [when, manifest.git].filter(Boolean).join(" · "))}</span>`;
  host.appendChild(head);

  // Walk the manifest's own boards, because that list carries its ordering
  // (ours puts the application before the co-processor). Anything the boards
  // do not mention still gets a card.
  const order = [];
  for (const bd of manifest.boards ?? []) for (const id of bd.builds ?? []) order.push(id);
  const listed = new Set(order);
  const ids = [...order, ...manifest.builds.map((b) => b.id).filter((id) => !listed.has(id))];

  const cards = el("div", "cards");
  cards.style.marginTop = "12px";
  for (const id of ids) {
    const im = manifest.builds.find((x) => x.id === id);
    if (im) cards.appendChild(imageCard(im, labelOf(im)));
  }
  host.appendChild(cards);
}

function renderCustom(host) {
  const c = state.custom;

  const rows = el("div", "frows");
  c.parts.forEach((p, i) => {
    const row = el("div", "fr");
    row.innerHTML =
      `<span class="nm">${p.name}</span><span class="sz">${kb(p.data.length)}</span>` +
      `<span class="lbl">${t("files.offset")}</span>`;
    const off = el("input", "off");
    off.type = "text";
    off.value = p.offsetText;
    off.spellcheck = false;
    const mark = () => {
      const n = parseOffset(p.offsetText);
      off.classList.toggle("bad", n === null || Number.isNaN(n) || n % SECTOR !== 0);
    };
    mark();
    // Re-mark on every keystroke: waiting for blur leaves a corrected offset
    // looking wrong.
    off.oninput = () => { p.offsetText = off.value; mark(); renderErrors(); renderFlash(); };
    row.appendChild(off);
    const x = el("button", "x", "✕");
    x.title = t("files.remove");
    x.onclick = () => {
      c.parts.splice(i, 1);
      if (c.parts.length === 0) state.custom = null;
      render();
    };
    row.appendChild(x);
    rows.appendChild(row);
  });
  host.appendChild(rows);

  const errs = el("div", "errs");
  errs.id = "customErrors";
  host.appendChild(errs);

  const meta = el("div", "meta2");
  const chipSel = el("select", "s");
  chipSel.append(new Option(t("custom.chip.detect"), "0"), ...CHIPS.map((n, i) => new Option(n, String(i + 1))));
  chipSel.value = String(c.chipIdx);
  chipSel.onchange = () => { c.chipIdx = Number(chipSel.value); state.selected = []; render(); };
  const chipLbl = el("label", null, `${t("custom.chip")} `);
  chipLbl.appendChild(chipSel);

  const flashSel = el("select", "s");
  flashSel.append(...FLASH_PRESETS.map((p, i) => new Option(p.label ?? t("custom.flash.keep"), String(i))));
  flashSel.value = String(c.presetIdx);
  flashSel.onchange = () => { c.presetIdx = Number(flashSel.value); render(); };
  const flashLbl = el("label", null, `${t("custom.flash")} `);
  flashLbl.appendChild(flashSel);

  meta.append(chipLbl, flashLbl);
  host.appendChild(meta);

  if (c.chipIdx === 0) host.appendChild(el("div", "warnbox", t("custom.unknownWarn")));

  renderErrors();
}

function renderErrors() {
  const host = $("customErrors");
  if (!host) return;
  host.textContent = "";
  for (const e of customErrors()) host.appendChild(el("div", null, `<span>✕</span><span>${e}</span>`));
}

function renderUrlPane() {
  const host = $("urlOut");
  host.textContent = "";
  if (state.urlError) {
    host.appendChild(el("div", "errs", `<div><span>✕</span><span>${t("url.failed", state.urlError)}</span></div>`));
  }
  if (state.remote) renderRemote(host);
  else if (state.custom) renderCustom(host);
}

function renderFilesPane() {
  $("drop").innerHTML = t("files.drop", `<a id="pickFiles">${t("files.choose")}</a>`);
  $("pickFiles").onclick = () => $("fileInput").click();
  const host = $("filesOut");
  host.textContent = "";
  if (state.custom) renderCustom(host);
}

// ── Loading URLs and files ───────────────────────────────────────────────────

function addFiles(entries) {
  // partition-table.bin is 0x8000 in all four of our builds. The bootloader is
  // NOT guessable — 0x0 on the C6, 0x2000 on the P4 and the C5 — so nothing
  // else is prefilled.
  const prefill = (name) => (/partition[-_]?table/i.test(name) ? "0x8000" : "");
  state.custom ??= { label: t("custom.files"), chipIdx: 0, presetIdx: 0, parts: [] };
  for (const { name, data } of entries) {
    state.custom.parts.push({ name, data, offsetText: prefill(name) });
  }
  state.buildId = null;
  state.remote = null;
  render();
}

async function loadUrl() {
  const raw = $("urlInput").value.trim();
  if (!raw || state.busy) return;

  state.busy = true;
  $("urlLoad").textContent = t("url.loading");
  $("urlOut").textContent = "";
  state.urlError = null;
  state.remote = null;
  state.custom = null;
  state.buildId = null;
  render();

  try {
    let r;
    try {
      r = await fetch(viaProxy(raw), { cache: "no-store" });
    } catch (e) {
      // From a static page a refused cross-origin fetch is a TypeError.
      throw new Error(state.mode === "local" ? String(e.message ?? e) : t("url.cors"));
    }
    const buf = await r.arrayBuffer();
    if (!r.ok) throw new Error(new TextDecoder().decode(buf) || String(r.status));
    if (buf.byteLength === 0) throw new Error(t("url.empty"));

    const bytes = new Uint8Array(buf);
    // 0xE9 is the ESP image magic; anything starting with it is firmware, not
    // a manifest, and must not be run through JSON.parse.
    let manifest = null;
    if (bytes[0] !== 0xe9) {
      try {
        const j = JSON.parse(new TextDecoder().decode(bytes));
        if (Array.isArray(j?.builds)) manifest = j;
      } catch { /* not JSON: it is an image */ }
    }

    if (manifest) {
      const base = new URL(".", raw).href;
      state.remote = {
        manifest,
        name: new URL(raw).pathname.split("/").filter(Boolean).slice(-2).join("/"),
        // Its parts hit the same CORS wall the manifest did, so they are
        // resolved against the manifest URL and go the same way it went. The
        // stored `path` is left alone, because it is what the cards display.
        resolve: (path) => viaProxy(new URL(path, base).href),
      };
    } else {
      const name = decodeURIComponent(new URL(raw).pathname.split("/").pop() || "firmware.bin");
      state.custom = { label: name, chipIdx: 0, presetIdx: 0, parts: [] };
      addFiles([{ name, data: bytes }]);
      return;
    }
  } catch (e) {
    state.urlError = String(e.message ?? e);
  } finally {
    state.busy = false;
    $("urlLoad").textContent = t("url.load");
    render();
  }
}

// ── Render ───────────────────────────────────────────────────────────────────

function renderBoards() {
  // The board selector belongs to the local images. A remote manifest brings
  // its own grouping and a loose file has none.
  $("secBoard").hidden = state.tab !== "local";
  const picked = board();
  $("boardCards").hidden = !!picked;
  $("boardPicked").hidden = !picked;
  $("changeBoard").hidden = !picked;

  if (picked) {
    $("boardPicked").innerHTML =
      `<span class="tick">●</span><b>${picked.label}</b>` +
      `<span class="dim">${t("board.coproc", picked.coproc)}</span>`;
    return;
  }
  const host = $("boardCards");
  host.textContent = "";
  for (const b of state.manifest.boards) {
    const card = el("button", "card");
    card.innerHTML =
      `<div class="top"><span class="name">${b.label}</span></div>` +
      `<div class="sub">${t("board.coproc", b.coproc).replace(/^—\s*/, "")}</div>`;
    card.onclick = () => selectBoard(b.id);
    host.appendChild(card);
  }
}

function renderImages() {
  $("secImage").hidden = state.tab === "local" && !board();
  renderTabs();
  if (state.tab === "local") renderLocalPane();
  else if (state.tab === "url") renderUrlPane();
  else renderFilesPane();
}

function renderPorts() {
  const s = source();
  $("secPorts").hidden = !s;
  if (!s) return;

  const hint = $("boardHint");
  hint.textContent = "";
  const other = state.tab === "local" ? boardMismatch() : null;
  if (other) {
    const banner = el("div", "banner info");
    if (other.kind === "one") {
      banner.innerHTML =
        `<span class="i">▲</span><span>${t("mismatch.text", board().label, other.chip, other.board.label)}</span>`;
      const go = el("button", "btn ghost", t("mismatch.switch", other.board.label));
      go.onclick = () => selectBoard(other.board.id);
      banner.appendChild(go);
    } else {
      // Two boards share this co-processor, so name both and let the person
      // choose. No button: there is nothing to switch TO that is not a guess.
      const names = other.boards.map((b) => b.label).join(" / ");
      banner.innerHTML =
        `<span class="i">▲</span><span>${t("mismatch.ambiguous", board().label, other.chip, names)}</span>`;
    }
    hint.appendChild(banner);
  }

  const host = $("portList");
  host.textContent = "";
  if (state.ports.length === 0) host.appendChild(el("div", "empty", t("device.empty")));

  const compatPorts = state.ports.filter(compatible);
  const selectAllBtn = $("selectAllPorts");
  if (selectAllBtn) {
    if (compatPorts.length >= 2) {
      selectAllBtn.hidden = false;
      const allSelected = compatPorts.length > 0 && compatPorts.every((r) => isSelected(r));
      selectAllBtn.textContent = t(allSelected ? "action.deselectAll" : "action.selectAll");
      selectAllBtn.onclick = () => {
        if (state.busy) return;
        if (allSelected) {
          state.selected = state.selected.filter((r) => !compatPorts.includes(r));
        } else {
          for (const r of compatPorts) {
            if (!state.selected.includes(r)) state.selected.push(r);
          }
        }
        render();
      };
    } else {
      selectAllBtn.hidden = true;
    }
  }

  for (const rec of state.ports) {
    const ok = compatible(rec);
    const sel = isSelected(rec);
    const row = el("div", `p${sel ? " sel" : ""}${ok ? "" : " bad"}`);
    const title = rec.chip ?? rec.guess.what;
    const gloss = rec.chip
      ? `${rec.guess.what}${ok ? "" : ` · ${t("device.notThisImage")}`}`
      : t(rec.guess.kind === "adapter" ? "device.guess.coproc" : "device.guess.unknown");

    const chkHtml = ok
      ? `<input type="checkbox" class="p-chk"${sel ? " checked" : ""}${state.busy ? " disabled" : ""}>`
      : `<input type="checkbox" class="p-chk" disabled>`;

    row.innerHTML =
      chkHtml +
      `<span class="dot"></span><span class="id">${rec.key}</span>` +
      `<span class="what"><b>${title}</b><span class="g">${gloss}</span></span>`;

    if (rec.status === "probing") row.appendChild(el("span", "st run", t("device.st.probing")));
    else if (rec.status === "known")
      row.appendChild(el("span", `st ${ok ? "ok" : "bad"}`, t(ok ? "device.st.known" : "device.st.incompatible")));
    else if (rec.status === "silent") {
      const retry = el("button", "btn-sm", t("device.btn.retry"));
      retry.onclick = (e) => { e.stopPropagation(); probe(rec); };
      row.appendChild(el("span", "st bad", t("device.st.silent")));
      row.appendChild(retry);
    } else {
      const btn = el("button", "btn-sm", t("device.btn.identify"));
      btn.onclick = (e) => { e.stopPropagation(); probe(rec); };
      row.appendChild(btn);
    }

    if (ok) {
      row.onclick = () => togglePort(rec);
      const chk = row.querySelector(".p-chk");
      if (chk) {
        chk.onclick = (e) => {
          e.stopPropagation();
          togglePort(rec);
        };
      }
    }
    host.appendChild(row);
  }

  const add = el("button", "add", t("device.add"));
  add.onclick = addPort;
  host.appendChild(add);

  $("probeAll").disabled = state.busy || state.ports.every((r) => r.status !== "unknown");
}

function renderOptions() {
  const s = source();
  $("secOptions").hidden = !s;
  if (!s) return;

  const sel = selectedPorts();
  const isMulti = sel.length > 1;

  $("singleOptions").hidden = isMulti;
  $("multiOptions").hidden = !isMulti;

  const canErase = s.useStub;

  if (!isMulti) {
    $("eraseAll").disabled = !canErase || state.busy;
    if (!canErase) $("eraseAll").checked = false;
    $("eraseLabel").classList.toggle("off", !canErase);
    $("optHint").textContent = canErase ? "" : t("opt.noStubErase");
  } else {
    const masterChk = $("eraseAllMaster");
    masterChk.disabled = !canErase || state.busy;
    $("eraseAllMasterLabel").classList.toggle("off", !canErase);
    $("multiOptHint").textContent = canErase ? "" : t("opt.noStubErase");

    const allErased = sel.length > 0 && sel.every((r) => r._erase);
    masterChk.checked = canErase && allErased;
    masterChk.onchange = (e) => {
      const chk = e.target.checked;
      for (const r of sel) r._erase = chk;
      renderOptions();
    };

    const grid = $("multiOptionsGrid");
    grid.textContent = "";
    for (const rec of sel) {
      const col = el("div", "card dev-col");
      col.innerHTML =
        `<div class="top"><span class="name">${rec.chip ?? rec.guess.what}</span>` +
        `<span class="chip">${rec.key}</span></div>` +
        `<div class="dev-opts"><label class="opt${canErase ? "" : " off"}">` +
        `<input type="checkbox" class="dev-erase" ${canErase && rec._erase ? "checked" : ""} ${canErase && !state.busy ? "" : "disabled"}>` +
        `<span>${t("opt.erase")}</span></label>` +
        `<span class="hint">${canErase ? "" : t("opt.noStubErase")}</span></div>`;

      const chk = col.querySelector(".dev-erase");
      if (chk && canErase) {
        chk.onchange = (e) => {
          rec._erase = e.target.checked;
          renderOptions();
        };
      }
      grid.appendChild(col);
    }
  }
}

function updateDevCardHeader(rec) {
  const sk = safeKey(rec);
  const card = $(`dev-card-${sk}`);
  const stBadge = $(`st-${sk}`);
  if (card) {
    card.className = `dev-card${rec._flashing ? " running" : ""}${rec._flashDone ? " done" : ""}${rec._flashErr ? " error" : ""}`;
  }
  if (stBadge) {
    const code = rec._statusCode ?? "todo";
    stBadge.className = `st-badge ${code}`;
    stBadge.textContent = rec._statusText ?? t("device.st.ready");
  }
}

function renderFlash() {
  const s = source();
  $("secFlash").hidden = !s;
  if (!s) return;

  const sel = selectedPorts();
  const isMulti = sel.length > 1;

  $("singleFlash").hidden = isMulti;
  $("multiFlash").hidden = !isMulti;

  if (!isMulti) {
    const rec = sel[0] ?? null;
    const ok = !!rec && !state.busy && ready();
    $("flashBtn").disabled = !ok;
    $("backupBtn").hidden = s.chip !== "ESP32-P4" || !s.useStub;
    $("backupBtn").disabled = !rec || state.busy;
    $("backupBtn").title = t("backup.hint");
    $("flashHint").textContent = state.busy
      ? t("flash.busy")
      : rec
        ? t("flash.ready", s.label, rec.chip ?? rec.guess.what)
        : t("flash.pick");
  } else {
    const ok = sel.length > 0 && !state.busy && ready();
    const btn = $("multiFlashBtn");
    btn.disabled = !ok;
    btn.textContent = t("flash.btnMulti", sel.length);
    $("multiFlashHint").textContent = state.busy
      ? t("flash.busy")
      : t("flash.readyMulti", s.label, sel.length);

    const grid = $("multiFlashGrid");
    const desiredKeys = new Set(sel.map((r) => safeKey(r)));
    for (const child of [...grid.children]) {
      const k = child.getAttribute("data-key");
      if (!desiredKeys.has(k)) child.remove();
    }
    for (const rec of sel) {
      const sk = safeKey(rec);
      let card = $(`dev-card-${sk}`);
      if (!card) {
        card = el("div", "dev-card");
        card.id = `dev-card-${sk}`;
        card.setAttribute("data-key", sk);
        card.innerHTML =
          `<div class="dev-header">` +
          `  <div class="dev-title"><b>${rec.chip ?? rec.guess.what}</b> <span>${rec.key}</span></div>` +
          `  <span class="st-badge" id="st-${sk}">${t("device.st.ready")}</span>` +
          `</div>` +
          `<div class="prog" id="prog-${sk}" hidden>` +
          `  <div class="lbl"><span id="progLabel-${sk}"></span><span id="progPct-${sk}"></span></div>` +
          `  <div class="bar"><i id="progBar-${sk}" style="width:0%"></i></div>` +
          `  <div class="parts" id="progParts-${sk}"></div>` +
          `</div>` +
          `<pre class="log col-log" id="log-${sk}" hidden></pre>`;
        grid.appendChild(card);
      }
      updateDevCardHeader(rec);
    }
  }
}

/** Number the steps that are actually on screen, so none appears to be missing. */
function renumberSteps() {
  let n = 0;
  for (const sec of document.querySelectorAll("#flow > section")) {
    if (sec.hidden) continue;
    const dot = sec.querySelector(".step .n");
    if (dot) dot.textContent = String(++n);
  }
}

function render() {
  renderBoards();
  renderImages();
  renderPorts();
  renderOptions();
  renderFlash();
  renumberSteps();
}

// ── Writing ──────────────────────────────────────────────────────────────────

function banner(cls, html) {
  $("flashBanner").textContent = "";
  $("flashBanner").appendChild(el("div", `banner ${cls}`, html));
}

function askConfirm(bodyHtml) {
  return new Promise((resolve) => {
    const box = el("div", "confirm", `<h3>${t("confirm.title")}</h3><p>${bodyHtml}</p>`);
    const acts = el("div", "acts");
    const go = el("button", "btn", t("confirm.go"));
    const no = el("button", "btn ghost", t("confirm.cancel"));
    go.onclick = () => { box.remove(); resolve(true); };
    no.onclick = () => { box.remove(); resolve(false); };
    acts.append(go, no);
    box.appendChild(acts);
    $("flashBanner").textContent = "";
    $("flashBanner").appendChild(box);
  });
}

async function loadParts(s) {
  return Promise.all(
    s.parts.map(async (p) => {
      if (p.data) return { name: p.name, address: p.address, data: p.data };
      const r = await fetch(p.url, { cache: "no-store" });
      if (!r.ok) throw new Error(t("flash.fetchFail", p.name, r.status));
      return { name: p.name, address: p.address, data: new Uint8Array(await r.arrayBuffer()) };
    }),
  );
}

function renderProgress(files, index, written, total) {
  $("progress").hidden = false;
  const f = files[index];
  $("progLabel").innerHTML = `<b>${f.name}</b> → 0x${f.address.toString(16)}`;
  $("progPct").textContent = `${Math.round((100 * written) / total)} % · ${kb(written)} / ${kb(total)}`;
  $("progBar").style.width = `${(100 * written) / total}%`;

  $("progParts").textContent = "";
  files.forEach((x, i) => {
    const st =
      i < index
        ? ["done", t("prog.done")]
        : i > index
          ? ["todo", t("prog.todo")]
          : ["run", `${Math.round((100 * written) / total)} %`];
    const row = el("div");
    row.innerHTML =
      `<span class="o">0x${x.address.toString(16)}</span>` +
      `<span class="f">${x.name}</span><span class="s ${st[0]}">${st[1]}</span>`;
    $("progParts").appendChild(row);
  });
}

function multiBanner(cls, html) {
  $("multiFlashBanner").textContent = "";
  $("multiFlashBanner").appendChild(el("div", `banner ${cls}`, html));
}

function renderDevProgress(rec, files, index, written, total) {
  const sk = safeKey(rec);
  const progEl = $(`prog-${sk}`);
  if (!progEl) return;
  progEl.hidden = false;
  const f = files[index];
  const lbl = $(`progLabel-${sk}`);
  const pct = $(`progPct-${sk}`);
  const bar = $(`progBar-${sk}`);
  const parts = $(`progParts-${sk}`);
  if (lbl) lbl.innerHTML = `<b>${f.name}</b> → 0x${f.address.toString(16)}`;
  if (pct) pct.textContent = `${Math.round((100 * written) / total)} % · ${kb(written)} / ${kb(total)}`;
  if (bar) bar.style.width = `${(100 * written) / total}%`;

  if (parts) {
    parts.textContent = "";
    files.forEach((x, i) => {
      const st =
        i < index
          ? ["done", t("prog.done")]
          : i > index
            ? ["todo", t("prog.todo")]
            : ["run", `${Math.round((100 * written) / total)} %`];
      const row = el("div");
      row.innerHTML =
        `<span class="o">0x${x.address.toString(16)}</span>` +
        `<span class="f">${x.name}</span><span class="s ${st[0]}">${st[1]}</span>`;
      parts.appendChild(row);
    });
  }
}

async function backup() {
  const rec = selectedPorts()[0];
  const s = source();
  if (!rec || selectedPorts().length !== 1 || state.busy || s?.chip !== "ESP32-P4" || !s.useStub) return;
  state.busy = true;
  terminal.clean();
  render();
  let lastError;
  try {
    await hooks.before(rec.port);
    for (const baudrate of transferRates(rec.port, s.chip, true)) {
      let session;
      try {
        banner("info", t("flash.connecting"));
        session = await connectSession({ Loader: ESPLoader, Transport, port: rec.port,
          chip: s.chip, useStub: true, terminal, rates: [baudrate] });
        const { loader } = session;
        if (loader.chip.CHIP_NAME !== s.chip) throw new Error(t("flash.guardFail", s.chip, loader.chip.CHIP_NAME));
        const sizeName = await loader.detectFlashSize();
        const size = loader.flashSizeBytes(sizeName);
        if (!Number.isSafeInteger(size) || size <= 0 || size > 32 * 1024 * 1024) throw new Error("Unsupported flash size.");
        banner("info", t("backup.reading"));
        $("progress").hidden = false;
        $("progParts").textContent = "";
        $("progLabel").textContent = t("backup.reading");
        let lastPaint = 0;
        const started = performance.now();
        const data = await readVerified(loader, 0, size, md5, (received, total) => {
          const now = performance.now();
          if (received !== total && now - lastPaint < 100) return;
          lastPaint = now;
          $("progPct").textContent = `${Math.round(100 * received / total)} % · ${kb(received)} / ${kb(total)}`;
          $("progBar").style.width = `${100 * received / total}%`;
        });
        logLine(`Read ${data.length} bytes in ${((performance.now() - started) / 1000).toFixed(2)} s; MD5 ${md5(data)} verified.\n`);
        // Release and reset before offering the verified backup for download.
        await closeSession(session);
        session = null;
        const url = URL.createObjectURL(new Blob([data], { type: "application/octet-stream" }));
        const link = document.createElement("a");
        link.href = url;
        link.download = `aether-p4-backup-${Date.now()}.bin`;
        document.body.appendChild(link);
        link.click();
        link.remove();
        setTimeout(() => URL.revokeObjectURL(url), 60000);
        banner("ok", t("backup.done"));
        return;
      } catch (error) {
        lastError = error;
        logLine(`Read at ${baudrate} failed: ${error.message ?? error}\n`);
      } finally {
        if (session) await closeSession(session);
      }
    }
    throw lastError;
  } catch (error) {
    logLine(`${error.message ?? error}\n`);
    banner("err", t("backup.failed"));
  } finally {
    state.busy = false;
    render();
    await hooks.after(rec.port);
  }
}

async function flash() {
  const s = source();
  const sel = selectedPorts();
  if (!s || sel.length === 0 || state.busy || !ready()) return;

  const isMulti = sel.length > 1;

  if (!isMulti) {
    const rec = sel[0];
    state.busy = true;
    terminal.clean(); // the log is this run's, not the session's probes
    banner("info", t("flash.connecting"));
    render();

    let session = null;
    try {
      const files = await loadParts(s);

      await hooks.warn(rec.port);
      await hooks.before(rec.port);
      session = await connectSession({ Loader: ESPLoader, Transport, port: rec.port,
        chip: s.chip, useStub: s.useStub, terminal });
      const { loader } = session;

      rec.chip = loader.chip.CHIP_NAME;
      rec.status = "known";

      if (s.chip !== null) {
        // A declared chip that does not match is a refusal. It is what stops a C6
        // image going into a P4, and it costs nothing to keep.
        if (rec.chip !== s.chip) throw new Error(t("flash.guardFail", s.chip, rec.chip));
        logLine(`\n${t("flash.guardOk", s.chip, rec.chip)}\n`);
      } else {
        // Nothing declared one, so there is nothing to check against. Ask.
        const mac = await loader.chip.readMac(loader);
        const what = files.map((f) => `<code>${f.name}</code> → <code>0x${f.address.toString(16)}</code>`).join(", ");
        if (!(await askConfirm(t("confirm.body", rec.chip, mac, what)))) {
          banner("info", t("flash.cancelled"));
          return;
        }
      }

      banner("info", t("flash.writing"));
      await loader.writeFlash({
        fileArray: files.map(({ address, data }) => ({ address, data })),
        flashSize: s.flash.size,
        flashMode: s.flash.mode,
        flashFreq: s.flash.freq,
        eraseAll: $("eraseAll").checked,
        compress: true,
        calculateMD5Hash: md5,
        reportProgress: (i, written, total) => renderProgress(files, i, written, total),
      });

      await loader.after("hard_reset");
      session.resetDone = true;
      banner("ok", t("flash.done"));
    } catch (e) {
      const msg = String(e.message ?? e);
      logLine(`\n${msg}\n`);
      banner("err", `<span class="i">✕</span><span>${msg}</span>`);
    } finally {
      try { if (session) await closeSession(session, !session.resetDone); } catch (e) { logLine(`Cleanup: ${e.message}\n`); }
      state.busy = false;
      render();
      await hooks.after(rec.port);
    }
  } else {
    state.busy = true;
    multiBanner("info", t("flash.writing"));

    for (const rec of sel) {
      rec._flashing = true;
      rec._flashDone = false;
      rec._flashErr = null;
      rec._statusText = t("flash.connecting");
      rec._statusCode = "run";
      const sk = safeKey(rec);
      const logEl = $(`log-${sk}`);
      if (logEl) {
        logEl.hidden = false;
        logEl.textContent = "";
      }
      const progEl = $(`prog-${sk}`);
      if (progEl) progEl.hidden = false;
    }
    render();

    try {
      const files = await loadParts(s);

      const tasks = sel.map(async (rec) => {
        const sk = safeKey(rec);
        const logEl = $(`log-${sk}`);
        const devTerminal = {
          clean: () => { if (logEl) logEl.textContent = ""; },
          writeLine: (d) => {
            if (logEl) {
              logEl.textContent += `${d}\n`;
              logEl.scrollTop = logEl.scrollHeight;
            }
          },
          write: (d) => {
            if (logEl) {
              logEl.textContent += d;
              logEl.scrollTop = logEl.scrollHeight;
            }
          },
        };

        let session = null;
        try {
          await hooks.warn(rec.port);
          await hooks.before(rec.port);
          session = await connectSession({ Loader: ESPLoader, Transport, port: rec.port,
            chip: s.chip, useStub: s.useStub, terminal: devTerminal });
          const { loader } = session;

          rec.chip = loader.chip.CHIP_NAME;
          rec.status = "known";

          if (s.chip !== null) {
            if (rec.chip !== s.chip) throw new Error(t("flash.guardFail", s.chip, rec.chip));
            devTerminal.writeLine(`\n${t("flash.guardOk", s.chip, rec.chip)}\n`);
          }

          rec._statusText = t("flash.writing");
          rec._statusCode = "run";
          updateDevCardHeader(rec);

          const shouldErase = s.useStub && !!rec._erase;
          await loader.writeFlash({
            fileArray: files.map(({ address, data }) => ({ address, data })),
            flashSize: s.flash.size,
            flashMode: s.flash.mode,
            flashFreq: s.flash.freq,
            eraseAll: shouldErase,
            compress: true,
            calculateMD5Hash: md5,
            reportProgress: (i, written, total) => renderDevProgress(rec, files, i, written, total),
          });

          await loader.after("hard_reset");
          session.resetDone = true;
          rec._flashing = false;
          rec._flashDone = true;
          rec._statusText = t("device.st.done");
          rec._statusCode = "ok";
          updateDevCardHeader(rec);
        } catch (err) {
          const msg = String(err.message ?? err);
          devTerminal.writeLine(`\n${msg}\n`);
          rec._flashing = false;
          rec._flashErr = msg;
          rec._statusText = t("device.st.error");
          rec._statusCode = "bad";
          updateDevCardHeader(rec);
          throw err;
        } finally {
          try { if (session) await closeSession(session, !session.resetDone); } catch (e) { logLine(`Cleanup: ${e.message}\n`); }
          await hooks.after(rec.port);
        }
      });

      const results = await Promise.allSettled(tasks);
      const succCount = results.filter((r) => r.status === "fulfilled").length;
      const failCount = results.filter((r) => r.status === "rejected").length;

      if (failCount === 0) {
        multiBanner("ok", t("flash.doneMulti", sel.length));
      } else if (succCount > 0) {
        multiBanner("err", `<span class="i">▲</span><span>${t("flash.donePartial", succCount, failCount)}</span>`);
      } else {
        multiBanner("err", `<span class="i">✕</span><span>${t("flash.failedMulti")}</span>`);
      }
    } catch (e) {
      const msg = String(e.message ?? e);
      multiBanner("err", `<span class="i">✕</span><span>${msg}</span>`);
    } finally {
      state.busy = false;
      render();
    }
  }
}

/** Whether a probe, write or backup holds a port. */
export const isBusy = () => state.busy;

// ── For the System tab (../system.js) ────────────────────────────────────────

/** The application build `boardId` takes from the primary source. */
function appBuild(boardId) {
  const b = state.manifest?.boards.find((x) => x.id === boardId);
  return b?.builds.map((id) => state.manifest.builds.find((x) => x.id === id)).find((x) => x?.role === "app") ?? null;
}

/**
 * What the primary source offers: {mode, boards: [{id, label}], latest(id)}
 * with latest() giving {version, date} for a board, or null when nothing is
 * published (or built) here.
 */
export function offer() {
  if (!state.manifest) return null;
  return {
    mode: state.mode,
    boards: state.manifest.boards.filter((b) => appBuild(b.id)).map((b) => ({ id: b.id, label: b.label })),
    latest(boardId) {
      const build = appBuild(boardId);
      if (!build) return null;
      const version = state.mode === "release"
        ? state.release?.systems?.[build.board]?.version ?? state.release?.version
        : build.version;
      return { version: version ?? null, date: state.manifest.generatedAt };
    },
  };
}

/** The newest Aether's application image for `boardId`, for a device that
 * installs it by itself. Throws when there is none. */
export async function systemImage(boardId) {
  const build = appBuild(boardId);
  if (!build) throw new Error(t("flash.noBuild"));
  const s = sourceFromManifest(state.manifest, build.id, (path) => `${state.base}${path}`);
  const app = s.parts.filter((p) => p.address === APP_OFFSET);
  if (app.length !== 1) throw new Error(t("flash.noBuild"));
  return (await loadParts({ parts: app }))[0].data;
}

/**
 * Writes the newest Aether for `boardId` (its application image, which
 * carries the co-processor's) onto `port`, keeping everything else in flash
 * (settings) and on the card. Throws on failure; onProgress(fraction).
 */
export async function installOn(port, boardId, onProgress) {
  const build = appBuild(boardId);
  if (!build || state.busy) throw new Error(t("flash.noBuild"));
  const s = sourceFromManifest(state.manifest, build.id, (path) => `${state.base}${path}`);
  state.busy = true;
  terminal.clean();
  render();
  let session = null;
  try {
    const files = await loadParts(s);
    const sizes = files.map((f) => f.data.length);
    const all = sizes.reduce((a, b) => a + b, 0);
    await hooks.warn(port);
    await hooks.before(port);
    session = await connectSession({ Loader: ESPLoader, Transport, port, chip: s.chip, useStub: s.useStub, terminal });
    const { loader } = session;
    if (loader.chip.CHIP_NAME !== s.chip) throw new Error(t("flash.guardFail", s.chip, loader.chip.CHIP_NAME));
    await loader.writeFlash({
      fileArray: files.map(({ address, data }) => ({ address, data })),
      flashSize: s.flash.size,
      flashMode: s.flash.mode,
      flashFreq: s.flash.freq,
      eraseAll: false,
      compress: true,
      calculateMD5Hash: md5,
      reportProgress: (i, written, total) => {
        const before = sizes.slice(0, i).reduce((a, b) => a + b, 0);
        onProgress?.((before + (written / total) * sizes[i]) / all);
      },
    });
    await loader.after("hard_reset");
    session.resetDone = true;
  } catch (e) {
    logLine(`\n${e.message ?? e}\n`);
    throw e;
  } finally {
    try { if (session) await closeSession(session, !session.resetDone); } catch (e) { logLine(`Cleanup: ${e.message}\n`); }
    state.busy = false;
    render();
    await hooks.after(port);
  }
}

// ── Boot ─────────────────────────────────────────────────────────────────────

async function main() {
  applyStatic($("flasherView"));

  const serialOk = "serial" in navigator;
  if (!serialOk) {
    $("unsupported").hidden = false;
    $("distBadge").hidden = true;
    return;
  }

  let manifest = null;
  for (const o of ORIGINS) {
    try {
      const r = await fetch(`${o.base}manifest.json`, { cache: "no-store" });
      if (!r.ok) continue;
      manifest = await r.json();
      state.mode = o.mode;
      state.base = o.base;
      break;
    } catch { /* not this one */ }
  }
  const served = ["localhost", "127.0.0.1", "[::1]"].includes(location.hostname);
  if (!manifest) {
    // On the docs site nothing has been released yet; locally, nothing built.
    $(served ? "noDist" : "noRelease").hidden = false;
    $("distBadge").textContent = t(served ? "badge.noDist" : "badge.noRelease");
    return;
  }
  if (state.mode === "release") {
    try {
      const r = await fetch(`${state.base}update.json`, { cache: "no-store" });
      if (r.ok) state.release = await r.json();
    } catch { /* the version label is a nicety */ }
  }

  state.manifest = manifest;
  const when = new Date(manifest.generatedAt).toLocaleString(LANG);
  $("distBadge").textContent =
    state.mode === "release"
      ? `${t("badge.release", state.release?.version ?? "?")} · ${new Date(manifest.generatedAt).toLocaleDateString(LANG)}`
      : `dist · ${when}${manifest.git ? ` · ${manifest.git}` : ""}`;
  $("flow").hidden = false;

  try {
    const saved = localStorage.getItem("aether.board");
    if (saved && manifest.boards.some((b) => b.id === saved)) state.boardId = saved;
  } catch { /* private window */ }

  $("urlInput").placeholder = t("url.placeholder");
  $("changeBoard").onclick = () => selectBoard(null);
  $("probeAll").onclick = async () => {
    for (const rec of state.ports) if (rec.status === "unknown") await probe(rec);
  };
  $("flashBtn").onclick = flash;
  $("backupBtn").onclick = backup;
  $("multiFlashBtn").onclick = flash;
  $("urlLoad").onclick = loadUrl;
  $("urlInput").onkeydown = (e) => { if (e.key === "Enter") loadUrl(); };

  $("fileInput").onchange = async (e) => {
    const picked = [...e.target.files];
    e.target.value = "";
    addFiles(await Promise.all(picked.map(async (f) => ({ name: f.name, data: new Uint8Array(await f.arrayBuffer()) }))));
  };
  const drop = $("drop");
  drop.ondragover = (e) => { e.preventDefault(); drop.classList.add("over"); };
  drop.ondragleave = () => drop.classList.remove("over");
  drop.ondrop = async (e) => {
    e.preventDefault();
    drop.classList.remove("over");
    const picked = [...e.dataTransfer.files];
    addFiles(await Promise.all(picked.map(async (f) => ({ name: f.name, data: new Uint8Array(await f.arrayBuffer()) }))));
  };

  navigator.serial.addEventListener("connect", () => refreshPorts());
  navigator.serial.addEventListener("disconnect", (e) => {
    state.ports = state.ports.filter((r) => r.port !== e.target);
    state.selected = state.selected.filter((r) => state.ports.includes(r));
    render();
  });

  render();
  await refreshPorts();
}

/** Settles once the manifest has been looked for (offer() is then final). */
export const loaded = main();
