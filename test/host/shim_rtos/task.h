/* HOST SHIM - see FreeRTOS.h. */
#ifndef SHIM_TASK_H
#define SHIM_TASK_H
#include "FreeRTOS.h"
#define xTaskGetTickCount()                      (g_shim_ticks)
void vTaskDelay(TickType_t n);
#define taskSCHEDULER_NOT_STARTED                1
#define xTaskGetSchedulerState()                 (2)     /* running */
#define xTaskNotifyGive(t)                       ((void)(t))
#define ulTaskNotifyTake(clear, wait)            (0u)
static inline BaseType_t xTaskCreateAffinitySet(void (*f)(void *), const char *n, unsigned s, void *a,
                                                UBaseType_t p, UBaseType_t m, TaskHandle_t *h)
{ (void)f; (void)n; (void)s; (void)a; (void)p; (void)m; (void)h; return pdTRUE; }
#endif
