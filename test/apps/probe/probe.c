/*
 * The loader's test app. It builds a small screen and then, on purpose,
 * leaves everything running when it is closed -- an LVGL timer, a task, a
 * heap block, an open file and an object on the top layer -- so the tests
 * can see os_appload release each of them. Built with -DPROBE_MISSING it
 * imports a name the API does not export, for the refusal path; with
 * -DPROBE_CRASH it faults while opening, for safe mode.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether/app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static lv_obj_t *s_count;
static int s_ticks;
static char *volatile s_block; /* volatile: kept, so the compiler cannot drop the allocation */

static void tick(lv_timer_t *t)
{
    (void)t;
    s_ticks++;
    if (s_count) {
        lv_label_set_text_fmt(s_count, "Ticks: %d", s_ticks);
    }
}

static void spin(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(100);
    }
}

static void count_deleted(lv_event_t *e)
{
    (void)e;
    s_count = NULL;
}

#ifdef PROBE_MISSING
extern int esp_flash_erase_chip(void *chip);
#endif

static void on_create(lv_obj_t *root)
{
#ifdef PROBE_MISSING
    esp_flash_erase_chip(NULL);
#endif
#ifdef PROBE_CRASH
    *(volatile int *)(uintptr_t)s_ticks = 1; /* s_ticks is 0: a store to address 0 */
#endif
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_t *t = lv_label_create(root);
    lv_label_set_text(t, "Probe app");
    lv_obj_set_style_text_color(t, lv_color_hex(0xe6edf3), 0);
    s_count = lv_label_create(root);
    lv_label_set_text(s_count, "Ticks: 0");
    lv_obj_set_style_text_color(s_count, lv_color_hex(0x8b949e), 0);
    lv_obj_add_event_cb(s_count, count_deleted, LV_EVENT_DELETE, NULL);

    lv_timer_create(tick, 100, NULL);
    xTaskCreatePinnedToCore(spin, "probe", 4096, NULL, 2, NULL, 1);
    s_block = malloc(4096);
    if (s_block) {
        memset(s_block, 0xA5, 4096);
    }
    FILE *f = fopen("/sdcard/apps/probe/manifest.json", "r");
    (void)f;
    lv_obj_t *top = lv_obj_create(lv_layer_top());
    lv_obj_set_size(top, 8, 8);
}

static void on_destroy(void)
{
    /* Deliberately releases nothing. */
}

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
};
AETHER_APP(APP)
