// tools/ci/check-api-table.mjs: the app API's version policy, case by case.
// The expectations are the policy's own words (docs/sdk/versions.md), not the
// checker's output.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";

import { parseTable, parseVersion, problems } from "../../tools/ci/check-api-table.mjs";

const v = (version, rows) => ({ version, rows: new Map(Object.entries(rows)) });
const base = v([1, 0], { lv_label_create: "1.0", malloc: "1.0" });

test("nothing changed is fine", () => {
  assert.deepEqual(problems(base, base), []);
});

test("a name added with a new minor and since = the new version is fine", () => {
  assert.deepEqual(problems(base, v([1, 1], { lv_label_create: "1.0", malloc: "1.0", lv_arc_create: "1.1" })), []);
});

test("a name added without raising the version is refused", () => {
  const p = problems(base, v([1, 0], { lv_label_create: "1.0", malloc: "1.0", lv_arc_create: "1.0" }));
  assert.equal(p.length, 1);
  assert.match(p[0], /lv_arc_create added, which needs a new minor/);
});

test("names added by several changes before a release share its new minor", () => {
  // `base` is the last release; main already carries 1.1 with lv_arc_create.
  const head = v([1, 1], { lv_label_create: "1.0", malloc: "1.0", lv_arc_create: "1.1", lv_bar_create: "1.1" });
  assert.deepEqual(problems(base, head), []);
});

test("a name added with an old since is refused", () => {
  const p = problems(base, v([1, 1], { lv_label_create: "1.0", malloc: "1.0", lv_arc_create: "1.0" }));
  assert.deepEqual(p, ["lv_arc_create is new in 1.1, but its since is 1.0"]);
});

test("a name removed within a major is refused", () => {
  const p = problems(base, v([1, 1], { lv_label_create: "1.0" }));
  assert.deepEqual(p, ["malloc removed, which needs a new major (now 1.1, was 1.0)"]);
});

test("a name removed with a new major is fine", () => {
  assert.deepEqual(problems(base, v([2, 0], { lv_label_create: "1.0" })), []);
});

test("a new major must start at minor 0", () => {
  assert.deepEqual(problems(base, v([2, 1], { lv_label_create: "1.0", malloc: "1.0" })), [
    "a new major starts at minor 0, not 2.1",
  ]);
});

test("the version never goes down", () => {
  const b = v([1, 2], { malloc: "1.0" });
  assert.deepEqual(problems(b, v([1, 1], { malloc: "1.0" })), ["the API goes down, from 1.2 to 1.1"]);
});

test("a kept name's since cannot move within a major", () => {
  const p = problems(base, v([1, 1], { lv_label_create: "1.1", malloc: "1.0" }));
  assert.deepEqual(p, ["lv_label_create's since changed from 1.0 to 1.1 within major 1"]);
});

test("the repository's table and header parse", () => {
  const rows = parseTable(readFileSync("sdk/api_symbols.csv", "utf8"));
  const version = parseVersion(readFileSync("sdk/include/aether/app.h", "utf8"));
  assert.ok(rows.size > 200);
  assert.equal(rows.get("malloc"), "2.0");
  // The header names the newest version the table adds names in.
  const newest = [...rows.values()].map((s) => s.split(".").map(Number)).reduce((a, b) =>
    a[0] > b[0] || (a[0] === b[0] && a[1] >= b[1]) ? a : b);
  assert.deepEqual(version, newest);
  assert.deepEqual(problems({ version, rows }, { version, rows }), []);
});
