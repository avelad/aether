// The "Files" view: the whole microSD over the file service — browse,
// upload, download, make folders, rename and delete (docs/FILE-SERVICE.md §7).
// app.js owns the connection and hands this view what it needs.

import { t } from "./i18n.js";
import { S } from "./filesvc.js";

let cwd = "";       // the folder shown, relative to the card ("" is its root)
let entries = null; // its listing, or null until read
let shownFor = null; // the connection the listing belongs to

const join = (dir, name) => (dir ? `${dir}/${name}` : name);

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
  // Read the folder once; if the device is busy, the next drawing tries again.
  if (entries === null) {
    entries = undefined; // being read
    queueMicrotask(() => ctx.task(() => load(ctx)));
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
  if (Array.isArray(entries) && !entries.length) list.append(el("div", "empty", t("files.empty")));
  for (const e of entries ?? []) {
    const path = join(cwd, e.name);
    const row = el("div", "row frow");
    row.append(el("span", "ficon", e.dir ? "▸" : "·"));
    const name = el("span", e.dir ? "fname link" : "fname", e.name);
    if (e.dir) name.addEventListener("click", () => go(ctx, path));
    row.append(name);
    row.append(el("span", "fsize", e.dir ? "" : size(e.size)));
    row.append(el("span", "fdate", when(e.mtime)));
    const acts = el("span", "facts");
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

async function load(ctx) {
  const dev = ctx.dev();
  try {
    entries = await dev.svc.list(cwd);
  } catch (e) {
    if (e.status !== S.NOTFOUND || !cwd) throw e;
    cwd = "";
    entries = await dev.svc.list("");
  }
  entries.sort((a, b) => (a.dir !== b.dir ? (a.dir ? -1 : 1) : a.name.localeCompare(b.name)));
}

function go(ctx, path) {
  cwd = path;
  ctx.task(() => load(ctx));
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
  ctx.task(async () => {
    const dev = ctx.dev();
    for (const f of files) {
      const data = new Uint8Array(await f.arrayBuffer());
      await dev.svc.write(join(cwd, f.name), data, (n, total) => ctx.progress(t("prog.uploading", f.name), n, total));
    }
    await load(ctx);
    ctx.banner("ok", t("files.uploaded", files.length));
  });
}

function download(ctx, path, e) {
  ctx.task(async () => {
    const data = await ctx.dev().svc.read(path, (n, total) => ctx.progress(t("prog.downloading", e.name), n, total));
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([data]));
    a.download = e.name;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 10000);
  });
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
