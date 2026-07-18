/**************************************************************************
** NDModulE firmware - main entry (core 0)                               **
**                                                                       **
** ONE firmware, built from this single base with compile-time features  **
** (NDM_ENABLE_FAT / DOS / DEBUG / ...). There is no ladder of separate   **
** t0x programs; the former bring-up rungs are compile-time STAGES, and   **
** the bus stage defaults OFF so a default build touches NO bus pin -     **
** CONTROLLER-DESIGN.md rates bus contention *Critical*, and this keeps   **
** the "prove capture before driving" safety as a flag.                  **
**                                                                       **
** The default build boots FreeRTOS on core 0, brings up USB CDC + the    **
** console, and prints the RP2350 stepping (so the RP2350-E9 question is  **
** settled by measurement, not assumed). Core 1 stays parked until a bus  **
** stage is enabled.                                                     **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>

#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"

#include "console.h"
#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#endif
#if NDM_ENABLE_FAT
#include "ndm_media.h"
#endif
#if NDM_ENABLE_BUSSIM
#include "nd_busloop.h"
#endif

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

#if NDM_ENABLE_FAT
    /* Media: map controller units to SD-card images from /ndm.cfg (defaults
     * applied for empty units). Safe with no card (all units stay empty). */
    ndm_media_init();
    ndm_media_config_load();
#endif

#if NDM_ENABLE_DEBUG
    /* Bring up the debug event pipe (queue + consumer task) on core 0. The
     * producer stays gated off until `debug on`/`debug test`, so this is inert
     * until asked for. */
    ndm_dbg_init();
#endif

#if NDM_ENABLE_BUSSIM
    /* Virtual bus harness: device registry + core-0 bus loop over the virtual
     * transport. Injected IOX/IDENT cycles drive the REAL device cores with NO
     * pins (docs/design/VIRTUAL-BUS-HARNESS.md). Pin-free, so safe by default. */
    nd_busloop_start();
#endif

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
