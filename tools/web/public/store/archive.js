// The "Archive" view: what the device's radios saved on the card, by what it
// is rather than where it lies — Sub-GHz and infrared remotes, NFC cards and
// key dictionaries — to look at and edit (docs/FILE-SERVICE.md §7).
//
// The files are the device's (cardfmt.js reads and writes them by the
// firmware's rules). Every change re-reads what it changes just before
// writing it, so the page never writes back a stale copy. Text from the card
// is someone else's: it goes in with textContent, never as markup.

import { t } from "./i18n.js";
import { S } from "./filesvc.js";
import { nameOk, showViewer } from "./files.js";
import * as F from "./cardfmt.js";

const dec = new TextDecoder();
const enc = new TextEncoder();

// The two radios that group signals into remotes, and where they keep them.
const RADIO = {
  sg: { dir: "subghz", index: "subghz/library.tsv", ext: ".sub", chip: "ar.subghz", icon: "≋" },
  ir: { dir: "infrared", index: "infrared/library.tsv", ext: ".ir", chip: "ar.infrared", icon: "◉" },
};
const NFC_DIR = "nfc";
const HEAD = 1024;          // what is read of each file to describe it in the list
const WHOLE_IR = 16 * 1024; // an .ir up to this is read whole, to count its buttons

let shownFor = null; // the connection the archive belongs to
let data;            // undefined: not read; null: being read; false: failed; else what is on the card
let cat = "all";     // the category on the left
let open = null;     // the item whose detail is shown, by key
let query = "";
let reveal = false;  // dictionary keys shown in clear
let draft = null;    // an NFC card being edited: {key, nfc, dirty}
let loading = 0;     // which read of the card is current: an older one stops

const join = (dir, name) => (dir ? `${dir}/${name}` : name);
const baseOf = (name) => name.replace(/\.[^.]*$/, "");

// --- reading the card ---------------------------------------------------------------

async function listOrEmpty(svc, dir) {
  try {
    return await svc.list(dir);
  } catch (e) {
    if (e.status === S.NOTFOUND) return [];
    throw e;
  }
}

async function readText(svc, path) {
  return dec.decode(await svc.read(path));
}

/** library.tsv, or its backup when the index itself is missing (sg_library_load). */
async function readIndex(svc, path) {
  for (const p of [path, `${path}.bak`]) {
    const st = await svc.stat(p);
    if (st && !st.dir) {
      const text = await readText(svc, p);
      try {
        return { lib: F.parseLibrary(text), text };
      } catch (e) {
        return { error: String(e.message ?? e), text };
      }
    }
  }
  return { lib: { remotes: [], buttons: [] }, text: null };
}

async function load(ctx) {
  const mine = loading + 1;
  try {
    await loadAll(ctx);
  } catch (e) {
    if (data === null && mine === loading) data = false; // nothing read: the view offers to try again
    throw e;
  }
}

async function loadAll(ctx) {
  const svc = ctx.dev().svc;
  const mine = ++loading;
  const d = { sg: {}, ir: {}, nfc: [], heads: new Map(), dict: {} };
  for (const k of ["sg", "ir"]) {
    const r = RADIO[k];
    d[k].files = (await listOrEmpty(svc, r.dir)).filter((e) => !e.dir && (e.name.endsWith(r.ext) || (k === "sg" && e.name.endsWith(".asub"))));
    Object.assign(d[k], await readIndex(svc, r.index));
  }
  const nfc = await listOrEmpty(svc, NFC_DIR);
  const names = new Set(nfc.map((e) => e.name));
  d.nfc = nfc.filter((e) => !e.dir && e.name.endsWith(".nfc") && `${NFC_DIR}/${e.name}` !== F.DICT.ultralightC.file)
    .map((e) => ({ ...e, shadow: names.has(`${baseOf(e.name)}.shd`), alias: "",
      nameFile: [e.name + F.NAME_SUFFIX, `${e.name}${F.NAME_SUFFIX}.bak`].find((n) => names.has(n)) }));
  for (const [kind, dict] of Object.entries(F.DICT)) {
    const st = await svc.stat(dict.file);
    d.dict[kind] = st && !st.dir ? await readText(svc, dict.file) : "";
  }
  if (mine !== loading) return;
  data = d;
  ctx.render();
  // What each file is, a little at a time, so the list is there at once.
  const all = [
    ...d.sg.files.map((e) => [`${RADIO.sg.dir}/${e.name}`, e]),
    ...d.ir.files.map((e) => [`${RADIO.ir.dir}/${e.name}`, e]),
    ...d.nfc.map((e) => [`${NFC_DIR}/${e.name}`, e]),
  ];
  for (const [path, e] of all) {
    if (mine !== loading || data !== d) return; // read again meanwhile
    const whole = path.endsWith(".ir") && e.size <= WHOLE_IR;
    const bytes = whole ? await svc.read(path) : await svc.readAt(path, 0, Math.min(e.size, HEAD));
    d.heads.set(path, describe(path, dec.decode(bytes), whole || e.size <= HEAD));
    if (e.nameFile) e.alias = F.parseCardName(await svc.readAt(`${NFC_DIR}/${e.nameFile}`, 0, 256)) ?? "";
    ctx.render();
  }
}

/** What the list says about a file from its first bytes (or all of it). */
function describe(path, text, whole) {
  if (path.endsWith(".sub")) return { sub: F.parseSub(text) };
  if (path.endsWith(".ir")) {
    if (!whole) return { ir: null, big: true };
    try {
      return { ir: F.parseIr(text) };
    } catch {
      return { ir: null, bad: true };
    }
  }
  if (path.endsWith(".nfc")) return { nfc: F.parseNfc(text) };
  return {};
}

// --- what the archive holds, as the list shows it ----------------------------------

function items() {
  if (!data) return [];
  const out = [];
  for (const k of ["sg", "ir"]) {
    const d = data[k];
    const r = RADIO[k];
    const used = new Set();
    for (const rem of d.lib?.remotes ?? []) {
      const buttons = d.lib.buttons.map((b, index) => ({ ...b, index })).filter((b) => b.remote === rem.id);
      buttons.forEach((b) => used.add(k === "sg" ? `${b.file}.sub` : b.file));
      const first = buttons[0] && data.heads.get(buttonPath(k, buttons[0]));
      out.push({ key: `${k}:r${rem.id}`, kind: k, type: "remote", name: rem.name, favorite: rem.favorite, id: rem.id, buttons,
        sub: [count("ar.button1", "ar.buttons", buttons.length), headLine(k, first)].filter(Boolean).join(" · ") });
    }
    for (const e of d.files) {
      if (used.has(e.name)) continue;
      const path = `${r.dir}/${e.name}`;
      const head = data.heads.get(path);
      const multi = k === "ir" && head?.ir && head.ir.signals.length > 1;
      out.push({ key: `${k}:f${e.name}`, kind: k, type: multi ? "irfile" : "loose", name: e.name, path, size: e.size,
        sub: multi ? `${t("ar.irFile")} · ${count("ar.button1", "ar.buttons", head.ir.signals.length)}` : headLine(k, head) || t("ar.file") });
    }
  }
  for (const e of data.nfc) {
    const path = `${NFC_DIR}/${e.name}`;
    const n = data.heads.get(path)?.nfc;
    // The name given on the device, else the file's (app_nfc.c imported_name).
    out.push({ key: `nf:${e.name}`, kind: "nf", type: "card", name: e.alias || baseOf(e.name), alias: e.alias, file: e.name, path,
      size: e.size, shadow: e.shadow,
      sub: n ? [n.type, n.uid.length ? F.hexText(n.uid) : ""].filter(Boolean).join(" · ") : t("ar.file") });
  }
  return out;
}

function buttonPath(k, b) {
  return k === "sg" ? `${RADIO.sg.dir}/${b.file}.sub` : `${RADIO.ir.dir}/${b.file}`;
}

function headLine(k, head) {
  if (!head) return "";
  if (k === "sg" && head.sub) return [head.sub.raw ? "RAW" : head.sub.protocol, mhz(head.sub.frequency)].filter(Boolean).join(" · ");
  if (k === "ir" && head.ir?.signals[0]) return head.ir.signals[0].raw ? "RAW" : head.ir.signals[0].protocol;
  return "";
}

/** "1 button" or "{n} buttons". */
const count = (one, many, n) => (n === 1 ? t(one) : t(many, n));

const mhz = (hz) => (hz ? `${(hz / 1e6).toFixed(2)} MHz` : "");

const CATS = [
  ["all", "ar.all"], ["sg", "ar.subghz"], ["ir", "ar.infrared"], ["nf", "ar.nfc"], ["-"], ["loose", "ar.loose"], ["dict", "ar.dicts"],
];

function inCat(it, c) {
  if (c === "all") return it.type !== "loose";
  if (c === "loose") return it.type === "loose";
  return it.kind === c && it.type !== "loose";
}

// --- drawing ------------------------------------------------------------------------

/**
 * ctx: {dev(), task(fn), now(fn), progress, banner, el, button, size, render}
 */
export function renderArchive(ctx, box) {
  const { el } = ctx;
  const dev = ctx.dev();
  box.replaceChildren();
  if (!dev || dev.info?.access !== 2) {
    const list = el("div", "list");
    list.append(el("div", "empty", t("files.needAccess")));
    box.append(list);
    data = undefined;
    return;
  }
  if (shownFor !== dev) {
    shownFor = dev;
    data = undefined;
    open = null;
    draft = null;
  }
  if (data === undefined) {
    data = null;
    queueMicrotask(() => ctx.now(() => load(ctx)));
  }

  const wrap = el("div", "archive");
  const side = el("div", "aside");
  const all = items();
  for (const [c, label] of CATS) {
    if (c === "-") {
      side.append(el("div", "asep"));
      continue;
    }
    const n = c === "dict" ? Object.values(data ? data.dict : {}).reduce((a, text) => a + (text ? 1 : 0), 0) : all.filter((it) => inCat(it, c)).length;
    const b = el("button", `acat${cat === c ? " on" : ""}`);
    b.append(el("span", "", t(label)), el("span", "n", data ? String(n) : ""));
    b.addEventListener("click", () => {
      cat = c;
      open = null;
      draft = null;
      ctx.render();
    });
    side.append(b);
  }
  side.append(ctx.button(t("ar.import"), "ghost wide", () => importFiles(ctx)));
  side.append(ctx.button(t("installed.refresh"), "ghost wide", () => reload(ctx)));

  const main = el("div", "amain");
  if (data === null) main.append(el("div", "empty", t("files.loading")));
  else if (data === false) main.append(el("div", "empty", t("ar.loadFailed")));
  else if (cat === "dict") drawDicts(ctx, main);
  else {
    const it = open && all.find((x) => x.key === open);
    if (it) drawDetail(ctx, main, it);
    else drawList(ctx, main, all);
  }
  wrap.append(side, main);
  box.append(wrap);
  box.append(el("p", "note", t("ar.compat")));
}

function reload(ctx) {
  data = undefined;
  draft = null;
  ctx.render();
}

function chip(ctx, kind) {
  const label = kind === "nf" ? "ar.nfc" : RADIO[kind].chip;
  return ctx.el("span", `achip ${kind}`, t(label));
}

function drawList(ctx, main, all) {
  const { el } = ctx;
  const bar = el("div", "abar");
  const search = el("input", "asearch");
  search.type = "search";
  search.placeholder = t("ar.search");
  search.value = query;
  search.addEventListener("input", () => {
    query = search.value;
    const pos = search.selectionStart;
    ctx.render();
    const again = document.querySelector(".asearch");
    again?.focus();
    again?.setSelectionRange(pos, pos);
  });
  bar.append(search);
  if (cat !== "nf" && cat !== "loose") bar.append(ctx.button(t("ar.newRemote"), "", () => newRemote(ctx)));
  main.append(bar);
  if (cat === "sg" || cat === "ir" || cat === "all" || cat === "loose") {
    for (const k of cat === "all" || cat === "loose" ? ["sg", "ir"] : [cat]) {
      if (data[k].error) main.append(el("div", "warnbox", t("ar.badIndex", RADIO[k].index, data[k].error)));
    }
  }
  const q = query.trim().toLowerCase();
  const shown = all.filter((it) => inCat(it, cat) && (!q || `${it.name} ${it.file ?? ""} ${it.sub}`.toLowerCase().includes(q)))
    .sort((a, b) => (b.favorite ? 1 : 0) - (a.favorite ? 1 : 0) || a.name.localeCompare(b.name));
  if (!shown.length) {
    main.append(el("div", "empty", t(q ? "ar.noMatch" : cat === "loose" ? "ar.noLoose" : "ar.empty")));
    return;
  }
  const grid = el("div", "agrid");
  for (const it of shown) {
    const card = el("button", "acard");
    const top = el("div", "atop");
    top.append(chip(ctx, it.kind));
    if (it.favorite) top.append(el("span", "astar on", "★"));
    card.append(top, el("div", "aname", it.name), el("div", "asub", it.sub));
    card.addEventListener("click", () => {
      open = it.key;
      draft = null;
      ctx.render();
    });
    grid.append(card);
  }
  main.append(grid);
  if (cat === "loose") main.append(el("p", "note", t("ar.looseNote")));
}

function header(ctx, it, actions) {
  const { el } = ctx;
  const h = el("div", "ahead");
  h.append(ctx.button("←", "ghost", () => {
    if (draft?.dirty && !confirm(t("ar.discardAsk"))) return;
    open = null;
    draft = null;
    ctx.render();
  }));
  h.append(chip(ctx, it.kind), el("b", "aname", it.name));
  if (it.type === "remote") {
    const star = el("button", `astar${it.favorite ? " on" : ""}`, "★");
    star.title = t(it.favorite ? "ar.unfavorite" : "ar.favorite");
    star.addEventListener("click", () => editIndex(ctx, it.kind, (lib) => F.setFavorite(lib, it.id, !it.favorite)));
    h.append(star);
  }
  h.append(el("span", "spacer"));
  for (const a of actions) h.append(a);
  return h;
}

function drawDetail(ctx, main, it) {
  if (it.type === "remote") drawRemote(ctx, main, it);
  else if (it.type === "irfile") drawIrFile(ctx, main, it);
  else if (it.type === "loose") drawLoose(ctx, main, it);
  else drawCard(ctx, main, it);
}

const openNote = (ctx, k) => ctx.el("p", "note", t(k === "sg" ? "ar.closeSubghz" : "ar.closeInfrared"));

/** A remote from the index: its buttons, each the first signal of its own file. */
function drawRemote(ctx, main, it) {
  const { el, button } = ctx;
  main.append(header(ctx, it, [
    button(t("files.rename"), "ghost", () => {
      const name = ask(t("ar.renameAsk", it.name), it.name);
      if (name !== null) editIndex(ctx, it.kind, (lib) => F.renameRemote(lib, it.id, name));
    }),
    button(t("ar.removeRemote"), "danger", () => {
      if (confirm(t("ar.removeRemoteAsk", it.name))) editIndex(ctx, it.kind, (lib) => F.removeRemote(lib, it.id), () => (open = null));
    }),
  ]));
  const list = el("div", "list");
  if (!it.buttons.length) list.append(el("div", "empty", t("ar.noButtons")));
  const others = data[it.kind].lib.remotes.filter((r) => r.id !== it.id);
  for (const b of it.buttons) {
    const path = buttonPath(it.kind, b);
    const head = data.heads.get(path);
    const row = el("div", "row arow");
    row.append(el("b", "abtn", b.name));
    row.append(signalFacts(ctx, it.kind, head));
    const acts = el("span", "facts");
    acts.append(button(t("files.rename"), "ghost", () => {
      const name = ask(t("ar.renameAsk", b.name), b.name);
      if (name !== null) editIndex(ctx, it.kind, (lib) => F.renameButton(lib, indexOf(lib, b), name));
    }));
    if (others.length) acts.append(button(t("ar.move"), "ghost", () => pickRemote(ctx, others, t("ar.moveAsk", b.name), (to) =>
      editIndex(ctx, it.kind, (lib) => F.moveButton(lib, indexOf(lib, b), to)))));
    acts.append(button(t("files.view"), "ghost", () => viewFile(ctx, path)));
    acts.append(button(t("ar.unassign"), "danger", () => {
      if (confirm(t("ar.unassignAsk", b.name))) editIndex(ctx, it.kind, (lib) => F.removeButton(lib, indexOf(lib, b)));
    }));
    row.append(acts);
    list.append(row);
    if (it.kind === "ir" && head?.ir?.signals.length === 1 && !head.ir.signals[0].raw) {
      list.append(irEditor(ctx, head.ir.signals[0], (sig) => saveIr(ctx, path, head.ir, 0, sig)));
    }
  }
  main.append(list);
  const add = el("div", "aadd");
  const loose = items().filter((x) => x.kind === it.kind && x.type === "loose");
  if (loose.length) add.append(button(t("ar.addLoose"), "ghost", () => addLoose(ctx, it, loose)));
  if (it.kind === "ir") add.append(button(t("ar.addCode"), "ghost", () => newIrButton(ctx, it)));
  main.append(add, openNote(ctx, it.kind));
}

/** The button's index in `lib` as re-read: the same remote and name. */
function indexOf(lib, b) {
  const i = lib.buttons.findIndex((x) => x.remote === b.remote && x.name === b.name && x.file === b.file);
  if (i < 0) throw new Error(t("ar.changedOnDevice"));
  return i;
}

function signalFacts(ctx, kind, head) {
  const { el } = ctx;
  const f = el("span", "afacts");
  if (!head) {
    f.append(el("span", "dim", "…"));
    return f;
  }
  if (kind === "sg") {
    const s = head.sub;
    if (!s) {
      f.append(el("span", "dim", t("ar.unreadable")));
      return f;
    }
    f.append(el("span", "", s.raw ? "RAW" : s.protocol));
    if (!s.raw) f.append(el("span", "mono", F.subKeyText(s)));
    else f.append(wave(s.timings));
    f.append(el("span", "dim", [mhz(s.frequency), F.presetLabel(s.preset)].filter(Boolean).join(" · ")));
  } else {
    const sig = head.ir?.signals[0];
    if (!sig) {
      f.append(el("span", "dim", t(head.big ? "ar.tooBig" : "ar.unreadable")));
      return f;
    }
    f.append(el("span", "", sig.raw ? `RAW · ${sig.frequency / 1000} kHz` : sig.protocol));
  }
  return f;
}

/** The start of a RAW recording, high and low; a run over 4 ms (the silence
 * between repeats) is drawn as 4 ms, so the pulses keep their width. */
function wave(timings) {
  const GAP = 4000;
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  svg.setAttribute("class", "awave");
  svg.setAttribute("viewBox", "0 0 160 16");
  let total = 0;
  const seg = [];
  for (const v of timings) {
    if (total > 60000 || seg.length > 400) break;
    const w = Math.min(Math.abs(v), GAP);
    seg.push(v > 0 ? w : -w);
    total += w;
  }
  let x = 0;
  let d = "M0 14";
  for (const v of seg) {
    const y = v > 0 ? 2 : 14;
    const w = (Math.abs(v) / (total || 1)) * 160;
    d += ` V${y} H${(x += w).toFixed(2)}`;
  }
  const p = document.createElementNS(ns, "path");
  p.setAttribute("d", d);
  svg.append(p);
  return svg;
}

/** Address and command of a parsed infrared signal, to change and save. */
function irEditor(ctx, sig, onSave) {
  const { el, button } = ctx;
  const w = F.IR_PROTOCOLS[sig.protocol];
  const row = el("div", "row aedit");
  const field = (label, value, bits) => {
    const input = el("input", "mono ahex");
    input.value = F.irFieldText(value, bits);
    input.setAttribute("aria-label", label);
    row.append(el("span", "dim", label), input);
    return input;
  };
  const a = field(t("ar.address"), sig.address, w[0]);
  const c = field(t("ar.command"), sig.command, w[1]);
  row.append(el("span", "spacer"));
  row.append(button(t("ar.save"), "ghost", () => {
    const address = F.irFieldParse(a.value, w[0]);
    const command = F.irFieldParse(c.value, w[1]);
    if (address === null || command === null) {
      ctx.banner("err", t("ar.badHex", sig.protocol, w[0], w[1]));
      return;
    }
    if (address === sig.address && command === sig.command) return;
    onSave({ ...sig, address, command });
  }));
  return row;
}

/** An .ir with several buttons that no remote in the index uses: the file is the remote. */
function drawIrFile(ctx, main, it) {
  const { el, button } = ctx;
  const file = data.heads.get(it.path).ir;
  main.append(header(ctx, it, [
    button(t("files.rename"), "ghost", () => renameFile(ctx, it.path, ".ir")),
    button(t("files.download"), "ghost", () => downloadFile(ctx, it.path)),
    button(t("files.delete"), "danger", () => deleteFile(ctx, it.path)),
  ]));
  const list = el("div", "list");
  file.signals.forEach((sig, i) => {
    const row = el("div", "row arow");
    row.append(el("b", "abtn", sig.name));
    row.append(el("span", "afacts", sig.raw ? `RAW · ${sig.frequency / 1000} kHz` : sig.protocol));
    const acts = el("span", "facts");
    acts.append(button(t("files.rename"), "ghost", () => {
      const name = askIr(t("ar.renameAsk", sig.name), sig.name);
      if (name !== null) saveIr(ctx, it.path, file, i, { ...sig, name });
    }));
    acts.append(button(t("files.delete"), "danger", () => {
      if (file.signals.length === 1) return ctx.banner("err", t("ar.lastButton"));
      if (confirm(t("ar.deleteButtonAsk", sig.name))) saveIr(ctx, it.path, file, i, null);
    }));
    row.append(acts);
    list.append(row);
    if (!sig.raw) list.append(irEditor(ctx, sig, (s) => saveIr(ctx, it.path, file, i, s)));
  });
  main.append(list);
  const add = el("div", "aadd");
  add.append(button(t("ar.addCode"), "ghost", () => irCodeDialog(ctx, (sig) => saveIr(ctx, it.path, file, file.signals.length, sig))));
  main.append(add);
}

/** A signal no remote uses: what it is, and a way into one. */
function drawLoose(ctx, main, it) {
  const { el, button } = ctx;
  const head = data.heads.get(it.path);
  const ext = it.name.slice(it.name.lastIndexOf("."));
  main.append(header(ctx, it, [
    button(t("files.download"), "ghost", () => downloadFile(ctx, it.path)),
    button(t("files.delete"), "danger", () => deleteFile(ctx, it.path)),
  ]));
  const list = el("div", "list");
  const row = el("div", "row arow");
  row.append(el("b", "abtn", baseOf(it.name)), signalFacts(ctx, it.kind, head));
  const acts = el("span", "facts");
  acts.append(button(t("files.view"), "ghost", () => viewFile(ctx, it.path)));
  row.append(acts);
  list.append(row);
  if (it.kind === "ir" && head?.ir?.signals.length === 1 && !head.ir.signals[0].raw) {
    list.append(irEditor(ctx, head.ir.signals[0], (sig) => saveIr(ctx, it.path, head.ir, 0, sig)));
  }
  main.append(list);
  const add = el("div", "aadd");
  if (ext === ".asub") add.append(el("span", "note", t("ar.asub")));
  else add.append(button(t("ar.toRemote"), "", () => toRemote(ctx, it)));
  main.append(add, openNote(ctx, it.kind));
}

/** An NFC card: what it is, its memory, and a copy with another UID or other bytes. */
function drawCard(ctx, main, it) {
  const { el, button } = ctx;
  if (!draft || draft.key !== it.key) {
    draft = { key: it.key, nfc: null, dirty: false };
    ctx.now(async () => {
      const text = await readText(ctx.dev().svc, it.path);
      if (draft?.key === it.key) draft.nfc = F.parseNfc(text);
    });
  }
  main.append(header(ctx, it, [
    button(t("files.rename"), "ghost", () => renameCard(ctx, it)),
    button(t("files.download"), "ghost", () => downloadFile(ctx, it.path)),
    button(t("files.delete"), "danger", () => deleteFile(ctx, it.path)),
  ]));
  const n = draft.nfc;
  if (!n) {
    main.append(el("div", "empty", t("files.loading")));
    return;
  }
  const facts = el("div", "ametrics");
  const metric = (k, v) => {
    const m = el("div", "ametric");
    m.append(el("div", "dim", k), el("div", "mono", v || "—"));
    facts.append(m);
  };
  metric(t("ar.type"), n.classic && n.classicType ? `Mifare Classic ${n.classicType}` : n.type);
  metric("UID", F.hexText(n.uid));
  metric("ATQA / SAK", n.atqa.length ? `${F.hexText(n.atqa)} / ${F.hexText(n.sak)}` : "");
  const unknown = n.rows.reduce((a, r) => a + r.bytes.filter((b) => b === null).length, 0);
  metric(n.classic ? t("ar.blocks") : n.ultralight ? t("ar.pages") : t("ar.format"),
    n.rows.length ? `${n.rows.length}${unknown ? ` · ${t("ar.unknownBytes", unknown)}` : ""}` : `v${n.version}`);
  main.append(facts);
  if (it.shadow) main.append(el("div", "warnbox", t("ar.shadow")));

  const acts = el("div", "aadd");
  if (F.uidEditable(n)) {
    acts.append(button(t("ar.editUid"), "ghost", () => {
      const v = prompt(t("ar.uidAsk", n.uid.length), F.hexText(n.uid));
      if (v === null) return;
      const uid = F.hexBytes(v);
      if (!uid || uid.length !== n.uid.length) return ctx.banner("err", t("ar.badUid", n.uid.length));
      applyDraft(ctx, F.withUid(n, uid));
    }));
  }
  if (draft.dirty) {
    acts.append(button(t("ar.saveCopy"), "", () => saveCopy(ctx, it)));
    acts.append(button(t("ar.discard"), "ghost", () => {
      draft = null;
      ctx.render();
    }));
  }
  acts.append(button(t("files.view"), "ghost", () => showViewer(ctx, it.file, enc.encode(F.ffText(n.lines)))));
  main.append(acts);
  if (draft.dirty) main.append(el("p", "note", t("ar.copyNote")));

  if (n.rows.length) {
    const mem = el("div", "list amem");
    for (const r of n.rows) {
      const row = el("div", `row amrow${n.classic && F.isTrailer(r.index) ? " trailer" : ""}`);
      const label = n.classic ? `${t("ar.sector")} ${sectorOf(r.index)} · ${r.index}` : `${r.index}`;
      row.append(el("span", "aidx", label), el("span", "mono ahexrow", F.hexText(r.bytes)));
      const fixed = n.classic ? r.index === 0 : r.index < 3;
      if (!fixed) {
        row.append(button(t("ar.edit"), "ghost", () => {
          const v = prompt(t(n.classic ? "ar.blockAsk" : "ar.pageAsk", r.index), F.hexText(r.bytes));
          if (v === null) return;
          const bytes = F.hexBytes(v, n.classic);
          try {
            if (!bytes) throw new Error("hex");
            applyDraft(ctx, F.withRow(n, r.index, bytes));
          } catch (e) {
            ctx.banner("err", t(e.message === "access" ? "ar.badAccess" : "ar.badRow", n.classic ? 16 : 4));
          }
        }));
      } else {
        row.append(el("span", "dim afixed", t("ar.uidRow")));
      }
      mem.append(row);
    }
    main.append(mem);
  } else {
    main.append(el("p", "note", t("ar.readOnlyType")));
  }
}

const sectorOf = (block) => (block < 128 ? Math.floor(block / 4) : 32 + Math.floor((block - 128) / 16));

function applyDraft(ctx, lines) {
  draft.nfc = F.parseNfc(F.ffText(lines));
  draft.dirty = true;
  ctx.render();
}

function drawDicts(ctx, main) {
  const { el, button } = ctx;
  const bar = el("div", "abar");
  bar.append(el("span", "dim", t("ar.dictsHint")), el("span", "spacer"),
    button(t(reveal ? "ar.hide" : "ar.reveal"), "ghost", () => {
      reveal = !reveal;
      ctx.render();
    }));
  main.append(bar);
  for (const kind of ["classic", "ultralightC"]) {
    const d = F.DICT[kind];
    const keys = F.dictKeys(data.dict[kind], kind);
    main.append(el("h3", "adict", `${t(kind === "classic" ? "ar.dictClassic" : "ar.dictUlc")} · ${count("ar.key1", "ar.keys", keys.length)}`));
    const list = el("div", "list");
    if (!keys.length) list.append(el("div", "empty", t("ar.noKeys")));
    for (const k of keys) {
      const row = el("div", "row arow");
      row.append(el("span", "mono", reveal ? k.key.match(/../g).join(" ") : "•• ".repeat(d.size).trim()));
      row.append(el("span", "spacer"));
      row.append(button(t("files.delete"), "danger", () => {
        if (confirm(t("ar.deleteKeyAsk"))) editDict(ctx, kind, (text) => F.dictRemove(text, kind, k.key));
      }));
      list.append(row);
    }
    main.append(list);
    const add = el("div", "aadd");
    add.append(button(t("ar.addKey"), "ghost", () => {
      const v = prompt(t("ar.keyAsk", d.size));
      if (v !== null) editDict(ctx, kind, (text) => F.dictAdd(text, kind, v));
    }));
    main.append(add);
  }
  main.append(el("p", "note", t("ar.dictNote")));
}

// --- changing the card --------------------------------------------------------------

/** window.prompt, trimmed, for a name of the index; null when cancelled. */
function ask(question, value = "") {
  const v = prompt(question, value);
  return v === null ? null : v.trim();
}

/** For an infrared button name, which keeps its spaces (ir_file.c allows them). */
function askIr(question, value = "") {
  const v = prompt(question, value);
  return v === null ? null : v;
}

const libError = (e) => {
  const m = String(e?.message ?? e);
  return { name: t("ar.badName"), taken: t("ar.taken"), limit: t("ar.limit"), missing: t("ar.changedOnDevice") }[m] ?? m;
};

/** Re-reads the index, applies `op`, writes it back. */
function editIndex(ctx, kind, op, after) {
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    const r = RADIO[kind];
    const fresh = await readIndex(svc, r.index);
    if (fresh.error) throw new Error(t("ar.badIndex", r.index, fresh.error));
    try {
      op(fresh.lib);
    } catch (e) {
      ctx.banner("err", libError(e));
      return;
    }
    await svc.mkdir(r.dir).catch((e) => {
      if (e.status !== S.EXISTS) throw e;
    });
    await svc.write(r.index, enc.encode(F.libraryText(fresh.lib)));
    data[kind].lib = fresh.lib;
    data[kind].text = F.libraryText(fresh.lib);
    after?.();
    ctx.banner("ok", t("ar.saved"));
  });
}

/** Writes an .ir with signal `i` replaced (null removes it, past the end adds),
 * provided the file is still the one the page read. */
function saveIr(ctx, path, file, i, sig) {
  const signals = file.signals.slice();
  if (sig === null) signals.splice(i, 1);
  else signals[i] = sig;
  if (sig && signals.some((s, j) => j !== i && s.name === sig.name) && !confirm(t("ar.sameNameAsk", sig.name))) return;
  let text;
  try {
    text = F.irText({ library: file.library, signals });
  } catch {
    ctx.banner("err", t("ar.badSignal"));
    return;
  }
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    const now = F.parseIr(await readText(svc, path));
    if (JSON.stringify(now.signals) !== JSON.stringify(file.signals)) throw new Error(t("ar.changedOnDevice"));
    await svc.write(path, enc.encode(text));
    data.heads.set(path, { ir: F.parseIr(text) });
    ctx.banner("ok", t("ar.saved"));
  });
}

/** A fresh name in the device's own pattern for a capture: time and sequence in hex. */
async function freshIrName(svc) {
  const now = Date.now() >>> 0;
  for (let seq = 0; seq < 65536; seq++) {
    const name = `${now.toString(16).padStart(8, "0")}${seq.toString(16).padStart(4, "0")}.ir`;
    if (!(await svc.stat(`${RADIO.ir.dir}/${name}`))) return name;
  }
  throw new Error("no free name");
}

/** A new infrared button: a new file with one parsed signal, then its place in the remote. */
function newIrButton(ctx, it) {
  irCodeDialog(ctx, (sig) => ctx.task(async () => {
    const svc = ctx.dev().svc;
    const fresh = await readIndex(svc, RADIO.ir.index);
    if (fresh.error) throw new Error(t("ar.badIndex", RADIO.ir.index, fresh.error));
    const file = await freshIrName(svc);
    try {
      F.addButton(fresh.lib, it.id, sig.name, file); // checked before anything is written
    } catch (e) {
      ctx.banner("err", libError(e));
      return;
    }
    await svc.mkdir(RADIO.ir.dir).catch((e) => {
      if (e.status !== S.EXISTS) throw e;
    });
    const text = F.irText({ library: false, signals: [sig] });
    await svc.write(`${RADIO.ir.dir}/${file}`, enc.encode(text));
    await svc.write(RADIO.ir.index, enc.encode(F.libraryText(fresh.lib)));
    data.ir.files.push({ name: file, size: text.length, dir: false });
    data.heads.set(`${RADIO.ir.dir}/${file}`, { ir: F.parseIr(text) });
    data.ir.lib = fresh.lib;
    ctx.banner("ok", t("ar.saved"));
  }));
}

/** Asks for a parsed infrared code: name, protocol, address and command. */
function irCodeDialog(ctx, done) {
  const { el } = ctx;
  const body = el("div", "aform");
  const name = el("input");
  name.placeholder = t("ar.buttonName");
  const proto = el("select");
  for (const p of Object.keys(F.IR_PROTOCOLS)) proto.append(new Option(p, p));
  proto.value = "NECext";
  const addr = el("input", "mono");
  const cmd = el("input", "mono");
  const hint = el("span", "dim");
  const sync = () => {
    const w = F.IR_PROTOCOLS[proto.value];
    addr.placeholder = F.irFieldText(0, w[0]);
    cmd.placeholder = F.irFieldText(0, w[1]);
    hint.textContent = t("ar.widths", w[0], w[1]);
  };
  proto.addEventListener("change", sync);
  sync();
  for (const [label, input] of [[t("ar.buttonName"), name], [t("ar.protocol"), proto], [t("ar.address"), addr], [t("ar.command"), cmd]]) {
    const l = el("label");
    l.append(el("span", "dim", label), input);
    body.append(l);
  }
  body.append(hint);
  modal(ctx, t("ar.addCode"), body, () => {
    const w = F.IR_PROTOCOLS[proto.value];
    const sig = { name: name.value, raw: false, protocol: proto.value, address: F.irFieldParse(addr.value, w[0]), command: F.irFieldParse(cmd.value, w[1]), frequency: 0, duty: 0, timings: [] };
    if (!F.irNameOk(sig.name)) return t("ar.badName");
    if (sig.address === null || sig.command === null || !F.irSignalOk(sig)) return t("ar.badHex", proto.value, w[0], w[1]);
    done(sig);
    return null;
  });
  name.focus();
}

/** A dialog over the page: `body`, Cancel and OK. `ok` returns an error to show, or null to close. */
function modal(ctx, title, body, ok) {
  const { el } = ctx;
  const shade = el("div", "store viewer");
  const box = el("div", "vbox amodal");
  const head = el("div", "vhead");
  head.append(el("span", "vname", title));
  const err = el("div", "aerr");
  const foot = el("div", "afoot");
  const close = () => shade.remove();
  const cancel = el("button", "btn sm ghost", t("ar.cancel"));
  cancel.addEventListener("click", close);
  const go = el("button", "btn sm", t("ar.ok"));
  go.addEventListener("click", () => {
    const e = ok();
    if (e) err.textContent = e;
    else close();
  });
  foot.append(err, cancel, go);
  box.append(head, body, foot);
  shade.append(box);
  shade.addEventListener("click", (ev) => {
    if (ev.target === shade) close();
  });
  shade.addEventListener("keydown", (ev) => {
    if (ev.key === "Escape") close();
    if (ev.key === "Enter" && ev.target.tagName === "INPUT") go.click();
  });
  document.body.append(shade);
}

/** Picks one of `remotes` (or, with `allowNew`, a new one by name). */
function pickRemote(ctx, remotes, title, done, allowNew = false) {
  const { el } = ctx;
  const body = el("div", "aform");
  const sel = el("select");
  for (const r of remotes) sel.append(new Option(r.name, String(r.id)));
  if (allowNew) sel.append(new Option(t("ar.newRemoteOption"), "new"));
  const extra = el("div", "aform");
  body.append(sel, extra);
  let newName = null, button = null;
  const sync = () => {
    extra.replaceChildren();
    newName = null;
    if (sel.value === "new") {
      newName = el("input");
      newName.placeholder = t("ar.remoteName");
      extra.append(newName);
    }
    if (allowNew) {
      button = el("input");
      button.placeholder = t("ar.buttonName");
      extra.append(button);
    }
  };
  sel.addEventListener("change", sync);
  sync();
  modal(ctx, title, body, () => {
    const out = { remote: sel.value === "new" ? null : Number(sel.value), newName: newName?.value.trim() ?? null, button: button?.value.trim() ?? null };
    if (out.remote === null && !F.libNameOk(out.newName, F.LIB.REMOTE_NAME)) return t("ar.badName");
    if (allowNew && !F.libNameOk(out.button, F.LIB.BUTTON_NAME)) return t("ar.badName");
    done(allowNew ? out : out.remote);
    return null;
  });
}

/** Puts a signal no remote uses into one, as a button. */
function toRemote(ctx, it) {
  const file = it.kind === "sg" ? baseOf(it.name) : it.name;
  if (!F.libFileOk(file)) {
    ctx.banner("err", t("ar.fileNameLong", it.name));
    return;
  }
  pickRemote(ctx, data[it.kind].lib?.remotes ?? [], t("ar.toRemote"), (out) =>
    editIndex(ctx, it.kind, (lib) => {
      const id = out.remote ?? F.addRemote(lib, out.newName);
      F.addButton(lib, id, out.button, file);
    }, () => (open = null)), true);
}

/** Adds one of the signals no remote uses to this remote. */
function addLoose(ctx, it, loose) {
  const { el } = ctx;
  const body = el("div", "aform");
  const sel = el("select");
  for (const x of loose) if (!x.name.endsWith(".asub")) sel.append(new Option(`${baseOf(x.name)} · ${x.sub}`, x.name));
  const name = el("input");
  name.placeholder = t("ar.buttonName");
  body.append(sel, name);
  modal(ctx, t("ar.addLoose"), body, () => {
    const file = it.kind === "sg" ? baseOf(sel.value) : sel.value;
    if (!F.libFileOk(file)) return t("ar.fileNameLong", sel.value);
    if (!F.libNameOk(name.value.trim(), F.LIB.BUTTON_NAME)) return t("ar.badName");
    editIndex(ctx, it.kind, (lib) => F.addButton(lib, it.id, name.value.trim(), file));
    return null;
  });
}

function newRemote(ctx) {
  const kinds = cat === "sg" || cat === "ir" ? [cat] : ["sg", "ir"];
  const { el } = ctx;
  const body = el("div", "aform");
  const sel = el("select");
  for (const k of kinds) sel.append(new Option(t(RADIO[k].chip), k));
  const name = el("input");
  name.placeholder = t("ar.remoteName");
  body.append(sel, name);
  modal(ctx, t("ar.newRemote"), body, () => {
    if (!F.libNameOk(name.value.trim(), F.LIB.REMOTE_NAME)) return t("ar.badName");
    let id;
    editIndex(ctx, sel.value, (lib) => (id = F.addRemote(lib, name.value.trim())), () => (open = `${sel.value}:r${id}`));
    return null;
  });
  name.focus();
}

function editDict(ctx, kind, change) {
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    const d = F.DICT[kind];
    const st = await svc.stat(d.file);
    const text = st && !st.dir ? await readText(svc, d.file) : "";
    let next;
    try {
      next = change(text);
    } catch (e) {
      const m = String(e.message);
      ctx.banner("err", { key: t("ar.badKey", d.size), duplicate: t("ar.dupKey"), limit: t("ar.keyLimit", d.limit) }[m] ?? m);
      return;
    }
    await svc.mkdir(NFC_DIR).catch((e) => {
      if (e.status !== S.EXISTS) throw e;
    });
    await svc.write(d.file, enc.encode(next));
    data.dict[kind] = next;
    ctx.banner("ok", t("ar.saved"));
  });
}

/** The edited card as a new file beside the original, which stays as it was. */
function saveCopy(ctx, it) {
  const name = ask(t("ar.copyAsk"), `${baseOf(it.file)} (2)`);
  if (name === null) return;
  const file = `${name}.nfc`;
  if (!nameOk(file)) return ctx.banner("err", t("files.badName", file));
  const text = F.ffText(draft.nfc.lines);
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    const path = `${NFC_DIR}/${file}`;
    if (await svc.stat(path)) {
      ctx.banner("err", t("ar.exists", file));
      return;
    }
    await svc.write(path, enc.encode(text));
    data.nfc.push({ name: file, size: text.length, dir: false, shadow: false, alias: "" });
    data.heads.set(path, { nfc: F.parseNfc(text) });
    draft = null;
    open = `nf:${file}`;
    ctx.banner("ok", t("ar.copySaved", file));
  });
}

function viewFile(ctx, path) {
  ctx.task(async () => showViewer(ctx, path.split("/").pop(), await ctx.dev().svc.read(path)));
}

function downloadFile(ctx, path) {
  ctx.task(async () => {
    const bytes = await ctx.dev().svc.read(path);
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([bytes]));
    a.download = path.split("/").pop();
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 10000);
  });
}

/** Whether an index points at `path`: such a file is not renamed or deleted from here. */
function usedByIndex(path) {
  for (const k of ["sg", "ir"]) {
    for (const b of data[k].lib?.buttons ?? []) if (buttonPath(k, b) === path) return true;
  }
  return false;
}

function renameFile(ctx, path, ext) {
  const dir = path.slice(0, path.lastIndexOf("/"));
  const old = path.split("/").pop();
  const name = ask(t("files.renameAsk", old), baseOf(old));
  if (name === null || `${name}${ext}` === old) return;
  const file = `${name}${ext}`;
  if (!nameOk(file)) return ctx.banner("err", t("files.badName", file));
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    if (await svc.stat(join(dir, file))) {
      ctx.banner("err", t("ar.exists", file));
      return;
    }
    await svc.rename(path, join(dir, file));
    if (ext === ".nfc") {
      const moves = [[`${baseOf(old)}.shd`, `${name}.shd`], ...NAME_FILES.map((s) => [old + s, file + s])];
      for (const [a, b] of moves) if (await svc.stat(join(dir, a))) await svc.rename(join(dir, a), join(dir, b));
    }
    open = null;
    data = undefined;
  });
}

// A card's name and what a save of it can leave behind (nfc_name.c).
const NAME_FILES = [F.NAME_SUFFIX, `${F.NAME_SUFFIX}.bak`, `${F.NAME_SUFFIX}.tmp`];

/** Gives a card the name the device shows, leaving its file as it is. An empty
 * name takes it away. The old name is kept as .name.bak until the new one is
 * written, which the device falls back on (nfc_name_save). */
function renameCard(ctx, it) {
  const v = ask(t("ar.renameAsk", it.name), it.alias);
  if (v === null) return;
  let bytes;
  try {
    bytes = F.cardNameBytes(v);
  } catch {
    return ctx.banner("err", t("ar.cardNameBad", F.NAME_CHARS));
  }
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    const name = it.path + F.NAME_SUFFIX;
    const backup = `${name}.bak`;
    if (await svc.stat(name)) {
      if (await svc.stat(backup)) await svc.remove(backup);
      await svc.rename(name, backup);
    }
    await svc.write(name, bytes);
    if (await svc.stat(backup)) await svc.remove(backup);
    const e = data.nfc.find((x) => x.name === it.file);
    if (e) {
      e.alias = new TextDecoder().decode(bytes);
      e.nameFile = it.file + F.NAME_SUFFIX;
    }
    ctx.render();
  });
}

function deleteFile(ctx, path) {
  if (usedByIndex(path)) return ctx.banner("err", t("ar.inUse"));
  const name = path.split("/").pop();
  if (!confirm(t("files.deleteAsk", name))) return;
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    await svc.remove(path);
    if (path.endsWith(".nfc")) {
      // As the app deletes a card: its shadow, its backup and its name (app_nfc.c).
      for (const p of [path.replace(/\.nfc$/, ".shd"), `${path}.bak`, ...NAME_FILES.map((s) => path + s)]) {
        if (await svc.stat(p)) await svc.remove(p);
      }
    }
    open = null;
    data = undefined;
  });
}

// --- importing ------------------------------------------------------------------------

function importFiles(ctx) {
  const input = document.createElement("input");
  input.type = "file";
  input.multiple = true;
  input.accept = ".sub,.ir,.nfc";
  input.addEventListener("change", () => importList(ctx, [...input.files]));
  input.click();
}

/** Files from the computer, each placed by what its first line says it is. */
function importList(ctx, files) {
  if (!files.length) return;
  ctx.task(async () => {
    const svc = ctx.dev().svc;
    let done = 0;
    const refused = [];
    for (const f of files) {
      const text = dec.decode(new Uint8Array(await f.arrayBuffer()));
      const kind = F.kindOf(text);
      const ok = kind === "sub" ? !!F.parseSub(text) : kind === "nfc" ? !!F.parseNfc(text) : kind === "ir" ? safe(() => F.parseIr(text)) : false;
      if (!ok) {
        refused.push(f.name);
        continue;
      }
      const dir = kind === "sub" ? RADIO.sg.dir : kind === "ir" ? RADIO.ir.dir : NFC_DIR;
      const ext = `.${kind}`;
      let name = `${baseOf(f.name)}${ext}`;
      while (!nameOk(name) || (kind === "sub" && !F.libFileOk(baseOf(name)))) {
        const v = prompt(t("ar.importRename", f.name), baseOf(name).slice(0, 39));
        if (v === null) return;
        name = `${v.trim()}${ext}`;
      }
      if ((await svc.stat(join(dir, name))) && !confirm(t("files.overwriteAsk", name))) continue;
      await svc.mkdir(dir).catch((e) => {
        if (e.status !== S.EXISTS) throw e;
      });
      await svc.write(join(dir, name), enc.encode(text), (n, total) => ctx.progress(t("prog.uploading", name), n, total));
      done++;
    }
    if (done) {
      data = undefined;
      ctx.banner("ok", t("ar.imported", done));
    }
    // Last, so that it stays on screen.
    if (refused.length) ctx.banner("err", t("ar.notCardFile", refused.join(", ")));
  });
}

function safe(fn) {
  try {
    fn();
    return true;
  } catch {
    return false;
  }
}
