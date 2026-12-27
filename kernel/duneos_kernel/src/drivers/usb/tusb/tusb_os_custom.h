/*
 * tusb_os_custom.h — TinyUSB's OS layer (CFG_TUSB_OS = OPT_OS_CUSTOM, the name is TinyUSB's) on
 * duneos/osal.h, through tusb_osal.h. No semaphore: only TinyUSB's host side has one.
 */
#pragma once

#include "tusb_osal.h"

typedef uint8_t osal_spinlock_t;
#define OSAL_SPINLOCK_DEF(_name, _int_set) osal_spinlock_t _name
#define osal_spin_init(_lock)              ((void)(_lock))
#define osal_spin_lock(_lock, _in_isr)     ((void)(_lock), duneos_tusb_spin_lock(_in_isr))
#define osal_spin_unlock(_lock, _in_isr)   ((void)(_lock), duneos_tusb_spin_unlock(_in_isr))

typedef uint8_t osal_mutex_def_t;
typedef void   *osal_mutex_t;
#define osal_mutex_create(_def)       ((void)(_def), duneos_tusb_mutex_create())
#define osal_mutex_delete(_mutex)     duneos_tusb_mutex_destroy(_mutex)
#define osal_mutex_lock(_mutex, _ms)  duneos_tusb_mutex_lock((_mutex), (_ms))
#define osal_mutex_unlock(_mutex)     duneos_tusb_mutex_unlock(_mutex)

typedef struct {
    uint16_t depth;
    uint16_t item_size;
} osal_queue_def_t;
typedef void *osal_queue_t;
#define OSAL_QUEUE_DEF(_int_set, _name, _depth, _type) \
    static const osal_queue_def_t _name = { (_depth), sizeof(_type) }
#define osal_queue_create(_def)               duneos_tusb_queue_create((_def)->depth, (_def)->item_size)
#define osal_queue_delete(_queue)             duneos_tusb_queue_destroy(_queue)
#define osal_queue_receive(_queue, _item, _ms) duneos_tusb_queue_receive((_queue), (_item), (_ms))
#define osal_queue_send(_queue, _item, _in_isr) duneos_tusb_queue_send((_queue), (_item), (_in_isr))
#define osal_queue_empty(_queue)              duneos_tusb_queue_empty(_queue)

#define osal_task_delay(_ms)  duneos_tusb_delay_ms(_ms)
