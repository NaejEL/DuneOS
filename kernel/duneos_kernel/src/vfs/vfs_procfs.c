/*
 * /proc: the kernel's state as text, in Linux's names and layouts (ADR 084). The text is
 * vfs_procfmt.c; this file only reads the kernel state it formats.
 */

#include "vfs_procfs.h"

#include "vfs_attrfs.h"
#include "vfs_procfmt.h"

#include "board_config.h"
#include "duneos/meminfo.h"
#include "duneos/supervisor.h"
#include "duneos/vfs_posix.h"

#include "duneos/ambient.h"

#ifdef CONFIG_DUNEOS_NET
#include "duneos/netdev.h"
#include "duneos/netmem.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>

enum { F_MEMINFO = 1, F_MOUNTS, F_ROUTE, F_STATUS, F_MTD };

static const attrfs_node_t s_nodes[] = {
    { "",          ATTRFS_DIR,  0, 0,         0 },
    { "meminfo",   ATTRFS_FILE, 0, F_MEMINFO, 0 },
    { "mounts",    ATTRFS_FILE, 0, F_MOUNTS,  0 },
#ifdef DUNEOS_MTD_PARTS
    { "mtd",       ATTRFS_FILE, 0, F_MTD,     0 },
#endif
    { "net",       ATTRFS_DIR,  0, 0,         0 },
    { "net/route", ATTRFS_FILE, 0, F_ROUTE,   0 },
};

static const attrfs_node_t s_pid_nodes[] = {
    { "status", ATTRFS_FILE, 0, F_STATUS, 0 },
};

/* The boot stack mark is published once, at the end of boot (ambient.h); once read it is
 * kept, so the 25 lines of a `cat` do not open the file 25 times. */
static void boot_stack_mark(procfmt_mem_t *f)
{
    static ambient_stack_t s_mark;
    if (s_mark.total == 0) {
        ambient_stack_t st;
        int fd = open(AMBIENT_STACK_PATH, O_RDONLY);
        if (fd < 0) return;
        ssize_t got = read(fd, &st, sizeof(st));
        close(fd);
        if (got != (ssize_t)sizeof(st) || st.total == 0 || st.peak > st.total) return;
        s_mark = st;
    }
    f->stack_total = s_mark.total;
    f->stack_peak  = s_mark.peak;
}

#ifdef CONFIG_DUNEOS_NET
/* The network ledger follows the memory keys: one NetStep per recorded step, oldest first,
 * then the socket counts. */
static int netmem_line(unsigned idx, char *buf, size_t n)
{
    const netmem_record_t *r = netmem_record();
    if (r->count > NETMEM_ENTRIES) return 0;
    if (idx < r->count) {
        const netmem_entry_t *e = &r->entries[idx];
        char ifname[NETMEM_IFNAME_MAX + 1];
        memcpy(ifname, e->ifname, NETMEM_IFNAME_MAX);
        ifname[NETMEM_IFNAME_MAX] = '\0';
        return procfmt_netstep(ifname, e->step, e->free_before, e->free_after, e->largest_after,
                               buf, n);
    }
    if (idx == r->count && r->total > 0) return procfmt_netsockets(r->sockets_open, r->sockets_peak, buf, n);
    return 0;
}
#endif

static int meminfo_line(unsigned idx, char *buf, size_t n)
{
    duneos_meminfo_t m;
    if (duneos_meminfo(&m) != 0) return -EIO;
    duneos_exec_split_t split = { 0, 0 };
    duneos_meminfo_exec_split(&split);
    procfmt_mem_t f = {
        .total = m.internal_total, .free = m.internal_free,
        .largest = m.internal_largest, .min_free = m.internal_min_free,
        .exec_free = m.exec_free, .exec_largest = m.exec_largest,
        .dma_free = m.dma_free, .dma_largest = m.dma_largest,
        .pool_size = m.exec_pool_size, .pool_used = m.exec_pool_used,
        .pool_iram_size = split.iram_size, .pool_iram_used = split.iram_used,
        .arena_size = m.arena_size, .arena_free = m.arena_free, .arena_largest = m.arena_largest,
        .entry_free = m.internal_entry_free, .kernel_free = m.internal_kernel_free,
        .ext_total = m.psram_total, .ext_free = m.psram_free, .ext_largest = m.psram_largest,
    };
    boot_stack_mark(&f);
    unsigned rows = procfmt_meminfo_rows(&f);
    if (idx < rows) return procfmt_meminfo(idx, &f, buf, n);
#ifdef CONFIG_DUNEOS_NET
    return netmem_line(idx - rows, buf, n);
#else
    return 0;
#endif
}

#ifdef DUNEOS_MTD_PARTS
static int mtd_line(unsigned idx, char *buf, size_t n)
{
#define MTD_ROW(i, name, offset, size) { (name), (size) },
    static const struct { const char *name; uint32_t size; } parts[] = { DUNEOS_MTD_PARTS(MTD_ROW) };
    if (idx == 0) return snprintf(buf, n, "dev:    size   erasesize  name\n");
    idx--;
    if (idx >= sizeof(parts) / sizeof(parts[0])) return 0;
    return procfmt_mtd(idx, parts[idx].size, parts[idx].name, buf, n);
}
#endif

/* The device a file system lives on, by the names Linux gives them. Names only: no program can
 * open one (ADR 055). NULL for a file system with no device, listed under its own type. */
static const char *mount_dev(const char *dir)
{
#define DEV_STR(x)  #x
#define DEV_MTD(i)  "/dev/mtdblock" DEV_STR(i)
#ifdef DUNEOS_MTD_SYSBIN
    if (strcmp(dir, "/") == 0) return DEV_MTD(DUNEOS_MTD_SYSBIN);
#endif
#ifdef DUNEOS_MTD_USERDATA
    if (strcmp(dir, "/data") == 0) return DEV_MTD(DUNEOS_MTD_USERDATA);
#endif
    return strcmp(dir, "/sd") == 0 ? "/dev/mmcblk0p1" : NULL;
}

static int mounts_line(unsigned idx, char *buf, size_t n)
{
    const duneos_vfs_mounts_t *t = &duneos_vfs_get()->mounts;
    unsigned seen = 0;
    for (int i = 0; i < t->count; i++) {
        /* ESP-IDF's console devices are mounts under /dev, not file systems. */
        if (strncmp(t->m[i].path, "/dev/", 5) == 0) continue;
        if (seen++ == idx)
            return procfmt_mounts(mount_dev(t->m[i].path), t->m[i].path, t->m[i].backend->name, buf, n);
    }
    return 0;
}

#ifdef CONFIG_DUNEOS_NET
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

/* A pid is the number getpid() answers in that app (ADR 066). A stopped service has none
 * and is not listed. */
static int status_line(int pid, unsigned idx, char *buf, size_t n)
{
    duneos_proc_info_t s;
    duneos_proc_mem_t  m;
    if (duneos_supervisor_pid_info(pid, &s, &m) != 0) return -ESRCH;
    procfmt_status_t st = {
        .name = s.name, .pid = s.pid, .running = s.active, .restarts = s.restart_count,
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
#ifdef DUNEOS_MTD_PARTS
    case F_MTD:     return mtd_line(idx, buf, n);
#endif
    case F_ROUTE:   return route_line(idx, buf, n);
    case F_STATUS:  return status_line(pid, idx, buf, n);
    default:        return -ENOENT;
    }
}

static bool pid_exists(int pid)
{
    duneos_proc_info_t s;
    duneos_proc_mem_t  m;
    return duneos_supervisor_pid_info(pid, &s, &m) == 0;
}

static const attrfs_def_t s_def = {
    .nodes      = s_nodes,
    .count      = sizeof(s_nodes) / sizeof(s_nodes[0]),
    .pid_nodes  = s_pid_nodes,
    .pid_count  = sizeof(s_pid_nodes) / sizeof(s_pid_nodes[0]),
    .line       = line,
    .pid_exists = pid_exists,
    .pid_next   = duneos_supervisor_next_pid,
};

static attrfs_t s_fs = { .def = &s_def };

attrfs_t *duneos_procfs_fs(void) { return &s_fs; }

const duneos_vfs_backend_t duneos_procfs_backend = ATTRFS_BACKEND("proc");
