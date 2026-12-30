#!/usr/bin/env node
// The app API's version policy (docs/sdk/versions.md), checked on a pull
// request against the last Aether release: sdk/api_symbols.csv and
// AETHER_API_MAJOR/MINOR in sdk/include/aether/app.h. No device has a version
// that only main carries, so names keep joining it until it is released.
//
// - A name added raises the minor (or the major), and its `since` is the new
//   version: an app built for the old version must not need it.
// - A name removed raises the major, whose minor starts again at 0.
// - A name kept keeps its `since` while the major stays.
// - The version never goes down.
//
// A changed signature cannot be seen in the table; review catches that one,
// and it also raises the major.
//
//   node tools/ci/check-api-table.mjs <last release tag> <head>

import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";

const CSV = "sdk/api_symbols.csv";
const HEADER = "sdk/include/aether/app.h";

export function parseTable(text) {
  const rows = new Map();
  const lines = text.split("\n").filter((l) => l.trim() && !l.startsWith("#"));
  for (const line of lines.slice(1)) {
    const [name, since] = line.split(",");
    rows.set(name.trim(), since.trim());
  }
  return rows;
}

export function parseVersion(header) {
  const get = (k) => Number(header.match(new RegExp(`#define AETHER_API_${k} (\\d+)`))[1]);
  return [get("MAJOR"), get("MINOR")];
}

const fmt = (v) => `${v[0]}.${v[1]}`;
const cmp = (a, b) => a[0] - b[0] || a[1] - b[1];

/* What breaks the policy going from `base` to `head`, each {version, rows}. */
export function problems(base, head) {
  const out = [];
  const bv = base.version;
  const hv = head.version;
  const majorUp = hv[0] > bv[0];
  if (cmp(hv, bv) < 0) {
    out.push(`the API goes down, from ${fmt(bv)} to ${fmt(hv)}`);
  }
  if (majorUp && hv[1] !== 0) {
    out.push(`a new major starts at minor 0, not ${fmt(hv)}`);
  }
  const added = [...head.rows.keys()].filter((n) => !base.rows.has(n));
  const removed = [...base.rows.keys()].filter((n) => !head.rows.has(n));
  if (removed.length && !majorUp) {
    out.push(`${removed.join(", ")} removed, which needs a new major (now ${fmt(hv)}, was ${fmt(bv)})`);
  }
  if (added.length && cmp(hv, bv) <= 0) {
    out.push(`${added.join(", ")} added, which needs a new minor (still ${fmt(hv)})`);
  }
  for (const n of added) {
    if (head.rows.get(n) !== fmt(hv)) {
      out.push(`${n} is new in ${fmt(hv)}, but its since is ${head.rows.get(n)}`);
    }
  }
  if (!majorUp) {
    for (const [n, since] of head.rows) {
      if (base.rows.has(n) && base.rows.get(n) !== since) {
        out.push(`${n}'s since changed from ${base.rows.get(n)} to ${since} within major ${hv[0]}`);
      }
    }
  }
  return out;
}

function show(ref, path) {
  const r = spawnSync("git", ["show", `${ref}:${path}`], { encoding: "utf8" });
  if (r.status !== 0) {
    console.error(r.stderr);
    process.exit(2);
  }
  return r.stdout;
}

function state(ref) {
  return { version: parseVersion(show(ref, HEADER)), rows: parseTable(show(ref, CSV)) };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const [base, head] = process.argv.slice(2);
  if (!base || !head) {
    console.error("usage: check-api-table.mjs <base> <head>");
    process.exit(2);
  }
  // The pull request that brings the API in has nothing to compare with.
  if (spawnSync("git", ["cat-file", "-e", `${base}:${CSV}`]).status !== 0) {
    console.log(`app API: ${base} has no ${CSV}; nothing to compare`);
    process.exit(0);
  }
  const found = problems(state(base), state(head));
  if (found.length) {
    console.error(
      "The app API's table and version disagree (docs/sdk/versions.md):\n" +
        found.map((p) => `  ${p}`).join("\n"),
    );
    process.exit(1);
  }
  console.log("app API: table and version agree");
}
