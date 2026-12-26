# ESP-IDF FreeRTOS: priority inheritance does not ask the holder's core to switch

Status: written for a possible report to Espressif; nothing has been sent. Observed on ESP-IDF
v6.1.1 (`components/freertos/FreeRTOS-Kernel`, the default non-SMP-kernel configuration, two
cores) on an ESP32-S3 and in QEMU (`qemu-system-xtensa`, `esp32s3`, two cores).

## Summary

With two cores, a task that waits for a mutex raises the holder's priority
(`xTaskPriorityInherit()` in `tasks.c`), but no core is asked to run the holder. If the holder
is ready and pinned to a core that is busy with a task whose priority is above the holder's
original priority and below the waiter's, the holder does not run, and the waiter keeps waiting
for as long as that task does not block. The same wait on one core, or with the holder on the
waiter's core, works.

## Where

`xTaskPriorityInherit()` moves a ready holder to the ready list of the inherited priority:

```c
/* tasks.c, xTaskPriorityInherit() */
pxMutexHolderTCB->uxPriority = pxCurrentTCBs[ xCurCoreID ]->uxPriority;
prvAddTaskToReadyList( pxMutexHolderTCB );
```

and returns. Nothing calls `prvIsYieldRequiredSMP()` or `taskYIELD_CORE()` for the holder, as
`vTaskPrioritySet()` (raise of a task other than the running one), `vTaskResume()` and
`xTaskRemoveFromEventList()` do. The caller, `xQueueSemaphoreTake()`, then puts the waiter on the
event list and yields its own core only.

The other core's tick does not repair it: `xTaskIncrementTickOtherCores()` switches only when
`xYieldPending[ core ]` is set or when the ready list of the priority of the task it is running
holds another task (time slicing), and the holder is in the list of a higher priority.

It repairs itself when the task in the way blocks or ends, when anything on that core sets
`xYieldPending` (an interrupt that wakes a task above the running one, a yield), when another task
of the running task's priority is ready (the next tick rotates and the scheduler then picks the
highest priority), or, for a holder with no core affinity, when any other core chooses a task.

## Smallest reproduction

Two cores, `CONFIG_FREERTOS_UNICORE=n`, `CONFIG_FREERTOS_HZ=1000`. Priorities: holder 2 (core 1),
hog 3 (core 1), waiter 5 (core 0, `app_main`'s task is enough).

```c
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t mtx;
static volatile int stop;

static void holder(void *arg)
{
    xSemaphoreTake(mtx, portMAX_DELAY);
    for (volatile int i = 0; i < 30000000; i++) { }  /* about 0.5 s of work under the mutex */
    xSemaphoreGive(mtx);
    vTaskSuspend(NULL);
}

static void hog(void *arg)
{
    while (!stop) { }                                /* never blocks */
    vTaskSuspend(NULL);
}

void app_main(void)
{
    vTaskPrioritySet(NULL, 5);                       /* the waiter, pinned to core 0 by the next line */
    mtx = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(holder, "holder", 2048, NULL, 2, NULL, 1);
    vTaskDelay(pdMS_TO_TICKS(20));                   /* the holder owns the mutex, mid-work */
    xTaskCreatePinnedToCore(hog, "hog", 2048, NULL, 3, NULL, 1);
    vTaskDelay(pdMS_TO_TICKS(20));                   /* the hog owns core 1 */

    TickType_t t0 = xTaskGetTickCount();
    BaseType_t ok = xSemaphoreTake(mtx, pdMS_TO_TICKS(2000));
    printf("take: %s after %u ms\n", ok ? "got it" : "timed out",
           (unsigned)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS));
    stop = 1;
}
```

`app_main` runs on core 0 (`CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0`, the default) at priority 1, hence
the first line of `app_main`. The program above is the scenario of the C10 test of DuneOS's OSAL
conformance suite (`a_waiter_boosts_a_holder_starved_on_the_holders_core`), which fails on the
stock kernel in QEMU and passes with the request described below; the program itself has not
been run as a standalone application.

Expected, as on one core or with the holder on the waiter's core: the holder runs at priority 5,
finishes its loop, gives the mutex, and the take succeeds after a few milliseconds.

Observed: `take: timed out after 2000 ms`. The holder's priority reads 5
(`uxTaskPriorityGet()`) and it is in the ready list of priority 5, but core 1 keeps running the hog
until `stop` is set.

## What a caller can do today

Ask the holder's core to choose again once the inheritance has taken place, which only the code
that makes the inheritance can do at the right moment (the holder must be known to hold the mutex).
DuneOS does it by wrapping `xTaskPriorityInherit()` at link time (`-Wl,--wrap`) and calling
`portYIELD_CORE()` for each other core that runs a task of lower priority than the holder's new one.

## Suggested change

At the end of `xTaskPriorityInherit()`, in the branch where the holder was in a ready list, ask the
cores to choose again with the logic that `vTaskPrioritySet()` uses for a raised priority
(`prvIsYieldRequiredSMP( pxMutexHolderTCB, uxPriority, pdFALSE )`, which yields the current core or
the other one as needed; the waiter's own core is about to yield anyway). A related effect, much
less serious, is on the way down: `vTaskPriorityDisinheritAfterTimeout()` lowers a holder that
runs on another core without asking that core to switch, so the holder keeps the core, at a priority it no longer
deserves, until it blocks or gives the mutex: the lag is bounded only by how long the holder keeps the
mutex.
