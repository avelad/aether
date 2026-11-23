#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef void *ppa_client_handle_t;
typedef enum {
    PPA_SRM_COLOR_MODE_RGB565,
    PPA_SRM_COLOR_MODE_ARGB8888
} ppa_srm_color_mode_t;
enum {
    PPA_OPERATION_SRM,
    PPA_ALPHA_NO_CHANGE,
    PPA_TRANS_MODE_BLOCKING
};
typedef struct {
    int oper_type, max_pending_trans_num;
} ppa_client_config_t;
typedef struct {
    const void *buffer;
    uint32_t pic_w, pic_h, block_w, block_h;
    ppa_srm_color_mode_t srm_cm;
} ppa_test_input_t;
typedef struct {
    void *buffer;
    size_t buffer_size;
    uint32_t pic_w, pic_h;
    ppa_srm_color_mode_t srm_cm;
} ppa_test_output_t;
typedef struct {
    ppa_test_input_t in;
    ppa_test_output_t out;
    float scale_x, scale_y;
    int alpha_update_mode, mode;
} ppa_srm_oper_config_t;
esp_err_t ppa_register_client(const ppa_client_config_t *, ppa_client_handle_t *);
esp_err_t ppa_do_scale_rotate_mirror(ppa_client_handle_t, const ppa_srm_oper_config_t *);
