// What a page of the site adds to the bar's top.js: tabs, contents, copy
// buttons, and reloading when its file changes (served locally).

const $ = (s, el = document) => el.querySelector(s);
const BASE = document.body.dataset.base || "/";

// ---------------------------------------------------------------- tabs
const tablist = $(".tabs");
if (tablist) {
  const tabs = [...tablist.children];
  const panels = [...document.querySelectorAll(".panel")];
  const show = (n) => {
    tabs.forEach((t, i) => {
      t.setAttribute("aria-selected", String(i === n));
      t.tabIndex = i === n ? 0 : -1;
    });
    panels.forEach((p, i) => (p.hidden = i !== n));
    // The contents beside the page are those of the tab in view.
    for (const a of document.querySelectorAll(".toc a"))
      a.parentElement.hidden = !panels[n].contains(document.getElementById(decodeURIComponent(a.hash.slice(1))));
  };
  const fromHash = () => {
    const target = location.hash && document.getElementById(decodeURIComponent(location.hash.slice(1)));
    const n = target ? panels.findIndex((p) => p.contains(target)) : 0;
    show(Math.max(0, n));
    if (target && n > 0) target.scrollIntoView();
  };
  tablist.addEventListener("click", (e) => {
    const n = tabs.indexOf(e.target.closest("[role=tab]"));
    if (n < 0) return;
    show(n);
    history.replaceState(null, "", n ? `#${panels[n].querySelector("h2").id}` : location.pathname);
  });
  tablist.addEventListener("keydown", (e) => {
    const step = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
    if (!step) return;
    const n = (tabs.indexOf(document.activeElement) + step + tabs.length) % tabs.length;
    show(n);
    tabs[n].focus();
  });
  tablist.hidden = false;
  addEventListener("hashchange", fromHash);
  fromHash();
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
