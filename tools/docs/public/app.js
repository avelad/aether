// Aether docs: search, theme, table of contents, copy buttons, live reload.
// Pages arrive rendered (served locally or built for GitHub Pages); this only
// adds behaviour. Search runs here, over search-index.json, in both cases.

const $ = (s, el = document) => el.querySelector(s);
const BASE = document.body.dataset.base || "/";
const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

// ---------------------------------------------------------------- text hints
document.querySelectorAll(".facts li[title], .md strong[title]").forEach((el, i) => {
  const hint = document.createElement("span");
  hint.id = `text-hint-${i}`;
  hint.className = "text-hint";
  hint.setAttribute("role", "tooltip");
  hint.textContent = el.getAttribute("title");
  el.removeAttribute("title");
  el.classList.add("text-help");
  el.tabIndex = 0;
  el.setAttribute("aria-describedby", hint.id);
  el.append(hint);
  el.addEventListener("keydown", (e) => {
    if (e.key === "Escape") el.classList.add("hint-dismissed");
  });
  el.addEventListener("mouseleave", () => el.classList.remove("hint-dismissed"));
  el.addEventListener("blur", () => el.classList.remove("hint-dismissed"));
});

// ---------------------------------------------------------------- theme
const store = {
  get(k) {
    try { return localStorage.getItem(k); } catch { return null; }
  },
  set(k, v) {
    try { localStorage.setItem(k, v); } catch {}
  },
};
function applyTheme(t) {
  if (t) document.documentElement.dataset.theme = t;
  else delete document.documentElement.dataset.theme;
  const dark = t ? t === "dark" : matchMedia("(prefers-color-scheme: dark)").matches;
  $("#theme").textContent = dark ? "☀" : "☾";
}
applyTheme(store.get("aether-docs-theme"));
$("#theme").addEventListener("click", () => {
  const cur = document.documentElement.dataset.theme || (matchMedia("(prefers-color-scheme: dark)").matches ? "dark" : "light");
  const next = cur === "dark" ? "light" : "dark";
  store.set("aether-docs-theme", next);
  applyTheme(next);
});

// ---------------------------------------------------------------- mobile menu
const menu = $(".menu");
if ($("#nav")) {
  menu.addEventListener("click", () => {
    const open = document.body.classList.toggle("nav-open");
    menu.setAttribute("aria-expanded", String(open));
  });
  $("#nav").addEventListener("click", (e) => {
    if (e.target.closest("a")) document.body.classList.remove("nav-open");
  });
} else menu.hidden = true;
$(".nav a.active")?.scrollIntoView({ block: "center" });

// ---------------------------------------------------------------- search
const q = $("#q");
const box = $("#results");
let timer = 0;
let sel = -1;
let index = null;

const fold = (s) => s.normalize("NFD").replace(/\p{M}/gu, "").toLowerCase();

function highlight(text, terms) {
  let out = esc(text);
  for (const t of terms) {
    if (!t) continue;
    const re = new RegExp(`(${t.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")})`, "gi");
    out = out.replace(re, "<mark>$1</mark>");
  }
  return out;
}

async function loadIndex() {
  if (!index)
    index = fetch(`${BASE}search-index.json`)
      .then((r) => r.json())
      .then((recs) => recs.map((r) => ({ ...r, f: fold(`${r.t} ${r.h} ${r.x}`), fh: fold(`${r.t} ${r.h}`) })))
      .catch(() => []);
  return index;
}

/** Sections that contain every term; headings first, then by how often the terms occur. */
function find(recs, text) {
  const terms = fold(text).split(/\s+/).filter(Boolean);
  const hits = [];
  for (const r of recs) {
    if (!terms.every((t) => r.f.includes(t))) continue;
    const inHead = terms.every((t) => r.fh.includes(t));
    let score = inHead ? 1000 : 0;
    for (const t of terms) score += Math.min(20, r.f.split(t).length - 1);
    const line = r.x.split("\n").find((l) => terms.some((t) => fold(l).includes(t))) ?? r.x.split("\n")[0] ?? "";
    hits.push({ r, score, line });
  }
  return hits.sort((a, b) => b.score - a.score).slice(0, 40);
}

async function runSearch() {
  const text = q.value.trim();
  if (text.length < 2) {
    box.hidden = true;
    return;
  }
  const recs = await loadIndex();
  if (q.value.trim() !== text) return;
  const terms = text.split(/\s+/);
  const res = find(recs, text);
  sel = -1;
  box.innerHTML = res.length
    ? res
        .map(
          ({ r, line }) =>
            `<a class="hit" href="${BASE}${encodeURI(r.p)}${r.a ? `#${encodeURIComponent(r.a)}` : ""}">` +
            `<span class="where">${esc(r.t)}${r.h ? ` › ${esc(r.h)}` : ""}</span>` +
            `<span class="snip">${highlight(line.slice(0, 220), terms)}</span></a>`,
        )
        .join("")
    : `<div class="none">Nothing matches “${esc(text)}”.</div>`;
  box.hidden = false;
}

if (q) {
  q.addEventListener("input", () => {
    clearTimeout(timer);
    timer = setTimeout(runSearch, 120);
  });
  q.addEventListener("focus", () => {
    loadIndex();
    if (q.value.trim().length >= 2) box.hidden = false;
  });
  q.addEventListener("keydown", (e) => {
    const hits = [...box.querySelectorAll(".hit")];
    if (e.key === "ArrowDown" || e.key === "ArrowUp") {
      e.preventDefault();
      if (!hits.length) return;
      sel = (sel + (e.key === "ArrowDown" ? 1 : -1) + hits.length) % hits.length;
      hits.forEach((h, i) => h.classList.toggle("sel", i === sel));
      hits[sel].scrollIntoView({ block: "nearest" });
    } else if (e.key === "Enter") {
      const h = hits[sel >= 0 ? sel : 0];
      if (h) location.href = h.href;
    } else if (e.key === "Escape") {
      box.hidden = true;
      q.blur();
    }
  });
  document.addEventListener("click", (e) => {
    if (!e.target.closest(".search")) box.hidden = true;
  });
  document.addEventListener("keydown", (e) => {
    if (e.key === "/" && document.activeElement !== q && !/input|textarea/i.test(document.activeElement?.tagName)) {
      e.preventDefault();
      q.focus();
      q.select();
    }
  });
}

// ---------------------------------------------------------------- copy buttons
document.addEventListener("click", async (e) => {
  const b = e.target.closest(".copy");
  if (!b) return;
  const code = b.parentElement.querySelector("code")?.innerText ?? "";
  try {
    await navigator.clipboard.writeText(code);
    b.textContent = "Copied";
  } catch {
    b.textContent = "Select and copy";
  }
  setTimeout(() => (b.textContent = "Copy"), 1400);
});

// ---------------------------------------------------------------- table of contents: current section
const tocLinks = [...document.querySelectorAll(".toc a")];
if (tocLinks.length && "IntersectionObserver" in window) {
  const byId = new Map(tocLinks.map((a) => [decodeURIComponent(a.hash.slice(1)), a]));
  const heads = [...document.querySelectorAll(".md h2[id], .md h3[id]")];
  const visible = new Set();
  const io = new IntersectionObserver(
    (entries) => {
      for (const en of entries) en.isIntersecting ? visible.add(en.target) : visible.delete(en.target);
      const first = heads.find((h) => visible.has(h));
      if (!first) return;
      tocLinks.forEach((a) => a.classList.remove("on"));
      byId.get(first.id)?.classList.add("on");
    },
    { rootMargin: "-64px 0px -70% 0px" },
  );
  heads.forEach((h) => io.observe(h));
}

// ---------------------------------------------------------------- live reload (local server only)
const here = document.body.dataset.path;
const key = `aether-docs-scroll:${here}`;
try {
  const y = sessionStorage.getItem(key);
  if (y !== null && !location.hash) {
    scrollTo(0, Number(y));
    sessionStorage.removeItem(key);
  }
} catch {}
if (document.body.dataset.live && "EventSource" in window) {
  const ev = new EventSource(`${BASE}api/events`);
  ev.onmessage = (m) => {
    let changed;
    try { changed = JSON.parse(m.data).path; } catch { return; }
    if (changed === here || changed === "docs/README.md") {
      try { sessionStorage.setItem(key, String(scrollY)); } catch {}
      location.reload();
    }
  };
}
