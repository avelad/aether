#define _DARWIN_C_SOURCE 1
#define _GNU_SOURCE      1
#include "file_ops.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef FILE_OPS_FAT_FSTAT
/* ESP-IDF 5.5.5 vfs_fat_fstat sets all timestamps to zero, unlike stat. */
int file_ops_test_fstat(int fd, struct stat *status)
{
    int result = fstat(fd, status);
    if (!result) {
        status->st_mtime = status->st_atime = status->st_ctime = 0;
    }
    return result;
}
#endif

static void path(char *out, const char *dir, const char *name)
{
    int n = snprintf(out, 512, "%s/%s", dir, name);
    assert(n > 0 && n < 512);
}
static void write_known(const char *p, const char *text)
{
    FILE *f = fopen(p, "wb");
    assert(f);
    assert(fwrite(text, 1, strlen(text), f) == strlen(text));
    assert(!fclose(f));
}
static void expect(const char *p, const char *text)
{
    char data[256];
    FILE *f = fopen(p, "rb");
    assert(f);
    size_t n = fread(data, 1, sizeof data, f);
    fclose(f);
    assert(n == strlen(text) && !memcmp(data, text, n));
}
static bool cancel_after_chunk(void *user)
{
    return *(bool *)user;
}
static void set_cancel(size_t bytes, void *user)
{
    if (bytes) {
        *(bool *)user = true;
    }
}
typedef struct {
    char source[512], destination[512];
    int result;
} move_t;
static void *move_thread(void *user)
{
    move_t *job = user;
    job->result = file_ops_move(job->source, job->destination);
    return NULL;
}
int main(void)
{
    const char *invalid[] = {"", ".", "..", "bad:name", "a/b", "a\\b", "a?", "a*", "a|", "a<", "a>", "a\"",
        "a.", "a ", "a\x7f", "a\n"};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++) {
        assert(!file_ops_valid_name(invalid[i]));
    }
    assert(file_ops_valid_name("Música de otoño.txt"));
    assert(file_ops_valid_name(".hidden"));
    assert(file_ops_card_path("/sdcard/a.txt"));
    assert(file_ops_card_path("/sdcard/A/B.txt"));
    assert(!file_ops_card_path("/sdcard"));
    assert(!file_ops_card_path("/sdcard/../store/x"));
    assert(!file_ops_card_path("/sdcard//x"));
    assert(!file_ops_card_path("/sdcard-other/x"));
    char long_name[256];
    memset(long_name, 'x', 255);
    long_name[255] = 0;
    assert(file_ops_valid_name(long_name));
    char joined[512];
    assert(!file_ops_join("/sdcard", long_name, joined, sizeof joined));
    assert(strlen(joined) == 263);
    char short_path[256];
    assert(file_ops_join("/sdcard", long_name, short_path, sizeof short_path) == ENAMETOOLONG &&
           short_path[0] == 0);
    char base[] = "/tmp/aether-file-ops-XXXXXX";
    assert(mkdtemp(base));
    char source[512], destination[512], nested[512], hidden[512], copied[512], other[512];
    path(source, base, "source");
    path(destination, base, "destination");
    assert(!mkdir(source, 0775));
    path(nested, source, "nested");
    assert(!mkdir(nested, 0775));
    path(hidden, nested, ".hidden");
    write_known(hidden, "known hidden bytes\n");
    path(other, source, "known.txt");
    write_known(other, "AETHER independent expected bytes\n");
    assert(!file_ops_copy(source, destination, NULL));
    path(copied, destination, "nested/.hidden");
    expect(copied, "known hidden bytes\n");
    path(copied, destination, "known.txt");
    expect(copied, "AETHER independent expected bytes\n");
    assert(file_ops_copy(source, destination, NULL) == EEXIST);
    expect(other, "AETHER independent expected bytes\n");
    assert(file_ops_move(source, destination) == EEXIST);
    expect(copied, "AETHER independent expected bytes\n");
    path(copied, source, "nested/inside");
    assert(file_ops_copy(source, copied, NULL) == EINVAL);
    assert(file_ops_move(source, copied) == EINVAL);
    path(copied, base, "large.bin");
    FILE *f = fopen(copied, "wb");
    assert(f);
    unsigned char bytes[256];
    for (int i = 0; i < 256; i++) {
        bytes[i] = (unsigned char)i;
    }
    for (int i = 0; i < 1024; i++) {
        assert(fwrite(bytes, 1, sizeof bytes, f) == sizeof bytes);
    }
    fclose(f);
    char cancelled[512];
    path(cancelled, base, "cancelled.bin");
    bool cancel = false;
    file_ops_context_t ctx = {.cancelled = cancel_after_chunk, .progress = set_cancel, .user = &cancel};
    assert(file_ops_copy(copied, cancelled, &ctx) == ECANCELED);
    assert(access(cancelled, F_OK) < 0);
    struct stat st;
    assert(!stat(copied, &st) && st.st_size == 262144);
    char link[512], outside[512];
    path(link, source, "link");
    path(outside, base, "outside.txt");
    write_known(outside, "must survive\n");
    assert(!symlink(outside, link));
    path(copied, base, "reject-link");
    assert(file_ops_copy(source, copied, NULL) == ENOTSUP);
    assert(access(copied, F_OK) < 0);
    expect(outside, "must survive\n");
    assert(!file_ops_delete(link, NULL));
    expect(outside, "must survive\n");
    move_t moves[2] = {0};
    pthread_t threads[2];
    for (int i = 0; i < 2; i++) {
        path(moves[i].source, base, i ? "move-b" : "move-a");
        write_known(moves[i].source, i ? "B" : "A");
        path(moves[i].destination, base, "exclusive");
        assert(!pthread_create(&threads[i], NULL, move_thread, &moves[i]));
    }
    for (int i = 0; i < 2; i++) {
        pthread_join(threads[i], NULL);
    }
    assert((moves[0].result == 0 && moves[1].result == EEXIST) ||
           (moves[1].result == 0 && moves[0].result == EEXIST));
    int winner = moves[0].result ? 1 : 0;
    expect(moves[winner].destination, winner ? "B" : "A");
    expect(moves[1 - winner].source, winner ? "A" : "B");
    assert(!file_ops_delete(base, NULL));
    assert(access(base, F_OK) < 0);
    assert(file_ops_delete("/sdcard", NULL) == EINVAL);
    puts(
        "file_ops: known bytes, exclusive destinations, hidden children, cancellation, symlinks and long "
        "paths passed");
    return 0;
}
