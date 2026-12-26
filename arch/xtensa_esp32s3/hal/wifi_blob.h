#pragma once

/*
 * DuneOS's OS adapter for the ESP32-S3 WiFi blob: the pieces behind g_wifi_osi_funcs.
 *
 *   wifi_blob_osal.c    the members the OSAL answers; compiled by the host tests too
 *   wifi_blob_events.c  the task that hands radio events to the HAL; host-tested too
 *   wifi_blob_osi.c     the members the chip answers, and the table
 *   wifi_blob.c         bring-up and shutdown of the driver (wifi_backend.h)
 *
 * A wait is given in ticks, 0xffffffff meaning for ever. An int32_t result is 1 for done and 0 for not,
 * except where esp_err_t is said.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* From the WiFi interrupt, which also runs while the flash cache is off: these four, and what they
 * call, stay in IRAM and touch no heap. No other member is reached from it (pp_post, ESP-IDF 6.1.1). */
uint32_t wb_int_disable(void *lock);
void     wb_int_restore(void *lock, uint32_t state);
void     wb_yield_from_isr(void);
int32_t  wb_queue_send_from_isr(void *queue, void *item, void *woken);

void    *wb_lock_create(void);

void    *wb_sem_create(uint32_t max, uint32_t init);
void     wb_sem_delete(void *sem);
int32_t  wb_sem_take(void *sem, uint32_t ticks);
int32_t  wb_sem_give(void *sem);

/* The blob locks every mutex as a recursive one, whichever call made it. */
void    *wb_mutex_create(void);
void     wb_mutex_delete(void *mutex);
int32_t  wb_mutex_lock(void *mutex);
int32_t  wb_mutex_unlock(void *mutex);

void    *wb_queue_create(uint32_t length, uint32_t item_size);
int32_t  wb_queue_send(void *queue, void *item, uint32_t ticks);
int32_t  wb_queue_send_front(void *queue, void *item, uint32_t ticks);
int32_t  wb_queue_recv(void *queue, void *item, uint32_t ticks);
/* The blob reads the queue handle out of what this returns (wifi_static_queue_t). */
void    *wb_wifi_queue_create(int length, int item_size);
void     wb_wifi_queue_delete(void *wifi_queue);

uint32_t wb_evgrp_set(void *group, uint32_t bits);
uint32_t wb_evgrp_clear(void *group, uint32_t bits);
uint32_t wb_evgrp_wait(void *group, uint32_t bits, int clear, int all, uint32_t ticks);

int32_t  wb_task_create_on(void *func, const char *name, uint32_t stack, void *arg, uint32_t prio,
                           void *out_handle, uint32_t core);
int32_t  wb_task_create(void *func, const char *name, uint32_t stack, void *arg, uint32_t prio,
                        void *out_handle);
void     wb_task_delay(uint32_t ticks);
void    *wb_task_current(void);
int32_t  wb_ms_to_ticks(uint32_t ms);
int32_t  wb_priorities(void);

/* The ROM headers' ETSTimer, memory of the blob: `arg` holds our timer and `expire` says that it does. */
typedef struct {
    void    *next;
    uint32_t expire;
    uint32_t period;
    void    *func;
    void    *arg;
} wb_timer_t;

void     wb_timer_setfn(void *timer, void *func, void *arg);
void     wb_timer_arm(void *timer, uint32_t ms, bool repeat);
void     wb_timer_arm_us(void *timer, uint32_t us, bool repeat);
void     wb_timer_disarm(void *timer);
void     wb_timer_done(void *timer);

/* Three classes: what the CPU alone reads (internal RAM first, as malloc does), what the radio reads
 * too (DMA), and the size left of internal RAM. */
void    *wb_malloc(size_t size);
void    *wb_realloc(void *ptr, size_t size);
void    *wb_calloc(size_t n, size_t size);
void    *wb_zalloc(size_t size);
void    *wb_dma_malloc(size_t size);
void    *wb_dma_realloc(void *ptr, size_t size);
void    *wb_dma_calloc(size_t n, size_t size);
void    *wb_dma_zalloc(size_t size);
uint32_t wb_free_internal(void);

/* `deliver` runs in a task of its own, in the order of the posts. Down drops what is not delivered
 * yet, waits for the call in progress and frees everything. 0 or -errno. */
int  wifi_blob_events_up(void (*deliver)(int event, unsigned reason));
void wifi_blob_events_down(void);
int  wifi_blob_events_post(int event, unsigned reason, uint32_t timeout_ms);
