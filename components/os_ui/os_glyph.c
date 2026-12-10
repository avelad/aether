/* os_glyph — see the header. */
#include "os_glyph.h"

#include <string.h>

/* The image child, when the glyph shows one. */
static lv_obj_t *glyph_image(lv_obj_t *glyph)
{
    return lv_obj_get_child_count(glyph) ? lv_obj_get_child(glyph, 0) : NULL;
}

lv_obj_t *os_glyph_create(lv_obj_t *parent, const char *sym, const void *img, const lv_font_t *font,
    uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    os_glyph_set(l, sym, img);
    return l;
}

void os_glyph_set(lv_obj_t *glyph, const char *sym, const void *img)
{
    if (!glyph) {
        return;
    }
    lv_obj_t *im = glyph_image(glyph);
    if (!img) {
        if (im) {
            lv_obj_delete(im);
            lv_obj_set_size(glyph, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        }
        const char *cur = lv_label_get_text(glyph);
        if (!cur || strcmp(cur, sym ? sym : "") != 0) {
            lv_label_set_text(glyph, sym ? sym : "");
        }
        return;
    }
    if (im && lv_image_get_src(im) == img) {
        return;
    }
    const int32_t h = lv_font_get_line_height(lv_obj_get_style_text_font(glyph, LV_PART_MAIN));
    lv_label_set_text(glyph, "");
    lv_obj_set_size(glyph, h, h);
    if (!im) {
        im = lv_image_create(glyph);
        lv_obj_set_clickable(im, false);
        lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_image_recolor(im, lv_obj_get_style_text_color(glyph, LV_PART_MAIN), LV_PART_MAIN);
    }
    lv_image_set_src(im, img);
    lv_obj_set_size(im, h, h);
    lv_image_set_inner_align(im, LV_IMAGE_ALIGN_CONTAIN);
    lv_obj_center(im);
}

void os_glyph_set_color(lv_obj_t *glyph, uint32_t color)
{
    if (!glyph) {
        return;
    }
    lv_obj_set_style_text_color(glyph, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_t *im = glyph_image(glyph);
    if (im) {
        lv_obj_set_style_image_recolor(im, lv_color_hex(color), LV_PART_MAIN);
    }
}
