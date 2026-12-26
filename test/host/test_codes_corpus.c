/*
 * The QR reader against test/codes/corpus: symbols our encoder drew, degraded
 * by tools/gen-code-corpus.py the way a camera degrades them, each beside the
 * exact text it must decode to. The expected strings come from the generator,
 * not from this decoder.
 *
 * Both entry points are scored: codes_scan_rgb565 is what the Camera and the
 * Gallery call, codes_scan_gray what the Gallery's PNG path calls. The floors
 * below are ratchets -- raise them when the reader improves, never lower them
 * to make a change pass.
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codes.h"

#define CORPUS       "test/codes/corpus"
#define RGB565_FLOOR 165
#define GRAY_FLOOR   164

static uint8_t *load_pgm(const char *path, int *w, int *h)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    int maxv = 0;
    if (fscanf(f, "P5 %d %d %d", w, h, &maxv) != 3 || maxv != 255) {
        fclose(f);
        return NULL;
    }
    fgetc(f);
    uint8_t *px = malloc((size_t)*w * *h);
    if (px && fread(px, 1, (size_t)*w * *h, f) != (size_t)*w * *h) {
        free(px);
        px = NULL;
    }
    fclose(f);
    return px;
}

static char *load_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    static char buf[CODES_MAX_TEXT + 1];
    size_t n = fread(buf, 1, CODES_MAX_TEXT, f);
    fclose(f);
    buf[n] = 0;
    return buf;
}

static int cmp(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(int argc, char **argv)
{
    const bool verbose = argc > 1 && !strcmp(argv[1], "-v");
    DIR *d = opendir(CORPUS);
    if (!d) {
        printf("no corpus at %s\n", CORPUS);
        return 1;
    }
    char *names[512];
    int count = 0;
    for (struct dirent *e; (e = readdir(d)) && count < 512;) {
        const size_t l = strlen(e->d_name);
        if (l > 4 && !strcmp(e->d_name + l - 4, ".pgm")) {
            names[count++] = strdup(e->d_name);
        }
    }
    closedir(d);
    qsort(names, (size_t)count, sizeof names[0], cmp);

    static codes_result_t r[1];
    int ok565 = 0, okgray = 0;
    for (int i = 0; i < count; i++) {
        char path[512], tpath[512];
        snprintf(path, sizeof path, "%s/%s", CORPUS, names[i]);
        snprintf(tpath, sizeof tpath, "%s/%.*s.txt", CORPUS, (int)strlen(names[i]) - 4, names[i]);
        int w = 0, h = 0;
        uint8_t *g = load_pgm(path, &w, &h);
        char *want = load_text(tpath);
        if (!g || !want) {
            printf("  unreadable fixture %s\n", names[i]);
            free(g);
            continue;
        }

        uint16_t *rgb = malloc((size_t)w * h * 2);
        for (int k = 0; k < w * h; k++) {
            rgb[k] = (uint16_t)(((g[k] >> 3) << 11) | ((g[k] >> 2) << 5) | (g[k] >> 3));
        }

        const int a = codes_scan_rgb565(rgb, w, h, w * 2, r, 1, NULL, NULL);
        /* An empty .txt is a picture with no code in it: reading nothing is
         * the right answer, and reading anything is a false positive. */
        const bool none = want[0] == 0;
        const bool pa = none ? a == 0 : (a == 1 && !strcmp(r[0].text, want));
        const int b = codes_scan_gray(g, w, h, w, r, 1, NULL, NULL);
        const bool pb = none ? b == 0 : (b == 1 && !strcmp(r[0].text, want));
        ok565 += pa;
        okgray += pb;
        if (verbose || !pa || !pb) {
            printf("  %-28s %dx%d  rgb565 %s  gray %s\n", names[i], w, h, pa ? "ok" : "MISS",
                pb ? "ok" : "MISS");
        }
        free(rgb);
        free(g);
        free(names[i]);
    }
    printf("corpus: rgb565 %d/%d (floor %d), gray %d/%d (floor %d)\n", ok565, count, RGB565_FLOOR, okgray,
        count, GRAY_FLOOR);
    return (ok565 >= RGB565_FLOOR && okgray >= GRAY_FLOOR) ? 0 : 1;
}
