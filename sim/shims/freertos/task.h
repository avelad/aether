#pragma once
#include "FreeRTOS.h"

typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);

int xTaskCreate(
    TaskFunction_t fn, const char *name, uint32_t stack, void *arg, uint32_t prio, TaskHandle_t *out);

/* The host has no cores to pin to. Present so that code written for the board
 * -- where core 0 draws and core 1 does everything else -- compiles unchanged,
 * and the core argument is ignored rather than the call site being ifdef'd. */
int xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, uint32_t prio,
    TaskHandle_t *out, int core);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t t);   /* NULL means "this task" */
/* Which memory a stack is in means nothing on the host. */
#define xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, out, core, caps) \
    ((void)(caps), xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, core))
#define vTaskDeleteWithCaps(t) vTaskDelete(t)
