/*
 * ESP-IDF's heap_caps_*, malloc() and free() on DuneOS's heap. The functions its remaining components call are here
 * and no other. All of it runs from flash and none of it from an interrupt.
 */
#include "esp_heap_caps.h"

#include <stdarg.h>
#include <string.h>

#include "sdkconfig.h"
#include "esp_heap_caps_init.h"
#include "esp_memory_utils.h"
#include "esp_private/heap_align_hw.h"
#include "esp_rom_sys.h"
#if __XTENSA__
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#endif

#include "duneos/dheap_regions.h"
#include "duneos/dheap_report.h"

#if !CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH
#error "DuneOS's heap runs from flash: CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH must be set, other drivers read it"
#endif
#if CONFIG_ESP32_IRAM_AS_8BIT_ACCESSIBLE_MEMORY
#error "DuneOS's heap has no byte access to instruction RAM (CONFIG_ESP32_IRAM_AS_8BIT_ACCESSIBLE_MEMORY)"
#endif

_Static_assert(MALLOC_CAP_32BIT == DHEAP_32BIT && MALLOC_CAP_8BIT == DHEAP_8BIT && MALLOC_CAP_DMA == DHEAP_DMA &&
               MALLOC_CAP_SPIRAM == DHEAP_SPIRAM && MALLOC_CAP_INTERNAL == DHEAP_INTERNAL &&
               MALLOC_CAP_DEFAULT == DHEAP_DEFAULT && MALLOC_CAP_RETENTION == DHEAP_RETENTION &&
               MALLOC_CAP_RTCRAM == DHEAP_RTCRAM && MALLOC_CAP_SPM == DHEAP_SPM && MALLOC_CAP_SIMD == DHEAP_SIMD,
               "ESP-IDF's capabilities changed their numbers");

bool osal_in_isr(void);                /* duneos/osal.h, whose backend header brings the scheduler's in */

#define PLAIN (MALLOC_CAP_DEFAULT | MALLOC_CAP_INTERNAL)
/* The requests whose size or alignment the hardware decides (esp_hw_support/heap_align_hw.c). */
#define HARDWARE (MALLOC_CAP_DMA | MALLOC_CAP_DMA_DESC_AHB | MALLOC_CAP_DMA_DESC_AXI | MALLOC_CAP_CACHE_ALIGNED | MALLOC_CAP_SIMD)

/* --- What is refused ------------------------------------------------------- */

#define CALLERS     5
#define STACK_WORDS 96

static void say(const char *what, const void *p, const char *why)
{
    static uint32_t s_times;
    uint32_t n = __atomic_add_fetch(&s_times, 1, __ATOMIC_RELAXED);
    if (n & (n - 1u)) return;                    /* the 1st, 2nd, 4th, 8th... */
    esp_rom_printf("heap: %s(%p) refused: %s, called from", what, p, why);
#if __XTENSA__
    esp_backtrace_frame_t f = { 0 };
    esp_backtrace_get_start(&f.pc, &f.sp, &f.next_pc);
    for (int i = 0; i < CALLERS + 1 && f.next_pc && esp_backtrace_get_next_frame(&f); i++)
        if (i > 0) esp_rom_printf(" 0x%08x", (unsigned)esp_cpu_process_stack_pc(f.pc));
#else
    /* No frame pointers: the return addresses are among the code addresses on the stack. */
    const uint32_t *sp = __builtin_frame_address(0);
    for (int i = 0, n = 0; i < STACK_WORDS && n < CALLERS; i++)
        if (esp_ptr_executable((const void *)sp[i]) && ++n) esp_rom_printf(" 0x%08x", (unsigned)sp[i]);
#endif
    esp_rom_printf(" (%u so far)\n", (unsigned)n);
}

void dheap_refused(const char *what, const void *p, dheap_error_t why)
{
    say(what, p, why == DHEAP_FREED_TWICE ? "freed already" : why == DHEAP_OVERRUN ? "written past its end" : "not a block");
#if CONFIG_DUNEOS_HEAP_DEBUG
    abort();
#endif
}

#if CONFIG_DUNEOS_HEAP_DEBUG
void dheap_written_after_free(const void *where)
{
    say("alloc", where, "free memory was written here");
    abort();
}
#endif

/* Before the first task runs, the question has no answer: a scheduler may read the state of the start-up as an
 * interrupt's. */
static bool s_tasks;

/* The first task calls it, once both cores have left their start-up stacks (freertos/app_startup.c). */
void heap_caps_enable_nonos_stack_heaps(void)
{
    s_tasks = true;
    dheap_regions_late();
}

static bool from_interrupt(const char *what, const void *p)
{
    if (!s_tasks || !osal_in_isr()) return false;
    say(what, p, "the heap is not for interrupts");
    return true;
}

/* --- One request ----------------------------------------------------------- */

#if CONFIG_HEAP_USE_HOOKS
#define HOOK_ALLOC(p, size, caps) do { if ((p) && esp_heap_trace_alloc_hook) esp_heap_trace_alloc_hook(p, size, caps); } while (0)
#define HOOK_FREE(p)              do { if (esp_heap_trace_free_hook) esp_heap_trace_free_hook(p); } while (0)
#else
#define HOOK_ALLOC(p, size, caps) ((void)0)
#define HOOK_FREE(p)              ((void)0)
#endif

#if CONFIG_HEAP_HAS_EXEC_HEAP
/* Memory to run code from. Where the instruction bus has its own address for it, that address is returned, and the
 * word in front of it holds the block's. */
static void *exec_block(size_t size, size_t align, uint32_t caps)
{
    if (caps & (MALLOC_CAP_8BIT | MALLOC_CAP_DMA)) return NULL;
    size = (size + 3u) & ~(size_t)3u;
    uint32_t *block = dheap_regions_alloc(size + 4u, align, caps | MALLOC_CAP_32BIT);
    if (!block || esp_dram_match_iram() || !esp_ptr_in_diram_dram(block)) return block;
#if SOC_DIRAM_INVERTED
    uint32_t *code = esp_ptr_diram_dram_to_iram((uint8_t *)block + size);
#else
    uint32_t *code = esp_ptr_diram_dram_to_iram(block);
#endif
    *code = (uint32_t)block;
    return code + 1;
}
#endif

static void *block_of(void *p)
{
    return !esp_dram_match_iram() && esp_ptr_in_diram_iram(p) ? (void *)((uint32_t *)p)[-1] : p;
}

static void *serve(size_t size, size_t align, uint32_t caps)
{
    if (from_interrupt("malloc", (void *)size)) return NULL;
    if (caps & HARDWARE) esp_heap_adjust_alignment_to_hw(&align, &size, &caps);
#if CONFIG_HEAP_HAS_EXEC_HEAP
    void *p = caps & MALLOC_CAP_EXEC ? exec_block(size, align, caps) : dheap_regions_alloc(size, align, caps);
#else
    void *p = dheap_regions_alloc(size, align, caps);
#endif
    HOOK_ALLOC(p, size, caps);
    return p;
}

static void *serve_again(void *ptr, size_t size, uint32_t caps)
{
    if (!ptr) return serve(size, 1, caps);
    if (!size) {
        heap_caps_free(ptr);
        return NULL;
    }
    if (from_interrupt("realloc", ptr)) return NULL;
    size_t align = 1;
    if (caps & HARDWARE) esp_heap_adjust_alignment_to_hw(&align, &size, &caps);
    dheap_error_t bad;
    void *p = dheap_regions_realloc(ptr, size, align, caps, &bad);
    if (bad) dheap_refused("realloc", ptr, bad);
    HOOK_ALLOC(p, size, caps);
    return p;
}

static void *zeroed(void *p, size_t size) { return p ? memset(p, 0, size) : NULL; }

/* --- malloc() and its family (esp_libc/src/heap.c) ------------------------- */

/* With PSRAM a plain malloc() up to this size is internal first, a larger one external first. */
#define INTERNAL_ONLY SIZE_MAX
static size_t s_internal_up_to = INTERNAL_ONLY;

void heap_caps_malloc_extmem_enable(size_t limit) { s_internal_up_to = limit; }

static uint32_t first_choice(size_t size)
{
    return size <= s_internal_up_to ? PLAIN : MALLOC_CAP_DEFAULT | MALLOC_CAP_SPIRAM;
}

void *heap_caps_aligned_alloc_default(size_t align, size_t size)
{
    void *p = serve(size, align, first_choice(size));
    return p || s_internal_up_to == INTERNAL_ONLY ? p : serve(size, align, MALLOC_CAP_DEFAULT);
}

void *heap_caps_malloc_default(size_t size) { return heap_caps_aligned_alloc_default(1, size); }

void *heap_caps_realloc_default(void *ptr, size_t size)
{
    void *p = serve_again(ptr, size, first_choice(size));
    return p || !size || s_internal_up_to == INTERNAL_ONLY ? p : serve_again(ptr, size, MALLOC_CAP_DEFAULT);
}

void heap_caps_free(void *ptr)
{
    if (!ptr || from_interrupt("free", ptr)) return;
    dheap_error_t bad = dheap_regions_free(block_of(ptr));
    if (bad) dheap_refused("free", ptr, bad);
    HOOK_FREE(ptr);
}

/* --- By capability --------------------------------------------------------- */

void *heap_caps_malloc(size_t size, uint32_t caps) { return serve(size, 1, caps); }

void *heap_caps_calloc(size_t n, size_t size, uint32_t caps)
{
    size_t bytes;
    return __builtin_mul_overflow(n, size, &bytes) ? NULL : zeroed(serve(bytes, 1, caps), bytes);
}

void *heap_caps_realloc(void *ptr, size_t size, uint32_t caps) { return serve_again(ptr, size, caps); }

void *heap_caps_aligned_alloc(size_t align, size_t size, uint32_t caps)
{
    return align && !(align & (align - 1u)) ? serve(size, align, caps) : NULL;
}

void *heap_caps_aligned_calloc(size_t align, size_t n, size_t size, uint32_t caps)
{
    size_t bytes;
    return __builtin_mul_overflow(n, size, &bytes) ? NULL : zeroed(heap_caps_aligned_alloc(align, bytes, caps), bytes);
}

void *heap_caps_malloc_prefer(size_t size, size_t num, ...)
{
    void *p = NULL;
    va_list caps;
    va_start(caps, num);
    while (num-- && size && !p) p = serve(size, 1, va_arg(caps, uint32_t));
    va_end(caps);
    return p;
}

void *heap_caps_calloc_prefer(size_t n, size_t size, size_t num, ...)
{
    size_t bytes;
    if (__builtin_mul_overflow(n, size, &bytes)) return NULL;
    void *p = NULL;
    va_list caps;
    va_start(caps, num);
    while (num-- && bytes && !p) p = serve(bytes, 1, va_arg(caps, uint32_t));
    va_end(caps);
    return zeroed(p, bytes);
}

size_t heap_caps_get_allocated_size(void *ptr) { return dheap_block_size(block_of(ptr)); }

/* --- How much there is ----------------------------------------------------- */

static dheap_info_t info(uint32_t caps)
{
    dheap_info_t i;
    dheap_regions_info(caps, &i);
    return i;
}

size_t heap_caps_get_free_size(uint32_t caps) { return info(caps).free; }
size_t heap_caps_get_minimum_free_size(uint32_t caps) { return info(caps).min_free; }
size_t heap_caps_get_largest_free_block(uint32_t caps) { return info(caps).largest; }

/* The number of blocks is not kept: no caller asks. */
void heap_caps_get_info(multi_heap_info_t *out, uint32_t caps)
{
    dheap_info_t i = info(caps);
    *out = (multi_heap_info_t){ .total_free_bytes = i.free, .total_allocated_bytes = i.total - i.free,
                                .largest_free_block = i.largest, .minimum_free_bytes = i.min_free };
}

/* --- More memory: the PSRAM and what its driver sets aside of the internal one ---- */

esp_err_t heap_caps_add_region_with_caps(const uint32_t caps[], intptr_t start, intptr_t end)
{
    if (!caps || !start || end <= start) return ESP_ERR_INVALID_ARG;
    dheap_piece_t piece = { (uintptr_t)start, (uintptr_t)end, (uintptr_t)end, { { caps[0], caps[1], caps[2] } } };
    return dheap_regions_add(&piece) ? ESP_OK : ESP_ERR_NO_MEM;
}
