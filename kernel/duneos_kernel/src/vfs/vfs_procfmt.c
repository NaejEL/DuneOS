#include "vfs_procfmt.h"

#include <errno.h>
#include <stdbool.h>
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

typedef struct { const char *key; uint32_t bytes; bool shown; } mem_row_t;


enum { MEM_ROWS_MAX = 32 };

static unsigned mem_rows(const procfmt_mem_t *m, mem_row_t *out)
{
    const bool has_iram  = m->pool_iram_size != 0;
    const bool has_arena = m->arena_size != 0;
    const bool has_boot  = m->entry_free != 0 && m->kernel_free != 0;
    const bool has_ext   = m->ext_total != 0;
    const bool has_stack = m->stack_total != 0;
    const mem_row_t rows[] = {
        { "MemTotal:",        m->total,          true },
        { "MemFree:",         m->free,           true },
        { "MemAvailable:",    m->free,           true },
        { "MemLargest:",      m->largest,        true },
        { "MemMinFree:",      m->min_free,       true },
        { "ExecFree:",        m->exec_free,      true },
        { "ExecLargest:",     m->exec_largest,   true },
        { "DmaFree:",         m->dma_free,       true },
        { "DmaLargest:",      m->dma_largest,    true },
        { "ExecPoolSize:",    m->pool_size,      true },
        { "ExecPoolUsed:",    m->pool_used,      true },
        { "ExecPoolIramSize:", m->pool_iram_size, has_iram },
        { "ExecPoolIramUsed:", m->pool_iram_used, has_iram },
        { "ArenaSize:",       m->arena_size,     has_arena },
        { "ArenaFree:",       m->arena_free,     has_arena },
        { "ArenaLargest:",    m->arena_largest,  has_arena },
        { "BootEntryFree:",   m->entry_free,     has_boot },
        { "BootKernelFree:",  m->kernel_free,    has_boot },
        { "ExtTotal:",        m->ext_total,      has_ext },
        { "ExtFree:",         m->ext_free,       has_ext },
        { "ExtLargest:",      m->ext_largest,    has_ext },
        { "BootStackTotal:",  m->stack_total,    has_stack },
        { "BootStackPeak:",   m->stack_peak,     has_stack },
        { "MemFreeBytes:",    m->free,           true },
    };
    unsigned seen = 0;
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
        if (rows[i].shown) out[seen++] = rows[i];
    return seen;
}

unsigned procfmt_meminfo_rows(const procfmt_mem_t *m)
{
    mem_row_t rows[MEM_ROWS_MAX];
    return mem_rows(m, rows);
}

int procfmt_meminfo(unsigned idx, const procfmt_mem_t *m, char *buf, size_t n)
{
    mem_row_t rows[MEM_ROWS_MAX];
    if (idx >= mem_rows(m, rows)) return 0;
    const mem_row_t *r = &rows[idx];
    if (strncmp(r->key, "BootStack", 9) == 0 || strcmp(r->key, "MemFreeBytes:") == 0)
        return done(snprintf(buf, n, "%-16s%6lu B\n", r->key, (unsigned long)r->bytes), n);
    return done(snprintf(buf, n, "%-14s%8lu kB\n", r->key, kb(r->bytes)), n);
}

static const char *const k_net_steps[PROCFMT_NET_STEPS] = {
    "driver init", "lwip start", "attach", "associated", "link up", "addressed", "down",
    "disconnected", "driver deinit", "detach",
};

int procfmt_netstep(const char *ifname, unsigned step, uint32_t before, uint32_t after,
                    uint32_t largest, char *buf, size_t n)
{
    long delta = (long)((int64_t)after - (int64_t)before);
    return done(snprintf(buf, n, "NetStep:   %-6s %-13s free %6u -> %6u (%+ld) largest %6u\n",
                         ifname && ifname[0] ? ifname : "-",
                         step < PROCFMT_NET_STEPS ? k_net_steps[step] : "?",
                         (unsigned)before, (unsigned)after, delta, (unsigned)largest), n);
}

int procfmt_netsockets(unsigned open, unsigned peak, char *buf, size_t n)
{
    return done(snprintf(buf, n, "NetSockets: open %u peak %u\n", open, peak), n);
}

int procfmt_mounts(const char *dev, const char *dir, const char *backend, char *buf, size_t n)
{
    const char *type = strcmp(backend, "fatfs") == 0 ? "vfat" : backend;
    return done(snprintf(buf, n, "%s %s %s rw 0 0\n", dev ? dev : type, dir, type), n);
}

int procfmt_mtd(unsigned idx, uint32_t size, const char *name, char *buf, size_t n)
{
    return done(snprintf(buf, n, "mtd%u: %08lx %08lx \"%s\"\n", idx, (unsigned long)size, 4096ul, name), n);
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
