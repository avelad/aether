#include "os_magcal.h"

#include <string.h>

#include "aether_font.h"
#include "board.h"
#include "esp_timer.h"
#include "magcal.h"
#include "nvs.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_power.h"
#include "esp_attr.h"

#include "os_magcal_i18n_M.inc"

static const char *T(int id)
{
    const char *s = M_STR[os_i18n_lang()][id];
    return s ? s : M_STR[OS_LANG_EN][id];
}

/* The stored result, STAMPED WITH THE FRAME IT WAS MEASURED IN.
 *
 * A calibration is a pair of vectors in the magnetometer's axes, so it is only
 * meaningful in the axes it was taken in. Change what board_read_mag() returns
 * and every stored blob becomes not merely stale but actively wrong: the offset
 * gets subtracted from the wrong axis, which leaves a residual bigger than the
 * field itself. The compass then barely moves -- a hundred degrees of turning
 * shifts the reading by fifteen -- and nothing on screen suggests recalibrating,
 * because as far as it knows it is calibrated.
 *
 * THAT IS NOT HYPOTHETICAL. It happened twice in one session: once when the fit
 * changed and the axes with it, and again when the axis swap was reverted and
 * the blob from before the revert was quietly reused. The first time was caught
 * by renaming the key and the second was not, because remembering to rename a
 * key is not a mechanism.
 *
 * So the frame has a number, it is written into the blob, and a blob that does
 * not match is read as absent. BUMP IT WHENEVER board_read_mag() CHANGES WHAT
 * IT RETURNS -- that is the whole contract. */
#define NVS_NS  "compass"
#define NVS_KEY "cal"

/* 1  min/max fit, the AK09916's own axes.
 * 2  sphere fit, and board_read_mag() briefly returning the accelerometer-
 *    aligned frame from the ICM-20948 datasheet.
 * 3  sphere fit, the AK09916's own axes again -- the alignment moved into
 *    mag_heading.c, where gravity is available and a host test can check it. */
#define MAGCAL_FRAME 3

static float s_offset[3] = {0, 0, 0};
static float s_scale[3]  = {1, 1, 1};
static bool  s_have;

void os_magcal_init(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    float buf[7];
    size_t len = sizeof(buf);
    if (nvs_get_blob(h, NVS_KEY, buf, &len) == ESP_OK && len == sizeof(buf) &&
        buf[0] == (float)MAGCAL_FRAME) {
        memcpy(s_offset, buf + 1, sizeof(s_offset));
        memcpy(s_scale, buf + 4, sizeof(s_scale));
        s_have = true;
    }
    nvs_close(h);
}

bool os_magcal_is_calibrated(void) { return s_have; }

void os_magcal_correct(const float raw[3], float out[3])
{
    magcal_apply(raw, s_offset, s_scale, out);
}

static void store(const float offset[3], const float scale[3])
{
    memcpy(s_offset, offset, sizeof(s_offset));
    memcpy(s_scale, scale, sizeof(s_scale));
    s_have = true;

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    float buf[7];
    buf[0] = (float)MAGCAL_FRAME;
    memcpy(buf + 1, s_offset, sizeof(s_offset));
    memcpy(buf + 4, s_scale, sizeof(s_scale));
    nvs_set_blob(h, NVS_KEY, buf, sizeof(buf));
    nvs_commit(h);
    nvs_close(h);
}

/* --- the screen ---------------------------------------------------------- */

#define SAMPLE_MS   50            /* the AK09916 runs at 20 Hz */
#define RUN_MS      20000         /* give up after this, rather than forever */

static lv_obj_t   *s_body;
static lv_obj_t   *s_bar;
static lv_obj_t   *s_go;
static lv_timer_t *s_timer;
EXT_RAM_BSS_ATTR static magcal_t    s_run;
static int64_t     s_end_us;
static bool        s_running;
static void      (*s_done)(bool);

static void finish(bool ok)
{
    if (s_timer) { lv_timer_delete(s_timer); s_timer = NULL; }
    if (s_running) {
        /* Give the IMU and the screen back to the policy that owns them. */
        os_power_imu_release();
        os_power_wake_unlock();
        s_running = false;
    }
    void (*cb)(bool) = s_done;
    s_done = NULL;
    os_modal_close();
    if (cb) cb(ok);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    float raw[3];
    if (board_read_mag(&raw[0], &raw[1], &raw[2])) {
        magcal_feed(&s_run, raw[0], raw[1], raw[2]);
    }

    /* The bar is how much of the TURN has been done -- twelve sectors of
     * heading, and how many have been visited. It used to be how far the field
     * had swung on each axis, which fills up on a wobble and is why a
     * calibration taken over a quarter of a circle could ever be stored.
     * A bar driven by elapsed time would reach the end whatever you did. */
    if (s_bar) lv_bar_set_value(s_bar, magcal_progress(&s_run), LV_ANIM_OFF);

    if (magcal_ready(&s_run)) {
        float offset[3], scale[3];
        const magcal_result_t r = magcal_finish(&s_run, offset, scale);


        if (r == MAGCAL_OK) {
            store(offset, scale);
            lv_label_set_text(s_body, T(M_DONE));
            finish(true);
            return;
        }
    }
    if (esp_timer_get_time() >= s_end_us) {
        /* WHICH FAILURE, because the two want opposite things from the person
         * holding it: one says keep moving, the other says stop moving TOWARDS
         * that. Saying "not enough movement" to somebody standing next to a
         * speaker is how a calibration screen gets waved at until it is given
         * up on. */
        float o[3], sc[3];
        const magcal_result_t why = magcal_finish(&s_run, o, sc);
        lv_label_set_text(s_body,
                          why == MAGCAL_INTERFERENCE ? T(M_NOISY) : T(M_FAILED));
        if (s_go) lv_obj_remove_state(s_go, LV_STATE_DISABLED);
        if (s_timer) { lv_timer_delete(s_timer); s_timer = NULL; }
        if (s_running) { os_power_imu_release(); os_power_wake_unlock(); s_running = false; }
    }
}

static void start_cb(lv_event_t *e)
{
    (void)e;
    /* THE MAGNETOMETER IS ASLEEP UNLESS SOMETHING ASKS FOR IT. With rotation
     * locked nothing else reads it, and the driver leaves it asleep after init,
     * so a calibration screen that just started sampling would read nothing and
     * blame the user for not moving. The hold is the policy's own word for
     * "I am reading this" -- see os_power.h. */
    os_power_imu_hold();
    os_power_wake_lock();          /* and the screen must not time out mid-run */
    s_running = true;

    magcal_begin(&s_run);
    s_end_us = esp_timer_get_time() + (int64_t)RUN_MS * 1000;
    lv_label_set_text(s_body, T(M_ROTATE));
    if (s_go) lv_obj_add_state(s_go, LV_STATE_DISABLED);
    if (!s_timer) s_timer = lv_timer_create(tick, SAMPLE_MS, NULL);
}

static void cancel_cb(lv_event_t *e) { (void)e; finish(false); }

static lv_obj_t *button(lv_obj_t *parent, const char *text, uint32_t bg,
                        lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);   /* §2: a height, not a min */
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 14, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

void os_magcal_open(void (*done)(bool ok), bool allow_skip)
{
    if (os_modal_is_open()) return;
    s_done = done;

    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 24, LV_PART_MAIN);

    lv_obj_t *t = lv_label_create(card);
    lv_label_set_text(t, T(M_TITLE));
    lv_obj_set_style_text_font(t, &aether_font_32, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    s_body = lv_label_create(card);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_label_set_long_mode(s_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_body, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_body, lv_color_hex(0x8a949e), LV_PART_MAIN);

    /* Ask with the sensor awake, or the answer is always "no magnetometer":
     * board_read_mag() fails while the IMU is asleep, which is its state
     * whenever rotation is locked and nothing holds it. */
    os_power_imu_hold();
    float probe[3];
    const bool have_mag = board_read_mag(&probe[0], &probe[1], &probe[2]);
    os_power_imu_release();

    s_bar = lv_bar_create(card);
    lv_obj_set_size(s_bar, LV_PCT(100), 12);
    lv_bar_set_range(s_bar, 0, 100);
    lv_bar_set_value(s_bar, 0, LV_ANIM_OFF);

    if (!have_mag) {
        /* Sampling is pointless, so the card says so and offers only a way
         * out. board_read_mag also answers false while the IMU is asleep,
         * which is why the probe happens here and not before the screen. */
        lv_label_set_text(s_body, T(M_NOMAG));
        lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
        button(card, T(M_CANCEL), 0x21262d, cancel_cb);
        return;
    }

    lv_label_set_text(s_body, T(M_BODY));
    s_go = button(card, T(M_START), 0x2f6feb, start_cb);
    button(card, allow_skip ? T(M_SKIP) : T(M_CANCEL), 0x21262d, cancel_cb);
}
