#include "vfs_procfmt.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int done(int len, size_t n)
{
    return len < 0 || (size_t)len >= n ? -EIO : len;
}

static unsigned long kb(uint32_t bytes)
{
    return ((unsigned long)bytes + 1023ul) / 1024ul;
}

int procfmt_meminfo(unsigned idx, const procfmt_mem_t *m, char *buf, size_t n)
{
    switch (idx) {
    case 0: return done(snprintf(buf, n, "MemTotal:     %8lu kB\n", kb(m->total)), n);
    case 1: return done(snprintf(buf, n, "MemFree:      %8lu kB\n", kb(m->free)), n);
    case 2: return done(snprintf(buf, n, "MemAvailable: %8lu kB\n", kb(m->free)), n);
    case 3: return done(snprintf(buf, n, "MemLargest:   %8lu kB\n", kb(m->largest)), n);
    case 4: return done(snprintf(buf, n, "MemMinFree:   %8lu kB\n", kb(m->min_free)), n);
    case 5:
        if (!m->ext_total) return 0;
        return done(snprintf(buf, n, "ExtTotal:     %8lu kB\n", kb(m->ext_total)), n);
    case 6:
        if (!m->ext_total) return 0;
        return done(snprintf(buf, n, "ExtFree:      %8lu kB\n", kb(m->ext_free)), n);
    default:
        return 0;
    }
}

int procfmt_mounts(const char *dir, const char *backend, char *buf, size_t n)
{
    const char *type = strcmp(backend, "fatfs") == 0 ? "vfat" : backend;
    return done(snprintf(buf, n, "%s %s %s rw 0 0\n", type, dir, type), n);
}

int procfmt_route_header(char *buf, size_t n)
{
    return done(snprintf(buf, n,
                         "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\t"
                         "MTU\tWindow\tIRTT\n"), n);
}

int procfmt_route_row(const char *iface, uint32_t dst, uint32_t gw, unsigned flags,
                      uint32_t metric, uint32_t mask, char *buf, size_t n)
{
    return done(snprintf(buf, n, "%s\t%08X\t%08X\t%04X\t0\t0\t%u\t%08X\t0\t0\t0\n", iface,
                         (unsigned)dst, (unsigned)gw, flags, (unsigned)metric, (unsigned)mask),
                n);
}

int procfmt_status(unsigned idx, const procfmt_status_t *s, char *buf, size_t n)
{
    switch (idx) {
    case 0: return done(snprintf(buf, n, "Name:\t%s\n", s->name), n);
    case 1: return done(snprintf(buf, n, "State:\t%s\n",
                                 s->running ? "S (sleeping)" : "T (stopped)"), n);
    case 2: return done(snprintf(buf, n, "Pid:\t%d\n", s->pid), n);
    case 3: return done(snprintf(buf, n, "VmData:\t%lu kB\n", kb(s->data_bytes)), n);
    case 4: return done(snprintf(buf, n, "VmStk:\t%lu kB\n", kb(s->stack_bytes)), n);
    case 5: return done(snprintf(buf, n, "VmHeap:\t%lu kB\n", kb(s->heap_bytes)), n);
    case 6: return done(snprintf(buf, n, "StkUsed:\t%lu kB\n", kb(s->stack_used_bytes)), n);
    case 7: return done(snprintf(buf, n, "HeapUsed:\t%lu kB\n", kb(s->heap_used_bytes)), n);
    case 8: return done(snprintf(buf, n, "Restarts:\t%u\n", (unsigned)s->restarts), n);
    default: return 0;
    }
}
