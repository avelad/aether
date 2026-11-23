/* Shared decoder and real consumers. Expectations are known pixels, native
 * draws, UI-thread completion, bounded requests and cancellation on close. */
#include "image_decode.h"
#include <pthread.h>
static pthread_t images_ui_thread;
static int images_callbacks;
static bool images_callback_on_ui;
static image_bitmap_t images_result;
/* Files' virtual-row helper scrolls mounted overscan rows into the viewport
 * and waits for the shared list's scroll/tap guard before a pointer press. */
static bool files_open_row(const char *name);

static void images_done(uint32_t request, image_bitmap_t *bitmap, void *user)
{
    (void)request;
    (void)user;
    images_callbacks++;
    images_callback_on_ui = pthread_equal(pthread_self(), images_ui_thread);
    images_result = *bitmap;
    memset(bitmap, 0, sizeof *bitmap);
}

static lv_obj_t *images_find(lv_obj_t *root, lv_color_format_t format, uint32_t minimum)
{
    if (!lv_obj_is_visible(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_image_class)) {
        const void *source = lv_image_get_src(root);
        if (source && lv_image_src_get_type(source) == LV_IMAGE_SRC_VARIABLE) {
            const lv_image_dsc_t *image = source;
            if (image->header.cf == format && image->header.w >= minimum && image->data) {
                return root;
            }
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *image = images_find(lv_obj_get_child(root, i), format, minimum);
        if (image) {
            return image;
        }
    }
    return NULL;
}

static lv_obj_t *images_until(lv_color_format_t format, uint32_t minimum, int milliseconds)
{
    int64_t end = esp_timer_get_time() + (int64_t)milliseconds * 1000;
    lv_obj_t *image = NULL;
    do {
        gallery_wait(20);
        image = images_find(lv_screen_active(), format, minimum);
    } while (!image && esp_timer_get_time() < end);
    return image;
}

/* At (latitude 0, longitude lon), Web Mercator is exactly on the equator.
 * Fixture channels independently encode tile column, zoom and row. Check
 * every visible tile during loading, rather than just one final image. */
static struct {
    int dx, dy;
    const void *widget, *source;
} images_cells[32];
static unsigned images_cells_n;

static bool images_map_identity(lv_obj_t *root, int zoom, double lon, unsigned *count)
{
    if (!lv_obj_is_visible(root)) {
        return true;
    }
    if (lv_obj_check_type(root, &lv_image_class)) {
        const lv_image_dsc_t *image = lv_image_get_src(root);
        if (image && image->header.cf == LV_COLOR_FORMAT_RGB565 && image->header.w == 256) {
            lv_obj_t *stage = lv_obj_get_parent(root);
            lv_area_t a, b;
            lv_obj_get_coords(root, &a);
            lv_obj_get_coords(stage, &b);
            int dx =
                (int)lround((a.x1 - b.x1 - lv_obj_get_width(stage) / 2) / 256.0 + lon / 360.0 * (1 << zoom));
            int dy = (int)lround((a.y1 - b.y1 - lv_obj_get_height(stage) / 2) / 256.0);
            uint16_t c = ((const uint16_t *)image->data)[0];
            if (abs((int)(c >> 11) - (dx + 5) * 2) > 1 || abs((int)((c >> 5) & 63) - (zoom - 16) * 16) > 1 ||
                abs((int)(c & 31) - (dy + 5) * 2) > 1) {
                printf("    misplaced tile z%d at %d,%d: %04x\n", zoom, dx, dy, c);
                return false;
            }
            unsigned i = 0;
            while (i < images_cells_n && (images_cells[i].dx != dx || images_cells[i].dy != dy)) {
                i++;
            }
            if (i < images_cells_n) {
                if (images_cells[i].widget != root || images_cells[i].source != image) {
                    printf("    loaded tile %d,%d changed widget/source while neighbours loaded\n", dx, dy);
                    return false;
                }
            } else if (images_cells_n < 32) {
                images_cells[i].dx = dx;
                images_cells[i].dy = dy;
                images_cells[i].widget = root;
                images_cells[i].source = image;
                images_cells_n++;
            }
            (*count)++;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        if (!images_map_identity(lv_obj_get_child(root, i), zoom, lon, count)) {
            return false;
        }
    }
    return true;
}

static bool images_map_loading(int zoom, double lon)
{
    images_cells_n = 0;
    unsigned samples = 0;
    lv_obj_update_layout(lv_screen_active());
    bool ok = images_map_identity(lv_screen_active(), zoom, lon, &samples);
    for (int i = 0; i < 70; i++) {
        gallery_wait(20);
        ok = images_map_identity(lv_screen_active(), zoom, lon, &samples) && ok;
    }
    return ok && samples > 0;
}

static int run_image_decode_test(void)
{
    for (int i = 0; i < 2500 && !os_app_count(); i++) {
        sim_tick();
        usleep(2000);
    }
    harness_unlock();
    gallery_failures = 0;
    images_ui_thread = pthread_self();
    uint8_t encoded[1024];
    FILE *file = fopen("/sdcard/vectors/rgba.png", "rb");
    size_t length = file ? fread(encoded, 1, sizeof encoded, file) : 0;
    if (file) {
        fclose(file);
    }
    image_bitmap_t bitmap = {0};
    const uint8_t bgra[] = {0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 255, 0, 0, 0, 0};
    gallery_check("shared PNG preserves straight alpha in LVGL channel order",
        image_decode_png(encoded, length, IMAGE_DECODE_ARGB8888, 0, &bitmap) && bitmap.bytes == sizeof bgra &&
            !memcmp(bitmap.pixels, bgra, sizeof bgra));
    image_bitmap_free(&bitmap);
    const uint16_t matte[] = {0xf800, 0x07e0, 0x001f, 0x0862};
    gallery_check("each RGB565 caller chooses its own transparency background",
        image_decode_png(encoded, length, IMAGE_DECODE_RGB565, 0x0b0e12, &bitmap) &&
            !memcmp(bitmap.pixels, matte, sizeof matte));
    image_bitmap_free(&bitmap);
    image_file_options_t options = {.png_format = IMAGE_DECODE_ARGB8888, .fit_width = 100, .fit_height = 100};
    images_callbacks = 0;
    uint32_t requests[32];
    for (int i = 0; i < 32; i++) {
        requests[i] = image_decode_submit("/sdcard/vectors/rgba.png", &options, images_done, NULL);
    }
    gallery_check("the shared queue rejects its thirty-third outstanding request",
        requests[31] && !image_decode_submit("/sdcard/vectors/rgba.png", &options, images_done, NULL));
    for (int i = 0; i < 32; i++) {
        image_decode_cancel(requests[i]);
    }
    gallery_wait(200);
    gallery_check("cancellation suppresses queued and active completions", images_callbacks == 0);
    uint32_t request = image_decode_submit("/sdcard/vectors/rgba.png", &options, images_done, NULL);
    for (int i = 0; i < 200 && !images_callbacks; i++) {
        gallery_wait(10);
    }
    gallery_check("a completed request returns owned pixels on the UI thread",
        request && images_callbacks == 1 && images_callback_on_ui && images_result.pixels);
    image_bitmap_free(&images_result);

    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        gallery_wait(100);
        os_app_open("files");
        gallery_check("Files reaches the image folder",
            gallery_until("Images", 4000) && files_open_row("Images") && gallery_until("large.png", 4000));
        gallery_check("Files opens PNG content", files_open_row("large.png"));
        gallery_check("portrait delegates images to Gallery; landscape previews inline",
            !strcmp(os_app_current(), wide ? "files" : "gallery"));
        lv_obj_t *preview = images_until(LV_COLOR_FORMAT_RGB565, 100, 4000);
        gallery_check("the image consumer draws a fitted bitmap without an LVGL scale",
            preview && lv_image_get_scale_x(preview) == 256 && lv_image_get_scale_y(preview) == 256 &&
                lv_obj_get_width(preview) <= lv_obj_get_content_width(lv_obj_get_parent(preview)) &&
                lv_obj_get_height(preview) <= lv_obj_get_content_height(lv_obj_get_parent(preview)));
        gallery_shot(wide ? "files-wide" : "files");
        os_ui_set_rotation_mode(wide ? 0 : 90);
        gallery_wait(500);
        if (wide) {
            gallery_check("portrait Files returns to its folder list",
                !strcmp(os_app_current(), "files") && gallery_find_label(lv_screen_active(), "large.png"));
            os_ui_set_rotation_mode(90);
            gallery_wait(200);
        }
        preview = images_until(LV_COLOR_FORMAT_RGB565, 100, 3000);
        gallery_check("the image consumer refits its preview after rotation",
            preview && lv_obj_get_width(preview) <= lv_obj_get_content_width(lv_obj_get_parent(preview)));
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        gallery_wait(100);

        os_app_open("music");
        gallery_wait(150);
        gallery_check("Music reaches the album", gallery_pointer_label("Album"));
        gallery_check("Music opens a track without embedded art", gallery_pointer_label("tone.wav"));
        gallery_wait(300);
        gallery_check("Music does not borrow the folder PNG",
            images_find(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888, 100) == NULL);
        gallery_pointer_label(LV_SYMBOL_STOP);
        gallery_wait(100);
        gallery_check("Music opens a PNG embedded in APIC", gallery_pointer_label("Embedded PNG"));
        lv_obj_t *cover = images_until(LV_COLOR_FORMAT_ARGB8888, 100, 4000);
        gallery_check("Music draws its PNG cover natively and retains transparency",
            cover && lv_image_get_scale_x(cover) == 256 && lv_image_get_scale_y(cover) == 256);
        if (cover) {
            const lv_image_dsc_t *image = lv_image_get_src(cover);
            const uint8_t *corner = image->data + (image->header.h * 3 / 4) * image->header.stride +
                                    (image->header.w * 3 / 4) * 4;
            gallery_check("the transparent cover quadrant remains transparent", corner[3] == 0);
        }
        gallery_shot(wide ? "music-wide" : "music");
        gallery_pointer_label(LV_SYMBOL_STOP);
        os_app_home();
        gallery_wait(100);

        svc_tiles_set_enabled(false);
        app_maps_focus(0, 0, NULL);
        os_app_open("maps");
        for (int i = 0; i < 20 && app_maps_sim_zoom() != 14; i++) {
            click_text(LV_SYMBOL_MINUS);
        }
        lv_obj_t *tile = images_until(LV_COLOR_FORMAT_RGB565, 256, 4000);
        const lv_image_dsc_t *pixels = tile ? lv_image_get_src(tile) : NULL;
        gallery_check("Maps asynchronously decodes its known PNG tile",
            pixels && pixels->header.w == 256 && pixels->header.h == 256 &&
                ((const uint16_t *)pixels->data)[0] == 0xf81f);
        gallery_check("Maps does not call a pending PNG an absent tile",
            !gallery_find_label(lv_screen_active(), "No tiles on the card"));
        gallery_wait(1500);
        gallery_check("the complete offline PNG viewport finishes loading",
            !gallery_find_label(lv_screen_active(), "Loading") &&
                !gallery_find_label(lv_screen_active(), "No tiles on the card"));
        gallery_shot(wide ? "maps-png-wide" : "maps-png");
        sim_fs_watch("/sdcard/maps/");
        gallery_check("zoom accepts a new level while card images load", click_text(LV_SYMBOL_PLUS));
        gallery_wait(1800);
        tile = images_find(lv_screen_active(), LV_COLOR_FORMAT_RGB565, 256);
        pixels = tile ? lv_image_get_src(tile) : NULL;
        /* JPEG may round a channel by one: green must dominate both others. */
        uint16_t green = pixels ? ((const uint16_t *)pixels->data)[0] : 0;
        gallery_check("Maps loads the JPEG viewport on its background worker",
            pixels && pixels->header.w == 256 && (green & 0x07e0) >= 0x07c0 && (green & 0xf81f) <= 0x0801 &&
                !gallery_find_label(lv_screen_active(), "Loading") &&
                !gallery_find_label(lv_screen_active(), "No tiles on the card"));
        gallery_check(
            "zoom and JPEG completions perform no tile lookups on the UI thread", sim_fs_watch_count() == 0);
        sim_fs_watch(NULL);
        gallery_shot(wide ? "maps-jpeg-wide" : "maps-jpeg");
        sim_fs_watch("/sdcard/maps/");
        click_text(LV_SYMBOL_PLUS);
        gallery_wait(1800);
        tile = images_find(lv_screen_active(), LV_COLOR_FORMAT_RGB565, 256);
        pixels = tile ? lv_image_get_src(tile) : NULL;
        gallery_check("invalid JPEG falls back to PNG without blocking input",
            pixels && ((const uint16_t *)pixels->data)[0] == 0x07ff && sim_fs_watch_count() == 0);
        /* Change levels repeatedly before any completion can run. Cancelled
         * jobs must not replace the final level's cyan viewport with green. */
        for (int i = 0; i < 6; i++) {
            click_text(LV_SYMBOL_MINUS);
            click_text(LV_SYMBOL_PLUS);
        }
        gallery_wait(1800);
        tile = images_find(lv_screen_active(), LV_COLOR_FORMAT_RGB565, 256);
        pixels = tile ? lv_image_get_src(tile) : NULL;
        gallery_check("rapid zoom keeps the final level and its tiles",
            pixels && ((const uint16_t *)pixels->data)[0] == 0x07ff && app_maps_sim_zoom() == 16 &&
                sim_fs_watch_count() == 0);
        click_text(LV_SYMBOL_PLUS);
        gallery_check("every JPEG tile keeps its coordinate while z17 loads", images_map_loading(17, 0));
        click_text(LV_SYMBOL_PLUS);
        gallery_check("every JPEG tile keeps its coordinate while z18 loads", images_map_loading(18, 0));
        app_maps_focus(0, 0.002, NULL);
        gallery_check(
            "cached and new tiles keep their coordinates during pan", images_map_loading(18, 0.002));
        for (int i = 0; i < 8; i++) {
            click_text(LV_SYMBOL_MINUS);
            click_text(LV_SYMBOL_PLUS);
        }
        gallery_check("cancelled loads never paint a different region", images_map_loading(18, 0.002));
        sim_fs_watch(NULL);
        os_app_home();
        gallery_wait(100);
    }
    /* Retain the equatorial camera across close/open, with no explicit focus.
     * A receiver acquiring Madrid after a button zoom must not move that camera. */
    board_sim_gnss_fix(false);
    svc_gnss_set_enabled(true);
    gallery_wait(1200);
    os_app_open("maps");
    gallery_wait(200);
    gnss_state_t before_fix;
    svc_gnss_state(&before_fix);
    gallery_check("delayed location fixture starts without a fix", !before_fix.valid);
    click_text(LV_SYMBOL_MINUS);
    board_sim_gnss_fix(true);
    gallery_wait(1600);
    gnss_state_t after_fix;
    svc_gnss_state(&after_fix);
    gallery_check("a first GPS fix cannot move a camera manually zoomed with buttons",
        after_fix.valid && images_map_loading(17, 0.002));
    os_app_home();
    gallery_wait(100);
    for (int i = 0; i < 8; i++) {
        os_app_open("files");
        gallery_until("Images", 4000);
        files_open_row("Images");
        gallery_until("large.png", 4000);
        files_open_row("large.png");
        os_app_home();
        gallery_wait(20);
        app_maps_focus(0, 0, NULL);
        os_app_open("maps");
        gallery_wait(20);
        os_app_home();
        gallery_wait(20);
    }
    gallery_wait(500);
    gallery_check("rapid close cancels previews/tiles without reviving their UI",
        !strcmp(os_app_current(), "launcher"));
    printf("images: %d failed\n", gallery_failures);
    return gallery_failures ? 1 : 0;
}
