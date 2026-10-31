#include "os_ctrl.h"
#include "os_notify.h"
#include "os_metrics.h"
#include "aether_font.h"
#include "aether_icons.h"
#include <string.h>
static os_ctrl_activity_t s_activity;
static lv_obj_t *s_card, *s_status;
const os_ctrl_activity_t *os_ctrl_activity(void) { return s_activity.icon ? &s_activity : NULL; }
void os_ctrl_set_activity(const os_ctrl_activity_t *activity)
{
    if (activity) s_activity=*activity;
    else memset(&s_activity,0,sizeof s_activity);
    if (s_card) {
        lv_obj_set_hidden(s_card,!s_activity.icon);
        if (s_activity.status) lv_label_set_text(s_status,s_activity.status);
    }
}
static void deleted(lv_event_t *e) { (void)e; s_card=s_status=NULL; }
static void stop(lv_event_t *e)
{
    (void)e; void (*fn)(void)=s_activity.stop;
    os_notify_close_shade();
    if(fn) fn();
}
void os_ctrl_build_activity(lv_obj_t *parent)
{
    const os_ctrl_activity_t *a=os_ctrl_activity();
    if(!a) return;
    s_card=lv_obj_create(parent);
    lv_obj_set_size(s_card,LV_PCT(100),LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_card,lv_color_hex(0x151b26),0);
    lv_obj_set_style_border_width(s_card,0,0); lv_obj_set_style_radius(s_card,20,0);
    lv_obj_set_style_pad_all(s_card,16,0); lv_obj_set_style_pad_column(s_card,16,0);
    lv_obj_set_style_text_font(s_card,&aether_font_26,0);
    lv_obj_set_flex_flow(s_card,LV_FLEX_FLOW_ROW); lv_obj_set_scrollable(s_card,false);
    lv_obj_set_flex_align(s_card,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(s_card,deleted,LV_EVENT_DELETE,NULL);
    lv_obj_t *icon=lv_label_create(s_card); lv_label_set_text(icon,a->icon);
    lv_obj_set_style_text_font(icon,&aether_icons_28,0);
    lv_obj_set_style_text_color(icon,lv_color_hex(0x62d7ac),0);
    lv_obj_t *col=lv_obj_create(s_card); lv_obj_remove_style_all(col);
    lv_obj_set_size(col,0,LV_SIZE_CONTENT); lv_obj_set_flex_grow(col,1);
    lv_obj_set_flex_flow(col,LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(col,8,0);
    lv_obj_set_clickable(col,false); lv_obj_set_scrollable(col,false);
    lv_obj_t *name=lv_label_create(col); lv_label_set_text(name,a->name);
    s_status=lv_label_create(col); lv_obj_set_width(s_status,LV_PCT(100));
    lv_label_set_long_mode(s_status,LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_status,&aether_font_20,0);
    lv_obj_set_style_text_color(s_status,lv_color_hex(0x62d7ac),0);
    lv_label_set_text(s_status,a->status);
    if(a->stop) {
        lv_obj_t *b=lv_button_create(s_card); lv_obj_set_height(b,OS_ROW_MIN);
        lv_obj_set_style_bg_color(b,lv_color_hex(0x302346),0);
        lv_obj_set_style_shadow_width(b,0,0); lv_obj_set_style_radius(b,16,0);
        lv_obj_t *l=lv_label_create(b); lv_label_set_text(l,a->stop_label); lv_obj_center(l);
        lv_obj_add_event_cb(b,stop,LV_EVENT_CLICKED,NULL);
    }
}
