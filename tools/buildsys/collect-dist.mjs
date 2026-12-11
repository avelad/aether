#!/usr/bin/env node
// flasher_args.json → dist/ + dist/manifest.json.
//
// Every offset, flash setting, chip and stub flag is read out of the build's
// OWN flasher_args.json. Nothing here hard-codes them, because they already
// differ between variants: the P4 bootloader sits at 0x2000, the C6's at 0x0,
// the C5's back at 0x2000, and the C5 build sets "stub": false.

import { spawnSync } from "node:child_process";
import { copyFileSync, existsSync, mkdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { BOARDS, BUILDS, ORDER } from "./builds.mjs";

const ROOT_DEFAULT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");

const CHIP_NAMES = {
  esp32p4: "ESP32-P4",
  esp32c6: "ESP32-C6",
  esp32c5: "ESP32-C5",
};

function gitDescribe(root) {
  const r = spawnSync("git", ["-C", root, "rev-parse", "--short", "HEAD"], { encoding: "utf8" });
  return r.status === 0 ? r.stdout.trim() : null;
}

function readFlasherArgs(root, id) {
  const b = BUILDS[id];
  const dir = path.join(root, b.project, b.buildDir);
  const f = path.join(dir, "flasher_args.json");
  if (!existsSync(f)) return null;
  return { dir, args: JSON.parse(readFileSync(f, "utf8")) };
}

// The name a card copy is given. The device never reads it -- the Updates app
// identifies a file by its own header (components/fw_image) -- but a person
// with three boards and a card reader does, so it says which board or chip and
// which commit. `app` images carry their co-processor, which is what makes them
// the combined update.
function sdName(id, git) {
  const b = BUILDS[id];
  const tag = git ?? "local";
  return b.role === "app"
    ? `aether-${b.board}-${tag}.bin`
    : `aether-coproc-${b.target.replace(/^esp32/, "")}-${tag}.bin`;
}

function imageVersion(file) {
  const b = readFileSync(file);
  if (b.length < 80 || b[0] !== 0xe9 || b.readUInt32LE(32) !== 0xabcd5432) return null;
  const v = b.subarray(48, 80);
  const end = v.indexOf(0);
  return v.subarray(0, end < 0 ? 32 : end).toString("latin1");
}

function buildEntry(root, id, outDir, git) {
  const found = readFlasherArgs(root, id);
  if (!found) return null;
  const { dir, args } = found;
  const b = BUILDS[id];

  const chipId = args.extra_esptool_args?.chip;
  const chip = CHIP_NAMES[chipId];
  if (!chip) throw new Error(`${id}: flasher_args.json names an unknown chip "${chipId}"`);
  if (chip !== CHIP_NAMES[b.target]) {
    throw new Error(
      `${id}: built for ${chip} but the build definition says ${CHIP_NAMES[b.target]}.\n` +
        `The build directory is stale — rebuild it rather than shipping it.`,
    );
  }

  const destDir = path.join(outDir, id);
  mkdirSync(destDir, { recursive: true });

  const parts = Object.entries(args.flash_files)
    .map(([offset, rel]) => {
      const src = path.join(dir, rel);
      if (!existsSync(src)) throw new Error(`${id}: flasher_args.json lists ${rel}, which is missing`);
      const name = path.basename(rel);
      copyFileSync(src, path.join(destDir, name));
      return { path: `${id}/${name}`, offset: Number.parseInt(offset, 16), size: statSync(src).size };
    })
    .sort((a, x) => a.offset - x.offset);

  // THE APPLICATION IMAGE ALONE is what goes on the card, for both roles --
  // never the bootloader, the partition table or a merged flash image, which
  // the device's OTA path would reject.
  const otaPart = parts.find((part) => part.path === `${id}/${b.app}`);
  if (!otaPart) {
    throw new Error(`${id}: application image ${b.app} is missing from flash_files`);
  }
  const sdDir = path.join(outDir, "sd");
  mkdirSync(sdDir, { recursive: true });
  const filename = sdName(id, git);
  copyFileSync(path.join(outDir, otaPart.path), path.join(sdDir, filename));

  return {
    id,
    board: b.board,
    role: b.role,
    label: b.label,
    // What the image says it is (esp_app_desc_t.version, 32 bytes at 48):
    // the device page compares it with what a connected device runs.
    version: imageVersion(path.join(outDir, otaPart.path)),
    chip,
    flash: {
      size: args.flash_settings.flash_size,
      mode: args.flash_settings.flash_mode,
      freq: args.flash_settings.flash_freq,
    },
    // The C5 build says stub: false, and the flasher has to honour it.
    useStub: args.extra_esptool_args?.stub !== false,
    // Ours, not the IDF's: the P4 is the board's own USB, the co-processors are
    // only reachable through a USB-TTL adapter.
    connection: b.role === "app" ? "usb" : "uart",
    // What the web flasher offers as "download for the microSD", and the copy
    // `npm run build` leaves in dist/sd/ under the same name.
    ota: {
      path: otaPart.path,
      filename,
      sd: `sd/${filename}`,
    },
    parts,
  };
}

export function collect({ root = ROOT_DEFAULT, log = console.log } = {}) {
  const outDir = path.join(root, "dist");
  rmSync(outDir, { recursive: true, force: true });
  mkdirSync(outDir, { recursive: true });

  const git = gitDescribe(root);
  const builds = [];
  for (const id of ORDER) {
    const entry = buildEntry(root, id, outDir, git);
    if (entry) builds.push(entry);
    else log(`dist: ${id} has not been built — left out`);
  }

  if (builds.length === 0) {
    throw new Error("Nothing to collect: no build directory holds a flasher_args.json.");
  }

  const have = new Set(builds.map((b) => b.id));
  const manifest = {
    generatedAt: new Date().toISOString(),
    git,
    boards: BOARDS.map((b) => ({
      ...b,
      // The application first: it is what you want almost every time, and the
      // co-processor is the exception that needs an adapter on the desk.
      // `alsoBoards` is how one image reaches more than one board: V2 and AIR
      // ship the SAME C5 co-processor binary, built once under V2. Without
      // this the AIR card would simply have no co-processor image to offer.
      builds: ORDER.filter(
        (id) =>
          have.has(id) &&
          (BUILDS[id].board === b.id || (BUILDS[id].alsoBoards ?? []).includes(b.id)),
      ).sort((x, y) => (BUILDS[x].role === "app" ? 0 : 1) - (BUILDS[y].role === "app" ? 0 : 1)),
    })).filter((b) => b.builds.length > 0),
    builds,
  };

  writeFileSync(path.join(outDir, "manifest.json"), `${JSON.stringify(manifest, null, 2)}\n`);
  log(`dist: ${builds.length} image(s) — ${builds.map((b) => b.id).join(", ")}`);
  return manifest;
}

if (import.meta.url === `file://${process.argv[1]}`) {
  try {
    collect();
  } catch (e) {
    console.error(`\n${e.message}\n`);
    process.exit(1);
  }
}
