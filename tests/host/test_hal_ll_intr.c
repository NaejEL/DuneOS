/*
 * The shipped ll_intr.c against a model of two cores, or of one: an interrupt matrix, enable bits, a table of
 * handlers. fake_intr/ stands for ESP-IDF's headers. One thread is one core; an interrupt is a call.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "tassert.h"

#include "ll_intr.c"

#define UNROUTED 16
#define FENCE    16                 /* bytes after a block that nobody may write */

static _Thread_local int t_core, t_masked;
static _Atomic int  g_matrix[SOC_CPU_CORES_NUM][ETS_MAX_INTR_SOURCE];
static _Atomic uint32_t g_enabled[SOC_CPU_CORES_NUM];
static struct { esp_cpu_intr_handler_t fn; void *arg; int level, edge; } g_line[SOC_CPU_CORES_NUM][LINES];
static int          g_not_iram, g_acked, g_rtc;
static atomic_int   g_blocks;
static int          g_no_memory;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
const char *const esp_isr_names[ETS_MAX_INTR_SOURCE] = { [40] = "FORTY", [41] = "FORTY_ONE" };
#if SOC_INT_CLIC_SUPPORTED
intptr_t _interrupt_handler;
intptr_t _mtvt_table[16 + LINES];
#elif !defined(__XTENSA__)
#define JUMPS_ELSEWHERE (BIT_OF(0) | BIT_OF(1) | BIT_OF(24) | BIT_OF(25) | BIT_OF(26) | BIT_OF(27))
void esp_cpu_intr_get_desc(int core, int line, esp_cpu_intr_desc_t *out)
{
    CHECK_INT(core, 0);
    *out = (esp_cpu_intr_desc_t){ .flags = JUMPS_ELSEWHERE & BIT_OF(line) ? ESP_CPU_INTR_DESC_FLAG_RESVD : 0 };
}
#endif

/* ---- the stand-ins ---- */
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
void osal_critical_enter(osal_spinlock_t *l) { (void)l; if (t_masked++ == 0) pthread_mutex_lock(&g_lock); }
void osal_critical_exit(osal_spinlock_t *l)  { (void)l; if (--t_masked == 0) pthread_mutex_unlock(&g_lock); }
void osal_critical_enter_safe(osal_spinlock_t *l) { osal_critical_enter(l); }
void osal_critical_exit_safe(osal_spinlock_t *l)  { osal_critical_exit(l); }
void *osal_mem_calloc(size_t n, size_t size, uint32_t f)
{
    CHECK_INT(f, OSAL_MEM_INTERNAL);
    CHECK(!t_masked);
    if (g_no_memory) return NULL;
    atomic_fetch_add(&g_blocks, 1);
    size_t *p = calloc(1, sizeof(size_t) * 2 + n * size + FENCE);
    *p = n * size;
    memset((char *)(p + 2) + n * size, 0xA5, FENCE);
    return p + 2;
}
void osal_mem_free(void *p)
{
    if (!p) return;
    CHECK(!t_masked);
    atomic_fetch_sub(&g_blocks, 1);
    size_t *b = (size_t *)p - 2;
    for (size_t i = 0; i < FENCE; i++) CHECK(((unsigned char *)p)[*b + i] == 0xA5);
    memset(p, 0xDD, *b);                /* a handler still in the block goes nowhere good */
    free(b);
}
int  esp_cpu_get_core_id(void) { return t_core; }
void esp_cpu_intr_edge_ack(int line) { (void)line; g_acked++; }
void esp_cpu_intr_set_priority(int line, int level) { g_line[t_core][line].level = level; }
void esp_cpu_intr_set_type(int line, esp_cpu_intr_type_t t) { g_line[t_core][line].edge = t == ESP_CPU_INTR_TYPE_EDGE; }
bool esp_cpu_intr_has_handler(int line) { return g_line[t_core][line].fn != NULL; }
void esp_cpu_intr_set_handler(int line, esp_cpu_intr_handler_t fn, void *arg)
{
    g_line[t_core][line].arg = arg;
    g_line[t_core][line].fn = fn;
}
void esp_cpu_intr_enable(uint32_t lines)  { atomic_fetch_or(&g_enabled[t_core], lines); }
void esp_cpu_intr_disable(uint32_t lines) { atomic_fetch_and(&g_enabled[t_core], ~lines); }
uint32_t esp_cpu_intr_get_enabled_mask(void) { return g_enabled[t_core]; }
bool esp_ptr_in_iram(const void *p) { (void)p; return !g_not_iram; }
void rtc_isr_noniram_disable(uint32_t core) { g_rtc += 1 + (int)core; }
void rtc_isr_noniram_enable(uint32_t core)  { g_rtc -= 1 + (int)core; }
void esp_rom_route_intr_matrix(int core, uint32_t source, uint32_t line)
{
    CHECK(t_masked);
    g_matrix[core][source] = (int)line;
}

/* The peripheral raises its source on this core. */
static bool raise_source(int source)
{
    int line = g_matrix[t_core][source];
    if (line == UNROUTED || line == OFF_LINE || !(g_enabled[t_core] & BIT_OF(line)))
        return false;
    g_line[t_core][line].fn(g_line[t_core][line].arg);
    return true;
}

static void power_on(void)
{
    while (s_lines) {
        CHECK_INT(line_users(s_lines), 0);
        rec_t *l = s_lines;
        s_lines = l->lines;
        osal_mem_free(l);
    }
    CHECK_INT(g_blocks, 0);
    memset(g_line, 0, sizeof g_line);
    memset(s_flash, 0, sizeof s_flash);
    for (int c = 0; c < SOC_CPU_CORES_NUM; c++) {
        g_enabled[c] = 0;
        for (int s = 0; s < ETS_MAX_INTR_SOURCE; s++) g_matrix[c][s] = UNROUTED;
    }
    t_core = 0;
}

static int g_ran[8];
static void count(void *arg) { g_ran[(intptr_t)arg]++; }

static int take(int source, int flags, intptr_t who, intr_handle_t *h)
{
    return __wrap_esp_intr_alloc(source, flags, count, (void *)who, h);
}

/* ---- what a caller sees ---- */

static void test_a_handler_runs_until_it_leaves(void)
{
    power_on();
    memset(g_ran, 0, sizeof g_ran);
    intr_handle_t h = NULL;
    CHECK_INT(take(40, 0, 1, &h), ESP_OK);
    CHECK(h != NULL);
    CHECK(raise_source(40));
    CHECK_INT(g_ran[1], 1);
    CHECK_INT(__wrap_esp_intr_get_cpu(h), 0);
    CHECK_INT(__wrap_esp_intr_disable(h), ESP_OK);
    CHECK(!raise_source(40));
    CHECK_INT(__wrap_esp_intr_enable(h), ESP_OK);
    CHECK(raise_source(40));
    CHECK_INT(g_ran[1], 2);
    CHECK_INT(ll_intr_free(h), ESP_OK);
    CHECK(!raise_source(40));
    /* The line keeps its record, and the next one to take it needs no other. */
    int blocks = g_blocks;
    CHECK_INT(blocks, 1);
    CHECK_INT(take(41, 0, 2, &h), ESP_OK);
    CHECK_INT(g_blocks, blocks);
    CHECK(raise_source(41));
    CHECK_INT(g_ran[2], 1);
    CHECK_INT(ll_intr_free(h), ESP_OK);
}

static void test_it_can_start_off(void)
{
    power_on();
    memset(g_ran, 0, sizeof g_ran);
    intr_handle_t h;
    CHECK_INT(take(40, ESP_INTR_FLAG_INTRDISABLED, 1, &h), ESP_OK);
    CHECK(!raise_source(40));
    CHECK_INT(__wrap_esp_intr_enable(h), ESP_OK);
    CHECK(raise_source(40));
    CHECK_INT(g_ran[1], 1);
    CHECK_INT(ll_intr_free(h), ESP_OK);
}

static void test_a_shared_line(void)
{
    power_on();
    memset(g_ran, 0, sizeof g_ran);
    intr_handle_t a, b, c, d;
    CHECK_INT(take(40, ESP_INTR_FLAG_SHARED, 1, &a), ESP_OK);
    CHECK_INT(take(41, ESP_INTR_FLAG_SHARED, 2, &b), ESP_OK);
    CHECK_INT(take(40, ESP_INTR_FLAG_SHARED, 3, &c), ESP_OK);      /* the same source, twice */
    CHECK_INT(g_matrix[0][40], g_matrix[0][41]);
    CHECK_INT(take(42, 0, 4, &d), ESP_OK);
    CHECK(g_matrix[0][42] != g_matrix[0][40]);
    CHECK(raise_source(41));
    CHECK(g_ran[1] == 1 && g_ran[2] == 1 && g_ran[3] == 1 && g_ran[4] == 0);
    /* One of the two that listen to a source goes quiet: the other still hears it. */
    CHECK_INT(__wrap_esp_intr_disable(a), ESP_OK);
    CHECK(raise_source(40));
    CHECK(g_ran[1] == 1 && g_ran[2] == 2 && g_ran[3] == 2);
    CHECK_INT(__wrap_esp_intr_disable(c), ESP_OK);
    CHECK(!raise_source(40));
    CHECK_INT(__wrap_esp_intr_enable(a), ESP_OK);
    CHECK(raise_source(40));
    CHECK(g_ran[1] == 2 && g_ran[2] == 3 && g_ran[3] == 2);
    /* The first one to come leaves first; its place is free for the next. */
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK(raise_source(41));
    CHECK(g_ran[1] == 2 && g_ran[2] == 4);
    CHECK_INT(take(43, ESP_INTR_FLAG_SHARED, 5, &a), ESP_OK);
    CHECK_INT(g_matrix[0][43], g_matrix[0][41]);
    CHECK(raise_source(43));
    CHECK(g_ran[1] == 2 && g_ran[2] == 5 && g_ran[5] == 1);
    CHECK_INT(ll_intr_free(b), ESP_OK);
    CHECK_INT(ll_intr_free(c), ESP_OK);
    CHECK_INT(ll_intr_free(d), ESP_OK);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK(!raise_source(43) && !raise_source(41) && !raise_source(40) && !raise_source(42));
}

static void test_who_may_share(void)
{
    power_on();
    intr_handle_t a, b, c, d;
    CHECK_INT(take(40, ESP_INTR_FLAG_SHARED, 1, &a), ESP_OK);
    CHECK_INT(take(41, ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_IRAM, 1, &b), ESP_OK);
    CHECK(g_matrix[0][40] != g_matrix[0][41]);              /* only one of the two stays on during a write */
    CHECK_INT(take(42, ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_LEVEL2, 1, &c), ESP_OK);
    CHECK(g_matrix[0][42] != g_matrix[0][40]);
    CHECK_INT(take(40, 0, 1, &d), ESP_ERR_NOT_FOUND);       /* a source reaches one line of a core */
    CHECK_INT(take(42, ESP_INTR_FLAG_SHARED, 1, &d), ESP_ERR_NOT_FOUND);
    /* Of the lines that fit, the one with the fewest handlers, then the lowest number. */
    intr_handle_t e;
    CHECK_INT(take(43, ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_LOWMED, 1, &d), ESP_OK);
    CHECK_INT(g_matrix[0][43], g_matrix[0][40]);
    CHECK_INT(take(44, ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_LOWMED, 1, &e), ESP_OK);
    CHECK_INT(g_matrix[0][44], g_matrix[0][42]);
    CHECK_INT(ll_intr_free(d), ESP_OK);
    CHECK_INT(ll_intr_free(e), ESP_OK);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(ll_intr_free(b), ESP_OK);
    CHECK_INT(ll_intr_free(c), ESP_OK);
}

/* A line that empties keeps nothing of what it was. */
static void test_a_line_is_used_again(void)
{
    static const int was[] = { 0, ESP_INTR_FLAG_SHARED, ESP_INTR_FLAG_IRAM, ESP_INTR_FLAG_SHARED_PRIVATE };
    static const int is[]  = { ESP_INTR_FLAG_SHARED, ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_IRAM };
    for (unsigned i = 0; i < 4; i++) {
        for (unsigned j = 0; j < 2; j++) {
            power_on();
            intr_handle_t a, b, c;
            CHECK_INT(take(40, was[i], 1, &a), ESP_OK);
            int line = g_matrix[0][40];
            CHECK_INT(ll_intr_free(a), ESP_OK);
            CHECK_INT(take(41, is[j], 1, &a), ESP_OK);
            CHECK_INT(take(42, is[j], 1, &b), ESP_OK);
            CHECK(g_matrix[0][41] == line && g_matrix[0][42] == line);
            CHECK_INT(take(43, 0, 1, &c), ESP_OK);
            CHECK(g_matrix[0][43] != line);
            CHECK_INT(ll_intr_free(a), ESP_OK);
            CHECK_INT(ll_intr_free(b), ESP_OK);
            CHECK_INT(ll_intr_free(c), ESP_OK);
        }
    }
}

/* A handler of a higher level cuts into another one: the first line still counts as running after it. */
static uint32_t g_seen[3];
static void cuts_in(void *arg) { (void)arg; g_seen[1] = s_running[0]; }
static void is_cut(void *arg)
{
    (void)arg;
    g_seen[0] = s_running[0];
    raise_source(41);
    g_seen[2] = s_running[0];
}

static void test_handlers_inside_handlers(void)
{
    power_on();
    intr_handle_t a, b;
    CHECK_INT(ll_intr_alloc(40, ESP_INTR_FLAG_LEVEL1, is_cut, NULL, &a), ESP_OK);
    CHECK_INT(ll_intr_alloc(41, ESP_INTR_FLAG_LEVEL2, cuts_in, NULL, &b), ESP_OK);
    CHECK(raise_source(40));
    CHECK_INT(g_seen[0], BIT_OF(g_matrix[0][40]));
    CHECK_INT(g_seen[1], BIT_OF(g_matrix[0][40]) | BIT_OF(g_matrix[0][41]));
    CHECK_INT(g_seen[2], g_seen[0]);
    CHECK_INT(s_running[0], 0);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(ll_intr_free(b), ESP_OK);
}

static void test_refusals_leave_nothing(void)
{
    power_on();
    intr_handle_t h;
    CHECK_INT(take(40, ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_EDGE, 1, &h), ESP_ERR_INVALID_ARG);
    CHECK_INT(take(40, ESP_INTR_FLAG_LEVEL4, 1, &h), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(take(40, ESP_INTR_FLAG_NMI, 1, &h), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(take(-3, 0, 1, &h), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(take(ETS_MAX_INTR_SOURCE, 0, 1, &h), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(__wrap_esp_intr_alloc(40, 0, NULL, NULL, &h), ESP_ERR_NOT_SUPPORTED);
    CHECK_INT(__wrap_esp_intr_alloc_intrstatus(40, 0, 0x1000, 0, count, NULL, &h), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_intr_alloc_info(NULL, &h), ESP_ERR_INVALID_ARG);
    g_not_iram = 1;
    CHECK_INT(take(40, ESP_INTR_FLAG_IRAM, 1, &h), ESP_ERR_INVALID_ARG);
    g_not_iram = 0;
    g_no_memory = 1;
    CHECK_INT(take(40, 0, 1, &h), ESP_ERR_NO_MEM);
    g_no_memory = 0;
    CHECK_INT(ll_intr_free(NULL), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_intr_enable(NULL), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_intr_disable(NULL), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_intr_get_cpu(NULL), -1);
    CHECK_INT(g_blocks, 0);
    CHECK(!raise_source(40));
}

/* ---- the lines ---- */

static uint32_t take_all(int flags, int level_wanted)
{
    uint32_t got = 0;
    intr_handle_t h[ETS_MAX_INTR_SOURCE];
    int n = 0;
    while (n < ETS_MAX_INTR_SOURCE && take(n, flags, 0, &h[n]) == ESP_OK) {
        int line = g_matrix[t_core][n];
        CHECK(!(got & BIT_OF(line)));
        CHECK_INT(h[n]->level, level_wanted);
        got |= BIT_OF(line);
        n++;
    }
    while (n) CHECK_INT(ll_intr_free(h[--n]), ESP_OK);
    return got;
}

static void test_every_line_a_handler_may_have(void)
{
    power_on();
#ifdef __XTENSA__
#if CONFIG_IDF_TARGET_ESP32
    const uint32_t radio_on_1 = BIT_OF(0);
#else
    const uint32_t radio_on_1 = 0;
#endif
    const uint32_t one = BIT_OF(1) | BIT_OF(2) | BIT_OF(3) | BIT_OF(5) | BIT_OF(8) | BIT_OF(9) | BIT_OF(12) |
                         BIT_OF(13) | BIT_OF(17) | BIT_OF(18);
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL1, 1), one);
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL2, 2), BIT_OF(19) | BIT_OF(20) | BIT_OF(21));
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL3, 3), BIT_OF(23) | BIT_OF(27));
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_EDGE, 1), BIT_OF(10));
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL3 | ESP_INTR_FLAG_EDGE, 3), BIT_OF(22));
    CHECK_INT(g_acked, 2);
    t_core = 1;
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL1, 1), (one | BIT_OF(0) | BIT_OF(4)) & ~radio_on_1);
#else
#if SOC_INT_CLIC_SUPPORTED
    _mtvt_table[16 + 24] = _mtvt_table[16 + 25] = 1;        /* handlers in assembler */
    for (int i = 0; i < LINES; i++)
        if (i != 24 && i != 25) _mtvt_table[16 + i] = (intptr_t)&_interrupt_handler;
    const uint32_t all = ~(BIT_OF(OFF_LINE) | BIT_OF(24) | BIT_OF(25));
#else
    const uint32_t all = ~(BIT_OF(OFF_LINE) | JUMPS_ELSEWHERE);
#endif
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL1, 1), all);
    CHECK_INT(take_all(ESP_INTR_FLAG_LEVEL3, 3), all);
    intr_handle_t h;
    CHECK_INT(take(40, ESP_INTR_FLAG_LEVEL2 | ESP_INTR_FLAG_LEVEL3 | ESP_INTR_FLAG_EDGE, 0, &h), ESP_OK);
    int line = g_matrix[0][40];
    CHECK(g_line[0][line].level == 2 && g_line[0][line].edge == 1);
    CHECK_INT(ll_intr_free(h), ESP_OK);
    CHECK_INT(take(40, 0, 0, &h), ESP_OK);
    CHECK_INT(g_matrix[0][40], line);
    CHECK(g_line[0][line].level == 1 && g_line[0][line].edge == 0);
    CHECK_INT(ll_intr_free(h), ESP_OK);
#endif
}

/* The radio's code registers its handler by line number: this file leaves it alone. */
static void test_a_line_taken_by_number(void)
{
    power_on();
    CHECK(take_all(ESP_INTR_FLAG_LEVEL1, 1) & BIT_OF(3));
    power_on();
    esp_cpu_intr_set_handler(3, count, NULL);
    CHECK(!(take_all(ESP_INTR_FLAG_LEVEL1, 1) & BIT_OF(3)));
    CHECK(g_line[0][3].fn == count);
}

/* ---- status bits and groups, as the display's DMA uses them ---- */

static void test_status_bits(void)
{
    power_on();
    memset(g_ran, 0, sizeof g_ran);
    static uint32_t s_status;
    if ((uintptr_t)&s_status > UINT32_MAX) return;          /* the register's address is 32 bits wide */
    intr_handle_t a, b, c;
    const uint32_t reg = (uint32_t)(uintptr_t)&s_status;
    CHECK_INT(__wrap_esp_intr_alloc_intrstatus(40, ESP_INTR_FLAG_SHARED, reg, 1, count, (void *)1, &a), ESP_OK);
    CHECK_INT(__wrap_esp_intr_alloc_intrstatus(40, ESP_INTR_FLAG_SHARED, reg, 2, count, (void *)2, &b), ESP_OK);
    s_status = 2;
    CHECK(raise_source(40));
    CHECK(g_ran[1] == 0 && g_ran[2] == 1);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(take(41, ESP_INTR_FLAG_SHARED, 3, &c), ESP_OK);   /* no filter, in a place that had one */
    s_status = 0;
    CHECK(raise_source(41));
    CHECK(g_ran[1] == 0 && g_ran[2] == 1 && g_ran[3] == 1);
    CHECK_INT(ll_intr_free(b), ESP_OK);
    CHECK_INT(ll_intr_free(c), ESP_OK);
    /* A line whose first record has no room for them. */
    power_on();
    CHECK_INT(take(40, 0, 1, &a), ESP_OK);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(__wrap_esp_intr_alloc_intrstatus(40, 0, reg, 1, count, (void *)4, &a), ESP_OK);
    CHECK(raise_source(40));
    CHECK_INT(g_ran[4], 0);
    s_status = 1;
    CHECK(raise_source(40));
    CHECK_INT(g_ran[4], 1);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    power_on();
}

static int take_in_group(int source, int flags, const char *group, intr_handle_t *h)
{
    const esp_intr_alloc_info_t in = { .source = source, .flags = flags, .handler = count, .bind_by.name = group };
    return __wrap_esp_intr_alloc_info(&in, h);
}

static void test_groups(void)
{
    power_on();
    char again[] = "display";
    intr_handle_t a, b, c, d, e;
    const int flags = ESP_INTR_FLAG_SHARED_PRIVATE;
    CHECK_INT(take_in_group(40, flags, "display", &a), ESP_OK);
    CHECK_INT(take_in_group(41, flags, again, &b), ESP_OK);
    CHECK_INT(g_matrix[0][41], g_matrix[0][40]);
    CHECK_INT(take_in_group(42, flags, "other", &c), ESP_OK);
    CHECK(g_matrix[0][42] != g_matrix[0][40]);
    CHECK_INT(take(43, ESP_INTR_FLAG_SHARED, 0, &d), ESP_OK);
    CHECK(g_matrix[0][43] != g_matrix[0][40] && g_matrix[0][43] != g_matrix[0][42]);
    CHECK_INT(take(44, flags, 0, &e), ESP_OK);                  /* alone, and no group to join */
    CHECK(g_matrix[0][44] != g_matrix[0][40] && g_matrix[0][44] != g_matrix[0][42] && g_matrix[0][44] != g_matrix[0][43]);
    intr_handle_t f, g;
    CHECK_INT(take(46, flags, 0, &f), ESP_OK);
    CHECK(g_matrix[0][46] != g_matrix[0][44]);
    CHECK_INT(ll_intr_free(d), ESP_OK);                         /* the only public line goes */
    CHECK_INT(take(43, ESP_INTR_FLAG_SHARED, 0, &d), ESP_OK);
    CHECK_INT(take(47, ESP_INTR_FLAG_SHARED, 0, &g), ESP_OK);
    CHECK_INT(g_matrix[0][47], g_matrix[0][43]);
    CHECK(g_matrix[0][43] != g_matrix[0][44] && g_matrix[0][43] != g_matrix[0][46]);
    CHECK_INT(ll_intr_free(g), ESP_OK);
    CHECK_INT(ll_intr_free(f), ESP_OK);
    CHECK_INT(ll_intr_free(e), ESP_OK);
#if SOC_CPU_CORES_NUM > 1
    t_core = 1;
    CHECK_INT(take_in_group(45, flags, "display", &e), ESP_ERR_INVALID_STATE);
    t_core = 0;
#endif
    CHECK_INT(take_in_group(45, 0, "display", &e), ESP_ERR_INVALID_ARG);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(take_in_group(45, flags, "display", &a), ESP_OK);
    CHECK_INT(g_matrix[0][45], g_matrix[0][41]);
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(ll_intr_free(b), ESP_OK);
    CHECK_INT(ll_intr_free(c), ESP_OK);
    CHECK_INT(ll_intr_free(d), ESP_OK);
}

/* ---- the flash being written ---- */

static void test_only_the_handlers_in_internal_ram_run_during_a_write(void)
{
    power_on();
    memset(g_ran, 0, sizeof g_ran);
    intr_handle_t a, b, c;
    CHECK_INT(take(40, ESP_INTR_FLAG_IRAM, 1, &a), ESP_OK);
    CHECK_INT(take(41, 0, 2, &b), ESP_OK);
    CHECK_INT(take(42, 0, 3, &c), ESP_OK);
    const uint32_t off_by_hand = BIT_OF(g_matrix[0][42]);
    __wrap_esp_intr_disable_source(g_matrix[0][42]);
    __wrap_esp_intr_noniram_disable();
    CHECK_INT(g_rtc, 1);
    CHECK(raise_source(40));
    CHECK(!raise_source(41));
    CHECK(!raise_source(42));
    __wrap_esp_intr_noniram_enable();
    CHECK_INT(g_rtc, 0);
    CHECK(raise_source(41));
    CHECK(!(g_enabled[0] & off_by_hand));                       /* it was off before */
    __wrap_esp_intr_enable_source(g_matrix[0][42]);
    CHECK(raise_source(42));
    /* The line changes hands, from flash to internal RAM and back. */
    int line = g_matrix[0][41];
    CHECK_INT(ll_intr_free(b), ESP_OK);
    CHECK_INT(take(41, ESP_INTR_FLAG_IRAM, 2, &b), ESP_OK);
    CHECK_INT(g_matrix[0][41], line);
    __wrap_esp_intr_noniram_disable();
    CHECK(raise_source(41));
    __wrap_esp_intr_noniram_enable();
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(ll_intr_free(b), ESP_OK);
    CHECK_INT(ll_intr_free(c), ESP_OK);
}

/* ---- the other core ---- */

#if SOC_CPU_CORES_NUM > 1

typedef struct { intr_handle_t h; int source; } far_t;

static void *far_switches(void *arg)
{
    far_t *f = arg;
    t_core = 1;
    CHECK_INT(__wrap_esp_intr_disable(f->h), ESP_OK);
    CHECK_INT(g_matrix[0][f->source], OFF_LINE);
    CHECK_INT(__wrap_esp_intr_enable(f->h), ESP_OK);
    CHECK(g_matrix[0][f->source] != OFF_LINE);
    CHECK_INT(g_matrix[1][f->source], UNROUTED);
    CHECK_INT(ll_intr_free(f->h), ESP_OK);
    return NULL;
}

static void test_calls_from_the_other_core(void)
{
    power_on();
    far_t f = { .source = 40 };
    CHECK_INT(take(40, 0, 1, &f.h), ESP_OK);
    pthread_t th;
    pthread_create(&th, NULL, far_switches, &f);
    pthread_join(th, NULL);
    CHECK(!raise_source(40));
}

/* A handler leaves, from the other core, while its line keeps firing: when the call returns nothing of it
 * runs, and its block may go. Two handlers stay on the line all along. */
#define ROUNDS 3000
typedef struct { atomic_int gone, runs; char pad[64]; } victim_t;
static _Atomic(intr_handle_t) g_leaving;
static _Atomic(victim_t *)    g_victim;
static atomic_int g_after, g_stop, g_kept;

static void victim_isr(void *arg)
{
    victim_t *v = arg;
    if (atomic_load(&v->gone)) atomic_fetch_add(&g_after, 1);
    for (volatile int i = 0; i < 50; i++) { }
    if (atomic_load(&v->gone)) atomic_fetch_add(&g_after, 1);
    atomic_fetch_add(&v->runs, 1);
}
static void kept_isr(void *arg) { (void)arg; atomic_fetch_add(&g_kept, 1); }

static void *leaver(void *arg)
{
    (void)arg;
    t_core = 1;
    while (!atomic_load(&g_stop)) {
        intr_handle_t h = atomic_load(&g_leaving);
        if (!h) continue;
        victim_t *v = atomic_load(&g_victim);
        while (!atomic_load(&v->runs)) { }
        if (ll_intr_free(h) != ESP_OK) atomic_fetch_add(&g_after, 1);
        atomic_store(&v->gone, 1);
        atomic_store(&g_leaving, NULL);
    }
    return NULL;
}

static void storm(int flags, bool others)
{
    power_on();
    atomic_store(&g_after, 0);
    atomic_store(&g_stop, 0);
    atomic_store(&g_kept, 0);
    intr_handle_t k1 = NULL, k2 = NULL;
    if (others) CHECK_INT(ll_intr_alloc(41, flags, kept_isr, NULL, &k1), ESP_OK);
    pthread_t th;
    pthread_create(&th, NULL, leaver, NULL);
    static victim_t v[ROUNDS];
    memset(v, 0, sizeof v);
    for (int i = 0; i < ROUNDS; i++) {
        intr_handle_t h;
        if (ll_intr_alloc(40, flags, victim_isr, &v[i], &h) != ESP_OK) { CHECK(!"no line"); break; }
        if (others && i == 0) CHECK_INT(ll_intr_alloc(42, flags, kept_isr, NULL, &k2), ESP_OK);
        atomic_store(&g_victim, &v[i]);
        atomic_store(&g_leaving, h);
        while (atomic_load(&g_leaving)) {
            raise_source(40);
            if (others) raise_source(41);
        }
        CHECK(!raise_source(40));
    }
    atomic_store(&g_stop, 1);
    pthread_join(th, NULL);
    CHECK_INT(atomic_load(&g_after), 0);
    if (others) {
        CHECK(atomic_load(&g_kept) >= 2 * ROUNDS);
        CHECK_INT(ll_intr_free(k1), ESP_OK);
        CHECK_INT(ll_intr_free(k2), ESP_OK);
    }
}

static void test_leaving_while_the_line_fires(void)
{
    storm(ESP_INTR_FLAG_LEVEL1, false);
    storm(ESP_INTR_FLAG_SHARED, true);
}

#endif

/* On one core a handler leaves between two of its runs, and its neighbours stay. */
static void test_leaving_a_line_that_goes_on(void)
{
    power_on();
    memset(g_ran, 0, sizeof g_ran);
    intr_handle_t a, b, c;
    CHECK_INT(take(40, ESP_INTR_FLAG_SHARED, 1, &a), ESP_OK);
    CHECK_INT(take(41, ESP_INTR_FLAG_SHARED, 2, &b), ESP_OK);
    CHECK_INT(take(42, ESP_INTR_FLAG_SHARED, 3, &c), ESP_OK);
    int blocks = g_blocks;
    CHECK(raise_source(40));
    CHECK_INT(ll_intr_free(b), ESP_OK);
    CHECK_INT(g_blocks, blocks - 1);
    CHECK(raise_source(40) && !raise_source(41));
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK(!raise_source(40) && raise_source(42));
    CHECK(g_ran[1] == 2 && g_ran[2] == 1 && g_ran[3] == 3);
    CHECK_INT(ll_intr_free(c), ESP_OK);
    CHECK_INT(s_running[0], 0);
}

static void test_the_list(void)
{
    power_on();
    intr_handle_t a, b;
    CHECK_INT(take(40, ESP_INTR_FLAG_SHARED, 1, &a), ESP_OK);
    CHECK_INT(take(41, ESP_INTR_FLAG_SHARED, 1, &b), ESP_OK);
    char text[256] = "";
    FILE *f = fmemopen(text, sizeof text, "w");
    CHECK_INT(__wrap_esp_intr_dump(f), ESP_OK);
    fclose(f);
    CHECK(strstr(text, "CPU 0 interrupt status:\n") && strstr(text, "Used: FORTY FORTY_ONE \n"));
    CHECK((strstr(text, "CPU 1 interrupt status:\n") != NULL) == (SOC_CPU_CORES_NUM > 1));
    CHECK_INT(ll_intr_free(a), ESP_OK);
    CHECK_INT(ll_intr_free(b), ESP_OK);
}

int main(void)
{
#if SOC_INT_CLIC_SUPPORTED
    for (int i = 0; i < 16 + LINES; i++) _mtvt_table[i] = (intptr_t)&_interrupt_handler;
#endif
    test_a_handler_runs_until_it_leaves();
    test_it_can_start_off();
    test_a_shared_line();
    test_who_may_share();
    test_a_line_is_used_again();
    test_handlers_inside_handlers();
    test_refusals_leave_nothing();
    test_every_line_a_handler_may_have();
    test_a_line_taken_by_number();
    test_status_bits();
    test_groups();
    test_only_the_handlers_in_internal_ram_run_during_a_write();
#if SOC_CPU_CORES_NUM > 1
    test_calls_from_the_other_core();
    test_leaving_while_the_line_fires();
#endif
    test_leaving_a_line_that_goes_on();
    test_the_list();
    return t_report("test_hal_ll_intr");
}
