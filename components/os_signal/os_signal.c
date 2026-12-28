#include "os_palette.h"
#include "os_signal.h"

#include <math.h>
#include <string.h>

#include "aether_font.h"
#include "os_fmt.h"

#define BAR_W   8
#define BAR_GAP 2
#define BARS_W  (OS_SIGNAL_MAX * BAR_W + (OS_SIGNAL_MAX - 1) * BAR_GAP)
#define BARS_H  28

/* The least value of two, three and four bars. Wi-Fi's are the usual ones for
 * browsing, video and an excellent link; LoRa's and FSK's are spread between a
 * comfortable packet and one near each receiver's floor. */
static const int16_t STEP[][OS_SIGNAL_MAX - 1] = {
    [OS_SIGNAL_WIFI] = {-75, -67, -55},
    [OS_SIGNAL_BLE] = {-85, -75, -60},
    [OS_SIGNAL_LORA] = {-105, -90, -75},
    [OS_SIGNAL_FSK] = {-95, -85, -70},
    [OS_SIGNAL_OOK] = {-80, -70, -60},
    [OS_SIGNAL_GNSS] = {25, 35, 40},
};

int os_signal_level(os_signal_kind_t kind, float value)
{
    if ((unsigned)kind >= sizeof STEP / sizeof STEP[0] || !isfinite(value)) {
        return 0;
    }
    int level = 1;
    while (level < OS_SIGNAL_MAX && value >= STEP[kind][level - 1]) {
        level++;
    }
    return level;
}

uint32_t os_signal_color(int level)
{
    if (level >= 3) {
        return OS_C_GOOD;
    }
    return level == 2 ? OS_C_WARN : OS_C_DIM;
}

static lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

lv_obj_t *os_signal_bars(lv_obj_t *parent)
{
    lv_obj_t *o = box(parent);
    lv_obj_set_size(o, BARS_W, BARS_H);
    for (int i = 0; i < OS_SIGNAL_MAX; i++) {
        lv_obj_t *b = box(o);
        const int h = BARS_H - (OS_SIGNAL_MAX - 1 - i) * 6;
        lv_obj_set_size(b, BAR_W, h);
        lv_obj_set_pos(b, i * (BAR_W + BAR_GAP), BARS_H - h);
        lv_obj_set_style_radius(b, 2, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_OFF), LV_PART_MAIN);
    }
    return o;
}

void os_signal_bars_set(lv_obj_t *bars, int level)
{
    const uint32_t lit = os_signal_color(level);
    for (int i = 0; i < OS_SIGNAL_MAX; i++) {
        lv_obj_t *b = lv_obj_get_child(bars, i);
        const lv_color_t c = lv_color_hex(i < level ? lit : OS_C_OFF);
        /* Lists set every row again each second: draw only what changed. */
        if (b && !lv_color_eq(lv_obj_get_style_bg_color(b, LV_PART_MAIN), c)) {
            lv_obj_set_style_bg_color(b, c, LV_PART_MAIN);
        }
    }
}

lv_obj_t *os_signal_create(lv_obj_t *parent)
{
    lv_obj_t *o = box(parent);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_row(o, 4, LV_PART_MAIN);
    os_signal_bars(o);
    lv_obj_t *l = lv_label_create(o);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    os_signal_set_none(o);
    return o;
}

void os_signal_set_level(lv_obj_t *signal, int level, const char *reading)
{
    os_signal_bars_set(lv_obj_get_child(signal, 0), level);
    lv_obj_t *l = lv_obj_get_child(signal, 1);
    if (l && strcmp(lv_label_get_text(l), reading) != 0) {
        lv_label_set_text(l, reading);
    }
}

void os_signal_set(lv_obj_t *signal, os_signal_kind_t kind, float value)
{
    char t[24];
    if (kind == OS_SIGNAL_GNSS) {
        os_fmt_unit(t, sizeof t, value, 0, "dB-Hz");
    } else {
        os_fmt_dbm(t, sizeof t, value);
    }
    os_signal_set_level(signal, os_signal_level(kind, value), t);
}

void os_signal_set_none(lv_obj_t *signal)
{
    os_signal_set_level(signal, 0, "\xE2\x80\x94");
}
