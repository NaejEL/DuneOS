#pragma once

/*
 * DuneOS kernel device driver interface.
 *
 * A driver registers itself with duneos_dev_register().  The devfs routes all
 * VFS calls (open/close/read/write/ioctl) to the registered driver by name.
 *
 * Per-fd state is stored in duneos_devfd_t.priv[DUNEOS_DEV_PRIV_SIZE].
 * Each driver casts priv to its own struct — no heap allocation needed.
 *
 * Adding a new /dev device:
 *   1. Create kernel/duneos_kernel/src/drivers/drv_mydev.c
 *   2. Define a static duneos_dev_driver_t with the required callbacks
 *   3. Export void drv_mydev_register(void) which calls duneos_dev_register()
 *   4. Call drv_mydev_register() from duneos_vfs_mount_dev() in vfs_dev.c
 *   5. Add drv_mydev.c to SRCS in CMakeLists.txt
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <sys/types.h>

/* Bytes available in duneos_devfd_t.priv for driver-private per-fd data.
 * Enough for: klog (size_t pos = 4B), i2c (uint16_t addr = 2B), gpio (1B). */
#define DUNEOS_DEV_PRIV_SIZE   16

/* Maximum number of concurrently registered device drivers (one pointer each).
 * The registry runs before the manually wired USB nodes, so a table that
 * fills up silently takes /dev/ttyGS0 and with it the shell on a TinyUSB
 * board: tools/dbt/tests/test_devfs_table_fits.py fails the build while the
 * registration sites could outgrow this. */
#define DUNEOS_DEV_MAX_DRIVERS 40

struct duneos_devfd;

typedef struct {
    /* Name of the device node — must be unique, e.g. "uart0", "i2c-0". */
    const char *name;

    /* One-time hardware initialisation called at registration time.
     * NULL = no init required. Return 0 on success, -1 on failure.
     * Failure prevents the device from appearing in /dev. */
    int (*init)(void);

    /* VFS operations.  NULL pointer → default behaviour:
     *   open  → succeed (return 0)
     *   close → succeed (return 0)
     *   read  → EBADF (-1)
     *   write → EBADF (-1)
     *   ioctl → ENOTTY (-1) */
    int     (*open) (struct duneos_devfd *fd, int flags);
    int     (*close)(struct duneos_devfd *fd);
    ssize_t (*read) (struct duneos_devfd *fd,       void *buf, size_t len);
    ssize_t (*write)(struct duneos_devfd *fd, const void *buf, size_t len);
    int     (*ioctl)(struct duneos_devfd *fd, int cmd, void *arg);

    /* select()/poll() read-readiness. Return true if read() would not block.
     * NULL → the fd is treated as always-readable (synchronous devices).
     * Event-driven drivers (input, gpiochip) implement this and call
     * duneos_dev_select_notify() when their queue gains data. */
    bool    (*readable)(struct duneos_devfd *fd);

    /* lseek(). Returns the new offset or -errno. NULL → -ESPIPE (a stream). */
    off_t   (*lseek)(struct duneos_devfd *fd, off_t off, int whence);

    /* true: write() may wait for a peer to make room, and the driver cannot end
     * that wait at a stop request. /dev then opens no kernel section around the
     * write, so the stop is not refused for as long as the peer is idle. */
    bool    write_waits;

    /* true: read() waits for a peer and owns nothing meanwhile (no driver lock, no
     * caller buffer handed on), and the driver ends that wait itself at a stop. /dev
     * opens no kernel section around the read. Any other read is bounded and runs
     * in one. */
    bool    read_waits;
} duneos_dev_driver_t;

/* Per open-file-descriptor state managed by vfs_dev.c. */
typedef struct duneos_devfd {
    bool                       open;
    int                        oflags;
    const duneos_dev_driver_t *drv;
    uint8_t                    priv[DUNEOS_DEV_PRIV_SIZE];
} duneos_devfd_t;

/*
 * Register a device driver.  Calls drv->init() if non-NULL.
 * Must be called before any app opens the device.
 * Returns 0 on success, -1 on failure (init() returned -1 or table full).
 */
int duneos_dev_register(const duneos_dev_driver_t *drv);

/*
 * Open an fd on `drv` that no /dev name reaches, for a driver that hands one out
 * from an ioctl (a GPIO line request). `drv` need not be registered. Up to
 * DUNEOS_DEV_PRIV_SIZE bytes of `priv` become the fd's private state; its close
 * runs `drv->close` like any other. Returns the fd, or -errno.
 */
int duneos_dev_anon_open(const duneos_dev_driver_t *drv, int oflags,
                         const void *priv, size_t priv_len);

/*
 * Wake any select()/poll() waiting on a read of a device owned by `drv`.
 * Call after pushing data into the device's queue so a blocked selector
 * re-evaluates. Use the _isr variant from interrupt context (e.g. a GPIO ISR);
 * it allocates nothing and sets *woken if a higher-priority task must be
 * resumed. Both feed the native wait queues (vfs_wait.h).
 */
void duneos_dev_select_notify(const duneos_dev_driver_t *drv);
void duneos_dev_select_notify_isr(const duneos_dev_driver_t *drv, int *woken);
