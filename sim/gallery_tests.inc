/* Real Gallery widgets and worker seam, with independent PNG color vectors.
 * run_gallery.py supplies an isolated card and all fixture files. */
static int gallery_failures;
static bool gallery_released;
static void gallery_trace_event(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_RELEASED) {
        gallery_released = true;
    }
}

static void gallery_check(const char *name, bool ok)
{
    printf("  %s %s\n", ok ? "ok" : "FAIL", name);
    if (!ok) {
        gallery_failures++;
    }
}

static void gallery_wait(int milliseconds)
{
    int64_t end = esp_timer_get_time() + (int64_t)milliseconds * 1000;
    while (esp_timer_get_time() < end) {
        sim_tick();
        usleep(2000);
    }
}

static lv_obj_t *gallery_find_label(lv_obj_t *root, const char *needle)
{
    if (!lv_obj_is_visible(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_label_class) && strstr(lv_label_get_text(root), needle)) {
        return root;
    }
    for (int i = (int)lv_obj_get_child_count(root) - 1; i >= 0; i--) {
        lv_obj_t *found = gallery_find_label(lv_obj_get_child(root, i), needle);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static lv_obj_t *gallery_active_root(lv_obj_t *root)
{
    if (root == lv_screen_active() && !strcmp(os_app_current(), "gallery")) {
        const os_app_t *app = os_app_find("gallery");
        lv_obj_t *title = gallery_find_label(root, os_app_name(app));
        if (title) {
            root = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(title)));
        }
    }
    return root;
}

static lv_obj_t *gallery_label(lv_obj_t *root, const char *needle)
{
    return gallery_find_label(gallery_active_root(root), needle);
}

static lv_obj_t *gallery_image_object(lv_obj_t *root, int minimum)
{
    root = gallery_active_root(root);
    if (!lv_obj_is_visible(root)) {
        return NULL;
    }
    if (lv_obj_check_type(root, &lv_image_class)) {
        const void *source = lv_image_get_src(root);
        if (source && lv_image_src_get_type(source) == LV_IMAGE_SRC_VARIABLE) {
            const lv_image_dsc_t *image = source;
            if (image->header.cf == LV_COLOR_FORMAT_RGB565 && image->header.w > (uint32_t)minimum) {
                return root;
            }
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = gallery_image_object(lv_obj_get_child(root, i), minimum);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static int gallery_object_count(lv_obj_t *root)
{
    int count = 1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
        count += gallery_object_count(lv_obj_get_child(root, i));
    }
    return count;
}

static bool gallery_pointer_label(const char *needle)
{
    lv_obj_t *label = gallery_label(lv_layer_top(), needle);
    if (!label) {
        label = gallery_label(lv_screen_active(), needle);
    }
    if (!label) {
        return false;
    }
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    int x = (area.x1 + area.x2) / 2, y = (area.y1 + area.y2) / 2;
    os_ui_sim_touch(x, y, true);
    gallery_wait(40);
    os_ui_sim_touch(x, y, false);
    gallery_wait(120);
    return true;
}

static void gallery_drag(lv_obj_t *stage, bool horizontal, bool left)
{
    gallery_released = false;
    lv_obj_add_event_cb(stage, gallery_trace_event, LV_EVENT_ALL, NULL);
    lv_area_t area;
    lv_obj_get_coords(stage, &area);
    int x1 = horizontal ? area.x1 + lv_area_get_width(&area) * 3 / 4 : (area.x1 + area.x2) / 2;
    int y1 = horizontal ? (area.y1 + area.y2) / 2 : area.y1 + lv_area_get_height(&area) / 4;
    int x2 = horizontal ? area.x1 + lv_area_get_width(&area) / 4 : x1;
    int y2 = horizontal ? y1 : area.y1 + lv_area_get_height(&area) * 3 / 4;
    if (horizontal && !left) {
        int swap = x1;
        x1 = x2;
        x2 = swap;
    }
    os_ui_sim_touch(x1, y1, true);
    gallery_wait(40);
    for (int step = 1; step <= 12; step++) {
        os_ui_sim_touch(x1 + (x2 - x1) * step / 12, y1 + (y2 - y1) * step / 12, true);
        gallery_wait(12);
    }
    os_ui_sim_touch(x2, y2, false);
    const int64_t deadline = esp_timer_get_time() + 200000;
    while (!gallery_released && esp_timer_get_time() < deadline) {
        sim_tick();
        usleep(1000);
    }
    lv_obj_remove_event_cb(stage, gallery_trace_event);
    gallery_check("the pointer release reached the image stage", gallery_released);
}

static bool gallery_until(const char *label, int milliseconds)
{
    int64_t end = esp_timer_get_time() + (int64_t)milliseconds * 1000;
    do {
        if (gallery_label(lv_screen_active(), label)) {
            return true;
        }
        gallery_wait(20);
    } while (esp_timer_get_time() < end);
    return false;
}

static void gallery_shot(const char *name)
{
    const char *directory = getenv("AETHER_GALLERY_SHOTS");
    if (!directory) {
        return;
    }
    char path[768];
    snprintf(path, sizeof path, "%s/%s-%s.bmp", directory, getenv("AETHER_PANEL"), name);
    os_ui_sim_screenshot(path);
}

static int run_gallery_test(void)
{
    for (int i = 0; i < 2500 && !os_app_count(); i++) {
        sim_tick();
        usleep(2000);
    }
    harness_unlock();
    gallery_wait(100);
    gallery_failures = 0;
    const uint16_t expected[4] = {0xf800, 0x07e0, 0x001f, 0xffff};
    const char *vectors[] = {"/sdcard/vectors/rgba.png", "/sdcard/vectors/palette.png"};
    for (unsigned n = 0; n < 2; n++) {
        gallery_image_t image = {0};
        bool loaded = gallery_image_load(vectors[n], 100, 100, false, false, &image);
        gallery_check(n ? "palette PNG: RGB and transparent white" : "RGBA PNG: RGB and transparent white",
            loaded && image.width == 2 && image.height == 2 &&
                memcmp(image.pixels, expected, sizeof expected) == 0);
        gallery_image_free(&image);
    }
    gallery_image_t invalid = {0};
    gallery_check("malformed and oversized headers fail before decode",
        !gallery_image_load("/sdcard/vectors/truncated.jpg", 100, 100, false, false, &invalid) &&
            !gallery_image_load("/sdcard/vectors/oversized.png", 100, 100, false, false, &invalid));
    gallery_image_free(&invalid);
    gallery_check("Adam7 retains the known colors through the full-decoder fallback",
        gallery_image_load("/sdcard/vectors/adam7.png", 100, 100, false, false, &invalid) &&
            memcmp(invalid.pixels, expected, sizeof expected) == 0);
    gallery_image_free(&invalid);
    gallery_check("QR workspace is bounded for a narrow panorama",
        gallery_image_load("/sdcard/vectors/panorama.png", 100, 100, false, true, &invalid) && invalid.gray &&
            invalid.gray_width <= 992 && invalid.gray_height <= 992 &&
            (size_t)invalid.gray_width * invalid.gray_height < 300000);
    gallery_image_free(&invalid);
    for (int filter = 0; filter < 5; filter++) {
        char path[96];
        snprintf(path, sizeof path, "/sdcard/vectors/filter-%d.png", filter);
        gallery_image_t vector = {0};
        gallery_check("each PNG filter reconstructs the known pixels across split IDAT",
            gallery_image_load(path, 100, 100, false, false, &vector) &&
                memcmp(vector.pixels, expected, sizeof expected) == 0);
        gallery_image_free(&vector);
    }
    const char *corrupt[] = {"bad-filter.png", "too-many-rows.png", "bad-crc.png"};
    for (int n = 0; n < 3; n++) {
        char path[96];
        snprintf(path, sizeof path, "/sdcard/vectors/%s", corrupt[n]);
        gallery_check(
            "corrupt PNG data is rejected", !gallery_image_load(path, 100, 100, false, false, &invalid));
        gallery_image_free(&invalid);
    }
    const uint16_t gray_expected[] = {0xffff, 0, 0xffff, 0, 0xffff, 0};
    gallery_check("one-bit grayscale respects padding at each row",
        gallery_image_load("/sdcard/vectors/gray1.png", 100, 100, false, false, &invalid) &&
            memcmp(invalid.pixels, gray_expected, sizeof gray_expected) == 0);
    gallery_image_free(&invalid);
    bool rgb16_ok = gallery_image_load("/sdcard/vectors/rgb16.png", 100, 100, false, false, &invalid);
    gallery_check("16-bit RGB and transparency retain the known colors",
        rgb16_ok && memcmp(invalid.pixels, expected, sizeof expected) == 0);
    if (!rgb16_ok) {
        printf("    16-bit fixture did not decode\n");
    } else if (memcmp(invalid.pixels, expected, sizeof expected)) {
        const uint16_t *p = (const uint16_t *)invalid.pixels;
        printf("    16-bit pixels: %04x %04x %04x %04x\n", p[0], p[1], p[2], p[3]);
    }
    gallery_image_free(&invalid);
    gallery_image_t large = {0};
    gallery_check("large RGBA PNG fits the viewer without a transform",
        gallery_image_load("/sdcard/DCIM/bench.png", 400, 800, false, false, &large) &&
            large.original_width == 1480 && large.original_height == 1480 && large.width == 400 &&
            large.height == 800);
    gallery_image_free(&large);
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        gallery_wait(100);
        os_app_open("gallery");
        gallery_check("library asynchronously reaches the card", gallery_until("bench.jpg", 3000));
        gallery_wait(1000);
        gallery_shot(wide ? "grid-wide" : "grid");
        gallery_check("tap the image's filename opens its viewer",
            gallery_pointer_label("bench.jpg") && os_view_depth() == 2);
        gallery_wait(600);
        lv_obj_t *image = gallery_image_object(lv_screen_active(), 300);
        gallery_check("JPEG is a native-size RGB565 bitmap", image != NULL);
        gallery_check(
            "a photo without a code has no QR control", !gallery_label(lv_screen_active(), "Code detected"));
        gallery_shot(wide ? "viewer-wide" : "viewer");
        gallery_check(
            "More opens metadata", gallery_pointer_label("…") && gallery_pointer_label("Information"));
        gallery_check("metadata retains original dimensions and format",
            gallery_label(lv_layer_top(), "1280 × 720") && gallery_label(lv_layer_top(), "JPEG"));
        gallery_shot(wide ? "info-wide" : "info");
        os_modal_close();
        if (image) {
            lv_obj_t *stage = lv_obj_get_parent(image);
            const int overlays = (int)lv_obj_get_child_count(lv_layer_top());
            gallery_drag(stage, false, false);
            gallery_check("vertical drags do not open the notification shade",
                (int)lv_obj_get_child_count(lv_layer_top()) == overlays && os_view_depth() == 2);
            gallery_drag(stage, true, false);
            gallery_check("right swipe selects previous image", gallery_until("bench-qr.png", 2000));
            gallery_check("QR remains hidden until a result arrives",
                !gallery_label(lv_screen_active(), "Code detected"));
            gallery_check("a transparent PNG QR is detected", gallery_until("Code detected", 4000));
            gallery_shot(wide ? "qr-wide" : "qr");
            lv_obj_t *qrimage = gallery_image_object(lv_screen_active(), 100);
            if (qrimage) {
                const lv_image_dsc_t *pixels = lv_image_get_src(qrimage);
                gallery_check("transparent QR background is white",
                    pixels->data && ((const uint16_t *)pixels->data)[0] == 0xffff);
                gallery_drag(lv_obj_get_parent(qrimage), true, true);
                gallery_check("next photo immediately hides the old QR action",
                    !gallery_label(lv_screen_active(), "Code detected"));
                gallery_check("left swipe returns to the next image", gallery_until("bench.jpg", 2000));
            }
        }
        os_view_pop();
        gallery_wait(500);
        gallery_check("empty subfolder has an explicit empty state",
            gallery_pointer_label("Empty") && gallery_until("No images", 2000));
        os_view_pop();
        gallery_wait(500);
        rename("/sdcard/DCIM/Empty", "/sdcard/DCIM/Empty.away");
        gallery_check("a folder that cannot be read says so",
            gallery_pointer_label("Empty") && gallery_until("Could not read this folder", 2000));
        gallery_shot(wide ? "error-wide" : "error");
        rename("/sdcard/DCIM/Empty.away", "/sdcard/DCIM/Empty");
        gallery_check("and is read on the next try",
            gallery_pointer_label("Try again") && gallery_until("No images", 2000));
        os_view_pop();
        gallery_wait(500);
        gallery_check("large folder is reachable",
            gallery_pointer_label("Catalog") && gallery_until("image-0000.png", 4000));
        gallery_wait(300);
        gallery_check("five thousand images keep a bounded widget tree",
            gallery_object_count(lv_screen_active()) < 700);
        gallery_shot(wide ? "catalog-wide" : "catalog");
        os_app_home();
        gallery_wait(250);
    }
    app_gallery_show("/sdcard/DCIM/bench.jpg");
    gallery_wait(800);
    os_ui_set_rotation_mode(0);
    gallery_wait(800);
    os_ui_set_rotation_mode(90);
    gallery_wait(800);
    lv_obj_t *rotated = gallery_image_object(lv_screen_active(), 300);
    gallery_check("live rotation keeps the viewer and fits the new stage",
        rotated && os_view_depth() == 2 &&
            lv_obj_get_width(rotated) <= lv_obj_get_width(lv_obj_get_parent(rotated)) &&
            lv_obj_get_height(rotated) <= lv_obj_get_height(lv_obj_get_parent(rotated)));
    os_app_home();
    const char *info_labels[] = {
        "Information", "Información", "Informations", "Informationen", "Informazioni", "Informações"};
    int audit_before = s_audit_bad + s_theme_bad;
    for (int language = 0; language < OS_LANG_COUNT; language++) {
        os_i18n_set_lang((os_lang_t)language);
        app_gallery_show("/sdcard/DCIM/bench.jpg");
        gallery_wait(700);
        audit_all_layers("gallery", OS_LANG_LABELS[language]);
        gallery_pointer_label("…");
        audit_all_layers("gallery", OS_LANG_LABELS[language]);
        gallery_check("localized metadata opens", gallery_pointer_label(info_labels[language]));
        audit_all_layers("gallery", OS_LANG_LABELS[language]);
        os_modal_close();
        os_app_home();
    }
    gallery_check(
        "viewer and More resolve all glyphs in six languages", s_audit_bad + s_theme_bad == audit_before);
    os_i18n_set_lang(OS_LANG_EN);
    app_gallery_show("/sdcard/Delete/me.png");
    gallery_wait(700);
    gallery_pointer_label("…");
    gallery_pointer_label("Delete");
    gallery_check("delete asks for confirmation", gallery_label(lv_layer_top(), "me.png") != NULL);
    gallery_pointer_label("Cancel");
    struct stat file_status;
    gallery_check("cancel preserves the image", stat("/sdcard/Delete/me.png", &file_status) == 0);
    gallery_pointer_label("…");
    gallery_pointer_label("Delete");
    gallery_pointer_label("Delete");
    gallery_wait(500);
    gallery_check("confirmed deletion returns to the empty folder",
        stat("/sdcard/Delete/me.png", &file_status) != 0 && os_view_depth() == 1 &&
            gallery_until("No images", 1000));
    os_app_home();
    os_ui_set_rotation_mode(0);
    for (int i = 0; i < 8; i++) {
        app_gallery_show("/sdcard/DCIM/bench.png");
        gallery_wait(20);
        os_app_home();
        gallery_wait(20);
    }
    gallery_wait(1000);
    gallery_check("rapid open/close leaves Home and no overlay",
        !strcmp(os_app_current(), "launcher") && !os_modal_is_open());
    printf("gallery: %d failed\n", gallery_failures);
    return gallery_failures ? 1 : 0;
}
