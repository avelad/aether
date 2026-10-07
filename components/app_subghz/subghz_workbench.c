/* Remote library, guided detection and offline timing inspection.
 * Only the UI timer touches LVGL. Offline decoding owns its input and decoder
 * instances on a separate worker; closing a view cancels without waiting. */
#include "subghz_workbench.h"
#include "subghz_detection.h"
#include "subghz_library.h"
#include "flipper_subghz.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_modal.h"
#include "os_power.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <ctype.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "app_subghz_i18n_W.inc"
static const char* W(int id) {
    const char* s=W_STR[os_i18n_lang()][id]; return s?s:W_STR[OS_LANG_EN][id];
}
#define SG_DIR "/sdcard/subghz"
#define INDEX SG_DIR "/library.tsv"
#define RUNS_MAX 16384
#define RESULTS_MAX 8
/* Two points per display column, including the widest shipping panel. */
#define TRACE_POINTS_MAX 2466
#define BG 0x0b0e12
#define CARD 0x161b22
#define MUTED 0x9aa4b2
#define BLUE 0x1f6feb
#define GREEN 0x3fb950
static const char* const PRESETS[]={"AM650","AM270","FM238","FM476"};
static subghz_workbench_port_t port;
static sg_library_t* library;
static bool library_ready;
static lv_obj_t *lib_root, *lib_list, *lib_detail;
static uint32_t selected_remote;
static char filter[SG_REMOTE_NAME];
static board_subghz_signal_t pending_signal;
static int32_t* pending_pulses;
static size_t pending_count;
static char pending_file[SG_FILE_NAME];
static bool modal_transition;
static lv_obj_t *remote_field,*button_field,*form_error,*favorite_switch;
static uint32_t form_remote;
static size_t form_button;
static void library_build(void);
static void tool_build(void);
static void workbench_tick(lv_timer_t* t);
static void wizard_open(lv_event_t* e);
static void library_edit(lv_event_t* e);
static void show_result(lv_obj_t* p,const board_subghz_signal_t* sig);

static bool wide(void) { return lv_display_get_horizontal_resolution(NULL)>lv_display_get_vertical_resolution(NULL); }
static lv_obj_t* box(lv_obj_t* p,lv_flex_flow_t flow,bool solid) {
    lv_obj_t* o=lv_obj_create(p); lv_obj_set_clickable(o,false);
    lv_obj_set_size(o,LV_PCT(100),LV_SIZE_CONTENT); lv_obj_set_scrollable(o,false);
    lv_obj_set_style_bg_opa(o,solid?LV_OPA_COVER:LV_OPA_TRANSP,0);
    lv_obj_set_style_bg_color(o,lv_color_hex(CARD),0);
    lv_obj_set_style_border_width(o,0,0); lv_obj_set_style_radius(o,solid?10:0,0);
    lv_obj_set_style_pad_all(o,solid?16:0,0);
    lv_obj_set_style_pad_row(o,12,0); lv_obj_set_style_pad_column(o,16,0);
    lv_obj_set_flex_flow(o,flow); return o;
}
static lv_obj_t* label(lv_obj_t* p,const char* s,const lv_font_t* font,uint32_t color) {
    lv_obj_t* l=lv_label_create(p); lv_label_set_text(l,s);
    lv_obj_set_style_text_font(l,font,0); lv_obj_set_style_text_color(l,lv_color_hex(color),0); return l;
}
static lv_obj_t* prose(lv_obj_t* p,const char* s,const lv_font_t* font,uint32_t color) {
    lv_obj_t* l=label(p,s,font,color); lv_obj_set_width(l,LV_PCT(100));
    lv_label_set_long_mode(l,LV_LABEL_LONG_MODE_WRAP); return l;
}
static lv_obj_t* button(lv_obj_t* p,const char* text,int height,uint32_t color,lv_event_cb_t cb,uintptr_t data) {
    lv_obj_t* b=lv_button_create(p); lv_obj_set_size(b,LV_SIZE_CONTENT,height);
    lv_obj_set_style_pad_hor(b,20,0); lv_obj_set_style_radius(b,10,0);
    lv_obj_set_style_shadow_width(b,0,0); lv_obj_set_style_bg_color(b,lv_color_hex(color),0);
    lv_obj_t* caption=label(b,text,&aether_font_26,0xffffff);
    lv_obj_set_style_text_align(caption,LV_TEXT_ALIGN_CENTER,0); lv_obj_center(caption);
    if(cb) lv_obj_add_event_cb(b,cb,LV_EVENT_CLICKED,(void*)data);
    if(height==OS_CHIP_H) lv_obj_set_ext_click_area(b,OS_CHIP_EXT);
    return b;
}
static lv_obj_t* full_button(lv_obj_t* p,const char* s,uint32_t color,lv_event_cb_t cb,uintptr_t data) {
    lv_obj_t* b=button(p,s,OS_ROW_MIN,color,cb,data); lv_obj_set_width(b,LV_PCT(100));
    lv_obj_t* l=lv_obj_get_child(b,0); lv_obj_set_width(l,LV_PCT(100));
    lv_label_set_long_mode(l,LV_LABEL_LONG_MODE_DOTS); return b;
}
static lv_obj_t* field(lv_obj_t* p,const char* hint,const char* value,size_t max) {
    label(p,hint,&aether_font_20,MUTED);
    lv_obj_t* t=lv_textarea_create(p); lv_textarea_set_one_line(t,true);
    lv_obj_set_size(t,LV_PCT(100),OS_ROW_MIN); lv_textarea_set_max_length(t,max-1);
    lv_obj_set_style_text_font(t,&aether_font_26,0);
    lv_textarea_set_text(t,value?value:""); os_input_bind(t); return t;
}
static void close_modal(lv_event_t* e) { (void)e; os_input_hide(); os_modal_close(); }
static void notice(const char* s) {
    lv_obj_t* m=os_modal_open(OS_MODAL_CENTRE);
    prose(m,s,&aether_font_26,0xffffff);
    full_button(m,W(W_CLOSE),0x21262d,close_modal,0);
}
static void radio_text(const board_subghz_signal_t* sig,char* out,size_t cap) {
    snprintf(out,cap,"%lu.%02lu MHz · %s",(unsigned long)(sig->frequency/1000000u),
             (unsigned long)(sig->frequency%1000000u/10000u),PRESETS[sig->preset%4]);
}
static void root_style(lv_obj_t* root) {
    lv_obj_set_flex_flow(root,LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_all(root,16,0);
    lv_obj_set_style_pad_row(root,16,0); lv_obj_set_style_bg_color(root,lv_color_hex(BG),0);
    lv_obj_set_scrollable(root,!wide()); lv_obj_set_scroll_dir(root,LV_DIR_VER);
}
static lv_obj_t* header(lv_obj_t* root,const char* title) {
    lv_obj_t* h=box(root,LV_FLEX_FLOW_ROW,false); lv_obj_set_height(h,OS_ROW_MIN);
    lv_obj_set_style_pad_column(h,OS_CHIP_GAP,0);
    lv_obj_set_flex_align(h,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_t* t=label(h,title,&aether_font_32,0xffffff); lv_obj_set_width(t,0); lv_obj_set_flex_grow(t,1); lv_label_set_long_mode(t,LV_LABEL_LONG_MODE_WRAP); return h;
}
static void panes(lv_obj_t* root,lv_obj_t** left,lv_obj_t** right,int pct) {
    lv_obj_t* body=box(root,wide()?LV_FLEX_FLOW_ROW:LV_FLEX_FLOW_COLUMN,false);
    if(wide()) { lv_obj_set_flex_grow(body,1); lv_obj_set_height(body,0); }
    *left=box(body,LV_FLEX_FLOW_COLUMN,false); *right=box(body,LV_FLEX_FLOW_COLUMN,true);
    if(wide()) {
        lv_obj_set_size(*left,LV_PCT(pct),LV_PCT(100));
        lv_obj_set_size(*right,0,LV_PCT(100)); lv_obj_set_flex_grow(*right,1);
    }
    lv_obj_set_scrollable(*left,true); lv_obj_set_scroll_dir(*left,LV_DIR_VER);
    lv_obj_set_scrollable(*right,true); lv_obj_set_scroll_dir(*right,LV_DIR_VER);
}
static sg_remote_t* remote(uint32_t id) {
    if(library) for(size_t i=0;i<library->remote_count;i++) if(library->remotes[i].id==id) return &library->remotes[i];
    return NULL;
}
static bool ensure_library(void) {
    if(!library) {
        library=heap_caps_calloc(1,sizeof(*library),MALLOC_CAP_SPIRAM);
        if(library) library_ready=sg_library_load(library,INDEX);
    }
    return library && library_ready;
}
static bool persist(void) {
    mkdir(SG_DIR,0777);
    if(sg_library_save(library,INDEX)) return true;
    library_ready=sg_library_load(library,INDEX);
    return false;
}
static void pending_free(void) {
    free(pending_pulses); pending_pulses=NULL; pending_count=0; pending_file[0]=0;
}
static void save_modal_deleted(lv_event_t* e) {
    (void)e; if(!modal_transition) pending_free();
    remote_field=button_field=form_error=NULL;
}
static lv_obj_t* save_modal(void) {
    modal_transition=true; os_input_hide(); lv_obj_t* m=os_modal_open(OS_MODAL_CENTRE);
    modal_transition=false; lv_obj_add_event_cb(m,save_modal_deleted,LV_EVENT_DELETE,NULL); return m;
}
static void save_commit(lv_event_t* e) {
    (void)e;
    const char* name=lv_textarea_get_text(button_field);
    uint32_t id=form_remote;
    if(!id) id=sg_library_add_remote(library,lv_textarea_get_text(remote_field));
    char file[SG_FILE_NAME]; snprintf(file,sizeof(file),"%s",pending_file);
    /* Validate the metadata before writing a new signal. Failed changes are
     * reloaded so an error never leaves an unsaved remote in the UI. */
    if(!id || !sg_library_add_button(library,id,name,file[0]?file:"pending")) {
        library_ready=sg_library_load(library,INDEX); lv_label_set_text(form_error,W(W_NAME_INVALID)); return;
    }
    bool created=!file[0];
    if(created && !port.save(&pending_signal,pending_pulses,pending_count,file,sizeof(file))) {
        library_ready=sg_library_load(library,INDEX); lv_label_set_text(form_error,W(W_SAVE_ERROR)); return;
    }
    snprintf(library->buttons[library->button_count-1].file,SG_FILE_NAME,"%s",file);
    if(!persist()) {
        if(created) { char path[128]; snprintf(path,sizeof(path),SG_DIR"/%s.sub",file); remove(path); }
        lv_label_set_text(form_error,W(W_SAVE_ERROR)); return;
    }
    selected_remote=id;
    os_input_hide(); os_modal_close();
    if(lib_root) library_build();
}
static void save_form(lv_event_t* e) {
    form_remote=(uint32_t)(uintptr_t)lv_event_get_user_data(e);
    lv_obj_t* m=save_modal(); label(m,W(W_SAVE_BUTTON),&aether_font_32,0xffffff);
    if(!form_remote) remote_field=field(m,W(W_REMOTE_NAME),"",SG_REMOTE_NAME);
    else prose(m,remote(form_remote)->name,&aether_font_26,MUTED);
    size_t n=sg_library_button_count(library,form_remote); char initial[32];
    if(n<26) snprintf(initial,sizeof(initial),"%c",(int)('A'+n));
    else snprintf(initial,sizeof(initial),W(W_BUTTON_N),(unsigned)(n+1));
    button_field=field(m,W(W_BUTTON_NAME),initial,SG_BUTTON_NAME);
    form_error=prose(m,"",&aether_font_20,0xf85149);
    lv_obj_t* row=box(m,LV_FLEX_FLOW_ROW,false);
    lv_obj_set_flex_grow(button(row,W(W_CANCEL),OS_ROW_MIN,0x21262d,close_modal,0),1);
    lv_obj_set_flex_grow(button(row,W(W_SAVE),OS_ROW_MIN,BLUE,save_commit,0),1);
}
void subghz_workbench_save(const board_subghz_signal_t* sig,const int32_t* pulses,size_t count,const char* existing) {
    if(!ensure_library()) { notice(W(W_INDEX_ERROR)); return; }
    pending_free(); pending_signal=*sig;
    if(count) {
        pending_pulses=heap_caps_malloc(count*sizeof(int32_t),MALLOC_CAP_SPIRAM);
        if(!pending_pulses) { notice(W(W_MEMORY_ERROR)); return; }
        memcpy(pending_pulses,pulses,count*sizeof(int32_t)); pending_count=count;
    }
    if(existing) snprintf(pending_file,sizeof(pending_file),"%s",existing);
    lv_obj_t* m=save_modal(); label(m,W(W_SAVE_BUTTON),&aether_font_32,0xffffff);
    prose(m,W(W_GROUP_HINT),&aether_font_26,MUTED);
    full_button(m,W(W_NEW_REMOTE),BLUE,save_form,0);
    for(size_t i=0;i<library->remote_count;i++) {
        char name[96]; snprintf(name,sizeof(name),W(W_ADD_TO),library->remotes[i].name);
        full_button(m,name,0x21262d,save_form,library->remotes[i].id);
    }
    full_button(m,W(W_CANCEL),0x21262d,close_modal,0);
}
static void send_button(lv_event_t* e) {
    const size_t index=(uintptr_t)lv_event_get_user_data(e);
    if(!library || index>=library->button_count) return;
    int32_t* pulses=heap_caps_malloc(RUNS_MAX*sizeof(int32_t),MALLOC_CAP_SPIRAM);
    board_subghz_signal_t sig; size_t count=0;
    bool ok=pulses && port.load(library->buttons[index].file,&sig,pulses,RUNS_MAX,&count);
    if(ok && sig.rolling) notice(W(W_ROLLING_HINT));
    else if(ok && count) port.send(&sig,pulses,count); else notice(W(W_FILE_ERROR));
    free(pulses);
}
static void select_remote(lv_event_t* e) {
    selected_remote=(uint32_t)(uintptr_t)lv_event_get_user_data(e); library_build();
}
static bool matches(const char* s,const char* needle) {
    if(!*needle) return true;
    for(;*s;s++) {
        size_t i=0; while(needle[i] && s[i] && tolower((unsigned char)s[i])==tolower((unsigned char)needle[i])) i++;
        if(!needle[i]) return true;
    }
    return false;
}
static void search_commit(lv_event_t* e) {
    snprintf(filter,sizeof(filter),"%s",lv_textarea_get_text(remote_field));
    os_input_hide(); os_modal_close(); library_build();
}
static void search_open(lv_event_t* e) {
    lv_obj_t* m=os_modal_open(OS_MODAL_CENTRE);
    label(m,W(W_SEARCH),&aether_font_32,0xffffff);
    remote_field=field(m,W(W_REMOTE_NAME),filter,sizeof(filter));
    full_button(m,W(W_SEARCH),BLUE,search_commit,0);
    full_button(m,W(W_CANCEL),0x21262d,close_modal,0);
}
static void button_edit_save(lv_event_t* e) {
    if(!sg_library_rename_button(library,form_button,lv_textarea_get_text(button_field))) {
        lv_label_set_text(form_error,W(W_NAME_INVALID)); return;
    }
    if(!persist()) { lv_label_set_text(form_error,W(W_SAVE_ERROR)); return; }
    close_modal(e); library_build();
}
static void button_unlink(lv_event_t* e) {
    sg_library_remove_button(library,form_button);
    if(!persist()) { lv_label_set_text(form_error,W(W_SAVE_ERROR)); return; }
    close_modal(e); library_build();
}
static void button_edit(lv_event_t* e) {
    form_button=(uintptr_t)lv_event_get_user_data(e);
    if(form_button>=library->button_count) return;
    lv_obj_t* m=os_modal_open(OS_MODAL_CENTRE);
    label(m,W(W_EDIT_BUTTON),&aether_font_32,0xffffff);
    button_field=field(m,W(W_BUTTON_NAME),library->buttons[form_button].name,SG_BUTTON_NAME);
    prose(m,library->buttons[form_button].file,&aether_font_20,MUTED);
    form_error=prose(m,"",&aether_font_20,0xf85149);
    full_button(m,W(W_SAVE),BLUE,button_edit_save,0);
    full_button(m,W(W_UNLINK),0x21262d,button_unlink,0);
    full_button(m,W(W_CANCEL),0x21262d,close_modal,0);
}
static void remote_edit_save(lv_event_t* e) {
    sg_remote_t* r=remote(selected_remote); if(!r) return;
    if(!sg_library_rename(library,r->id,lv_textarea_get_text(remote_field))) {
        lv_label_set_text(form_error,W(W_NAME_INVALID)); return;
    }
    r->favorite=lv_obj_has_state(favorite_switch,LV_STATE_CHECKED);
    if(!persist()) { lv_label_set_text(form_error,W(W_SAVE_ERROR)); return; }
    close_modal(e); library_build();
}
static void remote_unlink(lv_event_t* e) {
    sg_library_remove_remote(library,selected_remote);
    if(!persist()) { lv_label_set_text(form_error,W(W_SAVE_ERROR)); return; }
    selected_remote=0; close_modal(e); library_build();
}
static void library_edit(lv_event_t* e) {
    sg_remote_t* r=remote(selected_remote); if(!r) return;
    lv_obj_t* m=os_modal_open(OS_MODAL_CENTRE);
    label(m,W(W_EDIT_REMOTE),&aether_font_32,0xffffff);
    remote_field=field(m,W(W_REMOTE_NAME),r->name,SG_REMOTE_NAME);
    lv_obj_t* row=box(m,LV_FLEX_FLOW_ROW,false); lv_obj_set_height(row,OS_ROW_MIN);
    lv_obj_set_flex_align(row,LV_FLEX_ALIGN_SPACE_BETWEEN,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    label(row,W(W_FAVORITE),&aether_font_26,0xffffff);
    favorite_switch=lv_switch_create(row); lv_obj_set_size(favorite_switch,104,56);
    lv_obj_set_ext_click_area(favorite_switch,16); if(r->favorite) lv_obj_add_state(favorite_switch,LV_STATE_CHECKED);
    form_error=prose(m,"",&aether_font_20,0xf85149);
    full_button(m,W(W_SAVE),BLUE,remote_edit_save,0);
    for(size_t i=0;i<library->button_count;i++) if(library->buttons[i].remote==r->id)
        full_button(m,library->buttons[i].name,0x21262d,button_edit,i);
    prose(m,W(W_UNLINK_HINT),&aether_font_20,MUTED);
    full_button(m,W(W_REMOVE_REMOTE),0x21262d,remote_unlink,0);
    full_button(m,W(W_CANCEL),0x21262d,close_modal,0);
}
static void library_raw(lv_event_t* e) {
    size_t index=(uintptr_t)lv_event_get_user_data(e);
    if(index>=library->button_count) return;
    int32_t* pulses=heap_caps_malloc(RUNS_MAX*sizeof(int32_t),MALLOC_CAP_SPIRAM);
    board_subghz_signal_t sig; size_t count=0;
    if(!pulses || !port.load(library->buttons[index].file,&sig,pulses,RUNS_MAX,&count) || !count) {
        free(pulses); notice(W(W_FILE_ERROR)); return;
    }
    close_modal(e);
    subghz_workbench_raw_open(&sig,pulses,count,library->buttons[index].file);
    free(pulses);
}
static void library_signals(lv_event_t* e) {
    if(!remote(selected_remote)) return;
    lv_obj_t* m=os_modal_open(OS_MODAL_CENTRE);
    label(m,W(W_SIGNALS),&aether_font_32,0xffffff);
    for(size_t i=0;i<library->button_count;i++) if(library->buttons[i].remote==selected_remote) {
        lv_obj_t* card=box(m,LV_FLEX_FLOW_COLUMN,true);
        prose(card,library->buttons[i].name,&aether_font_26,0xffffff);
        board_subghz_signal_t sig;
        if(!port.load(library->buttons[i].file,&sig,NULL,0,NULL)) {
            prose(card,W(W_FILE_ERROR),&aether_font_20,MUTED); continue;
        }
        char radio[64]; radio_text(&sig,radio,sizeof(radio));
        if(sig.sub[0]) show_result(card,&sig);
        else { prose(card,sig.protocol,&aether_font_26,0xffffff); prose(card,radio,&aether_font_20,MUTED); }
        if(sig.rolling) prose(card,W(W_ROLLING_HINT),&aether_font_20,MUTED);
        if(!strcmp(sig.protocol,"RAW")) full_button(card,W(W_RAW_LAB),BLUE,library_raw,i);
    }
    full_button(m,W(W_CLOSE),0x21262d,close_modal,0);
}
static void library_build(void) {
    if(!lib_root) return;
    lv_obj_clean(lib_root); root_style(lib_root);
    lv_obj_t* h=header(lib_root,W(W_LIBRARY));
    if(!wide()) { lv_obj_set_height(h,LV_SIZE_CONTENT); h=box(lib_root,LV_FLEX_FLOW_ROW,false); }
    button(h,W(W_SEARCH),OS_CHIP_H,0x21262d,search_open,0);
    button(h,W(W_ADD),OS_CHIP_H,BLUE,wizard_open,0);
    panes(lib_root,&lib_list,&lib_detail,44);
    if(!ensure_library()) { prose(lib_list,W(W_INDEX_ERROR),&aether_font_26,MUTED); return; }
    uint32_t first=0; bool shown=false;
    for(int favorite=1;favorite>=0;favorite--) for(size_t i=0;i<library->remote_count;i++) {
        sg_remote_t* r=&library->remotes[i]; if(r->favorite!=favorite || !matches(r->name,filter)) continue;
        if(!first) first=r->id;
        if(r->id==selected_remote) shown=true;
    }
    if(!shown) selected_remote=first;
    for(int favorite=1;favorite>=0;favorite--) for(size_t i=0;i<library->remote_count;i++) {
        sg_remote_t* r=&library->remotes[i]; if(r->favorite!=favorite || !matches(r->name,filter)) continue;
        lv_obj_t* row=box(lib_list,LV_FLEX_FLOW_COLUMN,true); lv_obj_set_clickable(row,true);
        lv_obj_set_height(row,OS_ROW_MIN); lv_obj_set_style_pad_row(row,4,0);
        lv_obj_set_flex_align(row,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_START);
        lv_obj_set_style_border_width(row,r->id==selected_remote?2:0,0);
        lv_obj_set_style_border_color(row,lv_color_hex(BLUE),0);
        lv_obj_t* name=prose(row,r->name,&aether_font_26,0xffffff); lv_label_set_long_mode(name,LV_LABEL_LONG_MODE_DOTS);
        size_t buttons=sg_library_button_count(library,r->id);
        char meta[96]; if(buttons==1) snprintf(meta,sizeof(meta),"%s",W(W_ONE_BUTTON));
        else snprintf(meta,sizeof(meta),W(W_BUTTONS_N),(unsigned)buttons);
        if(r->favorite) { strncat(meta," · ",sizeof(meta)-strlen(meta)-1); strncat(meta,W(W_FAVORITE),sizeof(meta)-strlen(meta)-1); }
        label(row,meta,&aether_font_20,MUTED);
        lv_obj_add_event_cb(row,select_remote,LV_EVENT_CLICKED,(void*)(uintptr_t)r->id);
    }
    if(!first) prose(lib_list,*filter?W(W_NO_MATCH):W(W_EMPTY_LIBRARY),&aether_font_26,MUTED);
    sg_remote_t* r=remote(selected_remote);
    if(!r) { prose(lib_detail,W(W_LIBRARY_HINT),&aether_font_26,MUTED); return; }
    prose(lib_detail,r->name,&aether_font_32,0xffffff);
    for(size_t i=0;i<library->button_count;i++) if(library->buttons[i].remote==r->id) {
        board_subghz_signal_t sig;
        if(port.load(library->buttons[i].file,&sig,NULL,0,NULL)) {
            char radio[64]; radio_text(&sig,radio,sizeof(radio));
            char caption[112]; snprintf(caption,sizeof(caption),"%s · %s",sig.protocol,radio);
            prose(lib_detail,caption,&aether_font_20,MUTED);
        }
        break;
    }
    lv_obj_set_style_pad_row(lib_detail,8,0);
    lv_obj_t* row=NULL; size_t n=0;
    for(size_t i=0;i<library->button_count;i++) if(library->buttons[i].remote==r->id) {
        if(n%2==0) row=box(lib_detail,LV_FLEX_FLOW_ROW,false);
        lv_obj_t* b=button(row,library->buttons[i].name,OS_ROW_MIN,BLUE,send_button,i);
        lv_obj_set_width(b,0); lv_obj_set_flex_grow(b,1);
        lv_obj_t* caption=lv_obj_get_child(b,0); lv_obj_set_width(caption,LV_PCT(100));
        lv_label_set_long_mode(caption,LV_LABEL_LONG_MODE_DOTS); n++;
    }
    row=box(lib_detail,LV_FLEX_FLOW_ROW,false);
    lv_obj_set_flex_grow(button(row,W(W_EDIT),OS_ROW_MIN,0x21262d,library_edit,0),1);
    lv_obj_set_flex_grow(button(row,W(W_SIGNALS),OS_ROW_MIN,0x21262d,library_signals,0),1);
    prose(lib_detail,W(W_CONFIRM_EACH),&aether_font_20,MUTED);
}
static lv_timer_t* workbench_timer;
static bool library_wide,tool_wide;
static void timer_start(void) { if(!workbench_timer) workbench_timer=lv_timer_create(workbench_tick,200,NULL); }
static void library_create(lv_obj_t* root) { lib_root=root; library_wide=wide(); library_build(); timer_start(); }
static void library_destroy(void) { os_input_hide(); os_modal_close(); lib_root=lib_list=lib_detail=NULL; }
void subghz_workbench_library_open(void) {
    port.pause(); static const os_view_t v={.on_create=library_create,.on_destroy=library_destroy}; os_view_push(&v);
}
void subghz_workbench_init(const subghz_workbench_port_t* p) { port=*p; }

/* The view and worker hold separate references. A closed view never waits
 * for a worker, and a worker never dereferences a widget or a view's buffer. */
typedef struct {
    atomic_uint refs;
    atomic_bool cancel,done;
    atomic_size_t progress;
    int32_t* pulses;
    size_t count,found;
    uint32_t frequency;
    uint8_t preset;
    bool ok;
    flipper_subghz_decode_result_t results[RESULTS_MAX];
} decode_job_t;
static decode_job_t* job;
static void job_release(decode_job_t* j) {
    if(j && atomic_fetch_sub_explicit(&j->refs,1,memory_order_acq_rel)==1) { free(j->pulses); free(j); }
}
static void job_cancel(void) {
    if(job) { atomic_store(&job->cancel,true); job_release(job); job=NULL; }
}
static bool job_progress(size_t done,size_t total,void* ctx) {
    decode_job_t* j=ctx; atomic_store(&j->progress,done);
    if(done<total) vTaskDelay(pdMS_TO_TICKS(1));
    return !atomic_load(&j->cancel);
}
static void decode_worker(void* ctx) {
    decode_job_t* j=ctx;
    j->ok=flipper_subghz_decode_raw(j->pulses,j->count,j->frequency,j->preset,
                                  j->results,RESULTS_MAX,&j->found,job_progress,j);
    atomic_store_explicit(&j->done,true,memory_order_release);
    job_release(j); vTaskDelete(NULL);
}
static bool decode_start(const int32_t* pulses,size_t count,const board_subghz_signal_t* sig) {
    job_cancel(); if(!pulses || !count) return false;
    decode_job_t* j=heap_caps_calloc(1,sizeof(*j),MALLOC_CAP_SPIRAM);
    if(!j) return false;
    j->pulses=heap_caps_malloc(count*sizeof(int32_t),MALLOC_CAP_SPIRAM);
    if(!j->pulses) { free(j); return false; }
    memcpy(j->pulses,pulses,count*sizeof(int32_t));
    j->count=count; j->frequency=sig->frequency; j->preset=sig->preset;
    atomic_init(&j->refs,2); atomic_init(&j->cancel,false); atomic_init(&j->done,false); atomic_init(&j->progress,0);
    if(xTaskCreate(decode_worker,"subghz_decode",8192,j,3,NULL)!=pdPASS) {
        job_release(j); job_release(j); return false;
    }
    job=j; return true;
}
typedef enum { TOOL_WIZARD,TOOL_RAW } tool_kind_t;
static tool_kind_t tool_kind;
static lv_obj_t *tool_root,*tool_left,*tool_right,*tool_status,*tool_aux,*tool_bar;
static lv_obj_t *trace,*graph,*axis_start,*axis_mid,*axis_end,*pan_slider,*decode_button;
static board_subghz_signal_t tool_signal;
static int32_t* tool_pulses;
static size_t tool_count,result_index;
static char tool_file[SG_FILE_NAME];
static bool tool_wake,raw_result_shown;
static int wizard_phase,wizard_preset,capture_preset;
static bool wizard_done,wizard_unknown,wizard_failed;
static uint32_t phase_started,candidate_hz;
static float candidate_floor;
static sg_detection_t detection;
static int64_t raw_total,raw_window,raw_start;
EXT_RAM_BSS_ATTR static lv_point_precise_t trace_points[TRACE_POINTS_MAX];
EXT_RAM_BSS_ATTR static board_subghz_signal_t wizard_signals[16];

static void tool_wake_set(bool want) {
    if(tool_wake==want) return;
    tool_wake=want;
    if(want) os_power_wake_lock(); else os_power_wake_unlock();
}
static void stop_capture(void) { board_subghz_record_stop(); board_subghz_analyse_stop(); board_subghz_stop(); }
static void tool_cancel(lv_event_t* e) { (void)e; os_view_pop(); }
static void take_recording(void) {
    board_subghz_record_stop();
    size_t n=board_subghz_record_len();
    if(n && n>tool_count) {
        int32_t* p=heap_caps_malloc(RUNS_MAX*sizeof(int32_t),MALLOC_CAP_SPIRAM);
        if(p) {
            n=board_subghz_record_take(p,RUNS_MAX);
            if(n) { free(tool_pulses); tool_pulses=p; tool_count=n; capture_preset=wizard_preset; } else free(p);
        }
    }
}
static void wizard_start(void) {
    stop_capture(); job_cancel(); free(tool_pulses); tool_pulses=NULL; tool_count=0;
    memset(&tool_signal,0,sizeof(tool_signal));
    wizard_phase=1; wizard_preset=capture_preset=0; wizard_done=wizard_unknown=false;
    candidate_hz=0; candidate_floor=-95; sg_detection_begin(&detection,NULL,0);
    phase_started=lv_tick_get(); wizard_failed=!board_subghz_analyse_start_narrow();
    tool_wake_set(!wizard_failed); tool_build();
}
static void wizard_repeat(lv_event_t* e) { (void)e; wizard_start(); }
static void wizard_save(lv_event_t* e) {
    (void)e; subghz_workbench_save(&tool_signal,tool_pulses,tool_count,NULL);
}
static void progress_bar(lv_obj_t* parent,int value) {
    tool_bar=lv_bar_create(parent); lv_obj_set_size(tool_bar,LV_PCT(100),16);
    lv_bar_set_range(tool_bar,0,100); lv_bar_set_value(tool_bar,value,LV_ANIM_OFF);
    lv_obj_set_style_bg_opa(tool_bar,LV_OPA_COVER,LV_PART_MAIN);
    lv_obj_set_style_bg_color(tool_bar,lv_color_hex(0x21262d),LV_PART_MAIN);
    lv_obj_set_style_bg_color(tool_bar,lv_color_hex(BLUE),LV_PART_INDICATOR);
}
static void result_signal(board_subghz_signal_t* sig) {
    *sig=tool_signal;
    if(tool_kind==TOOL_RAW && job && atomic_load_explicit(&job->done,memory_order_acquire) && job->ok && result_index<job->found) {
        const flipper_subghz_decode_result_t* r=&job->results[result_index];
        memset(sig,0,sizeof(*sig));
        snprintf(sig->protocol,sizeof(sig->protocol),"%s",r->decoded.protocol);
        snprintf(sig->text,sizeof(sig->text),"%s",r->decoded.text);
        snprintf(sig->sub,sizeof(sig->sub),"%s",r->decoded.sub);
        sig->frequency=tool_signal.frequency; sig->preset=tool_signal.preset;
        sig->rolling=r->decoded.rolling; sig->count=r->frames>UINT16_MAX?UINT16_MAX:r->frames;
    }
}
static void show_result(lv_obj_t* p,const board_subghz_signal_t* sig) {
    lv_obj_t* h=box(p,LV_FLEX_FLOW_ROW,false);
    lv_obj_set_flex_align(h,LV_FLEX_ALIGN_SPACE_BETWEEN,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_t* protocol=label(h,sig->protocol,&aether_font_32,0xffffff);
    lv_obj_set_width(protocol,0); lv_obj_set_flex_grow(protocol,1);
    lv_label_set_long_mode(protocol,LV_LABEL_LONG_MODE_WRAP);
    label(h,W(W_RECOGNIZED),&aether_font_20,GREEN);
    const char* bit=strstr(sig->sub,"\nBit: "); unsigned bits=bit?(unsigned)strtoul(bit+6,NULL,10):0;
    char value[96];
    if(bits) snprintf(value,sizeof(value),W(W_CODE_BITS),W(sig->rolling?W_ROLLING:W_FIXED),(unsigned)bits);
    else snprintf(value,sizeof(value),"%s",W(sig->rolling?W_ROLLING:W_FIXED));
    prose(p,value,&aether_font_26,0xffffff);
    radio_text(sig,value,sizeof(value)); label(p,value,&aether_font_20,MUTED);
    const char* key=strstr(sig->sub,"\nKey: ");
    if(key) {
        char hex[17]={0}; size_t n=0; key+=6;
        while(*key && *key!='\n' && *key!='\r' && n<16) { if(*key!=' ') hex[n++]=*key; key++; }
        snprintf(value,sizeof(value),W(W_KEY),hex); prose(p,value,&aether_font_26,0xffffff);
    }
    if(sig->count) {
        snprintf(value,sizeof(value),W(W_FRAMES_N),(unsigned)sig->count);
        label(p,value,&aether_font_20,MUTED);
    }
}
static void wizard_build(void) {
    lv_obj_t* h=header(tool_root,W(W_DETECT));
    char number[12]; snprintf(number,sizeof(number),"%d / 3",wizard_phase);
    label(h,number,&aether_font_26,MUTED); button(h,W(W_CANCEL),OS_CHIP_H,0x21262d,tool_cancel,0);
    panes(tool_root,&tool_left,&tool_right,49);
    const int steps[]={W_STEP_NOISE,W_STEP_CHANNEL,W_STEP_PROTOCOL};
    for(int i=0;i<3;i++) {
        bool complete=i+1<wizard_phase || wizard_done;
        bool active=i+1==wizard_phase && !wizard_done;
        lv_obj_t* row=box(tool_left,LV_FLEX_FLOW_ROW,true); lv_obj_set_height(row,OS_ROW_MIN);
        lv_obj_set_style_border_width(row,active?2:0,0); lv_obj_set_style_border_color(row,lv_color_hex(BLUE),0);
        lv_obj_set_flex_align(row,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
        if(complete) label(row,AETHER_SYM_CHECK,&aether_icons_28,GREEN);
        else { snprintf(number,sizeof(number),"%d",i+1); label(row,number,&aether_font_26,active?0xffffff:MUTED); }
        lv_obj_t* t=label(row,W(steps[i]),&aether_font_26,complete||active?0xffffff:MUTED);
        lv_obj_set_flex_grow(t,1); lv_label_set_long_mode(t,LV_LABEL_LONG_MODE_WRAP);
    }
    if(wizard_failed) {
        prose(tool_right,W(W_RADIO_ERROR),&aether_font_26,0xffffff);
        full_button(tool_right,W(W_REPEAT),BLUE,wizard_repeat,0);
    } else if(wizard_done) {
        show_result(tool_right,&tool_signal);
        lv_obj_t* row=box(tool_right,LV_FLEX_FLOW_ROW,false);
        lv_obj_set_flex_grow(button(row,W(W_REPEAT),OS_ROW_MIN,0x21262d,wizard_repeat,0),1);
        lv_obj_set_flex_grow(button(row,W(W_SAVE_BUTTON),OS_ROW_MIN,BLUE,wizard_save,0),1);
    } else if(wizard_unknown) {
        prose(tool_right,W(W_NOT_RECOGNIZED),&aether_font_32,0xffffff);
        prose(tool_right,W(W_UNKNOWN_HINT),&aether_font_20,MUTED);
        char radio[64]; radio_text(&tool_signal,radio,sizeof(radio)); label(tool_right,radio,&aether_font_20,MUTED);
        if(tool_count) full_button(tool_right,W(W_SAVE_RAW),BLUE,wizard_save,0);
        full_button(tool_right,W(W_REPEAT),0x21262d,wizard_repeat,0);
    } else if(wizard_phase==1) {
        prose(tool_right,W(W_REST_REMOTE),&aether_font_32,0xffffff);
        prose(tool_right,W(W_DONT_PRESS),&aether_font_26,0xffffff);
        label(tool_right,W(W_MEASURING),&aether_font_20,MUTED); progress_bar(tool_right,0);
        tool_status=label(tool_right,"",&aether_font_26,0xffffff);
        prose(tool_right,W(W_PRESS_LATER),&aether_font_20,MUTED);
    } else if(wizard_phase==2) {
        int instruction=detection.phase==SG_RELEASE?W_RELEASE_BUTTON:
                        detection.phase==SG_PRESS_AGAIN?W_PRESS_AGAIN:W_HOLD_BUTTON;
        prose(tool_right,W(instruction),&aether_font_32,0xffffff);
        label(tool_right,W(detection.phase==SG_SEARCH?W_SEARCHING:W_VERIFY_CHANNEL),&aether_font_20,MUTED);
        tool_status=label(tool_right,"",&aether_font_32,0xffffff);
        tool_aux=prose(tool_right,W(W_WAIT_SIGNAL),&aether_font_26,GREEN);
        prose(tool_right,W(detection.phase==SG_SEARCH?W_SCAN_HINT:W_RELEASE_HINT),&aether_font_20,MUTED);
        if(lv_tick_get()-phase_started>15000) full_button(tool_right,W(W_REPEAT),0x21262d,wizard_repeat,0);
    } else {
        prose(tool_right,W(W_KEEP_PRESSING),&aether_font_32,0xffffff);
        label(tool_right,W(W_ANALYZING),&aether_font_26,0xffffff);
        char radio[64]; radio_text(&tool_signal,radio,sizeof(radio)); label(tool_right,radio,&aether_font_20,MUTED);
        tool_status=label(tool_right,W(W_CHECKING_PROTOCOL),&aether_font_20,MUTED);
        prose(tool_right,W(W_NOT_CONFIRMED),&aether_font_20,MUTED);
    }
}
static uint8_t channel_observations(sg_observation_t* out) {
    board_subghz_peak_t peaks[SG_DETECTION_CHANNELS];
    uint8_t n=board_subghz_analyse_peaks(peaks,SG_DETECTION_CHANNELS);
    for(uint8_t i=0;i<n;i++) out[i]=(sg_observation_t){
        .frequency=peaks[i].frequency,.samples=peaks[i].samples,.hits=peaks[i].hits,
        .age_ms=peaks[i].age_ms,.sample_age_ms=peaks[i].sample_age_ms,
        .rssi_dbm=peaks[i].rssi_dbm,.hit_dbm=peaks[i].hit_dbm,.floor_dbm=peaks[i].floor_dbm};
    return n;
}
static void wizard_poll(void) {
    if(wizard_done || wizard_unknown || wizard_failed) return;
    uint32_t elapsed=lv_tick_get()-phase_started;
    if(wizard_phase==1) {
        float dbm=-127; uint32_t passes=0;
        board_subghz_analyse_state(NULL,&dbm,NULL,NULL,&passes);
        if(tool_status) { char noise[64]; snprintf(noise,sizeof(noise),W(W_NOISE_DBM),(int)dbm); lv_label_set_text(tool_status,noise); }
        if(tool_bar) lv_bar_set_value(tool_bar,elapsed<2000?elapsed/20:100,LV_ANIM_OFF);
        if(elapsed>=2000 && passes>=2 && board_subghz_analyse_begin_search()) {
            sg_observation_t obs[SG_DETECTION_CHANNELS]; uint8_t n=channel_observations(obs);
            sg_detection_begin(&detection,obs,n);
            wizard_phase=2; phase_started=lv_tick_get(); tool_build();
        }
        if(elapsed>15000 && !passes) { wizard_failed=true; stop_capture(); tool_wake_set(false); tool_build(); }
    } else if(wizard_phase==2) {
        sg_observation_t obs[SG_DETECTION_CHANNELS]; uint8_t n=channel_observations(obs);
        sg_detection_phase_t previous=detection.phase;
        sg_detection_update(&detection,obs,n,lv_tick_get());
        if(previous!=detection.phase) tool_build();
        candidate_hz=detection.frequency; candidate_floor=detection.floor_dbm;
        if(candidate_hz) {
            if(tool_status) { char f[64]; snprintf(f,sizeof(f),"%lu.%02lu MHz",(unsigned long)(candidate_hz/1000000),(unsigned long)(candidate_hz%1000000/10000)); lv_label_set_text(tool_status,f); }
            if(tool_aux) { char s[64]; snprintf(s,sizeof(s),W(W_CANDIDATE_DBM),(int)detection.hit_dbm); lv_label_set_text(tool_aux,s); }
            if(detection.phase==SG_CHANNEL_READY) {
                board_subghz_analyse_stop(); wizard_phase=3; wizard_preset=0;
                tool_signal.frequency=candidate_hz; tool_signal.preset=0;
                wizard_failed=!board_subghz_start(candidate_hz,0);
                if(!wizard_failed) board_subghz_record_start_with_floor(candidate_floor);
                else tool_wake_set(false);
                phase_started=lv_tick_get(); tool_build();
            }
        }
        if(elapsed>15000 && elapsed<15400) tool_build();
    } else {
        uint8_t n=board_subghz_signals(wizard_signals,16); int best=-1;
        for(uint8_t i=0;i<n;i++) if(wizard_signals[i].count>=2 &&
            (best<0 || wizard_signals[i].count>wizard_signals[best].count)) best=i;
        if(best>=0) {
            tool_signal=wizard_signals[best];
            take_recording(); stop_capture();
            if(!tool_pulses) tool_pulses=heap_caps_malloc(RUNS_MAX*sizeof(int32_t),MALLOC_CAP_SPIRAM);
            if(tool_pulses) {
                size_t count=board_subghz_encode(&tool_signal,tool_pulses,RUNS_MAX);
                if(count) tool_count=count;
            }
            wizard_done=true; tool_wake_set(false); tool_build(); return;
        }
        if(elapsed>=3000) {
            take_recording(); board_subghz_stop(); wizard_preset++;
            if(wizard_preset<4) {
                tool_signal.preset=wizard_preset;
                wizard_failed=!board_subghz_start(candidate_hz,wizard_preset);
                if(!wizard_failed) board_subghz_record_start_with_floor(candidate_floor);
                else tool_wake_set(false);
                phase_started=lv_tick_get(); tool_build();
            } else { tool_signal.preset=capture_preset; wizard_unknown=true; tool_wake_set(false); tool_build(); }
        }
    }
}

/* Plot actual run durations against time. At broad scales runs that land on
 * one display pixel are coalesced; zooming exposes their individual edges. */
static void raw_draw(void) {
    if(!graph || !trace || !tool_pulses || raw_window<=0) return;
    int w=lv_obj_get_content_width(graph),h=lv_obj_get_content_height(graph);
    if(w<2 || h<2) return;
    int64_t at=0,end=raw_start+raw_window; size_t points=0; int last_x=-1;
    for(size_t i=0;i<tool_count && at<end;i++) {
        int64_t duration=tool_pulses[i]<0?-(int64_t)tool_pulses[i]:tool_pulses[i];
        int64_t next=at+duration;
        if(next>raw_start) {
            int64_t a=at>raw_start?at:raw_start,b=next<end?next:end;
            int x=(int)((a-raw_start)*(w-1)/raw_window),x2=(int)((b-raw_start)*(w-1)/raw_window);
            int y=tool_pulses[i]>0?16:h-16;
            if(x2>last_x && points+2<=TRACE_POINTS_MAX) {
                trace_points[points++]=(lv_point_precise_t){x,y};
                trace_points[points++]=(lv_point_precise_t){x2,y}; last_x=x2;
            }
        }
        at=next;
    }
    if(points) lv_line_set_points(trace,trace_points,points);
    lv_obj_invalidate(trace);
    char t[32];
    if(axis_start) { snprintf(t,sizeof(t),"%llu.%02llu ms",(unsigned long long)(raw_start/1000),(unsigned long long)(raw_start%1000/10)); lv_label_set_text(axis_start,t); }
    if(axis_mid) { int64_t v=raw_start+raw_window/2; snprintf(t,sizeof(t),"%llu.%02llu ms",(unsigned long long)(v/1000),(unsigned long long)(v%1000/10)); lv_label_set_text(axis_mid,t); }
    if(axis_end) { int64_t v=raw_start+raw_window; snprintf(t,sizeof(t),"%llu.%02llu ms",(unsigned long long)(v/1000),(unsigned long long)(v%1000/10)); lv_label_set_text(axis_end,t); }
}
static void raw_resized(lv_event_t* e) { (void)e; raw_draw(); }
static void pan_changed(lv_event_t* e) {
    raw_start=(raw_total-raw_window)*lv_slider_get_value(lv_event_get_target(e))/1000; raw_draw();
}
static void zoom_changed(lv_event_t* e) {
    bool in=(uintptr_t)lv_event_get_user_data(e)!=0;
    int64_t next=in?raw_window/2:raw_window*2;
    if(next<500) next=500;
    if(next>raw_total) next=raw_total;
    raw_window=next; if(raw_start+next>raw_total) raw_start=raw_total-next;
    if(pan_slider) lv_slider_set_value(pan_slider,raw_total>raw_window?raw_start*1000/(raw_total-raw_window):0,LV_ANIM_OFF);
    raw_draw();
}
static void raw_decode(lv_event_t* e) {
    (void)e; raw_result_shown=false; result_index=0;
    if(!decode_start(tool_pulses,tool_count,&tool_signal)) { notice(W(W_MEMORY_ERROR)); return; }
    tool_wake_set(true); tool_build();
}
static void raw_save(lv_event_t* e) {
    board_subghz_signal_t sig; result_signal(&sig);
    bool decoded=job && atomic_load_explicit(&job->done,memory_order_acquire) && job->ok && job->found;
    subghz_workbench_save(&sig,tool_pulses,tool_count,decoded?NULL:tool_file);
}
static void choose_result(lv_event_t* e) {
    result_index=(uintptr_t)lv_event_get_user_data(e); close_modal(e); tool_build();
}
static void results_open(lv_event_t* e) {
    if(!job || !atomic_load_explicit(&job->done,memory_order_acquire)) return;
    lv_obj_t* m=os_modal_open(OS_MODAL_CENTRE); label(m,W(W_RESULTS),&aether_font_32,0xffffff);
    for(size_t i=0;i<job->found;i++) {
        const flipper_subghz_decode_result_t* r=&job->results[i];
        char title[96]; snprintf(title,sizeof(title),"%s · %u",r->decoded.protocol,(unsigned)r->frames);
        full_button(m,title,i==result_index?BLUE:0x21262d,choose_result,i);
        prose(m,r->decoded.text,&aether_font_20,MUTED);
    }
    if(job->found==RESULTS_MAX) prose(m,W(W_RESULT_LIMIT),&aether_font_20,MUTED);
    full_button(m,W(W_CLOSE),0x21262d,close_modal,0);
}
static void raw_build(void) {
    lv_obj_t* h=header(tool_root,W(W_RAW_LAB)); char radio[64]; radio_text(&tool_signal,radio,sizeof(radio));
    if(wide()) label(h,radio,&aether_font_20,MUTED);
    panes(tool_root,&tool_left,&tool_right,60); lv_obj_set_style_pad_row(tool_right,6,0);
    lv_obj_t* name=prose(tool_left,tool_file[0]?tool_file:W(W_RAW_CAPTURE),&aether_font_26,0xffffff);
    lv_label_set_long_mode(name,LV_LABEL_LONG_MODE_DOTS);
    if(!wide()) label(tool_left,radio,&aether_font_20,MUTED);
    graph=box(tool_left,LV_FLEX_FLOW_COLUMN,true);
    lv_obj_set_height(graph,wide()?lv_display_get_vertical_resolution(NULL)-464:230);
    lv_obj_set_style_pad_all(graph,12,0); lv_obj_set_style_border_width(graph,1,0);
    lv_obj_set_style_border_color(graph,lv_color_hex(0x30363d),0);
    trace=lv_line_create(graph); lv_obj_set_size(trace,LV_PCT(100),LV_PCT(100));
    lv_obj_set_style_line_width(trace,2,0); lv_obj_set_style_line_color(trace,lv_color_hex(GREEN),0);
    lv_obj_add_event_cb(graph,raw_resized,LV_EVENT_SIZE_CHANGED,NULL);
    lv_obj_t* axis=box(tool_left,LV_FLEX_FLOW_ROW,false);
    lv_obj_set_flex_align(axis,LV_FLEX_ALIGN_SPACE_BETWEEN,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    axis_start=label(axis,"",&aether_font_20,MUTED); axis_mid=label(axis,"",&aether_font_20,MUTED); axis_end=label(axis,"",&aether_font_20,MUTED);
    lv_obj_t* pan=box(tool_left,LV_FLEX_FLOW_COLUMN,false);
    lv_obj_set_height(pan,64); lv_obj_set_style_pad_hor(pan,16,0);
    lv_obj_set_flex_align(pan,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_START);
    pan_slider=lv_slider_create(pan); lv_obj_set_size(pan_slider,LV_PCT(100),12);
    lv_slider_set_range(pan_slider,0,1000); lv_obj_set_ext_click_area(pan_slider,38);
    lv_slider_set_value(pan_slider,raw_total>raw_window?raw_start*1000/(raw_total-raw_window):0,LV_ANIM_OFF);
    lv_obj_add_event_cb(pan_slider,pan_changed,LV_EVENT_VALUE_CHANGED,NULL);
    lv_obj_t* controls=box(tool_left,LV_FLEX_FLOW_ROW,false); lv_obj_set_style_pad_top(controls,0,0);
    lv_obj_set_flex_grow(button(controls,W(W_ZOOM_OUT),OS_ROW_MIN,0x21262d,zoom_changed,0),1);
    lv_obj_set_flex_grow(button(controls,W(W_ZOOM_IN),OS_ROW_MIN,0x21262d,zoom_changed,1),1);
    decode_button=button(controls,W(W_DECODE),OS_ROW_MIN,BLUE,raw_decode,0); lv_obj_set_flex_grow(decode_button,1);
    if(job && !atomic_load_explicit(&job->done,memory_order_acquire)) {
        lv_obj_add_state(decode_button,LV_STATE_DISABLED);
        prose(tool_right,W(W_ANALYZING),&aether_font_32,0xffffff); progress_bar(tool_right,0);
        tool_status=prose(tool_right,W(W_RAW_READONLY),&aether_font_20,MUTED);
    } else if(job && job->ok && job->found) {
        board_subghz_signal_t sig; result_signal(&sig); show_result(tool_right,&sig);
        full_button(tool_right,W(W_SAVE_REMOTE),BLUE,raw_save,0);
        if(job->found>1) full_button(tool_right,W(W_RESULTS),0x21262d,results_open,0);
        prose(tool_right,W(W_RAW_KEPT),&aether_font_20,MUTED);
    } else {
        prose(tool_right,job?W(job->ok?W_NOT_RECOGNIZED:W_DECODE_ERROR):W(W_RAW_CAPTURE),&aether_font_32,0xffffff);
        prose(tool_right,W(W_RAW_HINT),&aether_font_26,MUTED);
        prose(tool_right,W(W_RAW_READONLY),&aether_font_20,MUTED);
        if(tool_file[0]) full_button(tool_right,W(W_SAVE_REMOTE),BLUE,raw_save,0);
    }
    if(tool_count==RUNS_MAX) prose(tool_right,W(W_CAPTURE_LIMIT),&aether_font_20,MUTED);
}
static void tool_build(void) {
    if(!tool_root) return;
    trace=graph=axis_start=axis_mid=axis_end=pan_slider=decode_button=NULL;
    tool_status=tool_aux=tool_bar=NULL;
    lv_obj_clean(tool_root); root_style(tool_root);
    if(tool_kind==TOOL_WIZARD) wizard_build(); else raw_build();
    lv_obj_update_layout(tool_root); if(tool_kind==TOOL_RAW) raw_draw();
}
static void tool_create(lv_obj_t* root) {
    tool_root=root; tool_wide=wide(); timer_start();
    if(tool_kind==TOOL_WIZARD) wizard_start(); else tool_build();
}
static void tool_destroy(void) {
    os_input_hide(); os_modal_close();
    if(tool_kind==TOOL_WIZARD) stop_capture();
    tool_wake_set(false); job_cancel(); free(tool_pulses); tool_pulses=NULL; tool_count=0;
    tool_root=tool_left=tool_right=tool_status=tool_aux=tool_bar=NULL;
    trace=graph=pan_slider=NULL; if(lib_root) library_build();
}
static const os_view_t TOOL_VIEW={.on_create=tool_create,.on_destroy=tool_destroy};
static void wizard_open(lv_event_t* e) {
    (void)e; if(!ensure_library()) { notice(W(W_INDEX_ERROR)); return; }
    tool_kind=TOOL_WIZARD; tool_file[0]=0; os_view_push(&TOOL_VIEW);
}
void subghz_workbench_raw_open(const board_subghz_signal_t* sig,const int32_t* pulses,size_t count,const char* name) {
    if(!pulses || !count) { notice(W(W_FILE_ERROR)); return; }
    int32_t* p=heap_caps_malloc(count*sizeof(int32_t),MALLOC_CAP_SPIRAM);
    if(!p) { notice(W(W_MEMORY_ERROR)); return; }
    memcpy(p,pulses,count*sizeof(int32_t)); port.pause();
    tool_kind=TOOL_RAW; tool_signal=*sig; tool_pulses=p; tool_count=count;
    snprintf(tool_file,sizeof(tool_file),"%s",name?name:"");
    raw_total=0; for(size_t i=0;i<count;i++) raw_total+=p[i]<0?-(int64_t)p[i]:p[i];
    raw_window=raw_total<50000?raw_total:50000; raw_start=0; raw_result_shown=false; result_index=0;
    os_view_push(&TOOL_VIEW);
}
static void workbench_tick(lv_timer_t* t) {
    (void)t;
    if(lib_root && library_wide!=wide()) { library_wide=wide(); library_build(); }
    if(tool_root && tool_wide!=wide()) { tool_wide=wide(); tool_build(); }
    if(!tool_root) return;
    if(tool_kind==TOOL_WIZARD) wizard_poll();
    else if(job) {
        if(atomic_load_explicit(&job->done,memory_order_acquire)) {
            if(!raw_result_shown) { raw_result_shown=true; tool_wake_set(false); tool_build(); }
        } else if(tool_bar) lv_bar_set_value(tool_bar,atomic_load(&job->progress)*100/job->count,LV_ANIM_OFF);
    }
}
void subghz_workbench_cleanup(void) {
    if(workbench_timer) { lv_timer_delete(workbench_timer); workbench_timer=NULL; }
    tool_wake_set(false); job_cancel(); pending_free(); free(library); library=NULL; library_ready=false;
    filter[0]=0; selected_remote=0;
}
