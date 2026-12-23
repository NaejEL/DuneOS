#pragma once

#include <stdint.h>

/*
 * /dev/power — wake locks and deep sleep (ADR 067).
 *
 * Gated by the POWER permission bit. A lock belongs to the file descriptor that
 * took it: close() releases it, and so does any exit of the app, because the
 * supervisor closes the descriptors an app leaves open. There is no exported
 * function; everything goes through ioctl on this node. Every value below is
 * append-only.
 *
 * Errors are -1 with errno: EINVAL (unknown bit or flag, timer too long),
 * EFAULT, ENOTSUP (PM_SUSPEND on a board with no wake pin), EBUSY (PM_SUSPEND
 * while a CPU lock is held and PM_SUSPEND_FORCE is absent, or while the wake pin
 * stays pressed; PM_GET_STATUS then names the holders), EAGAIN (PM_SUSPEND
 * while the SD card cannot be unmounted and PM_SUSPEND_FORCE is absent).
 */

/* The kernel declares ioctl() for -nostdlib apps through each node's header. */
extern int ioctl(int fd, unsigned long request, ...);

#define PM_LOCK_CPU      (1u << 0)  /* no sleep while held; no other effect yet  */
#define PM_LOCK_DISPLAY  (1u << 1)  /* the idle policy never turns the screen off */

#define PM_LOCK_ACQUIRE  0x01   /* ← const uint32_t * (mask of PM_LOCK_*); idempotent per fd */
#define PM_LOCK_RELEASE  0x02   /* ← const uint32_t * (mask); a type not held is a no-op     */
#define PM_GET_STATUS    0x03   /* → pm_status_t *                                           */
#define PM_SUSPEND       0x04   /* ← const pm_suspend_t *; does not return on success        */

#define PM_SUSPEND_FORCE      (1u << 0)  /* sleep although a CPU lock is held */
#define PM_SUSPEND_TIMER_MAX_S  86400u

#define PM_WAKE_NONE   0u   /* a cold boot or any other reset */
#define PM_WAKE_PIN    1u
#define PM_WAKE_TIMER  2u
#define PM_WAKE_OTHER  3u

#define PM_HOLDER_NAME_MAX  16
#define PM_HOLDERS_REPORT   8

typedef struct {
    uint32_t mask;                      /* PM_LOCK_* the holder has taken */
    char     name[PM_HOLDER_NAME_MAX];  /* "dsp", "mtp", "app"            */
} pm_holder_t;

typedef struct {
    uint32_t    cpu_count;
    uint32_t    display_count;
    uint32_t    screen_off;       /* 1 while the idle policy has the screen off  */
    int32_t     wake_pin;         /* -1: this board cannot deep-sleep            */
    uint32_t    wake_active_low;
    uint32_t    boot_wake;        /* PM_WAKE_*: how this boot began              */
    uint32_t    holder_count;     /* holders with a lock, before the report cap  */
    pm_holder_t holder[PM_HOLDERS_REPORT];
} pm_status_t;

_Static_assert(sizeof(pm_status_t) == 7 * 4 + PM_HOLDERS_REPORT * (4 + PM_HOLDER_NAME_MAX),
               "pm_status_t is part of the app ABI");

typedef struct {
    uint32_t flags;     /* PM_SUSPEND_*                                       */
    uint32_t timer_s;   /* 0: no timer; at most PM_SUSPEND_TIMER_MAX_S        */
} pm_suspend_t;

_Static_assert(sizeof(pm_suspend_t) == 8, "pm_suspend_t is part of the app ABI");
