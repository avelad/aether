/*
 * Ending a scan early, and two scans at once.
 *
 * nocode_1.pgm of the corpus is the expensive case: full of squares that look
 * like finders and with no code among them, so an unstopped scan goes through
 * every candidate grid. A stopped one must not ask again nor start more work,
 * and a scan started while another is under way must read the same text as it
 * does alone.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codes.h"

#define CORPUS "test/codes/corpus/"

typedef struct {
    int asked;
    int stop_at; /* the question answered with "stop"; 0 for never */
} limit_t;

static int s_yields;

/* Replaces the weak default: each one is a point where the scan can end. */
void codes_yield(void)
{
    __atomic_add_fetch(&s_yields, 1, __ATOMIC_RELAXED);
}

static bool over(void *ctx)
{
    limit_t *l = ctx;
    l->asked++;
    return l->stop_at && l->asked >= l->stop_at;
}

static int s_failed;

static void check(bool ok, const char *what)
{
    if (!ok) {
        printf("  FAIL %s\n", what);
        s_failed++;
    }
}

static uint8_t *load(const char *path, int *w, int *h)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    uint8_t *px = NULL;
    if (fscanf(f, "P5 %d %d 255", w, h) == 2) {
        fgetc(f);
        px = malloc((size_t)*w * *h);
        if (px && fread(px, 1, (size_t)*w * *h, f) != (size_t)*w * *h) {
            free(px);
            px = NULL;
        }
    }
    fclose(f);
    return px;
}

typedef struct {
    const uint8_t *px;
    int w, h, rounds;
    const char *want;
    int wrong;
} reader_t;

static void *read_many(void *arg)
{
    reader_t *r = arg;
    codes_result_t *out = malloc(sizeof *out);
    for (int i = 0; i < r->rounds; i++) {
        const int n = codes_scan_gray(r->px, r->w, r->h, r->w, out, 1, NULL, NULL);
        if (n != 1 || strcmp(out->text, r->want) != 0) {
            r->wrong++;
        }
    }
    free(out);
    return NULL;
}

int main(void)
{
    static codes_result_t r;
    int w = 0;
    int h = 0;
    uint8_t *px = load(CORPUS "nocode_1.pgm", &w, &h);
    if (!px) {
        printf("no corpus at %s\n", CORPUS);
        return 1;
    }

    limit_t whole = {0};
    check(codes_scan_gray(px, w, h, w, &r, 1, over, &whole) == 0, "the clutter holds no code");
    check(whole.asked > 1000, "the clutter is the expensive case");

    /* Every point of the scan, early and late, first pass and blurred one. */
    for (int at = 1; at <= whole.asked; at += at < 20 ? 1 : 397) {
        limit_t l = {.stop_at = at};
        s_yields = 0;
        check(codes_scan_gray(px, w, h, w, &r, 1, over, &l) == 0, "a stopped scan reads nothing");
        check(l.asked == at, "a stopped scan does not ask again");
        check(s_yields == at, "a stopped scan does no more work");
    }

    uint16_t *rgb = calloc((size_t)w * h, 2);
    limit_t first = {.stop_at = 1};
    check(codes_scan_rgb565(rgb, w, h, w * 2, &r, 1, over, &first) == 0 && first.asked == 1,
        "the RGB565 scan stops too");
    free(rgb);
    free(px);

    /* Two different symbols, both needing the refinement, read at once. */
    static const char *const NAME[2] = {"wifi_e3_persp", "url_e1_persp"};
    static char want[2][CODES_MAX_TEXT + 1];
    reader_t rd[2] = {{0}};
    pthread_t t[2];
    for (int i = 0; i < 2; i++) {
        char path[128];
        snprintf(path, sizeof path, CORPUS "%s.txt", NAME[i]);
        FILE *f = fopen(path, "rb");
        if (!f) {
            printf("no %s\n", path);
            return 1;
        }
        want[i][fread(want[i], 1, CODES_MAX_TEXT, f)] = 0;
        fclose(f);
        snprintf(path, sizeof path, CORPUS "%s.pgm", NAME[i]);
        rd[i].px = load(path, &rd[i].w, &rd[i].h);
        rd[i].want = want[i];
        rd[i].rounds = 20;
        if (!rd[i].px) {
            printf("no %s\n", path);
            return 1;
        }
    }
    for (int i = 0; i < 2; i++) {
        pthread_create(&t[i], NULL, read_many, &rd[i]);
    }
    for (int i = 0; i < 2; i++) {
        pthread_join(t[i], NULL);
        check(rd[i].wrong == 0, "overlapping scans read their own symbol");
        free((void *)rd[i].px);
    }

    printf("codes stop: %d points in the clutter, %s\n", whole.asked, s_failed ? "FAILED" : "all good");
    return s_failed ? 1 : 0;
}
