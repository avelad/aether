#include <assert.h>
#include "../../components/app_traffic/traffic_rid.c"

static rid_table_t aircraft;
static uint32_t test_time;
static uint32_t test_clock(void)
{
    return test_time;
}
const rid_table_t *svc_scan_aircraft(void)
{
    return &aircraft;
}
void svc_scan_poll(uint32_t now)
{
    (void)now;
}
static os_lang_t language = OS_LANG_EN;
os_lang_t os_i18n_lang(void)
{
    return language;
}
void os_haptic_tick(void)
{
}
void os_haptic_click(void)
{
}
void os_touch_exempt(lv_obj_t *obj)
{
    (void)obj;
}
const char *os_word(int id)
{
    return id == OS_W_NOW ? "now" : "";
}
void os_view_push(const os_view_t *view)
{
    (void)view;
}
void app_maps_focus(double lat, double lon, const char *id)
{
    (void)lat;
    (void)lon;
    (void)id;
}
void os_app_open(const char *id)
{
    (void)id;
}
bool app_maps_has_return(void)
{
    return false;
}
bool app_maps_return(void)
{
    return false;
}

static bool has_value(const char *text)
{
    for (size_t i = 0; i < s_detail_value_n; i++) {
        if (strcmp(lv_label_get_text(s_detail_values[i]), text) == 0) {
            return true;
        }
    }
    return false;
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(test_clock);
    lv_display_create(540, 1168);
    lv_obj_t *root = lv_obj_create(lv_screen_active());
    lv_obj_set_size(root, 500, 400);
    aircraft.n = 1;
    rid_aircraft_t *a = &aircraft.e[0];
    a->has_addr = true;
    a->addr[0] = 0x12;
    a->odid.LocationValid = 1;
    a->odid.SystemValid = 1;
    a->odid.OperatorIDValid = 1;
    a->odid.SelfIDValid = 1;
    rid_key(a, s_detail_id, sizeof s_detail_id);
    detail_create(root);
    lv_obj_update_layout(root);
    lv_obj_scroll_to_y(root, 300, LV_ANIM_OFF);
    lv_obj_t *label = s_detail_values[0];
    for (int i = 0; i < 100; i++) {
        a->msg_count++;
        a->odid.Location.Latitude = 40.5;
        a->odid.System.OperatorLatitude = 41.25;
        a->odid.Location.HorizAccuracy = 11;
        strcpy(a->odid.SelfID.Desc, "Updated description");
        strcpy(a->odid.OperatorID.OperatorId, "Updated operator");
        detail_tick(NULL);
        assert(s_detail_values[0] == label);
        assert(lv_obj_get_scroll_y(root) == 300);
        assert(has_value("40.500000"));
        assert(has_value("41.250000"));
        assert(has_value("< 3 m"));
        assert(has_value("Updated description"));
        assert(has_value("Updated operator"));
        assert(s_map_lat == 40.5);
    }
    assert(strstr(lv_label_get_text(s_detail_sub), "100"));
    label = s_detail_values[s_detail_value_n - 1];
    test_time = 5000;
    detail_tick(NULL);
    assert(has_value("5 s ago"));
    assert(s_detail_values[s_detail_value_n - 1] == label);
    assert(lv_obj_get_scroll_y(root) == 300);
    a->last_seen_ms = test_time;
    detail_tick(NULL);
    assert(has_value("now"));
    /* Unsigned elapsed time also handles tick-counter rollover. */
    test_time = 1000;
    a->last_seen_ms = UINT32_MAX - 8999;
    detail_tick(NULL);
    assert(has_value("10 s ago"));
    a->last_seen_ms = test_time;
    strcpy(a->uas_id, "NEW-UAS-ID");
    a->odid.BasicIDValid[0] = 1;
    a->channel = 6;
    a->odid.System.ClassificationType = ODID_CLASSIFICATION_TYPE_EU;
    a->odid.System.ClassEU = 2;
    detail_tick(NULL);
    assert(strcmp(lv_label_get_text(s_detail_title), "NEW-UAS-ID") == 0);
    assert(lv_obj_get_scroll_y(root) == 300);
    assert(has_value("6"));
    a->odid.System.ClassEU = 0;
    detail_tick(NULL);
    assert(lv_obj_get_scroll_y(root) == 300);
    aircraft.n = 0;
    detail_tick(NULL);
    assert(s_detail_shape == 0);
    aircraft.n = 1;
    detail_tick(NULL);
    assert(s_detail_shape != 0);
    detail_destroy();
    lv_obj_delete(root);
    a->odid.LocationValid = 0;
    detail_create(root = lv_obj_create(lv_screen_active()));
    a->msg_count++;
    detail_tick(NULL);
    assert(has_value("101"));
    detail_destroy();
    lv_obj_delete(root);
    /* Exercise rotation and wrapping in every supported language. */
    a->odid.LocationValid = 1;
    for (language = OS_LANG_EN; language < OS_LANG_COUNT; language++) {
        lv_display_set_resolution(NULL, 540, 1168);
        root = lv_obj_create(lv_screen_active());
        lv_obj_set_size(root, 500, 400);
        detail_create(root);
        lv_obj_update_layout(root);
        size_t count = s_detail_value_n;
        label = s_detail_values[0];
        for (int wide = 1; wide >= 0; wide--) {
            lv_display_set_resolution(NULL, wide ? 1168 : 540, wide ? 540 : 1168);
            lv_obj_set_width(root, wide ? 1000 : 500);
            lv_obj_update_layout(root);
            assert(s_detail_wide == (bool)wide);
            assert(lv_obj_get_x(s_detail_right) == 0 || wide);
            assert(wide ? lv_obj_get_x(s_detail_right) > lv_obj_get_x(s_detail_left)
                        : lv_obj_get_y(s_detail_right) > lv_obj_get_y(s_detail_left));
            lv_obj_scroll_to_y(root, 300, LV_ANIM_OFF);
            detail_tick(NULL);
            assert(s_detail_value_n == count);
            assert(s_detail_values[0] == label);
            assert(lv_obj_get_scroll_y(root) == 300);
            for (size_t i = 0; i < count; i++) {
                lv_obj_t *field = lv_obj_get_parent(s_detail_values[i]);
                lv_obj_t *fields = lv_obj_get_parent(field);
                assert(lv_obj_get_x(field) >= 0);
                assert(lv_obj_get_x(field) + lv_obj_get_width(field) <= lv_obj_get_content_width(fields));
                assert(lv_obj_get_width(s_detail_values[i]) <= lv_obj_get_width(field));
            }
        }
        detail_destroy();
        lv_obj_delete(root);
    }
    puts(
        "Remote ID detail: live values, stable widgets/scroll, identity promotion, section changes, expiry "
        "and both layouts in 6 languages OK");
}
