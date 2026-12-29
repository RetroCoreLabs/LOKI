/* HOST SHIM - see FreeRTOS.h. */
#ifndef SHIM_SEMPHR_H
#define SHIM_SEMPHR_H
#include "FreeRTOS.h"
#define xSemaphoreTake(s, wait)  ((void)(s), pdTRUE)
#define xSemaphoreCreateMutex()          ((SemaphoreHandle_t)&g_shim_ticks)
#define xSemaphoreGive(s)        ((void)(s), pdTRUE)
#endif
