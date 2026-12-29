/* HOST SHIM - as much of FreeRTOS as test_file_fat.c needs: one thread, no
 * tasks, a clock that moves when somebody waits. Ronny Hansen */
#ifndef SHIM_FREERTOS_H
#define SHIM_FREERTOS_H

#include <stdint.h>
#include <stddef.h>

typedef uint32_t      TickType_t;
typedef unsigned long UBaseType_t;
typedef long          BaseType_t;
typedef uint32_t      StackType_t;
typedef void         *TaskHandle_t;
typedef void         *SemaphoreHandle_t;

#define pdTRUE            1
#define configASSERT(x)   ((void)(x))
#define portMAX_DELAY     0xFFFFFFFFu
#define tskIDLE_PRIORITY  0u
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

extern TickType_t g_shim_ticks;

#endif
