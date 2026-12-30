#!/usr/bin/env node
// Builds the website as static files, for GitHub Pages: what `npm run web`
// serves locally. The Docs workflow runs it, and CI with --strict.
//
//   node tools/docs/build.mjs [--base /aether/] [--repo <url>] [--out site]
//                             [--firmware <dir>] [--apps <dir>] [--strict]
//
// --base defaults to "/" (a user or custom-domain site); a project site needs
// "/<repository>/". --repo is where links into the code point (default
// https://github.com/avelad/aether, or AETHER_REPO_URL). --strict fails the
// build on a broken link (a missing file or heading anchor), an example with no
// code, a function no header has or a document no menu lists; without it they
// are listed.
// Every page of the menus and those they reach are written, with the images and
// files they reference. See docs/BUILD-AND-FLASH.md §3.
//
// The device page (tools/web: flasher, app store and file manager in tabs)
// goes to device/, with esptool-js and spark-md5 beside it. --firmware names a
// dist/-shaped directory (manifest.json and the parts it lists, plus
// update.json) to publish as device/firmware/: the workflow passes the newest
// GitHub release's, which is what the flasher then writes. --apps names a
// directory of .aeapp packages for the store's catalogue (the workflow passes
// the newest release of each app); without it the catalogue is empty and the
// page still installs a package from a file.

import { copyFileSync, cpSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import path from "node:path";
import { createSite, htmlPath, redirectPage, REDIRECTS, ROOT, PUBLIC, LOGO } from "./site.mjs";
import { buildCatalog, catalogText } from "../web/catalog.mjs";

function parseArgs(argv) {
  const o = { base: "/", repo: process.env.AETHER_REPO_URL ?? "https://github.com/avelad/aether", branch: "main", out: "site", strict: false, firmware: null, apps: null };
  for (let i = 0; i < argv.length; i++) {
    const [k, v] = argv[i].includes("=") ? argv[i].split(/=(.*)/s) : [argv[i], argv[i + 1]];
    const take = () => (argv[i].includes("=") ? v : (i++, v));
    if (k === "--base") o.base = take();
    else if (k === "--repo") o.repo = take();
    else if (k === "--branch") o.branch = take();
    else if (k === "--out") o.out = take();
    else if (k === "--strict") o.strict = true;
    else if (k === "--firmware") o.firmware = take();
    else if (k === "--apps") o.apps = take();
    else {
      console.error(`Unknown argument: ${argv[i]}`);
      process.exit(1);
    }
  }
  if (!o.base.startsWith("/")) o.base = `/${o.base}`;
  if (!o.base.endsWith("/")) o.base += "/";
  o.repo = o.repo.replace(/\/+$/, "");
  return o;
}

const opts = parseArgs(process.argv.slice(2));
const OUT = path.resolve(ROOT, opts.out);
const site = createSite({ base: opts.base, repoUrl: opts.repo, branch: opts.branch, live: false });

function write(rel, data) {
  const f = path.join(OUT, rel);
  mkdirSync(path.dirname(f), { recursive: true });
  writeFileSync(f, data);
}

rmSync(OUT, { recursive: true, force: true });
mkdirSync(OUT, { recursive: true });

// Pages: the home page, every page of the menus, and whatever they link to.
const queue = [...site.pages().keys()];
const done = new Set();
const anchors = new Map(); // page -> heading ids
const refs = [];           // [from, ref]
const home = site.home();
write("index.html", home.html);
queue.push(...home.links);
for (const r of home.refs) refs.push(["README.md", r]);
while (queue.length) {
  const rel = queue.shift();
  if (done.has(rel) || !existsSync(path.join(ROOT, rel))) continue;
  done.add(rel);
  const { html, links, ids, refs: out } = site.page(rel);
  write(htmlPath(rel), html);
  anchors.set(rel, ids);
  for (const r of out) refs.push([rel, r]);
  for (const l of links) if (!done.has(l)) queue.push(l);
}

write("search-index.json", JSON.stringify(site.searchIndex()));
write("404.html", site.notFound(""));
write(".nojekyll", "");
for (const [from, to] of Object.entries(REDIRECTS)) write(from, redirectPage(opts.base + to));
cpSync(PUBLIC, path.join(OUT, "static"), { recursive: true });
copyFileSync(LOGO, path.join(OUT, "logo.svg"));
copyFileSync(LOGO, path.join(OUT, "favicon.svg"));
for (const a of site.assets) {
  mkdirSync(path.dirname(path.join(OUT, a)), { recursive: true });
  copyFileSync(path.join(ROOT, a), path.join(OUT, a));
}

// The device page — one connection; System (versions, updates, the
// flasher), Apps and Files in tabs — at
// device/: the files `npm run web` serves, minus its proxy and its local
// dist/. flasher/ stays as a redirect to System, for the links already out.
const DEVICE = path.join(OUT, "device");
cpSync(path.join(ROOT, "tools", "web", "public"), DEVICE, { recursive: true });
write(path.join("device", "index.html"), site.devicePage(readFileSync(path.join(ROOT, "tools", "web", "public", "index.html"), "utf8")));
mkdirSync(path.join(DEVICE, "flasher", "vendor"), { recursive: true });
for (const [from, to] of [
  ["node_modules/esptool-js/bundle.js", "flasher/vendor/esptool-js.js"],
  ["node_modules/spark-md5/spark-md5.js", "flasher/vendor/spark-md5.js"],
]) {
  if (!existsSync(path.join(ROOT, from))) {
    console.error(`${from} is missing: run npm ci first.`);
    process.exit(1);
  }
  copyFileSync(path.join(ROOT, from), path.join(DEVICE, to));
}
copyFileSync(LOGO, path.join(DEVICE, "logo.svg"));
if (opts.firmware) {
  const src = path.resolve(opts.firmware);
  if (!existsSync(path.join(src, "manifest.json"))) {
    console.error(`--firmware ${opts.firmware}: no manifest.json there`);
    process.exit(1);
  }
  cpSync(src, path.join(DEVICE, "firmware"), { recursive: true });
}
const { catalog, files } = buildCatalog(opts.apps ? path.resolve(opts.apps) : path.join(OUT, ".no-apps"));
write(path.join("device", "catalog.json"), JSON.stringify(catalog));
write(path.join("device", "catalog.txt"), catalogText(catalog));
for (const [rel, data] of Object.entries(files)) write(path.join("device", rel), data);
write(path.join("flasher", "index.html"),
  '<!doctype html><meta charset="utf-8"><title>Aether</title>' +
  '<script>location.replace("../device/" + (location.hash || "#system"))</script>' +
  '<a href="../device/#system">Aether</a>');

// Links: a missing file, or a heading anchor the target page does not have.
refs.push(...site.internalRefs());
const broken = [];
for (const [from, r] of refs) {
  if (r.missing) broken.push(`${from}: ${r.href} (no such file)`);
  else if (r.hash && !/^L\d+$/.test(r.hash) && anchors.has(r.page) && !anchors.get(r.page).has(r.hash))
    broken.push(`${from}: ${r.href} (no heading #${r.hash} in ${r.page})`);
}
broken.push(...new Set(site.problems));
for (const o of site.orphans()) broken.push(`${o}: no menu lists it (the README.md of its section does)`);
if (broken.length) {
  console.warn(`${broken.length} problem(s):`);
  for (const b of broken) console.warn(`  ${b}`);
  if (opts.strict) process.exitCode = 1;
}

console.log(`Site: ${done.size} pages and ${site.assets.size} files -> ${path.relative(ROOT, OUT)}/ (base ${opts.base})`);
console.log(`Store: device/, ${catalog.apps.length} app(s)${opts.apps ? ` from ${opts.apps}` : ""}`);
console.log(`Flasher: device/${opts.firmware ? `, writing ${opts.firmware}` : ", no firmware (no release yet)"}`);
