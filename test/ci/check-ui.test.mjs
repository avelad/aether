import assert from "node:assert/strict";
import { test } from "node:test";
import { checkSource, palette, unusedStrings, wordErrors } from "../../tools/ci/check-ui.mjs";

const ctx = { palette: palette("#define OS_C_CARD 0x161b22 /* a card */\n#define OS_C_WHITE 0xffffff\n") };
const APP = "components/app_x/app_x.c";
const rules = (src, file = APP) => checkSource(file, src, ctx).map((f) => `${f.line}:${f.rule}`).sort();

test("a palette colour written as a number is found, whatever its case", () => {
  assert.deepEqual(rules("#define C 0x161B22\n"), ["1:palette"]);
});

test("a bare colour in a call needs a name; a named one does not", () => {
  assert.deepEqual(rules("x(lv_color_hex(0x123456));\n"), ["1:palette"]);
  assert.deepEqual(rules("#define C_SKY 0x123456\nx(lv_color_hex(C_SKY));\n"), []);
});

test("a mask, a comment and an app's launcher colour are not findings", () => {
  assert.deepEqual(rules("v = c & 0xffffff;\n/* 0x161b22 */\n    .color = 0x161b22,\n"), []);
});

test("decimals, percentages and sizes belong to os_fmt; whole numbers do not", () => {
  assert.deepEqual(rules('p("%.1f MHz", f);\np("%d %%", n);\np("%u KB", k);\n'), ["1:figures", "2:figures", "3:figures"]);
  assert.deepEqual(rules('p("%d km", d);\nESP_LOGI(TAG, "%.1f MHz", f);\n'), []);
});

test("a reason on the line or the one above lets it through, for that rule only", () => {
  assert.deepEqual(rules("/* ui-ok(palette): ink */\n#define C 0x161b22\n"), []);
  assert.deepEqual(rules("/* ui-ok(figures): ink */\n#define C 0x161b22\n"), ["2:palette"]);
  assert.deepEqual(rules("/* ui-ok(palette): */\n#define C 0x161b22\n"), ["2:palette"]);
});

test("home-made tabs and pills, and the volume", () => {
  assert.deepEqual(rules("lv_tabview_create(r);\nlv_obj_set_style_radius(b, OS_CHIP_H / 2, 0);\nos_audio_set_volume(3);\n"),
    ["1:tabs", "2:chips", "3:volume"]);
});

test("a wait, a cut name and a delete question of the app's own", () => {
  assert.deepEqual(rules("lv_spinner_create(r);\nos_empty(l, T(T_LOADING), T(T_WHY));\nos_loading_page(l, T(T_LOADING), NULL, C);\n"),
    ["1:loading", "2:loading"]);
  assert.deepEqual(rules("lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);\nlv_label_set_long_mode(l, LV_LABEL_LONG_DOT);\nlv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);\n"),
    ["1:names", "2:names"]);
  assert.deepEqual(rules("text(card, T(T_DELETE_QUESTION));\nos_confirm(&(os_confirm_t){.question = T(T_DELETE_ASK)});\n"), ["1:confirm"]);
});

test("an empty list says why, on however many lines", () => {
  assert.deepEqual(rules("os_empty(l, T(T_NONE), NULL);\nos_empty(l, T(T_NONE), T(T_WHY));\n"), ["1:empty"]);
  assert.deepEqual(rules("os_empty(l, T(a ? T_NONE : T_FEW),\n    NULL);\nf(NULL);\n"), ["1:empty"]);
  assert.deepEqual(rules("os_empty(l, T(T_NONE),\n    T(T_WHY));\nf(a, NULL);\n"), []);
  assert.deepEqual(rules("os_chip_filter_clear(os_empty(l, T(T_NONE), NULL), C, cb, NULL);\n"), []);
  assert.deepEqual(rules("os_chip_retry(os_empty(l, T(T_FAILED), NULL), C, cb, NULL);\n"), []);
});

test("unused strings, with a run counted from its first", () => {
  const table = { T_A: "", T_B: "", T_DAY_0: "", T_DAY_1: "", T_CH_01: "", T_CH_02: "" };
  assert.deepEqual(unusedStrings(table, ["T(T_A) T(T_DAY_0 + d) T(T_CH_01 + c)"]), ["T_B"]);
});

test("the glossary, the apostrophe and the ellipsis", () => {
  const tables = { en: { K: "Save", L: "Wait" }, de: { K: "Sichern", L: "Warten..." }, fr: { K: "Enregistrer", L: "l\u2019attente" } };
  const glossary = { Save: { de: "Speichern", fr: "Enregistrer" } };
  assert.equal(wordErrors(tables, glossary).length, 3);
});
