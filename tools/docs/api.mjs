// The API reference, read from the headers an app includes: what a header says
// about itself, and each of its declarations with the comment over it. The
// pages show it as it is in the code, so there is no second copy to keep.
//
// A header is read in blocks, parted by blank lines: a comment, and the
// declarations under it. A file that breaks that shape loses text here, never
// silently: a function of the app API that no block has makes `missing()` name it.

import { existsSync, readFileSync, readdirSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const read = (p) => readFileSync(path.join(ROOT, p), "utf8");

/** The app API: name -> the version that added it (sdk/api_symbols.csv). */
export function symbols() {
  const out = new Map();
  for (const line of read("sdk/api_symbols.csv").split("\n")) {
    const m = /^([A-Za-z_]\w*),(\d+\.\d+)/.exec(line);
    if (m) out.set(m[1], m[2]);
  }
  return out;
}

/** Where a header of sdk/headers.txt is in the repository, or null when it is not ours. */
export function headerPath(name) {
  if (name.startsWith("aether/")) return `sdk/include/${name}`;
  for (const c of readdirSync(path.join(ROOT, "components"))) {
    const p = `components/${c}/include/${name}`;
    if (existsSync(path.join(ROOT, p))) return p;
  }
  return null;
}

/** The headers an app may include, in the order of sdk/headers.txt. */
export function headers() {
  return read("sdk/headers.txt").split("\n").map((l) => l.trim()).filter((l) => l && !l.startsWith("#"));
}

/** A C comment's text without its frame. */
const comment = (c) =>
  c.replace(/^\s*\/\*+[ ]?/, "").replace(/\s*\*\/\s*$/, "").split("\n").map((l) => l.replace(/^\s*\* ?/, "").trimEnd()).join("\n").trim();

/** The functions a piece of a header declares. */
function functionsIn(code) {
  const flat = code.replace(/\/\*[\s\S]*?\*\//g, " ").replace(/\{[\s\S]*?\n\}/g, ";");
  if (/^\s*(typedef|#define)/.test(flat) && !/\)\s*;/.test(flat.replace(/\([^()]*\*\w*\)\s*\([^()]*\)/g, ""))) return [];
  return [...flat.matchAll(/(?:^|[;\s*])([a-z_]\w*)\s*\((?!\*)[^;{]*\)\s*(?:__attribute__\s*\(\(.*?\)\)\s*)?;/g)].map((m) => m[1]);
}

/** {about, blocks: [{text, code, functions}]} of a header. */
export function parse(rel) {
  let src = read(rel).replace(/\r/g, "");
  let about = "";
  const first = /^\s*\/\*[\s\S]*?\*\//.exec(src);
  if (first) {
    about = comment(first[0]).replace(/^[\w./]+ — /, "");
    src = src.slice(first[0].length);
  }
  src = src
    .replace(/#ifdef __cplusplus[\s\S]*?#endif/g, "")
    .replace(/^#(pragma|include|if|ifdef|ifndef|else|elif|endif)\b.*$/gm, "")
    .replace(/^\s*\/[/*]\s*NOLINT.*$/gm, "");
  const blocks = [];
  let cur = [];
  let depth = 0;
  let inComment = false;
  const flush = () => {
    const text = cur.join("\n").trim();
    cur = [];
    if (!text) return;
    const c = /^\/\*[\s\S]*?\*\//.exec(text);
    const code = (c ? text.slice(c[0].length) : text).trim();
    // An inline function shows its signature: the body is not the interface.
    const shown = code.replace(/^((?:static )?inline [^{]*?)\s*\n?\{[\s\S]*?\n\}/gm, "$1;");
    blocks.push({ text: c ? comment(c[0]) : "", code: shown, functions: functionsIn(shown) });
  };
  for (const line of src.split("\n")) {
    if (!line.trim() && !depth && !inComment) {
      flush();
      continue;
    }
    cur.push(line);
    const bare = line.replace(/\/\*.*?\*\//g, "");
    if (bare.includes("/*")) inComment = true;
    if (bare.includes("*/")) inComment = false;
    if (!inComment) depth += (bare.match(/\{/g) ?? []).length - (bare.match(/\}/g) ?? []).length;
  }
  flush();
  // A comment alone is about the block after it.
  for (let i = 0; i < blocks.length - 1; i++) {
    if (!blocks[i].code) {
      blocks[i + 1].text = [blocks[i].text, blocks[i + 1].text].filter(Boolean).join("\n\n");
      blocks[i].drop = true;
    }
  }
  return { about, blocks: blocks.filter((b) => !b.drop && b.code) };
}

/** The API names no header block declares: LVGL's, the C library's, and ours if a header is not read well. */
export function missing() {
  const seen = new Set();
  for (const h of headers()) {
    const p = headerPath(h);
    if (p) for (const b of parse(p).blocks) for (const f of b.functions) seen.add(f);
  }
  return [...symbols().keys()].filter((s) => !seen.has(s));
}

let callable = null;
/** What a piece of code for an app calls that the app API does not have. A
 *  function the code defines itself, and one a header has whole, are fine. */
export function outside(code) {
  if (!callable) {
    callable = new Set(symbols().keys());
    for (const p of [...headers().map(headerPath), "sdk/lib/mqtt/mqtt.h"]) {
      if (!p) continue;
      for (const m of read(p).matchAll(/^(?:static inline [^(]*?|#define\s+)(\w+)\(/gm)) callable.add(m[1]);
      if (p.startsWith("sdk/lib/")) for (const m of read(p).matchAll(/\b(mqtt_\w+)\(/g)) callable.add(m[1]);
    }
  }
  const bare = code.replace(/\/\*[\s\S]*?\*\/|"(?:\\.|[^"\\])*"/g, " ");
  const used = [...bare.matchAll(/\b((?:os|lv|board|mqtt|esp|nvs)_\w+)\s*\(|&(aether_\w+)\b/g)].map((m) => m[1] ?? m[2]);
  return [...new Set(used)].filter((n) => !callable.has(n));
}
