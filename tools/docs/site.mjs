// The website: one renderer behind `npm run web` (tools/web/serve.mjs, rendered
// on each request) and build.mjs (written to site/ for GitHub Pages).
//
// Every Markdown file keeps its path with .html for .md, under a base path:
// docs/SUPPORT.md is <base>docs/SUPPORT.html. Links are written for GitHub and
// rewritten here, and what a page asks for in plain Markdown grows on the site:
//
//   a picture in docs/components/img/   the picture with the code that draws it
//   a line that only links to a .h      its functions, read from the header
//   a line that only links to a .c      the file itself
//   a list of links with a text each    cards, with each page's first picture
//   ## Examples, ## API, ## How it works   tabs
//
// docs/internal/ has no pages: a link to it goes to the repository.
//
// See docs/BUILD-AND-FLASH.md §3.

import { execFileSync } from "node:child_process";
import { existsSync, readFileSync, readdirSync, statSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { Marked } from "marked";
import * as api from "./api.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
export const ROOT = path.resolve(HERE, "../..");
export const PUBLIC = path.join(HERE, "public");
export const LOGO = path.join(ROOT, "assets", "logo", "aether-logo.svg");
const HOME_SRC = "README.md";

// The sections of the site. Each one's index is its first page and its menu:
// "## Group" headings over "- [Title](file) — text" items.
export const SECTIONS = [
  { id: "apps", title: "Apps", index: "docs/apps/README.md" },
  { id: "developers", title: "Developers", index: "docs/DEVELOPERS.md", bar: "Overview" },
  { id: "design", title: "Design", index: "docs/design/README.md", under: "developers" },
  { id: "components", title: "Components", index: "docs/components/README.md", under: "developers" },
  { id: "sdk", title: "SDK", index: "docs/sdk/README.md", under: "developers" },
  { id: "project", title: "Project", index: "docs/README.md" },
];

// Pages that moved, for the links already out.
export const REDIRECTS = {
  "docs/UI-DESIGN.html": "docs/design/README.html",
  "docs/COMPONENTS.html": "docs/components/README.html",
  "docs/APP-PATTERN.html": "docs/sdk/README.html",
  "docs/ROADMAP.html": "docs/SUPPORT.html",
  "docs/APPS-SDK.html": "docs/sdk/README.html",
};
export const redirectPage = (to) =>
  `<!doctype html><meta charset="utf-8"><title>Aether</title><meta http-equiv="refresh" content="0; url=${to}"><a href="${to}">Aether</a>`;

// This site's own published address: a link to it in a document stays in
// whichever copy of the site is being read.
const SELF = "https://avelad.github.io/aether/";

const EXAMPLES = "sim/examples.inc";
const EXAMPLE_IMG = "docs/components/img/";
const API_PAGE = "docs/sdk/api.md";
/** What an app can need or pause, and what each is. */
const FACTS = {
  microSD: "A microSD card in the device",
  GPS: "GPS switched on",
  Internet: "A connection to the internet",
  "Wi-Fi": "The Wi-Fi connection",
  "Wi-Fi off": "The Wi-Fi connection has to be off meanwhile",
  "Wi-Fi or Ethernet": "A connection to a network. Ethernet is on V1",
  "Wi-Fi or Remote ID": "One of the two switched on",
  Bluetooth: "The search for Bluetooth devices",
  "Bluetooth or Remote ID": "One of the two switched on",
  "Remote ID": "The search for drones",
  Meshtastic: "Messages do not arrive meanwhile",
  LR2021: "The LoRa radio of V2, the AIR and some V1",
  "FM antenna": "An FM antenna on the external connector",
  "Keyboard accessory": "The T-Display-P4 keyboard, with its radios",
  "Keyboard accessory, except on the AIR": "The AIR has its own reader",
  "T-Display-P4 V1": "It does not work on V2 or the AIR",
  "T-Display-P4 AIR": "It does not work on V1 or V2",
};

// For whoever works on Aether, read in the repository: never a page of the site.
const INTERNAL = /^docs\/internal(\/|$)/;

const TABS = ["Examples", "API", "How it works"];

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

/** C with its comments, texts, numbers and keywords told apart. */
const tint = (src) =>
  src.replace(
    /(\/\*[\s\S]*?\*\/|\/\/.*)|("(?:\\.|[^"\\\n])*")|(^\s*#\w+)|\b(static|const|void|int|char|bool|float|double|if|else|for|while|return|struct|typedef|enum|switch|case|break|continue|sizeof|true|false|NULL|uint8_t|uint16_t|uint32_t|int32_t|int64_t|size_t|lv_obj_t|lv_event_t|lv_timer_t)\b|([\s\S])/gm,
    (_, com, str, pre, kw, ch) =>
      com ? `<i class="c">${esc(com)}</i>` : str ? `<i class="s">${esc(str)}</i>` : pre ? `<i class="k">${esc(pre)}</i>` : kw ? `<i class="k">${kw}</i>` : esc(ch),
  );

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

  const problems = []; // what a page asks for and the code does not have
  let drawn = null;

  const url = (p) => base + p;
  const read = (rel) => readFileSync(path.join(ROOT, rel), "utf8");

  /** The examples' code, by name: the body of each ex_<name>() of EXAMPLES. */
  function examples() {
    if (drawn && !live) return drawn;
    drawn = new Map();
    for (const m of read(EXAMPLES).matchAll(/^static void ex_(\w+)\(lv_obj_t \*page\)\n\{\n([\s\S]*?)\n\}$/gm))
      drawn.set(m[1], m[2].split("\n").filter((l) => !/^\s*\(void\)page;$/.test(l)).map((l) => l.replace(/^ {4}/, "")).join("\n"));
    return drawn;
  }

  /** A section's menu, from its index. */
  function loadNav(section) {
    const dir = path.posix.dirname(section.index);
    const groups = [{ title: "", items: [{ title: "Overview", path: section.index, desc: "" }] }];
    let cur = null;
    let part = ""; // a "## " whose "### " are the groups: it heads the first
    for (const line of read(section.index).split("\n")) {
      const h = /^(###?)\s+(.+)$/.exec(line);
      if (h && h[1] === "##") part = h[2].trim();
      if (h) groups.push((cur = { title: h[2].trim(), part: h[1] === "##" ? "" : part, items: [] }));
      const it = /^\s*[-*]\s+\[([^\]]+)\]\(([^)#\s]+)\)\s*(?:[—–-]\s*(.*))?$/.exec(line);
      const p = it && cur && repoPath(path.posix.join(dir, it[2]));
      if (p && p.endsWith(".md")) cur.items.push({ title: it[1].replace(/`/g, ""), path: p, desc: it[3] ?? "" });
    }
    return groups.filter((g) => g.items.length).map((g, i, all) => ({ ...g, part: g.part === all[i - 1]?.part ? "" : g.part }));
  }

  /** Every page of the menus: path -> its section. The first menu that lists it has it. */
  function pages() {
    const out = new Map(SECTIONS.map((x) => [x.index, x]));
    for (const x of SECTIONS) for (const g of loadNav(x)) for (const i of g.items) if (!out.has(i.path)) out.set(i.path, x);
    return out;
  }

  /** Documents under docs/ that no menu lists: nobody would find them. */
  function orphans() {
    const listed = pages();
    return readdirSync(path.join(ROOT, "docs"), { recursive: true })
      .map((f) => `docs/${String(f).split(path.sep).join("/")}`)
      .filter((f) => f.endsWith(".md") && !HIDDEN.test(f) && !INTERNAL.test(f) && !listed.has(f));
  }

  /** The links of the internal documents: checked like the others, though they have no page. */
  function internalRefs() {
    return readdirSync(path.join(ROOT, "docs/internal"))
      .filter((f) => f.endsWith(".md"))
      .flatMap((f) => render(`docs/internal/${f}`).refs.map((r) => [`docs/internal/${f}`, r]));
  }

  /** Where a link written inside `rel` should go on this site. */
  function route(rel, href) {
    if (href?.startsWith(SELF)) return { href: url(href.slice(SELF.length)), external: false };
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
    if (INTERNAL.test(target)) return code(target, statSync(abs).isDirectory() ? "tree" : "blob", h);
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
    const inSite = SECTIONS.some((x) => x.index === rel);
    const md = new Marked({ gfm: true });
    md.use({
      renderer: {
        paragraph(token) {
          return embed(rel, token.tokens, ids, toc) ?? `<p>${this.parser.parseInline(token.tokens)}</p>\n`;
        },
        list(token) {
          return (inSite && cards(rel, token, links, refs)) || this.constructor.prototype.list.call(this, token);
        },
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
          if (l === "c" && /^docs\/(design|components|sdk)\//.test(rel)) checkCode(rel, text);
          return code_(text, l);
        },
      },
    });
    // Whether an app comes with the system or from the Store, under its name.
    const kind = (h) => h.replace(/<p>(<strong>(From the Store|Included with Aether)<\/strong>)/, (_, s, k) => `<p class="kind${k === "From the Store" ? " store" : ""}">${s}`);
    const body = tabs(facts(rel, kind(md.parse(src))));
    const h1 = /^#\s+(.+)$/m.exec(src);
    return { body, toc, links, ids, refs, title: h1 ? stripTags(md.parseInline(h1[1])) : titleOf(rel) };
  }

  // ---------------------------------------------------------------- what plain Markdown grows into

  const code_ = (text, lang = "") =>
    `<div class="code"><button class="copy" type="button" title="Copy">Copy</button><pre><code${lang ? ` class="language-${esc(lang)}"` : ""}>${lang === "c" ? tint(text) : esc(text)}</code></pre></div>\n`;

  /** The guides' code is an app's: what it calls has to be in the app API. */
  const checkCode = (rel, text) => {
    for (const n of api.outside(text)) problems.push(`${rel}: ${n} is not in the app API`);
  };

  /** A paragraph that is one picture of an example, or one link to a source file. */
  function embed(rel, tokens, ids, toc) {
    const [t, ...rest] = tokens;
    const dir = path.posix.dirname(rel);
    if (t.type === "image" && !rest.length) {
      const img = repoPath(path.posix.join(dir, t.href));
      if (!img?.startsWith(EXAMPLE_IMG)) return null;
      assets.add(img);
      const code = examples().get(path.basename(img, ".png"));
      if (!code) problems.push(`${rel}: ${t.href} has no example in ${EXAMPLES}`);
      else checkCode(rel, code);
      return `<figure class="example"><figcaption>${esc(t.text)}</figcaption><div class="stage"><img src="${url(img)}" alt="${esc(t.text)}" loading="lazy"></div>${code ? code_(code, "c") : ""}</figure>\n`;
    }
    if (t.type !== "link" || !/\.(h|c|json|csv)$/.test(t.href)) return null;
    const file = repoPath(path.posix.join(dir, t.href));
    if (!file || !existsSync(path.join(ROOT, file))) return null;
    if (/\.(c|json)$/.test(file)) return rest.length ? null : code_(read(file).trim(), file.endsWith(".c") ? "c" : "json");
    if (file.endsWith(".csv")) return rest.length ? null : allFunctions(ids, toc);
    // "[os_button.h](…): `os_button_icon`, …" shows only those.
    const only = rest.filter((x) => x.type === "codespan").map((x) => x.text);
    if (rest.some((x) => x.type !== "codespan" && !/^[:,.\s]*$|^\s*and\s*$/.test(x.raw))) return null;
    return reference(file, only, ids);
  }

  /** The functions of a header that the app API has, with what the header says of them. */
  function reference(file, only, ids, withAbout = false) {
    const h = api.parse(file);
    const has = api.symbols();
    const name = file.replace(/^.*\/include\//, "");
    const seen = new Set();
    const out = [];
    for (const b of h.blocks) {
      const mine = b.functions.filter((f) => has.has(f));
      const internal = b.functions.length && !mine.length && !/^static inline|\nstatic inline/.test(b.code);
      if (internal || (only.length && !b.functions.some((f) => only.includes(f)) && !only.some((o) => new RegExp(`\\b${o}\\b`).test(b.code)))) continue;
      for (const f of b.functions) seen.add(f);
      const names = b.functions.length
        ? b.functions
        : [...b.code.matchAll(/^#define\s+(\w+)|^}\s*(\w+);|^typedef\s[^{;]*?\b(\w+);/gm)].map((m) => m[1] ?? m[2] ?? m[3]);
      const heads = names.slice(0, 6).map((n) => {
        const id = ids.has(n) ? null : n;
        if (id) ids.add(id);
        return `<code${id ? ` id="${id}"` : ""}>${esc(n)}${b.functions.length ? "()" : ""}</code>`;
      });
      out.push(`<div class="fn">${heads.length ? `<h4>${heads.join(" ")}${names.length > 6 ? " …" : ""}</h4>` : ""}${prose(b.text)}${code_(b.code, "c")}</div>`);
    }
    for (const o of only) if (!h.blocks.some((b) => b.code.includes(o))) problems.push(`${file} has no ${o}`);
    return `<p class="include"><code>#include "${esc(name)}"</code></p>${withAbout ? prose(h.about) : ""}${out.join("\n")}`;
  }

  /** Every name of the app API, by header. */
  function allFunctions(ids, toc) {
    const has = api.symbols();
    const out = [];
    const seen = new Set();
    const heading = (id, text) => {
      ids.add(id);
      toc.push({ depth: 2, id, text });
      return `<h2 id="${id}">${esc(text)}</h2>`;
    };
    for (const h of api.headers()) {
      const file = api.headerPath(h);
      if (!file) continue;
      for (const b of api.parse(file).blocks) for (const f of b.functions) seen.add(f);
      out.push(heading(h.replace(/\W/g, "-"), h), reference(file, [], ids, true));
    }
    const rest = [...has.keys()].filter((n) => !seen.has(n));
    const groups = [
      ["LVGL", (n) => n.startsWith("lv_")],
      ["Fonts", (n) => n.startsWith("aether_")],
      ["FreeRTOS", (n) => /^[vxu][A-Z]|^pv|^pc/.test(n)],
      ["ESP-IDF", (n) => /^(esp_|heap_|nvs_)/.test(n)],
      ["Sockets", (n) => n.startsWith("lwip_")],
      ["C library and compiler", () => true],
    ];
    const left = new Set(rest);
    for (const [title, is] of groups) {
      const names = [...left].filter(is);
      names.forEach((n) => left.delete(n));
      if (names.length) out.push(heading(title.toLowerCase().replace(/\W/g, "-"), title), `<p class="names">${names.map((n) => `<code>${esc(n)}</code>`).join(" ")}</p>`);
    }
    return out.join("\n");
  }

  /** A header's comment as text: paragraphs, and what is indented as code. */
  function prose(text) {
    if (!text) return "";
    const inline = (t) =>
      esc(t).replace(/`([^`]+)`/g, "<code>$1</code>").replace(/(^|[\s(])((?:os|lv|board|aether|nvs)_\w+(?:\(\))?|(?:OS|LV|AETHER)_\w+)/g, "$1<code>$2</code>");
    return text
      .split(/\n\s*\n/)
      .map((par) => {
        const lines = par.split("\n");
        if (lines.every((l) => /^\s{3,}/.test(l))) return code_(lines.map((l) => l.replace(/^ {4}/, "")).join("\n"), "c");
        return `<p>${inline(lines.join(" ").replace(/\s+/g, " ").trim())}</p>`;
      })
      .join("");
  }

  /** In a section's index, a list of pages with a line about each is a set of cards. */
  function cards(rel, token, links, refs) {
    const items = token.items.map((it) => /^\[([^\]]+)\]\(([^)\s]+)\)\s+[—–-]\s+([\s\S]+)$/.exec(it.text.trim()));
    if (!items.length || items.some((m) => !m)) return null;
    const html = items.map(([, title, href, text]) => {
      const r = route(rel, href);
      if (r.page) links.add(r.page);
      if (r.page || r.missing) refs.push({ href, page: r.page ?? null, hash: "", missing: r.missing });
      const pic = r.page && picture(r.page);
      return `<a class="card${pic ? " pictured" : ""}${pic?.example ? " part" : pic?.app ? " app" : ""}" href="${esc(r.href)}">${pic ? `<span class="pic"><img src="${pic.src}" alt="" loading="lazy"></span>` : ""}<span class="say"><strong>${esc(title.replace(/`/g, ""))}</strong><span>${new Marked().parseInline(text.replace(/\s+/g, " "))}</span></span></a>`;
    });
    return `<div class="cards">${html.join("")}</div>\n`;
  }

  /** A page's first picture. */
  function picture(page) {
    const m = /!\[[^\]]*\]\(([^)\s]+)\)/.exec(read(page));
    let img = m && repoPath(path.posix.join(path.posix.dirname(page), m[1]));
    // An app's card has the shape of its screen on its side.
    const wide = img?.replace(/-portrait\.png$/, "-landscape.png");
    if (wide && existsSync(path.join(ROOT, wide))) img = wide;
    if (!img || !existsSync(path.join(ROOT, img))) return null;
    assets.add(img);
    return { src: url(img), example: img.startsWith(EXAMPLE_IMG), app: img.includes("images/apps/") };
  }

  /** What an app needs and what it pauses, as chips under its name: the lines
   *  "**Needs:** microSD · GPS" that follow its kind. */
  function facts(rel, html) {
    if (!html.includes('<p class="kind')) return html;
    const line = /<p><strong>(Needs|Optional|Pauses|Can pause):<\/strong> ([\s\S]*?)<\/p>\s*/;
    const rows = new RegExp(`(?:${line.source})+`).exec(html);
    const out = !rows ? "" : [...rows[0].matchAll(new RegExp(line, "g"))].map(([, label, items]) => {
      return `<p><span>${label}</span>${items.split(" · ").map((item) => {
        const name = stripTags(item).trim();
        if (!(name in FACTS)) problems.push(`${rel}: "${name}" is not a chip (FACTS in tools/docs/site.mjs)`);
        const warns = /ause/.test(label) || name === "Wi-Fi off";
        return `<span class="chip${warns ? " warn" : ""}" title="${esc(FACTS[name] ?? "")}">${item}</span>`;
      }).join("")}</p>`;
    }).join("");
    return rows ? html.replace(rows[0], `<div class="facts">${out}</div>\n`) : html;
  }

  /** Splits a page at the headings that are tabs. With no script, it is one page. */
  function tabs(html) {
    const parts = html.split(new RegExp(`(?=<h2 id="(?:${TABS.map((t) => t.toLowerCase().replace(/ /g, "-")).join("|")})")`));
    if (parts.length < 2) return html;
    const head = /^\s*<h1[\s\S]*?<\/h1>(?:\s*<p class="kind[\s\S]*?<\/p>)?(?:\s*<div class="facts[\s\S]*?<\/div>)?/.exec(parts[0])?.[0] ?? "";
    parts[0] = parts[0].slice(head.length);
    const names = ["Overview", ...parts.slice(1).map((p) => stripTags(/<\/a>(.*?)<\/h2>/.exec(p)[1]))];
    return `${head}<div class="tabs" role="tablist" hidden>${names.map((n, i) => `<button role="tab" type="button" id="tab-${i}" aria-controls="panel-${i}" aria-selected="${!i}">${n}</button>`).join("")}</div>${parts
      .map((p, i) => `<section class="panel" id="panel-${i}" role="tabpanel" aria-labelledby="tab-${i}">${p}</section>`)
      .join("")}`;
  }

  /** The bar at the top of every page, the device page's too. */
  function header(active = "") {
    const sec = SECTIONS.find((x) => x.id === active);
    const main = sec?.under ?? active;
    const link = (id, title, href, on) => `<a href="${href}" data-nav="${id}"${on ? ' aria-current="true"' : ""}>${title}</a>`;
    const page = (id) => url(htmlPath(SECTIONS.find((x) => x.id === id).index));
    const dev = SECTIONS.filter((x) => x.id === "developers" || x.under === "developers");
    return `<header class="top">
  <button class="menu" type="button" aria-label="Menu" aria-controls="nav" aria-expanded="false" hidden>☰</button>
  <a class="brand" href="${url("")}"><img class="logo" src="${url("logo.svg")}" alt="" width="28" height="28">Aether</a>
  <nav class="top-links" aria-label="Sections">
    ${link("apps", "Apps", page("apps"), main === "apps")}
    ${link("store", "Store", url("device/#apps"), false)}
    ${link("device", "Device", url("device/#system"), false)}
    ${link("developers", "Developers", page("developers"), main === "developers")}
    ${link("project", "Project", page("project"), main === "project")}
  </nav>
  <div class="search">
    <input id="q" type="search" placeholder="Search  ( / )" autocomplete="off" spellcheck="false" aria-label="Search">
    <div id="results" class="results" hidden></div>
  </div>
  ${repoUrl ? `<a class="gh" href="${esc(repoUrl)}" target="_blank" rel="noopener" aria-label="GitHub repository" title="GitHub">${GITHUB_ICON}</a>` : ""}
  <button id="theme" class="theme" type="button" aria-label="Toggle theme" title="Toggle theme"></button>
</header>${
      main === "developers"
        ? `<nav class="sub-links" aria-label="Developers">${dev.map((x) => link(x.id, x.bar ?? x.title, page(x.id), x.id === active)).join("")}</nav>`
        : ""
    }`;
  }

  function footer() {
    return `<footer class="foot">
  <div class="foot-in">
    <p><strong>Aether</strong> is free software under the
      <a href="${repoUrl ? `${esc(repoUrl)}/blob/${branch}/LICENSE` : "#"}">GNU GPL v3.0</a>.
      An independent project, not affiliated with or endorsed by Meshtastic LLC, LILYGO, Espressif Systems or Flipper Devices Inc.</p>
    <p>Made for the European Union's radio rules. Elsewhere, use it at your own risk:
      <a href="${url("docs/REGIONS.html")}">Regions and radio rules</a>.</p>
    <p class="tm">${esc(TRADEMARKS)}</p>
  </div>
</footer>`;
  }

  function shell({ title, rel, body, bodyClass = "", section = "", description = "" }) {
    return `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${esc(title)}</title>
${description ? `<meta name="description" content="${esc(description)}">` : ""}
<meta property="og:title" content="${esc(title)}">
${description ? `<meta property="og:description" content="${esc(description)}">` : ""}
<link rel="stylesheet" href="${url("static/top.css")}">
<link rel="stylesheet" href="${url("static/style.css")}">
<link rel="icon" href="${url("logo.svg")}" type="image/svg+xml">
<script>try{var t=localStorage.getItem("aether-docs-theme");if(t)document.documentElement.dataset.theme=t}catch(e){}</script>
</head>
<body class="${[bodyClass, section && `in-${section}`].filter(Boolean).join(" ")}" data-path="${esc(rel)}" data-base="${esc(base)}"${live ? ' data-live="1"' : ""}>
${header(section)}
${body}
${footer()}
<script src="${url("static/top.js")}" type="module"></script>
<script src="${url("static/app.js")}" type="module"></script>
</body>
</html>`;
  }

  function page(rel) {
    const section = pages().get(rel) ?? SECTIONS.find((x) => x.id === "project");
    const { body, toc, title, links, ids, refs } = render(rel);
    const navHtml = loadNav(section)
      .map(
        (g) =>
          `${g.part ? `<div class="nav-part">${esc(g.part)}</div>` : ""}<div class="nav-group">${g.title ? `<div class="nav-title">${esc(g.title)}</div>` : ""}<ul>${g.items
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
    // An index whose pages are all cards needs neither menu nor contents beside it.
    const alone = rel === "docs/DEVELOPERS.md" || rel === "docs/apps/README.md";
    const html = shell({
      title: `${title} · Aether`,
      rel,
      section: section.id,
      body: `<div class="layout${alone ? " alone" : ""}">
  ${alone ? "" : `<nav id="nav" class="nav">${navHtml}</nav>`}
  <main class="content">
    <article class="md">${body}</article>
    <div class="meta">${source}</div>
  </main>
  ${alone ? "" : `<aside class="toc">${tocHtml}</aside>`}
</div>`,
    });
    return { html, links, ids, refs };
  }

  /** A "## " section of a document, without its heading. */
  function sectionOf(rel, title) {
    const src = read(rel);
    const at = src.indexOf(`\n## ${title}\n`);
    if (at < 0) problems.push(`${rel} has no "## ${title}"`);
    const rest = src.slice(at + title.length + 5);
    const end = rest.search(/^## /m);
    return end < 0 ? rest : rest.slice(0, end);
  }

  /** The home page. Its region notice and its table of boards are the README's. */
  function home() {
    const { body, links, refs } = render(HOME_SRC, sectionOf(HOME_SRC, "Supported hardware"));
    const region = render(HOME_SRC, sectionOf(HOME_SRC, "Region"));
    for (const l of region.links) links.add(l);
    refs.push(...region.refs);
    const shot = (f, alt, cls = "") => {
      assets.add(`docs/images/${f}`);
      return `<img class="${cls}" src="${url(`docs/images/${f}`)}" alt="${esc(alt)}" loading="lazy">`;
    };
    const part = (n) => {
      assets.add(`${EXAMPLE_IMG}${n}.png`);
      return `<img src="${url(`${EXAMPLE_IMG}${n}.png`)}" alt="" loading="lazy">`;
    };
    const card = (title, text, page) => {
      links.add(page);
      return `<a class="card" href="${url(htmlPath(page))}"><span class="say"><strong>${esc(title)}</strong><span>${esc(text)}</span></span></a>`;
    };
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
      <p class="sub">Meshtastic, offline maps, drones and aircraft, NFC, Sub-GHz, a spectrum analyser and the everyday tools, in six languages.</p>
      <div class="cta">
        <a class="btn primary" href="${url("device/#system")}">Install Aether</a>
        <a class="btn" href="${url("device/#apps")}">Get apps</a>
        <a class="btn" href="${url("docs/DEVELOPERS.html")}">Make an app</a>
      </div>
      <p class="region">Made for the European Union. Elsewhere, <a href="${url("docs/REGIONS.html")}">at your own risk</a>.</p>
    </div>
    <div class="hero-shots">
      ${shot("apps/launcher-portrait.png", "Home screen", "phone")}
      ${shot("apps/meshtastic-portrait.png", "Meshtastic conversations", "phone")}
      ${shot("apps/maps-portrait.png", "Offline map", "phone")}
    </div>
  </div>
</section>
<section class="band">
  <h2>What it does</h2>
  <div class="cards">
    ${card("Off-grid messaging", "A Meshtastic client over LoRa: channels, encrypted messages, nodes and waypoints.", "docs/apps/MESHTASTIC.md")}
    ${card("Offline maps", "Your position, mesh nodes and aircraft over maps kept on the microSD.", "docs/apps/MAPS.md")}
    ${card("Airspace", "Drones by their Remote ID, and aircraft by ADS-B, FLARM, ADS-L and FANET.", "docs/apps/TRAFFIC.md")}
    ${card("NFC and Sub-GHz", "Read, save and replay, with Flipper Zero's file formats.", "docs/apps/NFC.md")}
    ${card("Spectrum", "What fills the air around you, at 2.4 GHz and below 1 GHz.", "docs/apps/ESPECTRO.md")}
    ${card("Safe updates", "Both chips update from the card or the Internet, with a way back if one fails.", "docs/apps/UPDATES.md")}
  </div>
</section>
<section class="band dev">
  <div>
    <h2>Make your own app</h2>
    <p>Design it with the guide, build it with ready-made components and publish it in the Store.</p>
    <a class="btn primary" href="${url("docs/DEVELOPERS.html")}">Go to Developers</a>
  </div>
  <div class="strip">${["tabs", "item", "switch", "chips"].map(part).join("")}</div>
</section>
<section class="band">
  <h2>Region</h2>
  <article class="md">${region.body}</article>
</section>
<section class="band">
  <h2>Supported hardware</h2>
  <article class="md">${body}</article>
</section>
</main>`,
    });
    return { html, links, refs };
  }

  /** Search records: one per heading section of every page, and one per function of the API. */
  function searchIndex() {
    const out = [];
    for (const [rel, section] of pages()) {
      let src;
      try {
        src = readFileSync(path.join(ROOT, rel), "utf8");
      } catch {
        continue;
      }
      const title = titleOf(rel);
      const slug = slugger();
      let cur = { p: htmlPath(rel), s: section.title, t: title, h: "", a: "", x: [] };
      let inCode = false;
      const flush = () => cur.x.length && out.push({ ...cur, x: cur.x.join("\n") });
      for (const line of src.split("\n")) {
        if (/^```/.test(line)) inCode = !inCode;
        const h = !inCode && /^(#{1,6})\s+(.+)$/.exec(line);
        if (h) {
          flush();
          const text = stripTags(new Marked().parseInline(h[2]));
          const id = slug(text);
          cur = { p: htmlPath(rel), s: section.title, t: title, h: h[1].length === 1 ? "" : text, a: h[1].length === 1 ? "" : id, x: [] };
          continue;
        }
        const s = line.replace(/^[#>*\-|\s]+/, "").replace(/[*`]/g, "").replace(/\[([^\]]*)\]\([^)]*\)/g, "$1").trim();
        if (s) cur.x.push(s);
      }
      flush();
    }
    const has = api.symbols();
    for (const h of api.headers()) {
      const file = api.headerPath(h);
      if (!file) continue;
      for (const b of api.parse(file).blocks) {
        for (const f of b.functions.filter((n) => has.has(n)))
          out.push({ p: htmlPath(API_PAGE), s: "SDK", t: h, h: `${f}()`, a: f, x: b.text.split("\n").map((l) => l.trim()).join(" ") });
      }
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

  /** The device page (tools/web/public/index.html) with this site's bar over it. */
  function devicePage(html) {
    return html
      .replace("<!-- site:head -->", `<link rel="stylesheet" href="${url("static/top.css")}">`)
      .replace("<!-- site:top -->", header())
      .replace("<!-- site:script -->", `<script src="${url("static/top.js")}" type="module"></script>`)
      .replace("<body>", `<body data-base="${esc(base)}">`);
  }

  return { pages, orphans, internalRefs, page, home, searchIndex, sourcePage, notFound, devicePage, assets, problems };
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
