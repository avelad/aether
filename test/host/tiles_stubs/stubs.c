/* The board, the network and the flash, reduced to what svc_tiles.c asks of
 * them. The mutex is real (a pthread one) because the queue takes it on every
 * path; the counting semaphore only has to COUNT, since no worker runs here. */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "board.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "os_storage.h"
#include "svc_net.h"

struct stub_sem {
    pthread_mutex_t m;
    bool is_mutex;
    int count;
    int max;
};

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    struct stub_sem *s = calloc(1, sizeof *s);
    if (!s) {
        return NULL;
    }
    pthread_mutex_init(&s->m, NULL);
    s->is_mutex = true;
    return s;
}

SemaphoreHandle_t xSemaphoreCreateCounting(uint32_t max, uint32_t initial)
{
    struct stub_sem *s = calloc(1, sizeof *s);
    if (!s) {
        return NULL;
    }
    s->max = (int)max;
    s->count = (int)initial;
    return s;
}

int xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    (void)wait;
    if (!s) {
        return pdFALSE;
    }
    if (s->is_mutex) {
        return pthread_mutex_lock(&s->m) == 0 ? pdTRUE : pdFALSE;
    }
    if (s->count <= 0) {
        return pdFALSE;
    }
    s->count--;
    return pdTRUE;
}

int xSemaphoreGive(SemaphoreHandle_t s)
{
    if (!s) {
        return pdFALSE;
    }
    if (s->is_mutex) {
        return pthread_mutex_unlock(&s->m) == 0 ? pdTRUE : pdFALSE;
    }
    if (s->count < s->max) {
        s->count++;
    }
    return pdTRUE;
}

int stub_sem_count(SemaphoreHandle_t s)
{
    return s ? s->count : 0;
}

int xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, uint32_t prio,
    TaskHandle_t *out, int core)
{
    (void)fn;
    (void)name;
    (void)stack;
    (void)arg;
    (void)prio;
    (void)core;
    if (out) {
        *out = (TaskHandle_t)1;
    }
    return pdPASS;
}

void vTaskDelay(TickType_t ticks)
{
    (void)ticks;
}

int64_t esp_timer_get_time(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

/* The card is mounted and the link is up, so svc_tiles_online() is true and the
 * queue accepts work. There is no /sdcard on the host, so every tile_on_card()
 * stat misses and nothing is short-circuited as "already have it". */
bool board_sd_mounted(void)
{
    return true;
}
bool board_jpeg_decode_rgb565(
    const void *jpeg, size_t len, uint8_t **out, size_t *out_len, uint32_t *w, uint32_t *h)
{
    (void)jpeg;
    (void)len;
    (void)out;
    (void)out_len;
    (void)w;
    (void)h;
    return false;
}
void svc_net_get(net_status_t *out)
{
    if (out) {
        out->connected = true;
    }
}
void os_storage_ensure(const char *path)
{
    (void)path;
}

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *out)
{
    (void)ns;
    (void)mode;
    (void)out;
    return ESP_FAIL;
}
esp_err_t nvs_get_i32(nvs_handle_t h, const char *k, int32_t *v)
{
    (void)h;
    (void)k;
    (void)v;
    return ESP_FAIL;
}
esp_err_t nvs_set_i32(nvs_handle_t h, const char *k, int32_t v)
{
    (void)h;
    (void)k;
    (void)v;
    return ESP_FAIL;
}
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *o, size_t *n)
{
    (void)h;
    (void)k;
    (void)o;
    (void)n;
    return ESP_FAIL;
}
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v)
{
    (void)h;
    (void)k;
    (void)v;
    return ESP_FAIL;
}
esp_err_t nvs_commit(nvs_handle_t h)
{
    (void)h;
    return ESP_FAIL;
}
void nvs_close(nvs_handle_t h)
{
    (void)h;
}

esp_err_t esp_crt_bundle_attach(void *conf)
{
    (void)conf;
    return ESP_OK;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c)
{
    (void)c;
    return NULL;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t c, int w)
{
    (void)c;
    (void)w;
    return ESP_FAIL;
}
int esp_http_client_fetch_headers(esp_http_client_handle_t c)
{
    (void)c;
    return 0;
}
int esp_http_client_get_status_code(esp_http_client_handle_t c)
{
    (void)c;
    return 0;
}
int esp_http_client_read(esp_http_client_handle_t c, char *b, int n)
{
    (void)c;
    (void)b;
    (void)n;
    return 0;
}
esp_err_t esp_http_client_set_url(esp_http_client_handle_t c, const char *u)
{
    (void)c;
    (void)u;
    return ESP_OK;
}
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c)
{
    (void)c;
    return true;
}
esp_err_t esp_http_client_flush_response(esp_http_client_handle_t c, int *n)
{
    (void)c;
    if (n) {
        *n = 0;
    }
    return ESP_OK;
}
unsigned stub_http_closes;
esp_err_t esp_http_client_close(esp_http_client_handle_t c)
{
    (void)c;
    stub_http_closes++;
    return ESP_OK;
}
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c)
{
    (void)c;
    return ESP_OK;
}
