/*
 * DuneOS app supervisor.
 *
 * Lifecycle:
 *   supervisor_launch() → osal_task_create_static(app_task_entry) → app->entry() runs
 *   app calls duneos_exit(code) → posts to s_exit_queue → osal_task_suspend(NULL)
 *   supervisor_task receives → osal_task_suspend(task) → osal_task_delete(task)
 *     → unload → marks slot free
 *
 *   The exiting task suspends instead of self-deleting (OSAL clause C3): a
 *   self-deleted task's TCB and stack are reclaimed after it stopped running,
 *   possibly later, and the slot's TCB and stack are reused at the relaunch.
 *   The supervisor stops the task first (C20: the suspend returns once the
 *   task runs on no core) and deletes it then (C2: the delete of a task that
 *   is off every core is complete when it returns), whatever core it ran on,
 *   so the TCB and the stack are free to reuse after it.
 *
 *   If app_main() returns without calling duneos_exit(), the task wrapper
 *   treats that as duneos_exit(0).
 *
 * Messaging:
 *   Each running slot has an OSAL queue (mailbox). duneos_send() looks up
 *   the target slot by name. duneos_recv() looks up the calling task's slot.
 *   Both are O(running apps) over the slot list — fine for an embedded system.
 *
 * Phase 20 — Memory hardening:
 *   - Per-app heap pool (multi_heap_register) for malloc isolation
 *   - Software WDT: supervisor checks every 500 ms, app calls duneos_wdt_reset()
 *   - Stack overflow hook: kills app task, kernel survives
 *   - CPU exception handler (Xtensa): forced-exit recovery without kernel reboot
 *   - Syscall pointer validation: NULL + peripheral range check
 */

#include "duneos/tty.h"
#include "duneos/tty_stdin.h"
#include "duneos/supervisor.h"
#include "duneos/ambient.h"
#include "duneos/vfs_lfs.h"
#include "duneos/slot_row.h"
#include "duneos/posix_env.h"
#include "duneos/posix_signal.h"
#include "duneos/app_arena.h"
#include "duneos/app_heap.h"
#include "duneos/captured_pool.h"
#include "duneos/slot_life.h"
#include "duneos/stack_stash.h"
#include <stddef.h>
#include "duneos/thread_reg.h"
#include "duneos/lazy_sync.h"
#include "duneos/captured_state.h"
#include "duneos/child_table.h"
#include "duneos/vfs_posix.h"
#include "duneos/sd_admin.h"
#include "duneos/vfs_dispatch.h"
#include "duneos/net_stack.h"
#include "duneos/supervisor_policy.h"
#include "duneos/stdout_relay.h"
#include "duneos/thread_place.h"
#include "duneos/spawn_core.h"
#include "duneos/fs_perm.h"
#include "duneos/klog.h"
#include "duneos/meminfo.h"
#include "duneos/osal.h"
#include "duneos/idle_guard.h"
#include "duneos/liveness_guard.h"
#include "duneos/section.h"
#include "duneos/stop_wait.h"
#include "duneos/abort_report.h"
#include "duneos/recv_wait.h"
#include "drivers/pinmux.h"

#include "duneos/sys_backend.h"
#include "multi_heap.h"

#include <errno.h>
#include <stdio.h>
#include <setjmp.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include "duneos/shellpipe.h"
#include "duneos/bin_args.h"

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
#include "xtensa_api.h"       /* xt_set_exception_handler / xt_exc_handler */
#include "xtensa/corebits.h"  /* EXCCAUSE_*, XCHAL_EXCCAUSE_NUM */
#include "esp_rom_sys.h"
#include "esp_private/panic_internal.h"  /* g_panic_abort(_details) */
#include "esp_private/system_internal.h" /* esp_reset_reason_set_hint, esp_restart_noos */
#include "esp_debug_helpers.h"            /* esp_backtrace_get_next_frame */
#include "soc/soc.h"                      /* SOC_DRAM_LOW/HIGH */
#endif

static const char *TAG = "duneos/supervisor";

static duneos_loader_ops_t s_loader_ops;

void duneos_supervisor_register_loader(const duneos_loader_ops_t *ops)
{
    s_loader_ops = *ops;
}

/* ----- app memory arena (ADR 008/025) ----------------------------------- */

/* A contiguous DRAM block reserved at boot for all per-app backing allocations:
 * the data pool (.data/.bss/.rodata), the task stack, and the per-app heap pool.
 * Keeping every per-app allocation here leaves the general heap clean for the
 * kernel, WiFi, and the loader's transient ELF parsing (the section-header table
 * is ~16 KiB for a multi-section app and must find a contiguous block). Reserved
 * before WiFi/lwIP churn the general heap, served via a dedicated multi_heap, so
 * the foreground app gets the contiguous blocks it needs (waves' 18 KiB data
 * pool, tetris' canvas) regardless of fragmentation. With the handoff (ADR 031)
 * only one foreground app is resident, so this stays small. Companion to the
 * loader exec pool (app .text). Skipped on PSRAM boards. */
#ifndef CONFIG_DUNEOS_APP_ARENA_KB
#define CONFIG_DUNEOS_APP_ARENA_KB 96
#endif

static uint8_t            *s_app_arena      = NULL;
static size_t              s_app_arena_size = 0;

/* TLSF-02: the pool lent to the shell's slot for a captured run. Carved once,
 * first, while the arena is whole; never freed. TLSF-03: on a PSRAM board, from
 * external RAM instead. */
#ifndef CONFIG_DUNEOS_CAPTURED_POOL_KB
#define CONFIG_DUNEOS_CAPTURED_POOL_KB 8
#endif
static duneos_cappool_t s_cappool;
static osal_spinlock_t  s_cappool_mux = OSAL_SPINLOCK_INIT;

/* TLSF-03: PSRAM boards have no arena; the pool is one block of external RAM. */
static void captured_pool_init(void)
{
#ifdef CONFIG_SPIRAM
    const bool psram = true;
#else
    const bool psram = false;
#endif
    size_t want = (size_t)CONFIG_DUNEOS_CAPTURED_POOL_KB * 1024u;
    duneos_cappool_source_t src = duneos_cappool_source(psram, s_app_arena_size, want);
    if (src == DUNEOS_CAPPOOL_NONE) return;
    uint8_t *buf = (src == DUNEOS_CAPPOOL_ARENA)
                       ? duneos_arena_malloc(want)
                       : osal_mem_alloc(want, OSAL_MEM_EXTERNAL);
    if (!buf) {
        if (src == DUNEOS_CAPPOOL_EXTERNAL)
            klog_w(TAG, "captured pool: %zu KB alloc failed — captured apps use the general heap",
                   want / 1024u);
        return;
    }
    multi_heap_handle_t h = multi_heap_register(buf, want);
    s_cappool.pool.handle     = h;
    s_cappool.pool.buf        = buf;
    s_cappool.pool.size       = want;
    s_cappool.pool.free_empty = multi_heap_free_size(h);
    klog_i(TAG, "captured pool: %zu KB @ %p", want / 1024u, (void *)buf);
}

static void app_arena_init(void)
{
#if !defined(CONFIG_SPIRAM) && CONFIG_DUNEOS_APP_ARENA_KB > 0
    size_t want  = (size_t)CONFIG_DUNEOS_APP_ARENA_KB * 1024u;
    size_t bytes = want;
    while (bytes >= 16 * 1024u) {
        s_app_arena = osal_mem_alloc(bytes, OSAL_MEM_INTERNAL);
        if (s_app_arena) break;
        bytes /= 2;
    }
    if (!s_app_arena) {
        klog_w(TAG, "app arena alloc failed — apps use the general heap");
        return;
    }
    s_app_arena_size = bytes;
    duneos_arena_init(multi_heap_register(s_app_arena, bytes));
    if (bytes < want)
        klog_w(TAG, "app arena reduced to %zu KB (DRAM tight at boot)", bytes / 1024u);
    klog_i(TAG, "app arena: %zu KB @ %p", bytes / 1024u, (void *)s_app_arena);
    captured_pool_init();
#else
    captured_pool_init();
#endif
}

static inline bool ptr_in_arena(const void *p)
{
    uintptr_t base = (uintptr_t)s_app_arena;
    uintptr_t x    = (uintptr_t)p;
    return s_app_arena && x >= base && x < base + s_app_arena_size;
}

#define ARENA_FALLBACK_WARN_MIN 4096u

static void arena_fallback_warn(size_t size)
{
    if (size < ARENA_FALLBACK_WARN_MIN) return;
    size_t largest = 0, total = 0;
    duneos_arena_info(&largest, &total);
    klog_w(TAG, "app arena could not serve %zu B (arena: largest %zu B, free %zu B) "
                "— kernel heap used", size, largest, total);
}

void *duneos_supervisor_arena_alloc(size_t size)
{
    if (duneos_arena_present()) {
        void *p = duneos_arena_malloc(size);
        if (p) return p;   /* arena full → degrade to general heap, don't hard-fail */
        arena_fallback_warn(size);
    }
    return osal_mem_alloc(size, OSAL_MEM_INTERNAL);
}

void *duneos_supervisor_arena_aligned_alloc(size_t align, size_t size)
{
    if (duneos_arena_present()) {
        void *p = duneos_arena_aligned_alloc(align, size);
        if (p) return p;
        arena_fallback_warn(size);
    }
    return osal_mem_aligned_alloc(align, size, OSAL_MEM_INTERNAL);
}

void duneos_supervisor_arena_free(void *ptr)
{
    if (!ptr) return;
    if (ptr_in_arena(ptr)) duneos_arena_free(ptr);
    else osal_mem_free(ptr);
}

static void mem_source_info(duneos_memsrc_t src, size_t *largest, size_t *total)
{
    *largest = *total = 0;
    if (src == DUNEOS_MEMSRC_ARENA) {
        duneos_arena_info(largest, total);
        return;
    }
    osal_mem_info_t mi;
    osal_mem_info(src == DUNEOS_MEMSRC_PSRAM ? OSAL_MEM_EXTERNAL : OSAL_MEM_INTERNAL, &mi);
    *largest = mi.largest_free;
    *total   = mi.total_free;
}

size_t duneos_supervisor_mem_largest(duneos_memsrc_t src)
{
    size_t largest, total;
    mem_source_info(src, &largest, &total);
    return largest;
}

size_t duneos_supervisor_mem_free(duneos_memsrc_t src)
{
    size_t largest, total;
    mem_source_info(src, &largest, &total);
    return total;
}

static uint32_t s_ram_entry_free  = 0;   /* INTERNAL free at app_main entry      */
static uint32_t s_ram_kernel_free = 0;   /* INTERNAL free after kernel init      */

void duneos_meminfo_mark(int phase)
{
    osal_mem_info_t mi;
    osal_mem_info(OSAL_MEM_INTERNAL, &mi);
    uint32_t f = (uint32_t)mi.total_free;
    if (phase == 0) s_ram_entry_free = f;
    else            s_ram_kernel_free = f;
}

int duneos_meminfo_exec_split(duneos_exec_split_t *out)
{
    if (!out) return -1;
    size_t used = 0, size = 0;
    if (s_loader_ops.exec_pool_stats) s_loader_ops.exec_pool_stats(&used, &size, true);
    out->iram_used = (uint32_t)used;
    out->iram_size = (uint32_t)size;
    return 0;
}

int duneos_meminfo(duneos_meminfo_t *out)
{
    if (!out) return -1;

    osal_mem_info_t in, ex, dma;
    osal_mem_info(OSAL_MEM_INTERNAL, &in);
    out->internal_total    = (uint32_t)(in.total_free + in.total_allocated);
    out->internal_free     = (uint32_t)in.total_free;
    out->internal_largest  = (uint32_t)in.largest_free;
    out->internal_min_free = (uint32_t)in.min_free;

    osal_mem_info(OSAL_MEM_EXEC, &ex);
    osal_mem_info(OSAL_MEM_DMA, &dma);
    out->exec_free    = ex.total_free;
    out->exec_largest = ex.largest_free;
    out->dma_free     = dma.total_free;
    out->dma_largest  = dma.largest_free;

    size_t used = 0, size = 0;
    if (s_loader_ops.exec_pool_stats) s_loader_ops.exec_pool_stats(&used, &size, false);
    out->exec_pool_used = (uint32_t)used;
    out->exec_pool_size = (uint32_t)size;

    out->arena_size = (uint32_t)s_app_arena_size;
    size_t arena_largest = 0, arena_total = 0;
    duneos_arena_info(&arena_largest, &arena_total);
    out->arena_free    = (uint32_t)arena_total;
    out->arena_largest = (uint32_t)arena_largest;

    out->internal_entry_free  = s_ram_entry_free;
    out->internal_kernel_free = s_ram_kernel_free;

    out->psram_total = out->psram_free = out->psram_largest = 0;
#ifdef CONFIG_SPIRAM
    osal_mem_info_t xt;
    osal_mem_info(OSAL_MEM_EXTERNAL, &xt);
    out->psram_total   = (uint32_t)(xt.total_free + xt.total_allocated);
    out->psram_free    = (uint32_t)xt.total_free;
    out->psram_largest = (uint32_t)xt.largest_free;
#endif
    return 0;
}

/* ----- internal types ---------------------------------------------------- */

typedef struct app_slot {
    duneos_app_t           *app;
    osal_task_t            task;
    osal_queue_t            mailbox;
    duneos_slot_life_t      life;       /* who owns the slot: slot_life.h */
    char                    name[DUNEOS_APP_NAME_MAX];
    duneos_restart_policy_t restart_policy;
    char                    restart_path[DUNEOS_PATH_MAX];
    uint32_t                restart_count;
    bool                    force_restart;
    uint32_t                perms;      /* manifest permissions, for PERM-01 */
    /* Fds of this instance that are open on the display node (the bit of the fd),
     * and the open that has passed fs_permit and not yet been bound to an fd. A shell
     * holds the FB bit to write the backlight attribute and must not count as the app
     * on screen: it holds a display fd only while a redirection to the node lasts. */
    uint64_t                display_fds;
    bool                    display_pending;
    /* SUP-02: advanced on every launch into this slot. A relaunch reuses the
     * TCB, so an exit message tells its instance from the next by this alone.
     * One aligned word: the ISR and timer producers read it unlocked. */
    uint32_t                gen;

    /* ADR 031 navigation-stack handoff: when set (via duneos_supervisor_chain),
     * this slot's NEXT exit launches chain_child in its place instead of
     * restarting; the supervisor then relaunches this slot's app when the child
     * exits. Lets a parent (launcher/shell) free its RAM while a child runs. */
    char                    chain_child[DUNEOS_PATH_MAX];

    /* Phase 24.7 / SUP-03: circuit breaker — disable restart after too many
     * looping exits in a short window. Prevents a bad init.yaml from looping
     * forever and blocking the user out (USB MSC may not enumerate during a
     * restart storm). An exit counts when its code is non-zero, or when it is
     * 0 and the instance ran under DUNEOS_BREAKER_CLEAN_MIN_UPTIME_MS (a stub
     * exiting on its first instruction); a user `exit` or `service <name> restart`
     * never counts. Defaults: a 4th counted exit within 30 s → restart
     * disabled. */
    duneos_breaker_window_t breaker_window;
    uint32_t                launch_ms;                /* under s_lock; uptime for the breaker */
    uint32_t                breaker_max_crashes;       /* 0 = use DUNEOS_BREAKER_DEFAULT_MAX */
    uint32_t                breaker_window_ms;         /* 0 = use DUNEOS_BREAKER_DEFAULT_MS  */
    bool                    breaker_tripped;           /* true once limit hit; restart skipped */

    /* Phase 20: per-app heap pool */
    uint8_t            *heap_pool_buf;   /* raw buffer for this app's heap */
    size_t              heap_pool_size;
    bool                heap_pool_external;   /* launch placement: PSRAM block */
    multi_heap_handle_t heap_handle;     /* NULL when heap_size == 0 */
    /* TLSF-01: guards heap_handle and the pool behind it once the app has
     * threads. A spinlock, not a mutex: a task cannot be preempted, let alone
     * deleted, inside the critical section, so the reap can never find it held
     * by a task it killed. TLSF calls are O(1); realloc's copy is bounded by
     * the pool. */
    osal_spinlock_t        pool_mux;
    /* Live pthreads of this instance. While 0 only the app's own task touches
     * the pool, and it does so unlocked as before: an allocator fault there
     * stays an app crash instead of a fault with interrupts masked. */
    uint32_t            threads;
    /* multi_heap_free_size() of the empty pool: list_mem reports heap_used as
     * the difference, an O(1) counter read. Walking the pool would race the
     * app's own unlocked allocations, and fault with interrupts masked. */
    size_t              heap_free_empty;

    /* Open-fd tracking: bit N set = global VFS fd N was opened by this app
     * and not yet closed. The supervisor closes leftovers on exit so a
     * crashing app cannot exhaust the devfs/VFS fd pools (backlog: "Device
     * fd pool leak on app exit"). fds 0-2 are never tracked. */
    uint64_t            fd_mask;

    /* Phase 20: data pool bounds (from loader, for bounds checking) */
    uintptr_t           data_pool_base;
    size_t              data_pool_size;

    /* Grow-only slot pool: slots are malloc'd on demand and never freed (stable
     * addresses keep the lock-free, ISR-context slot lookups safe); an inactive
     * slot that is not a stopped record is reused before a new one is
     * allocated. The only ceiling is RAM. */
    struct app_slot    *next;

    /* Phase 20: crash recovery — set by exception/overflow/WDT handlers */
    bool                crashed;    /* prevents double-post from WDT on already-killed slot */
    uint8_t             exc_sig;    /* the signal Linux names the fault with */
    uint32_t            exc_cause;  /* the CPU's own number for it */
    uint32_t            exc_pc;     /* PC at crash */

    /* SHELL-SPAWN-01: the record of the foreground child this instance is, set
     * at launch and cleared at reap, both under s_lock; the stdout router reads
     * it without (the instance's own task, alive). */
    duneos_child_t     *child;
    /* POSIX-05: every launch takes its pid from the child table's counter. */
    int                 pid;

    /* TWDT-01: a stop is a request. Written under s_lock and s_gen_mux, read
     * by the task itself at its safe points and by the WDT timer. */
    bool                stop_pending;
    bool                stop_forced;        /* the grace elapsed: a forced exit is queued */
    uint32_t            stop_req_ms;
    /* POSIX-04 (ADR 064): the request is a signal. `stop_sig` is SIGINT,
     * SIGTERM or SIGKILL; `stop_delivered` is set once a handler ran or SIG_IGN
     * dropped it, which changes nothing about the deadline above. The app's
     * handler table stays in the app: the kernel holds two masks and the one
     * function the app registered to run a handler. */
    uint8_t             stop_sig;
    bool                stop_delivered;
    uint32_t            sig_caught;
    uint32_t            sig_ignored;
    duneos_signal_dispatch_t sig_dispatch;
    /* The app's own `environ` variable, from the loader; NULL if it has none. */
    char             ***environ_slot;
    uint32_t            io_depth;           /* kernel sections open, s_gen_mux */
    uint32_t            io_prog_ms;         /* last section entry, exit or completed operation */

    /* Phase 20: software WDT */
    uint32_t            wdt_timeout_ms;     /* 0 = disabled */
    uint32_t            wdt_last_kick_ms;

    /* Phase 22: static stack allocation — gives us exact bounds for the
     * app-writable pointer validator.  We own the stack memory so we know
     * [stack_mem, stack_mem+stack_size) is a valid write target.           */
    uint8_t            *stack_mem;       /* allocated stack buffer */
    size_t              stack_size;      /* bytes (== manifest stack_size or default) */
    osal_static_tcb_t   tcb;             /* task control block — must outlive the task */
} app_slot_t;

typedef struct {
    osal_task_t task;
    uint32_t     gen;    /* the slot's generation when posted (SUP-02) */
    int          code;
    duneos_end_t end;    /* anything but DUNEOS_END_EXIT: the kernel ended it */
} exit_msg_t;

/* ----- state ------------------------------------------------------------- */

/* Head of the grow-only slot list (see app_slot.next). Slots are added at the
 * head; the write is atomic so the lock-free ISR walkers below never observe a
 * half-linked node. */
static app_slot_t       *s_slot_head = NULL;

/* The head is published with release and read with acquire: a walker that
 * takes no lock must see the node's fields, written before the link, on a core
 * (RISC-V, Arm) that reorders stores. The slot is calloc'ed and never freed. */
#define SLOT_HEAD() __atomic_load_n(&s_slot_head, __ATOMIC_ACQUIRE)
static osal_queue_t      s_exit_queue;
static osal_sem_t        s_all_done;
/* Counting semaphore — signalled once per app exit handled by supervisor_task.
 * Lets callers block on "an app has exited" without spinning on running_count.
 * Used by duneos_supervisor_wait_for_completion(). */
static osal_sem_t        s_exit_event;
static osal_mutex_t      s_lock;

/* The supervisor's lock is a kernel mutex: a task deleted while it holds it would
 * block every exit for good. An app's task or thread is therefore inside a kernel
 * section for as long as it holds it, or waits for it. The section opens before the
 * lock is taken and closes after it is given; it is not a safe point, since the
 * caller is half-way through an API call. */
static bool io_depth_add(int delta, bool *watch);
static void post_exit(int code, duneos_end_t end);

static inline void sv_lock(void)
{
    io_depth_add(1, NULL);
    osal_mutex_lock(s_lock);
}

static inline void sv_unlock(void)
{
    osal_mutex_unlock(s_lock);
    io_depth_add(-1, NULL);
}
static int               s_active_count = 0;
/* Counts slots in the unload→relaunch window to prevent spurious all_done */
static int               s_want_restart = 0;
static osal_timer_t      s_wdt_timer;
/* Orders a slot's generation bump against the WDT's read of that slot: the
 * timer task may not take s_lock, and runs below the supervisor (SUP-02). */
static osal_spinlock_t      s_gen_mux = OSAL_SPINLOCK_INIT;

/* The one captured run (ADR 016, EXIT-01): its holder, the task inside the app
 * body with that app's manifest (PERM-01), its checkpoint and exit codes. A
 * record under a spinlock, not a mutex: supervisor_task must be able to drop it
 * for a host task it has deleted. */
static duneos_captured_state_t s_cap;
static osal_spinlock_t            s_cap_mux = OSAL_SPINLOCK_INIT;

static void captured_reap(osal_task_t task);
static unsigned threads_reap(app_slot_t *slot, uint32_t gen, const char *name);
static int dirs_reap(const app_slot_t *slot, bool captured_only);
static void lazy_sync_reap(app_slot_t *slot, uint32_t gen, const char *name, unsigned stopped);

/* SHELL-SPAWN-01: the parent's side of a child's life — its stdout relay and the
 * two events a wait sleeps on. Allocated at spawn, released once the parent has
 * taken the code (or at the child's reap when the parent is already gone). */
typedef struct child_ext {
    duneos_stdout_relay_t relay;
    duneos_stdout_relay_t err;    /* LINUX-01: what the child wrote to fd 2, drained apart */
    duneos_stdio_order_t  order;  /* ... and in what order the two were written */
    osal_spinlock_t       mux;
    osal_sem_t            wake;   /* the child wrote, or was reaped */
    osal_sem_t            room;   /* the parent drained a full relay */
    struct child_pipe    *out;    /* streaming pipeline: stdout goes here, not to the parent */
    struct child_pipe    *in;     /* ... and /dev/shellpipe reads from here */
    uint8_t              *env;    /* POSIX-04: the parent's environment, until the child starts */
    size_t                env_len;
    /* POSIX-05 (ADR 066). `refs` counts the record's owner and each child that
     * routes its output into this one; the last release frees it. */
    int                   refs;
    volatile bool         reader_gone;   /* nobody drains this relay any more */
    struct child_ext     *route_to;      /* posix_spawn: the parent's, where default stdout goes */
    bool                  stdio_live;    /* a file action changed fd 0, 1 or 2 */
    int8_t                smap[DUNEOS_SPAWN_FDS];
    int                   kfd[DUNEOS_SPAWN_FDS];   /* kernel fds the actions opened, -1 if none */
    const duneos_stdio_plan_t *plan_in;  /* only while the launch runs */
    int                   args_pid;      /* /tmp/.exec_args.<pid> is this child's, until it has read it */
} child_ext_t;

/* The bounded buffer between two stages of a streaming pipeline: the upstream
 * stage's stdout, the downstream stage's /dev/shellpipe. Two owners (one record
 * each); freed when both are gone. */
typedef struct child_pipe {
    duneos_stdout_relay_t relay;
    osal_spinlock_t       mux;
    osal_sem_t            data;          /* the writer wrote, or ended */
    osal_sem_t            room;          /* the reader drained, or ended */
    volatile bool         writer_done;
    volatile bool         reader_gone;
    int                   refs;
} child_pipe_t;

static duneos_child_table_t s_children;   /* under s_lock */
/* POSIX-05: given at every foreground child's reap; a waitpid sleeps on it. */
static osal_sem_t           s_child_event;

static void child_pipe_unref(child_pipe_t *p)
{
    if (!p || __atomic_sub_fetch(&p->refs, 1, __ATOMIC_ACQ_REL) > 0) return;
    if (p->data) osal_sem_destroy(p->data);
    if (p->room) osal_sem_destroy(p->room);
    free(p);
}

/* The arguments a child never read. Not from the parent's task: an unlink ends at a safe point,
 * and a stop there would leave what the caller still holds. */
static void child_args_drop(child_ext_t *x)
{
    if (x->args_pid <= 0) return;
    char args[sizeof(DUNEOS_EXEC_ARGS_PATH) + 12];
    duneos_child_args_name(x->args_pid, args, sizeof(args));
    x->args_pid = 0;
    unlink(args);
}

static void child_ext_unref(child_ext_t *x)
{
    if (!x || __atomic_sub_fetch(&x->refs, 1, __ATOMIC_ACQ_REL) > 0) return;
    for (int i = 0; i < DUNEOS_SPAWN_FDS; i++)
        if (x->kfd[i] >= 0) close(x->kfd[i]);
    child_args_drop(x);
    child_ext_unref(x->route_to);
    child_pipe_unref(x->out);
    child_pipe_unref(x->in);
    if (x->wake) osal_sem_destroy(x->wake);
    if (x->room) osal_sem_destroy(x->room);
    free(x->env);
    free(x);
}

/* The record's owner is done with it: whoever still routes output into it
 * finds no reader, and the block lives until the last of them lets go. */
static int child_stdio_open(child_ext_t *x, uint32_t perms);

static void child_ext_free(void *p)
{
    child_ext_t *x = p;
    if (!x) return;
    x->reader_gone = true;
    child_ext_unref(x);
}

static child_ext_t *child_ext_new(void)
{
    child_ext_t *x = calloc(1, sizeof(*x));
    if (!x) return NULL;
    x->refs = 1;
    for (int i = 0; i < DUNEOS_SPAWN_FDS; i++) {
        x->kfd[i]  = -1;
        x->smap[i] = DUNEOS_STDIO_DEFAULT;
    }
    return x;
}

/* Phase 25.4: exit observer callback (init.c registers this for `after:`). */
static duneos_exit_observer_fn s_exit_observer = NULL;

/* ADR 031 handoff watch (depth-1: launcher→game→launcher). When an app named
 * s_chain_watch_name exits, the supervisor launches s_chain_launch_path (the
 * parent that handed off). Single slot — nesting a chain inside a chain
 * overwrites it, which is fine for the launcher/shell use case. */
static char s_chain_watch_name[DUNEOS_APP_NAME_MAX];
static char s_chain_launch_path[DUNEOS_PATH_MAX];

/* BENCH-FIX-01: the first app of this boot that handed off and that init started
 * with restart: always; what the board falls back to when the caller cannot return.
 * Written and read by supervisor_task only. */
static char     s_home_path[DUNEOS_PATH_MAX];
/* The app the ladder last relaunched: its restart policy is ALWAYS, but init did not
 * start it, so it is never taken for the home app. */
static char     s_ladder_name[DUNEOS_APP_NAME_MAX];
/* Entered when not even the fallback screen loads; read by the WDT timer too. */
static volatile bool     s_limbo;
static volatile uint32_t s_limbo_since_ms;

/* What the fallback screen shows: the app that could not start and why. Kept out of line so
 * its buffer is never part of the frame of recover_foreground(), which runs on the loader path. */
__attribute__((noinline)) static void recover_note(const char *app, int err)
{
    char text[DUNEOS_PATH_MAX + 32];
    int n = snprintf(text, sizeof(text), "app=%s\nerror=%d\n", app, -err);
    int fd = open(AMBIENT_RECOVER_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    if (n > 0) (void)write(fd, text, (size_t)n);
    close(fd);
}

static app_slot_t *slot_by_name(const char *name);

static void recover_enter_limbo(void)
{
    if (s_limbo) return;
    s_limbo_since_ms = osal_uptime_ms();
    s_limbo          = true;
}

static const char *recover_step_name(duneos_recover_step_t s, bool have_home)
{
    switch (s) {
    case DUNEOS_RECOVER_CALLER:
    case DUNEOS_RECOVER_CALLER_AGAIN: return "the caller again";
    case DUNEOS_RECOVER_HOME:         return "the home app";
    case DUNEOS_RECOVER_FALLBACK:     return "the fallback screen";
    default:
        return have_home ? "a restart in 10 s unless another app starts"
                         : "nothing: no home app is known, the board is left as it is";
    }
}

static void app_name_of(const char *path, char *out, size_t cap)
{
    const char *base = strrchr(path, '/');
    strlcpy(out, base ? base + 1 : path, cap);
    char *dot = strchr(out, '.');
    if (dot) *dot = '\0';
}

/* Puts a foreground app back on screen after a handoff that did not return. The
 * ladder is the pure rule in supervisor_policy.c; this runs it with the loader. */
static void recover_foreground(const char *caller, const char *why)
{
    duneos_recover_t r;
    const bool have_home = s_home_path[0] != '\0';
    duneos_recover_start(&r, have_home, have_home && strcmp(caller, s_home_path) == 0);
    klog_d(TAG, "handoff: %s — bringing back '%s'", why, caller);
    int first_err = 0;

    for (;;) {
        const char *path = caller;
        duneos_restart_policy_t policy = DUNEOS_RESTART_ALWAYS;
        switch (r.step) {
        case DUNEOS_RECOVER_CALLER_AGAIN:
            osal_delay_ms(DUNEOS_RECOVER_ENOMEM_WAIT_MS);
            break;
        case DUNEOS_RECOVER_HOME: {
            char home[DUNEOS_APP_NAME_MAX];
            app_name_of(s_home_path, home, sizeof(home));
            if (slot_by_name(home)) {
                s_limbo = false;
                return;
            }
            path = s_home_path;
            break;
        }
        case DUNEOS_RECOVER_FALLBACK:
            path   = DUNEOS_RECOVER_APP_PATH;
            policy = DUNEOS_RESTART_NO;
            recover_note(caller, first_err);
            break;
        case DUNEOS_RECOVER_GIVE_UP:
            if (!have_home) {
                klog_e(TAG, "handoff: nothing could be brought back and no home app is known — leaving the board as it is");
            } else {
                recover_enter_limbo();
            }
            return;
        default:
            break;
        }
        int err = duneos_supervisor_launch_policy(path, policy);
        if (err == 0) {
            s_limbo = false;
            if (policy == DUNEOS_RESTART_ALWAYS) app_name_of(path, s_ladder_name, sizeof(s_ladder_name));
            return;
        }
        if (!first_err) first_err = err;
        duneos_recover_step_t next = duneos_recover_after(&r, err);
        klog_e(TAG, "handoff: '%s' did not start (err %d) — next: %s",
               path, err, recover_step_name(next, have_home));
    }
}

/* Minimum pool size accepted by multi_heap_register (internal requirement) */
#define MULTI_HEAP_MIN_SIZE  64u

/* Phase 24.7 circuit breaker defaults — used when init.yaml doesn't set
 * per-service overrides. Stops a crashing service from looping forever. */
#define DUNEOS_BREAKER_DEFAULT_MAX     3u      /* crashes allowed in window */
#define DUNEOS_BREAKER_DEFAULT_MS  30000u      /* window length in ms */
/* A person cannot reload a shell and type `exit` in under a second; a stub
 * that exits on its first instruction does it in milliseconds. */
#define DUNEOS_BREAKER_CLEAN_MIN_UPTIME_MS 1000u

/* WDT check interval for the software timer */
#define DUNEOS_WDT_CHECK_MS  500u

/* ----- slot helpers ------------------------------------------------------ */

/* Lock-free scan: safe from ISR/exception context (read-only; nodes are never
 * freed, so the walk can't dangle even if a launch links a new node). */
static app_slot_t *slot_by_task_unsafe(osal_task_t t)
{
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next)
        if (s->task == t) return s;
    return NULL;
}

static app_slot_t *slot_by_task(osal_task_t t)
{
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next)
        if (s->life.active && s->task == t) return s;
    return NULL;
}

static app_slot_t *slot_by_name(const char *name)
{
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next)
        if (s->life.active && strcmp(s->name, name) == 0) return s;
    return NULL;
}

/* Reuse an inactive slot that is not a stopped record (SVC-01), else grow the
 * pool by one (RAM is the only limit).
 * Called under s_lock. The new node is fully initialised before being linked at
 * the head with a single atomic pointer write, so a concurrent lock-free walker
 * sees either the old list or the new node complete — never a partial link. */
static app_slot_t *slot_alloc(void)
{
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next)
        if (duneos_slot_take(&s->life)) return s;

    app_slot_t *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->pool_mux = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    (void)duneos_slot_take(&s->life);
    s->next     = s_slot_head;
    __atomic_store_n(&s_slot_head, s, __ATOMIC_RELEASE);
    return s;
}

/* The slot's stack, pool, mailbox and code are freed: the next launch may have it. */
static void slot_give_back(app_slot_t *slot)
{
    sv_lock();
    duneos_slot_give_back(&slot->life, &s_active_count);
    sv_unlock();
}

/* ----- forward declarations ---------------------------------------------- */

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
static void register_exc_handlers(void *arg);
static void exc_handlers_on_other_cores(void);
#endif

/* ----- POSIX-04: the environment of a child -------------------------------- */

/* On the child's own task, before app_main: the environment its parent handed
 * down becomes the app's `environ`, in the app's own allocator (its pool or
 * heap), so the app can free every string and the kernel keeps nothing. An app
 * that defines no `environ` never asked for one. */
static void env_install(app_slot_t *slot)
{
    child_ext_t *x = slot->child ? slot->child->ext : NULL;
    uint8_t *blk = x ? x->env : NULL;
    if (!blk) return;
    const size_t len = x->env_len;
    x->env = NULL;
    x->env_len = 0;

    const char **ent = malloc(DUNEOS_ENV_MAX_ENTRIES * sizeof(*ent));
    size_t       n   = 0;
    char       **arr = NULL;
    if (ent && slot->environ_slot &&
        duneos_env_decode(blk, len, ent, DUNEOS_ENV_MAX_ENTRIES, &n) == 0 && n > 0) {
        arr = duneos_supervisor_app_malloc((n + 1) * sizeof(*arr));
        size_t made = 0;
        for (; arr && made < n; made++) {
            size_t l = strlen(ent[made]) + 1;
            arr[made] = duneos_supervisor_app_malloc(l);
            if (!arr[made]) break;
            memcpy(arr[made], ent[made], l);
        }
        if (arr && made < n) {
            klog_w(TAG, "'%s': no memory for the inherited environment", slot->name);
            while (made--) duneos_supervisor_app_free(arr[made]);
            duneos_supervisor_app_free(arr);
            arr = NULL;
        } else if (arr) {
            arr[n] = NULL;
        }
    }
    if (arr) *slot->environ_slot = arr;
    free(ent);
    free(blk);
}

/* The calling app's environment as a block for its child (the parent's
 * `environ`, read where it lies in the app's memory). 0 with *blk NULL when
 * there is nothing to hand down, -E2BIG when it does not fit. */
static int env_block_from(char **arr, uint8_t **blk, size_t *len)
{
    *blk = NULL;
    *len = 0;
    if (!arr || !duneos_supervisor_check_user_ptr(arr, sizeof(*arr))) return 0;

    char **safe = malloc((DUNEOS_ENV_MAX_ENTRIES + 1) * sizeof(*safe));
    uint8_t *out = malloc(DUNEOS_ENV_MAX);
    if (!safe || !out) {
        free(safe);
        free(out);
        return -ENOMEM;
    }
    size_t n = 0;
    int rc = 0;
    for (; arr[n]; n++) {
        if (n >= DUNEOS_ENV_MAX_ENTRIES) { rc = -E2BIG; break; }
        if (!duneos_supervisor_check_user_ptr(&arr[n + 1], sizeof(*arr)) ||
            !duneos_supervisor_check_user_ptr(arr[n], 1)) { rc = -EINVAL; break; }
        safe[n] = arr[n];
    }
    safe[n] = NULL;
    if (rc == 0) rc = duneos_env_encode(safe, out, DUNEOS_ENV_MAX, len);
    free(safe);
    if (rc != 0 || *len == 0) {
        free(out);
        return rc;
    }
    *blk = out;
    return 0;
}

static int env_snapshot(app_slot_t *parent, uint8_t **blk, size_t *len)
{
    *blk = NULL;
    *len = 0;
    char ***ep = parent ? parent->environ_slot : NULL;
    if (!ep || !duneos_supervisor_check_user_ptr(ep, sizeof(*ep))) return 0;
    return env_block_from(*ep, blk, len);
}

/* ----- app task wrapper -------------------------------------------------- */

static void app_task_entry(void *arg)
{
    app_slot_t *slot = (app_slot_t *)arg;

    /* Self-assign slot->task at the earliest point. The launcher used to
     * write slot->task = handle AFTER the task-create call, but a fast-exiting app
     * (e.g. test_exit calling duneos_exit(0) immediately) could race ahead
     * and deliver its exit_msg to supervisor_task before the launcher's
     * assignment ran. slot_by_task(msg.task) then returned NULL ("stale
     * exit"), the supervisor skipped the decrement, s_active_count stayed
     * inflated, and any waiter (e.g. shell's wait_for_completion) hung
     * forever. Writing here closes the race because supervisor_task can
     * only observe an exit_msg AFTER this task has run at least once. */
    slot->task = osal_task_current();

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    /* Ensure exception handlers are installed on whichever core this task
     * landed on.  _xtos_set_exception_handler is per-core, so this must run
     * on the actual executing core before any app code runs. */
    register_exc_handlers(NULL);
#endif

    klog_d(TAG, "starting '%s'", slot->name);
    slot->crashed = false;
    env_install(slot);
    s_loader_ops.run(slot->app);
    /* app_main returned without calling duneos_exit — treat as exit(0).
     * duneos_supervisor_app_exited suspends this task (the supervisor then
     * deletes it), so the exec pool is never accessed again after this call. */
    duneos_supervisor_app_exited(0);
}

#if defined(CONFIG_IDF_TARGET_ARCH_XTENSA) || defined(CONFIG_DUNEOS_FAULT_EXIT)
/* Landing pad after CPU exception recovery.
 * The exception handler redirects frame->pc here before returning so that rfe
 * resumes at this function with normal PS (INTLEVEL=0, no EXCM, task context).
 *
 * We notify the supervisor via osal_queue_send (not the from-ISR variant) because the
 * exception fired at INTLEVEL=0 — we are in task context without the kernel
 * lock.  On SMP, calling the from-ISR send from the exception handler (which
 * only masks interrupts via INTLEVEL, not via the kernel spinlock) races with
 * xTaskIncrementTick on the other core, which holds the kernel lock while
 * iterating the delayed-task list.  That race leaves uxNumberOfItems=1 with
 * self-referential list pointers, causing the next tick to read a phantom TCB
 * and crash with LoadProhibited. */
static void safe_app_exit(void)
{
    const app_slot_t *slot = slot_by_task_unsafe(osal_task_current());
    post_exit(duneos_sig_exit_code(slot ? slot->exc_sig : SIGSEGV), DUNEOS_END_FAULT);
}
#endif

/* ----- Phase 20: Xtensa CPU exception handler ---------------------------- */

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA

static xt_exc_handler s_orig_exc[XCHAL_EXCCAUSE_NUM];

/* Causes we intercept for app recovery. EXCCAUSE_INSTR_PROHIBITED catches
 * the case where an app jumps to address 0 (call through NULL function
 * pointer) — the most common failure mode for apps with unresolved-symbol
 * relocations the loader left at NULL. Without it, that scenario panics
 * the kernel instead of just killing the offending app. */
static const int s_exc_causes[] = {
    EXCCAUSE_ILLEGAL,
    EXCCAUSE_DIVIDE_BY_ZERO,
    EXCCAUSE_LOAD_PROHIBITED,
    EXCCAUSE_STORE_PROHIBITED,
    EXCCAUSE_INSTR_PROHIBITED,
};
#define NUM_EXC_CAUSES  ((int)(sizeof(s_exc_causes)/sizeof(s_exc_causes[0])))

static bool abort_walk(void *ctx, duneos_abort_frame_t *f)
{
    esp_backtrace_frame_t *bt = ctx;
    if (!esp_backtrace_get_next_frame(bt)) return false;
    f->pc = bt->pc;
    f->sp = bt->sp;
    return true;
}

static void app_exception_handler(XtExcFrame *frame)
{
    osal_task_t t    = osal_task_current();
    app_slot_t  *slot = slot_by_task_unsafe(t);

    /* frame->ps bits 0-3 = PS.INTLEVEL.  Non-zero means the exception fired
     * inside an ISR or critical section; we cannot safely redirect frame->pc
     * because rfe would resume the wrong stack.  Fall through to the original
     * panic handler so the kernel reboots cleanly in that case. */
    bool in_task_context = ((frame->ps & 0xFu) == 0u);

    if (slot && slot->life.active && !slot->crashed && in_task_context) {
        slot->crashed   = true;
        /* g_panic_abort: an assert or abort() of the system libraries, which ends in an illegal
         * instruction. */
        slot->exc_sig   = g_panic_abort                               ? SIGABRT
                        : frame->exccause == EXCCAUSE_ILLEGAL         ? SIGILL
                        : frame->exccause == EXCCAUSE_DIVIDE_BY_ZERO  ? SIGFPE
                                                                      : SIGSEGV;
        slot->exc_cause = frame->exccause;
        slot->exc_pc    = frame->pc;
        osal_panic_print("[KERN] app '%s' exception cause=%lu PC=0x%08lx — killing\n",
                       slot->name,
                       (unsigned long)frame->exccause,
                       (unsigned long)frame->pc);
        /* Redirect to safe_app_exit; supervisor notification happens there from
         * task context, where the OSAL's send rules hold. */
        frame->pc = (uint32_t)safe_app_exit;
        return;
    }

    /* Kernel task or unrecognised — report and reset. esp_system_abort() raises an
     * ILLEGAL instruction, one of the causes intercepted here, so the abort that follows
     * a first entry would arrive here again and spin until the interrupt watchdog
     * reset the board, with ESP-IDF's panic handler never run: the abort text lost and
     * the next boot blaming the watchdog. On the first entry the report goes to the
     * klog ring through the ROM printer, which allocates nothing and takes no lock, and
     * the board resets as a panic. */
    static volatile bool s_kpanic = false;
    if (s_kpanic) {
        osal_panic_print("[KERN] nested exc cause=%lu pc=0x%08lx — halting\n",
                       (unsigned long)frame->exccause, (unsigned long)frame->pc);
        while (1) { }
    }
    s_kpanic = true;

    int cause = (int)frame->exccause;
    if (cause >= 0 && cause < XCHAL_EXCCAUSE_NUM && s_orig_exc[cause])
        s_orig_exc[cause](frame);

    const duneos_abort_info_t info = {
        .text   = g_panic_abort ? g_panic_abort_details : NULL,
        .cause  = frame->exccause,
        .pc     = frame->pc,
        .vaddr  = frame->excvaddr,
        .task   = osal_task_name(t),
        .core   = osal_core_id(),
        .sp     = frame->a1,
        .ram_lo = SOC_DRAM_LOW,
        .ram_hi = SOC_DRAM_HIGH,
    };
    esp_backtrace_frame_t bt = { .pc = frame->pc, .sp = frame->a1, .next_pc = frame->a0 };
    char line[DUNEOS_ABORT_LINE_MAX];
    for (int i = 0; i < DUNEOS_ABORT_LINES; i++) {
        if (duneos_abort_line(&info, abort_walk, &bt, i, line, sizeof(line)))
            osal_panic_print("[KERN] %s\n", line);
    }
    /* The task watchdog ends here too, and has said so already. */
    if (esp_reset_reason_get_hint() == ESP_RST_UNKNOWN) esp_reset_reason_set_hint(ESP_RST_PANIC);
    esp_restart_noos();
}

/* Per-core flag: true once handlers have been installed on that core. */
static bool s_exc_registered[OSAL_NUM_CORES];

/* Register our exception handlers on the calling core.
 * Safe to call multiple times: idempotent after the first registration.
 * s_orig_exc[] is updated only the first time a given cause is registered
 * (i.e. when prev != app_exception_handler), so the real fallback handler
 * is preserved regardless of which core registers first. */
static void register_exc_handlers(void *arg)
{
    (void)arg;
    int core = osal_core_id();
    if (s_exc_registered[core]) return;
    s_exc_registered[core] = true;

    for (int i = 0; i < NUM_EXC_CAUSES; i++) {
        int c = s_exc_causes[i];
        xt_exc_handler prev = xt_set_exception_handler(c, app_exception_handler);
        /* Only save when prev is not already our handler: preserves the real
         * original (ESP-IDF panic) even if called multiple times. */
        if (prev != app_exception_handler)
            s_orig_exc[c] = prev;
    }
}

/* The handlers are per core, so each other core runs one short task pinned to
 * it. Nothing is kept: the task and its stack are reclaimed once it ends, and a
 * one-core chip (OSAL_NUM_CORES == 1) compiles the loop away. RISC-V has no
 * per-core table to fill: this whole block is Xtensa's. */
static void exc_core_task(void *arg)
{
    osal_sem_t done = (osal_sem_t)arg;
    register_exc_handlers(NULL);
    osal_sem_give(done);
    osal_task_delete(NULL);
}

static void exc_handlers_on_other_cores(void)
{
    for (int core = 1; core < OSAL_NUM_CORES; core++) {
        osal_sem_t done = osal_sem_create_binary();
        if (!done) {
            klog_w(TAG, "exception handlers: core %d not covered (no memory)", core);
            continue;
        }
        osal_task_config_t cfg = {
            .name       = "duneos_exc",
            .func       = exc_core_task,
            .arg        = done,
            .stack_size = 2048,
            .priority   = DUNEOS_APP_TASK_PRIORITY + 1,
            .core_id    = core,
        };
        if (osal_task_create(&cfg, NULL) != 0 || osal_sem_take(done, 200) != 0) {
            klog_w(TAG, "exception handlers: core %d not covered", core);
            continue;
        }
        osal_sem_destroy(done);
    }
}

#endif /* CONFIG_IDF_TARGET_ARCH_XTENSA */

#ifdef CONFIG_DUNEOS_FAULT_EXIT
/* From the fault handler of an architecture that can change where the task goes on: an app's task is marked
 * crashed and leaves through the returned function, its status 128 + `sig`; NULL when the fault is the kernel's. */
void (*duneos_supervisor_fault_exit(uint32_t cause, uint32_t pc, int sig))(void)
{
    app_slot_t *slot = slot_by_task_unsafe(osal_task_current());
    if (!slot || !slot->life.active || slot->crashed) return NULL;
    slot->crashed   = true;
    slot->exc_sig   = (uint8_t)sig;
    slot->exc_cause = cause;
    slot->exc_pc    = pc;
    osal_panic_print("[KERN] app '%s' exception cause=%lu PC=0x%08lx — killing\n",
                     slot->name, (unsigned long)cause, (unsigned long)pc);
    return safe_app_exit;
}
#endif

/* ----- Phase 20: FreeRTOS stack overflow hook ---------------------------- */

/* Called from ISR (tick) context, through the OSAL's overflow hook, when the
 * RTOS detects stack canary corruption (a kernel task, returning false, aborts
 * in the OSAL). We post a forced exit to the supervisor queue so it can vTaskDelete the
 * offending task and free its resources.  Kernel tasks abort normally. */
static bool stack_overflow_handler(osal_task_t task, const char *name)
{
    app_slot_t *slot = slot_by_task_unsafe(task);
    if (slot && slot->life.active && !slot->crashed) {
        slot->crashed = true;
        osal_panic_print("[KERN] stack overflow: app '%s' (task '%s') — killing\n",
                       slot->name, name);
        bool woken = false;
        exit_msg_t msg   = { .task = task, .gen = slot->gen,
                             .code = duneos_sig_exit_code(SIGSEGV), .end = DUNEOS_END_STACK };
        osal_queue_send_from_isr(s_exit_queue, &msg, &woken);
        osal_yield_from_isr(woken);
        return true;
    }
    return false;
}

/* ----- helpers ----------------------------------------------------------- */

static void maybe_signal_all_done(void)
{
    sv_lock();
    bool all_done = (s_active_count == 0 && s_want_restart == 0);
    sv_unlock();
    /* Binary semaphore: giving when already 1 is a safe no-op */
    if (all_done) osal_sem_give(s_all_done);
}

/* TLSF-02: the captured pool goes back to being idle whenever its run ends,
 * however it ends. Reset, not freed: the same block serves the next run. */
static bool captured_pool_return(app_slot_t *slot)
{
    osal_critical_enter(&slot->pool_mux);
    duneos_heap_binding_t b = {
        slot->heap_handle, slot->heap_pool_buf, slot->heap_pool_size, slot->heap_free_empty
    };
    osal_critical_enter(&s_cappool_mux);
    bool back = duneos_cappool_take_back(&s_cappool, slot, &b);
    osal_critical_exit(&s_cappool_mux);
    if (back) {
        slot->heap_handle     = b.handle;
        slot->heap_pool_buf   = b.buf;
        slot->heap_pool_size  = b.size;
        slot->heap_free_empty = b.free_empty;
    }
    osal_critical_exit(&slot->pool_mux);
    if (!back) return false;

    /* Still marked lent: no other slot can be handed the pool mid-reset. */
    multi_heap_handle_t h = s_cappool.pool.handle;
    size_t leaked = s_cappool.pool.free_empty - multi_heap_free_size(h);
    if (leaked) klog_d(TAG, "captured run left %zu B in its pool, reclaimed", leaked);
    s_cappool.pool.handle = multi_heap_register(s_cappool.pool.buf, s_cappool.pool.size);

    osal_critical_enter(&s_cappool_mux);
    duneos_cappool_release(&s_cappool);
    osal_critical_exit(&s_cappool_mux);
    return true;
}

/* Detached first: a thread that outlived its app finds no pool from then on,
 * and the check below runs on a heap no other task can reach. */
static void slot_heap_free(app_slot_t *slot)
{
    captured_pool_return(slot);
    osal_critical_enter(&slot->pool_mux);
    multi_heap_handle_t heap = slot->heap_handle;
    uint8_t            *buf  = slot->heap_pool_buf;
    slot->heap_handle    = NULL;
    slot->heap_pool_buf  = NULL;
    slot->heap_pool_size = 0;
    slot->heap_pool_external = false;
    osal_critical_exit(&slot->pool_mux);

    if (heap && !multi_heap_check(heap, false))
        klog_e(TAG, "slot_heap_free: per-app heap corrupted before free!");
    if (buf) duneos_supervisor_arena_free(buf);
}

/* ----- WDT timer callback ------------------------------------------------ */

/* One slot's turn of the watch: the forced exit of a stop the app did not honour in its
 * grace period, and the app watchdog. The timer runs it for every slot each tick, and the
 * end of the outermost kernel section runs it for its own app (duneos_supervisor_io_leave):
 * an app that ignores a stop and keeps calling the kernel is almost never at depth 0 when
 * the timer ticks, so the section end is where it is ended, with the same message the
 * timer would have posted. */
static void slot_watch(app_slot_t *s, uint32_t now)
{
    /* Decided and marked against one generation: a relaunch into this
     * slot cannot bump it in between, so the message names the instance
     * that timed out, and the relaunched one is never marked crashed. A
     * slot still loading has no task, and an exit for a NULL task would
     * make supervisor_task delete itself. */
    osal_critical_enter(&s_gen_mux);
    osal_task_t task  = s->task;
    uint32_t     gen   = s->gen;
    const bool   in_section = s->io_depth > 0;
    const bool   wdt_due = duneos_supervisor_wdt_fires(s->life.active, task != NULL,
                                                       s->crashed,
                                                       s->wdt_timeout_ms,
                                                       s->wdt_last_kick_ms, now);
    const uint32_t wdt_deadline = s->wdt_last_kick_ms + s->wdt_timeout_ms;
    const uint32_t wdt_from = (int32_t)(s->io_prog_ms - wdt_deadline) > 0
                                  ? s->io_prog_ms : wdt_deadline;
    const duneos_force_verdict_t wv =
        duneos_supervisor_wdt_verdict(wdt_due, in_section, (uint32_t)(now - wdt_from));
    bool         fires = wdt_due && wv == DUNEOS_FORCE_DELETE;
    const bool   wdt_stuck = wdt_due && wv == DUNEOS_FORCE_LIVENESS;
    if (fires) s->crashed = true;
    /* A stop that reached no safe point inside the grace period is forced,
     * unless the task is inside a kernel section: then it is looked at again
     * at the next tick, and only a section with no progress reboots. */
    duneos_force_tick_t tick = DUNEOS_FORCE_TICK_NONE;
    if (!fires && s->life.active && task != NULL && !s->crashed) {
        duneos_stop_state_t st = { s->stop_pending, s->stop_forced, s->stop_req_ms,
                                   s->io_depth, s->io_prog_ms };
        tick = duneos_stop_state_tick(&st, now);
        s->stop_forced = st.forced;
    }
    osal_critical_exit(&s_gen_mux);
    if (tick == DUNEOS_FORCE_TICK_POST) {
        exit_msg_t msg = { .task = task, .gen = gen, .code = 0, .end = DUNEOS_END_STOP };
        const bool posted = osal_queue_send(s_exit_queue, &msg, 0) == 0;
        if (!posted) {
            osal_critical_enter(&s_gen_mux);
            if (s->gen == gen) {
                duneos_stop_state_t st = { s->stop_pending, s->stop_forced, s->stop_req_ms,
                                           s->io_depth, s->io_prog_ms };
                duneos_stop_state_posted(&st, false);
                s->stop_forced = st.forced;
            }
            osal_critical_exit(&s_gen_mux);
        }
        return;
    }
    if (wdt_stuck) {
        duneos_liveness_guard_expire(s->name);
        return;
    }
    if (tick == DUNEOS_FORCE_TICK_LIVENESS) {
        duneos_liveness_guard_expire(s->name);
        return;
    }
    if (!fires) return;

    osal_panic_print("[KERN] WDT: app '%s' timeout\n", s->name);
    exit_msg_t msg = { .task = task, .gen = gen,
                       .code = duneos_sig_exit_code(SIGKILL), .end = DUNEOS_END_WDT };
    if (osal_queue_send(s_exit_queue, &msg, 0) != 0) {
        /* A refused post is retried at the next tick: a slot left marked crashed
         * with its post lost would never be killed. */
        osal_critical_enter(&s_gen_mux);
        if (s->gen == gen) duneos_wdt_posted(&s->crashed, false);
        osal_critical_exit(&s_gen_mux);
    }
}

/* Runs in the timer service's task context (OSAL clause C8: a task, not an ISR).
 * Using a timer here — instead of blocking the supervisor on a finite-timeout
 * osal_queue_receive — keeps the supervisor task out of the FreeRTOS delayed-task
 * list.  If the supervisor used osal_queue_receive(500ms) it would be inserted into
 * xDelayedTaskList every cycle; hardware ISRs (SPI DMA, keyboard scan) that
 * call the from-ISR send concurrently with xTaskIncrementTick on the other
 * core can race on that list without holding the kernel spinlock, corrupting
 * uxNumberOfItems and crashing with LoadProhibited inside xTaskIncrementTick. */
static void wdt_timer_cb(void *arg)
{
    (void)arg;
    uint32_t now = osal_uptime_ms();
    if (s_limbo) {
        bool foreground = false;
        for (const app_slot_t *s = SLOT_HEAD(); s; s = s->next)
            if (duneos_recover_slot_is_foreground(s->life.active, s->perms, s->display_fds != 0)) foreground = true;
        if (foreground) {
            s_limbo_since_ms = now;
            s_limbo          = false;
        } else if (duneos_recover_limbo_expired(s_limbo_since_ms, now, false)) {
            osal_panic_print("[KERN] handoff: no app could be brought back — restarting\n");
            duneos_sys_restart();
        }
    }
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) slot_watch(s, now);
}

/* Under s_lock. Marks the slot stop-pending with `sig` (the first request
 * fixes the clock) and returns its task, which the caller wakes once unlocked.
 * SIGKILL after another request takes over the pending one without moving the
 * clock: the app still has the grace period it was given. */
static osal_task_t slot_request_stop(app_slot_t *s, int sig)
{
    osal_critical_enter(&s_gen_mux);
    if (!s->stop_pending) {
        s->stop_pending   = true;
        s->stop_forced    = false;
        s->stop_delivered = false;
        s->stop_sig       = (uint8_t)sig;
        s->stop_req_ms    = osal_uptime_ms();
    } else if (sig == SIGKILL && s->stop_sig != SIGKILL) {
        s->stop_sig       = SIGKILL;
        s->stop_delivered = false;
    }
    osal_critical_exit(&s_gen_mux);
    if (s->mailbox) {
        duneos_msg_t wake;
        duneos_recv_wake_msg(&wake);
        (void)osal_queue_send(s->mailbox, &wake, 0);
    }
    return s->task;
}

/* The safe point (ADR 060, ADR 064). A request still undelivered either ends
 * the app or runs the handler the app registered; a handler or SIG_IGN does not
 * cancel the stop, whose deadline the WDT timer keeps. True when a signal was
 * delivered here: the call the app is in returns its EINTR form. */
static void thread_exit_point(pthread_mutex_t *release);

/* `release`: the mutex a cond wait was called with, held by contract. When the
 * stop ends the caller here it is unlocked first, or a thread blocked on it
 * could never reach its own safe point. A delivered signal returns with it held. */
static bool signal_point(pthread_mutex_t *release)
{
    osal_task_t self = osal_task_current();
    duneos_sigact_t act = DUNEOS_SIGACT_NONE;
    duneos_signal_dispatch_t dispatch = NULL;
    int sig = 0;
    bool in_slot = false;

    osal_critical_enter(&s_gen_mux);
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (s->task != self) continue;
        in_slot = true;
        sig = s->stop_sig;
        act = duneos_signal_at_safe_point(s->stop_pending, s->stop_delivered, sig,
                                          s->sig_caught, s->sig_ignored,
                                          s->sig_dispatch != NULL);
        if (act == DUNEOS_SIGACT_HANDLE || act == DUNEOS_SIGACT_DISCARD)
            s->stop_delivered = true;
        dispatch = s->sig_dispatch;
        break;
    }
    osal_critical_exit(&s_gen_mux);

    if (!in_slot) thread_exit_point(release);
    if (act == DUNEOS_SIGACT_EXIT) {
        if (release) (void)pthread_mutex_unlock(release);
        duneos_exit(0);
    }
    if (act == DUNEOS_SIGACT_HANDLE) dispatch(sig);
    return act == DUNEOS_SIGACT_HANDLE || act == DUNEOS_SIGACT_DISCARD;
}

bool duneos_supervisor_signal_point(void)
{
    return signal_point(NULL);
}

bool duneos_supervisor_signal_point_cond(pthread_mutex_t *mutex)
{
    return signal_point(mutex);
}

void duneos_supervisor_stop_point(void)
{
    (void)duneos_supervisor_signal_point();
}

static duneos_thread_reg_t s_thr_reg;
static osal_spinlock_t     s_thr_mux = OSAL_SPINLOCK_INIT;

/* True when the task is now outside every section (or has none). `*watch` is set when it
 * is an app's own task that just left its outermost section and has a stop whose grace is
 * over or a watchdog that is due: the caller then runs slot_watch() for it. */
static bool io_depth_add(int delta, bool *watch)
{
    osal_task_t self = osal_task_current();
    const uint32_t now = osal_uptime_ms();
    bool found = false;
    bool outer = true;
    osal_critical_enter(&s_gen_mux);
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (s->task != self) continue;
        duneos_stop_state_t st = { s->stop_pending, s->stop_forced, s->stop_req_ms,
                                   s->io_depth, s->io_prog_ms };
        if (delta > 0) duneos_stop_state_enter(&st, now);
        else outer = duneos_stop_state_leave(&st, now);
        s->io_depth   = st.depth;
        s->io_prog_ms = st.progress_ms;
        if (watch && outer && delta < 0)
            *watch = duneos_stop_state_overdue(&st, now) ||
                     duneos_supervisor_wdt_fires(s->life.active, s->task != NULL, s->crashed,
                                                 s->wdt_timeout_ms, s->wdt_last_kick_ms, now);
        found = true;
        break;
    }
    osal_critical_exit(&s_gen_mux);
    if (found) return outer;
    osal_critical_enter(&s_thr_mux);
    duneos_thread_reg_section(&s_thr_reg, (const void *)self, delta);
    outer = duneos_thread_reg_depth(&s_thr_reg, (const void *)self) == 0;
    osal_critical_exit(&s_thr_mux);
    return outer;
}

void duneos_supervisor_io_enter(void)
{
    io_depth_add(1, NULL);
}

/* The outermost end of a section is the safe point and, for an app whose stop went
 * undelivered or ignored past its grace period (or whose watchdog is due), the place it
 * is ended: the timer needs the task at depth 0 on one of its ticks, which an app that
 * keeps calling the kernel almost never is. Nothing here runs inside a section, and a
 * kernel task has no slot, so it is never ended by this. */
void duneos_supervisor_io_leave(void)
{
    bool watch = false;
    if (!io_depth_add(-1, &watch)) return;
    duneos_supervisor_stop_point();
    if (!watch) return;

    osal_task_t self = osal_task_current();
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (s->task == self) { slot_watch(s, osal_uptime_ms()); break; }
    }
}

void duneos_supervisor_io_leave_nostop(void)
{
    (void)io_depth_add(-1, NULL);
}

void duneos_supervisor_io_progress(void)
{
    osal_task_t self = osal_task_current();
    const uint32_t now = osal_uptime_ms();
    bool found = false;
    osal_critical_enter(&s_gen_mux);
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (s->task == self) {
            s->io_prog_ms = now;
            found = true;
            break;
        }
    }
    osal_critical_exit(&s_gen_mux);
    if (found) return;
    /* An app's thread: the reap of its app counts the activity of its threads. */
    osal_critical_enter(&s_thr_mux);
    (void)duneos_thread_reg_progress(&s_thr_reg, (const void *)self);
    osal_critical_exit(&s_thr_mux);
}

bool duneos_supervisor_stop_pending(void)
{
    osal_task_t self = osal_task_current();
    bool pending = false;
    osal_critical_enter(&s_gen_mux);
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (s->task == self) {
            pending = s->stop_pending && !s->stop_delivered;
            osal_critical_exit(&s_gen_mux);
            return pending;
        }
    }
    osal_critical_exit(&s_gen_mux);

    /* A thread: its app's stop, or the reap that follows it, ends its waits. */
    const void *slot = NULL;
    uint32_t    gen  = 0;
    osal_critical_enter(&s_thr_mux);
    for (duneos_thread_reg_node_t *n = s_thr_reg.head; n; n = n->next) {
        if (n->task != (void *)self) continue;
        pending = __atomic_load_n(&n->exit_req, __ATOMIC_ACQUIRE);
        slot = n->slot;
        gen  = n->gen;
        break;
    }
    osal_critical_exit(&s_thr_mux);
    if (pending || !slot) return pending;

    osal_critical_enter(&s_gen_mux);
    const app_slot_t *owner = slot;
    pending = owner->gen == gen && owner->stop_pending;
    osal_critical_exit(&s_gen_mux);
    return pending;
}

/* True once the grace period of a stop that was requested has run out, whether its
 * signal is still undelivered or a handler already ran (or SIG_IGN discarded it). A
 * wait inside a kernel section ends on this too (ADR 060 addendum): the app is then
 * outside every section when the supervisor's timer, which is waiting for exactly that,
 * deletes it, and no healthy wait runs into the liveness bound. */
bool duneos_supervisor_stop_overdue(void)
{
    osal_task_t self = osal_task_current();
    const uint32_t now = osal_uptime_ms();
    bool overdue = false;
    osal_critical_enter(&s_gen_mux);
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (s->task != self) continue;
        duneos_stop_state_t st = { s->stop_pending, s->stop_forced, s->stop_req_ms,
                                   s->io_depth, s->io_prog_ms };
        overdue = duneos_stop_state_overdue(&st, now);
        osal_critical_exit(&s_gen_mux);
        return overdue;
    }
    osal_critical_exit(&s_gen_mux);

    const void *slot = NULL;
    uint32_t    gen  = 0;
    osal_critical_enter(&s_thr_mux);
    for (duneos_thread_reg_node_t *n = s_thr_reg.head; n; n = n->next) {
        if (n->task != (void *)self) continue;
        slot = n->slot;
        gen  = n->gen;
        break;
    }
    osal_critical_exit(&s_thr_mux);
    if (!slot) return false;

    osal_critical_enter(&s_gen_mux);
    const app_slot_t *owner = slot;
    if (owner->gen == gen) {
        duneos_stop_state_t st = { owner->stop_pending, owner->stop_forced, owner->stop_req_ms,
                                   owner->io_depth, owner->io_prog_ms };
        overdue = duneos_stop_state_overdue(&st, now);
    }
    osal_critical_exit(&s_gen_mux);
    return overdue;
}

/* ----- supervisor task --------------------------------------------------- */

static int launch_policy_keeping(const char *path, duneos_restart_policy_t policy,
                                 duneos_stack_stash_t *keep, duneos_child_t *child);
static void slot_borrow_cappool(app_slot_t *slot, const char *who);
static void child_stdout_route(void *task, const char *data, size_t len);
static void child_stderr_route(void *task, const char *data, size_t len);
static ssize_t child_stdin_read(void *task, void *buf, size_t len);

/* RAM-03: the supervisor's stack has never been measured (LEG-37). The peak is
 * logged once, then again each time it grows by SV_PEAK_STEP, so a board run
 * reads the worst case off `dmesg | grep "supervisor stack peak"`. */
#define SV_STACK_BYTES  CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE
#define SV_PEAK_STEP    256u

static uint32_t s_sv_peak_logged;

static void sv_note_stack_peak(void)
{
    uint32_t used = (uint32_t)SV_STACK_BYTES - osal_task_stack_high_water(NULL);
    if (s_sv_peak_logged == 0 || used >= s_sv_peak_logged + SV_PEAK_STEP) {
        s_sv_peak_logged = used ? used : 1;
        klog_i(TAG, "supervisor stack peak %u of %u B", (unsigned)used,
               (unsigned)SV_STACK_BYTES);
    }
}

/* The commit point of a forced exit, under the lock a section's entry takes: a
 * task inside a kernel section is not deleted, and its stop completes where the
 * section ends. A refusal clears what the request set, so the next try is whole. */
static bool forced_exit_commit(app_slot_t *slot, duneos_end_t end)
{
    osal_critical_enter(&s_gen_mux);
    duneos_stop_state_t st = { slot->stop_pending, slot->stop_forced,
                               slot->stop_req_ms, slot->io_depth,
                               slot->io_prog_ms };
    bool go = duneos_stop_state_commit(&st);
    if (!go) {
        slot->stop_forced = false;
        if (end == DUNEOS_END_WDT) slot->crashed = false;
    }
    osal_critical_exit(&s_gen_mux);
    return go;
}

static void supervisor_task(void *arg)
{
    (void)arg;
    exit_msg_t msg;

    while (1) {
        if (s_sv_peak_logged) sv_note_stack_peak();
        osal_queue_receive(s_exit_queue, &msg, OSAL_WAIT_FOREVER);
        sv_note_stack_peak();

        sv_lock();

        app_slot_t *slot = slot_by_task(msg.task);
        if (!slot) {
            sv_unlock();
            /* Expected after WDT/crash: supervisor already cleared the slot for
             * a forced exit, then the app's own duneos_exit() message arrives. */
            klog_d(TAG, "stale exit (task=%p code=%d end=%d) — ignoring",
                   msg.task, msg.code, (int)msg.end);
            continue;
        }
        /* Posted against an instance an earlier message already ended (an
         * app's own exit behind a forced one, a restart behind a crash): the
         * handle now names the relaunched instance, which must not be touched. */
        if (!duneos_supervisor_exit_current(msg.gen, slot->gen)) {
            uint32_t cur = slot->gen;
            sv_unlock();
            klog_d(TAG, "stale exit (gen %lu, slot at %lu, code=%d end=%d) — ignoring",
                   (unsigned long)msg.gen, (unsigned long)cur, msg.code, (int)msg.end);
            continue;
        }

        /* The check runs under the lock a section's entry takes, and runs twice.
         * The first refuses early, before the app is stopped for nothing. The
         * second runs once the task is stopped (OSAL clause C20: off every core,
         * whichever it ran on): a task that entered a section between the first
         * check and the stop is resumed, not deleted, and its stop completes where
         * its section ends. Nothing is assumed about where the task runs or at
         * which priority. */
        const bool forced = msg.end != DUNEOS_END_EXIT;
        const bool gated  = duneos_supervisor_force_is_gated(msg.end);
        if (gated && !forced_exit_commit(slot, msg.end)) {
            sv_unlock();
            klog_d(TAG, "forced exit refused: task is inside a kernel section");
            continue;
        } else if (forced && !gated && slot->io_depth > 0) {
            klog_w(TAG, "'%s' died inside the kernel (code %d)", slot->name, msg.code);
        }

        osal_task_suspend(msg.task);
        if (gated && !forced_exit_commit(slot, msg.end)) {
            osal_task_resume(msg.task);
            sv_unlock();
            klog_d(TAG, "forced exit refused: task entered a kernel section");
            continue;
        }

        /* Capture all state under the lock, then release before any I/O or
         * heap work.  klog/ESP_LOGI takes an internal FreeRTOS log mutex;
         * holding s_lock while taking a second mutex triggers SMP priority-
         * inheritance interactions that can corrupt the FreeRTOS queue
         * structs.  Do all work with no locks held. */
        char                    name[DUNEOS_APP_NAME_MAX];
        char                    rpath[DUNEOS_PATH_MAX];
        strlcpy(name,  slot->name,         sizeof(name));
        strlcpy(rpath, slot->restart_path, sizeof(rpath));
        uint32_t exc_cause = slot->exc_cause;
        uint32_t exc_pc    = slot->exc_pc;
        bool     crashed   = slot->crashed;
        int                     code    = msg.code;
        duneos_app_t           *app     = slot->app;
        osal_queue_t            mailbox = slot->mailbox;
        duneos_restart_policy_t policy  = slot->restart_policy;
        char                    chain_child[DUNEOS_PATH_MAX];
        strlcpy(chain_child, slot->chain_child, sizeof(chain_child));
        const bool              fg_child = slot->child != NULL;
        child_ext_t            *fg_ext   = fg_child ? slot->child->ext : NULL;
        const uint32_t          slot_gen = slot->gen;
        const uint32_t          live_threads = slot->threads;
        const bool              was_pending = slot->stop_pending;
        const uint32_t          pending_ms  = osal_uptime_ms() - slot->stop_req_ms;

        /* ADR 031: a handoff exit is intentional — never restart the parent here
         * (it is relaunched after the child exits), and don't count it against
         * the circuit breaker. A stop cancels a pending handoff. */
        duneos_exit_action_t action =
            duneos_supervisor_exit_action(policy, code, slot->life.stopped,
                                          slot->force_restart, chain_child[0] != '\0');
        bool should_restart = (action == DUNEOS_EXIT_ACTION_RESTART);
        bool handoff        = (action == DUNEOS_EXIT_ACTION_HANDOFF);
        bool stopped        = (action == DUNEOS_EXIT_ACTION_STOPPED);

        /* Phase 24.7 / SUP-03 circuit breaker: once it trips, do not restart
         * again until the service is manually re-launched. */
        bool breaker_tripping = false;
        if (should_restart) {
            uint32_t now_ms = osal_uptime_ms();
            duneos_breaker_verdict_t v = duneos_supervisor_breaker_record(
                &slot->breaker_window, code, slot->force_restart,
                now_ms - slot->launch_ms, DUNEOS_BREAKER_CLEAN_MIN_UPTIME_MS, now_ms,
                slot->breaker_max_crashes ? slot->breaker_max_crashes
                                          : DUNEOS_BREAKER_DEFAULT_MAX,
                slot->breaker_window_ms ? slot->breaker_window_ms
                                        : DUNEOS_BREAKER_DEFAULT_MS);
            if (v.tripped) {
                slot->breaker_tripped = true;
                should_restart        = false;
                breaker_tripping      = true;
            }
        }

        /* Delete the task before releasing the lock so its execution ends
         * before its code is unloaded. It was stopped above, so the delete is
         * complete when it returns (C2): slot->tcb and slot->stack_mem are safe
         * to reuse. */
        osal_task_delete(msg.task);
        pinmux_task_reap(msg.task);
        const int reaped = duneos_vfs_task_reap(msg.task);
#ifdef CONFIG_DUNEOS_NET
        duneos_sock_task_reap(msg.task);
#endif
#ifdef CONFIG_DUNEOS_DRV_WIFI
        const int reaped_pid = slot->pid;
#endif
        captured_reap(msg.task);

        /* POSIX-07: a thread the app left running would execute the code and
         * data pools freed below. It is asked to leave, and forced if it does
         * not, while the slot is still active and the app's: its allocations
         * still resolve to a live owner and no launch can take the slot. The
         * wait (up to 150 ms) runs with s_lock dropped, as everything here
         * does: a thread calling open, close, send or ps takes that lock, and
         * one blocked on it never reaches its safe point. Nothing else touches
         * this slot meanwhile: its task is gone (the handle is cleared so no
         * stop or wake by name reaches a deleted TCB), the queue is read by
         * this task only, and it is still active. For that window (about 150 ms
         * when the app had threads) a start by name answers -EALREADY and a stop
         * or restart by name finds a slot without a task and refuses it: the app
         * is already gone, and the caller retries. */
        slot->task = NULL;
        sv_unlock();
        const unsigned threads_stopped = threads_reap(slot, slot_gen, name);
        /* While the slot is still active and the app's, so no launch can have taken it: a
         * handle is keyed by the slot, and a reap after it is freed would close the next
         * instance's. The task and its threads are gone, so nothing opens another. */
        const int dirs_reaped = dirs_reap(slot, false);
        sv_lock();

        uint64_t fd_mask = slot->fd_mask;
        slot->fd_mask            = 0;
        slot->display_fds        = 0;
        slot->force_restart      = false;
        slot->app                = NULL;
        slot->mailbox            = NULL;
        slot->task               = NULL;
        duneos_slot_end(&slot->life);
        slot->wdt_timeout_ms     = 0;   /* prevent stale WDT fire during reload */
        osal_critical_enter(&s_gen_mux);
        slot->stop_pending       = false;
        slot->stop_forced        = false;
        slot->stop_delivered     = false;
        slot->stop_sig           = 0;
        slot->sig_caught         = 0;
        slot->sig_ignored        = 0;
        slot->sig_dispatch       = NULL;
        slot->io_depth           = 0;
        osal_critical_exit(&s_gen_mux);
        slot->child              = NULL;
        slot->environ_slot       = NULL;
        if (should_restart) {
            slot->restart_count++;
            s_want_restart++;
        }

        /* A parent that dies leaves nobody to read its child: the child is
         * stopped, and a record whose code nobody will take is released. */
        duneos_child_gone_t gone[DUNEOS_CHILD_MAX];
        osal_task_t         gone_task[DUNEOS_CHILD_MAX];
        int                 n_gone = duneos_child_parent_gone(&s_children, msg.task, gone);
        duneos_tty_release(duneos_console_tty(), msg.task);
        for (int i = 0; i < n_gone; i++) {
            child_ext_t *gx = gone[i].ext;
            if (gx) gx->reader_gone = true;
            app_slot_t *cs = (app_slot_t *)gone[i].slot;
            gone_task[i] = NULL;
            if (gone[i].stop && cs && cs->task && cs->gen == gone[i].gen)
                gone_task[i] = slot_request_stop(cs, SIGTERM);
        }

        sv_unlock();

#ifdef CONFIG_DUNEOS_DRV_WIFI
        duneos_wifi_ap_reap(reaped_pid);
#endif

        for (int i = 0; i < n_gone; i++) {
            if (gone[i].stop && gone_task[i]) {
                klog_d(TAG, "'%s' reaped with a child running — stopping it", name);
                duneos_vfs_task_wake(gone_task[i]);
            } else if (!gone[i].stop) {
                child_ext_free(gone[i].ext);
            }
        }

        /* klog_e is forwarded to ESP_LOGE → visible on serial console */
        const bool forced_stop = was_pending && msg.end == DUNEOS_END_STOP;
        if (reaped > 0) {
            if (forced_stop)
                klog_w(TAG, "'%s': reaped %d select registration(s)", name, reaped);
            else
                klog_d(TAG, "'%s': reaped %d select registration(s)", name, reaped);
        }
        /* A job or an app ended by kill, killall or Ctrl-C was asked to stop too: its line says so,
         * unless a restart or the breaker has more to say. */
        if (stopped || (was_pending && !crashed && !should_restart && !breaker_tripping)) {
            if (forced_stop)
                klog_w(TAG, "'%s' stopped — forced after %u ms, no safe point",
                       name, (unsigned)DUNEOS_STOP_GRACE_MS);
            else if (was_pending)
                klog_i(TAG, "'%s' stopped at a safe point after %lu ms", name,
                       (unsigned long)pending_ms);
            else
                klog_i(TAG, "'%s' stopped", name);
            if (live_threads)
                klog_w(TAG, "'%s' stopped with %lu thread(s) still running", name,
                       (unsigned long)live_threads);
        }
        else if (duneos_supervisor_exit_log_level(fg_child, code,
                                                  should_restart || breaker_tripping,
                                                  msg.end) == DUNEOS_EXIT_LOG_DEBUG)
            klog_d(TAG, "'%s' exited (code %d)", name, code);
        else if (duneos_supervisor_exit_log_level(fg_child, code,
                                                  should_restart || breaker_tripping,
                                                  msg.end) == DUNEOS_EXIT_LOG_INFO)
            klog_i(TAG, "'%s' exited (code %d)", name, code);
        else if (duneos_supervisor_exit_log_level(fg_child, code,
                                                  should_restart || breaker_tripping,
                                                  msg.end) == DUNEOS_EXIT_LOG_WARN)
            klog_w(TAG, "'%s' exited (code %d)", name, code);
        else
            klog_e(TAG, "'%s' exited (code %d)%s", name, code,
                   should_restart ? " — restarting"
                                  : (breaker_tripping
                                        ? " — circuit breaker tripped, restart disabled"
                                        : ""));
        /* The exception handler can only osal_panic_print (invisible with
         * console none) — persist the crash site in klog so `dmesg` shows
         * it after the fact. PC in kernel IRAM resolves directly with
         * addr2line against build/duneos.elf. When the "exception" is an
         * intercepted abort()/assert (PC lands in panic_abort), the panic
         * handler never ran, so its message never printed — recover it
         * from g_panic_abort_details. */
        if (msg.end == DUNEOS_END_FAULT) {
            klog_e(TAG, "'%s' CPU exception: cause=%lu PC=0x%08lx",
                   name, (unsigned long)exc_cause, (unsigned long)exc_pc);
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
            if (g_panic_abort) {
                klog_e(TAG, "  abort: %s",
                       g_panic_abort_details ? g_panic_abort_details : "(no details)");
                g_panic_abort         = false;
                g_panic_abort_details = NULL;
            }
#endif
        }

        /* Close any fds the app left open BEFORE unloading, so device
         * drivers release their hardware (SPI CS, GPIO claims, input
         * queues) before a dependent/restarted service reopens them. A
         * leaking app must not be able to exhaust the global VFS or devfs
         * fd pools (EMFILE wedging /dev kernel-wide). */
        if (fd_mask) {
            int leaked = 0;
            for (int fd = 3; fd < 64; fd++) {
                if (fd_mask & (1ULL << fd)) { close(fd); leaked++; }
            }
            /* A command leaves its files to the system when it ends, as on Linux. */
            if (duneos_supervisor_fd_reclaim_log_level(was_pending || fg_child, forced)
                == DUNEOS_EXIT_LOG_DEBUG)
                klog_d(TAG, "'%s' stopped holding %d fd(s) — reclaimed", name, leaked);
            else
                klog_w(TAG, "'%s' leaked %d fd(s) — reclaimed", name, leaked);
        }

        /* Always at warning level, unlike the fds: a directory closed here was never given
         * back by the app, however it ended, and the line is the trace that the reap ran. */
        if (dirs_reaped)
            klog_w(TAG, "'%s' left %d dir(s) open — reclaimed", name, dirs_reaped);

        /* Free the exiting app FIRST, so by the time the observer launches
         * dependent services (Phase 25.4 `after:`) the slot is fully free
         * and any kernel resources the app held (SPI handles, GPIO claims,
         * heap pool) have been released. Otherwise a dependent service can
         * race the unloading app for the same device.
         *
         * (Historical note: this block used to interleave vTaskDelay(1)
         * yields between the heap operations to dodge a hard reset during
         * crash storms. Root cause was the self-deleting app task parking
         * in the backend's termination list — see the exit protocol comment at
         * the top of this file. With the suspend+delete protocol the TCB is
         * fully released before we get here, so the yields are gone.) */
        /* The app's own task, deleted by force or by a fault, may have held an object's internal lock too. */
        lazy_sync_reap(slot, slot_gen, name, threads_stopped + ((forced || crashed) ? 1u : 0u));
        s_loader_ops.unload(app);
        slot_heap_free(slot);           /* free per-app heap pool */
        /* Phase 22: free the static stack buffer — the unconditional
         * osal_task_delete above (C2) guarantees the TCB and stack are no longer
         * referenced by the backend. */
        duneos_stack_stash_t kept_stack = { NULL, 0 };
        if (slot->stack_mem) {
            if (should_restart) {
                kept_stack.ptr  = slot->stack_mem;
                kept_stack.size = slot->stack_size;
            } else {
                duneos_supervisor_arena_free(slot->stack_mem);
            }
            slot->stack_mem  = NULL;
            slot->stack_size = 0;
        }
        if (mailbox) osal_queue_destroy(mailbox);
        slot_give_back(slot);

        /* Only now is the child fully gone: its neighbours in a pipeline see the
         * end of its stream or the loss of its reader, then its code reaches
         * the parent. */
        if (fg_ext && fg_ext->out) {
            fg_ext->out->writer_done = true;
            osal_sem_give(fg_ext->out->data);
        }
        if (fg_ext && fg_ext->in) {
            fg_ext->in->reader_gone = true;
            osal_sem_give(fg_ext->in->room);
        }
        if (fg_child) {
            int   final = code;
            void *ext   = NULL;
            bool  release = false;
            sv_lock();
            bool found = duneos_child_finish_ex(&s_children, slot, slot_gen, code, forced,
                                                &final, &ext, &release);
            /* A reference of our own: the parent may take the code and let go as soon as the lock is. */
            if (found && ext && !release) __atomic_add_fetch(&((child_ext_t *)ext)->refs, 1, __ATOMIC_ACQ_REL);
            sv_unlock();
            if (found && release) child_ext_free(ext);
            else if (found && ext) {
                child_ext_t *fx = ext;
                child_args_drop(fx);
                osal_sem_give(fx->wake);
                if (s_child_event) osal_sem_give(s_child_event);
                child_ext_unref(fx);
            }
        }

        if (should_restart) {
            /* Relaunch inherits same policy so restarts persist */
            int rerr = launch_policy_keeping(rpath, policy, &kept_stack, NULL);
            void *unused = duneos_stack_stash_drain(&kept_stack);
            if (unused) duneos_supervisor_arena_free(unused);
            if (rerr != 0) {
                klog_e(TAG, "'%s' relaunch FAILED (err %d) — service will not restart",
                       name, rerr);
                if (s_home_path[0] && strcmp(rpath, s_home_path) == 0)
                    recover_foreground(rpath, "the home app could not restart");
            } else {
                klog_i(TAG, "'%s' restarted", name);
            }
            sv_lock();
            s_want_restart--;
            sv_unlock();
        }

        /* ADR 031 navigation-stack handoff: a parent that called
         * duneos_supervisor_chain() has now exited (freeing its RAM) — launch
         * the child in its place and arm the watch so the parent is relaunched
         * when the child exits. Conversely, if the app that just exited is the
         * watched child, relaunch the parent. Mutually exclusive per exit. */
        if (handoff) {
            const char *cb = strrchr(chain_child, '/');
            cb = cb ? cb + 1 : chain_child;
            strlcpy(s_chain_watch_name, cb, sizeof(s_chain_watch_name));
            char *dot = strchr(s_chain_watch_name, '.');
            if (dot) *dot = '\0';
            strlcpy(s_chain_launch_path, rpath, sizeof(s_chain_launch_path));
            if (!s_home_path[0] && policy == DUNEOS_RESTART_ALWAYS &&
                strcmp(name, s_ladder_name) != 0)
                strlcpy(s_home_path, rpath, sizeof(s_home_path));
            klog_i(TAG, "handoff: '%s' exited → launching '%s'", name, chain_child);
            int cerr = duneos_supervisor_launch_policy(chain_child, DUNEOS_RESTART_NO);
            if (cerr != 0) {
                klog_e(TAG, "handoff: child '%s' did not start (err %d) — next: bringing '%s' back",
                       chain_child, cerr, rpath);
                s_chain_watch_name[0]  = '\0';
                s_chain_launch_path[0] = '\0';
                recover_foreground(rpath, "child launch failed");
            }
        } else if (s_chain_watch_name[0] && strcmp(name, s_chain_watch_name) == 0) {
            char parent[DUNEOS_PATH_MAX];
            strlcpy(parent, s_chain_launch_path, sizeof(parent));
            s_chain_watch_name[0]  = '\0';
            s_chain_launch_path[0] = '\0';
            klog_i(TAG, "handoff: '%s' exited → relaunching '%s'", name, parent);
            recover_foreground(parent, "the parent could not return");
        } else if (s_home_path[0] && strcmp(rpath, DUNEOS_RECOVER_APP_PATH) == 0) {
            if (duneos_recover_screen_dismissed(code)) {
                klog_i(TAG, "handoff: the fallback screen left — opening the home app");
                recover_foreground(s_home_path, "the fallback screen was dismissed");
            } else {
                klog_e(TAG, "handoff: the fallback screen failed (exit %d) — waiting for another app, restart in %u s",
                       code, (unsigned)(DUNEOS_RECOVER_LIMBO_MS / 1000u));
                recover_enter_limbo();
            }
        } else if (s_limbo && s_home_path[0]) {
            klog_i(TAG, "handoff: '%s' exited — retrying the home app", name);
            recover_foreground(s_home_path, "retry after another exit");
        }

        /* Phase 25.4: notify registered observers (init.c uses this for the
         * `after:` dependency mechanism). Called without holding s_lock and
         * AFTER unload so dependent services see a clean state. */
        if (s_exit_observer) s_exit_observer(name, code);

        maybe_signal_all_done();
        /* Signal callers waiting for any app to exit (e.g. shell `run`). */
        osal_sem_give(s_exit_event);
    }
}

/* Called by the pid allocator, which every caller runs under s_lock. */
static bool slot_pid_in_use(int pid)
{
    for (const app_slot_t *s = SLOT_HEAD(); s; s = s->next)
        if (s->life.active && s->pid == pid) return true;
    return false;
}

/* ----- public API -------------------------------------------------------- */

/* ----- the terminal of a shell (ADR 087) ----------------------------------- */

static const void *svc_slot_of_task(const void *task, void *ctx);

static const void *tty_self(void)
{
    return osal_task_current();
}

static duneos_child_role_t tty_role(const void *owner)
{
    sv_lock();
    duneos_child_role_t r = duneos_child_role(&s_children, owner, osal_task_current(),
                                              svc_slot_of_task, NULL);
    sv_unlock();
    return r;
}

/* Ctrl-C: every program of the owner's foreground is asked to stop, as a stop by name would, with
 * the status of an interrupt; each ends at its next safe point or is forced after the grace
 * period (ADR 060). */
static int tty_interrupt(const void *owner)
{
    duneos_child_ref_t refs[DUNEOS_CHILD_MAX];
    osal_task_t        tasks[DUNEOS_CHILD_MAX];

    sv_lock();
    int n = duneos_child_foreground(&s_children, owner, svc_slot_of_task, NULL, refs);
    for (int i = 0; i < n; i++) {
        app_slot_t *s = (app_slot_t *)refs[i].slot;
        tasks[i] = NULL;
        if (!s || s->gen != refs[i].gen) continue;
        duneos_child_mark_stop_slot(&s_children, s, refs[i].gen, DUNEOS_CHILD_EXIT_INTR);
        tasks[i] = slot_request_stop(s, SIGINT);
    }
    sv_unlock();

    for (int i = 0; i < n; i++)
        if (tasks[i]) duneos_vfs_task_wake(tasks[i]);
    return n;
}

static bool tty_stdin_nonblock(int set)
{
    app_slot_t     *slot = slot_by_task_unsafe(osal_task_current());
    duneos_child_t *c    = slot ? slot->child : NULL;
    if (!c) return false;
    if (set >= 0) c->nonblock0 = set != 0;
    return c->nonblock0;
}

static bool tty_stdin_redirected(void)
{
    int fd = 0;
    return duneos_supervisor_child_stdio(&fd, false) != 0 || fd != 0;
}

static const duneos_tty_host_ops_t s_tty_host = {
    .self           = tty_self,
    .role           = tty_role,
    .interrupt      = tty_interrupt,
    .stop_pending   = duneos_supervisor_stop_pending,
    .stdin_nonblock = tty_stdin_nonblock,
    .stdin_redirected = tty_stdin_redirected,
};

static duneos_tty_t s_tty = DUNEOS_TTY_INIT(&s_tty_host);

duneos_tty_t *duneos_console_tty(void)
{
    return &s_tty;
}

static const duneos_stdin_hooks_t s_stdin_hooks = {
    .fcntl  = duneos_tty_stdin_fcntl,
    .ioctl  = duneos_tty_stdin_ioctl,
    .select = duneos_tty_stdin_select,
};

int duneos_supervisor_init(void)
{
    __atomic_store_n(&s_slot_head, NULL, __ATOMIC_RELEASE);   /* slots are allocated lazily on first launch */
    s_active_count = 0;
    duneos_child_table_init(&s_children);
    s_children.pid_in_use = slot_pid_in_use;
    duneos_vfs_set_stdin_hooks(&s_stdin_hooks);
    duneos_vfs_section_leave_hook = duneos_supervisor_io_leave;
    duneos_vfs_section_enter_hook = duneos_supervisor_io_enter;
    duneos_lfs_progress_hook = duneos_supervisor_io_progress;
    if (duneos_idle_guard_start() < 0) klog_w(TAG, "idle guard not started");
    s_child_event = osal_sem_create_binary();

    s_lock = osal_mutex_create();
    if (!s_lock) return -ENOMEM;

    /* Reserve the app arena NOW — before any app launches and before WiFi/lwIP
     * start fragmenting the general heap. This is the whole point: grab a big
     * contiguous block while one still exists. */
    app_arena_init();

    s_exit_queue = osal_queue_create(DUNEOS_MAX_RUNNING_APPS, sizeof(exit_msg_t));
    if (!s_exit_queue) return -ENOMEM;

    /* Binary semaphore: taken by wait_all, given by supervisor when count→0 */
    s_all_done = osal_sem_create_binary();
    if (!s_all_done) return -ENOMEM;

    /* Counting semaphore: one give() per app exit handled by supervisor_task.
     * Capacity sized to absorb back-to-back exits without dropping events. */
    s_exit_event = osal_sem_create_counting(DUNEOS_MAX_RUNNING_APPS * 4, 0);
    if (!s_exit_event) return -ENOMEM;

    /* CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE: supervisor calls duneos_loader_load
     * on restart, which chains fopen → FatFS → SPI DMA — a very deep call
     * stack. 16 KB was tight for a single load; the Phase 25.4 `after:`
     * observer chains MULTIPLE loads in sequence (one per deferred service
     * released by the same exit), so boot-time fan-outs (e.g. splash →
     * usb_shell + kb_iomatrix + g_shell) need headroom. 4 KB overflows into
     * adjacent BSS and corrupts FreeRTOS list pointers. The measured peak is
     * logged by sv_note_stack_peak(). */
    /* Placement hint (C17): core 0. Nothing below relies on it for a delete or
     * a lock: those hold on any core (C2, C9, C20).
     * Dynamic stack, in BYTES; the handle is not needed. */
    osal_task_config_t sv_cfg = {
        .name            = "duneos_sv",
        .func            = supervisor_task,
        .arg             = NULL,
        .stack_size      = SV_STACK_BYTES,
        .priority        = DUNEOS_APP_TASK_PRIORITY + 1,
        .use_psram_stack = false,
        .core_id         = 0,
        .static_tcb      = NULL,
        .static_stack    = NULL,
    };
    osal_set_stack_overflow_handler(stack_overflow_handler);
    if (osal_task_create(&sv_cfg, NULL) != 0) return -ENOMEM;
    duneos_shellpipe_set_child_router(child_stdout_route);
    duneos_shellpipe_set_err_router(child_stderr_route);
    duneos_shellpipe_set_child_reader(child_stdin_read);

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    /* Register on Core 0 now so kernel-task exceptions are caught before any
     * app launches, then on every other core: an app thread, lwIP or USB runs
     * there with no app_task_entry() to install them, and a crash on a core
     * without them skips the abort report. */
    register_exc_handlers(NULL);
    exc_handlers_on_other_cores();
#endif

    /* Software WDT timer: fires every 500 ms from the FreeRTOS timer-daemon
     * task.  Using a timer (not a finite osal_queue_receive timeout) keeps the
     * supervisor task out of the FreeRTOS delayed-task list, which prevents
     * a race with the from-ISR send callers that lack the kernel spinlock. */
    s_wdt_timer = osal_timer_create("sv_wdt", DUNEOS_WDT_CHECK_MS, true,
                                    wdt_timer_cb, NULL);
    if (!s_wdt_timer) return -ENOMEM;
    osal_timer_start(s_wdt_timer);

    klog_d(TAG, "supervisor ready (app slots grow on demand, RAM-limited)");
    return 0;
}

/* HEAP-PSRAM-01: a pool above DUNEOS_POOL_EXTERNAL_MIN on a PSRAM board is one
 * block of external RAM; the arena path serves everything else and is the
 * fallback when PSRAM cannot. Not DMA-capable: apps never hand a pool pointer
 * to a peripheral, every driver copies or bounces (docs/dev/kernel-internals.md). */
static void *heap_pool_alloc(size_t size, bool *external)
{
#ifdef CONFIG_SPIRAM
    const bool psram = true;
#else
    const bool psram = false;
#endif
    *external = false;
    if (duneos_heap_pool_route(psram, size) == DUNEOS_POOL_EXTERNAL_FIRST) {
        void *p = osal_mem_alloc(size, OSAL_MEM_EXTERNAL);
        if (p) {
            *external = true;
            return p;
        }
        klog_w(TAG, "heap pool %zu B: PSRAM alloc failed — internal RAM used", size);
    }
    return duneos_supervisor_arena_alloc(size);
}

static const char *pool_source(const void *p)
{
    if (!p) return "none";
    return ptr_in_arena(p) ? "arena" : "heap";
}

/* Out of line: its frame stays off the load chain that runs on main_task (LEG-37). */
static void __attribute__((noinline))
log_launch_mem(const app_slot_t *slot, size_t largest_before)
{
    duneos_load_stats_t ls = { 0 };
    if (s_loader_ops.get_load_stats) s_loader_ops.get_load_stats(slot->app, &ls);
    klog_launch(TAG, "launch mem: '%s' exec %zu B (exec pool), data %zu B (%s), "
                "heap %lu B (%s), stack %lu B (%s), load transient %zu B, "
                "internal largest before load %zu B, "
                "arena after: largest %zu B free %zu B",
           slot->name, ls.exec_bytes,
           ls.data_bytes,
           ptr_in_arena((const void *)slot->data_pool_base)
               ? "arena" : (ls.data_in_psram ? "psram" : "heap"),
           (unsigned long)slot->heap_pool_size,
           slot->heap_pool_external ? "psram" : pool_source(slot->heap_pool_buf),
           (unsigned long)slot->stack_size, pool_source(slot->stack_mem),
           ls.transient_peak, largest_before,
           duneos_supervisor_mem_largest(DUNEOS_MEMSRC_ARENA),
           duneos_supervisor_mem_free(DUNEOS_MEMSRC_ARENA));
}

/* SUP-03: `keep` is the stack of the instance being restarted, held through the
 * relaunch so the new image's data pool cannot take the span it sits in. Only the
 * restart path passes one, so no unrelated launch can take it. */
static int launch_policy_keeping_impl(const char *path, duneos_restart_policy_t policy,
                                      duneos_stack_stash_t *keep, duneos_child_t *child)
{
    if (!path) return -EINVAL;

    sv_lock();
    app_slot_t *slot = slot_alloc();
    if (!slot) {
        sv_unlock();
        klog_e(TAG, "alloc failed: app slot (heap: largest %zu B, free %zu B)",
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        return -ENOMEM;
    }
    /* Name the slot NOW from the path basename — the manifest name only lands
     * after the (slower) load below, but the exit observer's `after:` matching
     * and the `service` listing need a stable, non-blank name for the whole
     * time the slot is active. Without this, an app that exits quickly (e.g.
     * splash) can be observed with a blank name, so `after: splash` never
     * matches and the dependent service is never released.
     * Stash the previous occupant's name first so the circuit-breaker's
     * same-app check below keeps comparing against the right thing. */
    slot->chain_child[0] = '\0';   /* fresh slot: no pending handoff */
    slot->fd_mask = 0;             /* fresh slot: no tracked fds yet */
    slot->display_fds = 0;
    char prev_name[DUNEOS_APP_NAME_MAX];
    strlcpy(prev_name, slot->name, sizeof(prev_name));
    {
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        size_t n = 0;
        while (base[n] && base[n] != '.' && n + 1 < sizeof(slot->name)) {
            slot->name[n] = base[n];
            n++;
        }
        slot->name[n] = '\0';
    }
    sv_unlock();

    duneos_app_t *app = NULL;
    size_t largest_before = duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP);
    int err = s_loader_ops.load(path, &app);
    if (err != 0) {
        slot_give_back(slot);
        return err;
    }

    const duneos_app_manifest_t *m = s_loader_ops.get_manifest(app);

    /* POSIX-05: the file actions of a posix_spawn are opened as the child, with
     * the child's manifest, before anything of it is committed. */
    if (child && child->ext) {
        int srv = child_stdio_open(child->ext, m->permissions);
        if (srv != 0) {
            s_loader_ops.unload(app);
            slot_give_back(slot);
            return srv;
        }
    }

    /* Phase 24.7 circuit breaker: PRESERVE state across automatic restarts of
     * the same app, but RESET when the slot starts hosting a different app
     * (manual launch of something new). Compare against the existing
     * slot->name BEFORE we overwrite it. */
    bool same_app_as_before = (prev_name[0] != '\0' &&
                               strcmp(prev_name, m->name) == 0);

    strlcpy(slot->name, m->name, sizeof(slot->name));
    /* A service launched again by any path is no longer stopped. Matched on
     * the manifest name, which is what `service` shows and takes, and only
     * once the load succeeded so a failed launch keeps the record. */
    sv_lock();
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next)
        if (s != slot && !s->life.active && s->life.stopped && strcmp(s->name, m->name) == 0)
            s->life.stopped = false;
    sv_unlock();
    strlcpy(slot->restart_path, path, sizeof(slot->restart_path));
    slot->restart_policy = policy;
    slot->perms = m->permissions;
    slot->display_fds = 0;
    slot->display_pending = false;
    slot->app = app;

    if (!same_app_as_before) {
        slot->restart_count             = 0;
        slot->breaker_window            = (duneos_breaker_window_t){ 0 };
        slot->breaker_max_crashes       = 0;   /* 0 = use DEFAULT_MAX */
        slot->breaker_window_ms         = 0;   /* 0 = use DEFAULT_MS  */
        slot->breaker_tripped           = false;
    }
    /* If it's the same app being restarted by the supervisor loop, leave the
     * breaker fields alone — they're updated in supervisor_task on each exit,
     * and that's the entire point of the breaker. */

    /* Phase 20: per-app heap pool. The handle is published only once the
     * generation has moved (below): a thread of the previous instance must
     * never see this pool under its own generation. */
    slot->heap_pool_buf  = NULL;
    slot->heap_handle    = NULL;
    slot->heap_pool_size = 0;
    slot->heap_pool_external = false;
    multi_heap_handle_t pool_heap = NULL;
    size_t              pool_free_empty = 0;
    if (m->heap_size >= MULTI_HEAP_MIN_SIZE) {
        slot->heap_pool_buf = heap_pool_alloc(m->heap_size, &slot->heap_pool_external);
        if (slot->heap_pool_buf) {
            slot->heap_pool_size = m->heap_size;
            pool_heap = multi_heap_register(slot->heap_pool_buf, slot->heap_pool_size);
            pool_free_empty = multi_heap_free_size(pool_heap);
            klog_d(TAG, "'%s' heap pool: %lu B @ %p (%s)",
                   slot->name, (unsigned long)m->heap_size, slot->heap_pool_buf,
                   slot->heap_pool_external ? "psram"
                       : ptr_in_arena(slot->heap_pool_buf) ? "arena" : "kernel heap");
        }
    }
    /* Without a pool its malloc would go to the general heap, whose blocks the
     * pointer validation does not accept: every read into one is EFAULT. */
    if (duneos_launch_heap_check(m->heap_size, MULTI_HEAP_MIN_SIZE,
                                 slot->heap_pool_buf != NULL) != 0) {
#ifdef CONFIG_SPIRAM
        klog_e(TAG, "alloc failed: '%s' heap pool %lu B (psram: largest %zu B, free %zu B; "
                    "heap: largest %zu B, free %zu B) — launch refused",
               slot->name, (unsigned long)m->heap_size,
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_PSRAM),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_PSRAM),
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
#else
        klog_e(TAG, "alloc failed: '%s' heap pool %lu B (arena: largest %zu B, "
                    "free %zu B; heap: largest %zu B, free %zu B) — launch refused",
               slot->name, (unsigned long)m->heap_size,
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_ARENA),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_ARENA),
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
#endif
        s_loader_ops.unload(app);
        slot->app = NULL;
        slot_give_back(slot);
        return -ENOMEM;
    }

    /* Phase 20: record data pool bounds for syscall pointer validation */
    if (s_loader_ops.get_data_pool)
        s_loader_ops.get_data_pool(app, &slot->data_pool_base, &slot->data_pool_size);
    slot->environ_slot = s_loader_ops.get_environ
        ? (char ***)s_loader_ops.get_environ(app) : NULL;

    /* Phase 20: software WDT */
    slot->wdt_timeout_ms = m->wdt_timeout_ms;
    slot->wdt_last_kick_ms = osal_uptime_ms();

    slot->mailbox = osal_queue_create(DUNEOS_MAILBOX_DEPTH, sizeof(duneos_msg_t));
    /* Mailbox failure is non-fatal — messaging just won't work */

    uint32_t stack = m->stack_size > 0 ? m->stack_size : DUNEOS_APP_DEFAULT_STACK;

    /* Phase 22: allocate the task stack ourselves so we know its exact bounds.
     * osal_task_create_static (caller-owned buffers) requires an external stack buffer and a
     * StaticTask_t (TCB) that both outlive the task — both live in app_slot_t.
     * Aligning to 16 bytes satisfies Xtensa's CALL0/CALL8 ABI requirements. */
    slot->stack_mem = keep ? duneos_stack_stash_take(keep, stack) : NULL;
    if (!slot->stack_mem)
        slot->stack_mem = duneos_supervisor_arena_aligned_alloc(16, stack);
    klog_d(TAG, "'%s' stack: %lu B @ %p (%s)", slot->name, (unsigned long)stack,
           slot->stack_mem, ptr_in_arena(slot->stack_mem) ? "arena" : "kernel heap");
    slot->stack_size = stack;
    if (!slot->stack_mem) {
        s_loader_ops.unload(app);
        slot_heap_free(slot);
        if (slot->mailbox) osal_queue_destroy(slot->mailbox);
        klog_e(TAG, "alloc failed: '%s' stack %lu B (arena: largest %zu B, free %zu B; "
                    "heap: largest %zu B, free %zu B)",
               slot->name, (unsigned long)stack,
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_ARENA),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_ARENA),
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        slot_give_back(slot);
        return -ENOMEM;
    }

    /* Before the task exists: once it runs it may exit and the app be unloaded. */
    log_launch_mem(slot, largest_before);

    /* Increment before the task-create call: the new task may exit and the supervisor
     * may process the exit before this task resumes after the yield inside
     * osal_task_create_static, causing s_active_count to underflow to -1 if we increment
     * after. */
    /* The generation moves before the task exists. The new instance's own
     * exit, the stack hook and restart/stop read it once its task is set, so
     * they see the new value; the WDT reads it with the task under s_gen_mux,
     * so its snapshot is never the old task paired with the new value. No
     * message of the old instance can carry it. */
    sv_lock();
    duneos_slot_run(&slot->life, &s_active_count);
    slot->launch_ms = osal_uptime_ms();
    slot->pid = child ? child->pid : duneos_child_alloc_pid(&s_children);
    osal_critical_enter(&s_gen_mux);
    slot->gen++;
    osal_critical_exit(&s_gen_mux);
    osal_critical_enter(&slot->pool_mux);
    slot->heap_handle     = pool_heap;
    slot->heap_free_empty = pool_free_empty;
    slot->threads         = 0;
    osal_critical_exit(&slot->pool_mux);
    slot->child = child;
    if (child) duneos_child_bind(child, slot, slot->gen);
    sv_unlock();

    /* heap_size 0 is the common case of a command: it runs out of the captured
     * pool, bounded and reclaimed at reap, as it did in the shell's task. */
    if (duneos_child_wants_cappool(child, pool_heap != NULL))
        slot_borrow_cappool(slot, "foreground child");

    /* IDF v6+: stack depth is in BYTES. StaticTask_t lives in slot->tcb and
     * the stack buffer in slot->stack_mem — both caller-owned, so OSAL does
     * NOT allocate (static_stack != NULL) and must remain valid until the task
     * is deleted. Placement hint: core 0 (C17). */
    osal_task_config_t app_cfg = {
        .name            = slot->name,
        .func            = app_task_entry,
        .arg             = slot,
        .stack_size      = stack,
        .priority        = DUNEOS_APP_TASK_PRIORITY,
        .use_psram_stack = false,          /* caller-owned buffers; ignored */
        .core_id         = 0,
        .static_tcb      = &slot->tcb,
        .static_stack    = slot->stack_mem,
    };
    if (osal_task_create_static(&app_cfg, NULL) != 0) {
        sv_lock();
        slot->child = NULL;
        sv_unlock();
        s_loader_ops.unload(app);
        slot_heap_free(slot);
        duneos_supervisor_arena_free(slot->stack_mem);
        slot->stack_mem = NULL;
        if (slot->mailbox) osal_queue_destroy(slot->mailbox);
        klog_e(TAG, "alloc failed: '%s' task create (heap: largest %zu B, free %zu B)",
               slot->name,
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        slot_give_back(slot);
        return -ENOMEM;
    }
    /* slot->task is self-assigned by app_task_entry on its first instruction
     * (see comment there). Assigning it here would create a race where a
     * fast-exiting app delivers its exit_msg before this assignment runs,
     * leaving slot_by_task() returning NULL.                               */

    klog_d(TAG, "launched '%s' (stack %lu B, heap %lu B, wdt %lu ms, restart=%d)",
           slot->name, (unsigned long)stack,
           (unsigned long)m->heap_size, (unsigned long)m->wdt_timeout_ms,
           (int)policy);
    return 0;
}

/* The whole launch is one kernel section: the loader holds its own lock for the whole
 * load, and between the slot being claimed and committed (or released) a task deleted, or
 * ended at a safe point, would leave the slot active with its image loaded for good. The
 * section ends without a safe point; the stop completes where the caller next waits.
 * The load reports progress through the file system sections it opens, so a slow one
 * does not reach the liveness bound. */
static int launch_policy_keeping(const char *path, duneos_restart_policy_t policy,
                                 duneos_stack_stash_t *keep, duneos_child_t *child)
{
    duneos_supervisor_io_enter();
    int rc = launch_policy_keeping_impl(path, policy, keep, child);
    duneos_supervisor_io_leave_nostop();
    return rc;
}

int duneos_supervisor_launch_policy(const char *path,
                                    duneos_restart_policy_t policy)
{
    return launch_policy_keeping(path, policy, NULL, NULL);
}

int duneos_supervisor_launch(const char *path)
{
    return duneos_supervisor_launch_policy(path, DUNEOS_RESTART_NO);
}

bool duneos_supervisor_captured_active(void)
{
    osal_task_t self = osal_task_current();
    osal_critical_enter(&s_cap_mux);
    bool active = duneos_captured_is(&s_cap, self);
    osal_critical_exit(&s_cap_mux);
    return active;
}

int duneos_supervisor_captured_acquire(void)
{
    osal_task_t self = osal_task_current();
    /* Unlocked: only the caller's own slot can match, and it stays active
     * while the caller runs. */
    bool slot_task = slot_by_task(self) != NULL;
    osal_critical_enter(&s_cap_mux);
    int rc = duneos_captured_acquire(&s_cap, self, slot_task);
    osal_critical_exit(&s_cap_mux);
    return rc;
}

void duneos_supervisor_captured_release(void)
{
    osal_task_t self = osal_task_current();
    osal_critical_enter(&s_cap_mux);
    duneos_captured_release(&s_cap, self);
    osal_critical_exit(&s_cap_mux);
}

static void slot_borrow_cappool(app_slot_t *slot, const char *who)
{
    osal_critical_enter(&slot->pool_mux);
    duneos_heap_binding_t b = {
        slot->heap_handle, slot->heap_pool_buf, slot->heap_pool_size, slot->heap_free_empty
    };
    osal_critical_enter(&s_cappool_mux);
    int rc = duneos_cappool_lend(&s_cappool, slot, &b);
    osal_critical_exit(&s_cappool_mux);
    if (rc == 0) {
        slot->heap_handle     = b.handle;
        slot->heap_pool_buf   = b.buf;
        slot->heap_pool_size  = b.size;
        slot->heap_free_empty = b.free_empty;
    }
    osal_critical_exit(&slot->pool_mux);
    if (rc != 0) klog_d(TAG, "%s on the kernel heap (%d)", who, rc);
}

void duneos_supervisor_captured_enter(const duneos_app_manifest_t *m,
                                      jmp_buf *checkpoint)
{
    osal_task_t self = osal_task_current();
    osal_critical_enter(&s_cap_mux);
    (void)duneos_captured_enter(&s_cap, self, m, checkpoint);
    osal_critical_exit(&s_cap_mux);

    /* Unlocked slot lookup: only the caller's own slot can match, and it stays
     * active while the caller runs. A caller that is no slot task cannot hold
     * the run (acquire refused it). */
    app_slot_t *slot = slot_by_task(self);
    if (!slot) return;

    sv_lock();
    uint64_t fds = slot->fd_mask;
    sv_unlock();
    osal_critical_enter(&s_cap_mux);
    duneos_captured_fd_snapshot(&s_cap, self, fds);
    osal_critical_exit(&s_cap_mux);

    slot_borrow_cappool(slot, "captured run");
}

static void captured_close_fd(int fd)
{
    (void)close(fd);
}

/* The run's fds are tracked on the shell's slot, which would hold them until
 * the shell exits (H1 of SHELL-02); the shell's own, opened before the run,
 * are in the enter snapshot and stay. */
static void captured_reclaim_fds(app_slot_t *slot, osal_task_t self)
{
    sv_lock();
    uint64_t mask = slot->fd_mask;
    osal_critical_enter(&s_cap_mux);
    uint64_t leaked = duneos_captured_fd_leaked(&s_cap, self, mask);
    osal_critical_exit(&s_cap_mux);
    slot->fd_mask &= ~leaked;
    slot->display_fds &= ~leaked;
    sv_unlock();
    if (!leaked) return;

    int n = duneos_captured_fd_close(leaked, captured_close_fd);
    klog_w(TAG, "captured run leaked %d fd(s) — reclaimed", n);
}

void duneos_supervisor_captured_leave(void)
{
    osal_task_t self = osal_task_current();
    app_slot_t *slot = slot_by_task(self);
    if (slot) {
        captured_pool_return(slot);
        captured_reclaim_fds(slot, self);
        int dirs = dirs_reap(slot, true);
        if (dirs) klog_w(TAG, "captured run leaked %d dir(s) — reclaimed", dirs);
    }

    osal_critical_enter(&s_cap_mux);
    duneos_captured_leave(&s_cap, self);
    osal_critical_exit(&s_cap_mux);
}

int duneos_supervisor_captured_exit_code(void)
{
    osal_task_t self = osal_task_current();
    osal_critical_enter(&s_cap_mux);
    int code = duneos_captured_last_code(&s_cap, self);
    osal_critical_exit(&s_cap_mux);
    return code;
}

/* Only once `task` is deleted: before that, its body could still longjmp to
 * the checkpoint this drops. The relaunched host reuses the slot's TCB, so
 * the same handle would otherwise match the dead run. */
static void captured_reap(osal_task_t task)
{
    osal_critical_enter(&s_cap_mux);
    duneos_captured_reap(&s_cap, task);
    osal_critical_exit(&s_cap_mux);
}

/* ----- PERM-01: call-time FS_WRITE (ADR 046), FS_READ and devices (047) -- */

/* The app instance a task allocates for (TLSF-01): the slot, the generation
 * it had when the task was created, and the pool it had then. */
typedef struct {
    app_slot_t        *slot;
    uint32_t           gen;
    bool               pooled;
    bool               counted;  /* holds one of slot->threads */
    bool               is_slot_task;
    duneos_mem_range_t pool;
} heap_owner_t;

/* Threads are not slot tasks: their owner travels in a pthread key, whose
 * destructor frees it when the thread ends however it ends. */
/* POSIX-03: what a joiner waits on instead of ESP-IDF's uninterruptible join.
 * One per joinable thread an app creates, from creation until the join (or
 * the detach, once the thread has ended) frees it. */
typedef struct join_rec {
    struct join_rec *next;
    pthread_t        id;
    bool             finished;
    bool             detached;
    osal_sem_t       done;
} join_rec_t;

typedef struct {
    void    *(*fn)(void *);
    void     *arg;
    uint32_t  perms;
    char      name[DUNEOS_APP_NAME_MAX];
    heap_owner_t heap;
    join_rec_t  *join;
    duneos_thread_reg_node_t reg;
    bool         deferred;   /* the key destructor has already run once and re-armed itself */
} thread_owner_t;

static join_rec_t     *s_joins;
static osal_spinlock_t s_join_mux = OSAL_SPINLOCK_INIT;

static pthread_key_t  s_owner_key;
static pthread_once_t s_owner_once = PTHREAD_ONCE_INIT;
static bool           s_owner_key_ok;

/* Released against the generation it was taken under: a relaunch has reset
 * the count of the new instance, which this thread is not part of. */
static void heap_owner_uncount(heap_owner_t *h)
{
    if (!h->counted) return;
    app_slot_t *s = h->slot;
    osal_critical_enter(&s->pool_mux);
    if (s->gen == h->gen && s->threads > 0)
        __atomic_store_n(&s->threads, s->threads - 1, __ATOMIC_RELEASE);
    osal_critical_exit(&s->pool_mux);
    h->counted = false;
}

static void join_rec_discard(join_rec_t *r);

/* A thread the reap has claimed waits here, on its own exit path, until the reap
 * has stopped it (and deletes it) or dropped the claim (threads_reap). */
static void thread_wait_while_claimed(thread_owner_t *o, bool begin_leave)
{
    for (;;) {
        osal_critical_enter(&s_thr_mux);
        bool free_to_go = begin_leave ? duneos_thread_reg_begin_leave(&o->reg)
                                      : duneos_thread_reg_may_unlink(&o->reg);
        osal_critical_exit(&s_thr_mux);
        if (free_to_go) return;
        osal_delay_ms(1);
    }
}

static void thread_owner_free(thread_owner_t *o)
{
    if (o->reg.task && o->reg.task == osal_task_current())
        thread_wait_while_claimed(o, false);
    osal_critical_enter(&s_thr_mux);
    duneos_thread_reg_remove(&s_thr_reg, &o->reg);
    osal_critical_exit(&s_thr_mux);
    heap_owner_uncount(&o->heap);
    /* A thread that never reached its end (stopped with its app) leaves a record
     * nobody will join. */
    if (o->join) join_rec_discard(o->join);
    free(o);
}

/* ESP-IDF runs a thread's key destructors in the order the thread set the
 * values, and this record was the first: the app's own destructors (app code,
 * app heap, frees that resolve their owner through this key) come after it.
 * A destructor may set a value again and ESP-IDF then processes it after all
 * the others, so the first call re-arms the record and only the second one,
 * after every app destructor, unlinks the node the reap is waiting on.
 * Only in the thread's own context: the destructors of a thread deleted by
 * force run outside that thread, where a value set would land on the wrong task. */
static void thread_owner_release(void *p)
{
    thread_owner_t *o = p;
    if (!o->deferred && o->reg.task == osal_task_current()) {
        o->deferred = true;
        if (pthread_setspecific(s_owner_key, o) == 0) return;
    }
    thread_owner_free(o);
}

/* The reap asked this thread to leave (threads_reap). Detached first, so the
 * exit frees ESP-IDF's pthread record whether or not anybody joins it. */
static void thread_exit_point(pthread_mutex_t *release)
{
    if (!__atomic_load_n(&s_owner_key_ok, __ATOMIC_ACQUIRE)) return;
    const thread_owner_t *o = pthread_getspecific(s_owner_key);
    if (!o || !__atomic_load_n(&o->reg.exit_req, __ATOMIC_ACQUIRE)) return;
    if (release) (void)pthread_mutex_unlock(release);
    /* pthread_detach takes ESP-IDF's thread-list lock and pthread_exit runs
     * the key destructors before taking it: a delete landing anywhere in this
     * path would skip the destructors (the node never unlinks) or die holding
     * that lock, which hangs every pthread call. The reap waits for a thread
     * flagged here instead. */
    thread_wait_while_claimed((thread_owner_t *)o, true);
    (void)pthread_detach(pthread_self());
    pthread_exit(NULL);
}

static void owner_key_init(void)
{
    if (pthread_key_create(&s_owner_key, thread_owner_release) == 0)
        __atomic_store_n(&s_owner_key_ok, true, __ATOMIC_RELEASE);
}

/* NULL when no app owns the caller. A slot task's record is built in `tmp`;
 * a thread's is the one it was created with. */
static const heap_owner_t *heap_owner(heap_owner_t *tmp)
{
    app_slot_t *slot = slot_by_task_unsafe(osal_task_current());
    if (slot) {
        tmp->slot         = slot;
        tmp->gen          = slot->gen;
        tmp->pooled       = slot->heap_handle != NULL;
        tmp->counted      = false;
        tmp->is_slot_task = true;
        tmp->pool.base    = (uintptr_t)slot->heap_pool_buf;
        tmp->pool.size    = slot->heap_pool_size;
        return tmp;
    }
    if (!__atomic_load_n(&s_owner_key_ok, __ATOMIC_ACQUIRE)) return NULL;
    const thread_owner_t *o = pthread_getspecific(s_owner_key);
    return o && o->heap.slot ? &o->heap : NULL;
}

int duneos_supervisor_current_owner(uint32_t *perms, const char **name)
{
    osal_task_t self = osal_task_current();
    /* Unlocked: only this task enters or leaves its own capture, and the
     * reap runs after it is deleted. */
    if (duneos_captured_is(&s_cap, self)) {
        const duneos_app_manifest_t *m = s_cap.manifest;
        *perms = m->permissions;
        *name  = m->name;
        return 0;
    }
    app_slot_t *slot = slot_by_task(self);
    if (slot) {
        *perms = slot->perms;
        *name  = slot->name;
        return 0;
    }
    if (__atomic_load_n(&s_owner_key_ok, __ATOMIC_ACQUIRE)) {
        const thread_owner_t *o = pthread_getspecific(s_owner_key);
        if (o) {
            *perms = o->perms;
            *name  = o->name;
            return 0;
        }
    }
    *perms = 0;
    *name  = osal_task_name(NULL);
    return -ESRCH;
}

/* Kept out of line: klog's formatting frame and the names buffer must not sit
 * on the allowed path, which captured bins reach on the shell's stack, `find`
 * and `du` recursively (LEG-37). */
static void __attribute__((noinline, cold))
fs_deny_log(const char *name, bool owned, duneos_fs_op_t op, const char *path,
            uint32_t missing)
{
    char bits[48];
    if (missing == DUNEOS_FS_PERM_UNMAPPED)
        strcpy(bits, "unmapped device");
    else {
        memcpy(bits, "no ", 3);
        duneos_perm_names(missing, bits + 3, sizeof(bits) - 3);
    }
    klog_w(TAG, "%s '%s': %s %s denied, %s",
           owned ? "app" : "unattributed task", name ? name : "?",
           duneos_fs_op_name(op), path ? path : "(null)", bits);
}

static char s_display_spidev[16];

void duneos_supervisor_set_display_node(const char *name)
{
    strlcpy(s_display_spidev, name ? name : "", sizeof(s_display_spidev));
}

int duneos_supervisor_fs_permit(duneos_fs_op_t op, const char *path, int flags)
{
    /* An open that failed after its permit leaves the mark: the next open starts clean. */
    app_slot_t *slot = op == DUNEOS_FS_OP_OPEN ? slot_by_task(osal_task_current()) : NULL;
    if (slot) slot->display_pending = false;

    uint32_t need = duneos_fs_perm_needed(op, path, flags);
    if (need == 0) return 0;

    uint32_t    perms;
    const char *name;
    int owned = duneos_supervisor_current_owner(&perms, &name);
    uint32_t missing = need == DUNEOS_FS_PERM_UNMAPPED ? need : need & ~perms;
    if (missing == 0) {
        if (slot) {
            const char *spidev = s_display_spidev[0] ? s_display_spidev : NULL;
            slot->display_pending = (perms & DUNEOS_PERM_FB) &&
                                    duneos_recover_is_display_node(path, spidev);
        }
        return 0;
    }
    fs_deny_log(name, owned == 0, op, path, missing);
    return -EACCES;
}

static join_rec_t *join_rec_new(void)
{
    join_rec_t *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->done = osal_sem_create_binary();
    if (!r->done) {
        free(r);
        return NULL;
    }
    return r;
}

static void join_rec_free(join_rec_t *r)
{
    osal_sem_destroy(r->done);
    free(r);
}

/* Takes the record of thread `t` off the list: the one joiner owns it. */
static join_rec_t *join_claim(pthread_t t)
{
    join_rec_t *r = NULL;
    osal_critical_enter(&s_join_mux);
    for (join_rec_t **pp = &s_joins; *pp; pp = &(*pp)->next) {
        if ((*pp)->id == t) {
            r = *pp;
            *pp = r->next;
            break;
        }
    }
    osal_critical_exit(&s_join_mux);
    return r;
}

/* Frees `r` when it is still on the list: a joiner that has claimed it frees it itself. */
static void join_rec_discard(join_rec_t *r)
{
    bool found = false;
    osal_critical_enter(&s_join_mux);
    for (join_rec_t **pp = &s_joins; *pp; pp = &(*pp)->next) {
        if (*pp == r) {
            *pp = r->next;
            found = true;
            break;
        }
    }
    osal_critical_exit(&s_join_mux);
    if (found) join_rec_free(r);
}

/* A joiner interrupted by a signal puts the record back for the next join. */
static void join_unclaim(join_rec_t *r)
{
    osal_critical_enter(&s_join_mux);
    r->next = s_joins;
    s_joins = r;
    osal_critical_exit(&s_join_mux);
}

/* The thread is done with its record: a joiner is woken, or a detached
 * thread's record freed. Nothing touches `r` after the give. */
static void join_rec_finish(join_rec_t *r)
{
    if (!r) return;
    bool free_it;
    osal_critical_enter(&s_join_mux);
    r->finished = true;
    free_it = r->detached;
    if (free_it) {
        for (join_rec_t **pp = &s_joins; *pp; pp = &(*pp)->next) {
            if (*pp == r) {
                *pp = r->next;
                break;
            }
        }
    }
    osal_critical_exit(&s_join_mux);
    if (free_it) join_rec_free(r);
    else osal_sem_give(r->done);
}

static void *owned_thread_entry(void *p)
{
    thread_owner_t *o = p;
    void *(*fn)(void *) = o->fn;
    void *arg = o->arg;
    /* Ownerless, the thread would take the kernel heap and its frees would
     * miss the pool: it never runs the app's code instead. */
    if (pthread_setspecific(s_owner_key, o) != 0) {
        klog_e(TAG, "'%s': thread owner not recorded — thread not started", o->name);
        thread_owner_free(o);
        return NULL;
    }
    osal_critical_enter(&s_thr_mux);
    o->reg.task = osal_task_current();
    osal_critical_exit(&s_thr_mux);
    join_rec_t *join = o->join;
    void *ret = fn(arg);
    o->join = NULL;
    join_rec_finish(join);
    return ret;
}

/* Ownership is transitive: a thread created by a thread belongs to the same
 * instance. Counted only while that instance is live. */
static void heap_owner_inherit(heap_owner_t *dst)
{
    heap_owner_t tmp;
    const heap_owner_t *src = heap_owner(&tmp);
    if (!src) {
        memset(dst, 0, sizeof(*dst));
        return;
    }
    *dst = *src;
    dst->is_slot_task = false;
    dst->counted      = false;
    app_slot_t *s = dst->slot;
    osal_critical_enter(&s->pool_mux);
    if (duneos_app_owner_resolve(true, dst->gen, dst->pooled, s->life.active, s->gen,
                                 s->heap_handle != NULL) == DUNEOS_OWNER_LIVE) {
        __atomic_store_n(&s->threads, s->threads + 1, __ATOMIC_RELEASE);
        dst->counted = true;
    }
    osal_critical_exit(&s->pool_mux);
}

static int pthread_create_impl(pthread_t *t, const pthread_attr_t *attr,
                               void *(*fn)(void *), void *arg)
{
    uint32_t    perms;
    const char *name;
    if (duneos_supervisor_current_owner(&perms, &name) != 0)
        return pthread_create(t, attr, fn, arg);

    pthread_once(&s_owner_once, owner_key_init);
    if (!__atomic_load_n(&s_owner_key_ok, __ATOMIC_ACQUIRE)) return EAGAIN;

    thread_owner_t *o = malloc(sizeof(*o));
    if (!o) return EAGAIN;
    o->fn    = fn;
    o->arg   = arg;
    o->perms = perms;
    strlcpy(o->name, name, sizeof(o->name));
    heap_owner_inherit(&o->heap);
    o->join = NULL;
    o->deferred = false;
    bool joinable = !attr || attr->detachstate != PTHREAD_CREATE_DETACHED;
    join_rec_t *rec = joinable ? join_rec_new() : NULL;
    o->join = rec;
    osal_critical_enter(&s_thr_mux);
    duneos_thread_reg_add(&s_thr_reg, &o->reg, o->heap.slot, o->heap.gen);
    osal_critical_exit(&s_thr_mux);

    /* The WiFi task runs at osal_max_priority() - 1: an app thread stays below it. */
    duneos_thread_place_t place = attr ? duneos_thread_place(attr->schedparam.sched_priority,
                                                             (int)osal_max_priority() - 2,
                                                             (int)osal_core_count())
                                       : (duneos_thread_place_t){ 0, -1 };
    bool placed = (place.prio > 0 || place.core >= 0) && osal_thread_place_next(place.prio, place.core) == 0;
    int rc = pthread_create(t, attr, owned_thread_entry, o);
    if (placed) osal_thread_place_clear();
    if (rc != 0) {
        thread_owner_free(o);
        if (rec) join_rec_free(rec);
        return rc;
    }
    if (rec) {
        osal_critical_enter(&s_join_mux);
        rec->id   = *t;
        rec->next = s_joins;
        s_joins   = rec;
        osal_critical_exit(&s_join_mux);
    }
    return 0;
}

/* ESP-IDF's pthread layer takes its own mutex around the task it makes. */
int duneos_supervisor_pthread_create(pthread_t *t, const pthread_attr_t *attr,
                                     void *(*fn)(void *), void *arg)
{
    return DUNEOS_SECTION(pthread_create_impl(t, attr, fn, arg));
}

/* Deletes every thread the exiting instance created, before its pools go. A
 * victim is claimed under s_thr_mux, which a thread that ends by itself needs to
 * leave or to unlink (its key destructor), so a claimed handle is never a finished
 * task's. The claim is then stopped outside the lock (C20: a stop is not made
 * inside a critical section, C9) and checked again against the sections it may
 * have entered meanwhile: inside one it is resumed and stays a victim for the
 * next pass, outside one it is deleted. A thread created or started while the
 * reap runs is caught by the next pass. */
static unsigned threads_reap(app_slot_t *slot, uint32_t gen, const char *name)
{
    unsigned killed = 0, pending = 0, asked, left = 0;
    osal_critical_enter(&s_thr_mux);
    asked = duneos_thread_reg_request_exit(&s_thr_reg, slot, gen);
    osal_critical_exit(&s_thr_mux);
    /* A thread that leaves by itself returns its ESP-IDF pthread record; one
     * deleted from here leaks it (about 70 B each). */
    for (int w = 0; asked && w < DUNEOS_THREAD_EXIT_WAIT_MS; w++) {
        osal_critical_enter(&s_thr_mux);
        left = duneos_thread_reg_count(&s_thr_reg, slot, gen);
        osal_critical_exit(&s_thr_mux);
        if (!left) break;
        osal_delay_ms(1);
    }
    uint32_t stuck_from = osal_uptime_ms();
    uint32_t seen_activity = 0;
    for (int waited = 0; waited < DUNEOS_THREAD_REAP_WAIT_MS;) {
        osal_critical_enter(&s_thr_mux);
        duneos_thread_reg_node_t *v =
            duneos_thread_reg_next_victim(&s_thr_reg, slot, gen, &pending);
        void *victim = v ? (void *)v->task : NULL;
        osal_critical_exit(&s_thr_mux);
        if (v) {
            osal_task_suspend((osal_task_t)victim);
            osal_critical_enter(&s_thr_mux);
            const bool commit = duneos_thread_reg_commit_victim(v);
            osal_critical_exit(&s_thr_mux);
            if (!commit) {
                osal_task_resume((osal_task_t)victim);
                osal_delay_ms(1);
                continue;
            }
            osal_task_delete((osal_task_t)victim);
            /* The delete runs the thread's key destructors, which unlink it. One that
             * ESP-IDF had already taken off its list before this delete never runs again:
             * its record is unlinked and freed from here. Matched by handle, never by v. */
            osal_critical_enter(&s_thr_mux);
            duneos_thread_reg_node_t *stranded =
                duneos_thread_reg_stranded(&s_thr_reg, slot, gen, victim);
            if (stranded) duneos_thread_reg_remove(&s_thr_reg, stranded);
            osal_critical_exit(&s_thr_mux);
            if (stranded)
                thread_owner_free((thread_owner_t *)((char *)stranded - offsetof(thread_owner_t, reg)));
            pinmux_task_reap(victim);
            killed++;
            continue;
        }
        if (!pending) break;
        osal_critical_enter(&s_thr_mux);
        const unsigned inside = duneos_thread_reg_in_section(&s_thr_reg, slot, gen);
        const uint32_t activity = duneos_thread_reg_activity(&s_thr_reg, slot, gen);
        osal_critical_exit(&s_thr_mux);
        /* A thread stays in its section until the call returns, and the exit of
         * every other app waits for it: a section that shows no entry or exit for
         * the bound is a stuck kernel path, and reboots the board by name. */
        const uint32_t now = osal_uptime_ms();
        if (!inside || activity != seen_activity) {
            seen_activity = activity;
            stuck_from    = now;
        } else if ((uint32_t)(now - stuck_from) >= DUNEOS_STOP_DEFER_MAX_MS) {
            duneos_liveness_guard_expire(name);
        }
        osal_delay_ms(1);
        if (!inside) waited++;
    }
    if (pending)
        klog_e(TAG, "'%s': %u thread(s) did not end before the app's memory was freed",
               name, pending);
    else if (killed)
        klog_w(TAG, "'%s' exited with %u thread(s) still running — stopped by force", name, killed);
    else if (asked)
        klog_d(TAG, "'%s' exited with %u thread(s) still running — they left at a safe point",
               name, asked);
    return killed + pending;
}

/* MAIN-FIX-01 G1: sync objects the calling app made, destroyed with it. */
static duneos_lazy_reg_t s_lazy_reg;
static osal_spinlock_t   s_lazy_mux = OSAL_SPINLOCK_INIT;
/* The instance that last got the "not recorded" warning: one line per app, not per object. */
static const void       *s_lazy_warn_slot;
static uint32_t          s_lazy_warn_gen;

void duneos_supervisor_lazy_note(duneos_lazy_kind_t kind, const void *addr, uintptr_t handle)
{
    heap_owner_t tmp;
    const heap_owner_t *o = heap_owner(&tmp);
    if (!o || !o->slot) return;
    duneos_lazy_node_t *n = malloc(sizeof(*n));
    if (!n) return;
    n->slot   = o->slot;
    n->gen    = o->gen;
    n->kind   = kind;
    n->addr   = addr;
    n->handle = handle;
    osal_critical_enter(&s_lazy_mux);
    bool full = duneos_lazy_reg_refuses(&s_lazy_reg, addr);
    duneos_lazy_node_t *old = full ? NULL : duneos_lazy_reg_add(&s_lazy_reg, n);
    bool warn = full && (s_lazy_warn_slot != o->slot || s_lazy_warn_gen != o->gen);
    if (warn) { s_lazy_warn_slot = o->slot; s_lazy_warn_gen = o->gen; }
    osal_critical_exit(&s_lazy_mux);
    if (full) {
        free(n);
        if (warn)
            klog_w(TAG, "sync object not recorded: %d already tracked", DUNEOS_LAZY_MAX);
        return;
    }
    if (old) {
        if (old->handle != handle) duneos_lazy_sync_destroy(old->kind, old->handle);
        free(old);
    }
}

void duneos_supervisor_lazy_forget(const void *addr)
{
    osal_critical_enter(&s_lazy_mux);
    duneos_lazy_node_t *n = duneos_lazy_reg_forget(&s_lazy_reg, addr);
    osal_critical_exit(&s_lazy_mux);
    free(n);
}

/* Chosen: leak, with one line, the objects of an instance whose threads were stopped by force,
 * rather than destroy only when the internal lock is free. ESP-IDF's destroys take that lock with
 * no timeout (pthread_rwlock_destroy, pthread_cond_destroy) and offer no try-variant, so a probe
 * would itself block; the cost is a few hundred bytes, the alternative a wedged supervisor. */
static void lazy_sync_reap(app_slot_t *slot, uint32_t gen, const char *name, unsigned stopped)
{
    bool destroy = duneos_lazy_reap_action(stopped) == DUNEOS_LAZY_REAP_DESTROY;
    unsigned destroyed = 0, kept = 0, leaked = 0;
    for (;;) {
        osal_critical_enter(&s_lazy_mux);
        duneos_lazy_node_t *n = duneos_lazy_reg_take(&s_lazy_reg, slot, gen);
        osal_critical_exit(&s_lazy_mux);
        if (!n) break;
        if (!destroy) leaked++;
        else if (duneos_lazy_sync_destroy(n->kind, n->handle) == 0) destroyed++;
        else kept++;
        free(n);
    }
    if (leaked)
        klog_w(TAG, "'%s': %u sync object(s) left undestroyed - its threads were stopped by force, "
               "an internal lock may be held", name, leaked);
    else if (destroyed || kept)
        klog_d(TAG, "'%s' left %u sync object(s) undestroyed - reclaimed, %u still held",
               name, destroyed, kept);
}

bool duneos_supervisor_in_app_task(void)
{
    osal_task_t self = osal_task_current();
    bool        in = false;
    osal_critical_enter(&s_gen_mux);
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (s->task == self) {
            in = true;
            break;
        }
    }
    osal_critical_exit(&s_gen_mux);
    return in;
}

pthread_t duneos_supervisor_pthread_self(void)
{
    if (duneos_supervisor_in_app_task()) return (pthread_t)osal_task_current();
    return pthread_self();
}

int duneos_supervisor_pthread_join(pthread_t t, void **ret)
{
    if (t == duneos_supervisor_pthread_self()) return EDEADLK;
    join_rec_t *r = join_claim(t);
    if (r && duneos_supervisor_in_app_task()) {
        while (osal_sem_take(r->done, DUNEOS_STOP_SLICE_MS) != 0) {
            if (duneos_supervisor_signal_point()) {
                join_unclaim(r);
                errno = EINTR;
                return EINTR;
            }
        }
    }
    int rc = pthread_join(t, ret);
    if (r) join_rec_free(r);
    return rc;
}

static int pthread_detach_impl(pthread_t t)
{
    join_rec_t *r = NULL;
    bool        free_it = false;
    osal_critical_enter(&s_join_mux);
    for (join_rec_t **pp = &s_joins; *pp; pp = &(*pp)->next) {
        if ((*pp)->id != t) continue;
        r = *pp;
        if (r->finished) {
            *pp = r->next;
            free_it = true;
        } else {
            r->detached = true;
        }
        break;
    }
    osal_critical_exit(&s_join_mux);
    if (free_it) join_rec_free(r);
    return pthread_detach(t);
}

int duneos_supervisor_pthread_detach(pthread_t t)
{
    return DUNEOS_SECTION(pthread_detach_impl(t));
}

void duneos_supervisor_pthread_exit(void *value)
{
    if (duneos_supervisor_in_app_task()) duneos_exit(0);
    if (__atomic_load_n(&s_owner_key_ok, __ATOMIC_ACQUIRE)) {
        thread_owner_t *o = pthread_getspecific(s_owner_key);
        if (o) {
            join_rec_t *join = o->join;
            o->join = NULL;
            join_rec_finish(join);
        }
    }
    pthread_exit(value);
}

void duneos_exit(int code)
{
    /* ADR 016: deleting a captured app's task would kill the shell hosting
     * it, so only that task unwinds to its runner's checkpoint. Any other
     * task, a spawned app included, exits normally even mid-capture. */
    osal_task_t self = osal_task_current();
    osal_critical_enter(&s_cap_mux);
    jmp_buf *env = duneos_captured_exit(&s_cap, self, code);
    osal_critical_exit(&s_cap_mux);
    if (env) longjmp(*env, 1);

    duneos_supervisor_app_exited(code);
    /* duneos_supervisor_app_exited suspends this task (the supervisor then
     * deletes it) and never returns, but the compiler cannot see that.
     * The loop is unreachable but satisfies noreturn. */
    while (1) {}
}

void duneos_supervisor_app_exited(int code)
{
    post_exit(code, DUNEOS_END_EXIT);
}

static void post_exit(int code, duneos_end_t end)
{
    osal_task_t self = osal_task_current();
    app_slot_t  *slot = slot_by_task_unsafe(self);
    exit_msg_t msg = {
        .task = self,
        .gen  = slot ? slot->gen : 0,
        .code = code,
        .end  = end,
    };
    osal_queue_send(s_exit_queue, &msg, OSAL_WAIT_FOREVER);
    /* Park here — the supervisor stops and deletes us (C20, C2; see the exit
     * protocol comment at the top of this file). Never resume app code after this
     * point: the supervisor may already have unloaded the exec pool. The
     * loop guards against a spurious resume. A suspended task is never
     * scheduled again, so from the app's perspective this does not
     * return — matching the old self-delete semantics. */
    if (slot) {
        for (;;) osal_task_suspend(NULL);
    }
    /* Not an app task (should not happen) — fall back to self-deletion,
     * the supervisor will ignore the stale message. */
    osal_task_delete(NULL);
    while (1) {} /* unreachable — prevents compiler from assuming we return */
}

void duneos_supervisor_wait_all(void)
{
    sv_lock();
    bool already_done = (s_active_count == 0 && s_want_restart == 0);
    sv_unlock();

    if (!already_done) osal_sem_take(s_all_done, OSAL_WAIT_FOREVER);
}

void duneos_service_ready(void)
{
    sv_lock();
    app_slot_t *slot = slot_by_task(osal_task_current());
    char name[DUNEOS_APP_NAME_MAX];
    strlcpy(name, slot ? slot->name : "(unknown)", sizeof(name));
    sv_unlock();
    klog_i(TAG, "service '%s' ready", name);
}

void duneos_supervisor_set_exit_observer(duneos_exit_observer_fn fn)
{
    s_exit_observer = fn;
}

int duneos_supervisor_running_count(void)
{
    sv_lock();
    int n = s_active_count;
    sv_unlock();
    return n;
}

/* Block until s_active_count drops to <= target_count.
 *
 * Replaces the historical busy-wait pattern
 *   while (duneos_supervisor_running_count() > target) usleep(100000);
 * which hung intermittently — the shell task at app priority shared CPU
 * with the spawned app at the same priority, and the supervisor's exit
 * processing could be starved long enough that the shell never observed
 * the count drop within its polling window.
 *
 * This version blocks on a counting semaphore signalled exactly once per
 * processed exit. Each wake-up rechecks the count; if still above target,
 * it sleeps again. No busy-wait, no missed events.                       */
void duneos_supervisor_wait_for_completion(int target_count)
{
    for (;;) {
        if (duneos_supervisor_running_count() <= target_count) return;
        osal_sem_take(s_exit_event, OSAL_WAIT_FOREVER);
    }
}

int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count)
{
    if (!out || count <= 0) return 0;
    sv_lock();
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (app_slot_t *s = SLOT_HEAD(); s && n < count; s = s->next) {
            bool want = pass == 0 ? s->life.active : (!s->life.active && s->life.stopped);
            if (!want) continue;
            const duneos_slot_src_t src = {
                .name = s->name, .active = s->life.active,
                .restart_policy = s->restart_policy, .restart_count = s->restart_count,
            };
            n = duneos_slot_row_put(out, count, n, &src);
        }
    }
    sv_unlock();
    return n;
}

static void slot_mem_fill(app_slot_t *s, duneos_proc_mem_t *out)
{
    strlcpy(out->name, s->name, sizeof(out->name));
    out->data_size  = (uint32_t)s->data_pool_size;
    out->stack_size = (uint32_t)s->stack_size;

    /* Real peak stack use = reserved − lowest-ever free (high-water mark).
     * osal_task_stack_high_water already reports bytes. */
    uint32_t free_min = s->task ? osal_task_stack_high_water(s->task) : 0;
    out->stack_used = (free_min && s->stack_size > free_min)
        ? s->stack_size - free_min : 0;

    out->heap_size = (uint32_t)s->heap_pool_size;
    out->heap_used = 0;
    osal_critical_enter(&s->pool_mux);
    if (s->heap_handle)
        out->heap_used = (uint32_t)(s->heap_free_empty - multi_heap_free_size(s->heap_handle));
    osal_critical_exit(&s->pool_mux);
}

int duneos_supervisor_list_mem(duneos_proc_mem_t *out, int count)
{
    if (!out || count <= 0) return 0;
    sv_lock();
    int n = 0;
    for (app_slot_t *s = SLOT_HEAD(); s && n < count; s = s->next) {
        if (!s->life.active) continue;
        slot_mem_fill(s, &out[n]);
        n++;
    }
    sv_unlock();
    return n;
}

int duneos_supervisor_next_pid(int after)
{
    int best = -1;
    sv_lock();
    for (const app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (!s->life.active || s->pid <= after) continue;
        if (best < 0 || s->pid < best) best = s->pid;
    }
    sv_unlock();
    return best;
}

int duneos_supervisor_pid_info(int pid, duneos_proc_info_t *info, duneos_proc_mem_t *mem)
{
    if (pid < 1 || !info || !mem) return -EINVAL;
    int rc = -ESRCH;
    sv_lock();
    for (app_slot_t *s = SLOT_HEAD(); s; s = s->next) {
        if (!s->life.active || s->pid != pid) continue;
        info->active         = true;
        info->restart_policy = s->restart_policy;
        info->restart_count  = s->restart_count;
        info->pid            = s->pid;
        strlcpy(info->name, s->name, sizeof(info->name));
        slot_mem_fill(s, mem);
        rc = 0;
        break;
    }
    sv_unlock();
    return rc;
}

int duneos_supervisor_chain(const char *child_path)
{
    if (!child_path) return -1;
    sv_lock();
    app_slot_t *slot = slot_by_task_unsafe(osal_task_current());
    if (!slot) { sv_unlock(); return -1; }
    strlcpy(slot->chain_child, child_path, sizeof(slot->chain_child));
    sv_unlock();
    return 0;
}

/* ----- foreground children (SHELL-SPAWN-01, ADR 059) -------------------- */

/* Pushes `len` bytes into a relay, blocking while it is full and its reader is
 * alive. Runs on the writing child's own task. A stop ends the wait when nothing was
 * read for a slice: the next stage of a pipeline may never have started. */
static void relay_put(duneos_stdout_relay_t *relay, osal_spinlock_t *mux, osal_sem_t wake,
                      osal_sem_t room, const volatile bool *dead, const char *data, size_t len,
                      duneos_stdio_order_t *order, duneos_stdio_stream_t stream)
{
    size_t off = 0;
    while (off < len) {
        osal_critical_enter(mux);
        ssize_t n = order
            ? duneos_stdio_push(order, relay, stream, data + off, len - off, !*dead)
            : duneos_stdout_relay_push(relay, data + off, len - off, !*dead);
        osal_critical_exit(mux);
        if (n > 0) {
            off += (size_t)n;
            osal_sem_give(wake);
        } else if (n == -EAGAIN) {
            osal_sem_give(wake);
            if (duneos_sem_take_stop(room, 100) == -EINTR) break;     /* the write's end is a safe point */
        } else {
            break;
        }
    }
}

/* Called by /dev/shellpipe for a write that is not the captured sink's. A
 * pthread of the child has no slot and is dropped (Q15). */
static void write_all(int fd, const char *data, size_t len)
{
    while (len) {
        ssize_t n = write(fd, data, len);
        if (n <= 0) return;
        data += n;
        len  -= (size_t)n;
    }
}

/* Where a spawned child's default stdout goes (POSIX-05, Q4): where its
 * parent's goes — a file the parent's own actions chose, else the relay or
 * pipe of the nearest ancestor the shell reads. The chain is held by
 * references, so the ancestor's block outlives the write. */
static void child_stdout_route(void *task, const char *data, size_t len)
{
    app_slot_t     *slot = slot_by_task_unsafe(task);
    duneos_child_t *c    = slot ? slot->child : NULL;
    child_ext_t    *x    = c ? c->ext : NULL;
    if (!x) return;

    child_ext_t *t = x;
    while (t->route_to) {
        t = t->route_to;
        int m = t->smap[1];
        if (m >= 0 && t->kfd[m] >= 0) {
            write_all(t->kfd[m], data, len);
            return;
        }
        if (m == DUNEOS_STDIO_CLOSED) return;
    }

    if (t->out) {
        child_pipe_t *p = t->out;
        relay_put(&p->relay, &p->mux, p->data, p->room, &p->reader_gone, data, len,
                  NULL, STDIO_STREAM_OUT);
    } else {
        relay_put(&t->relay, &t->mux, t->wake, t->room, &t->reader_gone, data, len,
                  &t->order, STDIO_STREAM_OUT);
    }
}

/* LINUX-01: where a foreground child's fd 2 goes: the err relay of the nearest
 * ancestor the shell drains, apart from fd 1, so a `>` does not capture it. */
static void child_stderr_route(void *task, const char *data, size_t len)
{
    app_slot_t     *slot = slot_by_task_unsafe(task);
    duneos_child_t *c    = slot ? slot->child : NULL;
    child_ext_t    *t    = c ? c->ext : NULL;
    if (!t) return;
    while (t->route_to) {
        t = t->route_to;
        int m = t->smap[2];
        if (m >= 0 && t->kfd[m] >= 0) {
            write_all(t->kfd[m], data, len);
            return;
        }
        if (m == DUNEOS_STDIO_CLOSED) return;
    }
    relay_put(&t->err, &t->mux, t->wake, t->room, &t->reader_gone, data, len,
              &t->order, STDIO_STREAM_ERR);
}

/* The kernel's own descriptor on /dev/shellpipe marked as a stderr sink: what a
 * child's fd 2 is rewritten to. -1 until the first child, and when the open fails
 * (fd 2 then stays what it was). */
static int s_err_fd = -1;

static void err_fd_bind(void)
{
    if (s_err_fd >= 0) return;
    int fd = open("/dev/shellpipe", O_WRONLY);
    if (fd < 0) return;
    if (ioctl(fd, DUNEOS_SHELLPIPE_IOC_STDERR) != 0) {
        close(fd);
        return;
    }
    s_err_fd = fd;
}

/* POSIX-05: what a read or write of fd 0, 1 or 2 by a spawned child's own task
 * means. 0 with *fd possibly replaced by the kernel fd its file action opened;
 * 1 for a read of a closed stream (end of file), -EBADF for a write to one. */
int duneos_supervisor_child_stdio(int *fd, bool is_write)
{
    if (*fd < 0 || *fd >= DUNEOS_SPAWN_FDS) return 0;
    app_slot_t     *slot = slot_by_task_unsafe(osal_task_current());
    duneos_child_t *c    = slot ? slot->child : NULL;
    child_ext_t    *x    = c ? c->ext : NULL;
    if (x && is_write && *fd == 2 && s_err_fd >= 0 &&
        (!x->stdio_live || x->smap[2] == DUNEOS_STDIO_DEFAULT)) {
        *fd = s_err_fd;
        return 0;
    }
    if (!x || !x->stdio_live) return 0;

    int m = x->smap[*fd];
    if (m == DUNEOS_STDIO_DEFAULT) return 0;
    if (m == DUNEOS_STDIO_CLOSED) return is_write ? -EBADF : 1;
    if (m == DUNEOS_STDIO_STDOUT) {
        *fd = 1;
        return 0;
    }
    *fd = x->kfd[m];
    return 0;
}

/* A read of /dev/shellpipe by a stage whose stdin is the upstream stage's stdout:
 * blocks until a byte or the end of the stream. */
static ssize_t child_stdin_read(void *task, void *buf, size_t len)
{
    app_slot_t     *slot = slot_by_task_unsafe(task);
    duneos_child_t *c    = slot ? slot->child : NULL;
    child_ext_t    *x    = c ? c->ext : NULL;
    child_pipe_t   *p    = x ? x->in : NULL;
    if (!p) return 0;

    for (;;) {
        osal_critical_enter(&p->mux);
        ssize_t n = duneos_stdout_relay_pull(&p->relay, buf, len, p->writer_done);
        osal_critical_exit(&p->mux);
        if (n >= 0) {
            if (n > 0) osal_sem_give(p->room);
            return n;
        }
        /* The wait is a semaphore poll, so a stop request is seen within 100 ms
         * (ADR 060) and the read's wrapper completes it at the safe point. */
        if (duneos_supervisor_stop_pending()) return -EINTR;
        osal_sem_take(p->data, 100);
    }
}


/* A waiter with no sink at all (a parent that spawns and waits) still lets the
 * child's fd 2 reach the console, as it did before the relay existed. */
static void err_console_sink(const char *data, int len, void *ctx)
{
    (void)ctx;
    write_all(2, data, (size_t)len);
}

/* fd 1 to `sink`, fd 2 to `esink`, or to `sink` as well when there is none: a
 * caller that does not tell them apart sees the one stream it always saw. The
 * two streams are drained in the order the child wrote them (the order log), so
 * a line on fd 2 is never reordered behind output written after it. */
typedef struct {
    child_ext_t         *x;
    duneos_shell_sink_fn sink, esink;
    void                *ctx, *ectx;
} drain_ctx_t;

static void drain_lock(void *c)   { osal_critical_enter(&((drain_ctx_t *)c)->x->mux); }
static void drain_unlock(void *c) { osal_critical_exit(&((drain_ctx_t *)c)->x->mux); }

static void drain_emit(duneos_stdio_stream_t st, const char *data, size_t len, void *c)
{
    drain_ctx_t *d = c;
    osal_sem_give(d->x->room);
    if (st == STDIO_STREAM_OUT) {
        if (d->sink) d->sink(data, (int)len, d->ctx);
    } else if (d->esink) {
        d->esink(data, (int)len, d->ectx);
    } else if (d->sink) {
        d->sink(data, (int)len, d->ctx);
    } else {
        err_console_sink(data, (int)len, NULL);
    }
}

static void child_drain(child_ext_t *x, duneos_shell_sink_fn sink, void *ctx,
                        duneos_shell_sink_fn esink, void *ectx)
{
    drain_ctx_t d = { x, sink, esink, ctx, ectx };
    const duneos_stdio_drain_ops_t ops = { drain_lock, drain_unlock, drain_emit, &d };
    duneos_stdio_drain(&x->order, &x->relay, &x->err, &ops);
}

/* The args file the shell wrote is this child's, whatever the next stage writes
 * over it: moved to a name of its own, which duneos_open serves in its place. */
const char *duneos_supervisor_child_args_open(const char *path, int flags, char *out, size_t n)
{
    app_slot_t *slot = slot_by_task_unsafe(osal_task_current());
    duneos_child_t *c = slot ? slot->child : NULL;
    return duneos_child_args_open_path(path, c ? c->pid : 0, flags, out, n);
}

static child_pipe_t *child_pipe_new(void)
{
    child_pipe_t *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    duneos_stdout_relay_init(&p->relay);
    p->mux  = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    p->data = osal_sem_create_binary();
    p->room = osal_sem_create_binary();
    p->refs = 1;
    if (!p->data || !p->room) {
        child_pipe_unref(p);
        return NULL;
    }
    return p;
}

/* What posix_spawn hands the shared spawn path (POSIX-05): the argument block
 * the kernel writes itself, the environment of its own (or the parent's), the
 * standard streams the file actions chose. The shell's path passes none. */
_Static_assert(DUNEOS_SPAWN_ARGS_MAX + 1 == DUNEOS_EXEC_ARGS_BUF_SIZE,
               "the block spawn_core writes is what duneos_bin_args_raw reads");

typedef struct {
    char                args[DUNEOS_EXEC_ARGS_BUF_SIZE];
    size_t              args_len;
    duneos_stdio_plan_t plan;
    bool                env_set;  /* the envp the caller gave replaces the parent's snapshot */
    uint8_t            *env;
    size_t              env_len;
    char               *envp_k[DUNEOS_ENV_MAX_ENTRIES + 1];
} spawn_job_t;

/* Opens what the plan asks for, as the child: its manifest decides, and nothing
 * is launched when it refuses. Called by the launch once the manifest is known. */
static int child_stdio_open(child_ext_t *x, uint32_t perms)
{
    const duneos_stdio_plan_t *p = x->plan_in;
    if (!p) return 0;
    int rc = duneos_stdio_plan_check(p, perms);
    if (rc != 0) return rc;

    for (int f = 0; f < DUNEOS_SPAWN_FDS; f++) {
        const duneos_stdio_file_t *e = &p->file[f];
        bool named = false;
        for (int fd = 0; fd < DUNEOS_SPAWN_FDS; fd++) named |= p->map[fd] == f;
        if (!named) continue;
        int kfd = e->kind == DUNEOS_SPAWN_ACT_OPEN ? open(e->path, e->oflag, e->mode)
                                                   : fcntl(e->src, F_DUPFD, DUNEOS_SPAWN_FDS);
        if (kfd < 0) return errno ? -errno : -EIO;
        x->kfd[f] = kfd;
    }
    for (int fd = 0; fd < DUNEOS_SPAWN_FDS; fd++) x->smap[fd] = p->map[fd];
    x->stdio_live = !duneos_stdio_plan_is_default(p);
    return 0;
}

static int child_args_write(int pid, const char *blk, size_t len)
{
    char name[sizeof(DUNEOS_EXEC_ARGS_PATH) + 12];
    duneos_child_args_name(pid, name, sizeof(name));
    int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return errno ? -errno : -EIO;
    ssize_t n = write(fd, blk, len);
    int e = errno;
    close(fd);
    if (n != (ssize_t)len) {
        unlink(name);
        return e ? -e : -ENOSPC;
    }
    return 0;
}

static int child_spawn_impl(const char *path, int *pid, int upstream, int pipe_out,
                            spawn_job_t *job)
{
    if (!path || !pid) return -EINVAL;
    osal_task_t self = osal_task_current();
    app_slot_t *parent_slot = slot_by_task(self);
    if (!parent_slot) return -EPERM;

    child_ext_t *x = child_ext_new();
    if (!x) return -ENOMEM;
    duneos_stdout_relay_init(&x->relay);
    duneos_stdout_relay_init(&x->err);
    duneos_stdio_order_init(&x->order);
    x->mux  = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    x->wake = osal_sem_create_binary();
    x->room = osal_sem_create_binary();
    if (pipe_out) x->out = child_pipe_new();
    if (!x->wake || !x->room || (pipe_out && !x->out)) {
        child_ext_free(x);
        return -ENOMEM;
    }
    if (job && job->env_set) {
        x->env     = job->env;
        x->env_len = job->env_len;
        job->env   = NULL;
    } else {
        int env_rc = env_snapshot(parent_slot, &x->env, &x->env_len);
        if (env_rc != 0) {
            child_ext_free(x);
            return env_rc;
        }
    }

    int err;
    sv_lock();
    duneos_child_t *c = NULL;
    bool            job_stage = false;
    if (upstream > 0) {
        duneos_child_t *up   = duneos_child_of(&s_children, self, upstream);
        child_ext_t    *up_x = up ? up->ext : NULL;
        if (!up_x || !up_x->out) {
            err = up ? -EINVAL : -ECHILD;
        } else {
            job_stage = up->background;
            __atomic_add_fetch(&up_x->out->refs, 1, __ATOMIC_ACQ_REL);
            x->in = up_x->out;
            c = duneos_child_reserve(&s_children, self, &err);
        }
    } else {
        c = duneos_child_reserve(&s_children, self, &err);
    }
    if (c) {
        c->ext  = x;
        c->ppid = parent_slot->pid;
        c->background = upstream == DUNEOS_CHILD_BACKGROUND || job_stage;
        if (job) {
            duneos_child_t *pc = parent_slot->child;
            child_ext_t    *px = pc ? pc->ext : NULL;
            if (px) {
                __atomic_add_fetch(&px->refs, 1, __ATOMIC_ACQ_REL);
                x->route_to = px;
            } else {
                x->reader_gone = true;
            }
        }
    }
    sv_unlock();
    if (!c) {
        child_ext_free(x);   /* drops the reader's reference, if it had taken one */
        return err;
    }
    const int new_pid = c->pid;

    char args[sizeof(DUNEOS_EXEC_ARGS_PATH) + 12];
    duneos_child_args_name(new_pid, args, sizeof(args));
    int rc = 0;
    if (job) {
        rc = duneos_spawn_stage_errno(child_args_write(new_pid, job->args, job->args_len));
        if (rc == 0) x->args_pid = new_pid;
        x->plan_in = &job->plan;
    } else {
        rename(DUNEOS_EXEC_ARGS_PATH, args);
        x->args_pid = new_pid;
    }

    if (rc == 0) rc = s_loader_ops.bind_stdout ? s_loader_ops.bind_stdout() : 0;
    if (rc == 0) err_fd_bind();
    if (rc == 0) rc = launch_policy_keeping(path, DUNEOS_RESTART_NO, NULL, c);
    x->plan_in = NULL;
    if (rc != 0) {
        sv_lock();
        duneos_child_abort(c);
        sv_unlock();
        unlink(args);
        if (x->in) {
            x->in->reader_gone = true;
            osal_sem_give(x->in->room);
        }
        child_ext_free(x);
        return rc;
    }
    *pid = new_pid;
    return 0;
}

/* One section from the reservation of the child to its commit or abort: the staging of
 * its arguments, its descriptors and the launch each open and close files, and a stop at
 * the end of any of them would leave a reserved pid, a staged file and a loaded image
 * behind. The end is not a safe point; the stop completes where the caller next waits. */
static int child_spawn_common(const char *path, int *pid, int upstream, int pipe_out,
                              spawn_job_t *job)
{
    duneos_supervisor_io_enter();
    int rc = child_spawn_impl(path, pid, upstream, pipe_out, job);
    duneos_supervisor_io_leave_nostop();
    return rc;
}

int duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out)
{
    return child_spawn_common(path, pid, upstream, pipe_out, NULL);
}

int duneos_child_spawn(const char *path, int *pid)
{
    return duneos_child_spawn_piped(path, pid, 0, 0);
}

int duneos_child_wait_err(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,
                          duneos_shell_sink_fn esink, void *ectx, uint32_t timeout_ms)
{
    const void *self  = osal_task_current();
    const uint32_t t0 = osal_uptime_ms();

    for (;;) {
        /* A wait that may block is where the owner's terminal is looked at (ADR 087): a
         * Ctrl-C has stopped the foreground by now and this wait reports it, once. Before the
         * child is looked up: a shell with none asks with pid 0 and gets -ECHILD at once. */
        if (timeout_ms != 0 && duneos_tty_owner_wait(duneos_console_tty()) == -EINTR) return -EINTR;
        sv_lock();
        duneos_child_t *c = duneos_child_of(&s_children, self, pid);
        child_ext_t *x    = c ? c->ext : NULL;
        bool         done = c && c->state == DUNEOS_CHILD_EXITED;
        sv_unlock();
        if (!c) return -ECHILD;

        /* `done` was read before the drain: a reaped child writes no more, so
         * the drain that follows it is the last. */
        if (x) child_drain(x, sink, ctx, esink, ectx);
        if (done) {
            int   cd  = 0;
            void *ext = NULL;
            sv_lock();
            int rc = duneos_child_take(&s_children, self, pid, &cd, &ext);
            sv_unlock();
            if (rc != 0) return rc;
            child_ext_free(ext);
            if (code) *code = cd;
            return 0;
        }

        uint32_t wait = OSAL_WAIT_FOREVER;
        if (timeout_ms != OSAL_WAIT_FOREVER) {
            uint32_t elapsed = osal_uptime_ms() - t0;
            if (elapsed > timeout_ms || timeout_ms == 0) return -ETIMEDOUT;
            wait = elapsed < timeout_ms ? timeout_ms - elapsed : 1u;     /* both ends are truncated */
        }
        if (duneos_tty_caller_owns(duneos_console_tty()) && wait > DUNEOS_TTY_SLICE_MS)
            wait = DUNEOS_TTY_SLICE_MS;
        if (duneos_sem_take_stop(x->wake, wait) == -EINTR &&
            duneos_supervisor_signal_point())
            return -EINTR;
    }
}

int duneos_child_wait(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,
                      uint32_t timeout_ms)
{
    return duneos_child_wait_err(pid, code, sink, ctx, NULL, NULL, timeout_ms);
}

int duneos_child_stop(int pid)
{
    const void *self = osal_task_current();
    osal_task_t target = NULL;

    sv_lock();
    duneos_child_t *c = duneos_child_of(&s_children, self, pid);
    int rc = !c ? -ECHILD : (c->state != DUNEOS_CHILD_RUNNING ? -ESRCH : 0);
    if (rc == 0) {
        app_slot_t *s = (app_slot_t *)c->slot;
        const void *slot;
        uint32_t    gen;
        rc = duneos_child_request_stop(&s_children, self, pid,
                                       DUNEOS_CHILD_EXIT_INTR, &slot, &gen);
        if (rc == 0) target = slot_request_stop(s, SIGINT);
    }
    sv_unlock();
    if (rc != 0) return rc;

    duneos_vfs_task_wake(target);
    return 0;
}

/* kill(): POSIX-04. Only a running child of the caller, by the pid
 * duneos_child_spawn returned, and only 0, SIGINT, SIGTERM and SIGKILL (Q5,
 * Q6). The child gets the signal as a stop request: its handler runs at its
 * next safe point, and the record keeps 128 + sig for the parent. */
int duneos_kill(int pid, int sig)
{
    const void *self = osal_task_current();
    osal_task_t target = NULL;
    int rc;

    sv_lock();
    const void *slot = NULL;
    uint32_t    gen  = 0;
    rc = duneos_child_signal(&s_children, self, pid, sig, &slot, &gen);
    if (rc == 0 && slot) {
        app_slot_t *s = (app_slot_t *)slot;
        /* A child whose task has not run yet has no task to wake: the request
         * stays pending on the slot and its first safe point ends it. */
        target = slot_request_stop(s, sig);
    }
    sv_unlock();
    if (rc != 0) {
        errno = -rc;
        return -1;
    }
    if (target) duneos_vfs_task_wake(target);
    return 0;
}

/* ----- POSIX-05: pids, posix_spawn, waitpid (ADR 066) ---------------------- */

/* The app the caller belongs to: its own slot task, or a thread it created. */
static app_slot_t *caller_app_slot(void)
{
    heap_owner_t tmp;
    const heap_owner_t *o = heap_owner(&tmp);
    return o ? o->slot : NULL;
}

int duneos_getpid(void)
{
    app_slot_t *s = caller_app_slot();
    return s && s->pid > 0 ? s->pid : DUNEOS_PID_BOOT;
}

int duneos_getppid(void)
{
    app_slot_t *s = caller_app_slot();
    return duneos_child_getppid(s ? s->child : NULL);
}

int duneos_waitpid(int pid, int *status, int options)
{
    const void *self = osal_task_current();
    if (status && !duneos_supervisor_check_app_writable_ptr(status, sizeof(*status))) {
        errno = EFAULT;
        return -1;
    }
    for (;;) {
        int   reaped = 0, code = 0;
        bool  forced = false;
        void *ext    = NULL;

        sv_lock();
        int rc = duneos_child_reap(&s_children, self, pid, options, &reaped, &code, &forced, &ext);
        sv_unlock();

        if (rc == 0) {
            if (reaped > 0) {
                child_ext_free(ext);
                if (status) *status = duneos_wait_status(code, forced);
            }
            return reaped;
        }
        if (rc != -EAGAIN) {
            errno = -rc;
            return -1;
        }
        if (duneos_supervisor_signal_point()) {
            errno = EINTR;
            return -1;
        }
        osal_sem_take(s_child_event, 100);
    }
}

static bool spawn_holds(int fd, void *ctx)
{
    const app_slot_t *s = ctx;
    return fd >= 3 && fd < 64 && (s->fd_mask & (1ULL << fd));
}

static bool spawn_exists(const char *path, void *ctx)
{
    (void)ctx;
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

#define SPAWN_ACTIONS_MAX 16

/* Copies an app's NULL-terminated string array into one kernel array, checking
 * each pointer: the strings stay where they are. */
static int spawn_copy_vec(char *const *vec, char **out, size_t max)
{
    size_t n = 0;
    if (!vec) return 0;
    if (!duneos_supervisor_check_user_ptr(vec, sizeof(*vec))) return -EFAULT;
    for (; vec[n]; n++) {
        if (n >= max) return -E2BIG;
        if (!duneos_supervisor_check_user_ptr(&vec[n + 1], sizeof(*vec)) ||
            !duneos_supervisor_check_user_ptr(vec[n], 1)) return -EFAULT;
        out[n] = vec[n];
    }
    out[n] = NULL;
    return (int)n;
}

/* The PATH posix_spawnp searches: the caller's own `environ`, as POSIX says; the envp
 * handed to the child does not decide where its image is looked for. */
static const char *spawn_caller_path(const app_slot_t *parent)
{
    char ***ep = parent ? parent->environ_slot : NULL;
    if (!ep || !duneos_supervisor_check_user_ptr(ep, sizeof(*ep))) return NULL;
    char **arr = *ep;
    if (!arr || !duneos_supervisor_check_user_ptr(arr, sizeof(*arr))) return NULL;
    for (size_t n = 0; n < DUNEOS_ENV_MAX_ENTRIES && arr[n]; n++) {
        if (!duneos_supervisor_check_user_ptr(&arr[n + 1], sizeof(*arr)) ||
            !duneos_supervisor_check_user_ptr(arr[n], 1)) break;
        const char *v = duneos_spawn_path_entry(arr[n]);
        if (v) return v;
    }
    return NULL;
}

int duneos_spawn(int *pid, const char *file, const duneos_spawn_req_t *req)
{
    const osal_task_t self = osal_task_current();
    app_slot_t *parent = slot_by_task(self);
    if (!pid || !file || !req || !duneos_supervisor_check_user_ptr(pid, sizeof(*pid)) ||
        !duneos_supervisor_check_user_ptr(file, 1) ||
        !duneos_supervisor_check_user_ptr(req, sizeof(*req)))
        return -EFAULT;

    int adm = duneos_spawn_admit(parent != NULL, duneos_captured_is(&s_cap, self),
                                 req->attr_flags);
    if (adm != 0) return -adm;
    if (req->n_actions < 0 || req->n_actions > SPAWN_ACTIONS_MAX) return -EINVAL;
    if (req->n_actions &&
        (!req->actions || !duneos_supervisor_check_user_ptr(
            req->actions, sizeof(*req->actions) * (size_t)req->n_actions)))
        return -EFAULT;

    spawn_job_t *job = calloc(1, sizeof(*job));
    if (!job) return -ENOMEM;
    char *argv_k[17];
    int rc = spawn_copy_vec(req->argv, argv_k, 16);
    if (rc >= 0 && !req->argv) rc = -EINVAL;
    if (rc >= 0) rc = duneos_spawn_args_encode(DUNEOS_SPAWN_CWD, argv_k, job->args,
                                               sizeof(job->args), &job->args_len);

    if (rc >= 0 && req->envp) {
        rc = spawn_copy_vec(req->envp, job->envp_k, DUNEOS_ENV_MAX_ENTRIES);
        /* An envp of no entries is an empty environment, not "inherit". */
        if (rc >= 0) rc = env_block_from(job->envp_k, &job->env, &job->env_len);
        if (rc >= 0) job->env_set = true;
    }
    if (rc >= 0) {
        duneos_stdio_plan_init(&job->plan);
        for (int i = 0; i < req->n_actions && rc >= 0; i++) {
            duneos_spawn_action_t a = req->actions[i];
            if (a.kind == DUNEOS_SPAWN_ACT_OPEN &&
                (!a.path || !duneos_supervisor_check_user_ptr(a.path, 1)))
                rc = -EFAULT;
            else
                rc = duneos_stdio_plan_apply(&job->plan, &a, spawn_holds, parent);
        }
    }

    char path[DUNEOS_PATH_MAX];
    if (rc >= 0)
        rc = duneos_spawn_resolve(file, (req->flags & DUNEOS_SPAWN_SEARCH) != 0,
                                  spawn_caller_path(parent), spawn_exists, NULL, path,
                                  sizeof(path));
    if (rc >= 0) rc = child_spawn_common(path, pid, 0, 0, job);

    if (job->env) free(job->env);
    free(job);
    return rc < 0 ? duneos_spawn_errno(rc) : 0;
}

int duneos_signal_register(duneos_signal_dispatch_t dispatch, uint32_t caught,
                           uint32_t ignored)
{
    uint32_t    perms;
    const char *name;
    const bool  captured = duneos_supervisor_captured_active();

    sv_lock();
    app_slot_t *slot = slot_by_task(osal_task_current());
    if (!slot && duneos_supervisor_current_owner(&perms, &name) == 0) slot = slot_by_name(name);
    bool store;
    int rc = duneos_signal_register_check(captured, slot != NULL, dispatch != NULL,
                                          caught, ignored, &store);
    if (rc == 0 && store) {
        osal_critical_enter(&s_gen_mux);
        slot->sig_caught   = caught;
        slot->sig_ignored  = ignored;
        slot->sig_dispatch = dispatch;
        osal_critical_exit(&s_gen_mux);
    }
    sv_unlock();
    return rc;
}

/* pause(): the wait for a signal. The slices are safe points, so the first
 * delivery ends it with EINTR. */
int duneos_pause(void)
{
    for (;;) {
        if (duneos_supervisor_signal_point()) {
            errno = EINTR;
            return -1;
        }
        osal_delay_ms(DUNEOS_STOP_SLICE_MS);
    }
}

/* Under s_lock. The slot a restart or stop by name may post a forced exit
 * for, or NULL with *rc saying why; nothing is changed on refusal. */
static const void *svc_slot_of_task(const void *task, void *ctx)
{
    (void)ctx;
    return slot_by_task((osal_task_t)task);
}

/* "Self" is the caller's slot or any shell above it: a `kill` run as a
 * foreground child (SHELL-SPAWN-01) must not take down the shell that runs it. */
static app_slot_t *svc_target(duneos_svc_request_t req, const char *name, int *rc)
{
    app_slot_t *slot = (name && name[0]) ? slot_by_name(name) : NULL;
    const bool is_self = slot && duneos_child_chain_reaches(
        &s_children, slot_by_task(osal_task_current()), slot, svc_slot_of_task, NULL);
    *rc = duneos_supervisor_target_check(req, name, slot != NULL, slot && slot->task, is_self);
    return *rc == 0 ? slot : NULL;
}

int duneos_supervisor_restart_by_name(const char *name)
{
    int rc;
    sv_lock();
    app_slot_t *slot = svc_target(DUNEOS_SVC_REQ_RESTART, name, &rc);
    if (!slot) {
        sv_unlock();
        return rc;
    }
    if (slot->child) {
        sv_unlock();
        return -EBUSY;   /* a command is not a service: nothing to relaunch it as */
    }
    slot->force_restart = true;
    osal_task_t target = slot_request_stop(slot, SIGTERM);
    sv_unlock();

    /* The target leaves at its next safe point, or the WDT timer forces it
     * after the grace period; supervisor_task then unloads and relaunches it. */
    duneos_vfs_task_wake(target);
    return 0;
}

int duneos_supervisor_stop_by_name(const char *name)
{
    int rc;
    sv_lock();
    app_slot_t *slot = svc_target(DUNEOS_SVC_REQ_STOP, name, &rc);
    if (!slot) {
        sv_unlock();
        return rc;
    }
    /* A foreground child is not a service: it leaves no stopped record, and its
     * parent sees 143. */
    if (!duneos_child_mark_stop_slot(&s_children, slot, slot->gen, DUNEOS_CHILD_EXIT_TERM))
        slot->life.stopped = true;
    osal_task_t target = slot_request_stop(slot, SIGTERM);
    sv_unlock();

    duneos_vfs_task_wake(target);
    return 0;
}

int duneos_supervisor_signal_pid(int pid, int sig)
{
    if (sig != 0 && sig != SIGINT && sig != SIGTERM && sig != SIGKILL) return -EINVAL;
    if (pid < 1) return -ESRCH;

    sv_lock();
    app_slot_t *slot = NULL;
    for (app_slot_t *s = SLOT_HEAD(); s && !slot; s = s->next)
        if (s->life.active && s->pid == pid) slot = s;
    if (!slot) {
        sv_unlock();
        return -ESRCH;
    }
    int guard = duneos_child_signal_guard(&s_children, slot_by_task(osal_task_current()), slot,
                                          svc_slot_of_task, NULL);
    if (guard != 0) {
        sv_unlock();
        return guard;
    }
    if (!slot->task) {
        sv_unlock();
        return -EAGAIN;
    }
    if (sig == 0) {
        sv_unlock();
        return 0;
    }
    duneos_child_mark_stop_slot(&s_children, slot, slot->gen, duneos_sig_exit_code(sig));
    osal_task_t target = slot_request_stop(slot, sig);
    sv_unlock();

    duneos_vfs_task_wake(target);
    return 0;
}

int duneos_supervisor_start_by_name(const char *name)
{
    if (!name || !name[0]) return -EINVAL;
    sv_lock();
    if (slot_by_name(name)) {
        sv_unlock();
        return -EALREADY;
    }
    app_slot_t *rec = NULL;
    for (app_slot_t *s = SLOT_HEAD(); s && !rec; s = s->next)
        if (!s->life.active && s->life.stopped && strcmp(s->name, name) == 0) rec = s;
    if (!rec) {
        sv_unlock();
        return -ENOENT;
    }
    char                    path[DUNEOS_PATH_MAX];
    char                    rname[DUNEOS_APP_NAME_MAX];
    strlcpy(path,  rec->restart_path, sizeof(path));
    strlcpy(rname, rec->name,         sizeof(rname));
    duneos_restart_policy_t policy = rec->restart_policy;
    rec->life.stopped = false;
    sv_unlock();

    int err = duneos_supervisor_launch_policy(path, policy);
    if (err == 0) {
        klog_i(TAG, "'%s' started", rname);
        return 0;
    }

    /* Keep the record so a later start can retry, unless the launch that
     * failed or a concurrent one has since claimed the slot. */
    sv_lock();
    if (!rec->life.active) {
        strlcpy(rec->name,         rname, sizeof(rec->name));
        strlcpy(rec->restart_path, path,  sizeof(rec->restart_path));
        rec->restart_policy = policy;
        rec->life.stopped   = true;
    }
    sv_unlock();
    /* launch_policy already returns -errno (ADR 001): propagate it. */
    return err;
}

/* ----- messaging --------------------------------------------------------- */

int duneos_send(const char *dest, const void *data, size_t len)
{
    if (!dest || !data || len == 0 || len > DUNEOS_MSG_DATA_MAX) return -1;

    duneos_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    memcpy(msg.data, data, len);
    msg.len = len;

    /* The send stays inside the lock: the exit path clears slot->mailbox under
     * it before destroying the queue, so a mailbox read here is alive until the
     * lock is released. A zero-timeout send never blocks. */
    sv_lock();
    app_slot_t *dst = slot_by_name(dest);
    if (!dst || !dst->mailbox) {
        sv_unlock();
        return -1;
    }
    app_slot_t *src = slot_by_task(osal_task_current());
    if (src) strlcpy(msg.sender, src->name, sizeof(msg.sender));
    int rc = osal_queue_send(dst->mailbox, &msg, 0);
    sv_unlock();

    return (rc == 0) ? 0 : -1;
}

static int recv_op_receive(void *ctx, duneos_msg_t *out, uint32_t timeout_ms)
{
    return osal_queue_receive((osal_queue_t)ctx, out, timeout_ms);
}

static bool recv_op_signal_point(void *ctx)
{
    (void)ctx;
    return duneos_supervisor_signal_point();
}

static uint32_t recv_op_now(void *ctx)
{
    (void)ctx;
    return osal_uptime_ms();
}

int duneos_recv(duneos_msg_t *out, uint32_t timeout_ms)
{
    if (!out) return -1;

    sv_lock();
    app_slot_t *slot = slot_by_task(osal_task_current());
    osal_queue_t mb = slot ? slot->mailbox : NULL;
    sv_unlock();

    if (!mb) return -1;

    static const duneos_recv_ops_t ops = {
        .receive      = recv_op_receive,
        .signal_point = recv_op_signal_point,
        .now_ms       = recv_op_now,
    };
    int err = 0;
    int n = duneos_recv_wait(&ops, mb, out, timeout_ms, &err);
    if (n < 0 && err) errno = err;
    return n;
}

/* ----- open-fd tracking --------------------------------------------------- */

/* Called by the open/dup/socket syscall wrappers (symbols.c + api.c) with a
 * freshly returned global VFS fd. Tracks it against the calling task's slot
 * so the supervisor can reclaim it if the app dies without closing. fds 0-2
 * (inherited console) and out-of-range fds are ignored. Captured bins run in
 * the shell's task, so their fds land on the shell's slot; the ones a run
 * leaves open are closed at captured_leave (captured_reclaim_fds), the shell's
 * own at its exit. fds opened from an app's pthread children are not
 * tracked (child tasks have no slot). */
void duneos_supervisor_track_fd(int fd)
{
    if (fd < 3 || fd >= 64) return;
    sv_lock();
    app_slot_t *slot = slot_by_task(osal_task_current());
    if (slot) {
        slot->fd_mask |= (1ULL << fd);
        if (slot->display_pending) slot->display_fds |= (1ULL << fd);
        slot->display_pending = false;
    }
    sv_unlock();
}

/* A directory stream belongs to the instance whose task or thread opened it; a stream
 * opened during a captured run is marked so the run's end closes it and the shell's
 * own survive. The slot is the key: a reap runs after its threads are gone. */
void duneos_supervisor_track_dir(void *dir)
{
    heap_owner_t tmp;
    const heap_owner_t *o = heap_owner(&tmp);
    if (!o || !o->slot || !dir) return;
    (void)duneos_vfs_dir_set_owner(duneos_vfs_get(), dir,
        duneos_vfs_dir_owner(o->slot, duneos_captured_is(&s_cap, osal_task_current())));
}

static void dir_reaped(void *dir)
{
    sd_admin_release(sd_admin_dir_unbind(dir));
}

static int dirs_reap(const app_slot_t *slot, bool captured_only)
{
    duneos_vfs_t *v = duneos_vfs_get();
    int n = duneos_vfs_dir_reap(v, duneos_vfs_dir_owner(slot, true), dir_reaped);
    if (!captured_only) n += duneos_vfs_dir_reap(v, duneos_vfs_dir_owner(slot, false), dir_reaped);
    return n;
}

void duneos_supervisor_untrack_fd(int fd)
{
    if (fd < 3 || fd >= 64) return;
    sv_lock();
    app_slot_t *slot = slot_by_task(osal_task_current());
    if (slot) {
        slot->fd_mask &= ~(1ULL << fd);
        slot->display_fds &= ~(1ULL << fd);
    }
    sv_unlock();
}

/* ----- Phase 20: per-app memory API (TLSF-01) ---------------------------- */

/* The app's own task, alone with its pool, takes no lock: see app_slot.threads. */
static inline __attribute__((always_inline))
bool heap_lock(const heap_owner_t *o)
{
    app_slot_t *s = o->slot;
    if (o->is_slot_task && __atomic_load_n(&s->threads, __ATOMIC_ACQUIRE) == 0)
        return false;
    osal_critical_enter(&s->pool_mux);
    return true;
}

static inline __attribute__((always_inline))
void heap_unlock(const heap_owner_t *o, bool locked)
{
    if (locked) osal_critical_exit(&o->slot->pool_mux);
}

/* Under heap_lock. */
static inline __attribute__((always_inline))
duneos_owner_state_t heap_owner_state(const heap_owner_t *o)
{
    const app_slot_t *s = o->slot;
    return duneos_app_owner_resolve(true, o->gen, o->pooled, s->life.active, s->gen,
                                    s->heap_handle != NULL);
}

/* Under heap_lock. A live owner's pool is the slot's; a gone owner's is the
 * one it recorded, so its pointers still classify as orphans. */
static duneos_ptr_class_t heap_classify(const heap_owner_t *o, const void *p)
{
    const app_slot_t  *s    = o->slot;
    duneos_mem_range_t pool = o->pool;
    bool live = s->heap_handle && heap_owner_state(o) == DUNEOS_OWNER_LIVE;
    if (live) {
        pool.base = (uintptr_t)s->heap_pool_buf;
        pool.size = s->heap_pool_size;
    }
    duneos_mem_range_t arena = { (uintptr_t)s_app_arena, s_app_arena_size };
    duneos_mem_range_t cap   = { (uintptr_t)s_cappool.pool.buf, s_cappool.pool.size };
    return duneos_app_heap_classify_cap(p, pool, live, arena, cap);
}

static duneos_ptr_class_t unowned_classify(const void *p)
{
    duneos_mem_range_t none  = { 0, 0 };
    duneos_mem_range_t arena = { (uintptr_t)s_app_arena, s_app_arena_size };
    duneos_mem_range_t cap   = { (uintptr_t)s_cappool.pool.buf, s_cappool.pool.size };
    return duneos_app_heap_classify_cap(p, none, false, arena, cap);
}

/* A thread looping on a dead pool must not flood klog: the 1st, 2nd, 4th,
 * 8th… occurrence is logged. */
static void __attribute__((noinline, cold)) orphan_warn(const char *op, const void *p)
{
    static uint32_t s_orphans;
    uint32_t n = __atomic_add_fetch(&s_orphans, 1, __ATOMIC_RELAXED);
    if (n & (n - 1)) return;
    klog_w(TAG, "%s(%p): app memory with no live pool — ignored (%lu so far)",
           op, p, (unsigned long)n);
}

/* realloc of a pool block while other tasks share the pool: the copy runs
 * outside the critical section, so interrupts stay masked for O(1) TLSF calls
 * only. The old block is the caller's alone, so nobody else can free it
 * meanwhile. */
static void *__attribute__((noinline)) shared_pool_realloc(const heap_owner_t *o,
                                                           void *ptr, size_t size)
{
    app_slot_t *s = o->slot;
    void  *np   = NULL;
    size_t have = 0;
    osal_critical_enter(&s->pool_mux);
    if (heap_classify(o, ptr) == DUNEOS_PTR_POOL) {
        if (size == 0) {
            multi_heap_free(s->heap_handle, ptr);
        } else {
            have = multi_heap_get_allocated_size(s->heap_handle, ptr);
            np   = size <= have ? ptr : multi_heap_malloc(s->heap_handle, size);
        }
    }
    osal_critical_exit(&s->pool_mux);
    if (!np || np == ptr) return np;

    memcpy(np, ptr, have);
    osal_critical_enter(&s->pool_mux);
    bool live = heap_classify(o, ptr) == DUNEOS_PTR_POOL;
    if (live) multi_heap_free(s->heap_handle, ptr);
    osal_critical_exit(&s->pool_mux);
    return live ? np : NULL;
}

/* Inlined into its callers: one frame fewer above multi_heap_malloc (LEG-37). */
static inline __attribute__((always_inline))
void *owner_alloc(const heap_owner_t *o, size_t size, duneos_alloc_route_t *route)
{
    bool locked = heap_lock(o);
    app_slot_t *s = o->slot;
    *route = duneos_app_alloc_route(heap_owner_state(o), s->heap_handle != NULL);
    void *p = *route == DUNEOS_ALLOC_POOL ? multi_heap_malloc(s->heap_handle, size) : NULL;
    heap_unlock(o, locked);
    return p;
}

void *duneos_supervisor_app_malloc(size_t size)
{
    heap_owner_t tmp;
    const heap_owner_t *o = heap_owner(&tmp);
    duneos_alloc_route_t route = DUNEOS_ALLOC_GENERAL;
    void *p = o ? owner_alloc(o, size, &route) : NULL;
    if (route == DUNEOS_ALLOC_GENERAL) return osal_mem_alloc(size, OSAL_MEM_ANY);
    if (!p && size) errno = ENOMEM;
    return p;
}

void *duneos_supervisor_app_realloc(void *ptr, size_t size)
{
    if (!ptr) return duneos_supervisor_app_malloc(size);

    heap_owner_t tmp;
    const heap_owner_t *o = heap_owner(&tmp);
    duneos_ptr_class_t   cls;
    duneos_alloc_route_t route = DUNEOS_ALLOC_GENERAL;
    void *p = NULL;
    if (o) {
        bool locked = heap_lock(o);
        cls   = heap_classify(o, ptr);
        route = duneos_app_alloc_route(heap_owner_state(o), o->slot->heap_handle != NULL);
        /* multi_heap_realloc(p, 0) frees without crediting free_bytes, which
         * heap_used is computed from: free it as free() would. */
        if (cls == DUNEOS_PTR_POOL && !locked) {
            if (size) p = multi_heap_realloc(o->slot->heap_handle, ptr, size);
            else      multi_heap_free(o->slot->heap_handle, ptr);
        }
        heap_unlock(o, locked);
        if (cls == DUNEOS_PTR_POOL && locked) p = shared_pool_realloc(o, ptr, size);
    } else {
        cls = unowned_classify(ptr);
    }

    if (cls == DUNEOS_PTR_POOL) {
        if (!p && size) errno = ENOMEM;
        return p;
    }
    if (cls == DUNEOS_PTR_GENERAL && route != DUNEOS_ALLOC_REFUSE)
        return osal_mem_realloc(ptr, size, OSAL_MEM_ANY);
    if (cls == DUNEOS_PTR_ORPHAN) orphan_warn("realloc", ptr);
    errno = ENOMEM;
    return NULL;
}

void *duneos_supervisor_app_calloc(size_t n, size_t size)
{
    /* The fallback below lands in the IDF capability allocator's calloc, which rejects the
     * overflow with __builtin_mul_overflow: the slot-heap branch must reject
     * it the same way, or the same call returns NULL or a wrapped-size buffer
     * depending only on whether the app declared a heap_size. On a target with
     * no MMU, the memset over the wrapped length is a silent heap corruption.
     *
     * A zero product is deliberately NOT special-cased: libc lets calloc()
     * answer either NULL or a unique freeable pointer, and both allocators
     * under this function already return NULL for it (multi_heap_malloc() and
     * the capability allocator both bail out on size == 0). Adding a
     * branch here would only make the two paths disagree. */
    size_t total;
    if (__builtin_mul_overflow(n, size, &total)) return NULL;

    heap_owner_t tmp;
    const heap_owner_t *o = heap_owner(&tmp);
    duneos_alloc_route_t route = DUNEOS_ALLOC_GENERAL;
    void *p = o ? owner_alloc(o, total, &route) : NULL;
    if (route == DUNEOS_ALLOC_GENERAL) return osal_mem_calloc(n, size, OSAL_MEM_ANY);
    if (p) memset(p, 0, total);
    else if (total) errno = ENOMEM;
    return p;
}

void duneos_supervisor_app_free(void *ptr)
{
    if (!ptr) return;
    heap_owner_t tmp;
    const heap_owner_t *o = heap_owner(&tmp);
    duneos_ptr_class_t cls;
    if (o) {
        bool locked = heap_lock(o);
        cls = heap_classify(o, ptr);
        if (cls == DUNEOS_PTR_POOL) multi_heap_free(o->slot->heap_handle, ptr);
        heap_unlock(o, locked);
    } else {
        cls = unowned_classify(ptr);
    }
    if (cls == DUNEOS_PTR_GENERAL) osal_mem_free(ptr);
    else if (cls == DUNEOS_PTR_ORPHAN) orphan_warn("free", ptr);
}

bool duneos_supervisor_check_user_ptr(const void *ptr, size_t len)
{
    if (!ptr) return false;
    uintptr_t p = (uintptr_t)ptr;

    /* Reject the NULL page, peripheral registers, and Xtensa IRAM.
     * This is the permissive path for read-source buffers: the pointer may
     * legitimately point into kernel-returned string data (e.g. strerror). */
    if (p < 0x1000u)                              return false;
    if (p >= 0x60000000u && p < 0x70000000u)      return false;
    /* ESP32-S3 IRAM: 0x40370000-0x403DFFFF — app must not pass code addrs  */
    if (p >= 0x40370000u && p < 0x403E0000u)      return false;

    /* Guard against pointer + len wrapping around the address space          */
    if (len > 0 && p + len < p)                   return false;

    return true;
}

bool duneos_supervisor_check_app_writable_ptr(const void *ptr, size_t len)
{
    /* Strict check: the pointer must be within one of the app's own memory
     * regions.  Used for read() targets — the kernel writes into this buffer
     * so it MUST be app-owned, writable memory.
     *
     * Valid regions for the calling slot:
     *   [data_pool_base, data_pool_base + data_pool_size)  — rodata/data/bss
     *   [heap_pool_buf,  heap_pool_buf  + heap_pool_size)  — per-app heap
     *   [stack_mem,      stack_mem      + stack_size)       — task stack
     *
     * Falls back to the permissive check when called from a non-app task
     * (should not happen, but avoids a hard failure during early boot).     */
    if (!ptr) return false;
    uintptr_t p    = (uintptr_t)ptr;
    uintptr_t pend = p + len;

    if (p < 0x1000u)                              return false;
    if (p >= 0x60000000u && p < 0x70000000u)      return false;
    if (len > 0 && pend < p)                      return false;  /* overflow */

    app_slot_t *slot = slot_by_task_unsafe(osal_task_current());
    if (!slot || !slot->life.active) {
        /* Non-app task — apply the permissive check only */
        return duneos_supervisor_check_user_ptr(ptr, len);
    }

    /* data pool: rodata + data + bss sections */
    if (slot->data_pool_base && slot->data_pool_size) {
        uintptr_t base = slot->data_pool_base;
        uintptr_t end  = base + slot->data_pool_size;
        if (p >= base && (len == 0 || pend <= end)) return true;
    }

    /* per-app heap pool */
    if (slot->heap_pool_buf) {
        uintptr_t base = (uintptr_t)slot->heap_pool_buf;
        uintptr_t end  = base + slot->heap_pool_size;
        if (p >= base && (len == 0 || pend <= end)) return true;
    }

    /* task stack (Phase 22: known because we allocate it statically) */
    if (slot->stack_mem) {
        uintptr_t base = (uintptr_t)slot->stack_mem;
        uintptr_t end  = base + slot->stack_size;
        if (p >= base && (len == 0 || pend <= end)) return true;
    }

    klog_w("supervisor",
           "syscall: ptr 0x%08lx+%zu outside app '%s' bounds — EFAULT",
           (unsigned long)p, len, slot->name);
    return false;
}

void duneos_supervisor_wdt_reset(void)
{
    app_slot_t *slot = slot_by_task_unsafe(osal_task_current());
    if (slot && slot->life.active)
        slot->wdt_last_kick_ms = osal_uptime_ms();
}
