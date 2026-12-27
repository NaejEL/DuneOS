/*
 * tusb_osal.h — what the USB device needs of duneos/osal.h, in plain C types: TinyUSB's OS layer
 * declares osal_mutex_t, osal_queue_t and friends of its own, so no file sees both headers.
 * tusb_os_custom.h (TinyUSB's side) and the USB drivers include this one; tusb_osal.c implements it.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DUNEOS_TUSB_FOREVER UINT32_MAX

void *duneos_tusb_queue_create(uint32_t depth, uint32_t item_size);
void  duneos_tusb_queue_destroy(void *queue);
bool  duneos_tusb_queue_receive(void *queue, void *item, uint32_t timeout_ms);
bool  duneos_tusb_queue_send(void *queue, const void *item, bool in_isr);
bool  duneos_tusb_queue_empty(void *queue);

void *duneos_tusb_mutex_create(void);
void  duneos_tusb_mutex_destroy(void *mutex);
/* TinyUSB passes "for ever" and ignores a refusal: that wait is a liveness section, so it ends
 * with the mutex or with a reboot that names "usb/lock". */
bool  duneos_tusb_mutex_lock(void *mutex, uint32_t timeout_ms);
bool  duneos_tusb_mutex_unlock(void *mutex);

/* The one lock between the controller's interrupt and the tasks of both cores. */
void  duneos_tusb_spin_lock(bool in_isr);
void  duneos_tusb_spin_unlock(bool in_isr);

void  duneos_tusb_delay_ms(uint32_t ms);

/*
 * Starts the task that serves the device: `init` runs in it, so that the interrupt lands on its
 * core, then `serve` for ever. 0 once init succeeded; -EIO when it failed, -ETIMEDOUT when it did
 * not return in time, -ENOMEM: the task is gone then.
 */
int   duneos_tusb_task_start(uint32_t stack_size, bool (*init)(void), void (*serve)(void));

/* A timer that runs `cb` in the timer task, once or every `ms`. 0 or -ENOMEM. Never freed. */
int   duneos_tusb_timer_start(const char *name, uint32_t ms, bool periodic, void (*cb)(void *arg));

/* Internal RAM, NULL when there is none. The aligned one is memory the controller may write. */
void *duneos_tusb_alloc(size_t size);
void *duneos_tusb_dma_alloc(size_t align, size_t size);
void  duneos_tusb_free(void *ptr);
