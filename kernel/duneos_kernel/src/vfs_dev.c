/*
 * DuneOS devfs: the native backend behind /dev (ADR 062, stage S2).
 *
 * This file is a pure dispatcher: it implements the duneos_vfs_backend_t members
 * and routes each call to the registered duneos_dev_driver_t for the open handle.
 * A handle here is an index into the table below; the native fd table owns the
 * numbers apps see.
 *
 * No device-specific logic lives here.  Each device driver lives in
 * kernel/duneos_kernel/src/drivers/drv_*.c and registers itself via
 * duneos_dev_register() during duneos_vfs_mount_dev().
 */

#include "duneos/dev_driver.h"
#include "duneos/vfs.h"
#include "duneos/klog.h"
#include "duneos/vfs_backend.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_wait.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"

#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>

/* 32: a few daemons + a GUI app + shell redirections coexist comfortably.
 * The supervisor also reclaims a dead app's fds now, so exhaustion requires
 * 32 genuinely live device fds — not just a crash-looping leaker. */
#define DEVFS_MAX_FDS  32

static const char *TAG = "duneos/devfs";

/* ----- driver registry --------------------------------------------------- */

static const duneos_dev_driver_t *s_drivers[DUNEOS_DEV_MAX_DRIVERS];
static int                        s_driver_count = 0;

int duneos_dev_register(const duneos_dev_driver_t *drv)
{
    if (s_driver_count >= DUNEOS_DEV_MAX_DRIVERS) {
        klog_e(TAG, "driver table full, cannot register '%s'", drv->name);
        return -1;
    }
    if (drv->init) {
        if (drv->init() != 0) {
            klog_e(TAG, "drv '%s' init failed", drv->name);
            return -1;
        }
    }
    s_drivers[s_driver_count++] = drv;
    klog_i(TAG, "/dev/%s registered", drv->name);
    return 0;
}

static const duneos_dev_driver_t *driver_find(const char *name)
{
    for (int i = 0; i < s_driver_count; i++) {
        if (strcmp(s_drivers[i]->name, name) == 0)
            return s_drivers[i];
    }
    return NULL;
}

/* ----- handle table ------------------------------------------------------ */

static duneos_devfd_t    s_fds[DEVFS_MAX_FDS];
static osal_mutex_t      s_lock;

static int fd_alloc(const duneos_dev_driver_t *drv, int oflags)
{
    for (int i = 0; i < DEVFS_MAX_FDS; i++) {
        if (!s_fds[i].open) {
            memset(&s_fds[i], 0, sizeof(s_fds[i]));
            s_fds[i].open   = true;
            s_fds[i].oflags = oflags;
            s_fds[i].drv    = drv;
            return i;
        }
    }
    return -1;
}

static duneos_devfd_t *handle_get(int handle)
{
    if (handle < 0 || handle >= DEVFS_MAX_FDS || !s_fds[handle].open) return NULL;
    return &s_fds[handle];
}

/* A driver reports failure as -1 with errno set, or as -errno itself. */
static int failure(ssize_t rc)
{
    if (rc < -1) return (int)rc;
    return errno > 0 ? -errno : -EIO;
}

/* ----- backend members --------------------------------------------------- */

static int devfs_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx; (void)mode;

    /* path arrives as "/uart0", "/i2c-0", etc. — strip leading slash */
    const char *name = (*path == '/') ? path + 1 : path;

    const duneos_dev_driver_t *drv = driver_find(name);
    if (!drv) return -ENOENT;

    osal_mutex_lock(s_lock);
    int fd = fd_alloc(drv, flags);
    osal_mutex_unlock(s_lock);
    if (fd < 0) return -EMFILE;

    if (drv->open) {
        int rc = drv->open(&s_fds[fd], flags);
        if (rc < 0) {
            s_fds[fd].open = false;
            return failure(rc);
        }
    }
    return fd;
}

static const duneos_vfs_backend_t s_devfs_backend;

int duneos_dev_anon_open(const duneos_dev_driver_t *drv, int oflags,
                         const void *priv, size_t priv_len)
{
    if (priv_len > DUNEOS_DEV_PRIV_SIZE) return -EINVAL;

    osal_mutex_lock(s_lock);
    int handle = fd_alloc(drv, oflags);
    osal_mutex_unlock(s_lock);
    if (handle < 0) return -EMFILE;
    if (priv_len) memcpy(s_fds[handle].priv, priv, priv_len);

    duneos_vfs_target_t t = { .backend = &s_devfs_backend, .ctx = NULL, .handle = handle };
    int fd = duneos_vfs_fd_alloc(&duneos_vfs_get()->fds, &t);
    if (fd < 0) s_fds[handle].open = false;
    return fd;
}

static int devfs_close(void *ctx, int handle)
{
    (void)ctx;
    duneos_devfd_t *f = handle_get(handle);
    if (!f) return -EBADF;
    int rc = 0;
    if (f->drv->close) rc = f->drv->close(f);
    f->open = false;
    return rc < 0 ? failure(rc) : rc;
}

static const duneos_vfs_backend_t s_devfs_backend;

static bool handle_match(int handle, void *ctx)
{
    return &s_fds[handle] == (const duneos_devfd_t *)ctx;
}

/* A blocking read of a driver that reports readiness waits here, on the same
 * native queue as select(), before the driver is asked (ADR 060, 062). The task
 * is then in a wait a stop request can wake, so it leaves at the wrapper's safe
 * point instead of being deleted inside a driver's own semaphore. 0: go ahead
 * and read (data is there, or no waiter can be had and the driver blocks as it
 * always did). -EINTR: a stop is pending; no data is returned. */
static int devfs_wait_readable(duneos_devfd_t *f, int handle)
{
    if (f->drv->readable(f)) return 0;

    duneos_vfs_t *v = duneos_vfs_get();
    if (!v->waits_ready) return 0;

    uint64_t fds = duneos_vfs_fd_mask(&v->fds, &s_devfs_backend, handle_match,
                                      &s_fds[handle], false);
    if (!fds) return 0;

    duneos_vfs_wait_set_t watch = { 0 };
    watch.mask[0] = fds;
    int idx = duneos_vfs_wait_begin(&v->waits, osal_task_current(), &watch);
    if (idx < 0) return 0;

    int rc = 0;
    duneos_vfs_wait_set_t unused;
    for (;;) {
        /* Cleared before the check: a notify between the two is kept. */
        duneos_vfs_wait_rearm(&v->waits, idx);
        if (f->drv->readable(f)) break;
        /* A request made before the waiter existed woke nobody. */
        if (duneos_supervisor_stop_pending() ||
            duneos_vfs_wait_block(&v->waits, idx, OSAL_WAIT_FOREVER, &unused) < 0) {
            rc = -EINTR;
            break;
        }
    }
    duneos_vfs_wait_end(&v->waits, idx);
    return rc;
}

static ssize_t devfs_read(void *ctx, int handle, void *buf, size_t len)
{
    (void)ctx;
    duneos_devfd_t *f = handle_get(handle);
    if (!f || !f->drv->read) return -EBADF;
    if (f->drv->readable && !(f->oflags & O_NONBLOCK)) {
        int w = devfs_wait_readable(f, handle);
        if (w < 0) return w;
    }
    /* The backend sets .waits, so the dispatcher opened no section. A driver with a
     * readiness hook has waited above, outside any; every read from here takes a lock
     * the driver owns or writes into the caller's buffer (uart, i2c, dsp capture, the
     * data of an event queue), and is bounded, so it runs in a section. Only a driver
     * that waits for a peer without owning anything, and cannot end the wait at a
     * stop, sets read_waits and reads outside one. */
    bool sec = !f->drv->read_waits &&
               duneos_vfs_section_begin(&s_devfs_backend, false);
    ssize_t rc = f->drv->read(f, buf, len);
    duneos_vfs_section_end(sec);
    return rc < 0 ? failure(rc) : rc;
}

static ssize_t devfs_write(void *ctx, int handle, const void *buf, size_t len)
{
    (void)ctx;
    duneos_devfd_t *f = handle_get(handle);
    if (!f || !f->drv->write) return -EBADF;
    bool sec = !f->drv->write_waits &&
               duneos_vfs_section_begin(&s_devfs_backend, false);
    ssize_t rc = f->drv->write(f, buf, len);
    duneos_vfs_section_end(sec);
    return rc < 0 ? failure(rc) : rc;
}

static off_t devfs_lseek(void *ctx, int handle, off_t offset, int whence)
{
    (void)ctx;
    duneos_devfd_t *f = handle_get(handle);
    if (!f) return -EBADF;
    if (!f->drv->lseek) return -ESPIPE;
    off_t rc = f->drv->lseek(f, offset, whence);
    return rc < 0 ? (off_t)failure((ssize_t)rc) : rc;
}

static int devfs_ioctl(void *ctx, int handle, int cmd, void *arg)
{
    (void)ctx;
    duneos_devfd_t *f = handle_get(handle);
    if (!f) return -EBADF;
    if (!f->drv->ioctl) return -ENOTTY;
    int rc = f->drv->ioctl(f, cmd, arg);
    return rc < 0 ? failure(rc) : rc;
}

static int devfs_fcntl(void *ctx, int handle, int cmd, int arg)
{
    (void)ctx;
    duneos_devfd_t *f = handle_get(handle);
    if (!f) return -EBADF;
    switch (cmd) {
    case F_GETFL: return f->oflags;
    case F_SETFL:
        f->oflags = (f->oflags & ~O_NONBLOCK) | (arg & O_NONBLOCK);
        return 0;
    default: return -EINVAL;
    }
}

static int devfs_fstat(void *ctx, int handle, struct stat *st)
{
    (void)ctx;
    if (!handle_get(handle)) return -EBADF;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFCHR | 0666;
    return 0;
}

static int devfs_stat(void *ctx, const char *path, struct stat *st)
{
    (void)ctx;
    const char *name = (*path == '/') ? path + 1 : path;
    memset(st, 0, sizeof(*st));
    if (name[0] == '\0') {                /* the mount root "/dev" itself */
        st->st_mode = S_IFDIR | 0777;
        return 0;
    }
    if (!driver_find(name)) return -ENOENT;
    st->st_mode = S_IFCHR | 0666;
    return 0;
}

/* Readiness the wait queues ask for (ADR 062, decision 5). Read follows the
 * driver's `readable` callback, a driver without one is always readable; a
 * device that writes is always writable, its write being synchronous; nothing
 * is ever exceptional. */
static int devfs_poll(void *ctx, int handle, uint32_t kinds)
{
    (void)ctx;
    duneos_devfd_t *f = handle_get(handle);
    if (!f) return (int)kinds;   /* an error is "ready": the caller's next call fails */

    uint32_t ready = 0;
    if ((kinds & DUNEOS_VFS_WAIT_READ) && (!f->drv->readable || f->drv->readable(f)))
        ready |= DUNEOS_VFS_WAIT_READ;
    if ((kinds & DUNEOS_VFS_WAIT_WRITE) && f->drv->write)
        ready |= DUNEOS_VFS_WAIT_WRITE;
    return (int)ready;
}

/* ----- directory listing (uses driver registry as source of truth) -------- */

typedef struct {
    int idx;
} devfs_dir_t;

static void *devfs_opendir(void *ctx, const char *name, int *err)
{
    (void)ctx; (void)name;
    devfs_dir_t *d = calloc(1, sizeof(devfs_dir_t));
    if (!d) *err = ENOMEM;
    return d;
}

static struct dirent *devfs_readdir(void *ctx, void *pdir)
{
    (void)ctx;
    devfs_dir_t *d = pdir;
    if (d->idx >= s_driver_count) return NULL;
    static struct dirent ent;
    memset(&ent, 0, sizeof(ent));
    ent.d_type = DT_CHR;
    strncpy(ent.d_name, s_drivers[d->idx++]->name, sizeof(ent.d_name) - 1);
    return &ent;
}

static int devfs_closedir(void *ctx, void *pdir)
{
    (void)ctx;
    free(pdir);
    return 0;
}

static const duneos_vfs_backend_t s_devfs_backend = {
    .name     = "devfs",
    .waits    = true,
    .open     = devfs_open,
    .close    = devfs_close,
    .read     = devfs_read,
    .write    = devfs_write,
    .lseek    = devfs_lseek,
    .fstat    = devfs_fstat,
    .ioctl    = devfs_ioctl,
    .fcntl    = devfs_fcntl,
    .poll     = devfs_poll,
    .stat     = devfs_stat,
    .opendir  = devfs_opendir,
    .readdir  = devfs_readdir,
    .closedir = devfs_closedir,
};

/* ----- driver auto-registration (Phase 24.9) ------------------------------ */
/*
 * Each driver file drops one DUNEOS_DRIVER_REGISTER(prio, fn) at file scope.
 * The macro emits a GCC constructor that records (prio, fn, name) into the
 * static registry below before app_main() runs. At mount time we sort by
 * priority and call each init.
 *
 * USB MSC + USB CDC are NOT in the registry — they have a different init
 * phase (drv_usb_preinit runs BEFORE the VFS mounts, from vfs.c). They
 * stay manually wired below.
 */
#include "duneos/driver_init.h"

#define DUNEOS_MAX_REGISTERED_DRIVERS 32

typedef struct {
    int                   prio;
    duneos_driver_init_fn init;
    const char           *name;
} driver_record_t;

static driver_record_t s_registry[DUNEOS_MAX_REGISTERED_DRIVERS];
static int             s_registry_count = 0;

void _duneos_driver_record(int prio, duneos_driver_init_fn init, const char *name)
{
    /* Runs from a constructor, before app_main. No FreeRTOS primitives
     * used — pure static array append. Single-threaded at this stage. */
    if (s_registry_count >= DUNEOS_MAX_REGISTERED_DRIVERS) {
        /* No klog here — klog isn't initialised at constructor time. The
         * runtime check at run_init() time will flag it. */
        return;
    }
    s_registry[s_registry_count].prio = prio;
    s_registry[s_registry_count].init = init;
    s_registry[s_registry_count].name = name;
    s_registry_count++;
}

void duneos_drivers_run_init(void)
{
    if (s_registry_count == 0) {
        klog_w(TAG, "driver registry is empty");
        return;
    }
    if (s_registry_count >= DUNEOS_MAX_REGISTERED_DRIVERS) {
        klog_e(TAG, "driver registry overflowed (>=%d) — some drivers may be missing",
               DUNEOS_MAX_REGISTERED_DRIVERS);
    }

    /* Insertion sort by priority — stable, in-place, O(n²) but n < 32. */
    for (int i = 1; i < s_registry_count; i++) {
        driver_record_t key = s_registry[i];
        int j = i - 1;
        while (j >= 0 && s_registry[j].prio > key.prio) {
            s_registry[j + 1] = s_registry[j];
            j--;
        }
        s_registry[j + 1] = key;
    }

    klog_i(TAG, "registering %d driver(s)", s_registry_count);
    for (int i = 0; i < s_registry_count; i++) {
        klog_d(TAG, "  [prio %d] %s", s_registry[i].prio, s_registry[i].name);
        s_registry[i].init();
    }
}

/* /sys and /proc (vfs/vfs_pseudo.c). */
extern int duneos_vfs_mount_pseudofs(void);

/* USB stays manually wired — different init phase from the registry above. */
#ifdef CONFIG_DUNEOS_DRV_USB_MSC
extern void drv_usb_register(void);
#endif
#if defined(CONFIG_DUNEOS_DRV_USB_CDC) && !defined(CONFIG_ESP_CONSOLE_USB_CDC)
extern void drv_usb_cdc_register(void);
#endif

/* ----- readiness notify (drivers) ------------------------------------------ */
/*
 * A driver that gained data calls duneos_dev_select_notify(): every fd of the
 * native table that names one of its handles is marked readable in the waiters
 * watching it, and those waiters wake. Nothing is allocated, so the _isr form
 * is safe from any interrupt (RAM-02).
 */

static bool notify_match(int handle, void *ctx)
{
    return s_fds[handle].open && s_fds[handle].drv == (const duneos_dev_driver_t *)ctx;
}

void duneos_dev_select_notify(const duneos_dev_driver_t *drv)
{
    duneos_vfs_notify(duneos_vfs_get(), &s_devfs_backend, notify_match, (void *)drv,
                      DUNEOS_VFS_WAIT_READ);
}

void duneos_dev_select_notify_isr(const duneos_dev_driver_t *drv, int *woken)
{
    bool w = false;
    duneos_vfs_notify_isr(duneos_vfs_get(), &s_devfs_backend, notify_match, (void *)drv,
                          DUNEOS_VFS_WAIT_READ, &w);
    if (woken) *woken = w ? 1 : 0;
}

/* ----- mount ------------------------------------------------------------- */

int duneos_vfs_mount_dev(void)
{
    s_lock = osal_mutex_create();
    if (!s_lock) return -ENOMEM;

    int err = duneos_vfs_waits_init(duneos_vfs_get());
    if (err == 0) err = duneos_vfs_mount_native("/dev", &s_devfs_backend, NULL);
    if (err < 0) {
        klog_e(TAG, "mount /dev: %d", err);
        osal_mutex_destroy(s_lock);
        return err;
    }

    /* Phase 24.9: walk the registry built by GCC constructors at boot.
     * Each driver's DUNEOS_DRIVER_REGISTER macro put itself in the list;
     * we sort by priority and call each init. */
    duneos_drivers_run_init();

    /* After the drivers: a driver that owns a /sys attribute registers it at init. */
    (void)duneos_vfs_mount_pseudofs();

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
    /* TinyUSB is already running (drv_usb_preinit in vfs.c); register the SD card
     * as the MSC storage backend now that duneos_vfs_get_sd_card() is valid. */
    drv_usb_register();
#endif
#if defined(CONFIG_DUNEOS_DRV_USB_CDC) && !defined(CONFIG_ESP_CONSOLE_USB_CDC)
    /* Register /dev/ttyGS0 as a devfs node. Skipped when the ESP console owns
     * CDC I/O — it registers its own handler. */
    drv_usb_cdc_register();
#endif

    klog_i(TAG, "/dev ready (%d devices)", s_driver_count);
    return 0;
}
