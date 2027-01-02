import assert from "node:assert/strict";
import { test } from "node:test";
import { checkSource, palette, sharedWords, unusedStrings, wordErrors } from "../../tools/ci/check-ui.mjs";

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

test("a private copy of os_label or os_box is found, a row that uses them is not", () => {
  const label = `static lv_obj_t *txt(lv_obj_t *p, const char *t, const lv_font_t *f, uint32_t c)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    return l;
}
`;
  const box = `static lv_obj_t *plain(lv_obj_t *p)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    return o;
}
`;
  const row = `static lv_obj_t *line(lv_obj_t *p)
{
    lv_obj_t *r = os_row(p, 8);
    os_label(r, "x", F, C);
    return r;
}
`;
  assert.deepEqual(rules(label), ["1:pieces"]);
  assert.deepEqual(rules(box), ["1:pieces"]);
  assert.deepEqual(rules(row), []);
  assert.deepEqual(rules(label, "components/os_label/os_label.c"), []);
  assert.deepEqual(rules(`/* ui-ok(pieces): takes the taps */\n${box}`), []);
});

test("a table that repeats a shared text is told its name", () => {
  assert.deepEqual(sharedWords({ T_A: "Cancel", T_B: "Cancel it" }, { OS_W_CANCEL: "Cancel" }), ['T_A: "Cancel" is os_word(OS_W_CANCEL)']);
});

test("a piece that scrolls has to be hit by a finger", () => {
  const src = (more) => `    s->list = os_column(p, 8);\n${more}    lv_obj_set_scrollable(s->list, true);\n}\n`;
  assert.deepEqual(rules(src("")), ["1:touch"]);
  assert.deepEqual(rules(src("    lv_obj_set_clickable(s->list, true);\n")), []);
});

test("a card made by hand is told from a picture, a square and a circle", () => {
  const app = "components/app_x/app_x.c";
  const hand = (r) => `    lv_obj_set_style_bg_color(c, lv_color_hex(OS_C_CARD), 0);\n    lv_obj_set_style_radius(c, ${r}, 0);`;
  assert.deepEqual(rules(hand("12"), app), ["1:cards"]);
  assert.deepEqual(rules(hand("16"), app), ["1:cards"]);
  assert.deepEqual(rules(hand("LV_RADIUS_CIRCLE"), app), []);
  assert.deepEqual(rules(hand("0"), app), []);
  assert.deepEqual(rules(hand("12").replace("CARD", "WARN_DIM"), app), ["1:cards"]);
  assert.deepEqual(rules(hand("12"), "components/os_box/os_box.c"), []);
  assert.deepEqual(rules(`/* ui-ok(cards): a picture */\n${hand("12")}`, app), []);
  assert.deepEqual(rules("    lv_obj_t *c = os_box_fill(p, OS_C_CARD, 10);", app), ["1:cards"]);
  assert.deepEqual(rules("    lv_obj_t *c = os_box_fill(p, OS_C_CARD, 16);", app), []);
  assert.deepEqual(rules("    lv_obj_t *c = os_card(p);", app), []);
});

test("buttons and switches come from the shared pieces", () => {
  assert.deepEqual(rules("    lv_obj_t *b = lv_button_create(p);", "components/app_x/app_x.c"), ["1:buttons"]);
  assert.deepEqual(rules("    lv_obj_t *s = lv_switch_create(p);", "apps/x/src/x.c"), ["1:buttons"]);
  assert.deepEqual(rules("    lv_obj_t *b = lv_button_create(p);", "components/os_button/os_button.c"), []);
  assert.deepEqual(rules('    os_button(p, "x", cb, NULL);', "components/app_x/app_x.c"), []);
});

test("fields, lists and sliders come from the shared pieces", () => {
  for (const what of ["textarea", "dropdown", "slider"]) {
    const src = `    lv_obj_t *o = lv_${what}_create(p);`;
    assert.deepEqual(rules(src, "apps/x/src/x.c"), ["1:fields"]);
    assert.deepEqual(rules(src, "components/os_field/os_field.c"), []);
  }
});

test("sideways is os_wide(), and a copy says so", () => {
  const wide = "    bool w = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);";
  assert.deepEqual(rules(wide), ["1:wide"]);
  assert.deepEqual(rules(wide, "components/os_box/os_box.c"), []);
  assert.deepEqual(rules("    os_clipboard_set(text);"), ["1:copy"]);
  assert.deepEqual(rules("    os_copy(text);"), []);
});
