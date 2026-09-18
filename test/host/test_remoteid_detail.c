#include <assert.h>
#include "../../components/app_remoteid/app_remoteid.c"

static rid_table_t aircraft;
static uint32_t test_time;
static uint32_t test_clock(void) { return test_time; }
const rid_table_t *svc_scan_aircraft(void) { return &aircraft; }
void svc_scan_poll(uint32_t now) { (void)now; }
static os_lang_t language = OS_LANG_EN;
os_lang_t os_i18n_lang(void) { return language; }
void os_haptic_tick(void) {}
void os_view_push(const os_view_t *view) { (void)view; }
void app_maps_focus(double lat, double lon, const char *id) { (void)lat; (void)lon; (void)id; }
void os_app_open(const char *id) { (void)id; }
bool app_maps_has_return(void) { return false; }
bool app_maps_return(void) { return false; }

static bool has_value(const char *text)
{
    for (size_t i = 0; i < s_detail_value_n; i++)
        if (strcmp(lv_label_get_text(s_detail_values[i]), text) == 0) return true;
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
    assert(has_value("0 s ago"));
    /* Unsigned elapsed time also handles tick-counter rollover. */
    test_time = 1000;
    a->last_seen_ms = UINT32_MAX - 999;
    detail_tick(NULL);
    assert(has_value("2 s ago"));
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
    for (language = OS_LANG_EN; language < OS_LANG_COUNT; language++) {
        lv_display_set_resolution(NULL, 540, 1168);
        memset(&aircraft, 0, sizeof aircraft);
        aircraft.n = 8;
        for (size_t i = 0; i < aircraft.n; i++) {
            rid_aircraft_t *drone = &aircraft.e[i];
            snprintf(drone->uas_id, sizeof drone->uas_id, "DRONE-%02u", (unsigned)i);
            drone->has_addr = true;
            drone->addr[5] = i + 1;
            drone->odid.LocationValid = i != 2;
            drone->odid.Location.Status = ODID_STATUS_AIRBORNE;
            drone->odid.Location.Height = 42.6;
            drone->odid.Location.SpeedHorizontal = 5.2;
        }
        root = lv_obj_create(lv_screen_active());
        lv_obj_set_size(root, 500, 900);
        s_root = root;
        s_was_wide = false;
        build_face(root);
        lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
        lv_obj_update_layout(root);
        assert(s_row_n == 8);
        assert(lv_obj_has_flag(s_rows[2].motion, LV_OBJ_FLAG_HIDDEN));
        assert(lv_obj_get_y(s_rows[1].row) > lv_obj_get_y(s_rows[0].row));
        lv_obj_t *card = s_rows[1].row;
        for (int i = 0; i < 100; i++) {
            lv_obj_scroll_to_y(s_list, 200, LV_ANIM_OFF);
            aircraft.e[1].rssi = -52;
            refresh();
            assert(s_rows[1].row == card);
            assert(lv_obj_get_scroll_y(s_list) == 200);
        }
        lv_display_set_resolution(NULL, 1168, 540);
        lv_obj_set_size(root, 1000, 440);
        lv_obj_update_layout(root);
        assert(s_was_wide);
        assert(s_rows[1].row == card);
        assert(lv_obj_get_y(s_rows[0].row) == lv_obj_get_y(s_rows[1].row));
        assert(lv_obj_get_x(s_rows[1].row) > lv_obj_get_x(s_rows[0].row));
        for (size_t i = 0; i < RID_MAX; i++) {
            if (!s_rows[i].row) continue;
            assert(lv_obj_get_x(s_rows[i].row) + lv_obj_get_width(s_rows[i].row)
                   <= lv_obj_get_content_width(s_list));
        }
        /* Remove the first aircraft without moving another slot's callback. */
        memmove(&aircraft.e[0], &aircraft.e[1], (--aircraft.n) * sizeof aircraft.e[0]);
        refresh();
        assert(s_rows[1].row == card);
        lv_obj_send_event(card, LV_EVENT_CLICKED, NULL);
        assert(strcmp(s_detail_id, "DRONE-01") == 0);
        /* Promote MAC identity while preserving the card and its click target. */
        aircraft.e[0].uas_id[0] = 0;
        refresh();
        assert(s_rows[1].row == card);
        strcpy(aircraft.e[0].uas_id, "PROMOTED-ID");
        refresh();
        assert(s_rows[1].row == card);
        lv_obj_send_event(card, LV_EVENT_CLICKED, NULL);
        assert(strcmp(s_detail_id, "PROMOTED-ID") == 0);
        aircraft.n = 0;
        refresh();
        assert(s_row_n == 0 && s_empty);
        aircraft.n = 1;
        refresh();
        assert(s_row_n == 1 && !s_empty);
        lv_obj_delete(root);
        rows_reset();
        s_root = s_list = s_count = s_position = s_header = s_bar = NULL;
    }
    puts("Remote ID: live values, stable widgets/scroll, identity promotion, section changes, expiry and both layouts/cards in 6 languages OK");
}
