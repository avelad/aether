// The store's catalogue: every .aeapp in a directory, described in
// catalog.json, with each icon beside it (docs/FILE-SERVICE.md §7).
//
//   {
//     "format": 1,
//     "trusted": ["<hex key>", …],      the keys the firmware trusts
//     "categories": ["games", …],        the shelves, in order (sdk/categories.txt)
//     "apps": [{ "id", "version", "api", "name", "description", "color", "category",
//                "requires", "uses", "file", "icon", "size", "sha256", "iconSize",
//                "iconSha256", "signer" }, …]
//   }
//
// "file" and "icon" are relative to catalog.json. One package per id: the
// newest version wins. catalog.txt beside it says the same for the device
// (catalogText()).

import { createHash } from "node:crypto";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import * as aeapp from "./public/store/aeapp.js";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const TRUSTED = path.join(ROOT, "components", "os_appload", "trusted_keys.txt");
const CATEGORIES = path.join(ROOT, "sdk", "categories.txt");

/** The store's category ids, in the order it shows them (sdk/categories.txt). */
export function categories() {
  return readFileSync(CATEGORIES, "utf8").split("\n").map((l) => l.trim()).filter((l) => l && !l.startsWith("#"));
}

export function trustedKeys() {
  return readFileSync(TRUSTED, "utf8")
    .split("\n")
    .map((l) => l.replace(/#.*/, "").trim())
    .filter((l) => /^[0-9a-f]{64}$/.test(l));
}

/**
 * {catalog, files}: the catalogue for the packages in `dir`, and every file
 * it names as {rel: Buffer}. An absent or empty directory is an empty
 * catalogue.
 */
export function buildCatalog(dir) {
  const found = new Map();
  for (const name of existsSync(dir) ? readdirSync(dir).sort() : []) {
    if (!name.endsWith(".aeapp")) continue;
    const bytes = readFileSync(path.join(dir, name));
    let pkg;
    try {
      pkg = aeapp.read(new Uint8Array(bytes));
    } catch (e) {
      console.warn(`${name}: ${e.message}; left out of the catalogue`);
      continue;
    }
    const m = pkg.manifest;
    const prev = found.get(m.id);
    if (prev && aeapp.compareVersions(prev.pkg.manifest.version, m.version) >= 0) continue;
    found.set(m.id, { pkg, bytes });
  }
  const files = {};
  const apps = [];
  for (const [id, { pkg, bytes }] of [...found].sort(([a], [b]) => a.localeCompare(b))) {
    const m = pkg.manifest;
    const file = `apps/${id}.aeapp`;
    files[file] = bytes;
    let icon = null;
    let iconBytes = null;
    if (pkg.icon) {
      icon = `apps/${id}.png`;
      iconBytes = Buffer.from(pkg.icon);
      files[icon] = iconBytes;
    }
    apps.push({
      id, version: m.version, api: m.api, name: m.name, description: m.description ?? null,
      color: m.color ?? null, category: m.category ?? null, requires: m.requires ?? [], uses: m.uses ?? [], file, icon,
      size: bytes.length, sha256: sha256(bytes),
      iconSize: iconBytes ? iconBytes.length : null, iconSha256: iconBytes ? sha256(iconBytes) : null,
      signer: pkg.signer,
    });
  }
  return { catalog: { format: 1, trusted: trustedKeys(), categories: categories(), apps }, files };
}

function sha256(bytes) {
  return createHash("sha256").update(bytes).digest("hex");
}

/** One line of catalog.txt's value: no line breaks, no surrounding space. */
function flat(v) {
  return String(v).replace(/[\r\n]+/g, " ").trim();
}

/**
 * The catalogue as the device reads it (components/store_catalog): one
 * key=value a line, like update.txt, so the firmware needs no JSON parser.
 *
 *   format=1
 *   categories=games,utilities,...
 *   <id>.version=1.1.0         an app's lines, all prefixed with its id, in
 *   <id>.api=1.0               the catalogue's order
 *   <id>.name=Walkie           a plain name, or one line per language:
 *   <id>.name.es=Walkie        <id>.name.<lang>, likewise <id>.desc
 *   <id>.color=#ff9f0a
 *   <id>.category=radio
 *   <id>.requires=lr2021,audio
 *   <id>.uses=gps,internet            what it does more with, but opens without
 *   <id>.file=apps/walkie.aeapp       relative to catalog.txt
 *   <id>.size=106496
 *   <id>.sha256=<64 hex>
 *   <id>.icon=apps/walkie.png         with icon_size and icon_sha256
 */
export function catalogText(catalog) {
  const out = ["format=1", `categories=${catalog.categories.join(",")}`];
  const text = (id, key, v) => {
    if (v == null) return;
    if (typeof v === "string") out.push(`${id}.${key}=${flat(v)}`);
    else for (const [lang, s] of Object.entries(v)) out.push(`${id}.${key}.${lang}=${flat(s)}`);
  };
  for (const a of catalog.apps) {
    out.push(`${a.id}.version=${a.version}`, `${a.id}.api=${a.api}`);
    text(a.id, "name", a.name);
    text(a.id, "desc", a.description);
    if (a.color) out.push(`${a.id}.color=${a.color}`);
    if (a.category) out.push(`${a.id}.category=${a.category}`);
    if (a.requires.length) out.push(`${a.id}.requires=${a.requires.join(",")}`);
    if (a.uses.length) out.push(`${a.id}.uses=${a.uses.join(",")}`);
    out.push(`${a.id}.file=${a.file}`, `${a.id}.size=${a.size}`, `${a.id}.sha256=${a.sha256}`);
    if (a.icon) out.push(`${a.id}.icon=${a.icon}`, `${a.id}.icon_size=${a.iconSize}`, `${a.id}.icon_sha256=${a.iconSha256}`);
  }
  return out.join("\n") + "\n";
}
