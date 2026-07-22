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

static void capture(lv_timer_t *t)
{
    (void)t;
    s_timer = NULL;

    char name[64] = "";
    bool ok = false;

    /* Snapshot the whole screen INCLUDING the top layer, so anything drawn
     * over the app — a banner, a dialog — is in the shot, which is what the
     * person pressing the button expects to see. */
    lv_draw_buf_t *buf = lv_snapshot_take(lv_layer_top(), LV_COLOR_FORMAT_RGB565);
    if (!buf) buf = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);

    if (buf) {
        uint8_t *jpg = NULL;
        size_t   jpg_len = 0;
        if (board_jpeg_encode_rgb565(buf->data, buf->header.w, buf->header.h,
                                     SHOT_Q, &jpg, &jpg_len) && jpg) {
            mkdir(DCIM_DIR, 0777);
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
