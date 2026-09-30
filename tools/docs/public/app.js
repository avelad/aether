// Aether docs: search, theme, table of contents, copy buttons, live reload.
// Everything is rendered on the server; this only adds behaviour.

const $ = (s, el = document) => el.querySelector(s);
const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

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
menu.addEventListener("click", () => {
  const open = document.body.classList.toggle("nav-open");
  menu.setAttribute("aria-expanded", String(open));
});
$("#nav").addEventListener("click", (e) => {
  if (e.target.closest("a")) document.body.classList.remove("nav-open");
});
$(".nav a.active")?.scrollIntoView({ block: "center" });

// ---------------------------------------------------------------- search
const q = $("#q");
const box = $("#results");
let timer = 0;
let seq = 0;
let sel = -1;

function highlight(text, terms) {
  let out = esc(text);
  for (const t of terms) {
    if (!t) continue;
    const re = new RegExp(`(${t.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")})`, "gi");
    out = out.replace(re, "<mark>$1</mark>");
  }
  return out;
}

async function runSearch() {
  const text = q.value.trim();
  if (text.length < 2) {
    box.hidden = true;
    return;
  }
  const my = ++seq;
  const res = await fetch(`/api/search?q=${encodeURIComponent(text)}`).then((r) => r.json()).catch(() => []);
  if (my !== seq) return;
  const terms = text.split(/\s+/);
  sel = -1;
  box.innerHTML = res.length
    ? res
        .map(
          (r) =>
            `<a class="hit" href="/view/${encodeURI(r.path)}${r.anchor ? `#${encodeURIComponent(r.anchor)}` : ""}">` +
            `<span class="where">${esc(r.title)}${r.heading ? ` › ${esc(r.heading)}` : ""}</span>` +
            `<span class="snip">${highlight(r.snippet, terms)}</span></a>`,
        )
        .join("")
    : `<div class="none">Nothing matches “${esc(text)}”.</div>`;
  box.hidden = false;
}

q.addEventListener("input", () => {
  clearTimeout(timer);
  timer = setTimeout(runSearch, 140);
});
q.addEventListener("focus", () => q.value.trim().length >= 2 && (box.hidden = false));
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

// ---------------------------------------------------------------- live reload
const here = document.body.dataset.path;
const key = `aether-docs-scroll:${here}`;
try {
  const y = sessionStorage.getItem(key);
  if (y !== null && !location.hash) {
    scrollTo(0, Number(y));
    sessionStorage.removeItem(key);
  }
} catch {}
if ("EventSource" in window) {
  const ev = new EventSource("/api/events");
  ev.onmessage = (m) => {
    let changed;
    try { changed = JSON.parse(m.data).path; } catch { return; }
    if (changed === here || changed === "docs/README.md") {
      try { sessionStorage.setItem(key, String(scrollY)); } catch {}
      location.reload();
    }
  };
}
