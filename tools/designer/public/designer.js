// The page of Aether Designer. One design is open at a time, in `app.design`;
// every change goes through change(), which draws what it touches and saves.
import { advice, centred, counter, generate, LANGS, MAX_BUTTONS, MAX_SCREENS, problems, textObjects, texts, values, written } from "/generate.mjs";

const $ = (s) => document.querySelector(s);
const NAMES = { en: "English", es: "Spanish", fr: "French", de: "German", it: "Italian", pt: "Portuguese" };
const PARTS = { figure: ["Figure", "A big number"], text: ["Text", "Something to read"], button: ["Button", "Does something"], switch: ["Switch", "Yes or no"], slider: ["Slider", "A number by feel"] };
const COLOURS = { Turquoise: "#2dd4bf", Blue: "#38bdf8", Green: "#4ade80", Amber: "#fbbf24", Coral: "#fb7185", Violet: "#a78bfa" };
const CATEGORIES = { utilities: "Utilities", games: "Games", media: "Media" };
// Strokes on a 24 x 24 square.
const ICONS = {
  plus: "M12 5v14M5 12h14", drop: "M12 3c4 5 6 8 6 11a6 6 0 0 1-12 0c0-3 2-6 6-11z", cup: "M6 4h12l-1.600 16H7.600zM6.800 10h10.400",
  check: "M5 12.500l4.500 4.500L19 7.500", star: "M12 4l2.500 5.200 5.700.8-4.100 4 1 5.700-5.100-2.700-5.100 2.700 1-5.700-4.100-4 5.700-.8z",
  heart: "M12 20C5 15 3.500 12 3.500 9a4.300 4.300 0 0 1 8.500-1.200A4.300 4.300 0 0 1 20.500 9c0 3-1.500 6-8.500 11z", book: "M12 7c-2-1.500-5-2-8-2v13c3 0 6 .5 8 2 2-1.500 5-2 8-2V5c-3 0-6 .5-8 2zM12 7v13",
  clock: "M12 4a8 8 0 1 0 0 16 8 8 0 0 0 0-16zM12 8v4.500l3 2", bolt: "M13 3L6 13.500h5L10.500 21 18 10.500h-5z", weight: "M8 12h8M6 7v10M3.500 9.500v5M18 7v10M20.500 9.500v5",
  leaf: "M5 19c0-9 5-14 15-14 0 10-5 15-13 13M5 19l7-7", flag: "M6 21V4h11l-2 4 2 4H6",
};

const app = { list: [], words: {}, design: null, view: "design", screen: 0, item: null, using: false, wide: false, live: null, ask: null, note: null, file: 0, shots: null, busy: "" };
const first = (o) => Object.keys(o)[0];
const clone = (o) => JSON.parse(JSON.stringify(o));
const shownIn = (text) => written(app.design, text);

/** h("p", {class: "dim", onclick}, "text", node, [nodes]) */
function h(tag, props, ...children) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props ?? {})) {
    if (v === undefined || v === null || v === false) continue;
    if (k.startsWith("on")) e.addEventListener(k.slice(2), v);
    else if (k === "style") Object.assign(e.style, v);
    else if (k === "value" || k === "checked") continue;
    else e.setAttribute(k, v === true ? "" : v);
  }
  e.append(...children.flat(9).filter((c) => c !== null && c !== undefined && c !== false));
  // After the children: a select has no value before its options.
  if (props && "value" in props) e.value = props.value;
  if (props?.checked) e.checked = true;
  return e;
}
function svg(d, size, colour) {
  const s = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  for (const [k, v] of Object.entries({ viewBox: "0 0 24 24", width: size, height: size, fill: "none", stroke: colour, "stroke-width": 1.8, "stroke-linecap": "round", "stroke-linejoin": "round", "aria-hidden": "true" })) s.setAttribute(k, v);
  const p = document.createElementNS("http://www.w3.org/2000/svg", "path");
  p.setAttribute("d", d);
  s.append(p);
  return s;
}
const tile = (icon, colour, size) => h("span", { class: "tile", style: { width: `${size}px`, height: `${size}px`, background: colour } }, svg(ICONS[icon] ?? ICONS.plus, size * 0.55, "#fff"));
const field = (label, control, note) => h("label", { class: "field" }, label, control, note);
const input = (value, set, more = {}) => h("input", { value, oninput: (e) => set(e.target.value), ...more });
const choose = (value, options, set, more = {}) => h("select", { onchange: (e) => set(e.target.value), ...more, value }, Object.entries(options).map(([v, name]) => h("option", { value: v }, name)).map((o, i) => { o.value = Object.keys(options)[i]; return o; }));
const on = (fill) => { const n = parseInt(fill.slice(1), 16); return ((n >> 16) * 299 + ((n >> 8) & 255) * 587 + (n & 255) * 114) / 1000 > 140 ? "#04141c" : "#ffffff"; };

// ---------------------------------------------------------------- the server

async function call(path, body) {
  let r;
  try {
    r = await fetch(path, body ? { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) } : undefined);
  } catch {
    throw new Error("The designer is not running any more. Start it again with npm run designer.");
  }
  const answer = await r.json();
  if (!r.ok) throw new Error(answer.error);
  return answer;
}
function say(text) {
  $("#message").textContent = text ?? "";
  $("#message").hidden = !text;
}

/** icon.png: white on transparency, 96 x 96. */
function drawIcon(name) {
  const c = document.createElement("canvas");
  c.width = c.height = 96;
  const g = c.getContext("2d");
  g.scale(4, 4);
  Object.assign(g, { strokeStyle: "#fff", lineWidth: 1.8, lineCap: "round", lineJoin: "round" });
  g.stroke(new Path2D(ICONS[name] ?? ICONS.plus));
  return c.toDataURL("image/png");
}

let timer = 0;
let saving = Promise.resolve();
let unsaved = false;
/** Saves what is there now, after what is already on its way. */
function save() {
  clearTimeout(timer);
  const design = app.design && clone(app.design);
  if (!design || !unsaved) return saving;
  unsaved = false;
  saving = saving.then(async () => {
    try {
      await call("/api/save", { design, icon: drawIcon(design.icon) });
      say();
    } catch (e) {
      unsaved = true;
      say(e.message);
    }
    drawState();
  });
  return saving;
}
function changed() {
  unsaved = true;
  app.shots = null;
  clearTimeout(timer);
  timer = setTimeout(save, 500);
  drawState();
}
addEventListener("beforeunload", (e) => { if (unsaved) { save(); e.preventDefault(); } });

/** Runs `f` on the design and draws: everything, or only what shows it, so that
 *  what is being typed in keeps its place. */
function change(f, typing) {
  f(app.design);
  changed();
  if (typing) { drawDevice(); drawChecks(); } else draw();
}

// ---------------------------------------------------------------- the bar

const SECTIONS = { design: "Design", data: "Data", texts: "Texts", listing: "Listing", code: "Code", try: "Try it" };
function drawTop() {
  const d = app.design;
  const brand = h("button", { class: "brand", onclick: leave, "aria-label": "Aether Designer: all the apps" }, h("img", { class: "logo", src: "/logo.svg", alt: "" }), d ? h("b", { id: "app-name" }, shownIn(d.name)) : "Aether Designer");
  $("#top").replaceChildren(brand, ...(d ? [
    h("nav", { class: "sections", "aria-label": "Sections" }, Object.entries(SECTIONS).map(([k, name]) => h("button", { "aria-current": app.view === k && "page", onclick: () => { app.view = k; stopUsing(); draw(); } }, name))),
    h("span", { class: "state", id: "state", role: "status" }),
  ] : []));
  drawState();
}
function drawState() {
  const s = $("#state");
  if (!s) return;
  const wrong = problems(app.design);
  s.className = wrong.length ? "state bad" : "state";
  s.textContent = wrong.length ? wrong[0] : unsaved ? "Saving…" : `Saved in apps/${app.design.id}`;
}

// ---------------------------------------------------------------- the first page

const slug = (name) => name.normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^[^a-z]+|-+$/g, "").slice(0, 19).replace(/-+$/, "");

function startPage() {
  let own = false;
  const id = h("input", { oninput: () => { own = true; }, autocomplete: "off", spellcheck: "false" });
  const name = h("input", { oninput: () => { if (!own) id.value = slug(name.value); }, autocomplete: "off" });
  const lang = choose("en", NAMES, () => {});
  const create = async (e) => {
    e.preventDefault();
    const design = counter(id.value, name.value.trim(), lang.value);
    const wrong = problems(design);
    if (wrong.length) return say(wrong[0]);
    try {
      await call("/api/save", { design, create: true, icon: drawIcon(design.icon) });
    } catch (x) {
      return say(x.message);
    }
    enter(design);
  };
  const open = async (x) => {
    try {
      enter(await call(`/api/app?id=${encodeURIComponent(x.id)}`));
    } catch (e) {
      say(e.message);
    }
  };
  return h("div", { class: "page" }, h("h1", {}, "Simple apps for Aether, without writing code"), h("div", { class: "start" },
    h("form", { onsubmit: create }, h("h2", {}, "A new app"), h("p", { class: "dim" }, "It starts as a counter: a number, a button that adds and another that starts again. Change it from there."),
      field("Name", name), field("Identifier, which is also its folder", id), field("The language you write its texts in", lang), h("div", {}, h("button", { class: "btn main" }, "Create app"))),
    h("section", {}, h("h2", {}, "Go on with one"), app.list.length ? app.list.map((x) => h("button", { class: "app", disabled: x.edited, onclick: () => open(x) }, tile(x.icon, x.color, 44), h("span", {}, h("strong", {}, x.name), h("span", { class: "dim" }, x.edited ? "Its code was edited by hand: go on with an editor" : `apps/${x.id}`)))) : h("p", { class: "dim" }, "The apps you make here will be listed."))));
}
function enter(design) {
  say();
  Object.assign(app, { design, view: "design", screen: 0, item: null, using: false, live: null, shots: null });
  unsaved = false;
  draw();
}
async function leave() {
  await save();
  if (unsaved) return; // it could not be saved, and the message says why
  app.design = null;
  await load();
}
async function load() {
  try {
    const r = await call("/api/apps");
    app.list = r.apps;
    app.words = r.words;
  } catch (e) {
    say(e.message);
  }
  draw();
}

// ---------------------------------------------------------------- Design

const screen = () => app.design.screens[app.screen];
const item = () => screen().items.find((i) => i.id === app.item);
const ofType = (type) => Object.fromEntries(app.design.data.filter((v) => v.type === type).map((v) => [v.id, v.id]));
/** An identifier nobody has: screens and components share them. */
const fresh = (letter) => {
  const used = new Set(app.design.screens.flatMap((s) => [s.id, ...s.items.map((i) => i.id)]));
  let n = 1;
  while (used.has(letter + n)) n++;
  return letter + n;
};
const freshData = (base) => {
  let id = base;
  for (let n = 2; app.design.data.some((v) => v.id === id); n++) id = `${base}${n}`;
  return id;
};
const inEnglish = (en) => ({ en, [app.design.lang]: en });

function add(type) {
  stopUsing();
  change((d) => {
    const i = { id: fresh("i"), type };
    const kind = type === "switch" ? "yesno" : "number";
    if (type !== "figure") i.text = inEnglish({ text: "Text", button: "Button", switch: "Option", slider: "Amount" }[type]);
    if (type === "button") Object.assign(i, { kind: "normal", action: "none", target: "", ask: false });
    if (["figure", "switch", "slider"].includes(type)) {
      if (!Object.keys(ofType(kind)).length) d.data.push(kind === "number" ? { id: freshData("number"), type: kind, first: 0 } : { id: freshData("option"), type: kind, first: true });
      i.data = first(ofType(kind));
    }
    if (type === "slider") Object.assign(i, { min: 0, max: Math.max(10, d.data.find((v) => v.id === i.data).first) });
    screen().items.push(i);
    app.item = i.id;
  });
}
function addScreen() {
  stopUsing();
  change((d) => {
    d.screens.push({ id: fresh("s"), name: `Screen ${d.screens.length + 1}`, items: [] });
    app.screen = d.screens.length - 1;
    app.item = null;
  });
}
function move(by) {
  const items = screen().items;
  const foot = (i) => i.type === "button";
  const from = items.findIndex((i) => i.id === app.item);
  let to = from + by;
  while (items[to] && foot(items[to]) !== foot(items[from])) to += by;
  if (items[to]) change(() => { [items[from], items[to]] = [items[to], items[from]]; });
}
function removeScreen() {
  change((d) => {
    const [gone] = d.screens.splice(app.screen, 1);
    for (const s of d.screens) for (const i of s.items) if (i.action === "open" && i.target === gone.id) Object.assign(i, { action: "none", target: "" });
    app.screen = 0;
    app.item = null;
  });
}

function designPage() {
  const seg = (name, pressed, go) => h("button", { "aria-pressed": String(pressed), onclick: go }, name);
  const full = screen().items.filter((i) => i.type === "button").length >= MAX_BUTTONS;
  return h("div", { class: "design" },
    h("aside", { class: "left", "aria-label": "Screens and components" },
      h("section", {}, h("h3", {}, "Screens"), app.design.screens.map((s, n) => h("button", { class: "screen", "aria-pressed": String(n === app.screen), onclick: () => { stopUsing(); app.screen = n; app.item = null; draw(); } }, s.name, n === 0 && h("span", { class: "dim" }, "first"))),
        h("button", { class: "btn", disabled: app.design.screens.length >= MAX_SCREENS, onclick: addScreen }, "Add a screen")),
      h("section", {}, h("h3", {}, "Components"), Object.entries(PARTS).map(([type, [name, note]]) => h("button", { class: "part", disabled: type === "button" && full, onclick: () => add(type) }, h("strong", {}, name), h("span", {}, type === "button" && full ? `${MAX_BUTTONS} on a screen at most` : note))))),
    h("section", { class: "middle", "aria-label": "Preview" },
      h("div", { class: "line" }, h("div", { class: "segment" }, seg("Edit", !app.using, () => { stopUsing(); draw(); }), seg("Use", app.using, startUsing)), h("div", { class: "segment" }, seg("Upright", !app.wide, () => { app.wide = false; draw(); }), seg("Sideways", app.wide, () => { app.wide = true; draw(); }))),
      h("div", { id: "device" }),
      h("p", { class: "dim" }, app.using ? "The buttons work. Nothing done here changes the design." : "You choose what there is and its order. Aether sets the sizes, the margins and both orientations.")),
    h("aside", { class: "right", "aria-label": "Properties" }, properties(), h("div", { class: "checks", id: "checks" })));
}

function properties() {
  const d = app.design;
  const i = item();
  const stop = { onsubmit: (e) => e.preventDefault() };
  if (!i) {
    const s = screen();
    return h("form", stop, h("h2", {}, "Screen"), field("Name, which only you see", input(s.name, (v) => change(() => { s.name = v; }, true))),
      app.screen > 0 && h("button", { type: "button", class: "btn bad", onclick: removeScreen }, "Remove this screen"), h("p", { class: "dim" }, "Tap something on the screen to change it."));
  }
  const numbers = ofType("number");
  const later = Object.fromEntries(d.screens.slice(app.screen + 1).map((s) => [s.id, s.name]));
  const actions = { none: "Nothing yet", ...(Object.keys(numbers).length ? { add: "Add 1", subtract: "Take 1 away", zero: "Set to 0" } : {}), ...(Object.keys(later).length || i.action === "open" ? { open: "Open a screen" } : {}) };
  const num = (v) => (v.trim() === "" ? NaN : Number(v));
  return h("form", stop, h("h2", {}, PARTS[i.type][0]),
    i.type !== "figure" && field(i.type === "text" || i.type === "button" ? "Text" : "Name", input(shownIn(i.text), (v) => change(() => { i.text[d.lang] = v; }, true))),
    i.type === "text" && Object.keys(numbers).length > 0 && h("p", { class: "dim" }, "A number in braces shows its value: ", h("code", {}, `{${first(numbers)}}`)),
    ["figure", "switch", "slider"].includes(i.type) && field("Value", choose(i.data, ofType(i.type === "switch" ? "yesno" : "number"), (v) => change(() => { i.data = v; }))),
    i.type === "slider" && [field("Lowest", input(i.min, (v) => change(() => { i.min = num(v); }, true), { type: "number", min: 0 })), field("Highest", input(i.max, (v) => change(() => { i.max = num(v); }, true), { type: "number", min: 1 }))],
    i.type === "button" && [
      field("Importance", choose(i.kind, { main: "Main", normal: "Normal", danger: "Danger" }, (v) => change(() => { i.kind = v; }))),
      field("When tapped", choose(i.action, actions, (v) => change(() => { i.action = v; i.target = v === "open" ? first(later) ?? "" : v === "none" ? "" : numbers[i.target] ?? first(numbers); }))),
      ["add", "subtract", "zero"].includes(i.action) && field("Number", choose(i.target, numbers, (v) => change(() => { i.target = v; }))),
      i.action === "open" && field("Screen", choose(i.target, later, (v) => change(() => { i.target = v; }))),
      h("label", { class: "tick" }, h("input", { type: "checkbox", checked: i.ask, onchange: (e) => change(() => { i.ask = e.target.checked; i.question ??= Object.fromEntries(LANGS.filter((l) => i.text[l]).map((l) => [l, `${l === "es" ? "¿" : ""}${i.text[l]}?`])); }) }), "Ask first"),
      i.ask && field("Question", input(shownIn(i.question), (v) => change(() => { i.question[d.lang] = v; }, true))),
    ],
    h("div", { class: "three" }, h("button", { type: "button", class: "btn", onclick: () => move(-1) }, "Up"), h("button", { type: "button", class: "btn", onclick: () => move(1) }, "Down"),
      h("button", { type: "button", class: "btn bad", onclick: () => change(() => { screen().items = screen().items.filter((x) => x !== i); app.item = null; }) }, "Remove")));
}
const checkList = () => advice(app.design).map((c) => h("div", { class: c.ok ? "" : "bad" }, h("b", {}, c.ok ? "Good" : "Check"), h("span", {}, c.text)));
function drawChecks() {
  $("#checks")?.replaceChildren(h("h3", {}, "Design guide"), ...checkList());
}

// ---- the preview. "Use" keeps its values in app.live and never in the design.

function startUsing() {
  Object.assign(app, { using: true, item: null, screen: 0, ask: null, note: null, live: Object.fromEntries(app.design.data.map((v) => [v.id, v.first])) });
  draw();
}
function stopUsing() {
  if (!app.using) return;
  clearTimeout(app.noteTimer);
  Object.assign(app, { using: false, live: null, ask: null, note: null });
}
const value = (id) => (app.live ? app.live[id] : app.design.data.find((v) => v.id === id)?.first) ?? 0;
const filled = (text) => shownIn(text).replace(/\{([a-z][a-z0-9_]*)\}/g, (m, id) => (app.design.data.some((v) => v.id === id) ? value(id) : m));
function setValue(id, v) {
  const before = app.live[id];
  app.live[id] = v;
  for (const r of app.design.rules) {
    if (r.when === id && before < app.live[r.reaches] && v >= app.live[r.reaches] && (!r.only || app.live[r.only])) {
      app.note = shownIn(r.text);
      clearTimeout(app.noteTimer);
      app.noteTimer = setTimeout(() => { app.note = null; drawDevice(); }, 3500);
    }
  }
}
function act(i) {
  if (i.action === "add") setValue(i.target, Math.min(999999, value(i.target) + 1));
  if (i.action === "subtract") setValue(i.target, Math.max(0, value(i.target) - 1));
  if (i.action === "zero") setValue(i.target, 0);
  if (i.action === "open") app.screen = app.design.screens.findIndex((s) => s.id === i.target);
}

function drawDevice() {
  const box = $("#device");
  if (!box) return;
  const d = app.design;
  const s = screen();
  const tap = (i) => () => {
    if (!app.using) { app.item = i.id; return draw(); }
    if (i.type === "switch") setValue(i.data, !value(i.data));
    if (i.type === "button") { if (i.ask) app.ask = i; else act(i); }
    draw();
  };
  const looks = {
    figure: (i) => h("span", { class: "figure" }, value(i.data)),
    text: (i) => h("span", { class: "text" }, filled(i.text) || " "),
    button: (i) => { const fill = { main: d.color, danger: "#da3633", normal: "#26303b" }[i.kind]; return h("span", { class: "button", style: { background: fill, color: i.kind === "normal" ? "#e6edf3" : on(fill) } }, filled(i.text)); },
    switch: (i) => h("span", { class: "row" }, h("span", {}, filled(i.text)), h("span", { class: value(i.data) ? "knob on" : "knob", style: value(i.data) ? { background: d.color } : {} }, h("i"))),
    slider: (i) => {
      const at = `${Math.min(100, Math.max(0, ((value(i.data) - i.min) / (i.max - i.min || 1)) * 100)) || 0}%`;
      return [h("span", { class: "row" }, h("span", {}, filled(i.text)), h("span", {}, value(i.data))), h("span", { class: "track" }, h("i", { style: { width: "100%" } }), h("i", { style: { width: at, background: d.color } }), h("b", { style: { left: at } }))];
    },
  };
  const one = (i) => {
    if (app.using && i.type === "slider") {
      const range = h("input", { type: "range", min: i.min, max: i.max, "aria-label": filled(i.text) });
      range.value = value(i.data);
      const el = h("div", { class: "item" }, looks.slider(i), range);
      range.addEventListener("input", () => { // the knob moves; the rest waits for the finger
        const at = `${((range.value - i.min) / (i.max - i.min)) * 100}%`;
        el.querySelector(".row").lastChild.textContent = range.value;
        el.querySelectorAll(".track i")[1].style.width = el.querySelector(".track b").style.left = at;
      });
      range.addEventListener("change", () => { setValue(i.data, Number(range.value)); drawDevice(); });
      return el;
    }
    return h("button", { class: app.item === i.id ? "item on" : "item", "data-id": i.id, onclick: tap(i), ...(app.using && i.type === "switch" ? { role: "switch", "aria-checked": String(!!value(i.data)) } : {}) }, looks[i.type](i));
  };
  const body = [];
  for (const i of s.items.filter((x) => x.type !== "button")) {
    if (i.type !== "switch") body.push(one(i));
    else if (body.at(-1)?.className === "card") body.at(-1).append(one(i));
    else body.push(h("div", { class: "card" }, one(i)));
  }
  const foot = s.items.filter((i) => i.type === "button").map(one);
  const back = () => { if (app.using) { app.screen = 0; app.ask = null; draw(); } };
  const focused = document.activeElement?.dataset?.id;
  box.replaceChildren(h("div", { class: app.wide ? "frame wide" : "frame" }, h("div", { class: "device" },
    h("div", { class: "status" }, h("span", {}, "07:38"), h("span", {}, "87%")),
    h("div", { class: "view" }, h("div", { class: centred(s) ? "body centre" : "body" }, body, !s.items.length && h("p", { class: "empty" }, "Nothing here yet. Add a component.")), foot.length > 0 && h("div", { class: "foot" }, foot)),
    h("div", { class: "nav-bar" }, h("button", { "aria-label": "Back", onclick: back }, svg("M15 5l-7 7 7 7", 36, "#e6edf3")), h("button", { "aria-label": "Home", onclick: back }, svg("M5 10l7-6 7 6v10h-5v-6h-4v6H5z", 34, "#e6edf3"))),
    app.note && h("div", { class: "note", role: "status" }, h("small", {}, shownIn(d.name)), app.note),
    app.ask && h("div", { class: "over" }, h("div", { class: "ask", role: "alertdialog", "aria-label": shownIn(app.ask.question) }, h("strong", {}, shownIn(app.ask.question)), h("small", {}, "This cannot be undone."),
      h("div", {}, h("button", { onclick: () => { app.ask = null; draw(); } }, "Cancel"), h("button", { onclick: () => { const i = app.ask; app.ask = null; act(i); draw(); } }, app.ask.action === "zero" ? "Clear" : "Delete")))))));
  if (focused) box.querySelector(`[data-id="${CSS.escape(focused)}"]`)?.focus({ preventScroll: true });
}

// ---------------------------------------------------------------- the other sections

const page = (title, note, ...rest) => h("div", { class: "page" }, h("h1", {}, title), h("p", { class: "dim" }, note), ...rest);
const table = (heads, rows) => h("div", { class: "scroll" }, h("table", {}, h("thead", {}, h("tr", {}, heads.map((t) => h("th", { scope: "col" }, t)))), h("tbody", {}, rows)));

const usedIn = (id) => [
  ...app.design.screens.filter((s) => s.items.some((i) => i.data === id || (i.action !== "open" && i.target === id) || values(shownIn(i.text)).includes(id))).map((s) => s.name),
  ...(app.design.rules.some((r) => [r.when, r.reaches, r.only].includes(id)) ? ["a rule"] : []),
];
function dataPage() {
  const d = app.design;
  const rename = (v, to) => change(() => {
    // Nothing points at a name that is not one yet, or that is taken.
    if (!/^[a-z][a-z0-9_]{0,23}$/.test(to) || d.data.some((x) => x !== v && x.id === to)) return say(`"${to}" cannot be the name of a value: lower-case letters, digits and _, and only once.`);
    say();
    const from = v.id;
    v.id = to;
    for (const s of d.screens) for (const i of s.items) {
      if (i.data === from) i.data = to;
      if (i.action !== "open" && i.target === from) i.target = to;
      for (const l of LANGS) if (i.text?.[l]) i.text[l] = i.text[l].replaceAll(`{${from}}`, `{${to}}`);
    }
    for (const r of d.rules) for (const k of ["when", "reaches", "only"]) if (r[k] === from) r[k] = to;
  });
  const numbers = ofType("number");
  const options = { "": "always", ...Object.fromEntries(Object.keys(ofType("yesno")).map((k) => [k, `only if ${k} is on`])) };
  return page("Data", "What the app remembers. Each value is kept on the card when it changes, and stays when the app is updated. A new name starts from its first value.",
    table(["Name", "What it is", "First value", "Used in", ""], d.data.map((v) => {
      const used = usedIn(v.id);
      return h("tr", {}, h("td", {}, h("input", { value: v.id, "aria-label": "Name", onchange: (e) => rename(v, e.target.value.trim()) })), h("td", {}, v.type === "number" ? "Number" : "Yes or no"),
        h("td", {}, v.type === "number" ? input(v.first, (x) => change(() => { v.first = x.trim() === "" ? NaN : Number(x); }, true), { type: "number", min: 0, "aria-label": `First value of ${v.id}` }) : choose(String(v.first), { true: "Yes", false: "No" }, (x) => change(() => { v.first = x === "true"; }), { "aria-label": `First value of ${v.id}` })),
        h("td", {}, used.join(", ") || "Nothing yet"), h("td", {}, h("button", { class: "btn bad", disabled: used.length > 0, onclick: () => change(() => { d.data = d.data.filter((x) => x !== v); }) }, "Remove")));
    })),
    h("div", { class: "line" }, h("button", { class: "btn", onclick: () => change(() => d.data.push({ id: freshData("number"), type: "number", first: 0 })) }, "Add a number"), h("button", { class: "btn", onclick: () => change(() => d.data.push({ id: freshData("option"), type: "yesno", first: true })) }, "Add a yes or no")),
    h("h2", {}, "Notices"), h("p", { class: "dim" }, "A notification when a number gets to another. Only while the app is open: an app does not run in the background."),
    d.rules.map((r) => h("div", { class: "box" }, h("div", { class: "line" }, "When", h("span", { class: "field" }, choose(r.when, numbers, (v) => change(() => { r.when = v; }), { "aria-label": "Number" })), "gets to", h("span", { class: "field" }, choose(r.reaches, numbers, (v) => change(() => { r.reaches = v; }), { "aria-label": "The number it gets to" })), h("span", { class: "field" }, choose(r.only, options, (v) => change(() => { r.only = v; }), { "aria-label": "Condition" })), "say", h("span", { class: "field" }, input(shownIn(r.text), (v) => change(() => { r.text[d.lang] = v; }, true), { "aria-label": "Message" })),
      h("button", { class: "btn bad", onclick: () => change(() => { d.rules = d.rules.filter((x) => x !== r); }) }, "Remove")))),
    h("div", {}, h("button", { class: "btn", disabled: Object.keys(numbers).length < 2, onclick: () => change(() => { const [a, b] = Object.keys(numbers); d.rules.push({ when: a, reaches: b, only: "", text: inEnglish("Goal reached") }); }) }, "Add a notice"), Object.keys(numbers).length < 2 && h("span", { class: "dim" }, "  It needs two numbers.")));
}

function textsPage() {
  const d = app.design;
  const langs = [d.lang, ...LANGS.filter((l) => l !== d.lang)];
  const same = (a, b) => LANGS.every((l) => (a[l] || "") === (b[l] || ""));
  const rows = [d.name, d.description, ...texts(d, app.words).map((x) => x.text)].map((text, n) => ({ text, all: n < 2 ? [text] : textObjects(d).filter((x) => same(x, text)), shared: n > 1 && Object.hasOwn(app.words, text.en?.trim() || text[d.lang]) }));
  return page("Texts", "They come from the screens. What is missing in a language is read in English.",
    table(langs.map((l) => NAMES[l]), rows.map(({ all, text, shared }) => h("tr", {}, langs.map((l) => h("td", {}, shared && l !== d.lang && l !== "en" ? h("span", { class: "dim" }, "Aether's own") : input(text[l] ?? "", (v) => change(() => { for (const t of all) { if (v) t[l] = v; else delete t[l]; } }, true), { "aria-label": `${shownIn(text)}, in ${NAMES[l]}`, placeholder: "Missing" })))))));
}

function listingPage() {
  const d = app.design;
  const size = (t) => `${new TextEncoder().encode(t ?? "").length}`;
  const count = (key, max) => h("span", { id: `${key}-size` }, `${size(shownIn(d[key]))} of ${max} bytes`);
  const typed = (key, max) => (v) => change(() => { d[key][d.lang] = v; $(`#${key}-size`).textContent = `${size(v)} of ${max} bytes`; if (key === "name") { $("#app-name").textContent = v; $("#home-name").textContent = v; } }, true);
  const description = h("textarea", { rows: 3, oninput: (e) => typed("description", 159)(e.target.value) });
  description.value = shownIn(d.description);
  return page("Listing", "What Home and the Store show before the app is opened.", h("div", { class: "listing" },
    h("div", { class: "form" }, field("Name", input(shownIn(d.name), typed("name", 31)), count("name", 31)), field("Description", description, count("description", 159)),
      field("Category", choose(d.category, CATEGORIES, (v) => change(() => { d.category = v; }))),
      h("div", { class: "field" }, "Icon", h("div", { class: "icons" }, Object.entries(ICONS).map(([name, path]) => h("button", { "aria-label": name, "aria-pressed": String(d.icon === name), onclick: () => change(() => { d.icon = name; }) }, svg(path, 26, "currentColor"))))),
      h("div", { class: "field" }, "Colour", h("div", { class: "colours" }, Object.entries(COLOURS).map(([name, hex]) => h("button", { "aria-label": name, "aria-pressed": String(d.color === hex), style: { background: hex }, onclick: () => change(() => { d.color = hex; }) }))))),
    h("div", { class: "home" }, tile(d.icon, d.color, 96), h("span", { id: "home-name" }, shownIn(d.name)))));
}

function codePage() {
  const wrong = problems(app.design);
  if (wrong.length) return page("Code", "There is no code until this is put right:", h("div", { class: "box" }, wrong.map((t) => h("p", {}, t))));
  const files = Object.entries(generate(app.design, app.words)).sort(([a], [b]) => b.endsWith(".c") - a.endsWith(".c"));
  const now = Math.min(app.file, files.length - 1);
  return page("Code", "Exactly what is in the app's folder. Once you edit it by hand, the designer leaves the app alone and you go on from there.",
    h("div", { class: "sections" }, files.map(([name], n) => h("button", { "aria-current": n === now && "true", onclick: () => { app.file = n; draw(); } }, h("code", {}, name)))), h("pre", { tabindex: 0 }, files[now][1]));
}

function tryPage() {
  const wrong = problems(app.design);
  const job = (name, f) => async () => {
    say();
    app.busy = name;
    draw();
    try {
      await save();
      if (!unsaved) await f({ id: app.design.id, lang: app.design.lang });
    } catch (e) {
      say(e.message);
    }
    app.busy = "";
    draw();
  };
  const off = !!app.busy || wrong.length > 0;
  return page("Try it", "The preview of the design is a drawing. The simulator runs the app's real code.",
    h("div", { class: "box" }, h("h2", {}, "Open it in the simulator"), h("p", { class: "dim" }, "A window with the whole system. The app is on Home, after the built-in ones."),
      h("button", { class: "btn main", disabled: off, onclick: job("open", (b) => call("/api/simulator", b)) }, app.busy === "open" ? "Building…" : "Open the simulator")),
    h("div", { class: "box" }, h("h2", {}, "Real pictures"), h("p", { class: "dim" }, "Its first screen, upright and sideways, as the device draws it."),
      h("button", { class: "btn", disabled: off, onclick: job("shots", async (b) => { app.shots = (await call("/api/pictures", b)).pictures; }) }, app.busy === "shots" ? "Building…" : "Take the pictures"),
      app.shots && h("div", { class: "shots" }, h("img", { src: app.shots[0], width: 284, alt: "The app upright" }), h("img", { src: app.shots[1], width: 568, alt: "The app sideways" }))),
    h("div", { class: "box" }, h("h2", {}, "Before publishing"), h("div", { class: "checks" }, wrong.length ? wrong.map((t) => h("div", { class: "bad" }, h("b", {}, "Fix"), h("span", {}, t))) : checkList()), h("p", { class: "dim" }, "Publishing in the Store is a pull request that somebody reviews: docs/sdk/publish.md.")));
}

// ---------------------------------------------------------------- drawing

function draw() {
  const d = app.design;
  document.title = d ? `${shownIn(d.name)} · Aether Designer` : "Aether Designer";
  drawTop();
  $("#main").replaceChildren(d ? { design: designPage, data: dataPage, texts: textsPage, listing: listingPage, code: codePage, try: tryPage }[app.view]() : startPage());
  drawDevice();
  if (d) drawChecks();
}
load();
