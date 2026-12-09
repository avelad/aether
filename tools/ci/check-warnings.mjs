#!/usr/bin/env node
// Fails when a build log holds a compiler or linker warning in our code
// (AGENTS.md: build warnings are work to finish). Warnings in libraries/ --
// third-party submodules and trees vendored verbatim -- are not ours to fix
// and do not count. Run on a CLEAN build's log: an incremental build skips the
// sources that warned last time and proves nothing.
//
//   node tools/ci/check-warnings.mjs build.log

import { existsSync, readFileSync, realpathSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

// Real paths on both sides: a compiler may print the tree through a symlink
// (macOS's /tmp is /private/tmp), and a plain relative() then lands outside it.
const real = (p) => (existsSync(p) ? realpathSync(p) : p);
const ROOT = real(path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../.."));

const file = process.argv[2];
if (!file) {
  console.error("usage: check-warnings.mjs <build log>");
  process.exit(2);
}

// GCC and ld: "path:line:col: warning: …", "ld: warning: …", and the
// "warning: …" lines GCC prints at the end of a translation unit.
const WARNING = /(^|:\s|\s)warning:\s/i;

// ONE KNOWN FALSE ALARM, CHECKED RATHER THAN IGNORED. A component the
// component manager adds conditionally (V2's espressif/iot_usbh_ecm, matched
// on $CONFIG{...}) is not there on the first configure pass, so its options in
// sdkconfig.defaults.<target> are "unknown" then; the second pass fetches it
// and applies them. Such a line passes only when the resulting
// sdkconfig.<target> does define the symbol -- a typo or a vanished option
// still fails.
const KCONFIG = /^warning: unknown kconfig symbol '([A-Z0-9_]+)' assigned to .* in (.*sdkconfig\.defaults\.(\S+))$/;
function appliedLater(line) {
  const m = line.match(KCONFIG);
  if (!m) return false;
  const result = path.join(path.dirname(m[2]), `sdkconfig.${m[3]}`);
  if (!existsSync(result)) return false;
  const sym = `CONFIG_${m[1]}`;
  return readFileSync(result, "utf8")
    .split("\n")
    .some((l) => l.startsWith(`${sym}=`) || l === `# ${sym} is not set`);
}

// The build driver's own lines ("[mm:ss] …", tools/buildsys/build-all.mjs)
// are its notes about the tree, not compiler output.
const DRIVER = /^\[\d{2,}:\d{2}\] /;

// "path:line:col: warning: …" in a file under libraries/.
function vendored(line) {
  const m = line.match(/^(.+?):\d+:(?:\d+:)?\s*warning:/i);
  if (!m) return false;
  return path.relative(ROOT, real(path.resolve(ROOT, m[1]))).split(path.sep)[0] === "libraries";
}

const hits = readFileSync(file, "utf8")
  .split("\n")
  .filter(
    (line) =>
      WARNING.test(line) && !DRIVER.test(line) && !/^\s*CMake Warning/.test(line) && !appliedLater(line) && !vendored(line),
  );

if (hits.length) {
  console.error(`${hits.length} warning(s) in ${file}:\n`);
  for (const h of hits) {
    console.error(h);
    // GitHub annotation, so the warning shows on the pull request.
    const m = h.match(/^(.+?):(\d+):(?:(\d+):)?\s*warning:\s*(.*)$/i);
    if (m) console.log(`::warning file=${m[1]},line=${m[2]}${m[3] ? `,col=${m[3]}` : ""}::${m[4]}`);
  }
  process.exit(1);
}
console.log(`${file}: no warnings`);
