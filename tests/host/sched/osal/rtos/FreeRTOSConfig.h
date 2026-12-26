/* The configuration of the upstream runs, with static objects as large as the adapter's. */
#ifndef RTOS_ADAPTER_CONFIG_H
#define RTOS_ADAPTER_CONFIG_H
#include "../../../freertos_posix/FreeRTOSConfig.h"
#undef configNUM_THREAD_LOCAL_STORAGE_POINTERS
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS 24
#undef configUSE_TRACE_FACILITY
#define configUSE_TRACE_FACILITY 1
#endif
