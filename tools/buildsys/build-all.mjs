#!/usr/bin/env node
// Clean-builds the Aether firmware images and collects them into dist/.
//
//   npm run build                     all four, in the order § 1.1 requires
//   npm run build:v1                  T-Display-P4 V1.0 (pulls in its C6)
//   npm run build:air                 T-Display-P4 AIR  (pulls in its C5)
//   npm run build -- --purge-deps     also drop managed_components/
//   npm run build -- --no-dist        compile only, do not collect
//   npm run build:fast                reuse configured build directories
//
// See docs/BUILD-AND-FLASH.md.

import { copyFileSync, existsSync, readFileSync, rmSync, statSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { idf, describeIdf, shQuote } from "./idf-env.mjs";
import { BUILDS, ORDER, EMBED_TARGET, EMBED_RESTORE_FROM } from "./builds.mjs";
import { collect } from "./collect-dist.mjs";
import { applyPatches } from "./patches.mjs";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");

function parseArgs(argv) {
  const only = [];
  let purgeDeps = false;
  let dist = true;
  let incremental = false;
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--only") only.push(argv[++i]);
    else if (a.startsWith("--only=")) only.push(a.slice(7));
    else if (a === "--purge-deps") purgeDeps = true;
    else if (a === "--no-dist") dist = false;
    else if (a === "--incremental") incremental = true;
    else die(`Unknown argument: ${a}`);
  }
  for (const id of only) if (!BUILDS[id]) die(`Unknown build: ${id}\nKnown: ${ORDER.join(", ")}`);
  if (incremental && purgeDeps) die("--incremental and --purge-deps cannot be combined");
  return { only, purgeDeps, dist, incremental };
}

function die(msg) {
  console.error(`\n${msg}\n`);
  process.exit(1);
}

/** A requested build drags in the co-processor build it embeds. */
function plan(only) {
  if (only.length === 0) return [...ORDER];
  const want = new Set();
  for (const id of only) {
    if (BUILDS[id].embeds) want.add(BUILDS[id].embeds);
    want.add(id);
  }
  return ORDER.filter((id) => want.has(id));
}

function appBin(id) {
  const b = BUILDS[id];
  return path.join(ROOT, b.project, b.buildDir, b.app);
}

function copyIfChanged(src, dest) {
  if (existsSync(dest) && readFileSync(src).equals(readFileSync(dest))) return false;
  copyFileSync(src, dest);
  return true;
}

const started = Date.now();
const stamp = () => {
  const s = Math.round((Date.now() - started) / 1000);
  return `${String((s / 60) | 0).padStart(2, "0")}:${String(s % 60).padStart(2, "0")}`;
};
const say = (msg) => console.log(`[${stamp()}] ${msg}`);

function clean(id, purgeDeps) {
  const b = BUILDS[id];
  const dir = path.join(ROOT, b.project);
  // The build directory, and the sdkconfig with it: leaving the sdkconfig
  // behind means set-target reuses a stale config and "clean build" is a word.
  for (const rel of [b.buildDir, b.sdkconfig, `${b.sdkconfig}.old`]) {
    rmSync(path.join(dir, rel), { recursive: true, force: true });
  }
  if (purgeDeps) {
    for (const rel of ["managed_components", "dependencies.lock"]) {
      rmSync(path.join(dir, rel), { recursive: true, force: true });
    }
  }
}

function needsCleanBuild(b, cwd) {
  const config = path.join(cwd, b.sdkconfig);
  if (!existsSync(path.join(cwd, b.buildDir, "build.ninja")) || !existsSync(config)) return true;
  const target = readFileSync(config, "utf8").match(/^CONFIG_IDF_TARGET="([^"]+)"/m)?.[1];
  if (target !== b.target) return true;
  const configuredAt = statSync(config).mtimeMs;
  const defaults = (b.defaults ?? "sdkconfig.defaults").split(";");
  return defaults.some((file) => {
    const full = path.join(cwd, file);
    return existsSync(full) && statSync(full).mtimeMs > configuredAt;
  });
}

function buildOne(id, { purgeDeps, incremental }) {
  const b = BUILDS[id];
  const cwd = path.join(ROOT, b.project);

  say(`── ${id} (${b.target}) ───────────────────────────────`);
  const fresh = !incremental || needsCleanBuild(b, cwd);
  if (fresh) {
    if (incremental) say("   configuration missing or defaults changed; rebuilding this target cleanly");
    clean(id, purgeDeps);
  }

  if (b.embeds) {
    // The blob has to be in place BEFORE cmake configures, or the application
    // links whatever was there last time.
    const src = appBin(b.embeds);
    if (!existsSync(src)) {
      die(
        `${id} embeds the ${b.embeds} image and it has not been built:\n  ${src}\n\n` +
          `Run \`npm run build\`, or build ${b.embeds} first.`,
      );
    }
    const copied = copyIfChanged(src, path.join(ROOT, EMBED_TARGET));
    say(`   ${EMBED_TARGET} ← ${b.embeds} (${(statSync(src).size / 1024).toFixed(0)} KB${copied ? "" : ", unchanged"})`);
  }

  // The per-variant SDKCONFIG_DEFAULTS is mandatory, not a nicety: a plain
  // `idf.py build` ignores the pre-production-silicon settings and produces a
  // binary the board refuses. It is one word with semicolons, hence the quoting.
  const args = [`-B ${shQuote(b.buildDir)}`, `-D SDKCONFIG=${shQuote(b.sdkconfig)}`];
  if (b.defaults) args.push(`-D SDKCONFIG_DEFAULTS=${shQuote(b.defaults)}`);
  if (fresh) args.push(`set-target ${b.target}`);
  args.push("build");

  const t0 = Date.now();
  idf(args.join(" "), { cwd });
  const out = appBin(id);
  if (!existsSync(out)) die(`${id} reported success but produced no ${b.app}:\n  ${out}`);
  say(
    `   ${b.app} · ${(statSync(out).size / 1048576).toFixed(2)} MB · ` +
      `${((Date.now() - t0) / 1000).toFixed(0)}s`,
  );
}

function main() {
  const { only, purgeDeps, dist, incremental } = parseArgs(process.argv.slice(2));
  const ids = plan(only);

  say(describeIdf());
  say(`Building ${incremental ? "incrementally" : "clean and without ccache"}: ${ids.join(", ")}`);
  if (purgeDeps) say("--purge-deps: managed_components/ and dependencies.lock go too");

  // The submodules as upstream ships them are not what Aether builds against:
  // tools/patches/ is, and a fresh clone (CI, a release) has none of it.
  say("Submodule patches (tools/patches/)");
  try {
    applyPatches({ root: ROOT, log: say });
  } catch (e) {
    die(e.message);
  }

  for (const id of ids) buildOne(id, { purgeDeps, incremental });

  // Leave the tree in a known state: the AIR build is the one that puts a C5
  // image into main/coproc_image.bin, and a later bare `idf.py build` of the
  // V1.0 board would embed it.
  if (ids.some((id) => BUILDS[id].embeds === "coproc_c5")) {
    const restore = appBin(EMBED_RESTORE_FROM);
    if (existsSync(restore)) {
      copyIfChanged(restore, path.join(ROOT, EMBED_TARGET));
      say(`${EMBED_TARGET} restored to the ${EMBED_RESTORE_FROM} image`);
    } else {
      say(
        `WARNING: ${EMBED_TARGET} still holds the C5 image — ${EMBED_RESTORE_FROM} ` +
          `has never been built here. A bare \`idf.py build\` of the V1.0 board would ` +
          `embed the wrong co-processor; \`npm run build:v1\` would not.`,
      );
    }
  }

  if (dist) collect({ ids, root: ROOT, log: say });
  say("Done.");
}

main();
