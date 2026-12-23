/*
 * /proc: the kernel's state as text, in Linux's names and layouts (ADR 084). The text is
 * vfs_procfmt.c; this file only reads the kernel state it formats.
 */

#include "vfs_procfs.h"

#include "vfs_attrfs.h"
#include "vfs_procfmt.h"

#include "duneos/meminfo.h"
#include "duneos/supervisor.h"
#include "duneos/vfs_posix.h"

#ifdef CONFIG_DUNEOS_DRV_WIFI
#include "duneos/netdev.h"
#endif

#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum { F_MEMINFO = 1, F_MOUNTS, F_ROUTE, F_STATUS };

static const attrfs_node_t s_nodes[] = {
    { "",          ATTRFS_DIR,  0, 0,         0 },
    { "meminfo",   ATTRFS_FILE, 0, F_MEMINFO, 0 },
    { "mounts",    ATTRFS_FILE, 0, F_MOUNTS,  0 },
    { "net",       ATTRFS_DIR,  0, 0,         0 },
    { "net/route", ATTRFS_FILE, 0, F_ROUTE,   0 },
};

static const attrfs_node_t s_pid_nodes[] = {
    { "status", ATTRFS_FILE, 0, F_STATUS, 0 },
};

static int meminfo_line(unsigned idx, char *buf, size_t n)
{
    duneos_meminfo_t m;
    if (duneos_meminfo(&m) != 0) return -EIO;
    procfmt_mem_t f = {
        .total = m.internal_total, .free = m.internal_free,
        .largest = m.internal_largest, .min_free = m.internal_min_free,
        .ext_total = m.psram_total, .ext_free = m.psram_free,
    };
    return procfmt_meminfo(idx, &f, buf, n);
}

static int mounts_line(unsigned idx, char *buf, size_t n)
{
    const duneos_vfs_mounts_t *t = &duneos_vfs_get()->mounts;
    unsigned seen = 0;
    for (int i = 0; i < t->count; i++) {
        /* ESP-IDF's console devices are mounts under /dev, not file systems. */
        if (strncmp(t->m[i].path, "/dev/", 5) == 0) continue;
        if (seen++ == idx) return procfmt_mounts(t->m[i].path, t->m[i].backend->name, buf, n);
    }
    return 0;
}

#ifdef CONFIG_DUNEOS_DRV_WIFI
static int route_line(unsigned idx, char *buf, size_t n)
{
    if (idx == 0) return procfmt_route_header(buf, n);
    unsigned want = idx - 1;

    uint32_t gw  = 0;
    int      def = netdev_default(&gw);
    unsigned seen = 0;
    for (int h = 0; h < netdev_count(); h++) {
        netdev_info_t in;
        if (netdev_info(h, &in) != 0 || !in.ip || !in.carrier) continue;
        if (h == def && seen++ == want)
            return procfmt_route_row(in.name, 0, gw, PROCFMT_RTF_UP | PROCFMT_RTF_GATEWAY,
                                     in.metric, 0, buf, n);
        if (seen++ == want)
            return procfmt_route_row(in.name, in.ip & in.mask, 0, PROCFMT_RTF_UP,
                                     in.metric, in.mask, buf, n);
    }
    return 0;
}
#else
static int route_line(unsigned idx, char *buf, size_t n)
{
    return idx == 0 ? procfmt_route_header(buf, n) : 0;
}
#endif

/* A pid is a 1-based position in the supervisor's slot list: slots carry no number of
 * their own, and a service that is stopped keeps its place. */
#define PROC_SLOTS_MAX 16

static int slot_count(void)
{
    duneos_slot_info_t *all = calloc(PROC_SLOTS_MAX, sizeof(*all));
    if (!all) return 0;
    int n = duneos_supervisor_list_slots(all, PROC_SLOTS_MAX);
    free(all);
    return n;
}

static bool slot_at(int pid, duneos_slot_info_t *out, duneos_proc_mem_t *mem)
{
    if (pid < 1 || pid > PROC_SLOTS_MAX) return false;
    duneos_slot_info_t *all = calloc((size_t)pid, sizeof(*all));
    if (!all) return false;
    bool ok = duneos_supervisor_list_slots(all, pid) >= pid;
    if (ok) *out = all[pid - 1];
    free(all);
    if (!ok) return false;

    memset(mem, 0, sizeof(*mem));
    duneos_proc_mem_t *mems = calloc(PROC_SLOTS_MAX, sizeof(*mems));
    if (mems) {
        int cnt = duneos_supervisor_list_mem(mems, PROC_SLOTS_MAX);
        for (int i = 0; i < cnt; i++)
            if (strcmp(mems[i].name, out->name) == 0) *mem = mems[i];
        free(mems);
    }
    return true;
}

static int status_line(int pid, unsigned idx, char *buf, size_t n)
{
    duneos_slot_info_t s;
    duneos_proc_mem_t  m;
    if (!slot_at(pid, &s, &m)) return -ESRCH;
    procfmt_status_t st = {
        .name = s.name, .pid = pid, .running = s.active, .restarts = s.restart_count,
        .data_bytes = m.data_size, .stack_bytes = m.stack_size,
        .stack_used_bytes = m.stack_used, .heap_bytes = m.heap_size,
        .heap_used_bytes = m.heap_used,
    };
    return procfmt_status(idx, &st, buf, n);
}

static int line(uint8_t id, int pid, unsigned idx, char *buf, size_t n)
{
    switch (id) {
    case F_MEMINFO: return meminfo_line(idx, buf, n);
    case F_MOUNTS:  return mounts_line(idx, buf, n);
    case F_ROUTE:   return route_line(idx, buf, n);
    case F_STATUS:  return status_line(pid, idx, buf, n);
    default:        return -ENOENT;
    }
}

static bool pid_exists(int pid)
{
    duneos_slot_info_t s;
    duneos_proc_mem_t  m;
    return slot_at(pid, &s, &m);
}

static int pid_at(unsigned i)
{
    return (int)i < slot_count() ? (int)i + 1 : -1;
}

static const attrfs_def_t s_def = {
    .nodes      = s_nodes,
    .count      = sizeof(s_nodes) / sizeof(s_nodes[0]),
    .pid_nodes  = s_pid_nodes,
    .pid_count  = sizeof(s_pid_nodes) / sizeof(s_pid_nodes[0]),
    .line       = line,
    .pid_exists = pid_exists,
    .pid_at     = pid_at,
};

static attrfs_t s_fs = { .def = &s_def };

attrfs_t *duneos_procfs_fs(void) { return &s_fs; }

const duneos_vfs_backend_t duneos_procfs_backend = ATTRFS_BACKEND("proc");
