// The System tab's card: what the connected device runs, the newest Aether
// for it, and installing that over the page's connection — or, on a board
// that does not answer as Aether (a first install), choosing the board and
// installing it. The full flasher sits under it, in "Advanced"
// (flasher/app.js), for other images, several boards, erasing and backups.

import { t } from "./store/i18n.js";
import * as device from "./device.js";
import { compareVersions } from "./store/aeapp.js";

const $ = (id) => document.getElementById(id);
const BOARD_KEY = "aether.board"; // the flasher remembers the board under the same key

let flasher = null;
let offer; // undefined until the flasher has looked; then its offer() or null
let picked = (() => { try { return localStorage.getItem(BOARD_KEY); } catch { return null; } })();
let progress = null; // a fraction while installing
let installing = ""; // the version being installed
let result = null; // {kind: "ok" | "err", text}
let listener = () => {};

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

function button(label, cls, onClick) {
  const b = el("button", `btn ${cls}`, label);
  b.disabled = progress !== null;
  b.addEventListener("click", onClick);
  return b;
}

/** The board the card is about: the device's own word, or the one picked. */
function boardId() {
  return device.dev.link?.info?.board ?? picked;
}

/** {from, to} when the connected Aether is older than what is offered. */
export function update() {
  const info = device.dev.link?.info;
  if (device.dev.state !== "aether" || !info || !offer) return null;
  const to = offer.latest(info.board)?.version;
  if (!to || !info.version) return null;
  const newer = offer.mode === "local"
    ? to !== info.version && compareVersions(to, info.version) >= 0
    : compareVersions(to, info.version) > 0;
  return newer ? { from: info.version, to } : null;
}

/** Calls `fn` when update() may have changed. */
export function onUpdate(fn) {
  listener = fn;
}

/** Installs the newest Aether on the connected port. Resolves when written. */
export async function install() {
  const id = boardId();
  const port = device.dev.port;
  if (!id || !port || progress !== null) return;
  const version = offer?.latest(id)?.version ?? "";
  installing = version;
  result = null;
  progress = 0;
  render();
  try {
    await flasher.installOn(port, id, (f) => { progress = f; paintProgress(); });
    result = { kind: "ok", text: t("sys.installed", version) };
  } catch (e) {
    result = { kind: "err", text: t("sys.failed", e.message ?? e) };
  } finally {
    progress = null;
    render();
  }
}

function pick(id) {
  picked = id;
  try { localStorage.setItem(BOARD_KEY, id); } catch { /* private window */ }
  render();
}

function paintProgress() {
  const bar = $("sysBar");
  if (!bar) return render();
  const pct = Math.round(progress * 100);
  bar.style.width = `${pct}%`;
  $("sysPct").textContent = `${pct} %`;
}

function render() {
  listener();
  const box = $("sysCard");
  if (!box) return;
  box.replaceChildren();
  const head = el("div", "sys-head");
  const what = el("div", "sys-what");
  const title = el("div", "sys-title");
  const sub = el("div", "sys-sub");
  what.append(title, sub);
  head.append(what);
  box.append(head);

  const state = device.dev.state;
  const id = boardId();
  const latest = id && offer ? offer.latest(id) : null;
  const newest = offer?.boards.length ? offer.latest(offer.boards[0].id)?.version : null;

  if (!("serial" in navigator)) {
    title.textContent = t("unsupported.title");
    sub.textContent = t("unsupported.body");
  } else if (offer === undefined) {
    title.textContent = t("sys.looking");
  } else if (offer === null) {
    const local = ["localhost", "127.0.0.1", "[::1]"].includes(location.hostname);
    title.textContent = t(local ? "sys.noDist" : "sys.noRelease");
    sub.textContent = t(local ? "sys.noDistSub" : "sys.noReleaseSub");
  } else if (progress !== null) {
    title.textContent = t("sys.installing", installing);
    sub.textContent = t("sys.installingSub");
    const bar = el("div", "prog");
    bar.innerHTML = '<div class="lbl"><span></span><span id="sysPct">0 %</span></div><div class="bar"><i id="sysBar" style="width:0%"></i></div>';
    box.append(bar);
    paintProgress();
  } else if (state === "none" || state === "connecting") {
    title.textContent = newest ? t("sys.latest", newest) : "Aether";
    sub.textContent = t(state === "none" ? "sys.connectFirst" : "sys.waiting");
  } else if (state === "lent") {
    title.textContent = t("sys.lent");
  } else if (state === "aether") {
    const info = device.dev.link.info;
    const up = update();
    if (!latest?.version) {
      title.textContent = t("sys.have", info.version ?? "?");
      sub.textContent = t("sys.noImage", info.board ?? "?");
    } else if (up) {
      title.textContent = t("sys.available", up.to);
      sub.textContent = t("sys.availableSub", up.from);
      head.append(button(t("sys.install", up.to), "", install));
    } else {
      title.textContent = t("sys.current", info.version);
      sub.textContent = t("sys.currentSub", latest.version);
      head.append(button(t("sys.reinstall", latest.version), "ghost", install));
    }
  } else if (state === "silent") {
    if (device.dev.newerProto) {
      title.textContent = t("device.newerProto", device.dev.newerProto);
    } else {
      title.textContent = t("sys.silent");
      sub.textContent = t("sys.silentSub");
      const chips = el("div", "chips sys-boards");
      for (const b of offer.boards) {
        const c = el("button", b.id === picked ? "on" : "", b.label);
        c.addEventListener("click", () => pick(b.id));
        chips.append(c);
      }
      box.append(chips);
      const row = el("div", "sys-row");
      const ok = offer.boards.some((b) => b.id === picked);
      row.append(el("span", "sys-note", ok ? t("sys.firstNote", latest?.version ?? "") : t("sys.pickBoard")));
      const go = button(t("sys.installFirst", latest?.version ?? ""), "", install);
      go.disabled ||= !ok;
      row.append(go, button(t("sys.retry"), "ghost", () => device.retry()));
      box.append(row);
    }
  }
  if (result && progress === null) box.append(el("div", `banner ${result.kind}`, result.text));
}

/** Starts the card; `f` is the flasher module. */
export function init(f) {
  flasher = f;
  device.onChange(() => {
    // A new connection is a new story: the last install's outcome stays
    // only while that device restarts into it.
    if (device.dev.state === "none") result = null;
    render();
  });
  render();
  f.loaded.then(() => { offer = f.offer(); render(); }, () => { offer = null; render(); });
}
