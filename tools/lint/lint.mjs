#!/usr/bin/env node
// clang-tidy over our C/C++ with the rules in .clang-tidy (docs/BUILD-AND-FLASH.md §1.6).
//
//   npm run lint                      lines changed since HEAD (staged, unstaged, untracked)
//   npm run lint -- --base origin/main  lines changed since a revision
//   npm run lint -- --all             every source of ours and the headers they reach, every line (CI)
//   npm run lint -- path/a.c path/b.h whole files, every line
//   npm run lint -- --diff <paths>    changed lines, only under these files or directories
//   npm run lint -- --fix ...         also apply clang-tidy's fixes (to the whole file)
//   --config <file>                   another rule file instead of .clang-tidy
//   --skip-unknown                    files no build compiles are noted, not failed
//
// By default only the lines a change touches are reported, the way a reviewer
// reads a diff, which keeps a run short; CI checks every line. Exit status 1
// when anything is reported or a file could not be parsed.
//
// Compile flags come from the compile_commands.json that every ESP-IDF build
// directory carries (the builds in tools/buildsys/builds.mjs: V1 first, then
// V2, AIR and the co-processors), so a configured or built tree is needed.
// The card apps (apps/<id>/) are in none: theirs are made from the first P4
// build's, the way tools/apps/build-app.py does, and so are those of the
// libraries they compile in (sdk/lib/<name>/).
// Under GitHub Actions each finding is also an annotation on the PR. GCC-only flags are
// dropped and compiler warnings silenced: the GCC build already polices those
// (tools/ci/check-warnings.mjs). clang-tidy is Espressif's (esp-clang), which
// knows the P4's RISC-V extensions; CLANG_TIDY overrides it.

import { execFileSync, spawn } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, writeFileSync } from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { BUILDS } from "../buildsys/builds.mjs";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const OURS_ROOT = /^(components|main|coproc\/firmware|apps|sdk\/lib)\//;
// Not ours: fetched components and build output inside the co-processor
// project, and third-party code vendored verbatim outside libraries/.
const NOT_OURS = /(^|\/)(managed_components|build[^/]*|libopendroneid)\//;
const OURS = { test: (rel) => OURS_ROOT.test(rel) && !NOT_OURS.test(rel) };
const SOURCE = /\.(c|cc|cpp)$/;
const HEADER = /\.(h|hh|hpp|inc)$/;

// Builds in order of preference: a file several compile takes the first's flags.
const BUILD_ORDER = ["t_display_p4", "t_display_p4_v2", "t_display_p4_air", "coproc_c6", "coproc_c5"];

// The source whose flags an app is built with (tools/apps/build_flags.py).
const APP_FLAGS_FROM = "components/os_appload/os_appload.c";

// GCC options clang rejects ("unknown argument").
const GCC_ONLY = new Set(["-fno-tree-switch-conversion", "-fstrict-volatile-bitfields", "-fno-shrink-wrap"]);
const GCC_ONLY_PREFIX = ["-fmacro-prefix-map", "-fdiagnostics-color", "-fno-tree-", "-mlongcalls", "-fzero-init-padding-bits"];

function usage(msg) {
  if (msg) console.error(msg);
  console.error("usage: lint.mjs [--base <rev>] [--all] [--diff] [--fix] [--skip-unknown] [--config <file>] [-j N] [files...]");
  process.exit(2);
}

const opts = { base: "HEAD", all: false, diff: false, fix: false, skipUnknown: false, config: path.join(ROOT, ".clang-tidy"), jobs: os.cpus().length, files: [] };
for (let i = 2; i < process.argv.length; i++) {
  const a = process.argv[i];
  if (a === "--base") opts.base = process.argv[++i] ?? usage("--base needs a revision");
  else if (a === "--all") opts.all = true;
  else if (a === "--fix") opts.fix = true;
  else if (a === "--diff") opts.diff = true;
  else if (a === "--skip-unknown") opts.skipUnknown = true;
  else if (a === "--config") opts.config = path.resolve(process.argv[++i] ?? usage("--config needs a file"));
  else if (a === "-j") opts.jobs = Number(process.argv[++i]) || usage("-j needs a number");
  else if (a === "-h" || a === "--help") usage();
  else if (a.startsWith("-")) usage(`unknown option ${a}`);
  else opts.files.push(a);
}

function git(...args) {
  return execFileSync("git", args, { cwd: ROOT, encoding: "utf8", maxBuffer: 256 << 20 });
}

function findClangTidy() {
  if (process.env.CLANG_TIDY) return process.env.CLANG_TIDY;
  const tools = path.join(process.env.IDF_TOOLS_PATH || path.join(os.homedir(), ".espressif"), "tools", "esp-clang");
  if (existsSync(tools)) {
    const versions = readdirSync(tools).sort().reverse();
    for (const v of versions) {
      const bin = path.join(tools, v, "esp-clang", "bin", "clang-tidy");
      if (existsSync(bin)) return bin;
    }
  }
  try {
    execFileSync("clang-tidy", ["--version"], { stdio: "ignore" });
    return "clang-tidy";
  } catch {
    console.error(
      "clang-tidy not found. Install Espressif's: python $IDF_PATH/tools/idf_tools.py install esp-clang\n" +
        "(or point CLANG_TIDY at a clang-tidy binary).",
    );
    process.exit(2);
  }
}

// rel path -> argument vector, from every build directory's database.
function loadDatabase() {
  const names = [...BUILD_ORDER, ...Object.keys(BUILDS).filter((n) => !BUILD_ORDER.includes(n))];
  const dirs = names
    .map((n) => path.join(BUILDS[n].project, BUILDS[n].buildDir))
    .filter((d) => existsSync(path.join(ROOT, d, "compile_commands.json")));
  const db = new Map();
  for (const d of dirs) {
    for (const e of JSON.parse(readFileSync(path.join(ROOT, d, "compile_commands.json"), "utf8"))) {
      // Real paths: the co-processor reaches components/odid and rid_link by symlink.
      const abs = path.resolve(e.directory, e.file);
      const rel = path.relative(ROOT, existsSync(abs) ? realpathSync(abs) : abs);
      if (!OURS.test(rel) || db.has(rel)) continue;
      const args = e.arguments ?? splitCommand(e.command);
      db.set(rel, {
        directory: e.directory,
        args: args.filter((a) => !GCC_ONLY.has(a) && !GCC_ONLY_PREFIX.some((p) => a.startsWith(p))),
      });
    }
  }
  return { db, dirs };
}

// The card apps' sources, compiled as tools/apps/build-app.py does: the flags
// of os_appload.c (tools/apps/build_flags.py), the app's own directory first,
// its string tables generated into <tmp>/<id>, and the API of its manifest.
function addApps(db, tmp) {
  const ref = db.get(APP_FLAGS_FROM);
  if (!ref) return; // no P4 build: the apps are reported as in no database
  const flags = [];
  for (let i = 1; i < ref.args.length; i++) {
    const a = ref.args[i];
    if (["-o", "-c", "-MF", "-MT"].includes(a)) i++;
    else if (!a.startsWith("-MD") && !a.endsWith(".c")) flags.push(a);
  }
  const libs = path.join(ROOT, "sdk/lib");
  for (const name of readdirSync(libs)) {
    const dir = path.join(libs, name);
    for (const f of readdirSync(dir)) {
      if (!SOURCE.test(f)) continue;
      const args = [ref.args[0], `-I${dir}`, ...flags, "-fPIC", "-fvisibility=hidden", "-c", path.join(dir, f)];
      db.set(`sdk/lib/${name}/${f}`, { directory: ref.directory, args });
    }
  }
  for (const id of readdirSync(path.join(ROOT, "apps"))) {
    const app = path.join(ROOT, "apps", id);
    const src = path.join(app, "src");
    if (!existsSync(path.join(app, "manifest.json")) || !existsSync(src)) continue;
    const [major, minor] = JSON.parse(readFileSync(path.join(app, "manifest.json"), "utf8")).api.split(".");
    const extra = ["-fPIC", "-fvisibility=hidden", `-DAETHER_APP_API_MAJOR=${major}`, `-DAETHER_APP_API_MINOR=${minor}`];
    const i18n = path.join(app, "i18n");
    if (existsSync(i18n)) {
      const out = path.join(tmp, id);
      mkdirSync(out);
      for (const d of readdirSync(i18n, { withFileTypes: true })) {
        if (!d.isDirectory()) continue;
        const args = [path.join(ROOT, "tools/gen-i18n.py"), path.join(i18n, d.name), d.name, path.join(out, `${id}_i18n_${d.name}.inc`)];
        execFileSync("python3", args, { stdio: ["ignore", "ignore", "inherit"] });
      }
      extra.push(`-I${out}`);
    }
    const uses = path.join(app, "libs.txt");
    if (existsSync(uses)) {
      extra.push(...readFileSync(uses, "utf8").split(/\s+/).filter(Boolean).map((n) => `-I${path.join(libs, n)}`));
    }
    for (const f of readdirSync(src)) {
      if (!SOURCE.test(f)) continue;
      const abs = path.join(src, f);
      db.set(`apps/${id}/src/${f}`, {
        directory: ref.directory,
        args: [ref.args[0], `-I${src}`, ...flags, ...extra, "-c", abs],
      });
    }
  }
}

// compile_commands "command" strings: shell words with "..." and \" escapes.
function splitCommand(cmd) {
  const out = [];
  let cur = "";
  let quote = null;
  let any = false;
  for (let i = 0; i < cmd.length; i++) {
    const c = cmd[i];
    if (c === "\\" && i + 1 < cmd.length) {
      cur += cmd[++i];
      any = true;
    } else if (quote) {
      if (c === quote) quote = null;
      else cur += c;
    } else if (c === '"' || c === "'") {
      quote = c;
      any = true;
    } else if (/\s/.test(c)) {
      if (any) out.push(cur);
      cur = "";
      any = false;
    } else {
      cur += c;
      any = true;
    }
  }
  if (any) out.push(cur);
  return out;
}

// rel path -> Set of changed line numbers (null = every line), since opts.base.
function changedLines() {
  const changed = new Map();
  let file = null;
  for (const line of git("diff", "-U0", "--no-color", "--no-ext-diff", opts.base, "--").split("\n")) {
    if (line.startsWith("+++ ")) {
      file = line === "+++ /dev/null" ? null : line.slice(6);
      if (file && !changed.has(file)) changed.set(file, new Set());
    } else if (file && line.startsWith("@@")) {
      const m = line.match(/\+(\d+)(?:,(\d+))?/);
      const start = Number(m[1]);
      const count = m[2] === undefined ? 1 : Number(m[2]);
      for (let n = start; n < start + count; n++) changed.get(file).add(n);
    }
  }
  for (const f of git("ls-files", "--others", "--exclude-standard").split("\n")) {
    if (f) changed.set(f, null);
  }
  for (const f of changed.keys()) {
    if (!OURS.test(f) || !(SOURCE.test(f) || HEADER.test(f)) || !existsSync(path.join(ROOT, f))) {
      changed.delete(f);
    }
  }
  return changed;
}

// The flags for a source the database does not list (a file added since the
// last configure): those of a source in the same directory.
function borrowFlags(db, rel) {
  const dir = path.dirname(rel);
  for (const [other, entry] of db) {
    if (path.dirname(other) !== dir || path.extname(other) !== path.extname(rel)) continue;
    const abs = path.join(ROOT, other);
    return {
      directory: entry.directory,
      args: entry.args.map((a) => (a === abs || a === other ? path.join(ROOT, rel) : a)),
    };
  }
  return null;
}

// The component a header belongs to: components/<name>, apps/<id>,
// main, coproc/firmware.
function componentOf(rel) {
  const parts = rel.split("/");
  if (parts[0] === "components" || parts[0] === "apps") return parts.slice(0, 2).join("/") + "/";
  if (parts[0] === "coproc") return "coproc/firmware/";
  return parts[0] + "/";
}

function runTidy(bin, dbDir, rel) {
  const args = [
    "-p", dbDir,
    "--quiet",
    "--extra-arg=-w",
    "--extra-arg=-Wno-unknown-warning-option",
    `--config-file=${opts.config}`,
  ];
  if (opts.fix) args.push("--fix");
  args.push(path.join(ROOT, rel));
  return new Promise((resolve) => {
    const p = spawn(bin, args, { cwd: ROOT });
    let out = "";
    p.stdout.on("data", (d) => (out += d));
    p.stderr.on("data", (d) => (out += d));
    p.on("close", (code) => resolve({ rel, out, code }));
  });
}

// "path:line:col: severity: message [check]" plus the lines that follow it.
const DIAG = /^(.+?):(\d+):(\d+): (warning|error|note): (.*)$/;
function parse(out) {
  const diags = [];
  let cur = null;
  for (const line of out.split("\n")) {
    const m = line.match(DIAG);
    if (m && m[4] !== "note") {
      cur = {
        file: path.relative(ROOT, path.resolve(ROOT, m[1])),
        line: Number(m[2]),
        col: Number(m[3]),
        severity: m[4],
        message: m[5],
        check: (m[5].match(/\[([^\]]+)\]$/) || [])[1] ?? "",
        text: [line],
      };
      diags.push(cur);
    } else if (cur && line && !/^\d+ (warnings?|errors?) generated\.$/.test(line) && !/^Suppressed /.test(line) && !/^Use -header-filter/.test(line)) {
      cur.text.push(line);
    }
  }
  return diags;
}

async function main() {
  const tmp = mkdtempSync(path.join(os.tmpdir(), "aether-lint-"));
  process.on("exit", () => rmSync(tmp, { recursive: true, force: true }));
  const bin = findClangTidy();
  const { db, dirs } = loadDatabase();
  if (!db.size) {
    console.error("No compile_commands.json in any build directory. Configure a board first, e.g. npm run build:v1.");
    process.exit(2);
  }
  addApps(db, tmp);

  // Which files to report on, and which lines (null = all).
  let report;
  if (opts.diff) {
    if (!opts.files.length) usage("--diff needs the paths to restrict to");
    const under = opts.files.map((f) => path.relative(ROOT, path.resolve(f)));
    report = new Map([...changedLines()].filter(([f]) => under.some((u) => f === u || f.startsWith(u + "/"))));
  } else if (opts.files.length) {
    report = new Map(opts.files.map((f) => [path.relative(ROOT, path.resolve(f)), null]));
  } else if (opts.all) {
    report = new Map([...db.keys()].map((f) => [f, null]));
  } else {
    report = changedLines();
  }
  if (!report.size) {
    console.log(`lint: no C/C++ of ours changed since ${opts.base}.`);
    return;
  }

  // Translation units to run: changed sources, plus a changed header's
  // component sources (a header is only parsed through a source).
  const units = new Map();
  const unparsed = [];
  for (const rel of report.keys()) {
    if (SOURCE.test(rel)) {
      const entry = db.get(rel) ?? borrowFlags(db, rel);
      if (entry) units.set(rel, entry);
      else unparsed.push(rel);
    } else {
      const comp = componentOf(rel);
      const users = [...db.keys()].filter((s) => s.startsWith(comp));
      if (!users.length) unparsed.push(rel);
      for (const s of users) units.set(s, db.get(s));
    }
  }

  const entries = [...units].map(([rel, e]) => ({ directory: e.directory, file: path.join(ROOT, rel), arguments: e.args }));
  // --all runs every source, so it reports on every header they reach too.
  if (opts.all) {
    for (const f of git("ls-files", "--cached", "--others", "--exclude-standard").split("\n")) {
      if (OURS.test(f) && HEADER.test(f)) report.set(f, null);
    }
  }

  writeFileSync(path.join(tmp, "compile_commands.json"), JSON.stringify(entries));

  // --fix edits files: one at a time, or two units sharing a header race.
  const jobs = opts.fix ? 1 : Math.max(1, opts.jobs);
  const queue = [...units.keys()];
  const results = [];
  let done = 0;
  const tty = process.stderr.isTTY;
  await Promise.all(
    Array.from({ length: Math.min(jobs, queue.length) }, async () => {
      while (queue.length) {
        results.push(await runTidy(bin, tmp, queue.shift()));
        if (tty) process.stderr.write(`\rlint: ${++done}/${units.size} files`);
      }
    }),
  );
  if (tty) process.stderr.write("\r\x1b[K");

  const seen = new Set();
  const shown = [];
  const failed = [];
  for (const r of results) {
    for (const d of parse(r.out)) {
      const key = `${d.file}:${d.line}:${d.col}:${d.message}`;
      if (seen.has(key)) continue;
      seen.add(key);
      if (d.severity === "error") {
        failed.push(d); // the file did not parse: never hide that
        continue;
      }
      if (!report.has(d.file)) continue;
      const lines = report.get(d.file);
      if (lines && !lines.has(d.line)) continue;
      shown.push(d);
    }
  }

  shown.sort((a, b) => a.file.localeCompare(b.file) || a.line - b.line || a.col - b.col);
  for (const d of [...failed, ...shown]) console.log(d.text.join("\n"));
  if (process.env.GITHUB_ACTIONS) {
    // One annotation per finding, on the pull request's diff.
    const esc = (t) => t.replace(/%/g, "%25").replace(/\r/g, "%0D").replace(/\n/g, "%0A");
    for (const d of [...failed, ...shown]) {
      console.log(`::error file=${d.file},line=${d.line},col=${d.col},title=${d.check || "clang-tidy"}::${esc(d.message)}`);
    }
  }

  const scope = (opts.files.length && !opts.diff) || opts.all ? "" : ` on lines changed since ${opts.base}`;
  const where = `(${dirs.join(", ")})`;
  for (const f of unparsed) {
    if (opts.skipUnknown) console.log(`lint: ${f} is in no compile database ${where}; another build checks it.`);
    else console.log(`lint: ${f} is in no compile database ${where}; reconfigure a build that compiles it.`);
  }
  if (failed.length) console.log(`lint: ${failed.length} parse error(s): those files were not checked.`);
  if (shown.length) {
    const byCheck = new Map();
    for (const d of shown) byCheck.set(d.check, (byCheck.get(d.check) ?? 0) + 1);
    console.log(`\nlint: ${shown.length} finding(s)${scope} in ${units.size} file(s) checked:`);
    for (const [c, n] of [...byCheck].sort((a, b) => b[1] - a[1])) console.log(`  ${String(n).padStart(5)}  ${c}`);
  } else if (!failed.length) {
    console.log(`lint: clean${scope} (${units.size} file(s) checked).`);
  }
  if (shown.length || failed.length || (unparsed.length && !opts.skipUnknown)) process.exitCode = 1;
}

await main();
