/*
 * The text of the process and memory files (vfs_procfmt.c), and the engine's one dynamic
 * shape, the <pid>/ directories (vfs_attrfs.c), over a fake process table.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "duneos/netmem.h"
#include "tassert.h"
#include "vfs_attrfs.h"
#include "vfs_procfmt.h"

static void test_meminfo(void)
{
    procfmt_mem_t m = { .total = 300 * 1024, .free = 100 * 1024 + 1, .largest = 64 * 1024,
                        .min_free = 40 * 1024 };
    char buf[96];
    CHECK(procfmt_meminfo(0, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemTotal:          300 kB\n");
    CHECK(procfmt_meminfo(1, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemFree:           101 kB\n");
    CHECK(procfmt_meminfo(2, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemAvailable:      101 kB\n");
    CHECK(procfmt_meminfo(3, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemLargest:         64 kB\n");
    CHECK(procfmt_meminfo(4, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemMinFree:         40 kB\n");
    CHECK(procfmt_meminfo(5, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ExecFree:            0 kB\n");
    /* No external RAM, no IRAM-only pool, no arena, no boot baselines: those keys are
     * left out and the numbering stays gapless, ending after ExecPoolUsed. */
    CHECK(procfmt_meminfo(10, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ExecPoolUsed:        0 kB\n");
    CHECK(procfmt_meminfo(11, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemFreeBytes:   102401 B\n");
    CHECK_INT(procfmt_meminfo(12, &m, buf, sizeof(buf)), 0);

    m.exec_free = 20 * 1024;
    m.exec_largest = 15 * 1024;
    m.pool_size = 60 * 1024;
    m.pool_used = 33 * 1024;
    m.pool_iram_size = 68 * 1024;
    m.pool_iram_used = 5 * 1024;
    m.arena_size = 48 * 1024;
    m.arena_free = 30 * 1024;
    m.arena_largest = 28 * 1024;
    m.entry_free = 250 * 1024;
    m.kernel_free = 200 * 1024;
    m.ext_total = 8192 * 1024;
    m.ext_free  = 4096 * 1024;
    m.ext_largest = 4000 * 1024;
    CHECK(procfmt_meminfo(5, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ExecFree:           20 kB\n");
    CHECK(procfmt_meminfo(11, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ExecPoolIramSize:      68 kB\n");
    CHECK(procfmt_meminfo(13, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ArenaSize:          48 kB\n");
    CHECK(procfmt_meminfo(16, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "BootEntryFree:     250 kB\n");
    CHECK(procfmt_meminfo(18, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ExtTotal:         8192 kB\n");
    CHECK(procfmt_meminfo(19, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ExtFree:          4096 kB\n");
    CHECK(procfmt_meminfo(20, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "ExtLargest:       4000 kB\n");
    CHECK(procfmt_meminfo(21, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemFreeBytes:   102401 B\n");
    CHECK_INT(procfmt_meminfo(22, &m, buf, sizeof(buf)), 0);
    CHECK(procfmt_meminfo(0, &m, buf, 8) < 0);

    /* The boot stack mark is in bytes, after the last memory key. */
    m.stack_total = 5632;
    m.stack_peak  = 4532;
    CHECK_INT(procfmt_meminfo_rows(&m), 24);
    CHECK(procfmt_meminfo(21, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "BootStackTotal:   5632 B\n");
    CHECK(procfmt_meminfo(22, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "BootStackPeak:    4532 B\n");
    CHECK(procfmt_meminfo(23, &m, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "MemFreeBytes:   102401 B\n");
    CHECK_INT(procfmt_meminfo(24, &m, buf, sizeof(buf)), 0);
    m.stack_total = 0;
    CHECK_INT(procfmt_meminfo_rows(&m), 22);
}

static void test_netmem_keys(void)
{
    char buf[128];
    CHECK_INT(PROCFMT_NET_STEPS, NETMEM_STEP_COUNT);
    CHECK(procfmt_netstep("wlan0", 3, 100000, 90000, 40000, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "NetStep:   wlan0  associated    free 100000 ->  90000 (-10000) largest  40000\n");
    CHECK(procfmt_netstep("", 0, 5, 9, 4, buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "NetStep:   -      driver init") != NULL);
    CHECK(procfmt_netstep("x", 99, 1, 1, 1, buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, " ? ") != NULL);
    CHECK(procfmt_netsockets(1, 3, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "NetSockets: open 1 peak 3\n");
    CHECK(procfmt_netstep("wlan0", 3, 1, 1, 1, buf, 8) < 0);
}

static void test_mounts(void)
{
    char buf[64];
    CHECK(procfmt_mounts("/dev/mmcblk0p1", "/sd", "fatfs", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "/dev/mmcblk0p1 /sd vfat rw 0 0\n");
    CHECK(procfmt_mounts("/dev/mtdblock3", "/", "littlefs", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "/dev/mtdblock3 / littlefs rw 0 0\n");
    CHECK(procfmt_mtd(3, 0x190000, "sysbin", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "mtd3: 00190000 00001000 \"sysbin\"\n");
    CHECK(procfmt_mounts(NULL, "/tmp", "tmpfs", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "tmpfs /tmp tmpfs rw 0 0\n");
}

static void test_status(void)
{
    procfmt_status_t s = { .name = "wifi_daemon", .pid = 3, .running = 1, .restarts = 2,
                           .data_bytes = 2048, .stack_bytes = 8192, .stack_used_bytes = 3000,
                           .heap_bytes = 0, .heap_used_bytes = 0 };
    char buf[64];
    CHECK(procfmt_status(0, &s, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "Name:\twifi_daemon\n");
    CHECK(procfmt_status(1, &s, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "State:\tS (sleeping)\n");
    CHECK(procfmt_status(2, &s, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "Pid:\t3\n");
    CHECK(procfmt_status(4, &s, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "VmStk:\t8 kB\n");
    s.running = 0;
    CHECK(procfmt_status(1, &s, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "State:\tT (stopped)\n");
    CHECK_INT(procfmt_status(9, &s, buf, sizeof(buf)), 0);
}

/* ----- the engine's <pid>/ directories ------------------------------------- */

enum { F_TOP = 1, F_STATUS };

static const attrfs_node_t s_nodes[] = {
    { "",     ATTRFS_DIR,  0, 0,     0 },
    { "top",  ATTRFS_FILE, 0, F_TOP, 0 },
};
static const attrfs_node_t s_pid_nodes[] = {
    { "status", ATTRFS_FILE, 0, F_STATUS, 0 },
};

#define LIVE_MAX 64
static int s_live[LIVE_MAX] = { 1, 2, 37 };
static int s_live_n         = 3;

static bool pid_exists(int pid)
{
    for (int i = 0; i < s_live_n; i++)
        if (s_live[i] == pid) return true;
    return false;
}

static int pid_next(int after)
{
    int best = -1;
    for (int i = 0; i < s_live_n; i++)
        if (s_live[i] > after && (best < 0 || s_live[i] < best)) best = s_live[i];
    return best;
}

static void live_set(const int *pids, int n)
{
    memcpy(s_live, pids, (size_t)n * sizeof(int));
    s_live_n = n;
}

static void live_add(int pid) { s_live[s_live_n++] = pid; }

static void live_del(int pid)
{
    for (int i = 0; i < s_live_n; i++)
        if (s_live[i] == pid) { s_live[i] = s_live[--s_live_n]; return; }
}

static int line(uint8_t id, int pid, unsigned idx, char *buf, size_t n)
{
    if (idx > 1) return 0;
    if (id == F_TOP) return snprintf(buf, n, "top %u\n", idx);
    return snprintf(buf, n, "pid %d line %u\n", pid, idx);
}

static const attrfs_def_t s_def = {
    .nodes = s_nodes, .count = 2, .pid_nodes = s_pid_nodes, .pid_count = 1,
    .line = line, .pid_exists = pid_exists, .pid_next = pid_next,
};
static attrfs_t s_fs = { .def = &s_def };
static const duneos_vfs_backend_t be = ATTRFS_BACKEND("proc");
#define CTX (&s_fs)

static int cat(const char *path, char *buf, size_t n)
{
    int h = be.open(CTX, path, O_RDONLY, 0);
    if (h < 0) return h;
    ssize_t got = be.read(CTX, h, buf, n - 1);
    be.close(CTX, h);
    if (got < 0) return (int)got;
    buf[got] = '\0';
    return (int)got;
}

static int list(const char *dir, char names[][32], int max)
{
    int   err = 0;
    void *d   = be.opendir(CTX, dir, &err);
    if (!d) return -err;
    int n = 0;
    struct dirent *e;
    while ((e = be.readdir(CTX, d)) != NULL && n < max) {
        strncpy(names[n], e->d_name, 31);
        names[n][31] = '\0';
        n++;
    }
    be.closedir(CTX, d);
    return n;
}

static void test_pid_directories(void)
{
    char buf[64];
    CHECK(cat("/37/status", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "pid 37 line 0\npid 37 line 1\n");
    CHECK(cat("/2/status", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "pid 2 line 0\npid 2 line 1\n");
    CHECK_INT(cat("/3/status", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat("/37/nothing", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat("/12345/status", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat("/x/status", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat("/37", buf, sizeof(buf)), -EISDIR);

    char names[8][32];
    CHECK_INT(list("/", names, 8), 4);
    CHECK_STR(names[0], "top");
    CHECK_STR(names[1], "1");
    CHECK_STR(names[2], "2");
    CHECK_STR(names[3], "37");
    CHECK_INT(list("/37", names, 8), 1);
    CHECK_STR(names[0], "status");
    CHECK_INT(list("/36", names, 8), -ENOENT);

    struct stat st;
    CHECK_INT(be.stat(CTX, "/37", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(be.stat(CTX, "/37/status", &st), 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK_INT(be.open(CTX, "/37/status", O_WRONLY, 0), -EACCES);
    CHECK_INT(be.open(CTX, "/37", O_RDWR, 0), -EISDIR);
}

/* One name per read: the walk must not repeat a pid or skip one alive throughout, with
 * births and deaths between every two reads. */
static void test_walk_is_stable(void)
{
    int start[20];
    for (int k = 0; k < 20; k++) start[k] = 3 * (k + 1);
    live_set(start, 20);

    int   err = 0;
    void *d   = be.opendir(CTX, "/", &err);
    CHECK(d != NULL);
    int seen[LIVE_MAX], nseen = 0, next_birth = 100;
    struct dirent *e;
    int step = 0;
    while ((e = be.readdir(CTX, d)) != NULL && nseen < LIVE_MAX) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        int cur = atoi(e->d_name);
        seen[nseen++] = cur;
        step++;
        /* Even multiples of 3 are the ones that die: an odd step kills the next one ahead of
         * the cursor, an even step one already passed. */
        int victim = -1;
        if (step % 2) {
            for (int p = 6; p <= 60 && victim < 0; p += 6)
                if (p > cur && pid_exists(p)) victim = p;
        } else {
            for (int p = 60; p >= 6 && victim < 0; p -= 6)
                if (p < cur && pid_exists(p)) victim = p;
        }
        if (victim > 0) live_del(victim);
        if (step <= 15) {
            live_add(next_birth++);
            if (cur > 1 && !pid_exists(cur - 1)) live_add(cur - 1);
        }
    }
    be.closedir(CTX, d);

    CHECK(nseen < LIVE_MAX);
    for (int i = 1; i < nseen; i++) CHECK(seen[i] > seen[i - 1]);
    for (int p = 3; p <= 57; p += 6) {
        int found = 0;
        for (int i = 0; i < nseen; i++) found += seen[i] == p;
        CHECK_INT(found, 1);
    }
}

static void test_wide_pids(void)
{
    const int wide[] = { 9999, 10000, 123456, 2147483647 };
    live_set(wide, 4);

    char names[8][32];
    CHECK_INT(list("/", names, 8), 4 + 1);
    CHECK_STR(names[1], "9999");
    CHECK_STR(names[2], "10000");
    CHECK_STR(names[3], "123456");
    CHECK_STR(names[4], "2147483647");

    char buf[64];
    CHECK(cat("/9999/status", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "pid 9999 line 0\npid 9999 line 1\n");
    CHECK(cat("/10000/status", buf, sizeof(buf)) > 0);
    CHECK_STR(buf, "pid 10000 line 0\npid 10000 line 1\n");
    CHECK(cat("/2147483647/status", buf, sizeof(buf)) > 0);
    CHECK_INT(cat("/2147483648/status", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat("/99999999999/status", buf, sizeof(buf)), -ENOENT);

    /* The counter wraps from INT_MAX to 2: the app born after the wrap has the smaller pid
     * and the walk, going up, meets it first. */
    const int wrapped[] = { 2147483647, 2, 40000 };
    live_set(wrapped, 3);
    CHECK_INT(list("/", names, 8), 3 + 1);
    CHECK_STR(names[1], "2");
    CHECK_STR(names[2], "40000");
    CHECK_STR(names[3], "2147483647");

    const int orig[] = { 1, 2, 37 };
    live_set(orig, 3);
}

int main(void)
{
    test_meminfo();
    test_netmem_keys();
    test_mounts();
    test_status();
    test_pid_directories();
    test_walk_is_stable();
    test_wide_pids();
    return t_report("test_procfs");
}
