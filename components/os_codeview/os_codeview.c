#include "os_codeview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "codes.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_power.h"

/* Correction level M: the usual choice, and the right one here. A symbol on a
 * screen is not going to be rained on or folded; the damage a phone has to cope
 * with is glare and a bad angle, which more correction does not help with. It
 * would only make the symbol denser, which makes those worse. */
#define CODE_ECC   CODES_ECC_M

/* The quiet zone the specification asks for. Without it a scanner cannot find
 * the edge of the symbol against whatever is behind it. */
#define QUIET      4

static const char *const TOO_LONG[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Too long to fit in a code",
    [OS_LANG_ES] = "Demasiado largo para un código",
    [OS_LANG_FR] = "Trop long pour un code",
    [OS_LANG_DE] = "Zu lang für einen Code",
    [OS_LANG_IT] = "Troppo lungo per un codice",
    [OS_LANG_PT] = "Demasiado longo para um código",
};
static const char *const HINT[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Point a phone at it",
    [OS_LANG_ES] = "Apunta con el móvil",
    [OS_LANG_FR] = "Visez avec un téléphone",
    [OS_LANG_DE] = "Mit dem Handy darauf zielen",
    [OS_LANG_IT] = "Inquadra con il telefono",
    [OS_LANG_PT] = "Aponta o telemóvel",
};

static const char *pick(const char *const t[])
{
    const char *s = t[os_i18n_lang()];
    return s ? s : t[OS_LANG_EN];
}

/* The view owns these until it is popped. */
static char      *s_payload;
static char      *s_caption;
static uint16_t  *s_px;            /* RGB565, the symbol at its final size */
static lv_image_dsc_t s_dsc;
static int        s_bright_was = -1;

static void free_pixels(void)
{
    if (s_px) { free(s_px); s_px = NULL; }
    memset(&s_dsc, 0, sizeof s_dsc);
}

/* Draw the symbol into an RGB565 buffer at exactly the size it will occupy.
 *
 * Not a scaled image: LVGL's transform interpolates, and an interpolated QR is
 * a blurred QR, which is the one thing a scanner cannot forgive. Every module
 * becomes an exact square of pixels here, so what reaches the panel is what the
 * encoder produced.
 *
 * Written straight into the buffer rather than through canvas drawing calls --
 * it is an array of pixels, and a few thousand rectangle operations to fill it
 * would be slower for no gain. */
static bool render(const codes_qr_t *q, int budget)
{
    int span = q->size + 2 * QUIET;
    int scale = budget / span;
    if (scale < 1) return false;                 /* no room to draw it at all */
    int px = span * scale;

    size_t bytes = (size_t)px * px * 2;
    s_px = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!s_px) s_px = heap_caps_malloc(bytes, MALLOC_CAP_DEFAULT);
    if (!s_px) return false;

    /* White, including the quiet zone: a symbol drawn on the app's dark
     * background would have no border to be found against. */
    for (size_t i = 0; i < (size_t)px * px; i++) s_px[i] = 0xFFFF;

    for (int my = 0; my < q->size; my++)
        for (int mx = 0; mx < q->size; mx++) {
            if (!codes_qr_get(q, mx, my)) continue;
            int x0 = (mx + QUIET) * scale, y0 = (my + QUIET) * scale;
            for (int dy = 0; dy < scale; dy++) {
                uint16_t *row = s_px + (size_t)(y0 + dy) * px + x0;
                for (int dx = 0; dx < scale; dx++) row[dx] = 0x0000;
            }
        }

    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = (uint16_t)px;
    s_dsc.header.h = (uint16_t)px;
    s_dsc.header.stride = (uint32_t)px * 2;
    s_dsc.data = (const uint8_t *)s_px;
    s_dsc.data_size = (uint32_t)bytes;
    return true;
}

static lv_obj_t *centred_label(lv_obj_t *root, const char *text, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(root);
    lv_label_set_text(l, text ? text : "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 14, LV_PART_MAIN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    codes_qr_t q;
    lv_obj_update_layout(root);
    int cw = lv_obj_get_content_width(root);
    int ch = lv_obj_get_content_height(root);
    /* Leave room underneath for the caption and the hint. Square, so whichever
     * side is shorter decides. */
    int budget = (cw < ch - 120 ? cw : ch - 120);

    if (!s_payload || !codes_qr_encode(s_payload, CODE_ECC, &q) ||
        !render(&q, budget)) {
        centred_label(root, pick(TOO_LONG), 0xf0b429);
        if (s_caption) centred_label(root, s_caption, 0x8b949e);
        return;
    }

    /* A white plate a little larger than the symbol. The quiet zone is already
     * in the bitmap; this is what keeps the corner rounding off the modules. */
    lv_obj_t *plate = lv_obj_create(root);
    lv_obj_set_size(plate, s_dsc.header.w + 16, s_dsc.header.h + 16);
    lv_obj_set_style_bg_color(plate, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_radius(plate, 12, LV_PART_MAIN);
    lv_obj_set_style_border_width(plate, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(plate, 0, LV_PART_MAIN);
    lv_obj_remove_flag(plate, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(plate, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *img = lv_image_create(plate);
    lv_image_set_src(img, &s_dsc);
    lv_obj_center(img);

    if (s_caption && s_caption[0]) centred_label(root, s_caption, 0xe6edf3);
    centred_label(root, pick(HINT), 0x6e7681);

    /* Bright, and awake.
     *
     * board_set_brightness() and NOT os_power_set_brightness(): the latter
     * persists to NVS, so turning the screen up to be photographed would quietly
     * rewrite the user's preference. The panel is told directly and the stored
     * value is left alone; on_destroy asks os_power what that value was and puts
     * the panel back to it. The wake lock is for the same reason -- a screen
     * that blanks while somebody is pointing a phone at it is a screen that did
     * not do the one thing it was opened for. */
    s_bright_was = os_power_brightness();
    board_set_brightness(100);
    os_power_wake_lock();
}

static void on_destroy(void)
{
    if (s_bright_was >= 0) {
        board_set_brightness((uint8_t)s_bright_was);
        os_power_wake_unlock();
        s_bright_was = -1;
    }
    free_pixels();
    free(s_payload); s_payload = NULL;
    free(s_caption); s_caption = NULL;
}

void os_codeview_show(const char *payload, const char *title, const char *caption)
{
    if (!payload) return;
    free(s_payload);
    free(s_caption);
    s_payload = strdup(payload);
    s_caption = caption ? strdup(caption) : NULL;

    static os_view_t v;
    static char t[40];
    snprintf(t, sizeof t, "%s", title ? title : "");
    v.title = t;
    v.on_create = on_create;
    v.on_destroy = on_destroy;
    os_view_push(&v);
}
