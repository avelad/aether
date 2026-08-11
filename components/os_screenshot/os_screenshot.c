#include "os_storage.h"
#include "os_screenshot.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "board.h"
#include "lvgl.h"
#include "os_i18n.h"
#include "os_notify.h"

#define DCIM_DIR  "/sdcard/DCIM"
/* Higher than the camera's 85: a photo hides ringing in its own noise, a
 * screenful of 16 px text does not. */
#define SHOT_Q    92

static lv_timer_t *s_timer;

static const char *const OK_TITLE[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Screenshot saved",  [OS_LANG_ES] = "Captura guardada",
    [OS_LANG_FR] = "Capture enregistrée", [OS_LANG_DE] = "Screenshot gespeichert",
    [OS_LANG_IT] = "Schermata salvata", [OS_LANG_PT] = "Captura guardada",
};
static const char *const ERR_TITLE[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Screenshot failed", [OS_LANG_ES] = "No se pudo capturar",
    [OS_LANG_FR] = "Échec de la capture", [OS_LANG_DE] = "Screenshot fehlgeschlagen",
    [OS_LANG_IT] = "Cattura non riuscita", [OS_LANG_PT] = "Falha na captura",
};

static const char *pick(const char *const t[])
{
    const char *s = t[os_i18n_lang()];
    return s ? s : t[OS_LANG_EN];
}

bool os_screenshot_available(void) { return board_sd_mounted(); }

/* Alpha-blend the top layer over an RGB565 frame of the app.
 *
 * Two snapshots rather than one because LVGL renders a layer, not a display:
 * there is no call that hands back "what the panel is showing". ARGB8888 for
 * the overlay so the transparent parts are known to be transparent — which is
 * the whole point, since most of the top layer usually is. */
static void overlay_top_layer(lv_draw_buf_t *base)
{
    lv_obj_t *top = lv_layer_top();
    if (!top || lv_obj_get_child_count(top) == 0) return;   /* nothing over the app */

    lv_draw_buf_t *ov = lv_snapshot_take(top, LV_COLOR_FORMAT_ARGB8888);
    if (!ov) return;                       /* the app alone beats no screenshot */
    if (ov->header.w != base->header.w || ov->header.h != base->header.h) {
        lv_draw_buf_destroy(ov);
        return;
    }

    for (uint32_t y = 0; y < base->header.h; y++) {
        uint16_t *d = (uint16_t *)(base->data + (size_t)y * base->header.stride);
        const uint8_t *s = ov->data + (size_t)y * ov->header.stride;
        for (uint32_t x = 0; x < base->header.w; x++, s += 4) {
            uint8_t a = s[3];
            if (a == 0) continue;
            uint8_t sb = s[0], sg = s[1], sr = s[2];
            uint16_t p = d[x];
            uint8_t dr = (uint8_t)((p >> 11) & 0x1f), dg = (uint8_t)((p >> 5) & 0x3f),
                    db = (uint8_t)(p & 0x1f);
            dr = (uint8_t)((dr << 3) | (dr >> 2));
            dg = (uint8_t)((dg << 2) | (dg >> 4));
            db = (uint8_t)((db << 3) | (db >> 2));
            uint8_t r = (uint8_t)((sr * a + dr * (255 - a)) / 255);
            uint8_t g = (uint8_t)((sg * a + dg * (255 - a)) / 255);
            uint8_t b = (uint8_t)((sb * a + db * (255 - a)) / 255);
            d[x] = (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
        }
    }
    lv_draw_buf_destroy(ov);
}

static void capture(lv_timer_t *t)
{
    (void)t;
    s_timer = NULL;

    char name[64] = "";
    bool ok = false;

    /* The app first, then anything drawn over it.
     *
     * This used to snapshot lv_layer_top() alone, on the belief that it held
     * the whole screen. It does not: the top layer is a sibling of the active
     * screen holding only overlays, so with no banner up it renders as a fully
     * transparent frame — and RGB565 has no alpha, so every screenshot came out
     * pure black. Nobody saw it because the simulator had no JPEG encoder and
     * the file was never written; the moment one existed, the bug was the
     * feature. Composing the two layers is what the comment always claimed. */
    lv_draw_buf_t *buf = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    if (buf) overlay_top_layer(buf);

    if (buf) {
        uint8_t *jpg = NULL;
        size_t   jpg_len = 0;
        if (board_jpeg_encode_rgb565(buf->data, buf->header.w, buf->header.h,
                                     SHOT_Q, &jpg, &jpg_len) && jpg) {
            os_storage_ensure(DCIM_DIR);
            time_t now = time(NULL);
            struct tm tm;
            localtime_r(&now, &tm);
            char stamp[32];
            strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);

            char path[128];
            snprintf(path, sizeof(path), "%s/SHOT_%s.jpg", DCIM_DIR, stamp);
            snprintf(name, sizeof(name), "SHOT_%s.jpg", stamp);

            FILE *f = fopen(path, "wb");
            if (f) {
                ok = (fwrite(jpg, 1, jpg_len, f) == jpg_len);
                fclose(f);
                if (!ok) remove(path);
            }
            free(jpg);
        }
        lv_draw_buf_destroy(buf);
    }

    /* Say so either way. A screenshot that silently did not happen is worse
     * than one that failed loudly — you only find out when you go looking. */
    os_notify_post("gallery", ok ? OS_NOTE_INFO : OS_NOTE_WARN,
                   ok ? pick(OK_TITLE) : pick(ERR_TITLE), ok ? name : "");
}

void os_screenshot_request(int delay_seconds)
{
    if (!os_screenshot_available()) return;
    if (s_timer) lv_timer_delete(s_timer);
    if (delay_seconds < 1) delay_seconds = 1;
    s_timer = lv_timer_create(capture, (uint32_t)delay_seconds * 1000, NULL);
    lv_timer_set_repeat_count(s_timer, 1);
}
