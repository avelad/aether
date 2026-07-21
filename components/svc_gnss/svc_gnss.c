/*
 * svc_gnss — background task that drains NMEA from the receiver into a parsed
 * snapshot. Apps read the snapshot; nobody else touches the UART.
 */
#include "svc_gnss.h"

#include <string.h>

#include "board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define READ_CHUNK 512

static gnss_parser_t     *s_parser;
static SemaphoreHandle_t  s_lock;
static TaskHandle_t       s_task;
static volatile bool      s_run;

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

static void gnss_task(void *arg)
{
    (void)arg;
    char buf[READ_CHUNK];

    while (s_run) {
        size_t n = board_gps_read(buf, sizeof(buf));
        if (n == 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        lock();
        gnss_parser_feed(s_parser, buf, n);
        unlock();
    }

    board_gps_stop();
    s_task = NULL;
    vTaskDelete(NULL);
}

void svc_gnss_start(void)
{
    if (s_task) return;
    if (!board_gps_available()) return;

    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_parser) s_parser = gnss_parser_create();
    if (!s_parser) return;

    if (!board_gps_start()) return;
    s_run = true;
    xTaskCreate(gnss_task, "gnss", 4096, NULL, 3, &s_task);
}

void svc_gnss_stop(void) { s_run = false; }

bool svc_gnss_running(void) { return s_task != NULL; }

void svc_gnss_state(gnss_state_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_parser) return;
    lock();
    gnss_parser_state(s_parser, out);
    unlock();
}

int svc_gnss_sats(gnss_sat_t *out, int max)
{
    if (!out || max <= 0 || !s_parser) return 0;
    lock();
    int n = gnss_parser_sats(s_parser, out, max);
    unlock();
    return n;
}
