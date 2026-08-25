#pragma once
/* Host stand-in for ESP-IDF's app descriptor.
 *
 * On the device this is filled by the build system from git describe, and
 * Settings > About prints it. The simulator has no image header to read, so it
 * reports what it honestly is: a host build. Saying "unknown" would be worse --
 * a screenshot of the About screen should be readable, and it should not claim
 * a version this binary does not have. */
#include <stdint.h>

typedef struct {
    uint32_t magic_word;
    uint32_t secure_version;
    uint32_t reserv1[2];
    char     version[32];
    char     project_name[32];
    char     time[16];
    char     date[16];
    char     idf_ver[32];
} esp_app_desc_t;

const esp_app_desc_t *esp_app_get_description(void);
