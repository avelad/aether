// Finds an ESP-IDF 5.5.x and runs idf.py inside it. The only file that knows
// about installation layouts. See docs/BUILD-AND-FLASH.md § 1.3.
//
// Two things here are not style, they are the difference between working and
// not:
//
//   * `bash -c`, never zsh. The EIM activation script does not target zsh.
//   * The `source` and the `idf.py` go in the SAME shell invocation, because
//     `idf.py` is a shell FUNCTION the script defines. Sourcing in a subshell
//     (a pipe, a separate -c) silently loses every export, and `exec idf.py`
//     cannot find it at all. This is also why ./build.sh fails.

import { spawnSync } from "node:child_process";
import { existsSync, readFileSync, readdirSync } from "node:fs";
import { homedir, platform } from "node:os";
import path from "node:path";

const WANTED = /^5\.5\./;
const WIN = platform() === "win32";

export function shQuote(s) {
  return `'${String(s).split("'").join(`'\\''`)}'`;
}

/** Sort "activate_idf_v5.5.4.sh" style names newest-first. */
function byVersionDesc(a, b) {
  const nums = (s) => (s.match(/\d+/g) ?? []).map(Number);
  const [x, y] = [nums(a), nums(b)];
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const d = (y[i] ?? -1) - (x[i] ?? -1);
    if (d) return d;
  }
  return 0;
}

function* globVersioned(dir, re) {
  if (!existsSync(dir)) return;
  const hits = [];
  for (const name of readdirSync(dir)) if (re.test(name)) hits.push(name);
  hits.sort(byVersionDesc);
  for (const name of hits) yield path.join(dir, name);
}

/** The version an IDF checkout declares, without activating anything. */
function checkoutVersion(dir) {
  const f = path.join(dir, "version.txt");
  if (existsSync(f)) return readFileSync(f, "utf8").trim().replace(/^v/, "");
  const r = spawnSync("git", ["-C", dir, "describe", "--tags"], { encoding: "utf8" });
  return r.status === 0 ? r.stdout.trim().replace(/^v/, "") : null;
}

function* candidates(tried) {
  const home = homedir();

  const explicit = process.env.AETHER_IDF_ACTIVATE;
  if (explicit) {
    tried.push(`AETHER_IDF_ACTIVATE=${explicit}`);
    yield { kind: "script", script: explicit, why: "AETHER_IDF_ACTIVATE" };
  }

  tried.push("an already-activated environment (idf.py on PATH)");
  yield { kind: "active", why: "already on PATH" };

  if (WIN) return; // nothing below can be sourced without bash

  const eim = path.join(home, ".espressif", "tools");
  tried.push(`${eim}/activate_idf_v5.5.*.sh`);
  for (const script of globVersioned(eim, /^activate_idf_v5\.5\.[\d.]+\.sh$/))
    yield { kind: "script", script, why: "EIM install" };

  const roots = [];
  if (process.env.IDF_PATH) roots.push(process.env.IDF_PATH);
  roots.push(path.join(home, "esp", "esp-idf"));
  for (const d of globVersioned(path.join(home, "esp"), /^v?5\.5\./))
    roots.push(path.join(d, "esp-idf"));
  for (const d of globVersioned(path.join(home, ".espressif"), /^v?5\.5\./))
    roots.push(path.join(d, "esp-idf"));
  roots.push("/opt/esp/idf", path.join(home, "esp-idf"));

  for (const root of roots) {
    const script = path.join(root, "export.sh");
    tried.push(script);
    if (!existsSync(script)) continue;
    // Reject the wrong major/minor before paying for a probe.
    const v = checkoutVersion(root);
    if (v && !WANTED.test(v)) continue;
    yield { kind: "script", script, why: "export.sh" };
  }
}

function prefix(cand) {
  return cand.kind === "script" ? `source ${shQuote(cand.script)} >/dev/null 2>&1; ` : "";
}

function shell(cand, command, opts = {}) {
  if (WIN && cand.kind === "active") {
    return spawnSync(command, { shell: true, encoding: "utf8", ...opts });
  }
  return spawnSync("bash", ["-c", prefix(cand) + command], { encoding: "utf8", ...opts });
}

/** The version idf.py itself reports, which is the only one that counts. */
function probe(cand) {
  const r = shell(cand, "idf.py --version", { stdio: ["ignore", "pipe", "pipe"] });
  if (r.status !== 0) return null;
  const m = `${r.stdout}${r.stderr}`.match(/v?(\d+\.\d+\.\d+[^\s]*)/);
  if (!m || !WANTED.test(m[1])) return null;
  return m[1];
}

let cached = null;

export function resolveIdf() {
  if (cached) return cached;
  const tried = [];
  for (const cand of candidates(tried)) {
    const version = probe(cand);
    if (version) {
      cached = { ...cand, version };
      return cached;
    }
  }
  const where = tried.map((t) => `  - ${t}`).join("\n");
  throw new Error(
    `No ESP-IDF 5.5.x found. Looked at:\n${where}\n\n` +
      (WIN
        ? "On Windows there is no `bash` to source an activation script into. Open the\n" +
          "ESP-IDF command prompt (or a WSL shell) and run npm from there, or use WSL."
        : "Point AETHER_IDF_ACTIVATE at the activation script if it lives somewhere else.\n" +
          "Note that an ESP-IDF 6.x install does not count: this tree needs 5.5.x."),
  );
}

/**
 * Run one idf.py command line. `args` is a ready-quoted argument string, which
 * is what the caller wants here because SDKCONFIG_DEFAULTS is a ;-separated
 * list that has to survive as one word.
 */
export function idf(args, { cwd, env } = {}) {
  const cand = resolveIdf();
  const r = shell(cand, `idf.py ${args}`, {
    cwd,
    stdio: "inherit",
    env: { ...process.env, IDF_CCACHE_ENABLE: "0", ...env },
  });
  if (r.status !== 0) {
    throw new Error(`idf.py ${args}\n  failed with exit code ${r.status} (cwd: ${cwd})`);
  }
}

export function describeIdf() {
  const c = resolveIdf();
  return c.kind === "active"
    ? `ESP-IDF v${c.version} (already active)`
    : `ESP-IDF v${c.version} (${c.why}: ${c.script})`;
}
