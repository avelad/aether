#!/usr/bin/env node
// Serves the repository's Markdown documentation as a local website.
//
//   npm run docs
//   npm run docs -- --port 8080 --no-open
//
// Read-only: every page is rendered from its .md file on each request and
// nothing is ever written back, so the Markdown in docs/ stays the source.
// The sidebar is docs/README.md's own index; a document not listed there
// still appears, under "Other". Pages reload themselves when their file
// changes on disk. Listens on 127.0.0.1 only. See docs/BUILD-AND-FLASH.md.

import { existsSync, readFileSync, readdirSync, statSync, watch } from "node:fs";
import http from "node:http";
import { spawn, spawnSync } from "node:child_process";
import { platform } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { Marked } from "marked";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(HERE, "../..");
const DOCS = path.join(ROOT, "docs");
const PUBLIC = path.join(HERE, "public");
const INDEX = "docs/README.md";
// The project's one logo, served as is: favicon and header mark alike.
const LOGO = path.join(ROOT, "assets", "logo", "aether-logo.svg");

// Directories never served: build output, dependencies, git's own state.
const HIDDEN = /(^|\/)(\.git|node_modules|managed_components|build[^/]*|dist)(\/|$)/;

const TYPES = {
  ".html": "text/html; charset=utf-8",
  ".css": "text/css; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".svg": "image/svg+xml",
  ".png": "image/png",
  ".jpg": "image/jpeg",
  ".jpeg": "image/jpeg",
  ".gif": "image/gif",
  ".webp": "image/webp",
  ".pdf": "application/pdf",
};

// ------------------------------------------------------------------ helpers

function parseArgs(argv) {
  let port = Number(process.env.PORT) || 7340;
  let open = true;
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === "--port") port = Number(argv[++i]);
    else if (argv[i].startsWith("--port=")) port = Number(argv[i].slice(7));
    else if (argv[i] === "--no-open") open = false;
    else {
      console.error(`Unknown argument: ${argv[i]}`);
      process.exit(1);
    }
  }
  return { port, open };
}

const esc = (s) =>
  String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

/** A repository-relative path, or null if it escapes the repository or is hidden. */
function repoPath(rel) {
  const abs = path.resolve(ROOT, rel);
  if (abs !== ROOT && !abs.startsWith(ROOT + path.sep)) return null;
  const r = path.relative(ROOT, abs).split(path.sep).join("/");
  if (HIDDEN.test(r)) return null;
  return r;
}

/** GitHub's heading anchors, so links written for GitHub work here unchanged. */
function slugger() {
  const seen = new Map();
  return (text) => {
    const base = text
      .toLowerCase()
      .replace(/[^\p{L}\p{M}\p{N}\p{Pc} -]/gu, "")
      .replace(/ /g, "-");
    const n = seen.get(base) ?? 0;
    seen.set(base, n + 1);
    return n ? `${base}-${n}` : base;
  };
}

const stripTags = (html) =>
  html
    .replace(/<[^>]+>/g, "")
    .replace(/&amp;/g, "&")
    .replace(/&lt;/g, "<")
    .replace(/&gt;/g, ">")
    .replace(/&quot;/g, '"')
    .replace(/&#39;/g, "'");

function lastCommit(rel) {
  const r = spawnSync("git", ["log", "-1", "--format=%cs", "--", rel], { cwd: ROOT, encoding: "utf8" });
  return r.status === 0 ? r.stdout.trim() : "";
}

// ------------------------------------------------------------------ the index

/** Sidebar groups from docs/README.md: "## Group" headings over "- [Title](file) — text" items. */
function loadNav() {
  const groups = [];
  const listed = new Set();
  const src = existsSync(path.join(ROOT, INDEX)) ? readFileSync(path.join(ROOT, INDEX), "utf8") : "";
  groups.push({ title: "", items: [{ title: "Overview", path: INDEX, desc: "" }] });
  listed.add(INDEX);
  let cur = null;
  for (const line of src.split("\n")) {
    const h = /^##\s+(.+)$/.exec(line);
    if (h) {
      cur = { title: h[1].trim(), items: [] };
      groups.push(cur);
      continue;
    }
    const it = /^\s*[-*]\s+\[([^\]]+)\]\(([^)#\s]+)\)\s*(?:[—–-]\s*(.*))?$/.exec(line);
    if (it && cur) {
      const p = repoPath(path.join("docs", it[2]));
      if (!p || !p.endsWith(".md")) continue;
      cur.items.push({ title: it[1], path: p, desc: it[3] ?? "" });
      listed.add(p);
    }
  }
  const extra = readdirSync(DOCS, { recursive: true })
    .map((f) => String(f).split(path.sep).join("/"))
    .filter((f) => f.endsWith(".md") && !HIDDEN.test(f))
    .map((f) => `docs/${f}`)
    .filter((p) => !listed.has(p))
    .sort();
  if (extra.length) {
    groups.push({ title: "Other", items: extra.map((p) => ({ title: titleOf(p), path: p, desc: "" })) });
    extra.forEach((p) => listed.add(p));
  }
  return { groups: groups.filter((g) => g.items.length), all: [...listed] };
}

function titleOf(rel) {
  try {
    const m = /^#\s+(.+)$/m.exec(readFileSync(path.join(ROOT, rel), "utf8"));
    if (m) return stripTags(m[1]).replace(/[*`_]/g, "").trim();
  } catch {}
  return path.basename(rel, ".md");
}

// ------------------------------------------------------------------ rendering

function render(rel) {
  const src = readFileSync(path.join(ROOT, rel), "utf8");
  const dir = path.posix.dirname(rel);
  const slug = slugger();
  const toc = [];

  /** Where a link written inside `rel` should go in this site. */
  const route = (href) => {
    if (!href || /^[a-z][a-z0-9+.-]*:/i.test(href) || href.startsWith("//")) return { href, external: true };
    if (href.startsWith("#")) return { href, external: false };
    let [p, hash] = href.split("#");
    // IDE-style "file.c:215" -> the source viewer at that line.
    const line = /^(.*\.[A-Za-z0-9]+):(\d+)$/.exec(p);
    if (line && !hash) {
      p = line[1];
      hash = `L${line[2]}`;
    }
    const target = repoPath(path.posix.join(dir, decodeURI(p)));
    if (!target) return { href: "#", external: false };
    const h = hash ? `#${hash}` : "";
    if (target.endsWith(".md")) return { href: `/view/${encodeURI(target)}${h}`, external: false };
    const abs = path.join(ROOT, target);
    if (existsSync(abs) && statSync(abs).isDirectory()) {
      const readme = `${target}/README.md`;
      if (existsSync(path.join(ROOT, readme))) return { href: `/view/${encodeURI(readme)}${h}`, external: false };
    }
    const kind = TYPES[path.extname(target).toLowerCase()];
    if (!kind || kind.startsWith("text/")) return { href: `/src/${encodeURI(target)}${h}`, external: false };
    return { href: `/raw/${encodeURI(target)}`, external: false };
  };

  const md = new Marked({ gfm: true });
  md.use({
    renderer: {
      heading({ tokens, depth }) {
        const inner = this.parser.parseInline(tokens);
        const id = slug(stripTags(inner));
        if (depth === 2 || depth === 3) toc.push({ depth, id, text: stripTags(inner) });
        return `<h${depth} id="${esc(id)}"><a class="anchor" href="#${esc(id)}" aria-hidden="true">#</a>${inner}</h${depth}>\n`;
      },
      link({ href, title, tokens }) {
        const r = route(href);
        const t = title ? ` title="${esc(title)}"` : "";
        const ext = r.external ? ' target="_blank" rel="noopener"' : "";
        return `<a href="${esc(r.href)}"${t}${ext}>${this.parser.parseInline(tokens)}</a>`;
      },
      image({ href, title, text }) {
        const r = route(href);
        const t = title ? ` title="${esc(title)}"` : "";
        return `<img src="${esc(r.href)}" alt="${esc(text)}"${t} loading="lazy">`;
      },
      table(token) {
        // Let marked build the table, then give wide ones a scroller of their own.
        const html = this.constructor.prototype.table.call(this, token);
        return `<div class="table-wrap">${html}</div>`;
      },
      code({ text, lang }) {
        const l = (lang || "").split(/\s/)[0];
        return `<div class="code"><button class="copy" type="button" title="Copy">Copy</button><pre><code${l ? ` class="language-${esc(l)}"` : ""}>${esc(text)}</code></pre></div>\n`;
      },
    },
  });
  const body = md.parse(src);
  const h1 = toc.length && /^#\s+(.+)$/m.exec(src);
  return { body, toc, title: h1 ? stripTags(md.parseInline(h1[1])) : titleOf(rel) };
}

function page(rel) {
  const nav = loadNav();
  const { body, toc, title } = render(rel);
  const date = lastCommit(rel);
  const navHtml = nav.groups
    .map(
      (g) =>
        `<div class="nav-group">${g.title ? `<div class="nav-title">${esc(g.title)}</div>` : ""}<ul>${g.items
          .map(
            (i) =>
              `<li><a href="/view/${encodeURI(i.path)}"${i.path === rel ? ' class="active" aria-current="page"' : ""}${
                i.desc ? ` title="${esc(i.desc)}"` : ""
              }>${esc(i.title)}</a></li>`,
          )
          .join("")}</ul></div>`,
    )
    .join("");
  const tocHtml = toc.length
    ? `<div class="toc-title">On this page</div><ul>${toc
        .map((t) => `<li class="d${t.depth}"><a href="#${esc(t.id)}">${esc(t.text)}</a></li>`)
        .join("")}</ul>`
    : "";
  return `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${esc(title)} · Aether docs</title>
<link rel="stylesheet" href="/static/style.css">
<link rel="icon" href="/logo.svg" type="image/svg+xml">
</head>
<body data-path="${esc(rel)}">
<header class="top">
  <button class="menu" type="button" aria-label="Menu" aria-controls="nav" aria-expanded="false">☰</button>
  <a class="brand" href="/"><img class="logo" src="/logo.svg" alt="" width="28" height="28">Aether <span>docs</span></a>
  <div class="search">
    <input id="q" type="search" placeholder="Search the docs  ( / )" autocomplete="off" spellcheck="false" aria-label="Search">
    <div id="results" class="results" hidden></div>
  </div>
  <button id="theme" class="theme" type="button" aria-label="Toggle theme" title="Toggle theme"></button>
</header>
<div class="layout">
  <nav id="nav" class="nav">${navHtml}</nav>
  <main class="content">
    <div class="meta"><code>${esc(rel)}</code>${date ? `<span>last changed ${esc(date)}</span>` : ""}<a href="/raw/${encodeURI(
      rel,
    )}">Markdown</a></div>
    <article class="md">${body}</article>
  </main>
  <aside class="toc">${tocHtml}</aside>
</div>
<script src="/static/app.js" type="module"></script>
</body>
</html>`;
}

// ------------------------------------------------------------------ search

const fold = (s) => s.normalize("NFD").replace(/\p{M}/gu, "").toLowerCase();

function search(q) {
  const terms = fold(q).split(/\s+/).filter(Boolean);
  if (!terms.length) return [];
  const out = [];
  for (const rel of loadNav().all) {
    let src;
    try {
      src = readFileSync(path.join(ROOT, rel), "utf8");
    } catch {
      continue;
    }
    const title = titleOf(rel);
    const slug = slugger();
    let heading = "";
    let anchor = "";
    let inCode = false;
    let hits = 0;
    for (const line of src.split("\n")) {
      if (/^```/.test(line)) inCode = !inCode;
      const h = !inCode && /^(#{1,6})\s+(.+)$/.exec(line);
      if (h) {
        const text = stripTags(new Marked().parseInline(h[2]));
        const id = slug(text);
        heading = text;
        anchor = h[1].length === 1 ? "" : id;
      }
      const f = fold(line);
      if (terms.every((t) => f.includes(t)) || (h && terms.every((t) => fold(heading).includes(t)))) {
        const snippet = line.replace(/^[#>*\-|\s]+/, "").replace(/[*`]/g, "").trim();
        if (!snippet) continue;
        out.push({ path: rel, title, heading: anchor ? heading : "", anchor, snippet: snippet.slice(0, 220), rank: h ? 0 : 1 });
        if (++hits >= 6) break;
      }
    }
  }
  return out.sort((a, b) => a.rank - b.rank).slice(0, 40);
}

// ------------------------------------------------------------------ live reload

const listeners = new Set();
function broadcast(rel) {
  for (const res of listeners) res.write(`data: ${JSON.stringify({ path: rel })}\n\n`);
}
function watchTree(dir) {
  try {
    watch(path.join(ROOT, dir), { recursive: true }, (_e, f) => {
      if (f && f.endsWith(".md")) broadcast(path.posix.join(dir, f.split(path.sep).join("/")));
    });
  } catch {}
}

// ------------------------------------------------------------------ http

function send(res, status, body, type = "text/plain; charset=utf-8") {
  res.writeHead(status, { "content-type": type, "cache-control": "no-store" });
  res.end(body);
}

function sendFile(res, abs, type) {
  if (!existsSync(abs) || !statSync(abs).isFile()) return send(res, 404, "Not found");
  res.writeHead(200, { "content-type": type ?? TYPES[path.extname(abs).toLowerCase()] ?? "text/plain; charset=utf-8", "cache-control": "no-store" });
  res.end(readFileSync(abs));
}

function handle(req, res) {
  const url = new URL(req.url, "http://localhost");
  let p;
  try {
    p = decodeURIComponent(url.pathname);
  } catch {
    return send(res, 400, "Bad path");
  }

  if (p === "/") {
    res.writeHead(302, { location: `/view/${INDEX}` });
    return res.end();
  }
  if (p.startsWith("/view/")) {
    const rel = repoPath(p.slice(6));
    if (!rel || !rel.endsWith(".md") || !existsSync(path.join(ROOT, rel))) return send(res, 404, notFound(p.slice(6)), TYPES[".html"]);
    try {
      return send(res, 200, page(rel), TYPES[".html"]);
    } catch (e) {
      return send(res, 500, String(e.stack ?? e));
    }
  }
  if (p.startsWith("/raw/")) {
    const rel = repoPath(p.slice(5));
    if (!rel) return send(res, 403, "Forbidden");
    return sendFile(res, path.join(ROOT, rel));
  }
  if (p.startsWith("/src/")) {
    const rel = repoPath(p.slice(5));
    if (!rel || !existsSync(path.join(ROOT, rel)) || !statSync(path.join(ROOT, rel)).isFile()) return send(res, 404, notFound(p.slice(5)), TYPES[".html"]);
    return send(res, 200, sourcePage(rel), TYPES[".html"]);
  }
  if (p === "/logo.svg" || p === "/favicon.ico") return sendFile(res, LOGO, TYPES[".svg"]);
  if (p === "/api/search") return send(res, 200, JSON.stringify(search(url.searchParams.get("q") ?? "")), TYPES[".json"]);
  if (p === "/api/events") {
    res.writeHead(200, { "content-type": "text/event-stream", "cache-control": "no-store", connection: "keep-alive" });
    res.write(": connected\n\n");
    listeners.add(res);
    req.on("close", () => listeners.delete(res));
    return;
  }
  if (p.startsWith("/static/")) {
    const f = path.resolve(PUBLIC, `.${path.posix.normalize(p.slice(7))}`);
    if (!f.startsWith(PUBLIC + path.sep)) return send(res, 403, "Forbidden");
    return sendFile(res, f);
  }
  return send(res, 404, "Not found");
}

/** A read-only source file with line anchors (#L215), for links into the code. */
function sourcePage(rel) {
  const lines = readFileSync(path.join(ROOT, rel), "utf8").split("\n");
  const rows = lines.map((l, i) => `<tr id="L${i + 1}"><td class="ln"><a href="#L${i + 1}">${i + 1}</a></td><td class="lc">${esc(l) || " "}</td></tr>`).join("");
  return `<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>${esc(
    path.basename(rel),
  )} · Aether docs</title><link rel="stylesheet" href="/static/style.css"><link rel="icon" href="/logo.svg" type="image/svg+xml"></head><body data-path="${esc(
    rel,
  )}"><header class="top"><a class="brand" href="/"><img class="logo" src="/logo.svg" alt="" width="28" height="28">Aether <span>docs</span></a></header><main class="content source"><div class="meta"><code>${esc(
    rel,
  )}</code><a href="/raw/${encodeURI(rel)}">Raw</a></div><div class="src"><table>${rows}</table></div></main></body></html>`;
}

function notFound(what) {
  return `<!doctype html><meta charset="utf-8"><link rel="stylesheet" href="/static/style.css"><main class="content missing"><h1>Not found</h1><p><code>${esc(
    what,
  )}</code> is not a Markdown file in this repository.</p><p><a href="/">Back to the index</a></p></main>`;
}

function openBrowser(url) {
  const cmd = { darwin: "open", win32: "start" }[platform()] ?? "xdg-open";
  const child = spawn(cmd, [url], { stdio: "ignore", detached: true, shell: platform() === "win32" });
  child.on("error", () => console.log(`(could not open a browser — go to ${url})`));
  child.unref();
}

/** Listen on `port`, or the next free one if it is taken. */
function listen(server, port, attemptsLeft = 20) {
  return new Promise((resolve, reject) => {
    server.once("error", (e) => {
      if (e.code === "EADDRINUSE" && attemptsLeft > 0) resolve(listen(server, port + 1, attemptsLeft - 1));
      else reject(e);
    });
    server.listen(port, "127.0.0.1", () => resolve(port));
  });
}

async function main() {
  const { port, open } = parseArgs(process.argv.slice(2));
  for (const d of ["docs", "sim", "coproc", "hardware", "tools"]) watchTree(d);
  try {
    watch(ROOT, (_e, f) => f && f.endsWith(".md") && broadcast(f));
  } catch {}

  const server = http.createServer(handle);
  const actual = await listen(server, port);
  const url = `http://localhost:${actual}/`;
  console.log(`\nAether docs: ${url}`);
  console.log("Rendered from the Markdown on every request; nothing is written. Ctrl-C to stop.\n");
  if (open) openBrowser(url);
}

main();
