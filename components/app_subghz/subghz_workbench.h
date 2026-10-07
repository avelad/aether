#pragma once
#include "board.h"
typedef struct {
    bool (*load)(const char*,board_subghz_signal_t*,int32_t*,size_t,size_t*);
    bool (*save)(const board_subghz_signal_t*,const int32_t*,size_t,char*,size_t);
    void (*send)(const board_subghz_signal_t*,const int32_t*,size_t);
    void (*pause)(void);
} subghz_workbench_port_t;
void subghz_workbench_init(const subghz_workbench_port_t* port);
void subghz_workbench_library_open(void);
void subghz_workbench_raw_open(const board_subghz_signal_t* signal,
                              const int32_t* pulses,size_t count,const char* name);
void subghz_workbench_save(const board_subghz_signal_t* signal,
                          const int32_t* pulses,size_t count,const char* existing_file);
void subghz_workbench_cleanup(void);
