// The device page (docs/FILE-SERVICE.md §7, BUILD-AND-FLASH §2): one bar at
// the top that connects to the device (device.js), an offer to update what
// is out of date, and four tabs — System (system.js over the flasher,
// flasher/app.js), Apps, Archive and Files (store/app.js). The hash names the
// tab (#system, #apps, #archive, #files; #flasher is System).

import { t, applyStatic } from "./store/i18n.js";
import * as device from "./device.js";
import * as system from "./system.js";
import * as store from "./store/app.js";
import { ACCESS } from "./store/filesvc.js";

const VIEWS = ["system", "apps", "archive", "files"];
const $ = (id) => document.getElementById(id);
const hasSerial = "serial" in navigator;

let updating = false;

function size(n) {
  if (n >= 1 << 30) return `${(n / (1 << 30)).toFixed(1)} GB`;
  if (n >= 1 << 20) return `${(n / (1 << 20)).toFixed(1)} MB`;
  return `${Math.max(1, Math.round(n / 1024))} KB`;
}

const BOARDS = { v1: "T-Display-P4 V1", v2: "T-Display-P4 V2", air: "T-Display-P4 AIR" };

function show(view) {
  if (view === "flasher") view = "system";
  if (!VIEWS.includes(view)) view = "system";
  history.replaceState(null, "", `#${view}`);
  for (const b of document.querySelectorAll("#tabs-main .view")) b.classList.toggle("on", b.dataset.view === view);
  $("systemView").hidden = view !== "system";
  $("storeView").hidden = view === "system";
  $("distBadge").hidden = view !== "system" || !$("distBadge").textContent;
  $("catBadge").hidden = view !== "apps";
  $("linkDevice").toggleAttribute("aria-current", view !== "apps");
  $("linkStore").toggleAttribute("aria-current", view === "apps");
  if (view !== "system") store.setView(view);
}

// --- the bar ----------------------------------------------------------------------

function renderBar() {
  const d = device.dev;
  const info = d.link?.info;
  $("devDot").className = `dot ${{ aether: "ok", silent: "warn", connecting: "run", lent: "run" }[d.state] ?? ""}`;
  $("connect").hidden = !hasSerial || d.state !== "none";
  $("connectBle").hidden = !device.hasBle || d.state !== "none";
  $("disconnect").hidden = d.state === "none" || d.state === "lent";
  $("allow").hidden = !info || info.access === ACCESS.GRANTED || !!d.link?.ble;
  $("allow").disabled = store.isBusy();
  const title = $("devTitle");
  const sub = $("devSub");
  switch (d.state) {
    case "none":
      title.textContent = t("device.none");
      // Only the routes this browser has: USB (WebSerial), Bluetooth (Web
      // Bluetooth), both, or neither.
      sub.textContent = d.error
        ? t("device.lost", d.error)
        : t(hasSerial && device.hasBle ? "device.noneSub" : hasSerial ? "device.noneSubUsb" : device.hasBle ? "device.noneSubBle" : "unsupported.connTitle");
      break;
    case "connecting":
      title.textContent = t("device.connecting");
      sub.textContent = t(d.viaBle ? "device.connectingSubBle" : "device.connectingSub");
      break;
    case "lent":
      title.textContent = t("device.lent");
      sub.textContent = t("device.lentSub");
      break;
    case "silent":
      title.textContent = t("device.silent");
      sub.textContent = t("device.silentSub");
      break;
    default: {
      title.textContent = t("device.title", BOARDS[info.board] ?? info.board ?? "Aether", info.version ?? "?");
      const rate = d.link.rate;
      sub.textContent = [
        info.card === false ? t("device.noCard") : info.free !== undefined ? t("device.card", size(info.free), size(info.total)) : null,
        info.access === ACCESS.GRANTED ? t("device.access") : t("device.noAccess"),
        d.link.ble ? "Bluetooth" : `${rate >= 1e6 ? `${rate / 1e6} M` : `${rate / 1000} k`}baud`,
      ].filter(Boolean).join(" · ");
    }
  }
  renderUpdate();
}

// --- the update offer ---------------------------------------------------------------

function renderUpdate() {
  const box = $("updBanner");
  const sys = system.update();
  const apps = store.appUpdates();
  const asking = store.appUpdates(true);
  box.hidden = !(sys || apps.length || asking.length) || device.dev.state !== "aether";
  if (box.hidden) return;
  const parts = [];
  if (sys) parts.push(t("upd.system", sys.to, sys.from));
  if (apps.length) parts.push(t(apps.length === 1 ? "upd.app" : "upd.apps", apps.length));
  if (asking.length) {
    const names = asking.map((a) => store.nameOf(a)).join(", ");
    parts.push(t(asking.length === 1 ? "upd.asking" : "upd.askings", names));
  }
  $("updText").textContent = parts.join(" ");
  $("updAll").hidden = !(sys || apps.length);
  $("updAll").textContent = t(sys && apps.length ? "upd.all" : "upd.one");
  $("updAll").disabled = updating || store.isBusy();
}

/** Apps first (over the file service), then Aether (which restarts it). */
async function updateAll() {
  updating = true;
  renderUpdate();
  try {
    if (store.appUpdates().length) await store.updateApps();
    if (system.update()) {
      show("system");
      await system.install();
    }
  } finally {
    updating = false;
    renderUpdate();
  }
}

// --- the site's top bar -------------------------------------------------------------

// On GitHub Pages this page is device/ beside the docs; served on its own
// (npm run web) the docs are the published ones.
const SITE = /\/device\/(index\.html)?$/.test(location.pathname) ? "../" : "https://avelad.github.io/aether/";
for (const a of document.querySelectorAll("a[data-site]")) a.href = SITE + a.dataset.site;

// The docs' theme switch, with the docs' key: one choice holds for both.
const THEME_KEY = "aether-docs-theme";
function applyTheme(theme) {
  if (theme) document.documentElement.dataset.theme = theme;
  else delete document.documentElement.dataset.theme;
  const dark = theme ? theme === "dark" : matchMedia("(prefers-color-scheme: dark)").matches;
  $("theme").textContent = dark ? "☀" : "☾";
}
try { applyTheme(localStorage.getItem(THEME_KEY)); } catch { applyTheme(null); }
$("theme").addEventListener("click", () => {
  const cur = document.documentElement.dataset.theme || (matchMedia("(prefers-color-scheme: dark)").matches ? "dark" : "light");
  const next = cur === "dark" ? "light" : "dark";
  try { localStorage.setItem(THEME_KEY, next); } catch {}
  applyTheme(next);
});

// --- start ------------------------------------------------------------------------

applyStatic(document.querySelector(".pagehead"));
applyStatic($("tabs-main"));
applyStatic($("devbar"));
applyStatic($("asking"));
$("advanced").querySelector("summary").textContent = t("shell.advanced");
for (const b of document.querySelectorAll("#tabs-main .view")) b.addEventListener("click", () => show(b.dataset.view));
window.addEventListener("hashchange", () => show(location.hash.slice(1)));
$("connect").addEventListener("click", () => device.connect());
$("connectBle").addEventListener("click", () => device.connectBle());
$("disconnect").addEventListener("click", () => device.disconnect());
$("updAll").addEventListener("click", updateAll);

device.onChange(() => {
  // What the last connection's operations said is not about this one.
  if (device.dev.state !== "aether") $("devErr").hidden = true;
  renderBar();
});
store.onApps(renderBar);
system.onUpdate(renderUpdate);
renderBar();
show(location.hash.slice(1));

// The flasher comes last: it opens the ports it already has leave to use, to
// identify them, and needs its hooks before it does (see device.js).
const flasher = await import("./flasher/app.js");
flasher.setHooks({ warn: device.warn, before: device.lend, after: device.giveBack, held: device.holds });
device.onChange(() => { if (device.dev.port) flasher.track(device.dev.port); });
system.init(flasher);
flasher.loaded.then(() => show(location.hash.slice(1)));
