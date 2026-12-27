#pragma once
#include <stddef.h>
#include <stdint.h>
typedef int osal_spinlock_t;
#define OSAL_SPINLOCK_INIT 0
#define OSAL_MEM_INTERNAL 0u
void  osal_critical_enter(osal_spinlock_t *l);
void  osal_critical_exit(osal_spinlock_t *l);
void  osal_critical_enter_isr(osal_spinlock_t *l);
void  osal_critical_exit_isr(osal_spinlock_t *l);
void  osal_critical_enter_safe(osal_spinlock_t *l);
void  osal_critical_exit_safe(osal_spinlock_t *l);
int   osal_core_id(void);
void  osal_delay_ms(uint32_t ms);
uint32_t osal_uptime_ms(void);
void *osal_mem_calloc(size_t n, size_t size, uint32_t flags);
void  osal_mem_free(void *p);
