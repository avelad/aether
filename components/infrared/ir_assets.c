#include "infrared_engine.h"
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include "infrared_assets.inc"

bool ir_assets_install(const char *directory)
{
    if (mkdir(directory, 0777) && errno != EEXIST) {
        return false;
    }
    for (size_t i = 0; i < 4; i++) {
        char path[224];
        char temp[228];
        if (snprintf(path, sizeof(path), "%s/%s.ir", directory, IR_ASSETS[i].name) >= (int)sizeof(path)) {
            return false;
        }
        struct stat st;
        if (!stat(path, &st)) {
            continue; /* Preserve custom libraries. */
        }
        if (errno != ENOENT) {
            return false;
        }
        snprintf(temp, sizeof(temp), "%s.tmp", path);
        FILE *f = fopen(temp, "wb");
        if (!f) {
            return false;
        }
        bool ok = fwrite(IR_ASSETS[i].data, 1, IR_ASSETS[i].size, f) == IR_ASSETS[i].size;
        if (fclose(f)) {
            ok = false;
        }
        if (ok) {
            ok = rename(temp, path) == 0;
        }
        if (!ok) {
            remove(temp);
            return false;
        }
    }
    return true;
}
