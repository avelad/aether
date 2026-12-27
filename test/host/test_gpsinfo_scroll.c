#include <assert.h>
#include "../../components/app_gpsinfo/app_gpsinfo.c"
os_lang_t os_i18n_lang(void)
{
    return OS_LANG_EN;
}
int main(void)
{
    lv_init();
    lv_display_create(540, 1168);
    lv_obj_t *tab = lv_obj_create(lv_screen_active());
    lv_obj_set_size(tab, 500, 400);
    build_signal(tab);
    s_sat_count = 20;
    for (int i = 0; i < 48; ++i) {
        s_sats[i] = (gnss_sat_t){.prn = i + 1, .cons = GNSS_CONS_GPS, .cno = 25};
    }
    refresh_signal();
    lv_obj_update_layout(tab);
    lv_obj_scroll_to_y(s_siglist, 300, LV_ANIM_OFF);
    int y = lv_obj_get_scroll_y(s_siglist);
    assert(y == 300);
    lv_obj_t *row = s_signal_rows[5].row;
    for (int i = 0; i < 100; ++i) {
        s_sat_count = 20 + i % 3;
        s_sats[5].cno = 40;
        s_sats[5].used = true;
        refresh_signal();
        lv_obj_update_layout(tab);
        assert(lv_obj_get_scroll_y(s_siglist) == y);
        assert(s_signal_rows[5].row == row);
        assert(strcmp(lv_label_get_text(s_signal_rows[5].db), "40 dB-Hz") == 0);
    }
    s_sat_count = 0;
    refresh_signal();
    lv_obj_update_layout(tab);
    for (int i = 0; i < 22; ++i) {
        assert(lv_obj_is_hidden(s_signal_rows[i].row));
    }
    s_sat_count = 20;
    refresh_signal();
    lv_obj_update_layout(tab);
    assert(s_signal_rows[5].row == row);
    lv_obj_delete(tab);
    memset(s_signal_rows, 0, sizeof(s_signal_rows));
    tab = lv_obj_create(lv_screen_active());
    lv_obj_set_size(tab, 500, 400);
    build_signal(tab);
    refresh_signal();
    lv_obj_update_layout(tab);
    assert(lv_obj_get_child_count(s_siglist) == 20);
    puts("GPS Signal: scroll preserved across 100 count/data updates; empty/reopened list OK");
}
