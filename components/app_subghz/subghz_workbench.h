#pragma once
#include "board.h"
#include "lvgl.h"
typedef struct {
    bool (*load)(const char*,board_subghz_signal_t*,int32_t*,size_t,size_t*);
    bool (*save)(const board_subghz_signal_t*,const int32_t*,size_t,char*,size_t);
    bool (*send)(const board_subghz_signal_t*,const int32_t*,size_t);
    void (*pause)(void);
    void (*chrome)(lv_obj_t*,int section);
    void (*saved)(void);
} subghz_workbench_port_t;
void subghz_workbench_init(const subghz_workbench_port_t* port);
void subghz_workbench_library_open(void);
void subghz_workbench_library_mount(lv_obj_t* root);
void subghz_workbench_library_unmount(void);
bool subghz_workbench_library_back(void);
void subghz_workbench_detect(uint32_t remote_id);
void subghz_workbench_result_info(lv_obj_t* parent,const board_subghz_signal_t* signal);
void subghz_workbench_save_choices(lv_obj_t* parent,const board_subghz_signal_t* signal,
                                  const int32_t* pulses,size_t count);
void subghz_workbench_raw_open(const board_subghz_signal_t* signal,
                              const int32_t* pulses,size_t count,const char* name);
void subghz_workbench_save(const board_subghz_signal_t* signal,
                          const int32_t* pulses,size_t count,const char* existing_file);
void subghz_workbench_cleanup(void);
