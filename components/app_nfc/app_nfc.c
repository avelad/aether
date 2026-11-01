/* NFC: adaptive card library and foreground read/write/emulation workflows. */
#include "app_nfc.h"
#include "nfc_file.h"
#include "flipper_nfc_file.h"
#include "nfc_name.h"
#include "nfc_ui.h"
#include "aether_icons.h"
#include "board.h"
#include "os_ctrl.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_power.h"
#include "esp_attr.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define NFC_DIR "/sdcard/nfc"
#include "app_nfc_i18n_T.inc"
static const char *T(int id) {
    const char *s=T_STR[os_i18n_lang()][id]; return s?s:T_STR[OS_LANG_EN][id];
}
typedef enum { READ, SAVED, FILE_VIEW, MEMORY, TECH, CLASSIC, RESULT, WRITE, EMULATE, NAME, DELETE_CARD } page_t;
typedef enum { OP_NONE, OP_CLASSIC, OP_WRITE, OP_EMULATE, OP_TYPE4 } operation_t;
static lv_obj_t *s_root, *s_left, *s_right, *s_status, *s_progress, *s_name_field, *s_error;
static lv_timer_t *s_timer;
static page_t s_page, s_return, s_op_return;
static operation_t s_operation;
static bool s_wide, s_relayout, s_field, s_wake, s_have_tag, s_saved, s_renaming, s_stopped;
static board_nfc_tag_t s_tag;
EXT_RAM_BSS_ATTR static uint8_t s_dump[NFC_DUMP_MAX];
EXT_RAM_BSS_ATTR static uint8_t s_keys[512*6];
static size_t s_dump_len, s_mem_offset;
static char s_filename[64], s_alias[NFC_NAME_CAP], s_draft[NFC_NAME_CAP];
static uint8_t s_sectors;
static uint64_t s_key_a, s_key_b;
static uint32_t s_last_op;
static const char *s_op_text;
static int s_op_percent;
static uint32_t s_op_color;
static bool s_op_done,s_start_pending,s_recovery,s_report_external;
static uint16_t s_dictionary_count,s_report_recovered;
static uint32_t s_start_at;
static unsigned s_content_pages;
static void render(void);
static void go(page_t page);
static void stop_all(void);
static void activity(void);
static void open_name(bool rename);

static bool wide(void) { return lv_display_get_horizontal_resolution(NULL)>lv_display_get_vertical_resolution(NULL); }
static void wake(bool on) {
    if(on==s_wake) return;
    s_wake=on; if(on) os_power_wake_lock(); else os_power_wake_unlock();
}
static void uid_text(const board_nfc_tag_t *tag,char *out,size_t cap,bool separators) {
    size_t n=0; out[0]=0;
    for(unsigned i=0;i<tag->uid_len && i<sizeof tag->uid && n+4<cap;i++)
        n+=(size_t)snprintf(out+n,cap-n,i&&separators?":%02X":"%02X",tag->uid[i]);
}
static void imported_name(const char *filename,const board_nfc_tag_t *tag,char *out,size_t cap) {
    size_t n=strlen(filename);char uid[32];uid_text(tag,uid,sizeof uid,false);
    if(n<4 || n-4>=cap)return;
    memcpy(out,filename,n-4);out[n-4]=0;
    if(!strcasecmp(out,uid))out[0]=0;
}
static const char *type_name(board_nfc_type_t type) {
    switch(type) {
    case BOARD_NFC_T_CLASSIC:return T(T_T_CLASSIC);
    case BOARD_NFC_T_ULTRALIGHT:return T(T_T_ULTRALIGHT);
    case BOARD_NFC_T_DESFIRE:return T(T_T_DESFIRE);
    case BOARD_NFC_T_TYPE4:return T(T_T_TYPE4);
    case BOARD_NFC_T_ISO15693:return T(T_T_ISO15693);
    case BOARD_NFC_T_ST25TB:return T(T_T_ST25TB);
    default:return T(T_T_UNKNOWN);
    }
}
static const char *kind_name(board_nfc_kind_t k) {
    switch(k) {
    case BOARD_NFC_A:return "NFC-A"; case BOARD_NFC_B:return "NFC-B";
    case BOARD_NFC_F:return "NFC-F"; case BOARD_NFC_V:return "NFC-V";
    case BOARD_NFC_ST25TB:return "ST25TB"; default:return "—";
    }
}
static void card_path(char *out,size_t cap) { snprintf(out,cap,NFC_DIR"/%s",s_filename); }
static void identify_file(void) {
    char uid[32]; uid_text(&s_tag,uid,sizeof uid,false);
    snprintf(s_filename,sizeof s_filename,"%s.nfc",uid);
    char path[128];card_path(path,sizeof path);
    s_alias[0]=0; nfc_name_load(path,s_alias,sizeof s_alias);
}
static const char *card_title(void) { return s_alias[0]?s_alias:type_name(s_tag.type); }
static void stop_activity(void) { stop_all(); s_stopped=true; go(SAVED); }
static void activity(void) {
    const char *status=NULL;
    if(s_operation==OP_CLASSIC || s_operation==OP_TYPE4) status=T(T_READING);
    if(s_operation==OP_WRITE && !s_op_done) status=T(T_WRITE);
    if(s_operation==OP_EMULATE && !s_op_done) status=T(T_EMU_EMIT);
    if(s_field) status=T(T_READER_ACTIVE);
    if(!status) {os_ctrl_set_activity(NULL);return;}
    os_ctrl_activity_t a={.icon=AETHER_SYM_NFC,.name=T(T_NAME),.status=status,
        .stop_label=T(T_STOP),.stop=stop_activity};
    /* Interrupting a write can leave a partial card; its own screen owns Cancel. */
    if(s_operation==OP_WRITE) a.stop=NULL;
    os_ctrl_set_activity(&a);
}
static void stop_all(void) {
    if(s_field || s_operation!=OP_NONE) board_nfc_stop();
    s_field=false;s_start_pending=false; s_operation=OP_NONE; activity();
}
static void read_start(void) {
    if(!s_field && !s_stopped) {s_field=board_nfc_read_start();activity();}
}
static lv_obj_t *text(lv_obj_t *p,const char *s) {return nf_text(p,s,&aether_font_26,NF_TEXT);}
static lv_obj_t *small(lv_obj_t *p,const char *s) {return nf_text(p,s,&aether_font_20,NF_MUTED);}
static void heading(lv_obj_t *p,const char *s) {nf_text(p,s,&aether_font_32,NF_TEXT);}
static lv_obj_t *row(lv_obj_t *p) {return nf_box(p,true,false);}
static void button(lv_obj_t *p,int id,lv_event_cb_t cb,uint32_t color) {nf_button(p,T(id),cb,color,NULL);}
static void go_cb(lv_event_t *e) {go((page_t)(uintptr_t)lv_event_get_user_data(e));}
static void pair(lv_obj_t *p,int a,lv_event_cb_t acb,int b,lv_event_cb_t bcb) {
    lv_obj_t *r=row(p); nf_grow(nf_button(r,T(a),acb,NF_INSET,NULL));
    nf_grow(nf_button(r,T(b),bcb,NF_INSET,NULL));
}
static void info(lv_obj_t *p) {
    lv_obj_t *c=nf_box(p,false,true);
    small(c,T(s_saved?T_SAVED_CARD:T_FOUND));
    heading(c,card_title());
    char line[128],uid[40];uid_text(&s_tag,uid,sizeof uid,true);
    if(s_alias[0])snprintf(line,sizeof line,"%s · %s",type_name(s_tag.type),kind_name(s_tag.kind));
    else snprintf(line,sizeof line,"%s",kind_name(s_tag.kind));
    small(c,line); small(c,T(T_UID));text(c,uid);
    if(s_dump_len && (!flipper_nfc_file_structured(&s_tag) || s_tag.files)) {
        unsigned bytes=flipper_nfc_file_structured(&s_tag)?s_tag.content_bytes:s_dump_len;
        snprintf(line,sizeof line,T(T_BYTES),(int)bytes);small(c,line);
    }
}
static void return_cb(lv_event_t *e) {
    (void)e; stop_all();
    if(s_op_return==READ) s_stopped=false;
    go(s_op_return);
}
static void save_cb(lv_event_t *e) {(void)e;open_name(false);}
static void rename_cb(lv_event_t *e) {(void)e;open_name(true);}
static void read_tab(lv_event_t *e) {
    (void)e;stop_all();s_saved=false;s_stopped=false;go(READ);
}
static void saved_tab(lv_event_t *e) {(void)e;stop_all();go(SAVED);}
static void another_cb(lv_event_t *e) {
    (void)e;stop_all();s_have_tag=false;s_saved=false;s_stopped=false;go(READ);
}
static void memory_cb(lv_event_t *e) {(void)e;s_return=s_page;s_mem_offset=0;go(MEMORY);}
static void details_cb(lv_event_t *e) {(void)e;s_return=s_page;go(TECH);}
static void detail_back(lv_event_t *e) {(void)e;go(s_return);}
static void operation_start(operation_t op) {
    s_op_return=s_page;stop_all();s_op_done=false;s_op_percent=0;s_op_color=NF_MUTED;
    s_op_text=T(op==OP_WRITE?T_WRITE_HOLD:op==OP_EMULATE?T_EMU_HINT:T_MFC_HINT);
    s_operation=op;s_start_pending=true;s_start_at=lv_tick_get();activity();
    go(op==OP_WRITE?WRITE:op==OP_EMULATE?EMULATE:CLASSIC);
}
static void write_cb(lv_event_t *e) {(void)e;operation_start(OP_WRITE);}
static void emulate_cb(lv_event_t *e) {(void)e;operation_start(OP_EMULATE);}
static int nib(char c) {
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
static uint16_t dictionary(void) {
    FILE *f=fopen(NFC_DIR"/keys.txt","r");if(!f)return 0;
    char line[128];uint16_t n=0;
    while(n<512 && fgets(line,sizeof line,f)) {
        if(strlen(line)<12)continue;
        bool ok=true;uint8_t key[6];
        for(unsigned i=0;i<6;i++) {int hi=nib(line[i*2]),lo=nib(line[i*2+1]);if(hi<0||lo<0){ok=false;break;}key[i]=(uint8_t)((hi<<4)|lo);}
        if(ok)memcpy(s_keys+(size_t)n++*6,key,6);
    }
    fclose(f);return n;
}
static bool recoverable(void) {
    unsigned sectors=nfc_classic_sectors(s_tag.blocks);
    uint64_t mask=sectors?(UINT64_C(1)<<sectors)-1:0;
    return s_tag.type==BOARD_NFC_T_CLASSIC && (!sectors ||
        (s_tag.key_a_mask&mask)!=mask || (s_tag.key_b_mask&mask)!=mask);
}
static void classic_cb(lv_event_t *e) {
    (void)e;s_recovery=false;s_dictionary_count=dictionary();operation_start(OP_CLASSIC);
}
static void recover_cb(lv_event_t *e) {
    (void)e;s_recovery=true;s_dictionary_count=dictionary();operation_start(OP_CLASSIC);
}
static void public_cb(lv_event_t *e) {(void)e;s_recovery=false;operation_start(OP_TYPE4);}
static bool data_card(void) {return s_tag.type==BOARD_NFC_T_CLASSIC || flipper_nfc_file_structured(&s_tag);}
static void data_actions(lv_obj_t *p) {
    if(s_tag.type==BOARD_NFC_T_CLASSIC)nf_grow(nf_button(p,T(T_READ_DATA),classic_cb,NF_ACCENT,NULL));
    else nf_grow(nf_button(p,T(T_READ_PUBLIC),public_cb,NF_ACCENT,NULL));
    if(recoverable())nf_grow(nf_button(p,T(T_RECOVER_KEYS),recover_cb,NF_INSET,NULL));
}
static void action_area(lv_obj_t *p,bool saved) {
    if(s_wide && !saved) {
        heading(p,T(data_card()?T_READ_MEMORY:T_MEMORY));
        lv_obj_t *first=row(p);
        if(data_card())data_actions(first);
        else if(s_dump_len) nf_grow(nf_button(first,T(T_VIEW_MEMORY),memory_cb,NF_INSET,NULL));
        nf_grow(nf_button(first,T(T_DETAILS),details_cb,NF_INSET,NULL));
        lv_obj_t *actions=nf_box(p,false,false);lv_obj_set_flex_grow(actions,1);
        lv_obj_set_flex_align(actions,LV_FLEX_ALIGN_END,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_START);
        lv_obj_t *last=row(actions);
        nf_grow(nf_button(last,T(T_SAVE),save_cb,NF_INSET,NULL));
        if(nfc_card_writable(&s_tag,s_dump_len))nf_grow(nf_button(last,T(T_WRITE),write_cb,NF_INSET,NULL));
        if(s_tag.kind==BOARD_NFC_A)nf_grow(nf_button(last,T(T_EMULATE),emulate_cb,NF_INSET,NULL));
        return;
    }

    if(!saved && data_card()) {
        heading(p,T(T_READ_MEMORY));data_actions(row(p));
    } else if(s_dump_len) {
        if(!s_wide)heading(p,T(T_MEMORY));
        lv_obj_t *r=row(p);nf_grow(nf_button(r,T(T_VIEW_MEMORY),memory_cb,NF_INSET,NULL));
        if(recoverable())nf_grow(nf_button(r,T(T_RECOVER_KEYS),recover_cb,NF_INSET,NULL));
    }
    lv_obj_t *actions=nf_box(p,false,false);
    lv_obj_set_flex_grow(actions,1);
    lv_obj_set_flex_align(actions,LV_FLEX_ALIGN_END,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_START);
    if(!saved) pair(actions,s_saved?T_SAVED_OK:T_SAVE,save_cb,T_DETAILS,details_cb);
    else pair(actions,T_RENAME,rename_cb,T_DELETE,go_cb);
    /* Delete needs a destination; keep the action's explicit callback data. */
    if(saved) {
        lv_obj_t *r=lv_obj_get_child(actions,-1);
        lv_obj_t *del=lv_obj_get_child(r,1);
        lv_obj_remove_event_cb(del,go_cb);
        lv_obj_add_event_cb(del,go_cb,LV_EVENT_CLICKED,(void *)(uintptr_t)DELETE_CARD);
    }
    lv_obj_t *r=row(actions);
    if(nfc_card_writable(&s_tag,s_dump_len))nf_grow(nf_button(r,T(T_WRITE),write_cb,NF_INSET,NULL));
    if(s_tag.kind==BOARD_NFC_A)nf_grow(nf_button(r,T(T_EMULATE),emulate_cb,NF_INSET,NULL));
    if(!lv_obj_get_child_count(r))lv_obj_delete(r);
}
static void render_read(void) {
    if(!s_have_tag) {
        lv_obj_t *c=nf_box(s_left,false,false);lv_obj_set_height(c,LV_PCT(100));
        lv_obj_set_flex_align(c,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_START);
        nf_text(c,AETHER_SYM_NFC,&aether_icons_40,NF_LILAC);
        heading(c,T(T_HINT_TAP));small(c,T(T_LOOKING));
        heading(s_right,T(T_AUTO_READ));small(s_right,T(T_AUTO_HINT));
        return;
    }
    info(s_left);action_area(s_right,false);
}
static bool load(const char *name) {
    char path[128];snprintf(path,sizeof path,NFC_DIR"/%s",name);
    if(!nfc_file_load(path,&s_tag,s_dump,sizeof s_dump,&s_dump_len))return false;
    snprintf(s_filename,sizeof s_filename,"%s",name);
    s_alias[0]=0;if(!nfc_name_load(path,s_alias,sizeof s_alias))imported_name(name,&s_tag,s_alias,sizeof s_alias);
    s_saved=s_have_tag=true;return true;
}
static void select_card(lv_event_t *e) {
    const char *name=lv_event_get_user_data(e);stop_all();
    if(load(name))go(s_wide?SAVED:FILE_VIEW);
}
static int compare_names(const void *a,const void *b) { return strcmp(a,b); }
static void render_saved(void) {
    heading(s_left,T(T_SAVED));
    lv_obj_t *list=nf_scroll(s_left);
    EXT_RAM_BSS_ATTR static char names[64][64];
    int count=0;DIR *d=opendir(NFC_DIR);struct dirent *de;
    while(d && (de=readdir(d)) && count<64) {
        size_t n=strlen(de->d_name);if(n>=sizeof names[0])continue;
        char candidate[64];memcpy(candidate,de->d_name,n+1);
        if(n>8 && !strcmp(candidate+n-8,".nfc.bak")) {
            candidate[n-4]=0;n-=4;char original[128];snprintf(original,sizeof original,NFC_DIR"/%s",candidate);
            struct stat st;if(!stat(original,&st))continue;
        }
        if(n<5 || strcmp(candidate+n-4,".nfc"))continue;
        bool duplicate=false;for(int i=0;i<count;i++)if(!strcmp(candidate,names[i]))duplicate=true;
        if(duplicate)continue;
        char path[128];snprintf(path,sizeof path,NFC_DIR"/%s",candidate);
        board_nfc_tag_t tag;size_t len;
        if(!nfc_file_load(path,&tag,NULL,NFC_DUMP_MAX,&len))continue;
        strcpy(names[count++],candidate);
    }
    if(d)closedir(d);
    /* Filename order is deterministic across FAT and the host filesystem. */
    qsort(names,(size_t)count,sizeof names[0],compare_names);
    for(int i=0;i<count;i++) {
        char path[128],alias[NFC_NAME_CAP],uid[40],meta[160];board_nfc_tag_t tag;size_t len;
        snprintf(path,sizeof path,NFC_DIR"/%.63s",names[i]);
        if(!nfc_file_load(path,&tag,NULL,NFC_DUMP_MAX,&len))continue;
        alias[0]=0;if(!nfc_name_load(path,alias,sizeof alias))imported_name(names[i],&tag,alias,sizeof alias);uid_text(&tag,uid,sizeof uid,true);
        lv_obj_t *b=nf_button(list,"",select_card,NF_CARD,names[i]);
        lv_obj_clean(b);lv_obj_set_height(b,112);lv_obj_set_flex_flow(b,LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(b,16,0);lv_obj_set_style_pad_row(b,8,0);
        lv_obj_t *nm=text(b,alias[0]?alias:type_name(tag.type));lv_label_set_long_mode(nm,LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(nm,lv_font_get_line_height(&aether_font_26));
        snprintf(meta,sizeof meta,"%s · %s",type_name(tag.type),uid);
        lv_obj_t *sub=small(b,meta);lv_label_set_long_mode(sub,LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(sub,lv_font_get_line_height(&aether_font_20));
    }
    if(!count) {heading(list,T(T_EMPTY));small(list,T(T_EMPTY_HINT));}
    if(s_wide && s_have_tag && s_saved) {
        lv_obj_t *nm=nf_text(s_right,card_title(),&aether_font_32,NF_TEXT);
        lv_label_set_long_mode(nm,LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(nm,lv_font_get_line_height(&aether_font_32));
        char uid[40];uid_text(&s_tag,uid,sizeof uid,true);small(s_right,uid);
        lv_obj_t *r=row(s_right);
        nf_grow(nf_button(r,T(T_OPEN_CARD),go_cb,NF_ACCENT,(void *)(uintptr_t)FILE_VIEW));
        nf_grow(nf_button(r,T(T_RENAME),rename_cb,NF_INSET,NULL));
        r=row(s_right);
        if(nfc_card_writable(&s_tag,s_dump_len))nf_grow(nf_button(r,T(T_WRITE),write_cb,NF_INSET,NULL));
        if(s_tag.kind==BOARD_NFC_A)nf_grow(nf_button(r,T(T_EMULATE),emulate_cb,NF_INSET,NULL));
        if(!lv_obj_get_child_count(r))lv_obj_delete(r);
    }
    else {small(s_right,T(T_PICK));button(s_right,T_READ,read_tab,NF_ACCENT);}
}
static void prev_memory(lv_event_t *e) {(void)e;size_t step=flipper_nfc_file_structured(&s_tag)?1:64;if(s_mem_offset>=step)s_mem_offset-=step;render();}
static void next_memory(lv_event_t *e) {(void)e;if(flipper_nfc_file_structured(&s_tag)){if(s_mem_offset+1<s_content_pages)s_mem_offset++;}else if(s_mem_offset+64<s_dump_len)s_mem_offset+=64;render();}
static void render_memory(void) {
    bool structured=flipper_nfc_file_structured(&s_tag);
    heading(s_left,T(structured?T_CONTENT:T_MEMORY));
    lv_obj_t *scroll=nf_scroll(s_left);char hex[640];size_t o=0;
    if(structured) {
        flipper_nfc_content_t entry;
        if(flipper_nfc_file_content(s_dump,s_dump_len,(unsigned)s_mem_offset,&entry,&s_content_pages)) {
            char line[128];
            if(entry.ndef)heading(scroll,T(T_NDEF));
            else {char aid[8];snprintf(aid,sizeof aid,"%02X%02X%02X",entry.application[0],entry.application[1],entry.application[2]);snprintf(line,sizeof line,T(T_ENTRY),aid,(unsigned)entry.file);text(scroll,line);}
            snprintf(line,sizeof line,T(T_DATA_COUNT),(unsigned)entry.captured,(unsigned)entry.declared);small(scroll,line);
            if(!entry.readable)small(scroll,T(T_PROTECTED));
            for(size_t i=0;i<entry.length;i+=8) {
                o+=(size_t)snprintf(hex+o,sizeof hex-o,"%04X  ",(unsigned)(entry.offset+i));
                for(size_t j=i;j<i+8 && j<entry.length;j++)o+=(size_t)snprintf(hex+o,sizeof hex-o,"%02X ",entry.data[j]);
                o+=(size_t)snprintf(hex+o,sizeof hex-o,"\n");
            }
        }else small(scroll,T(T_NO_PUBLIC_FILES));
    }else {
        size_t end=s_mem_offset+64;if(end>s_dump_len)end=s_dump_len;
        for(size_t i=s_mem_offset;i<end;i+=8) {
            o+=(size_t)snprintf(hex+o,sizeof hex-o,"%04X  ",(unsigned)i);
            for(size_t j=i;j<i+8&&j<end;j++) {
                if(s_tag.type==BOARD_NFC_T_CLASSIC && !nfc_classic_valid(s_tag.valid_blocks,(unsigned)(j/16)))o+=(size_t)snprintf(hex+o,sizeof hex-o,"-- ");
                else o+=(size_t)snprintf(hex+o,sizeof hex-o,"%02X ",s_dump[j]);
            }
            o+=(size_t)snprintf(hex+o,sizeof hex-o,"\n");
        }
    }
    if(o)text(scroll,hex);
    /* Keep pagination and Done visible while the card summary scrolls. */
    info(s_wide?nf_scroll(s_right):s_right);
    lv_obj_t *actions=nf_box(s_right,false,false);
    lv_obj_set_flex_align(actions,LV_FLEX_ALIGN_END,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_START);
    pair(actions,T_PREVIOUS,prev_memory,T_NEXT,next_memory);
    button(actions,T_DONE,detail_back,NF_INSET);
}
static void render_tech(void) {
    info(s_left);lv_obj_t *c=nf_box(s_right,false,true);char line[80];
    heading(c,T(T_DETAILS));
    if(s_tag.kind==BOARD_NFC_A) {snprintf(line,sizeof line,"%s: %04X / %02X",T(T_ATQA),s_tag.atqa,s_tag.sak);text(c,line);}
    snprintf(line,sizeof line,"%s: %s",T(T_TECH),kind_name(s_tag.kind));text(c,line);
    if(recoverable())button(s_right,T_RECOVER_KEYS,recover_cb,NF_ACCENT);
    button(s_right,T_DONE,detail_back,NF_INSET);
}
static void op_screen(int title_id) {
    info(s_left);if(s_recovery && s_page==CLASSIC)small(s_left,T(T_RECOVERY_HINT));heading(s_right,T(s_recovery && s_page==CLASSIC?T_RECOVER_KEYS:title_id));
    s_status=nf_text(s_right,s_op_text?s_op_text:"",&aether_font_26,s_op_color);
    if(s_page!=EMULATE) {
        s_progress=lv_bar_create(s_right);lv_obj_set_size(s_progress,LV_PCT(100),12);
        lv_bar_set_range(s_progress,0,100);lv_bar_set_value(s_progress,s_op_percent,LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_progress,lv_color_hex(NF_EDGE),LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_progress,lv_color_hex(NF_ACCENT),LV_PART_INDICATOR);
        lv_obj_set_style_border_width(s_progress,0,LV_PART_MAIN);
    }
    lv_obj_t *actions=nf_box(s_right,false,false);lv_obj_set_flex_grow(actions,1);
    lv_obj_set_flex_align(actions,LV_FLEX_ALIGN_END,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_START);
    button(actions,s_page==EMULATE||s_page==CLASSIC?T_STOP:T_DONE,return_cb,NF_INSET);
}
static void render_result(void) {
    if(flipper_nfc_file_structured(&s_tag)) {
        lv_obj_set_clickable(s_left,true);lv_obj_set_scrollable(s_left,true);lv_obj_set_scroll_dir(s_left,LV_DIR_VER);
        lv_obj_t *c=nf_box(s_left,false,true);lv_obj_set_style_pad_row(c,8,0);
        char summary[96],uid[40];heading(c,card_title());
        if(s_alias[0])small(c,type_name(s_tag.type));
        uid_text(&s_tag,uid,sizeof uid,true);text(c,uid);
        snprintf(summary,sizeof summary,T(T_APPLICATIONS),s_tag.applications,s_tag.files);text(c,summary);
        snprintf(summary,sizeof summary,T(T_FILES_READ),s_tag.files_read,s_tag.files);small(c,summary);
        if(s_tag.protected_content)small(c,T(T_PROTECTED));
        heading(s_right,T(T_CONTENT));pair(s_right,T_VIEW_MEMORY,memory_cb,T_SAVE,save_cb);
        button(s_right,T_AGAIN,another_cb,NF_INSET);return;
    }

    char line[96];int opened=__builtin_popcountll(s_key_a|s_key_b);
    lv_obj_t *c=nf_box(s_left,false,true);
    snprintf(line,sizeof line,T(T_MFC_OPENED),opened,s_sectors);heading(c,line);
    /* Found keys do not prove that every block was read. */
    bool complete=s_tag.blocks>0 && s_dump_len==(size_t)s_tag.blocks*16;
    for(unsigned block=0;block<s_tag.blocks;block++)
        if(!nfc_classic_valid(s_tag.valid_blocks,block))complete=false;
    small(c,T(complete?T_COMPLETE:T_PARTIAL_READ));
    if(s_recovery) {
        snprintf(line,sizeof line,T(T_RECOVERY_FOUND),s_report_recovered);small(c,line);
        if(s_report_external)small(c,T(T_RECOVERY_EXTERNAL));
        if(!opened)small(c,T(T_RECOVERY_NEEDS_KEY));
    }
    lv_obj_t *scroll=nf_scroll(s_left);
    for(unsigned sector=0;sector<s_sectors;sector++) {
        snprintf(line,sizeof line,"%02u  %s",sector,T(((s_key_a|s_key_b)>>sector)&1?T_SECTOR_OPEN:T_SECTOR_CLOSED));
        small(scroll,line);
    }
    if(s_wide) {
        if(!opened)small(s_right,T(T_MFC_NONE));
        else {lv_obj_t *r=row(s_right);nf_grow(nf_button(r,T(T_VIEW_MEMORY),memory_cb,NF_INSET,NULL));nf_grow(nf_button(r,T(T_SAVE),save_cb,NF_ACCENT,NULL));}
        lv_obj_t *r=row(s_right);
        if(nfc_card_writable(&s_tag,s_dump_len))nf_grow(nf_button(r,T(T_WRITE),write_cb,NF_INSET,NULL));
        if(recoverable())nf_grow(nf_button(r,T(T_RECOVER_KEYS),recover_cb,NF_INSET,NULL));
        nf_grow(nf_button(r,T(T_AGAIN),another_cb,NF_INSET,NULL));
        return;
    }
    if(!opened)small(s_right,T(T_MFC_NONE));
    else pair(s_right,T_VIEW_MEMORY,memory_cb,T_SAVE,save_cb);
    lv_obj_t *r=row(s_right);
    if(nfc_card_writable(&s_tag,s_dump_len))nf_grow(nf_button(r,T(T_WRITE),write_cb,NF_INSET,NULL));
    if(recoverable())nf_grow(nf_button(r,T(T_RECOVER_KEYS),recover_cb,NF_INSET,NULL));
    if(!lv_obj_get_child_count(r))lv_obj_delete(r);
    button(s_right,T_AGAIN,another_cb,NF_INSET);
}
static void name_commit(lv_event_t *e) {
    (void)e;const char *value=lv_textarea_get_text(s_name_field);
    snprintf(s_draft,sizeof s_draft,"%s",value);
    os_input_hide();
    /* Trim ASCII padding without changing the user's capitalization. */
    size_t n=strlen(s_draft);while(n && s_draft[n-1]==' ')s_draft[--n]=0;
    size_t start=0;while(s_draft[start]==' ')start++;
    if(start)memmove(s_draft,s_draft+start,strlen(s_draft+start)+1);
    char path[128];card_path(path,sizeof path);mkdir(NFC_DIR,0777);
    bool ok=s_renaming || nfc_file_save(path,&s_tag,s_dump,s_dump_len);
    if(ok)ok=nfc_name_save(path,s_draft);
    if(!ok) {lv_label_set_text(s_error,T(T_SAVE_ERR));lv_obj_set_hidden(s_error,false);return;}
    snprintf(s_alias,sizeof s_alias,"%s",s_draft);s_saved=true;
    os_haptic_click();os_input_hide();go(s_renaming?s_return:SAVED);
}
static void name_cancel(lv_event_t *e) {(void)e;os_input_hide();go(s_return);}
static void open_name(bool rename) {
    s_return=s_page;s_renaming=rename;snprintf(s_draft,sizeof s_draft,"%s",s_alias);
    stop_all();go(NAME);
}
static void render_name(void) {
    lv_obj_set_style_pad_ver(s_root,16,0);
    heading(s_root,T(s_renaming?T_RENAME:T_SAVE_CARD));
    lv_obj_t *form=nf_box(s_root,s_wide,false);
    lv_obj_t *fields=nf_box(form,false,false);
    lv_obj_t *actions=nf_box(form,false,false);
    if(s_wide) {lv_obj_set_width(fields,LV_PCT(58));nf_grow(actions);}
    small(fields,T(T_CUSTOM_NAME));
    s_name_field=lv_textarea_create(fields);lv_textarea_set_one_line(s_name_field,true);
    lv_obj_set_size(s_name_field,LV_PCT(100),OS_ROW_MIN);
    lv_obj_set_style_text_font(s_name_field,&aether_font_26,0);
    lv_obj_set_style_bg_color(s_name_field,lv_color_hex(NF_CARD),0);
    lv_obj_set_style_text_color(s_name_field,lv_color_hex(NF_TEXT),0);
    lv_textarea_set_max_length(s_name_field,32);lv_textarea_set_text(s_name_field,s_draft);
    lv_textarea_set_placeholder_text(s_name_field,T(T_NAME_HINT));
    os_input_bind(s_name_field);os_input_set_autocap(s_name_field,true);
    s_error=nf_text(s_root,"",&aether_font_20,NF_WARN);lv_obj_set_hidden(s_error,true);
    if(!s_wide)small(actions,T(T_NAME_OPTIONAL));
    pair(actions,T_CANCEL,name_cancel,T_SAVE,name_commit);
}
static void delete_commit(lv_event_t *e) {
    (void)e;char path[128],backup[140];card_path(path,sizeof path);
    if(remove(path)) {lv_label_set_text(s_status,T(T_DELETE_ERR));return;}
    snprintf(backup,sizeof backup,"%s.bak",path);remove(backup);nfc_name_remove(path);
    s_have_tag=s_saved=false;s_alias[0]=0;go(SAVED);
}
static void delete_cancel(lv_event_t *e) {(void)e;go(FILE_VIEW);}
static void on_resize(lv_event_t *e) {(void)e;if(s_wide!=wide())s_relayout=true;}
static void render(void) {
    if(!s_root)return;
    bool editing=s_name_field && lv_obj_has_state(s_name_field,LV_STATE_FOCUSED);
    if(s_name_field) {snprintf(s_draft,sizeof s_draft,"%s",lv_textarea_get_text(s_name_field));os_input_hide();}
    s_status=s_progress=s_name_field=s_error=NULL;
    lv_obj_clean(s_root);s_wide=wide();s_relayout=false;
    lv_obj_set_style_bg_color(s_root,lv_color_hex(NF_BG),0);lv_obj_set_style_bg_opa(s_root,LV_OPA_COVER,0);
    lv_obj_set_style_pad_all(s_root,32,0);lv_obj_set_style_pad_row(s_root,16,0);
    lv_obj_set_style_text_font(s_root,&aether_font_26,0);lv_obj_set_style_text_color(s_root,lv_color_hex(NF_TEXT),0);
    lv_obj_set_flex_flow(s_root,LV_FLEX_FLOW_COLUMN);lv_obj_set_scrollable(s_root,false);
    if(s_page!=NAME && s_page!=DELETE_CARD) {
        lv_obj_t *nav=row(s_root);lv_obj_set_height(nav,s_wide?OS_TOUCH_FLOOR:OS_ROW_MIN);
        lv_obj_set_style_pad_column(nav,32,0);
        nf_grow(nf_button(nav,T(T_READ),read_tab,s_page==READ?NF_TINT:NF_INSET,NULL));
        nf_grow(nf_button(nav,T(T_SAVED),saved_tab,s_page==SAVED||s_saved?NF_TINT:NF_INSET,NULL));
        if(s_wide) {
            lv_obj_set_width(nav,LV_PCT(50));
            for(unsigned i=0;i<lv_obj_get_child_count(nav);i++)lv_obj_set_height(lv_obj_get_child(nav,i),OS_TOUCH_FLOOR);
        }
    }
    if(s_page==NAME){render_name();if(editing)os_input_focus(s_name_field);return;}
    lv_obj_t *body=nf_box(s_root,s_wide,false);lv_obj_set_height(body,0);lv_obj_set_flex_grow(body,1);
    lv_obj_set_style_pad_column(body,24,0);
    s_left=nf_box(body,false,false);s_right=nf_box(body,false,false);
    /* A short viewport or wrapped translation must never strand an action. */
    lv_obj_set_clickable(s_right,true);lv_obj_set_scrollable(s_right,true);
    lv_obj_set_scroll_dir(s_right,LV_DIR_VER);
    if(s_wide) {
        lv_obj_set_size(s_left,LV_PCT(48),LV_PCT(100));
        lv_obj_set_size(s_right,0,LV_PCT(100));nf_grow(s_right);
        if(s_page!=SAVED && s_page!=MEMORY && s_page!=RESULT) {
            lv_obj_set_clickable(s_left,true);lv_obj_set_scrollable(s_left,true);lv_obj_set_scroll_dir(s_left,LV_DIR_VER);
        }
    } else {
        lv_obj_set_height(s_left,LV_SIZE_CONTENT);
        lv_obj_set_height(s_right,0);lv_obj_set_flex_grow(s_right,1);
        if(s_page==SAVED||s_page==MEMORY||s_page==RESULT||(!s_have_tag&&s_page==READ)) {
            lv_obj_set_height(s_left,0);lv_obj_set_flex_grow(s_left,1);
            lv_obj_set_height(s_right,LV_SIZE_CONTENT);lv_obj_set_flex_grow(s_right,0);
        }
    }
    switch(s_page) {
    case READ:render_read();break;
    case SAVED:render_saved();break;
    case FILE_VIEW:info(s_left);action_area(s_right,true);break;
    case MEMORY:render_memory();break;
    case TECH:render_tech();break;
    case CLASSIC:op_screen(s_operation==OP_TYPE4?T_READ_PUBLIC:T_READING);break;
    case WRITE:op_screen(T_WRITE);break;
    case EMULATE:op_screen(T_EMU_EMIT);break;
    case RESULT:render_result();break;
    case NAME:render_name();break;
    case DELETE_CARD:info(s_left);heading(s_right,T(T_DELETE_CONFIRM));s_status=small(s_right,"");pair(s_right,T_CANCEL,delete_cancel,T_DELETE,delete_commit);break;
    }
}
static void go(page_t page) {
    s_page=page;
    bool reading=page==READ||page==RESULT||((page==MEMORY||page==TECH)&&!s_saved);
    wake(reading||page==NAME||page==CLASSIC||page==WRITE||page==EMULATE||s_field||s_operation!=OP_NONE);
    if(page==READ)read_start();
    render();
}
static void finish_classic(void) {
    board_nfc_mfc_progress_t progress=board_nfc_mfc_progress();
    s_report_recovered=progress.recovered;s_report_external=progress.external_required;s_saved=false;
    uint8_t ka[40*6],kb[40*6];
    s_sectors=board_nfc_mfc_result(s_dump,sizeof s_dump,ka,kb,&s_key_a,&s_key_b,s_tag.valid_blocks,&s_tag);
    identify_file();
    s_dump_len=(size_t)nfc_classic_blocks(s_sectors)*16;
    if(s_dump_len>sizeof s_dump)s_dump_len=sizeof s_dump;
    s_tag.blocks=nfc_classic_blocks(s_sectors);s_tag.block_size=16;
    s_tag.key_a_mask=s_key_a;s_tag.key_b_mask=s_key_b;
    for(unsigned sec=0;sec<s_sectors;sec++) {
        size_t offset=(nfc_classic_first(sec)+nfc_classic_sector_blocks(sec)-1)*16;
        if(offset+16>s_dump_len)break;
        if((s_key_a>>sec)&1)memcpy(s_dump+offset,ka+sec*6,6);
        if((s_key_b>>sec)&1)memcpy(s_dump+offset+10,kb+sec*6,6);
    }
    s_tag.writable=nfc_card_writable(&s_tag,s_dump_len);
    stop_all();os_haptic_click();go(RESULT);
}
static void tick(lv_timer_t *t) {
    (void)t;
    if(s_relayout){render();return;}
    if(s_page==READ) {
        read_start();board_nfc_tag_t tag;
        if(s_field && board_nfc_poll(&tag)) {
            s_tag=tag;s_have_tag=true;s_saved=false;s_dump_len=board_nfc_read_dump(s_dump,sizeof s_dump);
            identify_file();os_haptic_click();render();
        }
    }
    if(s_start_pending) {
        bool ok=false;
        if(s_operation==OP_CLASSIC)ok=s_recovery?board_nfc_mfc_recover_start(&s_tag,s_dump,s_dump_len,s_keys,s_dictionary_count):board_nfc_mfc_start(s_keys,s_dictionary_count);
        if(s_operation==OP_TYPE4)ok=board_nfc_type4_start();
        if(s_operation==OP_WRITE)ok=board_nfc_write_start(&s_tag,s_dump,s_dump_len);
        if(s_operation==OP_EMULATE)ok=board_nfc_emulate_start(&s_tag,s_dump,s_dump_len);
        if(ok)s_start_pending=false;
        else if(lv_tick_elaps(s_start_at)<2500)return;
        else {
            s_op_text=T(s_operation==OP_WRITE?T_WRITE_ERR:s_operation==OP_EMULATE?T_EMU_ERR:T_READ_ERR);
            s_op_done=true;s_op_color=NF_WARN;stop_all();
        }
    }
    if(lv_tick_elaps(s_last_op)<150)return;
    s_last_op=lv_tick_get();
    if(s_operation==OP_CLASSIC) {
        board_nfc_mfc_progress_t p=board_nfc_mfc_progress();
        if(p.state==BOARD_NFC_MFC_DONE){finish_classic();return;}
        if(p.state==BOARD_NFC_MFC_NOCARD||p.state==BOARD_NFC_MFC_ERROR||p.state==BOARD_NFC_MFC_UNSUPPORTED) {
            s_op_text=T(p.state==BOARD_NFC_MFC_UNSUPPORTED?T_MFC_UNSUPPORTED:T_READ_ERR);
            s_op_done=true;s_op_color=NF_WARN;stop_all();
        } else {
            static char progress[128];
            if(s_recovery && p.phase==2)snprintf(progress,sizeof progress,T(T_RECOVERY_COMPUTE),(int)p.key_index);
            else if(s_recovery && p.phase==1)snprintf(progress,sizeof progress,"%s",T(T_RECOVERY_COLLECT));
            else if(s_recovery && p.phase==3)snprintf(progress,sizeof progress,"%s",T(T_RECOVERY_VERIFY));
            else snprintf(progress,sizeof progress,T(T_MFC_SECTORS),p.cur_sector<p.sectors?p.cur_sector+1:p.sectors,p.sectors);
            s_op_text=progress;s_op_percent=p.phase==2?p.key_index:p.sectors?p.cur_sector*100/p.sectors:0;
        }
    } else if(s_operation==OP_TYPE4) {
        unsigned percent=0;board_nfc_data_state_t state=board_nfc_type4_status(&percent);s_op_percent=percent;
        if(state==BOARD_NFC_DATA_DONE) {
            if(board_nfc_type4_result(&s_tag,s_dump,sizeof s_dump,&s_dump_len)) {
                s_saved=false;s_have_tag=true;identify_file();stop_all();go(RESULT);return;
            }
            state=BOARD_NFC_DATA_ERROR;
        }
        if(state==BOARD_NFC_DATA_ERROR){s_op_done=true;s_op_text=T(T_READ_ERR);s_op_color=NF_WARN;stop_all();}
        else s_op_text=T(T_READING);
    } else if(s_operation==OP_WRITE) {
        int percent=0;board_nfc_wr_state_t st=board_nfc_write_status(&percent);
        s_op_percent=percent;
        switch(st) {
        case BOARD_NFC_WR_WAIT:s_op_text=T(T_WRITE_HOLD);break;
        case BOARD_NFC_WR_MISMATCH:s_op_text=T(T_WRITE_MISMATCH);s_op_color=NF_WARN;break;
        case BOARD_NFC_WR_WRITING: {static char progress[64];snprintf(progress,sizeof progress,T(T_WRITING),percent);s_op_text=progress;s_op_color=NF_MUTED;break;}
        case BOARD_NFC_WR_DONE:s_op_text=T(T_WRITE_DONE);s_op_percent=100;s_op_color=NF_GREEN;s_op_done=true;os_haptic_click();break;
        case BOARD_NFC_WR_LOCKED:s_op_text=T(T_WRITE_LOCKED);s_op_color=NF_WARN;s_op_done=true;break;
        case BOARD_NFC_WR_PARTIAL:s_op_text=T(T_WRITE_PARTIAL);s_op_color=NF_WARN;s_op_done=true;break;
        case BOARD_NFC_WR_ERROR:s_op_text=T(T_WRITE_ERR);s_op_color=NF_WARN;s_op_done=true;break;
        default:break;
        }
        if(s_op_done){stop_all();}
    } else if(s_operation==OP_EMULATE) {
        switch(board_nfc_emulate_status()) {
        case BOARD_NFC_EMU_WAIT:s_op_text=T(T_EMU_HINT);break;
        case BOARD_NFC_EMU_ACTIVE:s_op_text=T(T_EMU_ACTIVE);s_op_color=NF_GREEN;break;
        case BOARD_NFC_EMU_ERROR:s_op_text=T(T_EMU_ERR);s_op_color=NF_WARN;s_op_done=true;stop_all();break;
        default:break;
        }
    }
    if(s_status && s_op_text && (s_page==CLASSIC||s_page==WRITE||s_page==EMULATE)) {
        if(strcmp(lv_label_get_text(s_status),s_op_text))lv_label_set_text(s_status,s_op_text);
        lv_obj_set_style_text_color(s_status,lv_color_hex(s_op_color),0);
    }
    if(s_progress)lv_bar_set_value(s_progress,s_op_percent,LV_ANIM_OFF);
}
static bool on_back(void) {
    if(s_page==NAME){name_cancel(NULL);return true;}
    if(s_page==WRITE||s_page==EMULATE||s_page==CLASSIC){return_cb(NULL);return true;}
    if(s_page==MEMORY||s_page==TECH){detail_back(NULL);return true;}
    if(s_page==FILE_VIEW||s_page==DELETE_CARD){go(SAVED);return true;}
    if(s_page==RESULT){another_cb(NULL);return true;}
    return false;
}
static void on_create(lv_obj_t *root) {
    s_root=root;s_have_tag=s_saved=s_stopped=false;s_operation=OP_NONE;s_field=false;
    s_name_field=NULL;s_alias[0]=s_filename[0]=0;s_dump_len=0;
    lv_obj_add_event_cb(root,on_resize,LV_EVENT_SIZE_CHANGED,NULL);
    go(READ);s_timer=lv_timer_create(tick,50,NULL);
}
static void on_destroy(void) {
    if(s_timer){lv_timer_delete(s_timer);s_timer=NULL;}
    os_input_hide();stop_all();wake(false);s_root=s_name_field=s_status=s_progress=NULL;
}
static const char *name(void){return T(T_NAME);}
static const os_app_t NFC_APP={
    .id="nfc",.name=name,.icon=AETHER_SYM_NFC,.color=NF_ACCENT,.needs_sd=true,
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    .needs_keyboard=false,
#else
    .needs_keyboard=true,
#endif
    .on_create=on_create,.on_destroy=on_destroy,.on_back=on_back,
};
void app_nfc_register(void) {
#ifdef AETHER_SIM
    static os_app_t app;app=NFC_APP;
    if(board_info()->target==BOARD_TARGET_T_DISPLAY_P4_AIR)app.needs_keyboard=false;
    os_app_register(&app);
#else
    os_app_register(&NFC_APP);
#endif
}
