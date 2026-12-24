/*
 * duneos/osal_freertos_port.h — what osal_freertos.c takes from its port, for the
 * host conformance run over upstream FreeRTOS-Kernel's GCC/Posix port. It claims
 * nothing (no OSAL_PORT_HAS_*), so the generic microsecond timer, idle hook and
 * per-task semaphore of the standard part are the ones under test.
 */
#pragma once

#include <stdlib.h>

#include "duneos/osal.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "timers.h"
#include "event_groups.h"

/* Upstream counts the stack depth in StackType_t words. */
#define OSAL_PORT_STACK_DEPTH(bytes) \
    ((uint32_t)(((bytes) + sizeof(StackType_t) - 1u) / sizeof(StackType_t)))

/* The Posix port has no interrupt context. */
#define OSAL_PORT_IN_ISR() false

#define OSAL_PORT_ABORT(msg) abort()

#define OSAL_PORT_MULTICORE 0
