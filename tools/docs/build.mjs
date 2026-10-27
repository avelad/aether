#!/usr/bin/env node
// Builds the documentation site as static files, for GitHub Pages.
//
//   npm run docs:build
//   npm run docs:build -- --base /aether/ --repo https://github.com/avelad/aether --out site
//
// --base defaults to "/" (a user or custom-domain site); a project site needs
// "/<repository>/". --repo is where links into the code point (default
// https://github.com/avelad/aether, or AETHER_REPO_URL). --strict fails the build on a broken link (a missing file or
// heading anchor); without it they are listed. The GitHub workflow
// (.github/workflows/docs.yml) passes all three.
// Every page reachable from the home page and docs/README.md is written, with
// the images and files those pages reference. See docs/BUILD-AND-FLASH.md §3.

import { copyFileSync, cpSync, existsSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import path from "node:path";
import { createSite, htmlPath, ROOT, PUBLIC, LOGO } from "./site.mjs";

function parseArgs(argv) {
  const o = { base: "/", repo: process.env.AETHER_REPO_URL ?? "https://github.com/avelad/aether", branch: "main", out: "site", strict: false };
  for (let i = 0; i < argv.length; i++) {
    const [k, v] = argv[i].includes("=") ? argv[i].split(/=(.*)/s) : [argv[i], argv[i + 1]];
    const take = () => (argv[i].includes("=") ? v : (i++, v));
    if (k === "--base") o.base = take();
    else if (k === "--repo") o.repo = take();
    else if (k === "--branch") o.branch = take();
    else if (k === "--out") o.out = take();
    else if (k === "--strict") o.strict = true;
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

// Pages: the home page, every indexed document, and whatever they link to.
const queue = [...site.loadNav().all];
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
cpSync(PUBLIC, path.join(OUT, "static"), { recursive: true });
copyFileSync(LOGO, path.join(OUT, "logo.svg"));
copyFileSync(LOGO, path.join(OUT, "favicon.svg"));
for (const a of site.assets) {
  mkdirSync(path.dirname(path.join(OUT, a)), { recursive: true });
  copyFileSync(path.join(ROOT, a), path.join(OUT, a));
}

// Links: a missing file, or a heading anchor the target page does not have.
const broken = [];
for (const [from, r] of refs) {
  if (r.missing) broken.push(`${from}: ${r.href} (no such file)`);
  else if (r.hash && !/^L\d+$/.test(r.hash) && anchors.has(r.page) && !anchors.get(r.page).has(r.hash))
    broken.push(`${from}: ${r.href} (no heading #${r.hash} in ${r.page})`);
}
if (broken.length) {
  console.warn(`${broken.length} broken link(s):`);
  for (const b of broken) console.warn(`  ${b}`);
  if (opts.strict) process.exitCode = 1;
}

console.log(`Docs site: ${done.size} pages and ${site.assets.size} files -> ${path.relative(ROOT, OUT)}/ (base ${opts.base})`);
