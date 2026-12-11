// The page: three tools in tabs — the flasher (flasher/app.js), and the app
// store and file manager over the file service (store/app.js). The hash
// names the tab (#flasher, #apps, #files), so a link opens the right one.
//
// A serial port has one owner. The flasher is loaded the first time its tab
// opens (it probes the ports it already has leave to use, so it must not run
// while the store holds one), and opening it closes the store's connection.
// Neither tab is left while its tool is in the middle of an operation.

import { t, applyStatic } from "./store/i18n.js";

const VIEWS = ["flasher", "apps", "files"];
const $ = (id) => document.getElementById(id);
const hasSerial = "serial" in navigator;

let current = null;
let flasher = null; // the flasher module, once loaded
let store = null;   // the store module, once loaded
let released = false; // the flasher took the store's device: say so on the way back

function note(text) {
  const b = $("devErr");
  if (!b || !text) return;
  b.className = "banner info";
  b.textContent = text;
  b.hidden = false;
}

async function show(view) {
  if (!VIEWS.includes(view)) view = "flasher";
  if (view === current) return;
  const leaving = current === "flasher" ? flasher : store;
  if (current && leaving?.isBusy()) {
    alert(t("shell.busy"));
    history.replaceState(null, "", `#${current}`);
    return;
  }
  if (view === "flasher" && store) {
    const had = await store.release();
    if (had === null) {
      alert(t("shell.busy"));
      history.replaceState(null, "", `#${current}`);
      return;
    }
    released ||= had;
  }
  current = view;
  history.replaceState(null, "", `#${view}`);
  for (const b of document.querySelectorAll("#tabs-main .view")) b.classList.toggle("on", b.dataset.view === view);
  $("flasherView").hidden = view !== "flasher";
  $("storeView").hidden = view === "flasher";
  $("distBadge").hidden = view !== "flasher";
  $("catBadge").hidden = view === "flasher";
  if (view === "flasher") {
    flasher ??= await import("./flasher/app.js");
  } else {
    store ??= await import("./store/app.js");
    store.setView(view);
    if (released) note(t("shell.released"));
    released = false;
  }
}

applyStatic(document.querySelector("header"));
applyStatic($("tabs-main"));
$("serialBadge").textContent = t(hasSerial ? "badge.serial" : "badge.noSerial");
$("serialBadge").className = `badge ${hasSerial ? "ok" : "bad"}`;
for (const b of document.querySelectorAll("#tabs-main .view")) b.addEventListener("click", () => show(b.dataset.view));
window.addEventListener("hashchange", () => show(location.hash.slice(1)));
show(location.hash.slice(1));
