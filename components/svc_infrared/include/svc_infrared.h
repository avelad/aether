#pragma once
#include "infrared_engine.h"
#include "os_fetch.h"
#include "subghz_library.h"
#define IR_FILES_MAX        64
#define IR_FILE_BUTTONS_MAX 128
typedef enum {
    IR_IDLE,
    IR_LOADING,
    IR_LISTENING,
    IR_RECORDING,
    IR_CAPTURED,
    IR_SENDING,
    IR_UNIVERSAL,
    IR_MATCH,
    IR_FAILED
} ir_state_t;
typedef enum {
    IR_OPEN,
    IR_CLOSE,
    IR_RECEIVE,
    IR_STOP_RECEIVE,
    IR_CANCEL,
    IR_SEND_PENDING,
    IR_SEND_BUTTON,
    IR_FILE_OPEN,
    IR_FILE_SELECT,
    IR_FILE_SEND,
    IR_SAVE,
    IR_EDIT_REMOTE,
    IR_REMOVE_REMOTE,
    IR_EDIT_BUTTON,
    IR_REMOVE_BUTTON,
    IR_UNIVERSAL_START,
    IR_UNIVERSAL_PAUSE,
    IR_UNIVERSAL_FOUND,
    IR_UNIVERSAL_CONTINUE,
    IR_UNIVERSAL_STOP,
    IR_DECODE
} ir_command_t;
typedef struct {
    char name[128];
    size_t buttons;
} ir_file_info_t;
typedef struct {
    char name[IR_NAME_MAX];
    char protocol[16];
    bool raw;
} ir_button_info_t;
/* The universal libraries on the card, and their download. */
typedef enum { IR_LIB_IDLE, IR_LIB_DOWNLOADING, IR_LIB_FAILED } ir_lib_state_t;
#define IR_LIB_ALL ((1u << IR_UNIVERSAL_COUNT) - 1)
typedef struct {
    unsigned ready;        /* bit i: ir_universal_assets[i] is on the card */
    ir_lib_state_t state;
    os_fetch_err_t error;  /* why the last download stopped (FAILED) */
    unsigned current;      /* the asset downloading now */
    uint32_t done, total;  /* bytes of this download, over every missing file */
} ir_universals_t;
typedef struct {
    uint32_t generation, completed, selected_remote, sent;
    ir_command_t last_command;
    bool ready, ok, paused, name_error;
    ir_state_t state;
    sg_library_t library; /* Existing metadata engine, shared with Sub-GHz. */
    ir_file_info_t files[IR_FILES_MAX];
    size_t file_count;
    ir_button_info_t file_buttons[IR_FILE_BUTTONS_MAX];
    size_t file_button_count, file_selected;
    uint32_t frequency, address, command;
    char protocol[16], signal_name[IR_NAME_MAX];
    size_t pulses, universal_progress, universal_current, universal_total;
    int universal_device;
    char universal_key[24];
    ir_universals_t universals; /* filled by svc_ir_get() from the downloader */
} ir_model_t;
typedef struct {
    ir_command_t command;
    uint32_t id;
    size_t index;
    bool raw, favorite;
    int device;
    char name[SG_REMOTE_NAME], button[SG_BUTTON_NAME], key[24];
} ir_request_t;
bool svc_ir_start(void);
uint32_t svc_ir_submit(const ir_request_t *request);
bool svc_ir_get(ir_model_t *model);
size_t svc_ir_trace(uint32_t *timings, size_t capacity);
void svc_ir_close(void);
/* Downloads every universal library missing from the card, in its own task;
 * false if one is already running or the task cannot start. */
bool svc_ir_universals_download(void);
void svc_ir_universals_cancel(void);
