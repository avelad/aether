#!/usr/bin/env node
// dist/ → the files a GitHub release carries. See docs/RELEASES.md.
//
//   node tools/buildsys/release-assets.mjs [--out release] [--tag <tag>] [--allow-dev]
//
// Run after `npm run build` with AETHER_RELEASE=1 (the release workflow does
// both). It writes, into --out:
//
//   aether-<board>-<version>.bin      a system image: what the Updates app
//                                     installs, from the card or the Internet
//   aether-coproc-<chip>-<version>.bin  a co-processor image, for the card
//   aether-flash-<version>.zip        dist/ whole: every part with its offset,
//                                     for a full flash over the cable
//   update.txt                        what the Updates app reads to decide
//                                     (components/fw_image/include/fw_release.h)
//   update.json                       the same, for people and tools
//   SHA256SUMS
//
// --tag names the release the files are attached to, so a device downloads
// from that release rather than from whichever is "latest" by the time it asks.
//
// The versions are read back out of the images themselves (esp_app_desc_t) and
// must equal the version.txt files: a release that went out carrying "+g…"
// development versions would be compared by build id on every device, so it
// is refused here rather than shipped.

import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { copyFileSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { BUILDS } from "./builds.mjs";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");

// The format of update.json. Bump it only for a change an older device cannot
// read; adding a field is not one.
const UPDATE_FORMAT = 1;

function die(msg) {
  console.error(`\n${msg}\n`);
  process.exit(1);
}

function parseArgs(argv) {
  let out = path.join(ROOT, "release");
  let allowDev = false;
  let tag = "";
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--out") out = path.resolve(argv[++i]);
    else if (a === "--tag") tag = argv[++i] ?? "";
    else if (a === "--allow-dev") allowDev = true;
    else die(`Unknown argument: ${a}`);
  }
  return { out, allowDev, tag };
}

function cstr(buf, offset, len) {
  const s = buf.subarray(offset, offset + len);
  const end = s.indexOf(0);
  return s.subarray(0, end < 0 ? len : end).toString("latin1");
}

// The same offsets components/fw_image reads: esp_app_desc_t at 32 (version
// at +16), aether_fw_desc_t at 288 (the carried co-processor's version at +12).
function describe(file) {
  const b = readFileSync(file);
  if (b[0] !== 0xe9 || b.readUInt32LE(32) !== 0xabcd5432) die(`${file} is not an ESP application image`);
  const out = { version: cstr(b, 48, 32), size: b.length, sha256: createHash("sha256").update(b).digest("hex") };
  if (b.length >= 416 && b.readUInt32LE(288) === 0x48544541) out.carries = cstr(b, 300, 32);
  return out;
}

const readVersion = (rel) => readFileSync(path.join(ROOT, rel), "utf8").trim();

function main() {
  const { out, allowDev, tag } = parseArgs(process.argv.slice(2));
  const manifestFile = path.join(ROOT, "dist", "manifest.json");
  if (!existsSync(manifestFile)) die("dist/manifest.json is missing: run `npm run build` first.");
  const manifest = JSON.parse(readFileSync(manifestFile, "utf8"));

  const want = { app: readVersion("version.txt"), coproc: readVersion("coproc/firmware/version.txt") };
  const missing = Object.keys(BUILDS).filter((id) => !manifest.builds.some((b) => b.id === id));
  if (missing.length) die(`dist/ lacks ${missing.join(", ")}: a release carries every image.`);

  rmSync(out, { recursive: true, force: true });
  mkdirSync(out, { recursive: true });

  const update = {
    format: UPDATE_FORMAT,
    tag,
    version: want.app,
    coproc_version: want.coproc,
    commit: manifest.git,
    systems: {},
    coprocs: {},
  };

  for (const build of manifest.builds) {
    const b = BUILDS[build.id];
    const src = path.join(ROOT, "dist", build.ota.path);
    const d = describe(src);
    const expected = b.role === "app" ? want.app : want.coproc;
    if (d.version !== expected && !allowDev) {
      die(
        `${build.id} carries version "${d.version}", but its version.txt says "${expected}".\n` +
          "Build with AETHER_RELEASE=1 so the images carry the bare release number.",
      );
    }
    if (b.role === "app" && d.carries !== want.coproc && !allowDev) {
      die(`${build.id} carries co-processor "${d.carries}", not "${want.coproc}".`);
    }
    const chip = b.target.replace(/^esp32/, "");
    const name = b.role === "app" ? `aether-${b.board}-${expected}.bin` : `aether-coproc-${chip}-${expected}.bin`;
    copyFileSync(src, path.join(out, name));
    const entry = { file: name, version: d.version, size: d.size, sha256: d.sha256 };
    if (b.role === "app") update.systems[b.board] = { ...entry, coproc_version: d.carries };
    else update.coprocs[chip] = entry;
  }

  writeFileSync(path.join(out, "update.json"), `${JSON.stringify(update, null, 2)}\n`);

  // The device's copy. Keys as fw_release.h documents them.
  const lines = [
    "# Aether release manifest, read by the Updates app. See docs/RELEASES.md.",
    `format=${UPDATE_FORMAT}`,
    ...(tag ? [`tag=${tag}`] : []),
    `version=${want.app}`,
    `coproc=${want.coproc}`,
  ];
  const entries = [...Object.entries(update.systems), ...Object.entries(update.coprocs)];
  for (const [key, e] of entries) {
    lines.push(`${key}.file=${e.file}`, `${key}.version=${e.version}`, `${key}.size=${e.size}`, `${key}.sha256=${e.sha256}`);
    if (e.coproc_version) lines.push(`${key}.coproc=${e.coproc_version}`);
  }
  writeFileSync(path.join(out, "update.txt"), `${lines.join("\n")}\n`);

  // The whole of dist/, manifest included: what the web flasher reads.
  const zip = `aether-flash-${want.app}.zip`;
  const z = spawnSync("python3", ["-m", "zipfile", "-c", path.join(out, zip), "dist"], { cwd: ROOT, stdio: "inherit" });
  if (z.status !== 0) die(`Could not write ${zip}`);

  const files = Object.values(update.systems)
    .concat(Object.values(update.coprocs))
    .map((e) => e.file)
    .concat(zip, "update.txt", "update.json");
  const sums = files
    .map((f) => `${createHash("sha256").update(readFileSync(path.join(out, f))).digest("hex")}  ${f}`)
    .join("\n");
  writeFileSync(path.join(out, "SHA256SUMS"), `${sums}\n`);

  console.log(`release: Aether ${want.app}, co-processor ${want.coproc} → ${path.relative(ROOT, out)}/`);
  for (const f of files) console.log(`  ${f}`);
}

main();
