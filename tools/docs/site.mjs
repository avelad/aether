// The documentation site: one renderer behind both `npm run docs` (serve.mjs,
// rendered on each request) and `npm run docs:build` (build.mjs, written to
// site/ for GitHub Pages).
//
// Every Markdown file keeps its path with .html for .md, under a base path:
// docs/ROADMAP.md is <base>docs/ROADMAP.html, README.md is the home page's
// source and <base>README.html. Links are written for GitHub and rewritten here.
// See docs/BUILD-AND-FLASH.md §3.

import { execFileSync } from "node:child_process";
import { existsSync, readFileSync, readdirSync, statSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { Marked } from "marked";

const HERE = path.dirname(fileURLToPath(import.meta.url));
export const ROOT = path.resolve(HERE, "../..");
export const PUBLIC = path.join(HERE, "public");
export const LOGO = path.join(ROOT, "assets", "logo", "aether-logo.svg");
export const INDEX = "docs/README.md";
const HOME_SRC = "README.md";

// Directories never published: build output, dependencies, git's own state.
export const HIDDEN = /(^|\/)(\.git|node_modules|managed_components|build[^/]*|dist|site)(\/|$)/;

export const TYPES = {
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

const TRADEMARKS =
  "Meshtastic® is a registered trademark of Meshtastic LLC. Meshtastic software components are released under " +
  "various licenses, see GitHub for details. No warranty is provided, use at your own risk.";

export const esc = (s) =>
  String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

/** A repository-relative path, or null if it escapes the repository or is hidden. */
export function repoPath(rel) {
  const abs = path.resolve(ROOT, rel);
  if (abs !== ROOT && !abs.startsWith(ROOT + path.sep)) return null;
  const r = path.relative(ROOT, abs).split(path.sep).join("/");
  if (HIDDEN.test(r)) return null;
  return r;
}

/**
 * The submodules under libraries/: path -> { web, sha }. A link into one goes
 * to its upstream repository at the commit this tree pins, because GitHub does
 * not serve a submodule's files under this repository's blob/ URLs, and the
 * Pages build checks out no submodules. The commit comes from the index
 * (git ls-tree), which knows it whether or not the submodule is checked out.
 */
function loadSubmodules() {
  const subs = new Map();
  const file = path.join(ROOT, ".gitmodules");
  if (!existsSync(file)) return subs;
  let p = null;
  for (const line of readFileSync(file, "utf8").split("\n")) {
    const kv = /^\s*(path|url)\s*=\s*(.+?)\s*$/.exec(line);
    if (!kv) continue;
    if (kv[1] === "path") p = kv[2];
    else if (p) {
      const web = /^https:\/\/github\.com\/[^/]+\/[^/]+?(?:\.git)?$/.test(kv[2]) ? kv[2].replace(/\.git$/, "") : null;
      subs.set(p, { web, sha: null });
      p = null;
    }
  }
  for (const [p, sub] of subs) {
    try {
      const out = execFileSync("git", ["-C", ROOT, "ls-tree", "HEAD", "--", p], { encoding: "utf8" });
      sub.sha = /^160000 commit ([0-9a-f]{40})\t/.exec(out)?.[1] ?? null;
    } catch {
      sub.sha = null;
    }
  }
  return subs;
}

const SUBMODULES = loadSubmodules();

/** The submodule a repository path lies in, and the path inside it. */
function inSubmodule(target) {
  for (const [p, sub] of SUBMODULES) {
    if (target === p || target.startsWith(`${p}/`)) return { p, sub, rest: target.slice(p.length + 1) };
  }
  return null;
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

/** Where a Markdown file is published. */
export const htmlPath = (rel) => rel.replace(/\.md$/, ".html");

// ------------------------------------------------------------------ the site

/**
 * opts.base     URL prefix, ending in "/" ("/" locally, "/aether/" on a project Pages site)
 * opts.repoUrl  "https://github.com/owner/repo", for links into the code; "" for none
 * opts.branch   the branch those links point at
 * opts.live     true when served locally: source viewer, raw files, live reload
 */
export function createSite({ base = "/", repoUrl = "", branch = "main", live = false } = {}) {
  const assets = new Set(); // non-Markdown files the pages reference (static build copies them)

  const url = (p) => base + p;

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
    const extra = readdirSync(path.join(ROOT, "docs"), { recursive: true })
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

  /** Where a link written inside `rel` should go on this site. */
  function route(rel, href) {
    if (!href || /^[a-z][a-z0-9+.-]*:/i.test(href) || href.startsWith("//")) return { href, external: true };
    if (href.startsWith("#")) return { href, external: false };
    const dir = path.posix.dirname(rel);
    let [p, hash] = href.split("#");
    // IDE-style "file.c:215" -> that line of the source.
    const line = /^(.*\.[A-Za-z0-9]+):(\d+)$/.exec(p);
    if (line && !hash) {
      p = line[1];
      hash = `L${line[2]}`;
    }
    const target = repoPath(path.posix.join(dir, decodeURI(p)));
    if (!target) return { href: "#", external: false, missing: true };
    const h = hash ? `#${hash}` : "";
    const sm = inSubmodule(target);
    if (sm) return upstream(target, sm, h);
    if (!existsSync(path.join(ROOT, target))) return { href: "#", external: false, missing: true };
    const abs = path.join(ROOT, target);
    if (target.endsWith(".md")) return { href: url(encodeURI(htmlPath(target))) + h, external: false, page: target };
    if (existsSync(abs) && statSync(abs).isDirectory()) {
      const readme = `${target}/README.md`;
      if (existsSync(path.join(ROOT, readme))) return { href: url(encodeURI(htmlPath(readme))) + h, external: false, page: readme };
      return code(target, "tree", h);
    }
    const kind = TYPES[path.extname(target).toLowerCase()];
    if (!kind || kind.startsWith("text/")) return code(target, "blob", h);
    assets.add(target);
    return { href: live ? url(`raw/${encodeURI(target)}`) : url(encodeURI(target)), external: false };
  }

  /**
   * A path inside a submodule: its upstream repository at the pinned commit.
   * Checked out, the path must exist (a link check like any other); not checked
   * out (the Pages build), the commit and the name are all there is to go on.
   */
  function upstream(target, { p, sub, rest }, h) {
    const abs = path.join(ROOT, target);
    const checkedOut = existsSync(path.join(ROOT, p, ".git"));
    if (checkedOut && !existsSync(abs)) return { href: "#", external: false, missing: true };
    if (live && checkedOut && statSync(abs).isFile()) return { href: url(`src/${encodeURI(target)}`) + h, external: false };
    if (!sub.web || !sub.sha) return { href: "#", external: false, missing: true };
    if (!rest) return { href: `${sub.web}/tree/${sub.sha}${h}`, external: true };
    const dir = checkedOut ? statSync(abs).isDirectory() : !/\.[A-Za-z0-9]+$/.test(rest);
    return { href: `${sub.web}/${dir ? "tree" : "blob"}/${sub.sha}/${encodeURI(rest)}${h}`, external: true };
  }

  /** A file of code: the local source viewer, or the repository on GitHub. */
  function code(target, kind, h) {
    if (live && kind === "blob") return { href: url(`src/${encodeURI(target)}`) + h, external: false };
    if (repoUrl) return { href: `${repoUrl}/${kind}/${branch}/${encodeURI(target)}${h}`, external: true };
    return { href: "#", external: false };
  }

  function render(rel, src = readFileSync(path.join(ROOT, rel), "utf8")) {
    const slug = slugger();
    const toc = [];
    const links = new Set();
    const ids = new Set();
    const refs = []; // { page, hash } and { missing } for the link check
    const md = new Marked({ gfm: true });
    md.use({
      renderer: {
        heading({ tokens, depth }) {
          const inner = this.parser.parseInline(tokens);
          const id = slug(stripTags(inner));
          ids.add(id);
          if (depth === 2 || depth === 3) toc.push({ depth, id, text: stripTags(inner) });
          return `<h${depth} id="${esc(id)}"><a class="anchor" href="#${esc(id)}" aria-hidden="true">#</a>${inner}</h${depth}>\n`;
        },
        link({ href, title, tokens }) {
          const r = route(rel, href);
          if (r.page) links.add(r.page);
          if (r.page || r.missing || (href && href.startsWith("#") && href.length > 1))
            refs.push({ href, page: r.page ?? (r.missing ? null : rel), hash: decodeURIComponent((href.split("#")[1] ?? "")), missing: r.missing });
          const t = title ? ` title="${esc(title)}"` : "";
          const ext = r.external ? ' target="_blank" rel="noopener"' : "";
          return `<a href="${esc(r.href)}"${t}${ext}>${this.parser.parseInline(tokens)}</a>`;
        },
        image({ href, title, text }) {
          const r = route(rel, href);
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
    const h1 = /^#\s+(.+)$/m.exec(src);
    return { body, toc, links, ids, refs, title: h1 ? stripTags(md.parseInline(h1[1])) : titleOf(rel) };
  }

  function header(withSearch) {
    return `<header class="top">
  <button class="menu" type="button" aria-label="Menu" aria-controls="nav" aria-expanded="false">☰</button>
  <a class="brand" href="${url("")}"><img class="logo" src="${url("logo.svg")}" alt="" width="28" height="28">Aether</a>
  <nav class="top-links" aria-label="Sections">
    <a href="${url(htmlPath(INDEX))}">Docs</a>
    <a href="${url("docs/apps/README.html")}">Apps</a>
    <a href="${url("docs/ROADMAP.html")}">Roadmap</a>
    ${live ? "" : `<a href="${url("device/#system")}">Device</a>`}
    ${live ? "" : `<a href="${url("device/#apps")}">Store</a>`}
  </nav>
  ${
    withSearch
      ? `<div class="search">
    <input id="q" type="search" placeholder="Search the docs  ( / )" autocomplete="off" spellcheck="false" aria-label="Search">
    <div id="results" class="results" hidden></div>
  </div>`
      : `<div class="spacer"></div>`
  }
  ${repoUrl ? `<a class="gh" href="${esc(repoUrl)}" target="_blank" rel="noopener" aria-label="GitHub repository" title="GitHub">${GITHUB_ICON}</a>` : ""}
  <button id="theme" class="theme" type="button" aria-label="Toggle theme" title="Toggle theme"></button>
</header>`;
  }

  function footer() {
    return `<footer class="foot">
  <div class="foot-in">
    <p><strong>Aether</strong> is free software under the
      <a href="${repoUrl ? `${esc(repoUrl)}/blob/${branch}/LICENSE` : "#"}">GNU GPL v3.0</a>.
      An independent project, not affiliated with or endorsed by Meshtastic LLC, LILYGO, Espressif Systems or Flipper Devices Inc.</p>
    <p class="tm">${esc(TRADEMARKS)}</p>
  </div>
</footer>`;
  }

  function shell({ title, rel, body, bodyClass = "", withSearch = true, description = "" }) {
    return `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${esc(title)}</title>
${description ? `<meta name="description" content="${esc(description)}">` : ""}
<meta property="og:title" content="${esc(title)}">
${description ? `<meta property="og:description" content="${esc(description)}">` : ""}
<link rel="stylesheet" href="${url("static/style.css")}">
<link rel="icon" href="${url("logo.svg")}" type="image/svg+xml">
<script>try{var t=localStorage.getItem("aether-docs-theme");if(t)document.documentElement.dataset.theme=t}catch(e){}</script>
</head>
<body class="${bodyClass}" data-path="${esc(rel)}" data-base="${esc(base)}"${live ? ' data-live="1"' : ""}>
${header(withSearch)}
${body}
${footer()}
<script src="${url("static/app.js")}" type="module"></script>
</body>
</html>`;
  }

  function page(rel) {
    const nav = loadNav();
    const { body, toc, title, links, ids, refs } = render(rel);
    const navHtml = nav.groups
      .map(
        (g) =>
          `<div class="nav-group">${g.title ? `<div class="nav-title">${esc(g.title)}</div>` : ""}<ul>${g.items
            .map(
              (i) =>
                `<li><a href="${url(encodeURI(htmlPath(i.path)))}"${i.path === rel ? ' class="active" aria-current="page"' : ""}${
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
    const source = live
      ? `<a href="${url(`raw/${encodeURI(rel)}`)}">Markdown</a>`
      : repoUrl
        ? `<a href="${esc(repoUrl)}/blob/${branch}/${encodeURI(rel)}" target="_blank" rel="noopener">View on GitHub</a>`
        : "";
    const html = shell({
      title: `${title} · Aether`,
      rel,
      body: `<div class="layout">
  <nav id="nav" class="nav">${navHtml}</nav>
  <main class="content">
    <div class="meta"><code>${esc(rel)}</code>${source}</div>
    <article class="md">${body}</article>
  </main>
  <aside class="toc">${tocHtml}</aside>
</div>`,
    });
    return { html, links, ids, refs };
  }

  /** The home page: a hero, then the repository README from its first "## " section on. */
  function home() {
    const src = readFileSync(path.join(ROOT, HOME_SRC), "utf8");
    const cut = src.search(/^## /m);
    const { body, links, refs } = render(HOME_SRC, cut >= 0 ? src.slice(cut) : src);
    const shot = (f, alt, cls = "") =>
      `<img class="${cls}" src="${url(`docs/images/${f}`)}" alt="${esc(alt)}" loading="lazy">`;
    for (const f of ["screen-launcher.png", "screen-meshtastic.png", "screen-maps.jpg", "screen-espectro.png"])
      assets.add(`docs/images/${f}`);
    const html = shell({
      title: "Aether — open firmware for the LILYGO T-Display-P4",
      description:
        "Aether is an open, GPL-3.0 multi-app firmware for the LILYGO T-Display-P4 family: Meshtastic, offline maps, Remote ID, ADS-B, NFC, Sub-GHz and more.",
      rel: HOME_SRC,
      bodyClass: "home",
      body: `<main>
<section class="hero">
  <div class="hero-in">
    <div class="hero-text">
      <img class="hero-logo" src="${url("logo.svg")}" alt="" width="72" height="72">
      <h1>Aether</h1>
      <p class="lead">An open multi-app firmware for the LILYGO T-Display-P4 family.</p>
      <p class="sub">Meshtastic, offline maps, Remote ID, ADS-B, NFC, Sub-GHz, a spectrum analyser and the everyday tools —
        on an ESP32-P4, with an ESP32-C6/C5 co-processor driving the radios.</p>
      <div class="cta">
        <a class="btn primary" href="${url(htmlPath(INDEX))}">Read the docs</a>
        ${live ? "" : `<a class="btn" href="${url("device/#system")}">Install or update it from the browser</a>`}
        ${live ? "" : `<a class="btn" href="${url("device/#apps")}">Install apps</a>`}
        <a class="btn" href="${url("docs/BUILD-AND-FLASH.html")}">Build and flash</a>
        ${repoUrl ? `<a class="btn" href="${esc(repoUrl)}" target="_blank" rel="noopener">${GITHUB_ICON}GitHub</a>` : ""}
      </div>
      <ul class="facts"><li>GPL-3.0</li><li>ESP-IDF 5.5</li><li>LVGL 9.6</li><li title="English, Spanish, French, German, Italian and Portuguese">Six languages</li></ul>
    </div>
    <div class="hero-shots">
      ${shot("screen-launcher.png", "Home screen", "phone")}
      ${shot("screen-meshtastic.png", "Meshtastic conversations", "phone")}
      ${shot("screen-maps.jpg", "Offline map", "phone")}
    </div>
  </div>
</section>
<section class="features">
  <div class="cards">
    ${card("Off-grid messaging", "A Meshtastic client over LoRa: channels, encrypted direct messages, nodes, waypoints and traceroute.", "docs/apps/MESHTASTIC.html")}
    ${card("Offline maps", "Tiles from the microSD with your position, mesh nodes and aircraft drawn on top.", "docs/apps/README.html#maps")}
    ${card("Airspace", "Remote ID drones on the co-processor; ADS-B on 1090 MHz and FLARM, ADS-L and FANET on 868 MHz with the LR2021.", "docs/apps/TRAFFIC.html")}
    ${card("Flipper-compatible radios", "NFC and Sub-GHz on Flipper Zero's ported stacks, with its file formats.", "docs/apps/NFC.html")}
    ${card("Spectrum", "2.4 GHz and sub-GHz occupancy, with the Wi-Fi networks heard laid over it.", "docs/apps/ESPECTRO.html")}
    ${card("Safe updates", "Both chips update from the microSD card, with automatic rollback.", "docs/apps/UPDATES.html")}
  </div>
  <figure class="wide-shot">${shot("screen-espectro.png", "Espectro: 2.4 GHz occupancy in landscape")}
    <figcaption>Screenshots from the host simulator, which runs the same UI code as the device.</figcaption></figure>
</section>
<section class="readme">
  <article class="md">${body}</article>
</section>
</main>`,
    });
    return { html, links, refs };
  }

  function card(title, text, href) {
    return `<a class="card" href="${url(href)}"><h3>${esc(title)}</h3><p>${esc(text)}</p></a>`;
  }

  /** Search records: one per heading section of every indexed document. */
  function searchIndex() {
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
      let cur = { p: htmlPath(rel), t: title, h: "", a: "", x: [] };
      let inCode = false;
      const flush = () => cur.x.length && out.push({ ...cur, x: cur.x.join("\n") });
      for (const line of src.split("\n")) {
        if (/^```/.test(line)) inCode = !inCode;
        const h = !inCode && /^(#{1,6})\s+(.+)$/.exec(line);
        if (h) {
          flush();
          const text = stripTags(new Marked().parseInline(h[2]));
          const id = slug(text);
          cur = { p: htmlPath(rel), t: title, h: h[1].length === 1 ? "" : text, a: h[1].length === 1 ? "" : id, x: [] };
          continue;
        }
        const s = line.replace(/^[#>*\-|\s]+/, "").replace(/[*`]/g, "").replace(/\[([^\]]*)\]\([^)]*\)/g, "$1").trim();
        if (s) cur.x.push(s);
      }
      flush();
    }
    return out;
  }

  function sourcePage(rel) {
    const lines = readFileSync(path.join(ROOT, rel), "utf8").split("\n");
    const rows = lines
      .map((l, i) => `<tr id="L${i + 1}"><td class="ln"><a href="#L${i + 1}">${i + 1}</a></td><td class="lc">${esc(l) || " "}</td></tr>`)
      .join("");
    return shell({
      title: `${path.basename(rel)} · Aether`,
      rel,
      withSearch: false,
      body: `<main class="content source"><div class="meta"><code>${esc(rel)}</code><a href="${url(`raw/${encodeURI(rel)}`)}">Raw</a></div><div class="src"><table>${rows}</table></div></main>`,
    });
  }

  function notFound(what) {
    return shell({
      title: "Not found · Aether",
      rel: "",
      body: `<main class="content missing"><h1>Not found</h1><p>${what ? `<code>${esc(what)}</code> is not a page of this site.` : "This page does not exist."}</p><p><a href="${url("")}">Back to the home page</a></p></main>`,
    });
  }

  return { loadNav, page, home, searchIndex, sourcePage, notFound, assets };
}

function titleOf(rel) {
  try {
    const m = /^#\s+(.+)$/m.exec(readFileSync(path.join(ROOT, rel), "utf8"));
    if (m) return stripTags(m[1]).replace(/[*`_]/g, "").trim();
  } catch {}
  return path.basename(rel, ".md");
}

const GITHUB_ICON =
  '<svg viewBox="0 0 16 16" width="18" height="18" aria-hidden="true" fill="currentColor"><path d="M8 0C3.58 0 0 3.58 0 8c0 3.54 2.29 6.53 5.47 7.59.4.07.55-.17.55-.38 0-.19-.01-.82-.01-1.49-2.01.37-2.53-.49-2.69-.94-.09-.23-.48-.94-.82-1.13-.28-.15-.68-.52-.01-.53.63-.01 1.08.58 1.23.82.72 1.21 1.87.87 2.33.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82.64-.18 1.32-.27 2-.27.68 0 1.36.09 2 .27 1.53-1.04 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.27.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48 0 1.07-.01 1.93-.01 2.2 0 .21.15.46.55.38A8.013 8.013 0 0016 8c0-4.42-3.58-8-8-8z"/></svg>';
