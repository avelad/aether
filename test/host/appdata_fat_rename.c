/* rename() as FatFs does it: f_rename returns FR_EXIST when the destination
 * exists (esp-idf components/fatfs/src/ff.c). test_appdata.c builds
 * appload_data.c twice, once with this in place of rename(), so the atomic
 * write is proven on the card's semantics and on POSIX's. */
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

int fat_rename(const char *from, const char *to)
{
    struct stat st;
    if (stat(to, &st) == 0) {
        errno = EEXIST;
        return -1;
    }
    return rename(from, to);
}
