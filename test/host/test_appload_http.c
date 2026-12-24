/* os_http.h over a download played here, on real threads: what an app may
 * ask, what it is told, and that a request dropped in the middle neither
 * reaches the next one nor is touched after it is freed (the sanitizers). */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "appload_private.h"
#include "os_fetch.h"
#include "os_http.h"

static int fails;

#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                                \
        }                                                           \
    } while (0)

static bool names_internet = true;

const char *appload_running_id(void)
{
    return "sky";
}

bool appload_running_uses(const char *cap)
{
    return names_internet && strcmp(cap, "internet") == 0;
}

/* The URL's path says how it ends; "hold" waits to be released. */
static atomic_int calls, inside, most_inside, cancelled;
static atomic_bool hold;

os_fetch_err_t os_fetch_text(
    const char *url, char *buf, size_t cap, size_t *len, int *status, const atomic_bool *cancel)
{
    const char *what = strrchr(url, '/') + 1;
    atomic_fetch_add(&calls, 1);
    const int now = atomic_fetch_add(&inside, 1) + 1;
    if (now > atomic_load(&most_inside)) {
        atomic_store(&most_inside, now);
    }
    os_fetch_err_t err = OS_FETCH_E_HTTP;
    *len = 0;
    *status = 0;
    memset(buf, 'x', cap); /* all of it is the firmware's to write */
    if (strcmp(what, "hold") == 0) {
        while (atomic_load(&hold)) {
            usleep(1000);
        }
    }
    if (atomic_load(cancel)) {
        atomic_fetch_add(&cancelled, 1);
        err = OS_FETCH_E_CANCELLED;
    } else if (strcmp(what, "offline") == 0) {
        err = OS_FETCH_E_OFFLINE;
    } else if (strcmp(what, "big") == 0) {
        *status = 200;
        err = OS_FETCH_E_TOO_BIG;
    } else if (strcmp(what, "cut") == 0) {
        *status = 200;
    } else if (what[0] >= '0' && what[0] <= '9') {
        *status = atoi(what);
    } else if (strcmp(what, "none") != 0) {
        *status = 200;
        *len = strlen(what);
        memcpy(buf, what, *len + 1);
        err = OS_FETCH_OK;
    }
    atomic_fetch_sub(&inside, 1);
    return err;
}

static os_http_t result(void)
{
    os_http_t r = {.size = sizeof r};
    const bool ok = os_http_result(&r);
    CHECK(ok == (r.state == OS_HTTP_OK));
    CHECK(ok == (r.text != NULL));
    return r;
}

static os_http_t wait_result(void)
{
    os_http_t r = result();
    for (int i = 0; i < 5000 && r.state == OS_HTTP_BUSY; i++) {
        usleep(1000);
        r = result();
    }
    return r;
}

static void test_refused(void)
{
    char longer[OS_HTTP_URL_MAX + 1];
    memset(longer, 'a', sizeof longer);
    memcpy(longer, "https://", 8);
    longer[sizeof longer - 1] = '\0';
    CHECK(result().state == OS_HTTP_IDLE);
    os_http_stop(); /* nothing to stop */
    names_internet = false;
    CHECK(!os_http_get("https://example.org/text", 64));
    names_internet = true;
    CHECK(!os_http_get("http://example.org/text", 64));
    CHECK(!os_http_get("file:///sdcard/text", 64));
    CHECK(!os_http_get("", 64));
    CHECK(!os_http_get(NULL, 64));
    CHECK(!os_http_get(longer, 64));
    CHECK(!os_http_get("https://example.org/text", 0));
    CHECK(!os_http_get("https://example.org/text", OS_HTTP_MAX + 1));
    CHECK(result().state == OS_HTTP_IDLE && atomic_load(&calls) == 0);
    CHECK(!os_http_result(NULL));
    os_http_t none = {.size = 0};
    CHECK(!os_http_result(&none));
}

static void test_answers(void)
{
    static const struct {
        const char *url;
        os_http_state_t state;
        int status;
    } A[] = {
        {"https://example.org/offline", OS_HTTP_E_OFFLINE, 0},
        {"https://example.org/none", OS_HTTP_E_NO_ANSWER, 0},
        {"https://example.org/cut", OS_HTTP_E_NO_ANSWER, 200},
        {"https://example.org/403", OS_HTTP_E_STATUS, 403},
        {"https://example.org/503", OS_HTTP_E_STATUS, 503},
        {"https://example.org/big", OS_HTTP_E_TOO_BIG, 200},
        {"HTTPS://example.org/text", OS_HTTP_OK, 200},
    };
    for (size_t i = 0; i < sizeof A / sizeof *A; i++) {
        CHECK(os_http_get(A[i].url, OS_HTTP_MAX));
        const os_http_t r = wait_result();
        CHECK(r.state == A[i].state && r.status == A[i].status);
    }
    const os_http_t r = result();
    CHECK(r.len == 4 && strcmp(r.text, "text") == 0);
    os_http_stop();
    CHECK(result().state == OS_HTTP_IDLE);
}

/* The app closes while it downloads, and another asks before that ends. */
static void test_dropped(void)
{
    const int before = atomic_load(&calls);
    atomic_store(&hold, true);
    CHECK(os_http_get("https://example.org/hold", 64));
    CHECK(!os_http_get("https://example.org/second", 64)); /* one at a time */
    while (atomic_load(&calls) == before) {
        usleep(1000);
    }
    os_http_stop();
    CHECK(result().state == OS_HTTP_IDLE);
    CHECK(os_http_get("https://example.org/next", 64));
    usleep(20000);
    CHECK(result().state == OS_HTTP_BUSY && atomic_load(&calls) == before + 1); /* it waits its turn */
    atomic_store(&hold, false);
    const os_http_t r = wait_result();
    CHECK(r.state == OS_HTTP_OK && strcmp(r.text, "next") == 0);
    CHECK(atomic_load(&cancelled) == 1 && atomic_load(&most_inside) == 1);
    os_http_stop();
}

/* Asked and dropped at every moment of a download's life. */
static void test_churn(void)
{
    for (int i = 0; i < 500; i++) {
        CHECK(os_http_get("https://example.org/text", 64));
        if (i % 3) {
            usleep((useconds_t)(i % 40));
        }
        os_http_stop();
        CHECK(result().state == OS_HTTP_IDLE);
    }
    CHECK(os_http_get("https://example.org/last", 64));
    const os_http_t r = wait_result();
    CHECK(r.state == OS_HTTP_OK && strcmp(r.text, "last") == 0);
    CHECK(atomic_load(&most_inside) == 1);
    os_http_stop();
}

int main(void)
{
    test_refused();
    test_answers();
    test_dropped();
    test_churn();
    usleep(50000); /* the last worker ends */
    printf("appload_http: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
