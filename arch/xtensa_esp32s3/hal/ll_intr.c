/*
 * ll_intr.c — the one owner of the CPUs' interrupt lines (ADR 085): the ESP32 and the ESP32-S3, whose
 * lines have a fixed level and kind and hang on the interrupt matrix, and the ESP32-P4, whose CLIC gives
 * any line any level.
 *
 * Every line in use has a first record, which is never freed and is what the vectors hand to line_run();
 * a shared line chains the records of its other handlers behind it. A handler leaves in two steps, so that
 * no core has to be interrupted for it: it is taken out of the chain, then the line's core is waited for
 * until it has left line_run().
 */
#include "ll_intr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/klog.h"
#include "duneos/osal.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_memory_utils.h"
#include "esp_private/rtc_ctrl.h"
#include "esp_rom_sys.h"
#include "soc/interrupts.h"
#include "soc/soc_caps.h"

#if __XTENSA__
#include "xtensa/config/core-isa.h"
#endif

static const char *TAG = "duneos/intr";

#define LINES     32
#define OFF_LINE  6          /* a line no source can raise: sending a source there disconnects it */
#define BIT_OF(n) (1u << (n))

/* The levels whose handlers may be written in C: above them the vectors save no context for it. On
 * DuneOS's own scheduler they are one, because its critical sections mask no more than its handlers. */
#ifdef OSAL_BACKEND_DSCHED
#define C_LEVELS ESP_INTR_FLAG_LEVEL1
#else
#define C_LEVELS ESP_INTR_FLAG_LOWMED
#endif
#define LOWEST_LEVEL 1
#define C_LEVEL_TOP  3

typedef struct intr_handle_data_t rec_t;

struct intr_handle_data_t {
    intr_handler_t fn;
    void          *arg;
    rec_t         *next;         /* the next handler of the line */
    rec_t         *lines;        /* a first record: the next line's */
    int16_t        source;
    uint16_t       line   : 5;
    uint16_t       core   : 1;
    uint16_t       used   : 1;
    uint16_t       off    : 1;   /* not to be called: turned off, leaving, or nobody's */
    uint16_t       filter : 1;   /* this is a filter_t */
    uint16_t       level  : 2;   /* from here on: of the line, in its first record */
    uint16_t       shared : 1;
    uint16_t       alone  : 1;   /* shared, but only inside its group */
    uint16_t       iram   : 1;
};

/* The few callers that say which status bits are theirs, or that share a line inside a named group. */
typedef struct {
    rec_t              r;
    volatile uint32_t *status;
    uint32_t           mask;
    const char        *group;
} filter_t;

static rec_t            *s_lines;
static uint32_t          s_flash[SOC_CPU_CORES_NUM];    /* lines to turn off while the flash is written */
static uint32_t          s_cut[SOC_CPU_CORES_NUM];      /* those that were on when it began */
static uint8_t           s_writing[SOC_CPU_CORES_NUM];
static uint32_t          s_running[SOC_CPU_CORES_NUM];  /* lines inside line_run(), written by their core only */
static osal_spinlock_t   s_lock = OSAL_SPINLOCK_INIT;

/* ----- the lines of each chip ----- */

#if __XTENSA__

#if CONFIG_BT_ENABLED
#error "the Bluetooth controller of the ESP32 and the ESP32-S3 takes lines by number: reserve them here"
#endif

#define RADIO_LINE 0
#define BB_LINE    4             /* the radio's baseband, on core 0 */

/* What the radio's code takes by number; everything above level 3 (watchdog, caches, inter-core stop) is
 * out of reach of a handler in C. */
static uint32_t reserved(int core)
{
    uint32_t lines = core == 0 ? BIT_OF(BB_LINE) : 0;
#if CONFIG_IDF_TARGET_ESP32
    lines |= BIT_OF(RADIO_LINE);
#elif CONFIG_ESP_WIFI_TASK_PINNED_TO_CORE_1
    lines |= core == 1 ? BIT_OF(RADIO_LINE) : 0;
#else
    lines |= core == 0 ? BIT_OF(RADIO_LINE) : 0;
#endif
    return lines;
}

static uint32_t lines_of(int level, bool edge)
{
    static const uint32_t of_level[] = { XCHAL_INTLEVEL1_MASK, XCHAL_INTLEVEL2_MASK, XCHAL_INTLEVEL3_MASK };
    return of_level[level - LOWEST_LEVEL] & (edge ? XCHAL_INTTYPE_MASK_EXTERN_EDGE : XCHAL_INTTYPE_MASK_EXTERN_LEVEL);
}

static void line_shape(int line, int level, bool edge)
{
    (void)level;
    if (edge)
        esp_cpu_intr_edge_ack(line);
}

#else

/* The vector table names the lines whose handlers are in assembler: watchdog, caches, inter-core stop. */
#if SOC_INT_CLIC_SUPPORTED
static uint32_t reserved(int core)
{
    (void)core;
    extern intptr_t _mtvt_table[];
    extern intptr_t _interrupt_handler;
    enum { CPU_OWN_VECTORS = 16 };
    uint32_t lines = BIT_OF(OFF_LINE);
    for (int n = 0; n < LINES; n++)
        if (_mtvt_table[CPU_OWN_VECTORS + n] != (intptr_t)&_interrupt_handler)
            lines |= BIT_OF(n);
    return lines;
}
#else
/* There the table is made of jumps, which ESP-IDF's description of a line reads; it adds the radio's line. */
static uint32_t reserved(int core)
{
    uint32_t lines = BIT_OF(OFF_LINE);
    for (int n = 0; n < LINES; n++) {
        esp_cpu_intr_desc_t d;
        esp_cpu_intr_get_desc(core, n, &d);
        if (d.flags & (ESP_CPU_INTR_DESC_FLAG_RESVD | ESP_CPU_INTR_DESC_FLAG_SPECIAL))
            lines |= BIT_OF(n);
    }
    return lines;
}
#endif

static uint32_t lines_of(int level, bool edge)
{
    (void)level;
    (void)edge;
    return UINT32_MAX;
}

static void line_shape(int line, int level, bool edge)
{
    esp_cpu_intr_set_priority(line, level);
    esp_cpu_intr_set_type(line, edge ? ESP_CPU_INTR_TYPE_EDGE : ESP_CPU_INTR_TYPE_LEVEL);
    if (edge)
        esp_cpu_intr_edge_ack(line);
}

#endif

/* ----- the vectors' side ----- */

/* The fence is what the promise of ll_intr_free() rests on: the line is seen as running before its records are
 * read, and a record is taken out before the line is looked at. */
#define RUNNING_FENCE() __atomic_thread_fence(__ATOMIC_SEQ_CST)

static inline __attribute__((always_inline)) bool is_mine(const rec_t *r)
{
    const filter_t *f = (const filter_t *)r;
    return !r->filter || !f->status || (*f->status & f->mask);
}

static void IRAM_ATTR line_run(void *arg)
{
    const rec_t *r = arg;
    uint32_t *running = &s_running[esp_cpu_get_core_id()];
    /* A handler of a higher level that cuts in here gives the word back as it found it. */
    const uint32_t before = *running;
    __atomic_store_n(running, before | BIT_OF(r->line), __ATOMIC_RELAXED);
    RUNNING_FENCE();
    do {
        if (!r->off && is_mine(r))
            r->fn(r->arg);
        r = r->next;
    } while (r);
    RUNNING_FENCE();
    __atomic_store_n(running, before, __ATOMIC_RELAXED);
}

/* ----- choosing a line ----- */

static rec_t *line_find(int core, int line)
{
    for (rec_t *l = s_lines; l; l = l->lines)
        if (l->core == core && l->line == line)
            return l;
    return NULL;
}

static int line_users(const rec_t *l)
{
    int n = 0;
    for (; l; l = l->next)
        n += l->used;
    return n;
}

static bool line_has(const rec_t *l, int source)
{
    for (; l; l = l->next)
        if (l->used && l->source == source)
            return true;
    return false;
}

static const char *line_group(const rec_t *l)
{
    for (; l; l = l->next)
        if (l->used && l->filter && ((const filter_t *)l)->group)
            return ((const filter_t *)l)->group;
    return NULL;
}

typedef struct {
    int         core, source;
    int         levels;          /* ESP_INTR_FLAG_LEVEL1 to 3 */
    bool        shared, alone, iram, edge;
    const char *group;
} want_t;

static bool line_fits(const rec_t *l, const want_t *w)
{
    if (!w->shared || !l->shared || l->alone != w->alone || l->iram != w->iram || !(w->levels & BIT_OF(l->level)))
        return false;
    const char *group = line_group(l);
    if (!w->alone && !w->group)
        return !group;
    return w->group && group && strcmp(group, w->group) == 0;
}

/* The line a request gets, and its level: the line with the fewest handlers of those that fit and are
 * shared already, else a free one, the lowest level first. A source reaches one line per core, so one that is already connected leaves no
 * choice. -1: none. */
static int line_choose(const want_t *w, int *level)
{
    int      best = -1, best_users = 0;
    uint32_t taken = reserved(w->core);
    for (const rec_t *l = s_lines; l; l = l->lines) {
        if (l->core != w->core)
            continue;
        const int users = line_users(l);
        if (users == 0)
            continue;
        taken |= BIT_OF(l->line);
        bool fits = line_fits(l, w);
        if (line_has(l, w->source)) {
            *level = l->level;
            return fits ? l->line : -1;
        }
        if (fits && (best < 0 || users < best_users || (users == best_users && l->line < best))) {
            best = l->line;
            best_users = users;
            *level = l->level;
        }
    }
    if (best >= 0)
        return best;
    for (int lv = LOWEST_LEVEL; lv <= C_LEVEL_TOP; lv++) {
        if (!(w->levels & BIT_OF(lv)))
            continue;
        for (uint32_t open = lines_of(lv, w->edge) & ~taken; open; open &= open - 1u) {
            int line = __builtin_ctz(open);
            /* Somebody who came round this file, as the radio's code does. */
            if (!line_find(w->core, line) && esp_cpu_intr_has_handler(line))
                continue;
            *level = lv;
            return line;
        }
    }
    return -1;
}

/* ----- the calls ----- */

static bool in_isr_memory(intr_handler_t fn)
{
    const void *p = (const void *)fn;
    return esp_ptr_in_iram(p) || esp_ptr_in_rtc_iram_fast(p) || esp_ptr_in_rom(p);
}

static esp_err_t request_check(const esp_intr_alloc_info_t *in, want_t *w)
{
    const int flags = in->flags;
    *w = (want_t){
        .source = in->source,
        .alone  = flags & ESP_INTR_FLAG_SHARED_PRIVATE,
        .shared = flags & (ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_SHARED_PRIVATE),
        .iram   = flags & ESP_INTR_FLAG_IRAM,
        .edge   = flags & ESP_INTR_FLAG_EDGE,
        .group  = in->bind_by.name,
    };
    if ((w->shared && w->edge) || (in->intrstatusreg && !in->intrstatusmask) || (w->group && !w->shared))
        return ESP_ERR_INVALID_ARG;
    if (w->iram && in->handler && !in_isr_memory(in->handler))
        return ESP_ERR_INVALID_ARG;
    /* Not served: a line by the handle of another, a level that takes assembler, and the CPU's own
     * sources, which no matrix can disconnect. */
    if (in->bind_by.handle || !in->handler || in->source < 0 || in->source >= ETS_MAX_INTR_SOURCE)
        return ESP_ERR_NOT_SUPPORTED;
    int asked = flags & ESP_INTR_FLAG_LEVELMASK;
    if (!asked)
        asked = w->shared ? ESP_INTR_FLAG_LEVEL1 : ESP_INTR_FLAG_LOWMED;
    w->levels = asked & C_LEVELS;
    return w->levels ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

static void IRAM_ATTR source_route(const rec_t *r, bool on)
{
    esp_rom_route_intr_matrix(r->core, (uint32_t)r->source, on ? r->line : OFF_LINE);
}

static esp_err_t intr_take(const esp_intr_alloc_info_t *in, intr_handle_t *out)
{
    want_t w;
    esp_err_t err = request_check(in, &w);
    if (err != ESP_OK) {
        klog_e(TAG, "source %d, flags 0x%x: refused (%d)", in->source, (unsigned)in->flags, err);
        return err;
    }
    const bool filter = in->intrstatusreg || w.group;
    const size_t size = filter ? sizeof(filter_t) : sizeof(rec_t);
    rec_t *spare = osal_mem_calloc(1, size, OSAL_MEM_INTERNAL);
    if (!spare)
        return ESP_ERR_NO_MEM;

    osal_critical_enter(&s_lock);
    w.core = esp_cpu_get_core_id();
    int level = 0, line = -1;
    for (const rec_t *l = s_lines; w.group && l; l = l->lines) {
        const char *group = line_group(l);
        if (l->core != w.core && group && strcmp(group, w.group) == 0)
            err = ESP_ERR_INVALID_STATE;         /* the group's handlers would run on two cores */
    }
    if (err == ESP_OK) {
        line = line_choose(&w, &level);
        err = line < 0 ? ESP_ERR_NOT_FOUND : ESP_OK;
    }
    if (err != ESP_OK) {
        osal_critical_exit(&s_lock);
        osal_mem_free(spare);
        klog_e(TAG, "source %d, flags 0x%x: no line (%d)", in->source, (unsigned)in->flags, err);
        return err;
    }

    rec_t *first = line_find(w.core, line), *r = spare;
    const bool fresh = !first || line_users(first) == 0;
    if (first && !first->used && (first->filter || !filter))
        r = first;
    r->source = (int16_t)in->source;
    r->line = (uint16_t)line;
    r->core = (uint16_t)w.core;
    r->used = 1;
    r->fn = in->handler;
    r->arg = in->arg;
    if (filter)
        r->filter = 1;
    if (r->filter) {
        filter_t *f = (filter_t *)r;
        f->status = (volatile uint32_t *)(uintptr_t)in->intrstatusreg;
        f->mask = in->intrstatusmask;
        f->group = w.group;
    }
    __sync_synchronize();
    r->off = (in->flags & ESP_INTR_FLAG_INTRDISABLED) != 0;
    if (r != first && first) {
        r->next = first->next;
        __sync_synchronize();
        first->next = r;
    } else if (!first) {
        first = r;
        r->lines = s_lines;
        s_lines = r;
        esp_cpu_intr_set_handler(line, line_run, r);
    }

    if (fresh) {
        first->level = (uint16_t)level;
        first->shared = w.shared;
        first->alone = w.alone;
        first->iram = w.iram;
        if (!w.iram)
            s_flash[w.core] |= BIT_OF(line);
        line_shape(line, level, w.edge);
        esp_cpu_intr_enable(BIT_OF(line));
    }
    if (out)
        *out = r;
    if (!r->off)
        source_route(r, true);
    osal_critical_exit(&s_lock);
    if (r != spare)
        osal_mem_free(spare);
    return ESP_OK;
}

/* Disconnects the source of a handler that is off, unless another handler of the line still wants it. */
static void IRAM_ATTR source_cut(const rec_t *first, const rec_t *gone)
{
    for (const rec_t *r = first; r; r = r->next)
        if (r->used && !r->off && r->source == gone->source)
            return;
    source_route(gone, false);
}

static rec_t *IRAM_ATTR line_first(const rec_t *r)
{
    rec_t *l = s_lines;
    while (l->core != r->core || l->line != r->line)
        l = l->lines;
    return l;
}

static esp_err_t intr_leave(rec_t *r)
{
    if (!r)
        return ESP_ERR_INVALID_ARG;
    const int core = r->core, line = r->line;
    osal_critical_enter(&s_lock);
    rec_t *first = line_first(r);
    r->off = 1;
    source_cut(first, r);
    if (r != first) {
        rec_t *before = first;
        while (before->next != r)
            before = before->next;
        before->next = r->next;
    }
    if (line_users(first) == (r == first))
        s_flash[core] &= ~BIT_OF(line);
    osal_critical_exit(&s_lock);

#if SOC_CPU_CORES_NUM > 1
    /* On its own core a handler cannot be half way through while a task runs. */
    RUNNING_FENCE();
    while (esp_cpu_get_core_id() != core && (__atomic_load_n(&s_running[core], __ATOMIC_RELAXED) & BIT_OF(line))) {
    }
#endif
    if (r != first) {
        osal_mem_free(r);
        return ESP_OK;
    }
    osal_critical_enter(&s_lock);
    r->used = 0;
    osal_critical_exit(&s_lock);
    return ESP_OK;
}

esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t handler, void *arg, intr_handle_t *handle)
{
    const esp_intr_alloc_info_t in = { .source = source, .flags = flags, .handler = handler, .arg = arg };
    return intr_take(&in, handle);
}

esp_err_t ll_intr_free(intr_handle_t handle)
{
    return intr_leave(handle);
}

/* ----- ESP-IDF's names -----
 * The link sends to these the calls of its timer, inter-core call, SPI, crypto, USB, SD, display and
 * watchdog code (arch.cmake). The names below that are missing here have no caller: one is a link error. */

esp_err_t __wrap_esp_intr_alloc(int source, int flags, intr_handler_t handler, void *arg, intr_handle_t *handle)
{
    return ll_intr_alloc(source, flags, handler, arg, handle);
}

esp_err_t __wrap_esp_intr_alloc_intrstatus(int source, int flags, uint32_t reg, uint32_t mask,
                                           intr_handler_t handler, void *arg, intr_handle_t *handle)
{
    const esp_intr_alloc_info_t in = {
        .source = source, .flags = flags, .intrstatusreg = reg, .intrstatusmask = mask, .handler = handler, .arg = arg,
    };
    return intr_take(&in, handle);
}

esp_err_t __wrap_esp_intr_alloc_info(const esp_intr_alloc_info_t *info, intr_handle_t *handle)
{
    return info ? intr_take(info, handle) : ESP_ERR_INVALID_ARG;
}

esp_err_t __wrap_esp_intr_free(intr_handle_t handle)
{
    return intr_leave(handle);
}

/* From any core and any handler, the flash being written or not: the matrix does it. */
esp_err_t IRAM_ATTR __wrap_esp_intr_enable(intr_handle_t handle)
{
    if (!handle)
        return ESP_ERR_INVALID_ARG;
    osal_critical_enter_safe(&s_lock);
    handle->off = 0;
    source_route(handle, true);
    osal_critical_exit_safe(&s_lock);
    return ESP_OK;
}

esp_err_t IRAM_ATTR __wrap_esp_intr_disable(intr_handle_t handle)
{
    if (!handle)
        return ESP_ERR_INVALID_ARG;
    osal_critical_enter_safe(&s_lock);
    handle->off = 1;
    source_cut(line_first(handle), handle);
    osal_critical_exit_safe(&s_lock);
    return ESP_OK;
}

int __wrap_esp_intr_get_cpu(intr_handle_t handle)
{
    return handle ? handle->core : -1;
}

/* Around a flash write, on each core: the lines whose handlers are in the flash. */
void IRAM_ATTR __wrap_esp_intr_noniram_disable(void)
{
    const int core = esp_cpu_get_core_id();
    if (s_writing[core])
        abort();
    s_writing[core] = 1;
    s_cut[core] = esp_cpu_intr_get_enabled_mask() & s_flash[core];
    esp_cpu_intr_disable(s_cut[core]);
    rtc_isr_noniram_disable(core);
}

void IRAM_ATTR __wrap_esp_intr_noniram_enable(void)
{
    const int core = esp_cpu_get_core_id();
    if (!s_writing[core])
        abort();
    s_writing[core] = 0;
    esp_cpu_intr_enable(s_cut[core]);
    rtc_isr_noniram_enable(core);
}

/* A line of this core by its number, for the lines whose vectors are in assembler. */
void IRAM_ATTR __wrap_esp_intr_enable_source(int line)
{
    esp_cpu_intr_enable(BIT_OF(line));
}

void IRAM_ATTR __wrap_esp_intr_disable_source(int line)
{
    esp_cpu_intr_disable(BIT_OF(line));
}

/* The measurement build's list, in the words its reader knows (measure_irq.c). */
esp_err_t __wrap_esp_intr_dump(FILE *out)
{
    for (int core = 0; core < SOC_CPU_CORES_NUM; core++) {
        fprintf(out, "CPU %d interrupt status:\n", core);
        for (const rec_t *l = s_lines; l; l = l->lines) {
            if (l->core != core || line_users(l) == 0)
                continue;
            fprintf(out, " %2d     %d    Used: ", l->line, l->level);
            for (const rec_t *r = l; r; r = r->next)
                if (r->used)
                    fprintf(out, "%s ", esp_isr_names[r->source]);
            fprintf(out, "\n");
        }
    }
    return ESP_OK;
}
