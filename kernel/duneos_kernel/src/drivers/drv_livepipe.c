/*
 * drv_livepipe — /dev/livepipe, a bounded one-reader byte pipe for a live record stream.
 *
 * A writer (an app that records, one write() per record line) never blocks: when the ring is
 * full the oldest whole records are dropped and counted, and the reader sees "# gap <n>" before
 * the next data. The reader blocks while the ring is empty and is poll()-able. With no reader the
 * ring just keeps the latest records. The ring costs nothing until the node is opened: it is
 * allocated at the first open and freed at the last close.
 */

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/osal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#define LIVEPIPE_BYTES  2048
#define LIVEPIPE_WAIT_MS 200

static uint8_t        *s_buf;
static size_t          s_head, s_len;
static uint32_t        s_dropped;
static int             s_opens;
static osal_sem_t      s_sem;
static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;

static const duneos_dev_driver_t s_drv_livepipe;

/* The oldest record goes: up to and including its newline, or everything when it has none. */
static void drop_oldest(void)
{
    size_t n = 0;
    while (n < s_len && s_buf[(s_head + n) % LIVEPIPE_BYTES] != '\n') n++;
    if (n < s_len) n++;
    s_head = (s_head + n) % LIVEPIPE_BYTES;
    s_len -= n;
    s_dropped++;
}

static int livepipe_open(duneos_devfd_t *fd, int flags)
{
    (void)fd; (void)flags;
    uint8_t *mem = osal_mem_alloc(LIVEPIPE_BYTES, OSAL_MEM_INTERNAL);
    osal_sem_t sem = osal_sem_create_binary();
    osal_critical_enter(&s_mux);
    bool first = s_opens == 0;
    if (first && mem && sem) {
        s_buf = mem;
        s_sem = sem;
        s_head = s_len = 0;
        s_dropped = 0;
        mem = NULL;
        sem = NULL;
    }
    bool ok = s_buf != NULL;
    if (ok) s_opens++;
    osal_critical_exit(&s_mux);
    if (mem) osal_mem_free(mem);
    if (sem) osal_sem_destroy(sem);
    return ok ? 0 : -ENOMEM;
}

static int livepipe_close(duneos_devfd_t *fd)
{
    (void)fd;
    osal_critical_enter(&s_mux);
    uint8_t *mem = NULL;
    osal_sem_t sem = NULL;
    if (s_opens > 0 && --s_opens == 0) {
        mem = s_buf;
        sem = s_sem;
        s_buf = NULL;
        s_sem = NULL;
    }
    osal_critical_exit(&s_mux);
    if (mem) osal_mem_free(mem);
    if (sem) osal_sem_destroy(sem);
    return 0;
}

static ssize_t livepipe_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd;
    if (!buf) return -1;
    const uint8_t *p = buf;
    osal_sem_t wake = NULL;
    osal_critical_enter(&s_mux);
    if (s_buf && len) {
        if (len > LIVEPIPE_BYTES) {
            s_dropped++;
        } else {
            while (LIVEPIPE_BYTES - s_len < len) drop_oldest();
            for (size_t i = 0; i < len; i++) s_buf[(s_head + s_len + i) % LIVEPIPE_BYTES] = p[i];
            s_len += len;
            wake = s_sem;
        }
    }
    osal_critical_exit(&s_mux);
    if (wake) {
        osal_sem_give(wake);
        duneos_dev_select_notify(&s_drv_livepipe);
    }
    return (ssize_t)len;
}

static ssize_t livepipe_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    if (!buf || len == 0) return 0;
    for (;;) {
        osal_sem_t sem;
        char gap[24];
        size_t gn = 0;
        osal_critical_enter(&s_mux);
        sem = s_sem;
        if (s_dropped && len >= sizeof(gap)) {
            gn = (size_t)snprintf(gap, sizeof(gap), "# gap %u\n", (unsigned)s_dropped);
            s_dropped = 0;
        }
        size_t n = s_len < len - gn ? s_len : len - gn;
        memcpy(buf, gap, gn);
        for (size_t i = 0; i < n; i++) ((uint8_t *)buf)[gn + i] = s_buf[(s_head + i) % LIVEPIPE_BYTES];
        s_head = (s_head + n) % LIVEPIPE_BYTES;
        s_len -= n;
        osal_critical_exit(&s_mux);
        if (gn + n) return (ssize_t)(gn + n);
        if (fd->oflags & O_NONBLOCK) {
            errno = EAGAIN;
            return -1;
        }
        (void)osal_sem_take(sem, LIVEPIPE_WAIT_MS);
    }
}

static bool livepipe_readable(duneos_devfd_t *fd)
{
    (void)fd;
    osal_critical_enter(&s_mux);
    bool r = s_len > 0 || s_dropped > 0;
    osal_critical_exit(&s_mux);
    return r;
}

static const duneos_dev_driver_t s_drv_livepipe = {
    .name     = "livepipe",
    .open     = livepipe_open,
    .close    = livepipe_close,
    .read     = livepipe_read,
    .write    = livepipe_write,
    .readable = livepipe_readable,
};

void drv_livepipe_register(void)
{
    duneos_dev_register(&s_drv_livepipe);
}

DUNEOS_DRIVER_REGISTER(5, drv_livepipe_register);
