/**************************************************************************
** t01_blink - rung 1 of the bring-up ladder                             **
**                                                                       **
** Proves: the board boots, FreeRTOS runs on core 0, USB CDC enumerates, **
** the console works, and - the actual point - `chip` reports the RP2350 **
** stepping so the RP2350-E9 question is settled by measurement instead  **
** of by assuming the board is new enough.                               **
**                                                                       **
** TOUCHES NO BUS PIN. Every bus driver stays disabled until t03_sniff   **
** proves capture; CONTROLLER-DESIGN.md rates bus contention *Critical*. **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>

#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"

#include "console.h"

#define BLINK_TASK_PRIORITY  (tskIDLE_PRIORITY + 1)
#define BLINK_TASK_STACK     512

/*
 * Heartbeat on the module's on-board LED (GPIO25, "User_Led" per the BB48R
 * user manual - PICO_DEFAULT_LED_PIN in our board header).
 *
 * This is the whole of rung 1's hardware surface: one output pin that is NOT
 * on the ND bus.
 */
static void blinkTask(void *pvParameters)
{
    (void)pvParameters;

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    for (;;)
    {
        gpio_put(PICO_DEFAULT_LED_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(500));
        gpio_put(PICO_DEFAULT_LED_PIN, 0);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

int main(void)
{
    stdio_init_all();

    /* Core 1 is deliberately NOT launched here. It belongs to the bare-metal
     * bus loop from t03_sniff onward; rung 1 leaves it parked so there is no
     * chance of a half-initialised HAL touching a bus pin. */

    initialize_console_task();
    xTaskCreate(blinkTask, "blink",
                BLINK_TASK_STACK / sizeof(StackType_t),
                NULL, BLINK_TASK_PRIORITY, NULL);

    vTaskStartScheduler();

    /* Only reached if the scheduler could not start (heap too small). */
    panic("scheduler returned");
    return 0;
}

/* --- FreeRTOS hooks ------------------------------------------------------ */

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    /* Halt loudly. A silent stack overflow on this board would later be
     * mistaken for a bus fault, which is a miserable way to spend a week. */
    printf("\r\n*** STACK OVERFLOW in task: %s ***\r\n", pcTaskName);
    taskDISABLE_INTERRUPTS();
    for (;;) { }
}

void vApplicationMallocFailedHook(void)
{
    printf("\r\n*** MALLOC FAILED (heap %u) ***\r\n",
           (unsigned)configTOTAL_HEAP_SIZE);
    taskDISABLE_INTERRUPTS();
    for (;;) { }
}
