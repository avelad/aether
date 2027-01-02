#!/usr/bin/env node
// The rules of docs/components/ that a program can check: no app draws its
// own version of something the system owns. `npm run lint:ui`; CI runs it too.
//
// A line that is right to break a rule says so on itself, or on the line above:
//     /* ui-ok(<rule>): <reason> */
// A whole file that draws with its own colours is in OWN_COLOURS, with why.
import { readdirSync, readFileSync, statSync } from "node:fs";
import { join, relative } from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = join(fileURLToPath(new URL(".", import.meta.url)), "../..");

const OWN_COLOURS = {
  "apps/cheatsheets/src/cs_data.h": "the colours of the things it explains: resistor bands, wires",
  "apps/sky/src/sky_draw.c": "paints the sky and the bodies in it",
  "apps/wmbus/src/wm_drivers.inc": "generated: masks, not colours",
  "components/app_gallery/gallery_image.c": "pixels of a picture",
  "components/app_music/music_ui.inc": "tinted by the record's cover",
  "components/app_nfc/nfc_ndef.c": "bytes of a card, not colours",
  "components/app_nfc/nfc_transit.c": "the colours of the transport cards",
  "components/os_air_marker/os_air_marker.c": "markers read against a map",
  "components/os_appload/appload_mapfile.c": "bytes of a file, not colours",
  "components/os_nowplaying/os_nowplaying.c": "tinted by the record's cover",
};

const walk = (dir) =>
  readdirSync(dir).flatMap((n) => {
    const p = join(dir, n);
    return statSync(p).isDirectory() ? walk(p) : [p];
  });

/** Comments blanked and strings kept, with every line where it was. */
export function stripComments(src) {
  return src.replace(/"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|\/\*[\s\S]*?\*\/|\/\/[^\n]*/g, (m) =>
    m[0] === "/" ? m.replace(/[^\n]/g, " ") : m,
  );
}

export function palette(header) {
  const out = new Map();
  for (const m of header.matchAll(/#define\s+(OS_C_\w+)\s+0x([0-9a-fA-F]{6})\b/g)) {
    out.set(m[2].toLowerCase(), m[1]);
  }
  return out;
}

/** What a call holds, up to its closing bracket, though it takes several lines. */
export function callText(code, i, at) {
  const text = code.slice(i, i + 8).join("\n").slice(at);
  let depth = 0;
  for (const m of text.matchAll(/"(?:\\.|[^"\\])*"|[()]/g)) {
    if (m[0] === "(") depth++;
    else if (m[0] === ")" && --depth === 0) return text.slice(0, m.index + 1);
  }
  return text;
}

/** The function that opens at line `i`, to its closing brace, or nothing. */
export function functionText(code, i) {
  if (!/^static [^;=]*\([^;]*$/.test(code[i])) return;
  const end = code.findIndex((l, k) => k > i && /^}/.test(l));
  return end < 0 ? undefined : code.slice(i, end).join("\n");
}

const inApp = (f) => /^(apps\/|components\/app_)/.test(f);

/** One rule: `find` returns what is wrong with a line, or nothing. */
export const RULES = [
  {
    id: "palette",
    applies: (f) => !(f in OWN_COLOURS) && !f.startsWith("components/os_palette/"),
    find: (line, ctx) => {
      for (const m of line.matchAll(/(?<!&\s*)\b0x([0-9a-fA-F]{6})\b/g)) {
        const name = ctx.palette.get(m[1].toLowerCase());
        if (name && !/\.color\s*=/.test(line)) return `0x${m[1]} is ${name}`;
      }
      if (/lv_color_hex\(\s*0x/.test(line)) return "a colour of the app's own needs a name: #define it, or use OS_C_*";
    },
  },
  {
    id: "figures",
    applies: (f) => !/components\/os_(fmt|signal)\//.test(f),
    // A whole number and its unit read the same in every language; a decimal
    // mark, a percentage and a size do not.
    find: (line) => {
      if (/ESP_LOG|\bLOG\w*\(/.test(line)) return;
      const text = (line.match(/"(?:\\.|[^"\\])*"/g) ?? []).join(" ");
      const m = /%[-+ 0-9*]*(?:\.(?:[1-9]|\*)f ?(dBm?|[kMG]?Hz|k?m|°C)|[dulz]+ ?(%%|[kKMG]i?B))(?![\w])/.exec(text);
      if (m) return `${(m[1] ?? m[2]).replace("%%", "%")} is written by os_fmt`;
    },
  },
  {
    id: "volume",
    applies: (f) => inApp(f) && !f.startsWith("components/app_settings/"),
    find: (line) => (/\bos_(volume|audio)_\w*(set|step|mute)\w*volume|\bos_volume_\w*(set|step|show)\w*\(|\bos_audio_set_volume\(/.test(line)
      ? "the volume belongs to the person: no app changes it" : undefined),
  },
  {
    id: "tabs",
    applies: () => true,
    find: (line) => (/\blv_tabview_/.test(line) ? "sections are os_tabs()" : undefined),
  },
  {
    id: "chips",
    applies: (f) => !f.startsWith("components/os_chips/"),
    find: (line) => (/set_style_radius\([^;]*OS_CHIP_H/.test(line) ? "a pill to choose with is os_chip()" : undefined),
  },
  {
    id: "signal",
    applies: (f) => !/components\/os_(signal|core)\//.test(f),
    find: (line) => (/\b\w*rssi\w*\s*(?:>=?|<=?)\s*-\d+\s*\?\s*(?:OS_C_|0x)/i.test(line)
      ? "the colour of a signal is os_signal's" : undefined),
  },
  {
    id: "loading",
    applies: (f) => !f.startsWith("components/os_loading/"),
    find: (line) => {
      if (/\blv_spinner_/.test(line)) return "waiting is os_loading()";
      if (/\bos_empty\([^;]*\b\w+_(LOADING|SEARCHING|CHECKING)\b/.test(line)) return "a wait is os_loading_page(), not an empty list";
    },
  },
  {
    id: "names",
    applies: (f) => !f.startsWith("components/os_label/"),
    find: (line) => (/\bLV_LABEL_LONG_(MODE_)?(DOTS?|SCROLL(_CIRCULAR)?)\b/.test(line)
      ? "a name is os_label_scroll(), a glimpse os_label_cut()" : undefined),
  },
  {
    id: "empty",
    applies: (f) => inApp(f),
    // One left by a filter, or by a read that failed, has the way out as its button.
    find: (line, ctx, code, i) => {
      const m = /\bos_empty\(/.exec(line);
      if (!m || /\bos_chip_(filter_clear|retry)\(/.test(line)) return;
      if (/,\s*NULL\s*\)$/.test(callText(code, i, m.index))) return "an empty list says why, or what to do about it";
    },
  },
  {
    id: "pieces",
    applies: (f) => !/components\/os_(box|label)\//.test(f),
    // A function that only makes a label, or a container with nothing of its
    // own, and hands it back. One that adds a row's worth of work is longer.
    find: (line, ctx, code, i) => {
      const body = /^static lv_obj_t \*/.test(line) && functionText(code, i);
      if (!body || !/\breturn \w+;/.test(body)) return;
      if (/add_event_cb\(|border_width\(\w+, [^0]/.test(body)) return;
      const calls = (body.match(/;/g) ?? []).length;
      if (calls <= 9 && /lv_label_create\(/.test(body) && ["lv_label_set_text(", "_text_font(", "_text_color("].every((c) => body.includes(c))) {
        return "a text is os_label() or os_label_wrap()";
      }
      if (calls <= 14 && /lv_obj_create\(/.test(body) && /remove_style_all\(|bg_opa\(\w+, LV_OPA_TRANSP/.test(body)) {
        return "a container is os_box(), os_flex(), os_column() or os_row()";
      }
    },
  },
  {
    id: "cards",
    applies: inApp,
    // 16 is a card's own corner; a circle and a square are not cards.
    find: (line, ctx, code, i) => {
      const why = "a card is os_card() or os_card_rows(), an object that looks like one os_card_ground()";
      const fill = /\bos_box_fill\([^;]*\bOS_C_CARD, (\d+)\)/.exec(line);
      if (fill) return ["0", "16"].includes(fill[1]) ? undefined : why;
      const [, o, colour] = /set_style_bg_color\(([\w>.-]+), lv_color_hex\(OS_C_(CARD|(?:GOOD|WARN|BAD)_DIM)\)/.exec(line) ?? [];
      if (!o) return;
      const round = (l) => l.includes(`set_style_radius(${o}, `) && !/, (?:0|LV_RADIUS_CIRCLE|[^,]*\/ 2),/.test(l);
      if (code.slice(Math.max(0, i - 6), i + 9).some(round)) return colour === "CARD" ? why : "what happened, in its colour, is os_notice()";
    },
  },
  {
    id: "buttons",
    applies: inApp,
    find: (line) => {
      if (/\blv_button_create\(/.test(line)) return "a button is os_button() and its family, one with its own inside os_button_bare()";
      if (/\blv_switch_create\(/.test(line)) return "a switch is os_switch_row(), or os_switch_in() a row";
    },
  },
  {
    id: "fields",
    applies: inApp,
    find: (line) => {
      if (/\blv_textarea_create\(/.test(line)) return "a text field is os_field(), one that searches os_search()";
      if (/\blv_dropdown_create\(/.test(line)) return "a list of values that drops down is os_dropdown()";
      if (/\blv_slider_create\(/.test(line)) return "a quantity to drag is os_slider()";
    },
  },
  {
    id: "wide",
    applies: (f) => !/components\/os_(box|metrics|ui)\//.test(f),
    find: (line) => (/\blv_display_get_horizontal_resolution\(NULL\)\s*>=?\s*lv_display_get_vertical_resolution\(NULL\)/.test(line)
      ? "whether the screen is sideways is os_wide()" : undefined),
  },
  {
    id: "copy",
    applies: (f) => !/components\/os_(copy|clipboard|input|field)\//.test(f),
    find: (line) => (/\bos_clipboard_set\(/.test(line) ? "a copy says so: os_copy(), or os_copy_on_hold() a value" : undefined),
  },
  {
    id: "touch",
    applies: () => true,
    // LVGL scrolls only what a press lands on, and it does not land on these.
    find: (line, ctx, code, i) => {
      const name = /([\w>.-]+) = os_(?:box|box_fill|flex|column|row|card)\(/.exec(line)?.[1];
      if (!name) return;
      const end = code.findIndex((l, k) => k > i && (/^}/.test(l) || l.includes(`${name} = `)));
      const rest = code.slice(i + 1, end < 0 ? undefined : end);
      const has = (call) => rest.some((l) => l.includes(`${call}(${name}, true)`));
      if (has("lv_obj_set_scrollable") && !has("lv_obj_set_clickable")) return `${name} scrolls but no finger can hit it: os_scroller(), or lv_obj_set_clickable()`;
    },
  },
  {
    id: "confirm",
    applies: (f) => inApp(f) && !f.endsWith(".h"),
    find: (line) => (/_(DELETE|FORGET|REMOVE|ERASE|CLEAR)\w*_(QUESTION|CONFIRM|ASK|Q)\b/.test(line) && !/\.question\s*=|\w+_ask\(/.test(line)
      ? "what cannot be brought back is asked with os_confirm()" : undefined),
  },
];

export function checkSource(file, src, ctx) {
  const raw = src.split("\n");
  const code = stripComments(src).split("\n");
  const out = [];
  for (const rule of RULES) {
    if (!rule.applies(file)) continue;
    code.forEach((line, i) => {
      const why = rule.find(line, ctx, code, i);
      if (!why) return;
      const ok = new RegExp(`ui-ok\\(${rule.id}\\): (?!\\*/)\\S`);
      if (ok.test(raw[i]) || (i > 0 && ok.test(raw[i - 1]))) return;
      out.push({ file, line: i + 1, rule: rule.id, why });
    });
  }
  return out;
}

/** The names of a string table that no source of its component uses. */
export function unusedStrings(table, sources) {
  const words = new Set(sources.join("\n").match(/\b[A-Z][A-Z0-9_]+\b/g) ?? []);
  // T_DAY_0 in a source stands for T_DAY_1, T_DAY_2...: the code counts from it.
  const first = (k) => [k.replace(/\d+$/, "0"), k.replace(/\d+$/, "01")].some((f) => f !== k && words.has(f));
  return Object.keys(table).filter((k) => !words.has(k) && !(/_\d+$/.test(k) && first(k)));
}

/** The texts of a table that os_words already has, by key. */
export function sharedWords(table, shared) {
  const by = new Map(Object.entries(shared).map(([k, v]) => [v, k]));
  return Object.entries(table).filter(([, v]) => by.has(v)).map(([k, v]) => `${k}: "${v}" is os_word(${by.get(v)})`);
}

/** What a table says that the glossary or the spelling rules do not. */
export function wordErrors(tables, glossary) {
  const out = [];
  for (const [lang, table] of Object.entries(tables)) {
    for (const [key, text] of Object.entries(table)) {
      if (/[\u2019]/.test(text)) out.push(`${lang} ${key}: the apostrophe is the straight one`);
      if (text.includes("...")) out.push(`${lang} ${key}: the ellipsis is one character, …`);
      const term = glossary[tables.en?.[key]]?.[lang];
      if (term && term !== text) out.push(`${lang} ${key}: "${tables.en[key]}" is "${term}", not "${text}"`);
    }
  }
  return out;
}

function main() {
  const glossary = JSON.parse(readFileSync(join(ROOT, "tools/ci/glossary.json"), "utf8"));
  const ctx = { palette: palette(readFileSync(join(ROOT, "components/os_palette/include/os_palette.h"), "utf8")) };
  const shared = JSON.parse(readFileSync(join(ROOT, "components/os_words/i18n/OS_W/en.json"), "utf8"));
  const homes = [
    ...readdirSync(join(ROOT, "components")).filter((n) => /^(app|os)_/.test(n)).map((n) => `components/${n}`),
    ...readdirSync(join(ROOT, "apps")).filter((n) => statSync(join(ROOT, "apps", n)).isDirectory()).map((n) => `apps/${n}`),
  ];
  const found = [];
  for (const home of homes) {
    const files = walk(join(ROOT, home));
    const sources = files.filter((f) => /\.(c|h|inc|cpp)$/.test(f));
    const texts = sources.map((f) => readFileSync(f, "utf8"));
    sources.forEach((f, i) => found.push(...checkSource(relative(ROOT, f), texts[i], ctx)));
    for (const t of files.filter((f) => /\/i18n\/(?:[^/]+\/)?en\.json$/.test(f))) {
      for (const k of unusedStrings(JSON.parse(readFileSync(t, "utf8")), texts)) {
        found.push({ file: relative(ROOT, t), line: 1, rule: "strings", why: `${k} is not used` });
      }
      if (!home.endsWith("/os_words")) {
        for (const why of sharedWords(JSON.parse(readFileSync(t, "utf8")), shared)) {
          found.push({ file: relative(ROOT, t), line: 1, rule: "shared", why });
        }
      }
      const tables = Object.fromEntries(
        ["en", "es", "fr", "de", "it", "pt"].map((l) => [l, JSON.parse(readFileSync(t.replace(/en\.json$/, `${l}.json`), "utf8"))]),
      );
      for (const why of wordErrors(tables, glossary)) {
        found.push({ file: relative(ROOT, t), line: 1, rule: "words", why });
      }
    }
  }
  for (const f of found) console.log(`${f.file}:${f.line}: [${f.rule}] ${f.why}`);
  console.log(found.length ? `check-ui: ${found.length} to fix (docs/BUILT-IN-APPS.md)` : "check-ui: ok");
  process.exit(found.length ? 1 : 0);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) main();
