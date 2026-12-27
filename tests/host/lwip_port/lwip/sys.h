#pragma once
/* The prototypes of lwIP's sys.h (2.2.0) that a port defines. */
#include "lwip/opt.h"
#include "lwip/err.h"

#define SYS_ARCH_TIMEOUT 0xffffffffUL
#define SYS_MBOX_EMPTY   SYS_ARCH_TIMEOUT

#include "arch/sys_arch.h"

typedef void (*lwip_thread_fn)(void *arg);

err_t sys_mutex_new(sys_mutex_t *mutex);
void  sys_mutex_lock(sys_mutex_t *mutex);
void  sys_mutex_unlock(sys_mutex_t *mutex);
void  sys_mutex_free(sys_mutex_t *mutex);
err_t sys_sem_new(sys_sem_t *sem, u8_t count);
void  sys_sem_signal(sys_sem_t *sem);
u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout);
void  sys_sem_free(sys_sem_t *sem);
err_t sys_mbox_new(sys_mbox_t *mbox, int size);
void  sys_mbox_post(sys_mbox_t *mbox, void *msg);
err_t sys_mbox_trypost(sys_mbox_t *mbox, void *msg);
err_t sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg);
u32_t sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout);
u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg);
void  sys_mbox_free(sys_mbox_t *mbox);
sys_thread_t sys_thread_new(const char *name, lwip_thread_fn thread, void *arg, int stacksize, int prio);
void  sys_init(void);
u32_t sys_jiffies(void);
u32_t sys_now(void);
sys_prot_t sys_arch_protect(void);
void  sys_arch_unprotect(sys_prot_t pval);
