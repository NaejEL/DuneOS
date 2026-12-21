/*
 * Network memory ledger, runtime tier — see duneos/netmem.h.
 *
 * One static record (the published file's own bytes) and one mutex: a few
 * hundred bytes of internal DRAM, charged to nothing else. A change and the write
 * that publishes it happen under the same mutex, so two tasks cannot publish a
 * torn record, and the last write is the newest record. The mutex is made at boot
 * by netmem_create(); before that (and in a context with none) the record is
 * touched by one task. The file is rewritten in place, never truncated: with WiFi
 * up, tmpfs keeps only a file's first chunk across O_TRUNC (ADR 034 addendum).
 */

#include "duneos/netmem.h"

#include "duneos/klog.h"
#include "duneos/osal.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef NETMEM_LWIPSTATS
#include "lwipstats.h"
#endif

#ifdef NETMEM_BRINGUP_PROBE
#include "duneos/hal_heap.h"
#endif

#define TAG "duneos/netmem"

#ifndef NETMEM_FILE
#define NETMEM_FILE AMBIENT_NETMEM_PATH
#endif

static netmem_record_t s_rec = { .magic = NETMEM_MAGIC };
static osal_mutex_t s_lock;

static void rec_lock(void)
{
    if (s_lock) osal_mutex_lock(s_lock);
}

static void rec_unlock(void)
{
    if (s_lock) osal_mutex_unlock(s_lock);
}

static uint32_t internal_free(size_t *largest)
{
    osal_mem_info_t mem;
    osal_mem_info(OSAL_MEM_INTERNAL, &mem);
    if (largest) *largest = mem.largest_free;
    return (uint32_t)mem.total_free;
}

/* Called with the record locked. */
static void publish(void)
{
#ifdef NETMEM_LWIPSTATS
    lwipstats_publish();
#endif
    int fd = open(NETMEM_FILE, O_WRONLY);
    if (fd < 0) return;
    ssize_t n = write(fd, &s_rec, sizeof(s_rec));
    (void)n;
    close(fd);
}

netmem_mark_t netmem_begin(void)
{
    netmem_mark_t m = { .free = internal_free(NULL) };
#ifdef NETMEM_BRINGUP_PROBE
    size_t largest;
    internal_free(&largest);
    m.largest = (uint32_t)largest;
    (void)hal_heap_largest_alloc_take();
#endif
    return m;
}

void netmem_end(netmem_step_t step, const char *ifname, netmem_mark_t mark)
{
    size_t largest;
    uint32_t after = internal_free(&largest);

    netmem_entry_t e;
    memset(&e, 0, sizeof(e));
    e.step          = (uint8_t)step;
    e.free_before   = mark.free;
    e.free_after    = after;
    e.largest_after = (uint32_t)largest;
    if (ifname) strncpy(e.ifname, ifname, sizeof(e.ifname) - 1u);

    rec_lock();
    if (s_rec.count == NETMEM_ENTRIES) {
        memmove(&s_rec.entries[0], &s_rec.entries[1],
                (NETMEM_ENTRIES - 1u) * sizeof(netmem_entry_t));
        s_rec.count--;
    }
    s_rec.entries[s_rec.count++] = e;
    s_rec.total++;
    publish();
    rec_unlock();

#ifdef NETMEM_BRINGUP_PROBE
    klog_i(TAG, "bring-up step %u %s: largest single allocation %u B, largest free block %u -> %u B",
           (unsigned)step, e.ifname, (unsigned)hal_heap_largest_alloc_take(),
           (unsigned)mark.largest, (unsigned)largest);
#endif
    klog_d(TAG, "step %u %s: internal free %u -> %u (%+d), largest %u",
           (unsigned)step, e.ifname, (unsigned)mark.free, (unsigned)after,
           (int)((int64_t)after - (int64_t)mark.free), (unsigned)largest);
}

void netmem_socket_event(int delta)
{
    rec_lock();
    if (delta > 0) {
        if (s_rec.sockets_open < UINT16_MAX) s_rec.sockets_open++;
        if (s_rec.sockets_open > s_rec.sockets_peak) s_rec.sockets_peak = s_rec.sockets_open;
    } else if (s_rec.sockets_open > 0) {
        s_rec.sockets_open--;
    }
    publish();
    rec_unlock();
}

int netmem_create(void)
{
    if (!s_lock) s_lock = osal_mutex_create();
    mkdir(AMBIENT_STATE_DIR, 0755);
    rec_lock();
#ifdef NETMEM_LWIPSTATS
    int srv = lwipstats_create();
    if (srv != 0) klog_w(TAG, "cannot create %s: %d", AMBIENT_LWIPSTATS_PATH, srv);
#endif
    int fd = open(NETMEM_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int err = fd < 0 ? -errno : 0;
    ssize_t n = fd < 0 ? -1 : write(fd, &s_rec, sizeof(s_rec));
    if (fd >= 0) close(fd);
    rec_unlock();
    if (err) return err;
    return n == (ssize_t)sizeof(s_rec) ? 0 : -EIO;
}

const netmem_record_t *netmem_record(void)
{
    return &s_rec;
}

#ifndef NETMEM_HOST
#include "duneos/driver_init.h"

static void netmem_driver_init(void)
{
    int rc = netmem_create();
    if (rc != 0) klog_w(TAG, "cannot create %s: %d", NETMEM_FILE, rc);
}

DUNEOS_DRIVER_REGISTER(5, netmem_driver_init);
#endif
