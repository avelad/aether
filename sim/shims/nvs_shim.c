/* NVS over a text file, so settings survive between runs of the simulator the
 * way they survive a reboot on the device. Values are stored as
 * "namespace\tkey\ttype\tvalue"; blobs are hex. */
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

#include "nvs_flash.h"

#define STORE   "sim_nvs.txt"
#define MAX_REC 256
#define KEYLEN  32
/* BIG ENOUGH FOR THE BIGGEST BLOB ANYTHING STORES, and it is not close.
 *
 * nvs_set_blob() hex-encodes, so a blob costs twice its size here. The Wi-Fi
 * credentials are one blob of up to sixteen networks -- CREDS_TEXT_MAX is 4096
 * -- which needs 8192 and got 512, so nvs_set_blob() answered ESP_FAIL and
 * every saved network vanished on the next read. Silently: net_creds_load()
 * cannot tell "nothing saved" from "the store refused it", and neither could
 * anybody looking at the screen. */
#define VALLEN      9216
#define VAL_STR2(x) #x
#define VAL_STR(x)  VAL_STR2(x)
#define VAL_SCAN    VAL_STR(9215)   /* VALLEN - 1 */
_Static_assert(VALLEN - 1 == 9215, "VAL_SCAN must be VALLEN - 1");

typedef struct {
    char ns[KEYLEN], key[KEYLEN], type;
    char val[VALLEN];
} rec_t;

static rec_t s_rec[MAX_REC];
static int s_n;
static char s_ns[32][KEYLEN];      /* handle -> namespace */
static int s_nhandles = 1;        /* 0 is never handed out */

static void store_load(void)
{
    FILE *f = fopen(STORE, "r");
    if (!f) {
        return;
    }
    char line[VALLEN + 128];
    while (s_n < MAX_REC && fgets(line, sizeof line, f)) {
        rec_t *r = &s_rec[s_n];
        char t[4];
        /* The value's width follows VALLEN. A literal here kept reading 511
         * characters after the buffer grew, so a blob was written whole and
         * read back cut short -- the credentials lost every network after the
         * second. */
        if (sscanf(line, "%31[^\t]\t%31[^\t]\t%3[^\t]\t%" VAL_SCAN "[^\n]", r->ns, r->key, t, r->val) == 4) {
            r->type = t[0];
            s_n++;
        }
    }
    fclose(f);
}

/* Written beside it and put in its place at once: a simulator that is killed
 * here, or a second one in the same folder, never leaves the settings empty. */
static void store_save(void)
{
    char temp[48];
    snprintf(temp, sizeof temp, STORE ".%d", (int)getpid());
    FILE *f = fopen(temp, "w");
    if (!f) {
        return;
    }
    for (int i = 0; i < s_n; i++) {
        fprintf(f, "%s\t%s\t%c\t%s\n", s_rec[i].ns, s_rec[i].key, s_rec[i].type, s_rec[i].val);
    }
    const bool bad = ferror(f) != 0;
    if (fclose(f) != 0 || bad || rename(temp, STORE) != 0) {
        remove(temp);
    }
}

esp_err_t nvs_flash_init(void)
{
    store_load();
    return ESP_OK;
}

/* Real NVS has this and the factory-reset path will want it. It exists here
 * because "never written" is a state a test has to be able to reach: os_svc
 * turns entirely on telling it apart from "written as 0". */
esp_err_t nvs_erase_all(nvs_handle_t h)
{
    (void)h;
    s_n = 0;
    store_save();
    return ESP_OK;
}

/* One key, not the whole namespace. app_launcher's "reset the home order"
 * needs it, and without it here the simulator would not link. Returns NOT_FOUND when the key was never written, like the real one, so
 * a caller can tell "erased" from "was not there". */
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key)
{
    if (h == 0 || h >= (nvs_handle_t)s_nhandles || !key) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *ns = s_ns[h];
    for (int i = 0; i < s_n; i++) {
        if (strcmp(s_rec[i].ns, ns) != 0 || strcmp(s_rec[i].key, key) != 0) {
            continue;
        }
        s_rec[i] = s_rec[--s_n];      /* order is not part of the contract */
        store_save();
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t nvs_flash_erase(void)
{
    s_n = 0;
    remove(STORE);
    return ESP_OK;
}

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    (void)mode;
    if (!ns || !out) {
        return ESP_ERR_INVALID_ARG;
    }

    /* One handle per namespace, reused. Handing out a fresh one each time ran
     * the table dry after sixteen opens -- and with thirty-five call sites in
     * the tree that happens within a minute of use, after which every setting
     * silently stops persisting. */
    for (int i = 1; i < s_nhandles; i++) {
        if (strcmp(s_ns[i], ns) == 0) {
            *out = (nvs_handle_t)i;
            return ESP_OK;
        }
    }
    if (s_nhandles >= 32) {
        return ESP_ERR_NO_MEM;
    }
    snprintf(s_ns[s_nhandles], KEYLEN, "%s", ns);
    *out = (nvs_handle_t)s_nhandles++;
    return ESP_OK;
}

void nvs_close(nvs_handle_t h)
{
    (void)h;
}
esp_err_t nvs_commit(nvs_handle_t h)
{
    (void)h;
    store_save();
    return ESP_OK;
}

static rec_t *find(nvs_handle_t h, const char *key, char type, bool create)
{
    if (h == 0 || h >= (nvs_handle_t)s_nhandles) {
        return NULL;
    }
    const char *ns = s_ns[h];
    for (int i = 0; i < s_n; i++) {
        if (!strcmp(s_rec[i].ns, ns) && !strcmp(s_rec[i].key, key)) {
            return &s_rec[i];
        }
    }
    if (!create || s_n >= MAX_REC) {
        return NULL;
    }
    rec_t *r = &s_rec[s_n++];
    snprintf(r->ns, KEYLEN, "%s", ns);
    snprintf(r->key, KEYLEN, "%s", key);
    r->type = type;
    r->val[0] = '\0';
    return r;
}

esp_err_t nvs_set_i32(nvs_handle_t h, const char *key, int32_t v)
{
    rec_t *r = find(h, key, 'i', true);
    if (!r) {
        return ESP_FAIL;
    }
    r->type = 'i';
    snprintf(r->val, VALLEN, "%d", (int)v);
    return ESP_OK;
}

esp_err_t nvs_get_i32(nvs_handle_t h, const char *key, int32_t *out)
{
    rec_t *r = find(h, key, 'i', false);
    if (!r || r->type != 'i') {
        return ESP_ERR_NOT_FOUND;
    }
    *out = (int32_t)strtol(r->val, NULL, 10);
    return ESP_OK;
}

esp_err_t nvs_set_i64(nvs_handle_t h, const char *key, int64_t v)
{
    rec_t *r = find(h, key, 'l', true);
    if (!r) {
        return ESP_FAIL;
    }
    r->type = 'l';
    snprintf(r->val, VALLEN, "%lld", (long long)v);
    return ESP_OK;
}

esp_err_t nvs_get_i64(nvs_handle_t h, const char *key, int64_t *out)
{
    rec_t *r = find(h, key, 'l', false);
    if (!r || r->type != 'l') {
        return ESP_ERR_NOT_FOUND;
    }
    *out = (int64_t)strtoll(r->val, NULL, 10);
    return ESP_OK;
}

esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *v)
{
    rec_t *r = find(h, key, 's', true);
    if (!r) {
        return ESP_FAIL;
    }
    r->type = 's';
    snprintf(r->val, VALLEN, "%s", v ? v : "");
    return ESP_OK;
}

esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *len)
{
    rec_t *r = find(h, key, 's', false);
    if (!r || r->type != 's') {
        return ESP_ERR_NOT_FOUND;
    }
    size_t need = strlen(r->val) + 1;
    if (!out) {
        if (len) {
            *len = need;
        }
        return ESP_OK;
    }
    if (!len || *len < need) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(out, r->val, need);
    *len = need;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *v, size_t len)
{
    rec_t *r = find(h, key, 'b', true);
    if (!r || len * 2 >= VALLEN) {
        return ESP_FAIL;
    }
    r->type = 'b';
    const unsigned char *p = v;
    for (size_t i = 0; i < len; i++) {
        snprintf(r->val + i * 2, 3, "%02x", p[i]);
    }
    r->val[len * 2] = '\0';
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len)
{
    rec_t *r = find(h, key, 'b', false);
    if (!r || r->type != 'b') {
        return ESP_ERR_NOT_FOUND;
    }
    size_t have = strlen(r->val) / 2;
    if (!out) {
        if (len) {
            *len = have;
        }
        return ESP_OK;
    }
    if (!len || *len < have) {
        return ESP_ERR_INVALID_ARG;
    }
    unsigned char *p = out;
    for (size_t i = 0; i < have; i++) {
        char b[3] = {r->val[i * 2], r->val[i * 2 + 1], 0};
        p[i] = (unsigned char)strtol(b, NULL, 16);
    }
    *len = have;
    return ESP_OK;
}
