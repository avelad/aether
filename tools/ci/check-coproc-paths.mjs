#!/usr/bin/env node
// The co-processor's version moves with commits under coproc/firmware
// (release-please-config.json). rid_link and odid are compiled into it too but
// live in components/, shared with the P4, so release-please cannot see that a
// change to them is a co-processor change. Without a bump the P4 compares equal
// numbers and never pushes the new co-processor (COPROCESSOR §4.2).
//
// So a change to their sources must come with a change under coproc/firmware
// in the same pull request: the co-processor side of the change. Host tests
// and docs do not count.
//
//   node tools/ci/check-coproc-paths.mjs <base> <head>

import { spawnSync } from "node:child_process";

const [base, head] = process.argv.slice(2);
if (!base || !head) {
  console.error("usage: check-coproc-paths.mjs <base> <head>");
  process.exit(2);
}

const SHARED = ["components/rid_link/", "components/odid/"];
const SOURCE = /\.(c|h|cpp|hpp|txt|cmake)$|CMakeLists\.txt$|Kconfig/;

const r = spawnSync("git", ["diff", "--name-only", `${base}...${head}`], { encoding: "utf8" });
if (r.status !== 0) {
  console.error(r.stderr);
  process.exit(2);
}
const files = r.stdout.split("\n").filter(Boolean);
const shared = files.filter((f) => SHARED.some((p) => f.startsWith(p)) && SOURCE.test(f));
const coproc = files.some((f) => f.startsWith("coproc/firmware/"));

if (shared.length && !coproc) {
  console.error(
    "This changes what is compiled into the co-processor:\n" +
      shared.map((f) => `  ${f}`).join("\n") +
      "\n\nbut nothing under coproc/firmware/, so release-please would not move the\n" +
      "co-processor's version and devices would keep the old one. Include the\n" +
      "co-processor side of the change (docs/RELEASES.md).",
  );
  process.exit(1);
}
console.log(shared.length ? "Shared co-processor components changed together with coproc/firmware." : "No shared co-processor component changed.");
