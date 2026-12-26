/*
 * test_rtos_api.c — what FreeRTOS's API answers, for the calls the ESP-IDF images make. The same file runs on upstream
 * FreeRTOS (the reference) and on the adapter over the scheduler core, so a check that fails on one of them only is a
 * difference between the two, not an opinion.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "FreeRTOS.h"
#include "event_groups.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "timers.h"

static int s_checks, s_failed;

#define CHECK(cond)                                                   \
    do {                                                              \
        s_checks++;                                                   \
        if (!(cond)) {                                                \
            s_failed++;                                               \
            printf("  FAIL %s:%d %s\n", __func__, __LINE__, #cond);   \
        }                                                             \
    } while (0)

#define PRIO  5
#define STACK configMINIMAL_STACK_SIZE

static TaskHandle_t s_runner;
static volatile uint32_t s_got;
static volatile int s_steps;

static bool about(TickType_t since, TickType_t want)
{
    TickType_t gone = xTaskGetTickCount() - since;
    return gone + 1u >= want && gone <= want + 60u;
}

/* --- Queues and semaphores ------------------------------------------------------------------- */

static void queues(void)
{
    QueueHandle_t q = xQueueCreate(3, sizeof(int));
    int v = 0;
    CHECK(uxQueueMessagesWaiting(q) == 0 && uxQueueSpacesAvailable(q) == 3);
    CHECK(xQueueReceive(q, &v, 0) == pdFALSE);
    for (int i = 1; i <= 3; i++) {
        CHECK(xQueueSend(q, &i, 0) == pdTRUE);
    }
    int extra = 9;
    CHECK(xQueueSend(q, &extra, 0) == errQUEUE_FULL);
    TickType_t t0 = xTaskGetTickCount();
    CHECK(xQueueSend(q, &extra, 20) == errQUEUE_FULL && about(t0, 20));
    CHECK(xQueueReceive(q, &v, 0) == pdTRUE && v == 1);
    CHECK(xQueueSendToFront(q, &extra, 0) == pdTRUE);
    CHECK(xQueueReceive(q, &v, 0) == pdTRUE && v == 9);
    CHECK(xQueueReset(q) == pdPASS && uxQueueMessagesWaiting(q) == 0);
    BaseType_t woken = pdFALSE;
    CHECK(xQueueSendFromISR(q, &extra, &woken) == pdTRUE && woken == pdFALSE);
    CHECK(xQueueIsQueueFullFromISR(q) == pdFALSE);
    CHECK(xQueueReceiveFromISR(q, &v, &woken) == pdTRUE && v == 9);
    CHECK(xQueueReceiveFromISR(q, &v, &woken) == pdFALSE);
    vQueueDelete(q);

    static StaticQueue_t obj;
    static uint8_t buf[2 * 24];
    q = xQueueCreateStatic(2, 24, buf, &obj);
    char in[24] = "an item of 24 bytes", out[24] = "";
    CHECK(xQueueSend(q, in, 0) == pdTRUE && xQueueReceive(q, out, 0) == pdTRUE && strcmp(in, out) == 0);
    vQueueDelete(q);
}

static void semaphores(void)
{
    SemaphoreHandle_t b = xSemaphoreCreateBinary();
    CHECK(xSemaphoreTake(b, 0) == pdFALSE);
    CHECK(xSemaphoreGive(b) == pdTRUE && xSemaphoreGive(b) == pdFALSE);
    CHECK(uxSemaphoreGetCount(b) == 1);
    CHECK(xSemaphoreTake(b, 0) == pdTRUE);
    TickType_t t0 = xTaskGetTickCount();
    CHECK(xSemaphoreTake(b, 15) == pdFALSE && about(t0, 15));
    BaseType_t woken = pdFALSE;
    CHECK(xSemaphoreGiveFromISR(b, &woken) == pdTRUE && xSemaphoreGiveFromISR(b, &woken) != pdTRUE);
    CHECK(xSemaphoreTakeFromISR(b, &woken) == pdTRUE && xSemaphoreTakeFromISR(b, &woken) != pdTRUE);
    vSemaphoreDelete(b);

    SemaphoreHandle_t c = xSemaphoreCreateCounting(3, 2);
    CHECK(uxSemaphoreGetCount(c) == 2 && xSemaphoreGive(c) == pdTRUE && xSemaphoreGive(c) == pdFALSE);
    vSemaphoreDelete(c);
}

static void holder_task(void *arg)
{
    SemaphoreHandle_t m = arg;
    CHECK(xSemaphoreTake(m, 0) == pdFALSE);
    CHECK(xSemaphoreTake(m, portMAX_DELAY) == pdTRUE);
    CHECK(xSemaphoreGetMutexHolder(m) == xTaskGetCurrentTaskHandle());
    s_steps++;
    CHECK(xSemaphoreGive(m) == pdTRUE);
    vTaskDelete(NULL);
}

static void mutexes(void)
{
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    CHECK(xSemaphoreGetMutexHolder(m) == NULL);
    CHECK(xSemaphoreTake(m, 0) == pdTRUE && xSemaphoreGetMutexHolder(m) == s_runner);
    TickType_t t0 = xTaskGetTickCount();
    CHECK(xSemaphoreTake(m, 0) == pdFALSE);
    CHECK(xSemaphoreTake(m, 12) == pdFALSE && about(t0, 12));
    s_steps = 0;
    CHECK(xTaskCreate(holder_task, "holder", STACK, m, PRIO + 1, NULL) == pdPASS);
    CHECK(s_steps == 0);
    CHECK(uxTaskPriorityGet(NULL) == PRIO || uxTaskPriorityGet(NULL) == PRIO + 1);   /* inherited or not told */
    CHECK(xSemaphoreGive(m) == pdTRUE);
    vTaskDelay(5);
    CHECK(s_steps == 1 && xSemaphoreGetMutexHolder(m) == NULL);
    vSemaphoreDelete(m);

    SemaphoreHandle_t r = xSemaphoreCreateRecursiveMutex();
    CHECK(xSemaphoreTakeRecursive(r, 0) == pdTRUE && xSemaphoreTakeRecursive(r, 0) == pdTRUE);
    CHECK(xSemaphoreGiveRecursive(r) == pdTRUE && xSemaphoreGetMutexHolder(r) == s_runner);
    CHECK(xSemaphoreGiveRecursive(r) == pdTRUE && xSemaphoreGetMutexHolder(r) == NULL);
    CHECK(xSemaphoreGiveRecursive(r) == pdFALSE);
    vSemaphoreDelete(r);
}

/* --- Notifications --------------------------------------------------------------------------- */

static void taker_task(void *arg)
{
    (void)arg;
    for (;;) {
        s_got = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s_steps++;
    }
}

static void waiter_task(void *arg)
{
    (void)arg;
    uint32_t v = 0;
    CHECK(xTaskNotifyWait(0, 0, &v, 10) == pdFALSE);
    s_steps = 1;
    CHECK(xTaskNotifyWait(0, 0x0F, &v, portMAX_DELAY) == pdTRUE && v == 0xA5);
    s_steps = 2;
    CHECK(xTaskNotifyWait(0, 0xFFFFFFFFu, &v, portMAX_DELAY) == pdTRUE && v == 0xA0);   /* eNoAction: what was left */
    s_steps = 3;
    vTaskDelete(NULL);
}

static void notifications(void)
{
    TaskHandle_t t = NULL;
    s_steps = 0;
    s_got = 0;
    CHECK(xTaskCreate(taker_task, "taker", STACK, NULL, PRIO + 1, &t) == pdPASS);
    CHECK(xTaskNotifyGive(t) == pdPASS && s_steps == 1 && s_got == 1);
    vTaskSuspend(t);
    xTaskNotifyGive(t);
    xTaskNotifyGive(t);
    CHECK(s_steps == 1);
    vTaskResume(t);
    CHECK(s_steps == 2 && s_got == 2);          /* what came while it was stopped was kept, and counted */
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(t, &woken);
    vTaskDelay(2);
    CHECK(woken == pdTRUE && s_steps == 3);
    vTaskDelete(t);

    CHECK(ulTaskNotifyTake(pdTRUE, 0) == 0);
    xTaskNotifyGive(s_runner);
    xTaskNotifyGive(s_runner);
    CHECK(ulTaskNotifyTake(pdFALSE, 0) == 2 && ulTaskNotifyTake(pdFALSE, 0) == 1 && ulTaskNotifyTake(pdFALSE, 0) == 0);
    TickType_t t0 = xTaskGetTickCount();
    CHECK(ulTaskNotifyTake(pdTRUE, 10) == 0 && about(t0, 10));
    CHECK(xTaskNotify(s_runner, 7, eSetValueWithoutOverwrite) == pdPASS);
    CHECK(xTaskNotify(s_runner, 8, eSetValueWithoutOverwrite) == pdFAIL);
    uint32_t v = 0;
    CHECK(xTaskNotifyWait(0, 0xFFFFFFFFu, &v, 0) == pdTRUE && v == 7);

    s_steps = 0;
    CHECK(xTaskCreate(waiter_task, "waiter", STACK, NULL, PRIO + 1, &t) == pdPASS);
    vTaskDelay(40);
    CHECK(s_steps == 1);
    xTaskNotify(t, 0xA5, eSetBits);
    CHECK(s_steps == 2);
    xTaskNotify(t, 0xFF, eNoAction);
    CHECK(s_steps == 3);
    vTaskDelay(5);
}

/* --- Tasks, time, timers, event groups ------------------------------------------------------- */

static void looper_task(void *arg)
{
    (void)arg;
    for (;;) {
        s_steps++;
        vTaskDelay(1);
    }
}

static void tasks(void)
{
    TaskHandle_t t = NULL;
    char name[] = "a name of the caller's stack";
    s_steps = 0;
    CHECK(xTaskCreate(looper_task, name, STACK, NULL, PRIO - 1, &t) == pdPASS);
    memset(name, 'x', sizeof name - 1u);
    CHECK(strcmp(pcTaskGetName(t), "a name of the c") == 0);
    CHECK(uxTaskPriorityGet(t) == PRIO - 1 && eTaskGetState(t) == eReady && eTaskGetState(s_runner) == eRunning);
    vTaskDelay(20);
    CHECK(s_steps > 5 && uxTaskGetStackHighWaterMark(t) > 0);
    vTaskSuspend(t);
    CHECK(eTaskGetState(t) == eSuspended);
    int at = s_steps;
    vTaskDelay(10);
    CHECK(s_steps == at);
    vTaskResume(t);
    vTaskDelay(10);
    CHECK(s_steps > at);
    vTaskDelete(t);
    TimeOut_t to;
    TickType_t left = 30;
    vTaskInternalSetTimeOutState(&to);
    vTaskDelay(10);
    CHECK(xTaskCheckForTimeOut(&to, &left) == pdFALSE && left <= 21 && left > 0);
    vTaskDelay(left);
    CHECK(xTaskCheckForTimeOut(&to, &left) == pdTRUE && left == 0);
}

static void timer_cb(TimerHandle_t t)
{
    CHECK(pvTimerGetTimerID(t) == (void *)&s_steps);
    s_steps++;
}

static void group_task(void *arg)
{
    s_got = xEventGroupWaitBits(arg, 6, pdTRUE, pdTRUE, portMAX_DELAY);
    vTaskDelete(NULL);
}

static void extras(void)
{
    s_steps = 0;
    TimerHandle_t t = xTimerCreate("t", 10, pdTRUE, (void *)&s_steps, timer_cb);
    CHECK(xTimerStart(t, 0) == pdPASS);
    vTaskDelay(55);
    CHECK(s_steps >= 4 && s_steps <= 6);
    CHECK(xTimerStop(t, 0) == pdPASS);
    vTaskDelay(3);
    int at = s_steps;
    vTaskDelay(25);
    CHECK(s_steps == at);
    CHECK(xTimerDelete(t, 0) == pdPASS);

    EventGroupHandle_t g = xEventGroupCreate();
    s_got = 0;
    CHECK(xTaskCreate(group_task, "group", STACK, g, PRIO + 1, NULL) == pdPASS);
    CHECK(xEventGroupSetBits(g, 2) == 2 && s_got == 0);
    xEventGroupSetBits(g, 5);
    CHECK(s_got == 7 && xEventGroupClearBits(g, 0) == 1);
    CHECK(xEventGroupWaitBits(g, 8, pdFALSE, pdFALSE, 5) == 1);
    vEventGroupDelete(g);
}

static void runner_task(void *arg)
{
    (void)arg;
    s_runner = xTaskGetCurrentTaskHandle();
    queues();
    semaphores();
    mutexes();
    notifications();
    tasks();
    extras();
    printf("test_rtos_api: %d checks, %d failed\n", s_checks, s_failed);
    fflush(stdout);
    _exit(s_failed != 0);
}

static void make_tasks(void)
{
    if (xTaskCreate(runner_task, "runner", STACK, NULL, PRIO, NULL) != pdPASS) {
        abort();
    }
}

#ifdef RTOS_ADAPTER
void rtos_host_run(void (*make)(void));
#else
void vApplicationIdleHook(void)
{
}
#endif

int main(void)
{
    alarm(60);
#ifdef RTOS_ADAPTER
    rtos_host_run(make_tasks);
#else
    make_tasks();
    vTaskStartScheduler();
#endif
    return 2;
}
