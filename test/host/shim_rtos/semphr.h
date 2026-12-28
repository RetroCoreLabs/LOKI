/* HOST SHIM - see FreeRTOS.h. */
#ifndef SHIM_SEMPHR_H
#define SHIM_SEMPHR_H
#include "FreeRTOS.h"
#define xSemaphoreTake(s, wait)  ((void)(s), pdTRUE)
#define xSemaphoreGive(s)        ((void)(s), pdTRUE)
#endif
