/*
 * FreeRTOSConfig.h — upstream FreeRTOS-Kernel's GCC/Posix port, as the host
 * conformance run (test_osal_conformance_freertos) configures it: one core, a
 * 1 kHz tick, preemption and time slicing, 16 priority levels, and the optional
 * kernel features osal_freertos.c calls.
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <assert.h>

#define configUSE_PREEMPTION                       1
#define configUSE_TIME_SLICING                     1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION   0
#define configUSE_IDLE_HOOK                        1
#define configUSE_TICK_HOOK                        0
#define configTICK_RATE_HZ                         ( ( TickType_t ) 1000 )
#define configMAX_PRIORITIES                       16
#define configMINIMAL_STACK_SIZE                   ( ( unsigned short ) 4096 )
#define configMAX_TASK_NAME_LEN                    16
#define configUSE_16_BIT_TICKS                     0
#define configIDLE_SHOULD_YIELD                    1
#define configUSE_MUTEXES                          1
#define configUSE_RECURSIVE_MUTEXES                1
#define configUSE_COUNTING_SEMAPHORES              1
#define configQUEUE_REGISTRY_SIZE                  0
#define configUSE_TASK_NOTIFICATIONS               1
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS    2
#define configCHECK_FOR_STACK_OVERFLOW             0
#define configUSE_MALLOC_FAILED_HOOK               0
#define configUSE_TRACE_FACILITY                   0
#define configSUPPORT_STATIC_ALLOCATION            1
#define configSUPPORT_DYNAMIC_ALLOCATION           1
#define configKERNEL_PROVIDED_STATIC_MEMORY        1
#define configAPPLICATION_ALLOCATED_HEAP           0
#define configTOTAL_HEAP_SIZE                      ( ( size_t ) ( 1024 * 1024 ) )

#define configUSE_TIMERS                           1
/* ESP-IDF's default (CONFIG_FREERTOS_TIMER_TASK_PRIORITY): below every task of the run. */
#define configTIMER_TASK_PRIORITY                  1
#define configTIMER_QUEUE_LENGTH                   16
#define configTIMER_TASK_STACK_DEPTH               ( ( unsigned short ) 4096 )

#define configASSERT( x )                          assert( x )

#define INCLUDE_vTaskPrioritySet                   1
#define INCLUDE_uxTaskPriorityGet                  1
#define INCLUDE_vTaskDelete                        1
#define INCLUDE_vTaskSuspend                       1
#define INCLUDE_xTaskDelayUntil                    1
#define INCLUDE_vTaskDelay                         1
#define INCLUDE_xTaskGetSchedulerState             1
#define INCLUDE_xTaskGetCurrentTaskHandle          1
#define INCLUDE_uxTaskGetStackHighWaterMark        1
#define INCLUDE_xSemaphoreGetMutexHolder           1
#define INCLUDE_xTimerPendFunctionCall             1
#define INCLUDE_eTaskGetState                      1

#endif /* FREERTOS_CONFIG_H */
