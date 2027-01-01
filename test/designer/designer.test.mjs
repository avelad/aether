// Aether Designer (tools/designer/): what it accepts, what it writes, and what
// it leaves alone. The app it makes is built and used in sim.mjs.
import assert from "node:assert/strict";
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import { tmpdir } from "node:os";
import path from "node:path";
import { after, test } from "node:test";

import { advice, counter, generate, problems } from "../../tools/designer/public/generate.mjs";
import { createServer, createStore, pngOf, sharedWords } from "../../tools/designer/serve.mjs";
import { checkSource, palette, unusedStrings, wordErrors } from "../../tools/ci/check-ui.mjs";

const water = () => JSON.parse(readFileSync(new URL("water.design.json", import.meta.url), "utf8"));
const dirs = [];
const folder = () => (dirs.push(mkdtempSync(path.join(tmpdir(), "designer-"))), dirs.at(-1));
after(() => dirs.forEach((d) => rmSync(d, { recursive: true, force: true })));
// 1 x 1, transparent.
const PNG = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==";

test("the sample and the template are designs", () => {
  assert.deepEqual(problems(water()), []);
  for (const lang of ["en", "es", "de"]) assert.deepEqual(problems(counter("one", "One", lang)), []);
});

const refuses = (name, spoil, why) => test(`refused: ${name}`, () => {
  const d = water();
  spoil(d);
  assert.match(problems(d).join("\n"), why);
  assert.throws(() => generate(d));
});
refuses("an identifier that leaves its folder", (d) => { d.id = "../x"; }, /identifier/);
refuses("a value whose name is C code", (d) => { d.data[0].id = "a; int b"; }, /not a name for a value/);
refuses("a name longer than the manifest allows", (d) => { d.name.en = "ñ".repeat(16); }, /more than 31 bytes/);
refuses("a text that shows a value there is not", (d) => { d.screens[0].items[1].text = { en: "of {other}" }; }, /no number/);
refuses("values in another order in a translation", (d) => { d.screens[0].items[1].text = { en: "{glasses} of {goal}", es: "{goal}: {glasses}" }; }, /same order, in es/);
refuses("a fourth button", (d) => { d.screens[0].items.push({ ...d.screens[0].items[2], id: "i9" }); }, /more than 3 buttons/);
refuses("a button that opens its own screen", (d) => { d.screens[0].items[4].target = "s1"; }, /after its own/);
refuses("an empty screen", (d) => { d.screens[1].items = []; }, /is empty/);
refuses("a rule with no number", (d) => { d.rules[0].when = "tell"; }, /two different numbers/);

test("the texts are C formats only where they show a value", () => {
  const d = water();
  d.screens[1].items[2].text = { en: "100% {not a value}…" };
  const en = JSON.parse(generate(d)["i18n/T/en.json"]);
  assert.ok(Object.values(en).includes("of %d glasses, 100%% water"));
  assert.ok(Object.values(en).includes("100% {not a value}…"));
});

test("the manifest has what docs/sdk/structure.md asks for", () => {
  assert.deepEqual(JSON.parse(generate(water())["manifest.json"]), {
    id: "water", version: "0.1.0", api: "2.0", name: { en: "Water", es: "Hidrátate" },
    description: { en: "Counts the glasses of water you drink.", es: "Cuenta los vasos de agua que bebes." }, color: "#38bdf8", category: "utilities",
  });
});

test("an app written in Spanish only still has English, its fallback", () => {
  const d = counter("uno", "Uno", "es");
  for (const i of d.screens[0].items) if (i.text) delete i.text.en;
  assert.ok(Object.values(JSON.parse(generate(d)["i18n/T/en.json"])).includes("Sumar uno"));
  assert.equal(advice(d).filter((a) => !a.ok).length, 1);
});

test("what it writes follows the rules of the shared components", () => {
  const ctx = { palette: palette(readFileSync(new URL("../../components/os_palette/include/os_palette.h", import.meta.url), "utf8")) };
  const glossary = JSON.parse(readFileSync(new URL("../../tools/ci/glossary.json", import.meta.url), "utf8"));
  const d = water();
  d.screens[1].items[2].text = { en: "Loading…" }; // a word of the system's own
  for (const design of [d, water(), counter("one", "One", "en")]) {
    const files = generate(design, sharedWords());
    const c = files[`src/${design.id}.c`];
    assert.deepEqual(checkSource(`apps/${design.id}/src/${design.id}.c`, c, ctx), []);
    assert.deepEqual(unusedStrings(JSON.parse(files["i18n/T/en.json"]), [c]), []);
    const tables = Object.fromEntries(["en", "es", "fr", "de", "it", "pt"].map((l) => [l, JSON.parse(files[`i18n/T/${l}.json`])]));
    assert.deepEqual(wordErrors(tables, glossary), []);
  }
  assert.match(generate(d, sharedWords())["src/water.c"], /os_word\(OS_W_LOADING\)/);
});

test("a design is saved with its app, and opened as it was", () => {
  const dir = folder();
  const store = createStore(dir, {});
  store.save(water(), { create: true, icon: pngOf(PNG) });
  for (const f of ["design.json", "manifest.json", "icon.png", "src/water.c", "i18n/T/pt.json"]) assert.ok(existsSync(path.join(dir, "water", f)), f);
  assert.deepEqual(store.open("water"), water());
  assert.throws(() => store.save(water(), { create: true }), /already/);
});

test("an app edited by hand is left alone", () => {
  const dir = folder();
  const store = createStore(dir, {});
  store.save(water(), { create: true });
  const c = path.join(dir, "water/src/water.c");
  const mine = `${readFileSync(c, "utf8")}/* mine */\n`;
  writeFileSync(c, mine);
  assert.throws(() => store.save(water()), /by hand/);
  assert.throws(() => store.open("water"), /by hand/);
  assert.equal(readFileSync(c, "utf8"), mine);
  assert.equal(store.list()[0].edited, true);
});

test("a draft is kept, and the app stays as it was", () => {
  const dir = folder();
  const store = createStore(dir, {});
  store.save(water(), { create: true });
  const before = readFileSync(path.join(dir, "water/src/water.c"), "utf8");
  const d = water();
  d.screens.push({ id: "s3", name: "More", items: [] });
  assert.equal(store.save(d).problems.length, 1);
  assert.equal(readFileSync(path.join(dir, "water/src/water.c"), "utf8"), before);
  assert.equal(store.open("water").screens.length, 3);
});

test("a published app keeps the version of its release", () => {
  const dir = folder();
  const store = createStore(dir, {});
  store.save(water(), { create: true });
  writeFileSync(path.join(dir, "water/version.txt"), "1.4.0\n");
  store.save(water());
  assert.equal(JSON.parse(readFileSync(path.join(dir, "water/manifest.json"), "utf8")).version, "1.4.0");
});

test("an app that the designer did not make is never written over", () => {
  const dir = folder();
  const store = createStore(dir, {});
  store.save(water(), { create: true });
  rmSync(path.join(dir, "water/design.json"));
  assert.throws(() => store.save(water()), /not made with the designer/);
  assert.throws(() => store.save(water(), { create: true }), /already/);
});

test("an icon is a PNG of up to 96 x 96", () => {
  assert.equal(pngOf(PNG).readUInt32BE(16), 1);
  for (const bad of [undefined, "", "data:image/png;base64,AAAA", "data:image/svg+xml;base64,PHN2Zz4="]) assert.throws(() => pngOf(bad));
});

test("only the designer's own page may write", async () => {
  const server = createServer({ apps: folder(), words: {} });
  await new Promise((r) => server.listen(0, "127.0.0.1", r));
  const { port } = server.address();
  const ask = (headers, method = "POST", at = "/api/save") => new Promise((resolve, reject) => {
    const req = http.request({ port, host: "127.0.0.1", path: at, method, headers }, (res) => { res.resume(); res.on("end", () => resolve(res.statusCode)); });
    req.on("error", reject);
    req.end(method === "POST" ? JSON.stringify({ design: water(), create: true }) : undefined);
  });
  const json = { "content-type": "application/json" };
  try {
    assert.equal(await ask({ ...json, host: `evil.example:${port}` }), 403);
    assert.equal(await ask({ ...json, origin: "https://evil.example" }), 403);
    assert.equal(await ask({ "content-type": "text/plain" }), 415);
    assert.equal(await ask({}, "GET", "/../serve.mjs"), 404);
    assert.equal(await ask({ ...json, origin: `http://127.0.0.1:${port}` }), 200);
  } finally {
    server.close();
  }
});
