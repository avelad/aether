// From a design to the files of an app: manifest.json, src/<id>.c and its
// texts. No imports: the server writes what this returns, and the page shows it.
//
// A design is checked before anything is made from it. `problems()` is what
// stops it; `advice()` is what the design guide would say and does not.

export const LANGS = ["en", "es", "fr", "de", "it", "pt"];
export const TYPES = ["figure", "text", "button", "switch", "slider"];
export const MAX_SCREENS = 5;
export const MAX_BUTTONS = 3; // as many as fit one under another, sideways
export const MAX_NUMBER = 999999;
const NUMBER_ACTIONS = ["add", "subtract", "zero"];
const KINDS = ["main", "normal", "danger"];
const ACTIONS = ["none", ...NUMBER_ACTIONS, "open"];
const bytes = (s) => new TextEncoder().encode(s).length;

/** The text in the language it was written in, which every text has. */
export const written = (design, text) => text?.[design.lang] ?? "";
/** What English says; an app without it shows the original. */
export const english = (design, text) => text?.en?.trim() || written(design, text);
/** The names in braces, in order: "{count} of {goal}" -> ["count", "goal"]. */
export const values = (text) => [...(text ?? "").matchAll(/\{([a-z][a-z0-9_]*)\}/g)].map((m) => m[1]);

/** Everything that keeps a design from becoming an app, in words for a person. */
export function problems(d) {
  const out = [];
  if (!d || typeof d !== "object" || d.designer !== 1) return ["This is not a design of this version of the designer."];
  if (!/^[a-z][a-z0-9_-]{1,18}$/.test(d.id ?? "")) out.push("The identifier has 2 to 19 lower-case letters, digits, _ or -, and starts with a letter.");
  if (!/^\d{1,4}\.\d{1,4}\.\d{1,4}$/.test(d.version ?? "")) out.push("The version is three numbers, such as 0.1.0.");
  if (!LANGS.includes(d.lang)) out.push("The language the texts are written in is not one of Aether's.");
  if (!/^#[0-9a-f]{6}$/.test(d.color ?? "")) out.push("The colour is not a colour.");
  if (!/^[a-z]+$/.test(d.category ?? "")) out.push("The app has no category.");
  for (const k of ["data", "screens", "rules"]) if (!Array.isArray(d[k])) return [...out, `The design has no ${k}.`];

  const text = (t, what) => {
    if (!written(d, t).trim()) return void out.push(`${what} has no text.`);
    const want = values(written(d, t)).join();
    for (const l of LANGS) {
      const s = t[l];
      if (s === undefined || s === "") continue;
      if (typeof s !== "string" || /[\u0000-\u001f]/.test(s)) out.push(`${what} is not a line of text in ${l}.`);
      else if (values(s).join() !== want) out.push(`${what} does not show the same values, in the same order, in ${l}.`);
    }
  };
  for (const [k, max] of [["name", 31], ["description", 159]]) {
    text(d[k], `The ${k}`);
    for (const l of LANGS) if (bytes(d[k]?.[l] ?? "") > max) out.push(`The ${k} in ${l} has more than ${max} bytes.`);
  }

  const data = new Map();
  for (const v of d.data) {
    if (!/^[a-z][a-z0-9_]{0,23}$/.test(v.id ?? "")) out.push(`"${v.id}" is not a name for a value: lower-case letters, digits and _, up to 24.`);
    else if (data.has(v.id)) out.push(`Two values are called ${v.id}.`);
    data.set(v.id, v.type);
    const good = v.type === "number" ? Number.isInteger(v.first) && v.first >= 0 && v.first <= MAX_NUMBER : v.type === "yesno" && typeof v.first === "boolean";
    if (!good) out.push(`The first value of ${v.id} is not right for it.`);
  }
  const number = (id) => data.get(id) === "number";
  const shown = (t, what) => {
    for (const id of values(written(d, t))) if (!number(id)) out.push(`${what} shows {${id}}, and there is no number with that name.`);
  };

  if (!d.screens.length || d.screens.length > MAX_SCREENS) out.push(`An app has one to ${MAX_SCREENS} screens.`);
  const ids = new Set();
  const unique = (id) => {
    if (!/^[a-z][a-z0-9]{0,15}$/.test(id ?? "") || ids.has(id)) out.push(`"${id}" is not an identifier of its own.`);
    ids.add(id);
  };
  d.screens.forEach((s, n) => {
    unique(s.id);
    const name = `"${s.name}"`;
    if (typeof s.name !== "string" || !s.name.trim()) out.push("A screen has no name.");
    if (!Array.isArray(s.items)) return void out.push(`${name} has no components.`);
    if (!s.items.length) out.push(`${name} is empty.`);
    if (s.items.filter((i) => i.type === "button").length > MAX_BUTTONS) out.push(`${name} has more than ${MAX_BUTTONS} buttons: they do not fit sideways.`);
    for (const i of s.items) {
      unique(i.id);
      if (!TYPES.includes(i.type)) { out.push(`${name} has a component this designer does not know.`); continue; }
      const what = `A ${i.type} of ${name}`;
      if (i.type !== "figure") { text(i.text, what); shown(i.text, what); }
      if (i.type !== "text" && i.type !== "figure" && values(written(d, i.text)).length) out.push(`${what} has a value in its text. Only a text can show one.`);
      if ((i.type === "figure" || i.type === "slider") && !number(i.data)) out.push(`${what} needs a number.`);
      if (i.type === "switch" && data.get(i.data) !== "yesno") out.push(`${what} needs a yes or no.`);
      if (i.type === "slider" && !(Number.isInteger(i.min) && Number.isInteger(i.max) && i.min >= 0 && i.max <= MAX_NUMBER && i.min < i.max)) out.push(`${what} needs a lowest and a highest number.`);
      else if (i.type === "slider" && number(i.data) && !(d.data.find((v) => v.id === i.data).first >= i.min && d.data.find((v) => v.id === i.data).first <= i.max)) out.push(`${what} starts outside its two ends.`);
      if (i.type === "button") {
        if (!KINDS.includes(i.kind) || !ACTIONS.includes(i.action)) out.push(`${what} does something this designer does not know.`);
        if (i.ask) { text(i.question, `The question of ${what.toLowerCase()}`); if (values(written(d, i.question)).length) out.push(`The question of ${what.toLowerCase()} cannot show a value.`); }
        if (NUMBER_ACTIONS.includes(i.action) && !number(i.target)) out.push(`${what} needs a number to change.`);
        // Only forward: Back is the way home, and a screen is never open twice.
        if (i.action === "open" && d.screens.findIndex((x) => x.id === i.target) <= n) out.push(`${what} can only open a screen that comes after its own.`);
      }
    }
  });
  for (const r of d.rules) {
    if (!number(r.when) || !number(r.reaches) || r.when === r.reaches) out.push("A rule needs two different numbers.");
    if (r.only && data.get(r.only) !== "yesno") out.push("The condition of a rule is a yes or no.");
    text(r.text, "The message of a rule");
    shown(r.text, "The message of a rule");
    if (values(written(d, r.text)).length) out.push("The message of a rule cannot show a value.");
  }
  return [...new Set(out)];
}

const same = (a, b) => LANGS.every((l) => (a[l] || "") === (b[l] || ""));
/** Every text object of a design, also those that say the same. */
export const textObjects = (d) => [
  ...d.screens.flatMap((s) => s.items.flatMap((i) => [...(i.type === "figure" ? [] : [i.text]), ...(i.type === "button" && i.ask ? [i.question] : [])])),
  ...d.rules.map((r) => r.text),
];

/** Every text of the app once: {key, text}. `words` is what the system already
 *  says in six languages, {English: OS_W_x}: those have that key. */
export function texts(d, words = {}) {
  const out = [];
  const keys = new Set();
  const add = (text) => {
    const shared = Object.hasOwn(words, english(d, text)) ? words[english(d, text)] : null;
    if (out.some((x) => same(x.text, text))) return;
    if (shared) return void out.push({ key: shared, text, shared: true });
    const slug = english(d, text).normalize("NFD").replace(/[\u0300-\u036f]/g, "").toUpperCase().replace(/[^A-Z0-9]+/g, "_").replace(/^_+|_+$/g, "").slice(0, 32).replace(/_+$/, "");
    const base = `T_${slug || "TEXT"}${english(d, text).trim().endsWith("?") ? "_ASK" : ""}`;
    let key = base;
    for (let n = 2; keys.has(key); n++) key = `${base}_${n}`;
    keys.add(key);
    out.push({ key, text });
  };
  textObjects(d).forEach(add);
  return out;
}

/** What the guide would say, without stopping anything. {ok, text} each. */
export function advice(d) {
  const mains = d.screens.filter((s) => s.items.filter((i) => i.type === "button" && i.kind === "main").length > 1);
  const idle = d.screens.some((s) => s.items.some((i) => i.type === "button" && i.action === "none"));
  const all = [d.name, d.description, ...texts(d).map((t) => t.text)];
  const missing = all.filter((t) => !t.en?.trim()).length;
  return [
    mains.length ? { ok: false, text: `More than one main button in ${mains.map((s) => s.name).join(", ")}.` } : { ok: true, text: "At most one main button on each screen." },
    idle ? { ok: false, text: "A button does nothing yet." } : { ok: true, text: "Every button does something." },
    missing ? { ok: false, text: missing === 1 ? "1 text is not in English." : `${missing} texts are not in English.` } : { ok: true, text: "Everything is in English." },
  ];
}

const languages = (d, text) => {
  const out = { en: english(d, text) };
  for (const l of LANGS) if (text[l]?.trim()) out[l] = text[l];
  return out;
};
const json = (o) => `${JSON.stringify(o, null, 2)}\n`;
/** As printf reads it: a percent sign is two, and a value is %d. */
const format = (s) => (values(s).length ? s.replace(/%/g, "%%").replace(/\{[a-z][a-z0-9_]*\}/g, "%d") : s);

/** The spelling of the whole system: a straight apostrophe, one-character ellipsis. */
const spelled = (s) => s.trim().replace(/\u2019/g, "'").replace(/\.\.\./g, "\u2026");

// All six files, also an empty one: `npm run lint:ui` reads them all.
function strings(d, words) {
  const table = texts(d, words).filter((x) => !x.shared).sort((a, b) => (a.key < b.key ? -1 : 1));
  return Object.fromEntries(LANGS.map((l) => {
    const rows = table.map(({ key, text }) => [key, l === "en" ? english(d, text) : text[l]?.trim()]).filter(([, s]) => s);
    return [`i18n/T/${l}.json`, json(Object.fromEntries(rows.map(([k, s]) => [k, format(spelled(s))])))];
  }));
}

function source(d, words) {
  const table = texts(d, words);
  const T = (text) => {
    const row = table.find((x) => same(x.text, text));
    return row.shared ? `os_word(${row.key})` : `T(${row.key})`;
  };
  const said = table.some((x) => !x.shared);
  const items = d.screens.flatMap((s) => s.items);
  const has = (type) => items.some((i) => i.type === type);
  const buttons = items.filter((i) => i.type === "button" && i.action !== "none");
  const changing = new Set([...buttons.filter((i) => i.action !== "open").map((i) => i.target), ...items.filter((i) => ["switch", "slider"].includes(i.type)).map((i) => i.data)]);
  const L = [];
  const put = (...lines) => L.push(...lines);
  const headers = ["aether_font.h", "os_appdata.h", "os_box.h", "os_core.h", ...(said ? ["os_i18n.h"] : []), "os_metrics.h"];
  if (buttons.length || has("button")) headers.push("os_button.h");
  if (buttons.some((i) => i.ask)) headers.push("os_confirm.h");
  if (items.some((i) => i.type !== "button" && i.type !== "switch")) headers.push("os_label.h", "os_palette.h");
  if (d.rules.length) headers.push("os_notify.h");
  if (table.some((x) => x.shared)) headers.push("os_words.h");
  if (has("slider")) headers.push("os_slider.h");
  if (has("switch")) headers.push("os_switch.h");
  const accent = has("switch") || has("slider") || items.some((i) => i.kind === "main" && i.type === "button");

  put("/* Made by Aether Designer from design.json. Once this file is edited by hand, the", " * designer leaves it alone. */",
    "#include <stdbool.h>", "#include <stdint.h>", "", '#include "aether/app.h"', ...headers.sort().map((h) => `#include "${h}"`), "");
  if (said) put(`#include "${d.id}_i18n_T.inc" /* made from i18n/T/ */`, "");
  if (accent) put(`#define C_ACCENT 0x${d.color.slice(1)}`, "");
  if (said) put("static const char *T(int id)", "{", "    const char *text = T_STR[os_i18n_lang()][id];", "    return text ? text : T_STR[OS_LANG_EN][id];", "}", "");

  // ---- what the app remembers
  if (d.data.length) {
    put("/* What the app remembers, each in a file of its own on the card. */");
    for (const v of d.data) put(v.type === "number" ? `static int32_t d_${v.id};` : `static bool d_${v.id};`);
    put("", "static int32_t load(const char *name, int32_t first)", "{", "    int32_t value = 0;", "    return os_appdata_read(name, &value, sizeof value) == (int)sizeof value ? value : first;", "}", "");
    if (changing.size) put("static void save(const char *name, int32_t value)", "{", "    os_appdata_write(name, &value, sizeof value);", "}", "");
  }

  // ---- what is on the screens
  put("/* What is on the screens now, or NULL. */", "static bool s_wide;");
  for (const s of d.screens) {
    put(`static lv_obj_t *s_${s.id};`);
    for (const i of s.items) if (live(i)) put(`static lv_obj_t *s_${i.id};`);
  }
  put("");
  const moving = items.filter(live);
  if (moving.length) {
    put("static void refresh(void)", "{");
    for (const i of moving) {
      put(`    if (s_${i.id}) {`);
      if (i.type === "figure") put(`        lv_label_set_text_fmt(s_${i.id}, "%d", (int)d_${i.data});`);
      if (i.type === "text") put(`        lv_label_set_text_fmt(s_${i.id}, ${T(i.text)}, ${values(written(d, i.text)).map((v) => `(int)d_${v}`).join(", ")});`);
      if (i.type === "switch") put(`        if (d_${i.data}) {`, `            lv_obj_add_state(s_${i.id}, LV_STATE_CHECKED);`, "        } else {", `            lv_obj_remove_state(s_${i.id}, LV_STATE_CHECKED);`, "        }");
      if (i.type === "slider") put(`        lv_slider_set_value(s_${i.id}, d_${i.data}, LV_ANIM_OFF);`, `        slider_show(s_${i.id});`);
      put("    }");
    }
    put("}", "");
    if (has("slider")) {
      const at = L.indexOf("static void refresh(void)");
      L.splice(at, 0, "/* The figure beside a slider's name, which is the slider's user data. */", "static void slider_show(lv_obj_t *slider)", "{", '    lv_label_set_text_fmt(lv_obj_get_user_data(slider), "%d", (int)lv_slider_get_value(slider));', "}", "");
    }
  }

  // ---- changing a value
  for (const v of d.data.filter((x) => changing.has(x.id))) {
    const rules = d.rules.filter((r) => r.when === v.id);
    const type = v.type === "number" ? "int32_t" : "bool";
    put(`static void set_${v.id}(${type} value)`, "{");
    if (rules.length) put(`    const int32_t before = d_${v.id};`);
    put(`    d_${v.id} = value;`, `    save("${v.id}", value);`);
    if (moving.length) put("    refresh();");
    for (const r of rules) {
      put(`    if (${r.only ? `d_${r.only} && ` : ""}before < d_${r.reaches} && value >= d_${r.reaches}) {`,
        `        os_notify_post("${d.id}", OS_NOTE_INFO, ${T(r.text)}, NULL);`, "    }");
    }
    put("}", "");
  }

  // ---- events
  const does = (i) => ({
    add: [`if (d_${i.target} < ${MAX_NUMBER}) {`, `    set_${i.target}(d_${i.target} + 1);`, "}"],
    subtract: [`if (d_${i.target} > 0) {`, `    set_${i.target}(d_${i.target} - 1);`, "}"],
    zero: [`set_${i.target}(0);`],
    open: [`os_view_push(&VIEW_${i.target});`],
  })[i.action].map((l) => `    ${l}`);
  const events = (s) => {
    for (const i of s.items) {
      if (i.type === "button" && i.action !== "none") {
        if (i.ask) put(`static void ${i.id}_yes(void *arg)`, "{", "    (void)arg;", ...does(i), "}", "");
        put(`static void ${i.id}_cb(lv_event_t *e)`, "{", "    (void)e;");
        if (i.ask) {
          const verb = i.action === "zero" ? "OS_CONFIRM_CLEAR" : "OS_CONFIRM_DELETE";
          put("    os_confirm(&(os_confirm_t){", `        .question = ${T(i.question)},`, `        .verb = ${verb},`, `        .yes = ${i.id}_yes,`, "    });");
        } else put(...does(i));
        put("}", "");
      }
      if (i.type === "switch") put(`static void ${i.id}_cb(lv_event_t *e)`, "{", `    set_${i.data}(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));`, "}", "");
      if (i.type === "slider") {
        put(`static void ${i.id}_cb(lv_event_t *e)`, "{", "    lv_obj_t *slider = lv_event_get_target(e);", "    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {", "        slider_show(slider);", "    } else {",
          `        set_${i.data}(lv_slider_get_value(slider)); /* the finger is up */`, "    }", "}", "");
      }
    }
  };

  // ---- the arrangement every screen shares
  const figures = d.screens.some(centred);
  put("/* Clears a screen and leaves room for its content, and for its buttons: under it, or", " * beside it when the device is held sideways. */",
    "static lv_obj_t *page_make(lv_obj_t *root)", "{", "    lv_obj_clean(root);", "    s_wide = os_wide();",
    "    lv_obj_t *page = s_wide ? os_row(root, OS_MARGIN) : os_column(root, OS_TOUCH_GAP);",
    "    lv_obj_set_size(page, lv_pct(100), lv_pct(100));", "    lv_obj_set_style_pad_all(page, OS_MARGIN, LV_PART_MAIN);", "    return page;", "}", "");
  put("static lv_obj_t *body_make(lv_obj_t *page)", "{", "    lv_obj_t *body = os_scroller(page, OS_MARGIN);", "    if (s_wide) {", "        lv_obj_set_width(body, 0); /* it grows along the row */", "    } else {",
    "        lv_obj_set_height(body, 0);", "    }", "    return body;", "}", "");
  if (has("button")) put("static lv_obj_t *foot_make(lv_obj_t *page)", "{", "    lv_obj_t *foot = os_column(page, OS_TOUCH_GAP);", "    if (s_wide) {", "        lv_obj_set_width(foot, lv_pct(45));", "    }", "    return foot;", "}", "");
  if (figures) {
    put("/* In the middle when it fits; from the top, to be scrolled, when it does not. */", "static void body_centre(lv_obj_t *page, lv_obj_t *body)", "{", "    lv_obj_update_layout(page);", "    int32_t used = 0;",
      "    for (uint32_t i = 0; i < lv_obj_get_child_count(body); i++) {", "        used += lv_obj_get_height(lv_obj_get_child(body, (int32_t)i)) + OS_MARGIN;", "    }", "    if (used <= lv_obj_get_height(body)) {",
      "        lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);", "    }", "}", "");
  }

  // ---- the screens, the last first: a button only opens one after its own
  const views = [];
  for (const s of [...d.screens].reverse()) {
    events(s);
    draw(s);
    put(`static void ${s.id}_create(lv_obj_t *root)`, "{", `    s_${s.id} = root;`);
    if (s === d.screens[0]) for (const v of d.data) put(v.type === "number" ? `    d_${v.id} = load("${v.id}", ${v.first});` : `    d_${v.id} = load("${v.id}", ${v.first ? 1 : 0}) != 0;`);
    put("    lv_obj_add_event_cb(root, resize_cb, LV_EVENT_SIZE_CHANGED, NULL);", `    ${s.id}_draw();`, "}", "");
    put(`static void ${s.id}_destroy(void)`, "{", `    s_${s.id} = NULL;`, ...s.items.filter(live).map((i) => `    s_${i.id} = NULL;`), "}", "");
    if (s !== d.screens[0]) views.push(s.id), put(`static const os_view_t VIEW_${s.id} = {.on_create = ${s.id}_create, .on_destroy = ${s.id}_destroy};`, "");
  }
  // The turn redraws every screen that is open, so it is declared before them.
  const at = L.indexOf("/* Clears a screen and leaves room for its content, and for its buttons: under it, or");
  L.splice(at, 0, ...d.screens.map((s) => `static void ${s.id}_draw(void);`), "", "static void draw_all(void)", "{", ...d.screens.flatMap((s) => [`    if (s_${s.id}) {`, `        ${s.id}_draw();`, "    }"]), "}", "",
    "static void resize_cb(lv_event_t *e)", "{", "    (void)e;", "    if (os_wide() != s_wide) {", "        os_view_redraw(draw_all); /* once this event has ended */", "    }", "}", "");

  const first = d.screens[0].id;
  // A screen no button opens would be a warning, and nobody would ever see it.
  const reached = new Set(items.filter((i) => i.type === "button" && i.action === "open").map((i) => i.target));
  for (const id of views.filter((v) => !reached.has(v))) put(`LV_UNUSED(VIEW_${id});`);
  put("static const aether_app_t APP = {", "    .api = AETHER_API,", `    .on_create = ${first}_create,`, `    .on_destroy = ${first}_destroy,`, "};", "AETHER_APP(APP)");
  return `${L.join("\n")}\n`;

  function draw(s) {
    const body = s.items.filter((i) => i.type !== "button");
    const foot = s.items.filter((i) => i.type === "button");
    const middle = centred(s);
    put(`static void ${s.id}_draw(void)`, "{", `    lv_obj_t *page = page_make(s_${s.id});`, `    ${body.length ? "lv_obj_t *body = " : ""}body_make(page);`);
    let card = 0;
    body.forEach((i, n) => {
      if (i.type === "figure") put(`    s_${i.id} = os_label(body, "", &aether_display_64, OS_C_TEXT);`);
      if (i.type === "text") {
        const call = `os_label_wrap(body, ${live(i) ? '""' : T(i.text)}, &aether_font_26, ${middle ? "OS_C_DIM" : "OS_C_TEXT"})`;
        if (live(i)) put(`    s_${i.id} = ${call};`);
        else put(middle ? `    lv_obj_t *${i.id} = ${call};` : `    ${call};`);
        if (middle) put(`    lv_obj_set_style_text_align(${live(i) ? "s_" : ""}${i.id}, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);`);
      }
      if (i.type === "switch") {
        if (body[n - 1]?.type !== "switch") put(`    lv_obj_t *card${++card} = os_card(body);`);
        put(`    s_${i.id} = os_switch_row(card${card}, ${T(i.text)}, NULL, d_${i.data}, C_ACCENT, ${i.id}_cb, NULL);`);
      }
      if (i.type === "slider") {
        put(`    lv_obj_t *${i.id} = os_column(body, OS_TOUCH_GAP);`, `    lv_obj_t *${i.id}_row = os_row(${i.id}, OS_TOUCH_GAP);`,
          `    os_fill_width(os_label_wrap(${i.id}_row, ${T(i.text)}, &aether_font_26, OS_C_TEXT));`,
          `    lv_obj_t *${i.id}_value = os_label(${i.id}_row, "", &aether_font_26, OS_C_TEXT);`,
          `    s_${i.id} = os_slider(${i.id}, ${i.min}, ${i.max}, d_${i.data}, C_ACCENT, ${i.id}_cb, NULL);`,
          `    lv_obj_set_user_data(s_${i.id}, ${i.id}_value);`,
          `    lv_obj_add_event_cb(s_${i.id}, ${i.id}_cb, LV_EVENT_RELEASED, NULL);`, `    lv_obj_add_event_cb(s_${i.id}, ${i.id}_cb, LV_EVENT_PRESS_LOST, NULL);`);
      }
    });
    if (foot.length) put("    lv_obj_t *foot = foot_make(page);");
    for (const i of foot) {
      const cb = i.action === "none" ? "NULL" : `${i.id}_cb`;
      if (i.kind === "main") put(`    os_button_main(foot, ${T(i.text)}, C_ACCENT, ${cb}, NULL);`);
      else put(`    os_button${i.kind === "danger" ? "_danger" : ""}(foot, ${T(i.text)}, ${cb}, NULL);`);
    }
    if (s.items.some(live)) put("    refresh();");
    if (middle) put("    body_centre(page, body);");
    put("}", "");
  }
}

/** What refresh() keeps up to date. */
function live(i) {
  return i.type === "figure" || i.type === "switch" || i.type === "slider" || (i.type === "text" && Object.values(i.text).some((t) => values(t).length));
}

/** A screen with a figure is about it: everything goes to the middle. */
export const centred = (s) => s.items.some((i) => i.type === "figure");

/** {path: content} of every text file of the app. Throws on a design with problems. */
export function generate(d, words = {}) {
  const bad = problems(d);
  if (bad.length) throw new Error(bad.join(" "));
  const manifest = { id: d.id, version: d.version, api: "2.0", name: languages(d, d.name), description: languages(d, d.description), color: d.color, category: d.category };
  return { "manifest.json": json(manifest), [`src/${d.id}.c`]: source(d, words), ...strings(d, words) };
}

/** The Counter template, which is what a new app starts from. */
export function counter(id, name, lang) {
  const t = (en, es) => (lang === "es" ? { en, es } : lang === "en" ? { en } : { en, [lang]: en });
  return {
    designer: 1, id, version: "0.1.0", lang,
    name: { en: name, [lang]: name },
    description: t("Counts whatever you want to count.", "Cuenta lo que quieras contar."),
    color: "#2dd4bf", category: "utilities", icon: "plus",
    data: [{ id: "count", type: "number", first: 0 }],
    screens: [{
      id: "s1", name: lang === "es" ? "Contador" : "Counter", items: [
        { id: "i1", type: "figure", data: "count" },
        { id: "i2", type: "text", text: t("times", "veces") },
        { id: "i3", type: "button", kind: "main", text: t("Add one", "Sumar uno"), action: "add", target: "count", ask: false },
        { id: "i4", type: "button", kind: "normal", text: t("Start again", "Empezar de nuevo"), action: "zero", target: "count", ask: true, question: t("Start again?", "¿Empezar de nuevo?") },
      ],
    }],
    rules: [],
  };
}
