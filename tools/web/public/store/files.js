// The "Files" view: the whole microSD over the file service — browse,
// upload, download, view, make folders, rename and delete
// (docs/FILE-SERVICE.md §7).
// app.js owns the connection and hands this view what it needs.

import { t } from "./i18n.js";
import { S } from "./filesvc.js";

let cwd = "";       // the folder shown, relative to the card ("" is its root)
let entries = null; // its listing, or null until read
let shownFor = null; // the connection the listing belongs to

const join = (dir, name) => (dir ? `${dir}/${name}` : name);

// What the viewer shows, by extension: an image or audio the browser plays
// from a blob, or text. The card's own formats are text too (Flipper's .sub,
// .nfc and .ir, settings, logs). Anything else is offered for download only.
const IMAGE = { png: "image/png", jpg: "image/jpeg", jpeg: "image/jpeg", gif: "image/gif", bmp: "image/bmp",
  webp: "image/webp", svg: "image/svg+xml", ico: "image/x-icon" };
const AUDIO = { wav: "audio/wav", mp3: "audio/mpeg", ogg: "audio/ogg", flac: "audio/flac", m4a: "audio/mp4", aac: "audio/aac" };
const TEXT = new Set(["txt", "md", "log", "csv", "json", "ini", "cfg", "conf", "yaml", "yml", "xml", "html", "htm",
  "c", "h", "cpp", "py", "js", "sh", "sub", "nfc", "ir", "rfid", "ibtn", "u2f", "fmf", "toml", "srt"]);
const TEXT_MAX = 1 << 20; // text past this shows its first megabyte

/** "image", "audio", "text" or null: how the viewer would show `name`. */
export function viewKind(name) {
  const ext = name.includes(".") ? name.split(".").pop().toLowerCase() : "";
  if (IMAGE[ext]) return "image";
  if (AUDIO[ext]) return "audio";
  if (TEXT.has(ext)) return "text";
  return null;
}

/** The device's rule for a name (filesvc_path_ok): no separators, no "." or "..", nothing FAT refuses. */
export function nameOk(name) {
  return !!name && name !== "." && name !== ".." && !/[\\/:*?"<>|\x00-\x1f]/.test(name) && new TextEncoder().encode(name).length <= 120;
}

function when(mtime) {
  if (!mtime) return "";
  const d = new Date(mtime * 1000);
  return `${d.toLocaleDateString()} ${d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" })}`;
}

/**
 * ctx: {dev(), task(fn), progress(what, n, total), banner(kind, text), el, button, size, render}
 */
export function renderFiles(ctx, box) {
  const { el, button, size } = ctx;
  const dev = ctx.dev();
  box.replaceChildren();
  if (!dev || dev.info?.access !== 2) {
    const list = el("div", "list");
    list.append(el("div", "empty", t("files.needAccess")));
    box.append(list);
    entries = null;
    return;
  }
  if (shownFor !== dev) {
    shownFor = dev;
    cwd = "";
    entries = null;
  }
  // Read the folder once. Not behind the queue: a listing goes between the
  // chunks of a copy in progress (the device answers requests in order).
  if (entries === null) {
    entries = undefined; // being read
    queueMicrotask(() => ctx.now(() => load(ctx)));
  }

  // The path, each part a way back up.
  const bar = el("div", "crumbs");
  const parts = cwd ? cwd.split("/") : [];
  const crumb = (label, path) => {
    const a = el("button", "crumb", label);
    a.addEventListener("click", () => go(ctx, path));
    bar.append(a);
  };
  crumb(t("files.root"), "");
  parts.forEach((p, i) => {
    bar.append(el("span", "sep", "/"));
    crumb(p, parts.slice(0, i + 1).join("/"));
  });
  bar.append(el("span", "spacer"));
  bar.append(button(t("files.newFolder"), "ghost", () => newFolder(ctx)));
  bar.append(button(t("files.upload"), "", () => pick(ctx)));
  bar.append(button(t("installed.refresh"), "ghost", () => go(ctx, cwd)));
  box.append(bar);

  const list = el("div", "list files");
  if (cwd) {
    const up = el("div", "row frow");
    up.append(el("span", "ficon", "↰"), el("span", "fname link", ".."));
    up.addEventListener("click", () => go(ctx, parts.slice(0, -1).join("/")));
    list.append(up);
  }
  if (entries === undefined) list.append(el("div", "empty", t("files.loading")));
  if (Array.isArray(entries) && !entries.length) list.append(el("div", "empty", t("files.empty")));
  for (const e of entries ?? []) {
    const path = join(cwd, e.name);
    const row = el("div", "row frow");
    row.append(el("span", "ficon", e.dir ? "▸" : "·"));
    const kind = e.dir ? null : viewKind(e.name);
    const name = el("span", e.dir || kind ? "fname link" : "fname", e.name);
    if (e.dir) name.addEventListener("click", () => go(ctx, path));
    else if (kind) name.addEventListener("click", () => view(ctx, path, e));
    row.append(name);
    row.append(el("span", "fsize", e.dir ? "" : size(e.size)));
    row.append(el("span", "fdate", when(e.mtime)));
    const acts = el("span", "facts");
    if (kind) acts.append(button(t("files.view"), "ghost", () => view(ctx, path, e)));
    if (!e.dir) acts.append(button(t("files.download"), "ghost", () => download(ctx, path, e)));
    acts.append(button(t("files.rename"), "ghost", () => rename(ctx, e)));
    acts.append(button(t("files.delete"), "danger", () => remove(ctx, e)));
    row.append(acts);
    list.append(row);
  }
  box.append(list);

  const drop = el("div", "drop small", t("files.drop"));
  drop.addEventListener("dragover", (ev) => { ev.preventDefault(); drop.classList.add("over"); });
  drop.addEventListener("dragleave", () => drop.classList.remove("over"));
  drop.addEventListener("drop", (ev) => {
    ev.preventDefault();
    drop.classList.remove("over");
    upload(ctx, [...ev.dataTransfer.files]);
  });
  box.append(drop);
}

/** Reads the folder shown. A reading that is overtaken -- the person went
 * elsewhere meanwhile -- is dropped rather than shown under the wrong path. */
async function load(ctx) {
  const dev = ctx.dev();
  const want = cwd;
  let got;
  try {
    got = await dev.svc.list(want);
  } catch (e) {
    if (cwd !== want) return;
    if (e.status !== S.NOTFOUND || !want) {
      entries = [];
      throw e;
    }
    cwd = "";
    return load(ctx);
  }
  if (cwd !== want) return;
  got.sort((a, b) => (a.dir !== b.dir ? (a.dir ? -1 : 1) : a.name.localeCompare(b.name)));
  entries = got;
}

function go(ctx, path) {
  cwd = path;
  entries = undefined; // "Loading…" until it is read, never the last folder's list
  ctx.now(() => load(ctx));
}

function pick(ctx) {
  const input = document.createElement("input");
  input.type = "file";
  input.multiple = true;
  input.addEventListener("change", () => upload(ctx, [...input.files]));
  input.click();
}

function upload(ctx, files) {
  if (!files.length) return;
  for (const f of files) {
    if (!nameOk(f.name)) {
      ctx.banner("err", t("files.badName", f.name));
      return;
    }
  }
  const taken = new Set((entries ?? []).map((e) => e.name));
  const clash = files.filter((f) => taken.has(f.name)).map((f) => f.name);
  if (clash.length && !confirm(t("files.overwriteAsk", clash.join(", ")))) return;
  const dir = cwd; // where the files were dropped, wherever the person goes meanwhile
  ctx.task(async () => {
    const dev = ctx.dev();
    const signal = ctx.cancellable(); // stops the files not yet sent too
    for (const f of files) {
      const data = new Uint8Array(await f.arrayBuffer());
      await dev.svc.write(join(dir, f.name), data, (n, total) => ctx.progress(t("prog.uploading", f.name), n, total), signal);
    }
    if (cwd === dir) await load(ctx);
    ctx.banner("ok", t("files.uploaded", files.length));
  });
}

function save(name, data) {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([data]));
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 10000);
}

function download(ctx, path, e) {
  ctx.task(async () => {
    const signal = ctx.cancellable();
    save(e.name, await ctx.dev().svc.read(path, (n, total) => ctx.progress(t("prog.downloading", e.name), n, total), signal));
  });
}

function view(ctx, path, e) {
  ctx.task(async () => {
    const signal = ctx.cancellable();
    const data = await ctx.dev().svc.read(path, (n, total) => ctx.progress(t("prog.opening", e.name), n, total), signal);
    showViewer(ctx, e.name, data);
  });
}

/** The viewer: `data` (the file's bytes) shown over the page, with Download and Close. */
export function showViewer(ctx, name, data) {
  const { el } = ctx;
  const kind = viewKind(name);
  const ext = name.split(".").pop().toLowerCase();
  const shade = el("div", "store viewer");
  const box = el("div", "vbox");
  const head = el("div", "vhead");
  head.append(el("span", "vname", name), el("span", "vsize", ctx.size(data.length)), el("span", "spacer"));
  let url = null;
  const close = () => {
    shade.remove();
    document.removeEventListener("keydown", onKey);
    if (url) URL.revokeObjectURL(url);
  };
  const onKey = (ev) => {
    if (ev.key === "Escape") close();
  };
  const dl = el("button", "btn sm ghost", t("files.download"));
  dl.addEventListener("click", () => save(name, data));
  const x = el("button", "btn sm", t("files.close"));
  x.addEventListener("click", close);
  head.append(dl, x);

  const body = el("div", `vbody ${kind}`);
  if (kind === "image" || kind === "audio") {
    url = URL.createObjectURL(new Blob([data], { type: (kind === "image" ? IMAGE : AUDIO)[ext] }));
    const media = el(kind === "image" ? "img" : "audio");
    media.src = url;
    if (kind === "audio") media.controls = true;
    else media.alt = name;
    media.addEventListener("error", () => body.replaceChildren(el("div", "empty", t("files.cannotShow"))));
    body.append(media);
  } else {
    const shown = data.subarray(0, TEXT_MAX);
    body.append(el("pre", "vtext", new TextDecoder().decode(shown)));
    if (data.length > TEXT_MAX) body.append(el("div", "note", t("files.textCut", ctx.size(TEXT_MAX))));
  }
  box.append(head, body);
  shade.append(box);
  shade.addEventListener("click", (ev) => {
    if (ev.target === shade) close();
  });
  document.addEventListener("keydown", onKey);
  document.body.append(shade);
  x.focus();
}

function newFolder(ctx) {
  const name = prompt(t("files.newFolderAsk"));
  if (name === null) return;
  if (!nameOk(name.trim())) {
    ctx.banner("err", t("files.badName", name));
    return;
  }
  ctx.task(async () => {
    await ctx.dev().svc.mkdir(join(cwd, name.trim()));
    await load(ctx);
  });
}

function rename(ctx, e) {
  const name = prompt(t("files.renameAsk", e.name), e.name);
  if (name === null || name.trim() === e.name) return;
  if (!nameOk(name.trim())) {
    ctx.banner("err", t("files.badName", name));
    return;
  }
  ctx.task(async () => {
    await ctx.dev().svc.rename(join(cwd, e.name), join(cwd, name.trim()));
    await load(ctx);
  });
}

/** Deletes a file, or a folder and everything in it. */
async function removeTree(ctx, path, dir) {
  const svc = ctx.dev().svc;
  if (dir) {
    for (const c of await svc.list(path)) await removeTree(ctx, join(path, c.name), c.dir);
  }
  ctx.progress(t("prog.removing", path));
  await svc.remove(path);
}

function remove(ctx, e) {
  if (!confirm(t(e.dir ? "files.deleteDirAsk" : "files.deleteAsk", e.name))) return;
  ctx.task(async () => {
    await removeTree(ctx, join(cwd, e.name), e.dir);
    await load(ctx);
  });
}
