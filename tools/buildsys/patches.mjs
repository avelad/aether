#!/usr/bin/env node
// Applies tools/patches/*.patch to the submodules under libraries/.
//
//   node tools/buildsys/patches.mjs     apply what is missing, report the rest
//
// A change made inside a submodule is not tracked by this repository, so a
// fresh clone (and every CI and release build) would otherwise compile the
// submodule as upstream ships it. build-all.mjs calls this before building.
// See tools/patches/README.md.
//
// Each patch names its submodule by prefix: `<submodule>-<what>.patch`. A
// patch already in place is left alone (it applies in reverse); one that
// applies neither way stops the build, because the submodule moved under it.

import { execFileSync } from "node:child_process";
import { existsSync, readdirSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");

function gitApplies(dir, patch, extra) {
  try {
    execFileSync("git", ["-C", dir, "apply", "--check", ...extra, patch], { stdio: "ignore" });
    return true;
  } catch {
    return false;
  }
}

/** The submodule a patch belongs to: the longest libraries/<name> it starts with. */
function submoduleFor(file, root) {
  const names = readdirSync(path.join(root, "libraries"), { withFileTypes: true })
    .filter((e) => e.isDirectory() && file.startsWith(`${e.name}-`))
    .map((e) => e.name)
    .sort((a, b) => b.length - a.length);
  return names[0] ? path.join(root, "libraries", names[0]) : null;
}

/**
 * Brings every submodule patch into place. Returns normally when all are
 * applied; throws with the offending patch otherwise.
 */
export function applyPatches({ root = ROOT, log = console.log } = {}) {
  const dir = path.join(root, "tools", "patches");
  if (!existsSync(dir)) return;
  const patches = readdirSync(dir)
    .filter((f) => f.endsWith(".patch"))
    .sort();

  for (const file of patches) {
    // Absolute: `git -C <dir> apply` resolves a relative patch path from <dir>.
    const patch = path.join(dir, file);
    const sub = submoduleFor(file, root);
    if (!sub) throw new Error(`${file}: no libraries/<name> matches its prefix`);
    if (!existsSync(path.join(sub, ".git"))) {
      throw new Error(`${file}: ${path.relative(root, sub)} is not checked out (git submodule update --init)`);
    }
    const where = path.relative(root, sub);
    if (gitApplies(sub, patch, ["--reverse"])) {
      log(`   patch ${file} → ${where} (already applied)`);
    } else if (gitApplies(sub, patch, [])) {
      execFileSync("git", ["-C", sub, "apply", patch], { stdio: "inherit" });
      log(`   patch ${file} → ${where} (applied)`);
    } else {
      throw new Error(
        `${file} applies to ${where} neither forwards nor in reverse.\n` +
          `The submodule moved under it: re-make the patch against the new tree ` +
          `(tools/patches/README.md).`,
      );
    }
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  try {
    applyPatches();
  } catch (e) {
    console.error(`\n${e.message}\n`);
    process.exit(1);
  }
}
