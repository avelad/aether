#!/usr/bin/env node
// The app Aether Designer makes, built and used in the simulator: three taps are
// three glasses on the card, and every screen opens both ways.
//
//   node test/designer/sim.mjs        needs sim/build (sim/run.sh)
import assert from "node:assert/strict";
import { execFile } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";

import { counter, generate } from "../../tools/designer/public/generate.mjs";
import { sharedWords } from "../../tools/designer/serve.mjs";

const run = promisify(execFile);
const HERE = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(HERE, "../..");
const tmp = mkdtempSync(path.join(tmpdir(), "designer-sim-"));

async function build(design) {
  for (const [f, text] of Object.entries(generate(design, sharedWords()))) {
    const p = path.join(tmp, "apps", design.id, f);
    mkdirSync(path.dirname(p), { recursive: true });
    writeFileSync(p, text);
  }
  const src = path.join(tmp, "apps", design.id);
  const out = path.join(tmp, "built", design.id);
  const { stderr } = await run("python3", [path.join(ROOT, "tools/apps/build-app.py"), path.join(ROOT, "sim/build"), path.join(out, "app.so"), path.join(src, `src/${design.id}.c`), "--i18n", path.join(src, "i18n"), "--api", "2.0"]);
  assert.doesNotMatch(stderr, /warning:/, stderr);
  writeFileSync(path.join(out, "manifest.json"), readFileSync(path.join(src, "manifest.json")));
}

/** One run with a card of its own. Gives what the app kept, by name. */
async function use(id, name, args) {
  const cwd = path.join(tmp, name);
  const app = path.join(cwd, "card/apps", id);
  mkdirSync(app, { recursive: true });
  mkdirSync(path.join(cwd, "store"));
  for (const f of ["app.so", "manifest.json"]) writeFileSync(path.join(app, f), readFileSync(path.join(tmp, "built", id, f)));
  writeFileSync(path.join(cwd, "sim_nvs.txt"), "setup\tdone\ti\t1\nlock\ten\ti\t0\ni18n\tlang\ti\t0\n");
  const env = { ...process.env, SDL_VIDEODRIVER: "dummy", SDL_AUDIODRIVER: "dummy", AETHER_SIM_SD: path.join(cwd, "card"), AETHER_SIM_STORE: path.join(cwd, "store") };
  await run(path.join(ROOT, "sim/build/aether_sim"), ["--shot", id, path.join(cwd, "shot.bmp"), ...args], { cwd, env, timeout: 60000, maxBuffer: 1 << 24 });
  assert.ok(existsSync(path.join(cwd, "shot.bmp")), `${name}: no picture`);
  return (value) => {
    const p = path.join(cwd, "card/appdata", id, value);
    return existsSync(p) ? readFileSync(p).readInt32LE(0) : null;
  };
}

try {
  const water = JSON.parse(readFileSync(path.join(HERE, "water.design.json"), "utf8"));
  await Promise.all([build(water), build(counter("one", "One", "en"))]);
  const glass = ["--click", "Add a glass"];
  const [three, cleared, settings, one] = await Promise.all([
    use("water", "three", [...glass, ...glass, ...glass]),
    use("water", "cleared", [...glass, "--click", "Start again", "--click", "Clear"]),
    use("water", "settings", ["--landscape", "--click", "Settings", "--click", "Tell me when I get there"]),
    use("one", "one", ["--landscape", "--click", "Add one"]),
  ]);
  assert.equal(three("glasses"), 3);
  assert.equal(cleared("glasses"), 0);
  assert.equal(settings("tell"), 0);
  assert.equal(settings("glasses"), null);
  assert.equal(one("count"), 1);
  console.log("designer: the apps it makes build and work");
} finally {
  rmSync(tmp, { recursive: true, force: true });
}
