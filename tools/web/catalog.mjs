// The store's catalogue: every .aeapp in a directory, described in
// catalog.json, with each icon beside it (docs/FILE-SERVICE.md §7).
//
//   {
//     "format": 1,
//     "trusted": ["<hex key>", …],      the keys the firmware trusts
//     "categories": ["games", …],        the shelves, in order (sdk/categories.txt)
//     "apps": [{ "id", "version", "api", "name", "description", "color", "category",
//                "requires", "file", "icon", "size", "sha256", "signer" }, …]
//   }
//
// "file" and "icon" are relative to catalog.json. One package per id: the
// newest version wins.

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
    if (pkg.icon) {
      icon = `apps/${id}.png`;
      files[icon] = Buffer.from(pkg.icon);
    }
    apps.push({
      id, version: m.version, api: m.api, name: m.name, description: m.description ?? null,
      color: m.color ?? null, category: m.category ?? null, requires: m.requires ?? [], file, icon,
      size: bytes.length, sha256: createHash("sha256").update(bytes).digest("hex"), signer: pkg.signer,
    });
  }
  return { catalog: { format: 1, trusted: trustedKeys(), categories: categories(), apps }, files };
}
