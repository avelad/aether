#include "subghz_library.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
/* FAT refuses replacement of an existing destination. The second host build
 * redirects only the component's rename calls to this filesystem contract. */
int sg_test_fat_rename(const char *from, const char *to)
{
    struct stat st;
    if (stat(to, &st) == 0) {
        errno = EEXIST;
        return -1;
    }
    return rename(from, to);
}
static sg_library_t l;
static void fixture(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f);
    fputs(text, f);
    fclose(f);
}
int main(void)
{
    char path[128];
    snprintf(path, sizeof(path), "/tmp/aether-library-%ld.tsv", (long)getpid());
    assert(sg_library_load(&l, path) && l.remote_count == 0);
    /* This reference index is authored independently of the writer. */
    fixture(path, "Aether SubGHz Library\t1\nM\t7\t1\tGaraje\nB\t7\tA\tCAME-A\nB\t7\tB\tCAME-B\n");
    assert(sg_library_load(&l, path) && l.remote_count == 1 && l.button_count == 2);
    assert(l.remotes[0].id == 7 && l.remotes[0].favorite);
    assert(!strcmp(l.buttons[1].file, "CAME-B") && sg_library_button_count(&l, 7) == 2);
    assert(!sg_library_add_button(&l, 7, "A", "different-file"));
    assert(!sg_library_add_button(&l, 7, "C", "../outside"));
    assert(!sg_library_add_remote(&l, " ") && !sg_library_add_remote(&l, "bad\tname"));
    assert(sg_library_rename(&l, 7, "Persiana salón"));
    assert(sg_library_rename_button(&l, 1, "Bajar"));
    assert(!sg_library_rename_button(&l, 0, "Bajar"));
    assert(sg_library_save(&l, path));
    FILE *f = fopen(path, "r");
    assert(f);
    char bytes[512] = {0};
    const size_t got = fread(bytes, 1, sizeof(bytes) - 1, f);
    assert(got > 0);
    fclose(f);
    assert(!strcmp(
        bytes, "Aether SubGHz Library\t1\nM\t7\t1\tPersiana salón\nB\t7\tA\tCAME-A\nB\t7\tBajar\tCAME-B\n"));
    /* Simulate a power cut while FAT has only the backup's complete index. */
    char backup[144];
    snprintf(backup, sizeof(backup), "%s.bak", path);
    assert(rename(path, backup) == 0);
    assert(sg_library_load(&l, path) && l.button_count == 2);
    assert(sg_library_save(&l, path));
    remove(backup);
    sg_library_remove_remote(&l, 7);
    assert(l.remote_count == 0 && l.button_count == 0);
    fixture(path, "Aether SubGHz Library\t2\n");
    assert(!sg_library_load(&l, path));
    fixture(path, "Aether SubGHz Library\t1\nM\t1\t0\tR\nB\t1\tA\t../bad\n");
    assert(!sg_library_load(&l, path) && l.remote_count == 0 && l.button_count == 0);
    fixture(path, "Aether SubGHz Library\t1\nM\t1\t0\tR\nM\t1\t0\tDuplicate\n");
    assert(!sg_library_load(&l, path));
    memset(&l, 0, sizeof(l));
    for (size_t i = 0; i < SG_REMOTES_MAX; i++) {
        assert(sg_library_add_remote(&l, "R"));
    }
    assert(!sg_library_add_remote(&l, "Overflow"));
    remove(path);
    puts("subghz_library: reference index, grouping, rename, recovery and invalid files passed");
}
