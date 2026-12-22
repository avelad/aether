/* UI-owned widgets and bitmap cache. Files and encoded images are read only
 * by the catalog/image workers; LVGL always draws already-fitted pixels. */
#define MUSIC_ACCENT  0xe48860
#define MUSIC_BG      0x111014
#define MUSIC_SURFACE 0x211e23
#define ART_MAX       (2 * 1024 * 1024)
#define THUMB_SIDE    80
#define THUMB_SLOTS   48

typedef struct thumb_binding thumb_binding_t;
typedef struct {
    char path[PATHBUF + NAME_LEN];
    long size;
    time_t mtime;
    uint32_t offset, length, request, used;
    unsigned pins;
    bool known;
    image_bitmap_t bitmap;
    lv_image_dsc_t image;
} thumb_t;
struct thumb_binding {
    thumb_binding_t *next;
    thumb_t *slot;
    lv_obj_t *image, *note;
};
EXT_RAM_BSS_ATTR static thumb_t s_thumbs[THUMB_SLOTS];
static thumb_binding_t *s_bindings;
static uint32_t s_thumb_clock;

static void bitmap_descriptor(lv_image_dsc_t *d, const image_bitmap_t *b)
{
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = b->format == IMAGE_DECODE_RGB565 ? LV_COLOR_FORMAT_RGB565 : LV_COLOR_FORMAT_ARGB8888;
    d->header.w = b->width;
    d->header.h = b->height;
    d->header.stride = b->stride;
    d->data = b->pixels;
    d->data_size = b->bytes;
}

static void thumb_clear(thumb_t *s)
{
    image_decode_cancel(s->request);
    lv_image_cache_drop(&s->image);
    image_bitmap_free(&s->bitmap);
    memset(s, 0, sizeof *s);
}

static void thumb_show(thumb_binding_t *b)
{
    if (!b->slot->bitmap.pixels) {
        return;
    }
    lv_image_set_src(b->image, &b->slot->image);
    lv_obj_center(b->image);
    lv_obj_set_hidden(b->image, false);
    lv_obj_set_hidden(b->note, true);
}

static void thumb_ready(uint32_t request, image_bitmap_t *bitmap, void *user)
{
    thumb_t *s = user;
    if (request != s->request) {
        return;
    }
    s->request = 0;
    s->known = true;
    s->bitmap = *bitmap;
    memset(bitmap, 0, sizeof *bitmap);
    if (!s->bitmap.pixels) {
        return;
    }
    bitmap_descriptor(&s->image, &s->bitmap);
    for (thumb_binding_t *b = s_bindings; b; b = b->next) {
        if (b->slot == s) {
            thumb_show(b);
        }
    }
}

static void thumb_deleted(lv_event_t *event)
{
    thumb_binding_t *b = lv_event_get_user_data(event);
    thumb_binding_t **p = &s_bindings;
    while (*p && *p != b) {
        p = &(*p)->next;
    }
    if (*p) {
        *p = b->next;
    }
    if (--b->slot->pins == 0 && b->slot->request) {
        thumb_clear(b->slot);
    }
    free(b);
}

static void thumb_retry(void)
{
    for (int i = 0; i < THUMB_SLOTS; i++) {
        thumb_t *s = &s_thumbs[i];
        if (!s->pins || s->request || s->known) {
            continue;
        }
        image_file_options_t options = {.offset = s->offset,
            .length = s->length,
            .encoded_limit = ART_MAX,
            .fit_width = THUMB_SIDE,
            .fit_height = THUMB_SIDE,
            .upscale = true,
            .png_format = IMAGE_DECODE_ARGB8888};
        s->request = image_decode_submit(s->path, &options, thumb_ready, s);
        if (!s->request) {
            break;
        }
    }
}

static lv_obj_t *flat_box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *text_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

/* A directory never supplies artwork for its tracks. No APIC means a note,
 * even when cover.jpg/cover.png happens to be next to the song. */
static lv_obj_t *track_thumb(lv_obj_t *parent, const char *directory, const track_t *t, bool folder)
{
    lv_obj_t *box = flat_box(parent);
    lv_obj_set_size(box, THUMB_SIDE, THUMB_SIDE);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x302930), 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_clip_corner(box, true, 0);
    lv_obj_t *note = text_label(
        box, folder ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO, &aether_font_26, folder ? 0xc6b1a5 : 0x8e818a);
    lv_obj_center(note);
    if (!t || !t->art_len || t->art_len > ART_MAX) {
        return box;
    }
    char path[PATHBUF + NAME_LEN];
    snprintf(path, sizeof path, "%s/%s", directory, t->file);
    thumb_t *slot = NULL;
    thumb_t *oldest = NULL;
    for (int i = 0; i < THUMB_SLOTS; i++) {
        thumb_t *s = &s_thumbs[i];
        if (!strcmp(s->path, path) && s->size == t->file_size && s->mtime == t->mtime &&
            s->offset == t->art_off && s->length == t->art_len) {
            slot = s;
            break;
        }
        if (!s->pins && (!oldest || s->used < oldest->used)) {
            oldest = s;
        }
    }
    if (!slot) {
        slot = oldest;
        if (!slot) {
            return box;
        }
        thumb_clear(slot);
        strlcpy(slot->path, path, sizeof slot->path);
        slot->size = t->file_size;
        slot->mtime = t->mtime;
        slot->offset = t->art_off;
        slot->length = t->art_len;
    }
    thumb_binding_t *b = calloc(1, sizeof *b);
    if (!b) {
        return box;
    }
    b->slot = slot;
    b->note = note;
    b->image = lv_image_create(box);
    lv_obj_set_hidden(b->image, true);
    lv_obj_center(b->image);
    b->next = s_bindings;
    s_bindings = b;
    slot->pins++;
    slot->used = ++s_thumb_clock;
    lv_obj_add_event_cb(box, thumb_deleted, LV_EVENT_DELETE, b);
    if (slot->bitmap.pixels) {
        thumb_show(b);
    } else if (!slot->request && !slot->known) {
        image_file_options_t options = {.offset = t->art_off,
            .length = t->art_len,
            .encoded_limit = ART_MAX,
            .fit_width = THUMB_SIDE,
            .fit_height = THUMB_SIDE,
            .upscale = true,
            .png_format = IMAGE_DECODE_ARGB8888};
        slot->request = image_decode_submit(path, &options, thumb_ready, slot);
    }
    return box;
}

static void set_enabled(lv_obj_t *b, bool on);
static void queue_cb(lv_event_t *e);
static void now_playing(lv_obj_t *root);
static void now_playing_destroy(void);
static void np_push(void);
static void browser_update(void);
static void np_prev_cb(void);
static void np_next_cb(void);
static void set_text_if(lv_obj_t *label, const char *text)
{
    if (label && text && strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void publish_np(void)
{
    pl_lock();
    int ti = cur_track();
    bool have = ti >= 0 && s_state != PL_STOPPED;
    track_t t;
    if (have) {
        t = s_pl[ti];
    }
    bool playing = s_state == PL_PLAYING;
    char path[PATHBUF + NAME_LEN] = "";
    if (have) {
        snprintf(path, sizeof path, "%s/%s", s_pl_dir, t.file);
    }
    bool prev = have && can_step(-1), next = have && can_step(1);
    pl_unlock();
    os_nowplaying_set_steps(prev ? np_prev_cb : NULL, next ? np_next_cb : NULL);
    if (have) {
        os_nowplaying_set_artwork(path, t.art_off, t.art_len);
        os_nowplaying_set(disp_title(&t), t.artist, playing);
        os_nowplaying_set_progress(s_pos_sec, s_dur_sec);
    } else {
        os_nowplaying_clear();
    }
    browser_update();
}
static void np_open_cb(void)
{
    os_app_open("music");
    np_push();
}
static void np_toggle_cb(void)
{
    if (s_task == NULL || s_task_done) {
        player_start_pos(s_index);
    } else {
        s_state = s_state == PL_PLAYING ? PL_PAUSED : PL_PLAYING;
    }
    publish_np();
}
static void playpause_cb(lv_event_t *e)
{
    (void)e;
    np_toggle_cb();
}
static void np_stop_cb(void)
{
    s_stop_req = true;
    s_state = PL_STOPPED;
    publish_np();
}
static void stop_cb(lv_event_t *e)
{
    (void)e;
    np_stop_cb();
    os_view_pop();
}
static void step(int dir)
{
    if (!can_step(dir)) {
        return;
    }
    int to = s_index + dir;
    if (to < 0) {
        to = s_order_n - 1;
    } else if (to >= s_order_n) {
        to = 0;
    }
    player_start_pos(to);
}
static void np_prev_cb(void)
{
    step(-1);
}
static void np_next_cb(void)
{
    step(1);
}
static void prev_cb(lv_event_t *e)
{
    (void)e;
    step(-1);
}
static void next_cb(lv_event_t *e)
{
    (void)e;
    step(1);
}
static void seek_by(int delta)
{
    if (!s_task || !s_dur_sec) {
        return;
    }
    long to = (long)s_pos_sec + delta;
    if (to < 0) {
        to = 0;
    }
    if (to >= s_dur_sec) {
        to = s_dur_sec - 1;
    }
    s_seek_req = (int)to;
}
static void back10_cb(lv_event_t *e)
{
    (void)e;
    seek_by(-10);
}
static void fwd30_cb(lv_event_t *e)
{
    (void)e;
    seek_by(30);
}
static void bar_cb(lv_event_t *e)
{
    if (s_dur_sec) {
        s_seek_req = (int)((int64_t)lv_slider_get_value(lv_event_get_target(e)) * s_dur_sec / 1000);
    }
}
static void shuffle_cb(lv_event_t *e)
{
    (void)e;
    pl_lock();
    int current = cur_track();
    s_shuffle = !s_shuffle;
    rebuild_order(current);
    pl_unlock();
    publish_np();
}
static void repeat_cb(lv_event_t *e)
{
    (void)e;
    if (s_repeat == REP_OFF) {
        s_repeat = REP_ALL;
    } else if (s_repeat == REP_ALL) {
        s_repeat = REP_ONE;
    } else {
        s_repeat = REP_OFF;
    }
    publish_np();
}
static void set_enabled(lv_obj_t *b, bool on)
{
    lv_obj_set_clickable(b, on);
    lv_obj_set_style_opa(b, on ? LV_OPA_COVER : LV_OPA_40, 0);
}
static lv_obj_t *round_btn(
    lv_obj_t *parent, const char *symbol, int size, uint32_t color, lv_event_cb_t callback)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(0xf6eee9), 0);
    lv_obj_t *l = text_label(b, symbol, &aether_font_26, 0xf6eee9);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, callback, LV_EVENT_CLICKED, NULL);
    return b;
}
/* A short list may have nowhere to scroll. Suppress a row activation after
 * finger movement even when LVGL could not emit a SCROLL event. */
static lv_point_t s_row_press;
static bool s_row_dragged;
static void row_gesture(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        s_row_dragged = false;
    }
    lv_indev_t *input = lv_indev_active();
    if (!input) {
        return;
    }
    lv_point_t point;
    lv_indev_get_point(input, &point);
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        s_row_press = point;
        s_row_dragged = false;
    } else if (abs(point.x - s_row_press.x) > 16 || abs(point.y - s_row_press.y) > 16) {
        s_row_dragged = true;
    }
}
static void guard_music_row(lv_obj_t *row)
{
    lv_obj_add_event_cb(row, row_gesture, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(row, row_gesture, LV_EVENT_PRESSING, NULL);
}

/* ================= queue ================= */

static lv_obj_t *s_qlist;

static void qrow_cb(lv_event_t *e)
{
    if (s_row_dragged || os_list_click_blocked(s_qlist, e)) {
        return;
    }
    player_start_pos((int)(intptr_t)lv_event_get_user_data(e));
    os_view_pop();                 /* back to the track you just chose */
}

/* One row of the queue. `pos` is a position in the play order, so with shuffle
 * on this lists the deck rather than the folder -- what will actually happen,
 * not what the card happens to contain. */
static void queue_row(lv_obj_t *parent, int pos, bool playing)
{
    int ti = track_at(pos);
    if (ti < 0) {
        return;
    }
    const track_t *tr = &s_pl[ti];

    lv_obj_t *row = lv_button_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 112);   /* §2's floor -- a HEIGHT, see os_metrics.h */
    lv_obj_set_style_bg_color(row, lv_color_hex(playing ? MUSIC_SURFACE : MUSIC_BG), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    guard_music_row(row);
    if (playing) {
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 3, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(MUSIC_ACCENT), LV_PART_MAIN);
    } else {
        lv_obj_add_event_cb(row, qrow_cb, LV_EVENT_CLICKED, (void *)(intptr_t)pos);
    }

    track_thumb(row, s_pl_dir, tr, false);
    lv_obj_t *ic = lv_label_create(row);
    lv_label_set_text(ic, playing ? LV_SYMBOL_VOLUME_MAX : "");
    lv_obj_set_style_text_color(ic, lv_color_hex(playing ? MUSIC_ACCENT : 0x4c8dff), LV_PART_MAIN);

    lv_obj_t *col = lv_obj_create(row);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(col, false);
    /* Same trap as the library rows: a clickable box over the button eats the
     * press, and the only live strip would be the icon at the left edge. */
    lv_obj_set_clickable(col, false);

    lv_obj_set_style_text_font(row, &aether_font_26, 0);
    lv_obj_t *nm = lv_label_create(col);
    lv_label_set_text(nm, disp_title(tr));
    os_ui_label_scroll_circular(nm);
    lv_obj_set_width(nm, LV_PCT(100));
    lv_obj_set_style_text_color(nm, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *ar = lv_label_create(col);
    lv_label_set_text(ar, tr->artist[0] ? tr->artist : T(M_UNKNOWN));
    lv_obj_set_style_text_font(ar, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    os_ui_label_scroll_circular(ar);
    lv_obj_set_width(ar, LV_PCT(100));
    lv_obj_set_style_text_color(ar, lv_color_hex(0x8b949e), LV_PART_MAIN);
}

/* os_list counts from zero; the queue starts one past whatever is playing. */
static void queue_build_row(lv_obj_t *parent, int i, void *user)
{
    (void)user;
    queue_row(parent, s_index + 1 + i, false);
}

static lv_obj_t *section(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x6e7681), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 10, LV_PART_MAIN);
    return l;
}

static void queue_view(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);

    pl_lock();
    section(root, T(M_NOWPLAYING));
    queue_row(root, s_index, true);

    int left = s_order_n - s_index - 1;
    if (left < 0) {
        left = 0;
    }

    /* "Siguientes" on the left, how many on the right. */
    lv_obj_t *hdr = lv_obj_create(root);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_top(hdr, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(hdr, false);
    lv_obj_set_clickable(hdr, false);
    lv_obj_t *hl = lv_label_create(hdr);
    lv_label_set_text(hl, T(M_UPNEXT));
    lv_obj_set_style_text_color(hl, lv_color_hex(0x6e7681), LV_PART_MAIN);
    lv_obj_t *hn = lv_label_create(hdr);
    lv_label_set_text_fmt(hn, T(M_NTRACKS), left);
    lv_obj_set_style_text_color(hn, lv_color_hex(0x484f58), LV_PART_MAIN);

    s_qlist = os_list_create(root);
    os_list_set_virtual(s_qlist, 112);
    os_list_set(s_qlist, left, queue_build_row, NULL);
    pl_unlock();
}

static void queue_destroy(void)
{
    s_qlist = NULL;
}

static void queue_cb(lv_event_t *e)
{
    (void)e;
    static os_view_t v;
    v.on_create = queue_view;
    v.on_destroy = queue_destroy;
    os_view_push(&v);
}

/* ================= full-screen player ================= */
static lv_obj_t *s_np_root, *s_art_box, *s_art_img, *s_art_note, *s_head, *s_meta;
static lv_obj_t *s_title, *s_artist, *s_now_label, *s_queuebtn, *s_stopbtn;
static lv_obj_t *s_progress, *s_bar, *s_elapsed, *s_total, *s_transport, *s_modes;
static lv_obj_t *s_prevbtn, *s_playbtn, *s_nextbtn, *s_shufbtn, *s_repbtn;
static image_bitmap_t s_art_bitmap;
static lv_image_dsc_t s_art_dsc;
static uint32_t s_art_request;
static int s_art_shown = -1, s_art_side;
static lv_timer_t *s_ui_timer, *s_player_resize;

static void free_art(void)
{
    image_decode_cancel(s_art_request);
    s_art_request = 0;
    if (s_art_img) {
        lv_image_set_src(s_art_img, NULL);
        lv_obj_set_hidden(s_art_img, true);
    }
    lv_image_cache_drop(&s_art_dsc);
    image_bitmap_free(&s_art_bitmap);
    memset(&s_art_dsc, 0, sizeof s_art_dsc);
}
static void art_ready(uint32_t request, image_bitmap_t *bitmap, void *user)
{
    (void)user;
    if (request != s_art_request || !s_art_img) {
        return;
    }
    s_art_request = 0;
    if (!bitmap->pixels) {
        return;
    }
    s_art_bitmap = *bitmap;
    memset(bitmap, 0, sizeof *bitmap);
    bitmap_descriptor(&s_art_dsc, &s_art_bitmap);
    lv_image_set_src(s_art_img, &s_art_dsc);
    lv_obj_center(s_art_img);
    lv_obj_set_hidden(s_art_img, false);
    lv_obj_set_hidden(s_art_note, true);
    /* A single sampled color gives the canvas an artwork tint without blur,
     * scaling or a full-frame pixel pass on the UI task. */
    const uint8_t *p = s_art_bitmap.pixels + (s_art_bitmap.height / 2) * s_art_bitmap.stride;
    uint32_t rgb = MUSIC_BG;
    if (s_art_bitmap.format == IMAGE_DECODE_RGB565) {
        uint16_t v = ((const uint16_t *)p)[s_art_bitmap.width / 4];
        rgb = ((uint32_t)(v >> 11) * 255 / 31 << 16) | ((uint32_t)((v >> 5) & 63) * 255 / 63 << 8) |
              ((v & 31) * 255 / 31);
    } else {
        p += (s_art_bitmap.width / 4) * 4;
        if (p[3]) {
            rgb = ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
        }
    }
    lv_obj_set_style_bg_color(s_np_root, lv_color_mix(lv_color_hex(rgb), lv_color_hex(MUSIC_BG), 24), 0);
}
static void refresh_art(void)
{
    if (!s_art_img || s_art_side <= 0 || s_art_shown == s_index) {
        return;
    }
    s_art_shown = s_index;
    free_art();
    lv_obj_set_hidden(s_art_note, false);
    lv_obj_set_style_bg_color(s_np_root, lv_color_hex(MUSIC_BG), 0);
    pl_lock();
    int ti = cur_track();
    track_t t;
    if (ti >= 0) {
        t = s_pl[ti];
    }
    pl_unlock();
    if (ti < 0 || !t.art_len || t.art_len > ART_MAX) {
        return;
    }
    char path[PATHBUF + NAME_LEN];
    snprintf(path, sizeof path, "%s/%s", s_pl_dir, t.file);
    image_file_options_t options = {.offset = t.art_off,
        .length = t.art_len,
        .encoded_limit = ART_MAX,
        .png_format = IMAGE_DECODE_ARGB8888,
        .fit_width = s_art_side,
        .fit_height = s_art_side,
        .upscale = true};
    s_art_request = image_decode_submit(path, &options, art_ready, NULL);
    if (!s_art_request) {
        s_art_shown = -1; /* retry if another app owns the bounded queue */
    }
}
static void place(lv_obj_t *o, int x, int y, int w, int h)
{
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
}
static void player_layout(void)
{
    if (!s_np_root) {
        return;
    }
    int w = lv_obj_get_width(s_np_root);
    int h = lv_obj_get_height(s_np_root);
    bool wide = w > h;
    int inset = wide ? 32 : 24;
    int cw = w - 2 * inset;
    int top = wide ? 8 : 16;
    int head = wide ? 112 : 96;
    place(s_head, inset, top, cw, head);
    lv_obj_set_pos(s_queuebtn, cw - 208, (head - 96) / 2);
    lv_obj_set_pos(s_stopbtn, cw - 96, (head - 96) / 2);
    lv_obj_set_hidden(s_now_label, wide);
    place(s_now_label, 0, 30, cw - 224, 40);
    int art = wide ? 112 : cw;
    if (!wide && art > h - 556) {
        art = h - 556;
    }
    if (art < 120 && !wide) {
        art = 120;
    }
    int meta_y;
    if (wide) {
        lv_obj_set_parent(s_art_box, s_head);
        place(s_art_box, 0, 0, art, art);
        lv_obj_set_parent(s_meta, s_head);
        place(s_meta, art + 16, 14, cw - art - 240, 84);
        meta_y = top + head + 8;
    } else {
        lv_obj_set_parent(s_art_box, s_np_root);
        place(s_art_box, (w - art) / 2, top + head + 12, art, art);
        lv_obj_set_parent(s_meta, s_np_root);
        place(s_meta, inset, top + head + art + 24, cw, 80);
        meta_y = top + head + art + 100;
    }
    lv_obj_set_style_text_align(s_title, wide ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(s_artist, wide ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
    int meta_width = wide ? cw - art - 240 : cw;
    /* Circular labels also scroll vertically when a full line does not fit.
     * The 32 px face has a 40 px line height, not a 32 px line height. */
    place(s_title, 0, 0, meta_width, lv_font_get_line_height(&aether_font_32));
    place(s_artist, 0, 48, meta_width, lv_font_get_line_height(&aether_font_26));
    place(s_progress, inset + 12, meta_y, cw - 24, 80);
    place(s_bar, 0, 16, cw - 24, 6);
    place(s_elapsed, 0, 40, 120, 28);
    place(s_total, cw - 144, 40, 120, 28);
    place(s_transport, inset, meta_y + 80, cw, 128);
    lv_obj_set_pos(s_prevbtn, cw / 2 - 176, 16);
    lv_obj_set_pos(s_playbtn, cw / 2 - 64, 0);
    lv_obj_set_pos(s_nextbtn, cw / 2 + 80, 16);
    place(s_modes, inset, meta_y + 220, cw, 96);
    for (int i = 0; i < 4; i++) {
        lv_obj_set_pos(lv_obj_get_child(s_modes, i), cw / 2 - 216 + i * 112, 0);
    }
    lv_obj_center(s_art_note);
    lv_obj_center(s_art_img);
    if (art != s_art_side) {
        s_art_side = art;
        s_art_shown = -1;
        refresh_art();
    }
}
static void player_resize_later(lv_timer_t *timer)
{
    (void)timer;
    s_player_resize = NULL;
    player_layout();
}
static void player_resized(lv_event_t *event)
{
    (void)event;
    if (!s_player_resize) {
        s_player_resize = lv_timer_create(player_resize_later, 0, NULL);
        lv_timer_set_repeat_count(s_player_resize, 1);
    }
}
static void ui_tick(lv_timer_t *timer)
{
    (void)timer;
    thumb_retry();
    if (!s_title) {
        return;
    }
    refresh_art();
    pl_lock();
    int ti = cur_track();
    track_t t;
    if (ti >= 0) {
        t = s_pl[ti];
    }
    pl_unlock();
    if (ti < 0) {
        return;
    }
    set_text_if(s_title, disp_title(&t));
    set_text_if(s_artist, t.artist[0] ? t.artist : T(M_UNKNOWN));
    char text[20];
    snprintf(text, sizeof text, "%u:%02u", (unsigned)s_pos_sec / 60, (unsigned)s_pos_sec % 60);
    set_text_if(s_elapsed, text);
    snprintf(text, sizeof text, "%u:%02u", (unsigned)s_dur_sec / 60, (unsigned)s_dur_sec % 60);
    set_text_if(s_total, text);
    if (!lv_obj_has_state(s_bar, LV_STATE_PRESSED)) {
        lv_slider_set_value(s_bar, s_dur_sec ? (uint64_t)s_pos_sec * 1000 / s_dur_sec : 0, LV_ANIM_OFF);
    }
    set_text_if(lv_obj_get_child(s_playbtn, 0), s_state == PL_PLAYING ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    set_enabled(s_prevbtn, can_step(-1));
    set_enabled(s_nextbtn, can_step(1));
    lv_obj_set_style_bg_color(s_shufbtn, lv_color_hex(s_shuffle ? 0x654333 : MUSIC_SURFACE), 0);
    lv_obj_set_style_bg_color(s_repbtn, lv_color_hex(s_repeat != REP_OFF ? 0x654333 : MUSIC_SURFACE), 0);
    set_text_if(lv_obj_get_child(s_repbtn, 0), s_repeat == REP_ONE ? LV_SYMBOL_LOOP "1" : LV_SYMBOL_LOOP);
}
static void now_playing(lv_obj_t *root)
{
    s_np_root = root;
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(MUSIC_BG), 0);
    lv_obj_add_event_cb(root, player_resized, LV_EVENT_SIZE_CHANGED, NULL);
    s_head = flat_box(root);
    s_now_label = text_label(s_head, T(M_NOWPLAYING), &aether_font_26, 0xb6a8b0);
    s_queuebtn = round_btn(s_head, LV_SYMBOL_LIST, 96, MUSIC_SURFACE, queue_cb);
    s_stopbtn = round_btn(s_head, LV_SYMBOL_STOP, 96, MUSIC_SURFACE, stop_cb);
    s_art_box = flat_box(root);
    lv_obj_set_style_bg_opa(s_art_box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_art_box, lv_color_hex(MUSIC_SURFACE), 0);
    lv_obj_set_style_radius(s_art_box, 20, 0);
    lv_obj_set_style_clip_corner(s_art_box, true, 0);
    s_art_note = text_label(s_art_box, LV_SYMBOL_AUDIO, &aether_font_32, 0x8e818a);
    s_art_img = lv_image_create(s_art_box);
    lv_obj_set_hidden(s_art_img, true);
    s_meta = flat_box(root);
    s_title = text_label(s_meta, "", &aether_font_32, 0xf6eee9);
    s_artist = text_label(s_meta, "", &aether_font_26, 0xb6a8b0);
    os_ui_label_scroll_circular(s_title);
    os_ui_label_scroll_circular(s_artist);
    s_progress = flat_box(root);
    lv_obj_set_gesture_bubble(s_progress, false);
    s_bar = lv_slider_create(s_progress);
    lv_slider_set_range(s_bar, 0, 1000);
    lv_obj_set_gesture_bubble(s_bar, false);
    lv_obj_add_event_cb(s_bar, bar_cb, LV_EVENT_RELEASED, NULL);
    os_touch_reach(s_bar, 200, 6);
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x51444b), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(MUSIC_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(MUSIC_ACCENT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_bar, 7, LV_PART_KNOB);
    s_elapsed = text_label(s_progress, "0:00", &aether_font_20, 0xb6a8b0);
    s_total = text_label(s_progress, "0:00", &aether_font_20, 0xb6a8b0);
    lv_obj_set_style_text_align(s_total, LV_TEXT_ALIGN_RIGHT, 0);
    s_transport = flat_box(root);
    s_prevbtn = round_btn(s_transport, LV_SYMBOL_PREV, 96, MUSIC_SURFACE, prev_cb);
    s_playbtn = round_btn(s_transport, LV_SYMBOL_PAUSE, 128, MUSIC_ACCENT, playpause_cb);
    lv_obj_set_style_text_color(lv_obj_get_child(s_playbtn, 0), lv_color_hex(0x281b16), 0);
    s_nextbtn = round_btn(s_transport, LV_SYMBOL_NEXT, 96, MUSIC_SURFACE, next_cb);
    s_modes = flat_box(root);
    s_shufbtn = round_btn(s_modes, LV_SYMBOL_SHUFFLE, 96, MUSIC_SURFACE, shuffle_cb);
    round_btn(s_modes, "-10", 96, MUSIC_SURFACE, back10_cb);
    round_btn(s_modes, "+30", 96, MUSIC_SURFACE, fwd30_cb);
    s_repbtn = round_btn(s_modes, LV_SYMBOL_LOOP, 96, MUSIC_SURFACE, repeat_cb);
    s_art_shown = -1;
    s_art_side = 0;
    lv_obj_update_layout(root);
    player_layout();
    s_ui_timer = lv_timer_create(ui_tick, 250, NULL);
    ui_tick(NULL);
}
static void now_playing_destroy(void)
{
    if (s_ui_timer) {
        lv_timer_delete(s_ui_timer);
    }
    s_ui_timer = NULL;
    if (s_player_resize) {
        lv_timer_delete(s_player_resize);
    }
    s_player_resize = NULL;
    free_art();
    s_np_root = s_title = s_art_img = s_art_note = s_art_box = NULL;
    s_art_shown = -1;
}
static void np_push(void)
{
    pl_lock();
    int ti = cur_track();
    pl_unlock();
    if (ti < 0) {
        return;
    }
    static const os_view_t view = {.on_create = now_playing, .on_destroy = now_playing_destroy};
    os_view_push(&view);
}
/* ================= catalog and native Back history ================= */
static lv_obj_t *s_browser_root, *s_list, *s_folder_label, *s_path_label, *s_mini;
static lv_obj_t *s_mini_title, *s_mini_artist, *s_mini_play;
static lv_timer_t *s_browser_timer, *s_browser_resize;
static bool s_loading;
static int s_columns = 1, s_mini_track = -1;
static unsigned s_mini_generation;
static int32_t s_restore_scroll;
typedef struct {
    char path[PATHBUF];
    int32_t scroll;
    int columns;
} folder_visit_t;
/* PATHBUF bounds the deepest possible path to fewer than 128 components. */
EXT_RAM_BSS_ATTR static folder_visit_t s_history[128];
static unsigned s_history_n;
static void refresh_view(void);
static void browser_layout(void);

static void open_player(lv_event_t *e)
{
    (void)e;
    if (!s_row_dragged) {
        np_push();
    }
}
static void row_cb(lv_event_t *event)
{
    if (s_loading || s_row_dragged || os_list_click_blocked(s_list, event)) {
        return;
    }
    int i = (int)(intptr_t)lv_event_get_user_data(event);
    if (i < 0 || i >= s_ecount) {
        return;
    }
    if (s_entries[i].isdir) {
        char path[PATHBUF];
        int n = snprintf(path, sizeof path, "%s/%s", s_dir, s_entries[i].name);
        if (n < 0 || n >= sizeof path || s_history_n >= 128) {
            return;
        }
        folder_visit_t *visit = &s_history[s_history_n++];
        strlcpy(visit->path, s_dir, sizeof visit->path);
        visit->scroll = lv_obj_get_scroll_y(s_list);
        visit->columns = s_columns;
        strlcpy(s_dir, path, sizeof s_dir);
        s_restore_scroll = 0;
        s_loading = true;
        scan_dir();
        refresh_view();
    } else {
        player_adopt_folder();
        player_start(s_entries[i].track);
        np_push();
    }
}
static void catalog_entry(lv_obj_t *parent, int index, int width)
{
    const entry_t *entry = &s_entries[index];
    const track_t *t = entry->isdir ? NULL : &s_tracks[entry->track];
    lv_obj_t *row = lv_button_create(parent);
    lv_obj_set_size(row, width, 112);
    lv_obj_set_style_bg_color(row, lv_color_hex(MUSIC_SURFACE), 0);
    lv_obj_set_style_radius(row, 16, 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 16, 0);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    guard_music_row(row);
    lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    track_thumb(row, s_dir, t, entry->isdir);
    lv_obj_t *col = flat_box(row);
    lv_obj_set_height(col, 72);
    lv_obj_set_flex_grow(col, 1);
    char name[NAME_LEN];
    os_text_label(entry->name, name, sizeof name);
    /* One line each: a wrapped title runs into the artist placed under it. */
    lv_obj_t *title = text_label(col, t ? disp_title(t) : name, &aether_font_26, 0xf6eee9);
    lv_obj_set_width(title, LV_PCT(100));
    os_ui_label_scroll_circular(title);
    if (!t) {
        lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);
    }
    if (t) {
        lv_obj_t *artist =
            text_label(col, t->artist[0] ? t->artist : T(M_UNKNOWN), &aether_font_20, 0xab9ea7);
        lv_obj_set_width(artist, LV_PCT(100));
        lv_obj_set_y(artist, 39);
        os_ui_label_scroll_circular(artist);
    }
    if (entry->isdir) {
        text_label(row, LV_SYMBOL_RIGHT, &aether_font_26, 0xab9ea7);
    }
}
static void build_row(lv_obj_t *parent, int row_index, void *user)
{
    (void)user;
    lv_obj_t *row = flat_box(parent);
    lv_obj_set_size(row, LV_PCT(100), 112);
    int width = lv_obj_get_content_width(parent);
    for (int col = 0; col < s_columns; col++) {
        int index = row_index * s_columns + col;
        if (index >= s_ecount) {
            break;
        }
        int cell = (width - (s_columns - 1) * 16) / s_columns;
        catalog_entry(row, index, cell);
        lv_obj_set_x(lv_obj_get_child(row, -1), col * (cell + 16));
    }
}
static void update_header(void)
{
    if (!s_folder_label) {
        return;
    }
    const char *name = strrchr(s_dir, '/');
    char display[NAME_LEN];
    os_text_label(name ? name + 1 : s_dir, display, sizeof display);
    set_text_if(s_folder_label, s_loading && s_fresh_open ? T(M_NAME) : display);
    char subtitle[PATHBUF + 80];
    if (s_loading) {
        snprintf(subtitle, sizeof subtitle, "%s", T(M_LOADING));
    } else {
        snprintf(subtitle, sizeof subtitle, T(M_CONTENTS), s_ecount - s_count, s_count);
    }
    set_text_if(s_path_label, subtitle);
}
static void refresh_view(void)
{
    update_header();
    os_list_set(s_list, s_loading ? 0 : (s_ecount + s_columns - 1) / s_columns, build_row, NULL);
    if (!s_loading && s_restore_scroll) {
        lv_obj_update_layout(s_list);
        lv_obj_scroll_to_y(s_list, s_restore_scroll, LV_ANIM_OFF);
        s_restore_scroll = 0;
    }
}
static void browser_layout(void)
{
    if (!s_browser_root) {
        return;
    }
    int w = lv_obj_get_width(s_browser_root);
    int h = lv_obj_get_height(s_browser_root);
    bool wide = w > h;
    int inset = wide ? 32 : 20;
    int cw = w - 2 * inset;
    int columns = wide ? 2 : 1;
    place(s_folder_label, inset, 12, cw, 40);
    place(s_path_label, inset, 56, cw, 28);
    bool playing = s_state != PL_STOPPED;
    place(s_list, inset, 100, cw, h - 112 - (playing ? 128 : 0) - (wide ? 20 : 0));
    if (s_mini) {
        place(s_mini, inset, h - 124 - (wide ? 12 : 0), cw, 112);
    }
    if (columns != s_columns) {
        int32_t y = lv_obj_get_scroll_y(s_list);
        s_restore_scroll = (y / 120 * s_columns / columns) * 120;
        s_columns = columns;
        refresh_view();
    }
}
static void browser_resize_later(lv_timer_t *timer)
{
    (void)timer;
    s_browser_resize = NULL;
    browser_layout();
}
static void browser_resized(lv_event_t *event)
{
    (void)event;
    if (!s_browser_resize) {
        s_browser_resize = lv_timer_create(browser_resize_later, 0, NULL);
        lv_timer_set_repeat_count(s_browser_resize, 1);
    }
}
static void browser_update(void)
{
    if (!s_browser_root) {
        return;
    }
    pl_lock();
    int ti = cur_track();
    track_t t;
    bool active = ti >= 0 && s_state != PL_STOPPED;
    if (active) {
        t = s_pl[ti];
    }
    pl_unlock();
    if (!active) {
        if (s_mini) {
            lv_obj_delete(s_mini);
            s_mini = NULL;
            s_mini_title = s_mini_artist = s_mini_play = NULL;
            browser_layout();
        }
        s_mini_track = -1;
        return;
    }
    if (!s_mini || s_mini_track != ti || s_mini_generation != s_pl_generation) {
        if (s_mini) {
            lv_obj_delete(s_mini);
        }
        s_mini = flat_box(s_browser_root);
        lv_obj_set_clickable(s_mini, true);
        lv_obj_set_style_bg_opa(s_mini, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_mini, lv_color_hex(0x34282a), 0);
        lv_obj_set_style_radius(s_mini, 20, 0);
        lv_obj_set_style_pad_all(s_mini, 8, 0);
        lv_obj_set_style_pad_column(s_mini, 16, 0);
        lv_obj_set_flex_flow(s_mini, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_mini, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        guard_music_row(s_mini);
        lv_obj_add_event_cb(s_mini, open_player, LV_EVENT_CLICKED, NULL);
        track_thumb(s_mini, s_pl_dir, &t, false);
        lv_obj_t *col = flat_box(s_mini);
        lv_obj_set_height(col, 72);
        lv_obj_set_flex_grow(col, 1);
        s_mini_title = text_label(col, disp_title(&t), &aether_font_26, 0xf6eee9);
        lv_obj_set_width(s_mini_title, LV_PCT(100));
        s_mini_artist = text_label(col, t.artist[0] ? t.artist : T(M_UNKNOWN), &aether_font_20, 0xb6a8b0);
        os_ui_label_scroll_circular(s_mini_title);
        os_ui_label_scroll_circular(s_mini_artist);
        lv_obj_set_width(s_mini_artist, LV_PCT(100));
        lv_obj_set_y(s_mini_artist, 40);
        s_mini_play = round_btn(s_mini, LV_SYMBOL_PAUSE, 96, 0x513b36, playpause_cb);
        s_mini_track = ti;
        s_mini_generation = s_pl_generation;
        browser_layout();
    }
    set_text_if(s_mini_title, disp_title(&t));
    set_text_if(s_mini_artist, t.artist[0] ? t.artist : T(M_UNKNOWN));
    set_text_if(lv_obj_get_child(s_mini_play, 0), s_state == PL_PLAYING ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}
static void browser_tick(lv_timer_t *timer)
{
    (void)timer;
    thumb_retry();
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    catalog_t *c = s_scan_result;
    s_scan_result = NULL;
    bool failed = s_scan_error && s_scan_error == s_scan_epoch;
    s_scan_error = 0;
    xSemaphoreGive(s_scan_lock);
    if (failed) {
        s_loading = false;
        refresh_view();
        set_text_if(s_path_label, T(M_READERROR));
    }
    if (c) {
        if (c->epoch == s_scan_epoch) {
            os_list_set(s_list, 0, build_row, NULL); /* release all bindings before replacing their source */
            free(s_entries);
            free(s_tracks);
            s_entries = c->entries;
            s_tracks = c->tracks;
            c->entries = NULL;
            c->tracks = NULL;
            s_ecount = c->count;
            s_count = c->tracks_n;
            strlcpy(s_dir, c->path, sizeof s_dir);
            s_loading = false;
            s_fresh_open = false;
            refresh_view();
            if (c->failed) {
                set_text_if(s_path_label, T(M_READERROR));
            } else if (!s_ecount) {
                set_text_if(s_path_label, T(M_NOTRACKS));
            }
        }
        catalog_free(c);
    }
    browser_update();
}
static bool on_back(void)
{
    if (!s_history_n) {
        return false;
    }
    folder_visit_t *visit = &s_history[--s_history_n];
    strlcpy(s_dir, visit->path, sizeof s_dir);
    s_restore_scroll =
        visit->columns == s_columns ? visit->scroll : visit->scroll / 120 * visit->columns / s_columns * 120;
    s_loading = true;
    scan_dir();
    refresh_view();
    return true;
}
static void on_create(lv_obj_t *root)
{
    s_browser_root = root;
    s_history_n = 0;
    s_restore_scroll = 0;
    s_columns = lv_obj_get_width(root) > lv_obj_get_height(root) ? 2 : 1;
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(MUSIC_BG), 0);
    s_folder_label = text_label(root, T(M_NAME), &aether_font_32, 0xf6eee9);
    s_path_label = text_label(root, T(M_LOADING), &aether_font_20, 0xab9ea7);
    s_list = os_list_create(root);
    lv_obj_set_flex_grow(s_list, 0);
    os_list_set_virtual(s_list, 112);
    lv_obj_add_event_cb(root, browser_resized, LV_EVENT_SIZE_CHANGED, NULL);
    s_loading = s_scan_task != NULL;
    s_fresh_open = true;
    if (s_scan_task) {
        scan_dir();
    } else {
        set_text_if(s_path_label, T(M_READERROR));
    }
    s_browser_timer = lv_timer_create(browser_tick, 40, NULL);
    lv_obj_update_layout(root);
    browser_layout();
    browser_update();
}
static void on_resume(void)
{
    browser_update();
}
static void on_destroy(void)
{
    if (s_browser_timer) {
        lv_timer_delete(s_browser_timer);
    }
    s_browser_timer = NULL;
    if (s_browser_resize) {
        lv_timer_delete(s_browser_resize);
    }
    s_browser_resize = NULL;
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    ++s_scan_epoch;
    catalog_free(s_scan_result);
    s_scan_result = NULL;
    xSemaphoreGive(s_scan_lock);
    s_browser_root = s_list = s_folder_label = s_path_label = s_mini = s_mini_title = s_mini_artist =
        s_mini_play = NULL;
    free(s_entries);
    s_entries = NULL;
    free(s_tracks);
    s_tracks = NULL;
    s_count = s_ecount = 0;
    s_mini_track = -1;
}
static const os_app_t MUSIC_APP = {
    .id = "music",
    .name = music_name,
    .icon = AETHER_SYM_MUSIC,
    .color = MUSIC_ACCENT,
    .needs_sd = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
    .on_resume = on_resume,
};
void app_music_register(void)
{
    if (!s_pl_lock) {
        s_pl_lock = xSemaphoreCreateMutex();
    }
    if (!s_scan_lock) {
        s_scan_lock = xSemaphoreCreateMutex();
    }
    if (!s_scan_wake) {
        s_scan_wake = xSemaphoreCreateBinary();
    }
    if (!s_scan_task) {
#ifdef ESP_PLATFORM
        /* Stack in PSRAM, out of the internal RAM the DMA engines share. It
         * only walks the card: a task whose stack is in PSRAM must never reach
         * the flash (ESP-IDF asserts it with the cache off). */
        xTaskCreatePinnedToCoreWithCaps(
            catalog_worker, "music_catalog", 8192, NULL, 2, &s_scan_task, 1, MALLOC_CAP_SPIRAM);
#else
        xTaskCreatePinnedToCore(catalog_worker, "music_catalog", 8192, NULL, 2, &s_scan_task, 1);
#endif
    }
    os_app_register(&MUSIC_APP);
    os_nowplaying_set_controls(np_open_cb, np_toggle_cb);
    os_nowplaying_set_steps(NULL, NULL);
    os_nowplaying_set_stop(np_stop_cb);
}
