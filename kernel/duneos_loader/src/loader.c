#include "duneos/loader.h"
#include "duneos/elf.h"
#include "duneos/elf_parse.h"
#include "duneos/exec_pool.h"
#include "duneos/exec_write.h"
#include "duneos/reloc_slot0.h"
#include "duneos/loader_limits.h"
#include "duneos/manifest_depth.h"
#include "load_imports.h"
#include "duneos/supervisor.h"
#include "duneos/sd_admin.h"
#include "duneos/api.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <errno.h>

#include "duneos/klog.h"
#include "duneos/shellpipe.h"
#include "cJSON.h"

#include <setjmp.h>
#include "duneos/osal.h"
#include "duneos/hal_time.h"
#include "duneos/hal_exec_ram.h"
#include "duneos/exec_psram.h"
#include "duneos/wifi.h"
#include "board_config.h"

#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
#include "loader_reloc_riscv.h"
#elif defined(CONFIG_DUNEOS_ARCH_ARM)
#include "loader_reloc_arm.h"
#endif

#if defined(CONFIG_DUNEOS_PSRAM_APP_EXEC) || defined(CONFIG_IDF_TARGET_ARCH_RISCV)
#include "esp_cache.h"
#endif


#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
#include "soc/soc.h"
/* Plain ESP32 soc.h omits this convenience define; compute it the same way. */
#ifndef SOC_I_D_OFFSET
#define SOC_I_D_OFFSET (SOC_DIRAM_IRAM_LOW - SOC_DIRAM_DRAM_LOW)
#endif
#endif

static const char *TAG = "duneos/loader";

/* -------------------------------------------------------------------------
 * Captured-app exit handshake (ADR 016).
 *
 * loader_run_captured() runs the app's app_main as a regular function call
 * in the caller's task. If the app calls duneos_exit(N) the supervisor's
 * default path deletes the calling task — which would kill the caller (the
 * shell). To unwind cleanly back to the loader, we install a setjmp
 * checkpoint before app_main() and duneos_exit() longjmps here instead of
 * deleting the task.
 *
 * The run itself (one at a time, its checkpoint, its exit code) is the
 * supervisor's record (EXIT-01): it must outlive a host task the supervisor
 * deletes mid-run, and the kernel never includes this file.
 * ---------------------------------------------------------------------- */
/* Serializes load/unload: both mutate the exec-pool bump allocator and the
 * exec-staging globals, and supervisor_launch() calls load() outside its own
 * lock, so two tasks could otherwise load concurrently and corrupt them. */
static osal_mutex_t        s_loader_lock   = NULL;
static void unload_locked(duneos_app_t *app);   /* caller holds s_loader_lock */

int duneos_loader_get_captured_exit_code(void)
{
    return duneos_supervisor_captured_exit_code();
}

/* Shells tell a busy loader from a nested call (ADR 016, EXIT-01), and both
 * from a thread, which may not hold the run (SUP-02). */
static esp_err_t __attribute__((noinline)) captured_acquire(const char *what)
{
    int rc = duneos_supervisor_captured_acquire();
    if (rc == 0) return ESP_OK;
    if (rc == -EBUSY) {
        klog_w(TAG, "%s: another task holds the captured run", what);
        return ESP_ERR_TIMEOUT;
    }
    if (rc == -EPERM) {
        klog_w(TAG, "%s: refusing a run from a task that is not an app slot", what);
        return ESP_ERR_NOT_ALLOWED;
    }
    klog_w(TAG, "%s: refusing nested run", what);
    return ESP_ERR_INVALID_STATE;
}

/* -------------------------------------------------------------------------
 * Internal app descriptor
 * ---------------------------------------------------------------------- */

/* Shared with the host harness — see <duneos/loader_limits.h>. */
#define MAX_SECTIONS DUNEOS_LOADER_MAX_SECTIONS

struct duneos_app {
    duneos_app_manifest_t manifest;

    /* Runtime base of each section, indexed by section header index; NULL for
     * sections not loaded (no SHF_ALLOC, size 0, …). Allocated to e_shnum at
     * load (section_count entries) and freed on unload — ~4 B/section instead
     * of a fixed 4 KiB per resident app (P2.1). */
    void **section_bases;
    int    section_count;

    /* Monolithic pool for all data sections (rodata + data + bss).
     * One contiguous allocation freed in a single osal_mem_free on unload. */
    uint8_t *data_pool;
    size_t   data_pool_size;

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    void  *exec_block;       /* IRAM alias — used as section_bases[i] */
    size_t exec_block_size;
    size_t exec_pool_off;    /* offset of the exec block in the exec pool */
#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
    void  *exec_psram;       /* data-bus view of the PSRAM block; exec_block is its IBUS alias */
    size_t exec_psram_bytes;
#endif
#endif

#ifdef CONFIG_DUNEOS_ARCH_ARM
    uint8_t *veneers;        /* in the data pool, one slot per undefined symbol */
    uint32_t veneer_count;
#endif

    size_t transient_peak;   /* MEM-01: bytes the load held at once, for `launch mem:` */
    bool   data_in_psram;

    /* POSIX-04: the app's own `environ` variable, which the kernel fills at
     * start with the environment its parent handed down. NULL when the app
     * defines none. */
    void  *environ_addr;

    void (*entry)(void);
};

/* -------------------------------------------------------------------------
 * Helpers
 * ---------------------------------------------------------------------- */

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA

/* On Xtensa, the same physical SRAM is dual-mapped: D-bus (DRAM, r/w) and
 * I-bus (IRAM, exec-only).  D-bus stores cannot target IRAM addresses.
 *
 * Writing the exec block depends on the SoC:
 *   ESP32-S3 / S2 : DIRAM is linearly mapped — alias = IRAM - SOC_I_D_OFFSET,
 *                   valid for the whole region; relocations are written in place
 *                   through it.
 *   ESP32 (LX6)   : the pool is the IRAM-only region (no DRAM alias, 32-bit
 *                   access at the IRAM address) plus a bounded D/IRAM overflow.
 *                   SOC_DIRAM_INVERTED: the D/IRAM views are in REVERSE word
 *                   order, so each word of the overflow is aliased individually,
 *                   per esp_ptr_diram_iram_to_dram() in ESP-IDF:
 *                     DRAM = SOC_DIRAM_DRAM_LOW + (SOC_DIRAM_IRAM_HIGH - IRAM) - 4
 *                   Every store is an aligned word (exec_write.h).
 *
 * Requires CONFIG_ESP_SYSTEM_MEMPROT=n (bspgen). */

#ifndef CONFIG_DUNEOS_EXEC_POOL_KB
#define CONFIG_DUNEOS_EXEC_POOL_KB 64
#endif

/* DRAM alias of one word-aligned DIRAM IRAM address — used only by the final
 * word stores of the exec block.  Mirrors ESP-IDF esp_ptr_diram_iram_to_dram. */
static inline void *iram_word_dram_alias(uintptr_t iram)
{
#ifdef CONFIG_IDF_TARGET_ESP32
    return (void *)(SOC_DIRAM_DRAM_LOW + (SOC_DIRAM_IRAM_HIGH - iram) - 4u);
#else
    return (void *)(iram - (uintptr_t)SOC_I_D_OFFSET);
#endif
}

#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
#define EXEC_PLACEMENT "psram"
static size_t s_psram_exec_live = 0;
#else
#define EXEC_PLACEMENT "iram"
static uint8_t *s_exec_pool      = NULL;
static size_t   s_exec_pool_size = 0;
static duneos_exec_pool_t s_exec_extents;
#endif

#if defined(CONFIG_IDF_TARGET_ESP32) && !defined(CONFIG_DUNEOS_PSRAM_APP_EXEC)
/* The plain ESP32's exec pool is IRAM-only memory first (NET-RAM-04): 32-bit
 * accesses at the IRAM address, no byte store, no staging copy. The overflow
 * ranges are D/IRAM, written through the per-word DRAM alias. */
#define EXEC_WORD_ONLY 1

#define EXEC_GUARD_BYTES    512u
#ifndef CONFIG_SPIRAM
#define EXEC_OVERFLOW_MAX   12544u
#else
/* This chip cannot run code from PSRAM, but the apps' data went there and left the room here. */
#define EXEC_OVERFLOW_MAX   65536u
#endif
#define EXEC_READ_CHUNK     256u

static bool   s_exec_pool_dram = false;   /* the pool is 8-bit D/IRAM, not IRAM-only */
/* What the 8-bit heap may hold for exec in all, a DRAM pool of the fallback included. */
static size_t s_exec_overflow_bound = EXEC_OVERFLOW_MAX;
#endif

#if defined(CONFIG_IDF_TARGET_ESP32S3)
#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
#define EXEC_OVERFLOW_OFF 1
#endif
#ifdef CONFIG_DUNEOS_TARGET_QEMU
#define EXEC_OVERFLOW_OFF 1
#endif
#endif

#if defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(EXEC_OVERFLOW_OFF)
#ifndef CONFIG_DUNEOS_EXEC_OVERFLOW_KB
#define CONFIG_DUNEOS_EXEC_OVERFLOW_KB 32
#endif
#if CONFIG_DUNEOS_EXEC_OVERFLOW_KB > 0
/* The ESP32-S3 without PSRAM: the fixed pool stays the first range. A load that no extent of it
 * serves takes one range of the 8-bit heap sized to that app (every address of that heap is
 * D/IRAM with the same linear alias as the pool), and gives it back with its last block. */
#define EXEC_OVERFLOW_LINEAR 1
static size_t s_exec_overflow_bound = (size_t)CONFIG_DUNEOS_EXEC_OVERFLOW_KB * 1024u;

/* What the internal heap must keep once the overflow is taken: the WiFi bring-up watermark
 * the driver already enforces (drv_wifi.c), nothing of its own. */
#ifdef DUNEOS_WIFI_MIN_FREE_INTERNAL
#define EXEC_OVERFLOW_HEAP_FLOOR ((size_t)DUNEOS_WIFI_MIN_FREE_INTERNAL)
#else
#define EXEC_OVERFLOW_HEAP_FLOOR ((size_t)56320u)
#endif
/* With the radio running its start reserve is spent and the heap serves its buffers as traffic
 * flows: what stays free covers the dynamic RX/TX buffers plus one TCP connection
 * (project/net-ram-ledger.md). With it down the start's own watermark stays. A start that begins
 * after this read meets its own pre-flight (-ENOMEM, nothing taken); one that began before it has
 * not yet set the flag, so the larger floor applies, and the block is checked again once taken. */
#ifndef CONFIG_DUNEOS_EXEC_OVERFLOW_FLOOR_NET
#define CONFIG_DUNEOS_EXEC_OVERFLOW_FLOOR_NET 32768
#endif
#endif
#endif

#if defined(EXEC_WORD_ONLY) || defined(EXEC_OVERFLOW_LINEAR)
#define EXEC_OVERFLOW 1
#endif

#ifdef EXEC_OVERFLOW_LINEAR
static size_t exec_overflow_floor(void)
{
#ifdef CONFIG_DUNEOS_DRV_WIFI
    if (duneos_wifi_radio_up()) return (size_t)CONFIG_DUNEOS_EXEC_OVERFLOW_FLOOR_NET;
#endif
    return (size_t)EXEC_OVERFLOW_HEAP_FLOOR;
}
#endif

/* Where a load-time write to the exec block lands: the block's linear DRAM alias
 * on S2/S3, the PSRAM data-bus view with PSRAM exec, NULL on the plain ESP32 (its
 * exec writes are word stores, exec_write.h). */
static uint8_t  *s_build_scratch   = NULL;
static uintptr_t s_build_exec_base = 0;   /* IRAM base of the app's exec block */
static size_t    s_build_exec_size = 0;

/* Writable address for a load-time store.  Exec-pool addresses are redirected to
 * their writable alias; everything else (data pool) is written directly. */
static inline void *to_write_ptr(const void *addr)
{
    uintptr_t a = (uintptr_t)addr;
    if (s_build_scratch && a >= s_build_exec_base &&
            a < s_build_exec_base + s_build_exec_size)
        return s_build_scratch + (a - s_build_exec_base);
    return (void *)addr;
}

#ifdef EXEC_WORD_ONLY
static inline volatile uint32_t *exec_word_ptr(uintptr_t word)
{
    if (word >= SOC_DIRAM_IRAM_LOW && word < SOC_DIRAM_IRAM_HIGH)
        return (volatile uint32_t *)iram_word_dram_alias(word);
    return (volatile uint32_t *)word;
}

static uint32_t exec_hw_load32(void *ctx, uintptr_t word)
{
    (void)ctx;
    return *exec_word_ptr(word);
}

static void exec_hw_store32(void *ctx, uintptr_t word, uint32_t value)
{
    (void)ctx;
    *exec_word_ptr(word) = value;
}

static const duneos_exec_mem_t s_exec_mem = { exec_hw_load32, exec_hw_store32, NULL };

static inline bool exec_addr(uintptr_t a)
{
    return s_build_exec_size && a >= s_build_exec_base &&
           a < s_build_exec_base + s_build_exec_size;
}
#endif

#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
/* Relocations are written through the heap's data-bus pointer, in place; the
 * app runs from the same pages through the instruction-bus alias. */
static esp_err_t exec_psram_place(duneos_app_t *app, size_t exec_total)
{
    size_t   bytes;
    uint32_t ibus;
    if (exec_psram_round_size(exec_total, &bytes) != 0) return ESP_ERR_INVALID_ARG;

    void *dbus = osal_mem_aligned_alloc(EXEC_PSRAM_LINE, bytes, OSAL_MEM_EXTERNAL);
    if (!dbus) {
        klog_e(TAG, "alloc failed: exec psram (%zu B)", bytes);
        return ESP_ERR_NO_MEM;
    }
    if (exec_psram_ibus_addr((uint32_t)(uintptr_t)dbus, bytes, &ibus) != 0) {
        klog_e(TAG, "exec psram block %p is outside the data-bus window", dbus);
        osal_mem_free(dbus);
        return ESP_ERR_NOT_SUPPORTED;
    }
    memset(dbus, 0, bytes);

    app->exec_psram       = dbus;
    app->exec_psram_bytes = bytes;
    app->exec_block       = (void *)(uintptr_t)ibus;
    app->exec_block_size  = exec_total;
    s_psram_exec_live    += bytes;

    s_build_exec_base     = ibus;
    s_build_exec_size     = exec_total;
    s_build_scratch       = (uint8_t *)dbus;
    return ESP_OK;
}

static int exec_psram_publish(duneos_app_t *app)
{
    if (!app->exec_psram) return 0;
    esp_err_t e = esp_cache_msync(app->exec_psram, app->exec_psram_bytes,
                                  ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                                  ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    if (e != ESP_OK) {
        klog_e(TAG, "dcache writeback failed (%d)", (int)e);
        return -EIO;
    }
    e = esp_cache_msync(app->exec_block, app->exec_psram_bytes,
                        ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                        ESP_CACHE_MSYNC_FLAG_TYPE_INST);
    if (e != ESP_OK) {
        klog_e(TAG, "icache invalidate failed (%d)", (int)e);
        return -EIO;
    }
    return 0;
}
#endif

#else /* RISC-V or other: no IRAM/DRAM split, all memory is writable */

/* Code shares the data pool, so there is no exec pool to size or to report. */
#define EXEC_PLACEMENT "data-pool"

static inline void *to_write_ptr(const void *addr) { return (void *)addr; }

#if defined(CONFIG_IDF_TARGET_ARCH_RISCV) && defined(CONFIG_SPIRAM)
/* The data pool is written through the L1 data cache and fetched through the
 * instruction cache, so on a cached chip its code must be written back and the
 * stale instruction lines dropped (load_commit_exec). The drop discards whole
 * cache lines, dirty ones included: the block therefore starts on a line and
 * ends on one, so the lines it invalidates belong to no other allocation. */
static size_t pool_cache_line(bool external)
{
    size_t line = 0;
#ifdef CONFIG_CACHE_L1_CACHE_LINE_SIZE
    line = CONFIG_CACHE_L1_CACHE_LINE_SIZE;
#endif
#ifdef CONFIG_CACHE_L2_CACHE_LINE_SIZE
    /* PSRAM is cached by L2 as well as L1: the stricter of the two lines governs. */
    if (external && CONFIG_CACHE_L2_CACHE_LINE_SIZE > line) line = CONFIG_CACHE_L2_CACHE_LINE_SIZE;
#endif
    return line;
}

static size_t pool_cache_span(size_t bytes, size_t line)
{
    return line ? (bytes + line - 1u) / line * line : bytes;
}

static void *pool_alloc_cache_aligned(size_t bytes, bool external)
{
    size_t line = pool_cache_line(external);
    if (line < RISCV_POOL_ALIGN) line = RISCV_POOL_ALIGN;
    return osal_mem_aligned_alloc(line, pool_cache_span(bytes, line),
                                  external ? OSAL_MEM_EXTERNAL : OSAL_MEM_INTERNAL);
}
#endif

#endif /* CONFIG_IDF_TARGET_ARCH_XTENSA */

/* What a section needs in the data pool, and how the ISA's compiler writes relocations. */
#ifdef CONFIG_DUNEOS_ARCH_ARM
#define POOL_ALIGN          ARM_POOL_ALIGN
#define POOL_PLACE          arm_place_offset
#define RELOC_SECTION_TYPE  SHT_REL
#define RELOC_ADDEND(rel)   0u          /* it is in the place: arm_reloc_apply adds it */
typedef elf32_rel_t reloc_entry_t;
#else
#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
#define POOL_ALIGN          RISCV_POOL_ALIGN
#define POOL_PLACE          riscv_place_offset
#endif
#define RELOC_SECTION_TYPE  SHT_RELA
#define RELOC_ADDEND(rel)   ((uint32_t)(rel)->r_addend)
typedef elf32_rela_t reloc_entry_t;
#endif

/* duneos_elf_io_t backend: the loader reads app images from a stdio stream.
 * The pure parser never sees the FILE * — it only calls through this. */
static int file_read_at(void *ctx, long offset, void *buf, size_t len)
{
    FILE *f = (FILE *)ctx;
    if (fseek(f, offset, SEEK_SET) != 0) return -EIO;
    if (fread(buf, 1, len, f) != len)    return -EIO;
    return 0;
}

/* Image size for duneos_elf_io_t, taken from the stream itself rather than
 * from a stat(): the parser bounds every section extent against it, so it must
 * describe exactly the bytes file_read_at() can serve. 0 on failure, which
 * makes the parser reject the image rather than trust an unknown extent. */
static size_t file_size_of(FILE *f)
{
    if (fseek(f, 0, SEEK_END) != 0) return 0;
    long end = ftell(f);
    if (end < 0) return 0;
    return (size_t)end;
}

/* -------------------------------------------------------------------------
 * ELF validation diagnostics
 *
 * duneos_elf_parse is silent by design (it must stay host-compilable, with no
 * klog). It reports which check failed; the messages naming the offending
 * field and its value are emitted here.
 * ---------------------------------------------------------------------- */

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
#define LOADER_EXPECT_MACHINE DUNEOS_LOADER_MACHINE_XTENSA
#elif defined(CONFIG_IDF_TARGET_ARCH_RISCV)
#define LOADER_EXPECT_MACHINE DUNEOS_LOADER_MACHINE_RISCV
#elif defined(CONFIG_DUNEOS_ARCH_ARM)
#define LOADER_EXPECT_MACHINE DUNEOS_LOADER_MACHINE_ARM
#else
#define LOADER_EXPECT_MACHINE 0
#endif

static void elf_log_reject(const duneos_elf_image_t *img, duneos_elf_reject_t why)
{
    const elf32_hdr_t *hdr = &img->hdr;

    switch (why) {
    case DUNEOS_ELF_REJ_MAGIC:
        klog_e(TAG, "not an ELF file — ident: %02x %02x %02x %02x",
                 hdr->e_ident[0], hdr->e_ident[1],
                 hdr->e_ident[2], hdr->e_ident[3]);
        break;
    case DUNEOS_ELF_REJ_CLASS:
        klog_e(TAG, "not a 32-bit ELF (EI_CLASS=0x%02x)", hdr->e_ident[EI_CLASS]);
        break;
    case DUNEOS_ELF_REJ_DATA:
        klog_e(TAG, "not little-endian ELF (EI_DATA=0x%02x, expected 0x01)",
                 hdr->e_ident[EI_DATA]);
        break;
    case DUNEOS_ELF_REJ_TYPE:
        klog_e(TAG, "e_type=%u — only ET_REL (1) supported", hdr->e_type);
        break;
    case DUNEOS_ELF_REJ_MACHINE:
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
        klog_e(TAG, "e_machine=%u — expected EM_XTENSA (94)", hdr->e_machine);
#elif defined(CONFIG_IDF_TARGET_ARCH_RISCV)
        klog_e(TAG, "e_machine=%u — expected EM_RISCV (243)", hdr->e_machine);
#elif defined(CONFIG_DUNEOS_ARCH_ARM)
        klog_e(TAG, "e_machine=%u — expected EM_ARM (40)", hdr->e_machine);
#endif
        break;
    case DUNEOS_ELF_REJ_NO_SECTIONS:
        klog_e(TAG, "no section headers");
        break;
    case DUNEOS_ELF_REJ_SHENTSIZE:
        klog_e(TAG, "e_shentsize=%u — expected %u",
               hdr->e_shentsize, (unsigned)sizeof(elf32_shdr_t));
        break;
    case DUNEOS_ELF_REJ_SHSTRNDX:
        klog_e(TAG, "e_shstrndx=%u out of range (e_shnum=%u)",
               hdr->e_shstrndx, hdr->e_shnum);
        break;
    case DUNEOS_ELF_REJ_SH_LINK:
        klog_e(TAG, "section %lu: sh_link=%lu out of range (e_shnum=%lu)",
               (unsigned long)img->reject_index,
               (unsigned long)img->reject_value,
               (unsigned long)img->reject_bound);
        break;
    case DUNEOS_ELF_REJ_SH_NAME:
        klog_e(TAG, "section %lu: sh_name=%lu past the section name table "
                    "(%lu B)",
               (unsigned long)img->reject_index,
               (unsigned long)img->reject_value,
               (unsigned long)img->reject_bound);
        break;
    case DUNEOS_ELF_REJ_SH_OFFSET:
        klog_e(TAG, "section %lu: sh_offset=%lu past the end of the file "
                    "(%lu B)",
               (unsigned long)img->reject_index,
               (unsigned long)img->reject_value,
               (unsigned long)img->reject_bound);
        break;
    case DUNEOS_ELF_REJ_SH_SIZE:
        klog_e(TAG, "section %lu: sh_size=%lu exceeds the %lu B left in the "
                    "file at its sh_offset",
               (unsigned long)img->reject_index,
               (unsigned long)img->reject_value,
               (unsigned long)img->reject_bound);
        break;
    case DUNEOS_ELF_REJ_SH_LINK_TYPE:
        klog_e(TAG, "section %lu: sh_link names a section of type %lu, "
                    "expected type %lu",
               (unsigned long)img->reject_index,
               (unsigned long)img->reject_value,
               (unsigned long)img->reject_bound);
        break;
    case DUNEOS_ELF_REJ_SYMTAB_ENTSIZE:
        klog_e(TAG, "section %lu: symtab sh_entsize=%lu, expected %lu",
               (unsigned long)img->reject_index,
               (unsigned long)img->reject_value,
               (unsigned long)img->reject_bound);
        break;
    case DUNEOS_ELF_REJ_SYMTAB_SIZE:
        klog_e(TAG, "section %lu: symtab sh_size=%lu is not a non-zero "
                    "multiple of %lu",
               (unsigned long)img->reject_index,
               (unsigned long)img->reject_value,
               (unsigned long)img->reject_bound);
        break;
    default:
        break;
    }
}

/* Map the -errno of the parser and of duneos_loader_load's steps onto the
 * esp_err_t values duneos_loader_load has always returned for each rejection
 * path. The mapping is injective over the values those callers produce, so a
 * step reporting -errno (ADR 001) still yields the historical esp_err_t. */
static esp_err_t rc_to_esp(int rc)
{
    switch (rc) {
    case 0:        return ESP_OK;
    case -ENOTSUP: return ESP_ERR_NOT_SUPPORTED;
    case -ENOMEM:  return ESP_ERR_NO_MEM;
    case -ENOENT:  return ESP_ERR_NOT_FOUND;
    default:       return ESP_ERR_INVALID_ARG;   /* -EINVAL and -EIO alike */
    }
}

/* Inverse of rc_to_esp for the load steps that still report esp_err_t
 * internally (extract_manifest / load_sections / apply_relocations). Maps
 * them onto the -errno convention duneos_loader_load returns (ADR 001). */
static int esp_to_errno(esp_err_t e)
{
    switch (e) {
    case ESP_OK:                return 0;
    case ESP_ERR_NO_MEM:        return -ENOMEM;
    case ESP_ERR_NOT_FOUND:     return -ENOENT;
    case ESP_ERR_NOT_SUPPORTED: return -ENOTSUP;
    default:                    return -EINVAL;   /* INVALID_ARG/SIZE/STATE */
    }
}

/* -------------------------------------------------------------------------
 * Section loading
 * ---------------------------------------------------------------------- */

/*
 * Per-section ceiling, applied BEFORE the 4-byte round-up in the passes below.
 *
 * WHY it cannot be left to the pool checks: `(sh->sh_size + 3u) & ~3u` is
 * size_t arithmetic and size_t is 32 bits on this target, so a sh_size within
 * 3 of UINT32_MAX rounds up to 0. The section then contributes nothing to
 * exec_total / data_total, is placed in a zero-sized slot, and pass 2 still
 * memsets (SHT_NOBITS) or reads sh_size bytes into it — heap corruption, not a
 * failed allocation.
 *
 * The image-extent bound (SPEC-leg-34) does not cover this: an SHT_NOBITS
 * sh_size is a memory size the file size cannot bound, by design. The bound
 * here is therefore against the memory that would have to hold the section: a
 * ceiling far above any allocation this board can satisfy, so it never rejects
 * a section that would otherwise have loaded; it only removes the wrap.
 *
 * WHY the same ceiling applies to .text and not the exec pool size: sizing the
 * .text ceiling from s_exec_pool_size makes this check, not the pool check
 * below, the one that reports an oversized .text — with the wrong code
 * (INVALID_ARG for what is a memory shortage) and, when the exec pool failed to
 * allocate at boot, with the actively misleading "over the 0 B ceiling" on
 * every app. The pool check at the allocation site already arbitrates .text
 * against the pool and says "exec pool full"; this ceiling only has to be low
 * enough to make the round-up below safe.
 */
#ifdef CONFIG_SPIRAM
#define LOADER_MAX_SECTION_BYTES (4u * 1024u * 1024u)
#else
#define LOADER_MAX_SECTION_BYTES (1u * 1024u * 1024u)
#endif

#if defined(CONFIG_IDF_TARGET_ARCH_XTENSA) && !defined(CONFIG_DUNEOS_PSRAM_APP_EXEC)
static uint8_t *exec_pool_addr(size_t off)
{
#ifdef EXEC_OVERFLOW
    size_t i;
    if (duneos_exec_pool_overflow_of(&s_exec_extents, off, &i))
        return (uint8_t *)s_exec_extents.over[i].mem + (off - s_exec_extents.over[i].base);
#endif
    return s_exec_pool + off;
}

#ifdef EXEC_OVERFLOW
/* Opens an overflow range sized to the load that needs it: the 8-bit heap holds nothing for
 * exec until an app that cannot sit in the IRAM-only part lives, and what it holds across all
 * the ranges never passes the bound. */
static int __attribute__((noinline)) exec_overflow_open(size_t len)
{
    size_t need = duneos_exec_pool_overflow_need(&s_exec_extents, len, s_exec_overflow_bound);
    if (need == 0) return -E2BIG;

#ifdef EXEC_OVERFLOW_LINEAR
    size_t floor = exec_overflow_floor();
    osal_mem_info_t heap;
    osal_mem_info(OSAL_MEM_INTERNAL, &heap);
    if (duneos_exec_overflow_admit(heap.total_free, need, floor) != 0) {
        klog_e(TAG, "exec overflow refused: %zu B would leave %zu B of internal RAM, under the %zu B "
                    "the %s needs", need, heap.total_free > need ? heap.total_free - need : 0u, floor,
               floor == (size_t)CONFIG_DUNEOS_EXEC_OVERFLOW_FLOOR_NET ? "running radio" : "WiFi start");
        return -ENOMEM;
    }
#endif
    void *blk = osal_mem_aligned_alloc(16, need, OSAL_MEM_EXEC);
    if (!blk) {
        osal_mem_info_t mi;
        osal_mem_info(OSAL_MEM_EXEC, &mi);
        klog_e(TAG, "alloc failed: exec overflow %zu B (D/IRAM heap: largest %zu B, free %zu B)",
               need, mi.largest_free, mi.total_free);
        return -ENOMEM;
    }

#ifdef EXEC_OVERFLOW_LINEAR
    if (duneos_exec_overflow_block_ok((uintptr_t)blk, need, SOC_DIRAM_IRAM_LOW, SOC_DIRAM_IRAM_HIGH) != 0) {
        klog_e(TAG, "exec overflow refused: block at %p is outside the D/IRAM window", blk);
        osal_mem_free(blk);
        return -ENOMEM;
    }
    osal_mem_info(OSAL_MEM_INTERNAL, &heap);
    if (heap.total_free < floor) {
        klog_e(TAG, "exec overflow refused: a start took the memory meanwhile (%zu B left, %zu B kept)",
               heap.total_free, floor);
        osal_mem_free(blk);
        return -ENOMEM;
    }
#endif
    size_t base;
    if (duneos_exec_pool_add_range(&s_exec_extents, need, blk, &base) != 0) {
        osal_mem_free(blk);
        return -EBUSY;
    }
    return 0;
}

static void exec_overflow_release(void)
{
    void *mem;
    while (duneos_exec_pool_drop_free_range(&s_exec_extents, &mem) == 0) {
        osal_mem_free(mem);
        klog_d(TAG, "exec overflow released");
    }
}

#endif

#ifdef EXEC_OVERFLOW_LINEAR
static int exec_overflow_open_cb(void *ctx, size_t need)
{
    (void)ctx;
    return exec_overflow_open(need);
}

static void exec_overflow_release_cb(void *ctx)
{
    (void)ctx;
    exec_overflow_release();
}
#endif

static int exec_pool_take(const char *who, size_t len, size_t *off)
{
#ifdef EXEC_OVERFLOW_LINEAR
    static const duneos_exec_overflow_ops_t ops = {
        .open = exec_overflow_open_cb, .release = exec_overflow_release_cb, .ctx = NULL };
    int rc = duneos_exec_pool_take_lending(&s_exec_extents, len, s_exec_overflow_bound, &ops, off);
    if (rc == 0 && duneos_exec_pool_in_range2(&s_exec_extents, *off))
        klog_w(TAG, "exec overflow: '%s' takes %zu B of the internal heap (%zu B held)",
               who, len, s_exec_extents.size2);
    return rc;
#elif defined(EXEC_WORD_ONLY)
    size_t keep = (size_t)CONFIG_DUNEOS_EXEC_KEEP_BYTES;
    int rc = duneos_exec_pool_place(&s_exec_extents, len, s_exec_overflow_bound, keep, off);
    int opened = 0;
    if (rc == -EAGAIN) {
        opened = exec_overflow_open(len) == 0;
        rc = duneos_exec_pool_place(&s_exec_extents, len, s_exec_overflow_bound, opened ? keep : 0, off);
        if (rc == -EAGAIN) rc = -ENOMEM;
        if (rc != 0 && opened) exec_overflow_release();
    }
    if (rc == 0 && duneos_exec_pool_in_range2(&s_exec_extents, *off))
        klog_w(TAG, "exec overflow: '%s' takes %zu B of the 8-bit heap (%zu B held)",
               who, len, s_exec_extents.size2);
    return rc;
#else
    (void)who;
    return duneos_exec_pool_alloc_zoned(&s_exec_extents, len, off);
#endif
}
#endif

#ifdef EXEC_WORD_ONLY
static int __attribute__((noinline)) exec_load_section(const duneos_elf_io_t *io,
                                                       const elf32_shdr_t *sh, void *mem)
{
    if (sh->sh_type == SHT_NOBITS) {
        duneos_exec_mem_fill(&s_exec_mem, (uintptr_t)mem, 0, sh->sh_size);
        return 0;
    }
    uint8_t *chunk = malloc(EXEC_READ_CHUNK);
    if (!chunk) {
        klog_e(TAG, "alloc failed: exec read chunk %u B (heap: largest %zu B, free %zu B)",
               (unsigned)EXEC_READ_CHUNK,
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        return -ENOMEM;
    }
    int rc = 0;
    for (size_t done = 0; done < sh->sh_size; ) {
        size_t n = sh->sh_size - done;
        if (n > EXEC_READ_CHUNK) n = EXEC_READ_CHUNK;
        if (io->read(io->ctx, (long)(sh->sh_offset + done), chunk, n) != 0) { rc = -EIO; break; }
        duneos_exec_mem_write(&s_exec_mem, (uintptr_t)mem + done, chunk, n);
        done += n;
    }
    free(chunk);
    return rc;
}
#endif

static esp_err_t load_sections(const duneos_elf_io_t    *io,
                                const duneos_elf_image_t *img,
                                duneos_app_t             *app)
{
    const elf32_hdr_t  *hdr   = &img->hdr;
    const elf32_shdr_t *shdrs = img->shdrs;

    app->section_count = hdr->e_shnum;

    /* --- Pass 1: measure total section sizes ---
     * On Xtensa: exec_total covers .text/.literal; data_total covers the rest.
     * On RISC-V: no IRAM/DRAM split — all sections go into data_total. */
    size_t data_total = 0;
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    size_t exec_total = 0;
#endif
    for (int i = 0; i < hdr->e_shnum; i++) {
        const elf32_shdr_t *sh   = &shdrs[i];
        const char         *name = duneos_elf_section_name(img, sh);
        if (sh->sh_size == 0) continue;
        sec_kind_t kind = duneos_elf_classify_section(name, sh->sh_flags);
        if (kind == SEC_IGNORE) continue;

        if (sh->sh_size > LOADER_MAX_SECTION_BYTES) {
            klog_e(TAG, "section '%s': sh_size=%lu B over the %u B ceiling",
                   name, (unsigned long)sh->sh_size,
                   (unsigned)LOADER_MAX_SECTION_BYTES);
            return ESP_ERR_INVALID_ARG;
        }

        /* Per-section rounding is safe now; the SUM is not. MAX_SECTIONS
         * sections at the ceiling reach exactly 2^32 on a PSRAM board, which
         * wraps a 32-bit size_t to 0: no pool would be allocated and pass 2
         * would write through a NULL data_pool. Any other over-large total
         * fails cleanly at the malloc; this one has to be caught here. */
        size_t rounded = (sh->sh_size + 3u) & ~3u;

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
        if (kind == SEC_TEXT) {
            if (exec_total > SIZE_MAX - rounded) {
                klog_e(TAG, "section '%s': exec total overflows size_t", name);
                return ESP_ERR_INVALID_ARG;
            }
            exec_total += rounded;
            continue;
        }
#endif
#ifdef POOL_PLACE
        size_t pad = POOL_PLACE(data_total, sh->sh_addralign) - data_total;
#else
        size_t pad = 0;
#endif
        if (data_total > SIZE_MAX - rounded - pad) {
            klog_e(TAG, "section '%s': data total overflows size_t", name);
            return ESP_ERR_INVALID_ARG;
        }
        data_total += pad + rounded;
    }
#ifdef CONFIG_DUNEOS_ARCH_ARM
    /* At most one veneer per undefined symbol; a symbol table is under LOADER_MAX_SECTION_BYTES. */
    const size_t veneers_at = data_total;
    if (data_total > SIZE_MAX - app->veneer_count * ARM_VENEER_BYTES) return ESP_ERR_INVALID_ARG;
    data_total += app->veneer_count * ARM_VENEER_BYTES;
#endif

    /* --- Allocate exec block from static DRAM pool (Xtensa IRAM alias) --- */
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
    if (exec_total > 0) {
        esp_err_t pe = exec_psram_place(app, exec_total);
        if (pe != ESP_OK) return pe;
        klog_d(TAG, "exec block: %zu B IBUS=%p write=%p live=%zu",
               exec_total, app->exec_block, app->exec_psram, s_psram_exec_live);
    }
#else
    if (exec_total > 0) {
        size_t exec_off;
#ifdef EXEC_WORD_ONLY
        /* No pool (an IRAM-only region too small) still leaves the overflow. */
        const bool no_pool = false;
#else
        const bool no_pool = !s_exec_pool;
#endif
        if (no_pool || exec_pool_take(app->manifest.name, exec_total, &exec_off) != 0) {
            klog_e(TAG, "alloc failed: exec pool %zu B (largest free extent %zu B, free %zu B)",
                   exec_total, duneos_exec_pool_largest(&s_exec_extents),
                   duneos_exec_pool_free_bytes(&s_exec_extents));
            return ESP_ERR_NO_MEM;
        }
        app->exec_pool_off   = exec_off;
        void *iram           = exec_pool_addr(exec_off);  /* already IRAM — executable */
        app->exec_block      = iram;
        app->exec_block_size = exec_total;

        s_build_exec_base = (uintptr_t)iram;
        s_build_exec_size = exec_total;
#if defined(CONFIG_DUNEOS_TARGET_QEMU)
        /* Emulator-only write path (SPEC-leg-29, option 1). qemu-xtensa's
         * esp32s3 machine maps the IRAM and DRAM windows as two separate
         * memories instead of two views of one SRAM: a store through the DRAM
         * alias never becomes visible at the IRAM address, so the loaded app
         * would execute zeroes. On an emulator IRAM accepts byte stores, so
         * relocations are written straight at the exec address.
         *
         * TRADE-OFF, deliberate and bounded: this is a second write path that
         * only ever compiles into a board that never runs on silicon. The
         * QEMU bench therefore cannot catch a break in the hardware alias
         * arithmetic (iram_word_dram_alias) — a periodic
         * hardware run stays the only proof of that path. Everything else the
         * loader does (parse, relocate, resolve, scan, launch) is identical in
         * both builds. Never enable this symbol on a real board: IRAM is
         * 32-bit-access-only on ESP32-S3 and the unaligned byte stores below
         * would raise LoadStoreError. */
        s_build_scratch       = (uint8_t *)iram;
#elif defined(EXEC_WORD_ONLY)
        s_build_scratch       = NULL;
#else
        /* ESP32-S2/S3: the exec block's DRAM alias is linear (fixed offset, no
         * word inversion), so relocations write straight through it — in place,
         * no scratch malloc, no install copy. Load is then bounded by the exec
         * pool, not by a contiguous DRAM block the size of the app's code. */
        s_build_scratch       = (uint8_t *)iram_word_dram_alias((uintptr_t)iram);
#endif
        klog_d(TAG, "exec block: %zu B IRAM=%p write=%p pool=%zu/%zu",
               exec_total, iram, (void *)s_build_scratch,
               duneos_exec_pool_used(&s_exec_extents),
               duneos_exec_pool_range_size(&s_exec_extents, 1) +
               duneos_exec_pool_range_size(&s_exec_extents, 2));
    }
#endif /* CONFIG_DUNEOS_PSRAM_APP_EXEC */
#endif

    /* --- Allocate monolithic data pool (one malloc for all data sections) --- */
    if (data_total > 0) {
#ifdef CONFIG_SPIRAM
#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
        app->data_pool = pool_alloc_cache_aligned(data_total, true);
        app->data_in_psram = app->data_pool != NULL;
        if (!app->data_pool)
            app->data_pool = pool_alloc_cache_aligned(data_total, false);
#else
        app->data_pool = osal_mem_alloc(data_total, OSAL_MEM_EXTERNAL);
        app->data_in_psram = app->data_pool != NULL;
        if (!app->data_pool)
            app->data_pool = osal_mem_alloc(data_total, OSAL_MEM_INTERNAL);
#endif
#else
        /* No-PSRAM: serve the data pool from the supervisor's app arena, the
         * contiguous DRAM block reserved at boot and isolated from WiFi/system
         * heap fragmentation (ADR 008/025). Falls back to the general heap
         * inside arena_alloc when the arena is absent/exhausted. */
#ifdef POOL_ALIGN
        app->data_pool = duneos_supervisor_arena_aligned_alloc(POOL_ALIGN, data_total);
#else
        app->data_pool = duneos_supervisor_arena_alloc(data_total);
#endif
#endif
        if (!app->data_pool) {
#ifdef CONFIG_SPIRAM
            klog_e(TAG, "alloc failed: data pool %zu B (psram: largest %zu B, free %zu B; "
                        "heap: largest %zu B, free %zu B)",
                   data_total, duneos_supervisor_mem_largest(DUNEOS_MEMSRC_PSRAM),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_PSRAM),
                   duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
#else
            klog_e(TAG, "alloc failed: data pool %zu B (arena: largest %zu B, free %zu B; "
                        "heap: largest %zu B, free %zu B)",
                   data_total, duneos_supervisor_mem_largest(DUNEOS_MEMSRC_ARENA),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_ARENA),
                   duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
#endif
            return ESP_ERR_NO_MEM;
        }
        app->data_pool_size = data_total;
#ifdef CONFIG_DUNEOS_ARCH_ARM
        app->veneers = app->data_pool + veneers_at;
#endif
        klog_d(TAG, "data pool: %zu B @ %p", data_total, app->data_pool);
    }

    /* --- Pass 2: place each section into exec block or data pool --- */
    size_t data_offset = 0;
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    size_t exec_offset = 0;
#endif

    for (int i = 0; i < hdr->e_shnum; i++) {
        const elf32_shdr_t *sh   = &shdrs[i];
        const char         *name = duneos_elf_section_name(img, sh);
        app->section_bases[i]    = NULL;

        if (sh->sh_size == 0) continue;

        sec_kind_t kind = duneos_elf_classify_section(name, sh->sh_flags);
        if (kind == SEC_IGNORE) continue;

        void *mem;

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
        if (kind == SEC_TEXT) {
            mem = (uint8_t *)app->exec_block + exec_offset;
            exec_offset += (sh->sh_size + 3u) & ~3u;
        } else
#endif
        {
            /* Place in data pool at current offset */
#ifdef POOL_PLACE
            data_offset = POOL_PLACE(data_offset, sh->sh_addralign);
#endif
            mem = app->data_pool + data_offset;
            data_offset += (sh->sh_size + 3u) & ~3u;
        }

        app->section_bases[i] = mem;

#ifdef EXEC_WORD_ONLY
        if (kind == SEC_TEXT) {
            int xrc = exec_load_section(io, sh, mem);
            if (xrc != 0) {
                klog_e(TAG, "read failed: '%s'", name);
                return xrc == -ENOMEM ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG;
            }
        } else
#endif
        if (sh->sh_type == SHT_NOBITS) {
            /* .bss: zero-initialise via write pointer (D-bus safe on Xtensa) */
            memset(to_write_ptr(mem), 0, sh->sh_size);
        } else {
            /* Read via write pointer: on Xtensa, fread cannot target IRAM
             * addresses (D-bus restriction); to_write_ptr() converts exec
             * pool IRAM addresses to their DRAM alias. */
            if (io->read(io->ctx, (long)sh->sh_offset,
                         to_write_ptr(mem), sh->sh_size) != 0) {
                klog_e(TAG, "read failed: '%s'", name);
                return ESP_ERR_INVALID_ARG;
            }
        }

        klog_d(TAG, "  loaded %-28s %4lu B @ %p [%s]",
                 name, (unsigned long)sh->sh_size, mem,
                 kind == SEC_TEXT ? "IRAM" : "pool");
    }
    return ESP_OK;
}

/* -------------------------------------------------------------------------
 * Symbol resolution
 * ---------------------------------------------------------------------- */

static void *resolve_symbol(const char *name,
                              const duneos_app_manifest_t *manifest)
{
    const duneos_symbol_t *t = duneos_symbol_table_get();
    for (; t->name; t++) {
        if (strcmp(t->name, name) != 0) continue;
        if (t->required_perm && manifest &&
            !(manifest->permissions & t->required_perm)) {
            klog_w(TAG, "permission denied: '%s' (need 0x%08lx, app has 0x%08lx)",
                   name, (unsigned long)t->required_perm,
                   (unsigned long)manifest->permissions);
            return NULL;
        }
        return t->ptr;
    }
    return NULL;
}

/* Compute the runtime address of an ELF symbol. */
static void *symbol_address(const elf32_sym_t  *sym,
                             const char         *strtab,
                             size_t              strtab_size,
                             const duneos_app_t *app)
{
    if (sym->st_shndx == SHN_ABS) {
        return (void *)(uintptr_t)sym->st_value;
    }
    if (sym->st_shndx == SHN_UNDEF) {
        const char *name = duneos_elf_string(strtab, strtab_size, sym->st_name);
        if (!name) {
            klog_e(TAG, "st_name=%lu past the symbol string table (%lu B)",
                   (unsigned long)sym->st_name, (unsigned long)strtab_size);
            return NULL;
        }
        if (!name[0]) return NULL;  /* symbol index 0 — always null, skip silently */
        return resolve_symbol(name, &app->manifest);
    }
    if ((int)sym->st_shndx < app->section_count &&
        app->section_bases[sym->st_shndx]) {
        return (uint8_t *)app->section_bases[sym->st_shndx] + sym->st_value;
    }
    return NULL;
}

/* -------------------------------------------------------------------------
 * Relocation application
 *
 * Xtensa uses RELA (relocation with explicit addend) exclusively.
 *
 * Types handled:
 *   R_XTENSA_32        — 32-bit absolute (additive): *ptr += S + A
 *   R_XTENSA_SLOT0_OP  — patch instruction slot 0 (typically L32R)
 *   R_XTENSA_ASM_EXPAND — assembler hint, no loader action needed
 *
 * The .rela.xt.* sections (Xtensa tool metadata) target sections without
 * SHF_ALLOC and are skipped by the target-section check below.
 * ---------------------------------------------------------------------- */

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
static inline esp_err_t apply_slot0_op(uint8_t *insn_ptr, uint32_t insn_pc, uint32_t target_addr)
{
    return duneos_reloc_slot0_op(insn_ptr, insn_pc, target_addr) == 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
}

#ifdef EXEC_WORD_ONLY
typedef struct { uint32_t pc; uint32_t target; } slot0_arg_t;

static int slot0_patch(uint8_t *insn, void *arg)
{
    const slot0_arg_t *a = arg;
    return apply_slot0_op(insn, a->pc, a->target);
}

static esp_err_t __attribute__((noinline))
apply_exec_word_reloc(uint8_t rel_type, uintptr_t at, uint32_t pc, void *S, uint32_t target_addr)
{
    if (rel_type == R_XTENSA_32) {
        if (S) duneos_exec_mem_add_u32(&s_exec_mem, at, target_addr);
        else   duneos_exec_mem_write_u32(&s_exec_mem, at, 0);
        return ESP_OK;
    }
    if (rel_type == R_XTENSA_DIFF32) {
        if (S) duneos_exec_mem_sub_u32(&s_exec_mem, at, target_addr);
        return ESP_OK;
    }
    if (!S) return ESP_OK;
    slot0_arg_t a = { pc, target_addr };
    return duneos_exec_mem_patch_bytes(&s_exec_mem, at, 3, slot0_patch, &a);
}
#endif

#endif /* CONFIG_IDF_TARGET_ARCH_XTENSA */

#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
/* The arithmetic of each RISC-V relocation is arch/riscv32/reloc/loader_reloc_riscv.c. */
static esp_err_t apply_riscv_reloc(riscv_reloc_ctx_t *ctx, uint32_t *insn, uint32_t pc,
                                   uint32_t target, uint8_t type)
{
    int rc = riscv_reloc_apply(ctx, insn, pc, target, type);
    if (rc == -ENOENT) {
        klog_e(TAG, "RISCV: PCREL_LO12 type %u at 0x%08lx: no cached HI20 for key 0x%08lx",
               type, (unsigned long)pc, (unsigned long)target);
        return ESP_ERR_INVALID_STATE;
    }
    if (rc == -ERANGE) {
        klog_e(TAG, "RISCV: relocation type %u at pc=0x%08lx: target out of range — refusing the image",
               type, (unsigned long)pc);
        return ESP_ERR_INVALID_SIZE;
    }
    if (rc != 0) {
        klog_e(TAG, "RISCV: unsupported relocation type %u at pc=0x%08lx — refusing the image",
               type, (unsigned long)pc);
        return ESP_ERR_NOT_SUPPORTED;
    }
    return ESP_OK;
}
#endif /* CONFIG_IDF_TARGET_ARCH_RISCV */

#ifdef CONFIG_DUNEOS_ARCH_ARM
/* A branch that cannot reach the kernel goes through the veneer of its symbol. */
static esp_err_t apply_arm_reloc(const duneos_app_t *app, const elf32_sym_t *sym, uint8_t *place,
                                 uint32_t pc, uint32_t target, uint8_t type)
{
    int rc = arm_reloc_apply(place, pc, target, type);
    if (rc == -ERANGE && sym->st_shndx == SHN_UNDEF && sym->st_size - 1u < app->veneer_count) {
        uint8_t *veneer = app->veneers + (sym->st_size - 1u) * ARM_VENEER_BYTES;
        arm_veneer_write(veneer, target);
        rc = arm_reloc_apply(place, pc, (uint32_t)(uintptr_t)veneer | 1u, type);
    }
    if (rc == 0) return ESP_OK;
    klog_e(TAG, "Arm: relocation type %u at pc=0x%08lx: %s — refusing the image", type, (unsigned long)pc,
           rc == -ERANGE ? "target out of range" : "not supported");
    return rc == -ERANGE ? ESP_ERR_INVALID_SIZE : ESP_ERR_NOT_SUPPORTED;
}
#endif

/* MEM-01: relocations are read in fixed chunks. One buffer per RELA section
 * scaled with the code and, on a fragmented heap, was the one allocation that
 * stopped the CardPuter launcher from loading. Heap, not stack (LEG-37). */
#define RELA_CHUNK_ENTRIES 85u
#define RELA_CHUNK_BYTES   (RELA_CHUNK_ENTRIES * sizeof(reloc_entry_t))
_Static_assert(RELA_CHUNK_BYTES <= 1024u, "relocation chunk is at most 1 KiB");

static esp_err_t apply_relocations(const duneos_elf_io_t    *io,
                                    const duneos_elf_image_t *img,
                                    const elf32_sym_t        *symtab,
                                    int                       symcount,
                                    const char               *strtab,
                                    size_t                    strtab_size,
                                    duneos_app_t             *app)
{
    const elf32_hdr_t  *hdr   = &img->hdr;
    const elf32_shdr_t *shdrs = img->shdrs;

#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
    riscv_reloc_ctx_t reloc_ctx;
#endif

    reloc_entry_t *chunk = malloc(RELA_CHUNK_BYTES);
    if (!chunk) {
        klog_e(TAG, "alloc failed: relocation chunk %u B (heap: largest %zu B, free %zu B)",
               (unsigned)RELA_CHUNK_BYTES,
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        return ESP_ERR_NO_MEM;
    }

    for (int i = 0; i < hdr->e_shnum; i++) {
        const elf32_shdr_t *rsh = &shdrs[i];
        if (rsh->sh_type != RELOC_SECTION_TYPE) continue;

        /* Target section: sh_info for RELA */
        uint32_t target_idx = rsh->sh_info;
        if (target_idx >= (uint32_t)hdr->e_shnum) continue;

        void *target_base = app->section_bases[target_idx];
        if (!target_base) continue; /* section not loaded (e.g. .xt.*) */

        int nentries = rsh->sh_size / sizeof(reloc_entry_t);

        uint32_t target_sec_size = shdrs[target_idx].sh_size;

        klog_d(TAG, "  rela %-28s → %-20s (%d entries)",
                 duneos_elf_section_name(img, rsh),
                 duneos_elf_section_name(img, &shdrs[target_idx]),
                 nentries);

#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
        /* HI20/LO12 pairs are always within the same section: the cache resets per RELA section. */
        riscv_reloc_ctx_reset(&reloc_ctx);
#endif

        for (int j = 0; j < nentries; j++) {
            if (j % RELA_CHUNK_ENTRIES == 0) {
                int left = nentries - j;
                if (left > (int)RELA_CHUNK_ENTRIES) left = (int)RELA_CHUNK_ENTRIES;
                if (io->read(io->ctx,
                             (long)(rsh->sh_offset + (uint32_t)j * sizeof(reloc_entry_t)),
                             chunk, (size_t)left * sizeof(reloc_entry_t)) != 0) {
                    free(chunk);
                    return ESP_ERR_INVALID_ARG;
                }
            }
            const reloc_entry_t *rel = &chunk[j % RELA_CHUNK_ENTRIES];
            uint32_t sym_idx  = ELF32_R_SYM(rel->r_info);
            uint8_t  rel_type = ELF32_R_TYPE(rel->r_info);

            if (sym_idx >= (uint32_t)symcount) {
                klog_e(TAG, "relocation symbol index %lu out of range",
                         (unsigned long)sym_idx);
                free(chunk);
                return ESP_ERR_INVALID_ARG;
            }

            /* Guard against an out-of-bounds store — a corrupt or Xtensa-generated
             * section-end sentinel reloc would write past the section into the
             * adjacent allocation (heap metadata / a task control block), silently
             * corrupting it. This MUST account for the store width: an
             * `r_offset >= size` check alone let a 4-byte R_XTENSA_32 (or 3-byte
             * SLOT0_OP) at r_offset in [size-w, size-1] overrun by 1-3 bytes — a
             * layout-dependent corruption that -Os makes fatal. The width-aware
             * check still allows a store that ends exactly at the section boundary.
             * Skip rather than abort: if the reloc was needed the app will fault
             * and be killed by the exception handler instead of crashing the kernel. */
            uint32_t rel_width;
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
            switch (rel_type) {
            case R_XTENSA_32:
            case R_XTENSA_DIFF32:   rel_width = 4; break;
            case R_XTENSA_SLOT0_OP: rel_width = 3; break;
            default:                rel_width = 0; break;  /* ASM_EXPAND etc.: no store */
            }
#elif defined(CONFIG_DUNEOS_ARCH_ARM)
            rel_width = arm_reloc_width(rel_type);
#else
            rel_width = riscv_reloc_width(rel_type);
#endif
            if (rel_width && (uint64_t)rel->r_offset + rel_width > target_sec_size) {
                klog_d(TAG, "reloc[%d] skip: r_offset=0x%lx +%lu > sec_size=0x%lx (%s)",
                       j, (unsigned long)rel->r_offset, (unsigned long)rel_width,
                       (unsigned long)target_sec_size,
                       duneos_elf_section_name(img, &shdrs[target_idx]));
                continue;
            }

            const elf32_sym_t *sym = &symtab[sym_idx];
            void *S = symbol_address(sym, strtab, strtab_size, app);

            /* Write via D-bus-safe alias; PC stays at exec address for offset math.
             * to_write_ptr is called on the final per-byte address, not the section
             * base, so cross-block relocations on ESP32 (non-contiguous DIRAM) work
             * correctly.  On RISC-V to_write_ptr() is the identity. */
            uint8_t *patch_ptr  = (uint8_t *)to_write_ptr((uint8_t *)target_base + rel->r_offset);
            uint32_t patch_pc   = (uint32_t)((uintptr_t)target_base + rel->r_offset);
            uint32_t target_addr = (uint32_t)(uintptr_t)S + RELOC_ADDEND(rel);

#ifdef EXEC_WORD_ONLY
            if (exec_addr((uintptr_t)target_base + rel->r_offset) &&
                (rel_type == R_XTENSA_32 || rel_type == R_XTENSA_SLOT0_OP ||
                 rel_type == R_XTENSA_DIFF32)) {
                esp_err_t werr = apply_exec_word_reloc(rel_type, (uintptr_t)patch_ptr, patch_pc,
                                                       S, target_addr);
                if (werr != ESP_OK) { free(chunk); return werr; }
                continue;
            }
#endif

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
            switch (rel_type) {
            case R_XTENSA_32:
                /* Additive: existing content holds the within-section offset
                 * (pre-computed by compiler for SHF_MERGE string sections).
                 * Formula: *(ptr) += S + A, not *(ptr) = S + A. */
                if (S) *(uint32_t *)patch_ptr += target_addr;
                else   *(uint32_t *)patch_ptr  = 0;
                break;

            case R_XTENSA_SLOT0_OP: {
                if (!S) break;  /* skip; calling site will crash if reached */
                esp_err_t err = apply_slot0_op(patch_ptr, patch_pc, target_addr);
                if (err != ESP_OK) { free(chunk); return err; }
                break;
            }

            case R_XTENSA_NONE:
            case R_XTENSA_ASM_EXPAND:
                break;  /* cancelled entry / relaxation hint — no loader action */

            case R_XTENSA_DIFF32:
                /* 32-bit difference: *ptr -= S + A  (unwind tables) */
                if (S) *(int32_t *)patch_ptr -= (int32_t)target_addr;
                break;

            default:
                /* LOADER-02: skipping would leave a wrong address in the image. */
                klog_e(TAG, "unsupported relocation type %u in %s at offset 0x%lx — refusing the image",
                       rel_type, duneos_elf_section_name(img, &shdrs[target_idx]),
                       (unsigned long)rel->r_offset);
                free(chunk);
                return ESP_ERR_NOT_SUPPORTED;
            }

#elif defined(CONFIG_IDF_TARGET_ARCH_RISCV)
            {
                esp_err_t rerr = apply_riscv_reloc(
                    &reloc_ctx, (uint32_t *)patch_ptr, patch_pc, target_addr, rel_type);
                if (rerr != ESP_OK) { free(chunk); return rerr; }
            }

#elif defined(CONFIG_DUNEOS_ARCH_ARM)
            {
                esp_err_t rerr = apply_arm_reloc(app, sym, patch_ptr, patch_pc, target_addr, rel_type);
                if (rerr != ESP_OK) { free(chunk); return rerr; }
            }

#else
#error "No relocation handler for this CPU architecture — add support in loader.c"
#endif
        }
    }
    free(chunk);
    return ESP_OK;
}

/* -------------------------------------------------------------------------
 * Manifest extraction
 * ---------------------------------------------------------------------- */

/* Parse a cJSON number item as uint32, with a sentinel for "not present" */
static uint32_t json_u32(const cJSON *root, const char *key, uint32_t dflt)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsNumber(item)) return dflt;
    double v = item->valuedouble;
    if (v < 0.0) return dflt;
    if (v > (double)UINT32_MAX) return UINT32_MAX;
    return (uint32_t)v;
}

/* cJSON returns NULL for a syntax error and for an exhausted heap alike; the
 * hook is how the two are told apart. The boot-scan manifest read does not take
 * the loader lock, so the flag can be raced; every hook still ends in the same
 * malloc/free, and the worst case is an OOM reported as a parse error or the
 * reverse. The hook is one more 32 B frame under parse_value's allocations
 * (cJSON_New_Item -> hook -> malloc), on the extract_manifest chain of LEG-41. */
static bool s_cjson_oom;

static void *cjson_counting_malloc(size_t n)
{
    void *p = malloc(n);
    if (!p) s_cjson_oom = true;
    return p;
}

/* const: cJSON_InitHooks() copies the two pointers and never writes through its argument. */
static const cJSON_Hooks s_cjson_hooks = { cjson_counting_malloc, free };

static esp_err_t extract_manifest(const duneos_elf_io_t    *io,
                                   const duneos_elf_image_t *img,
                                   duneos_app_manifest_t    *out)
{
    for (int i = 0; i < img->hdr.e_shnum; i++) {
        /* duneos_elf_image_open() bounds every sh_name, but this strcmp is the
         * site that would dereference the result: guard it here rather than
         * borrow a distant unit's invariant that a refactor could move. */
        const char *sname = duneos_elf_section_name(img, &img->shdrs[i]);
        if (!sname) {
            klog_w(TAG, "section %d: sh_name=%lu past the section name table "
                        "(%lu B) — skipped",
                   i, (unsigned long)img->shdrs[i].sh_name,
                   (unsigned long)img->shstrtab_size);
            continue;
        }
        if (strcmp(sname, DUNEOS_MANIFEST_SECTION) != 0) continue;

        const elf32_shdr_t *sh = &img->shdrs[i];
        if (sh->sh_size < 2 || sh->sh_size > 4096) {
            klog_e(TAG, "manifest section size invalid: %lu",
                   (unsigned long)sh->sh_size);
            return ESP_ERR_INVALID_SIZE;
        }

        char *raw = malloc(sh->sh_size + 1);
        if (!raw) {
            klog_e(TAG, "alloc failed: manifest buffer %lu B (heap: largest %zu B, free %zu B)",
                   (unsigned long)sh->sh_size + 1ul,
                   duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
            return ESP_ERR_NO_MEM;
        }
        if (io->read(io->ctx, (long)sh->sh_offset, raw, sh->sh_size) != 0) {
            free(raw);
            return ESP_ERR_INVALID_ARG;
        }
        raw[sh->sh_size] = '\0';

        /* Apply safe defaults before parsing — unknown fields keep these. */
        strlcpy(out->name,    "unknown", sizeof(out->name));
        strlcpy(out->version, "0.0.0",   sizeof(out->version));
        out->required_abi_version = 1;
        out->permissions    = 0;
        out->stack_size     = 0;   /* 0 → supervisor uses DUNEOS_APP_DEFAULT_STACK */
        out->heap_size      = 0;   /* 0 → global heap */
        out->wdt_timeout_ms = 0;   /* 0 → WDT disabled */

        /* LEG-41: bound the nesting BEFORE cJSON's mutually recursive descent
         * is entered — the depth is chosen by file content, the stack it runs
         * on is main_task's. Derivation of the limit: duneos/manifest_depth.h.
         * out_depth is deliberately NULL: the local it would need costs this
         * frame 16 B, on the very chain being bounded. */
        if (duneos_manifest_scan_depth(raw, sh->sh_size,
                                       DUNEOS_MANIFEST_MAX_DEPTH, NULL) != 0) {
            klog_e(TAG, "manifest rejected: JSON nesting exceeds the %u-level "
                        "stack bound (LEG-41)",
                   (unsigned)DUNEOS_MANIFEST_MAX_DEPTH);
            free(raw);
            return ESP_ERR_INVALID_SIZE;
        }

        s_cjson_oom = false;
        cJSON_InitHooks((cJSON_Hooks *)&s_cjson_hooks);
        cJSON *root = cJSON_ParseWithLength(raw, sh->sh_size);
        cJSON_InitHooks(NULL);
        free(raw);  /* cJSON owns its own copy — we can free raw now */

        if (!root && s_cjson_oom) {
            klog_e(TAG, "alloc failed: manifest JSON tree (raw %lu B; heap: largest %zu B, free %zu B)",
                   (unsigned long)sh->sh_size + 1ul,
                   duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
            return ESP_ERR_NO_MEM;
        }
        if (!root) {
            klog_w(TAG, "manifest JSON parse error — booting with defaults");
            return ESP_OK;  /* non-fatal: boot with defaults rather than reject */
        }

        const cJSON *item;
        if ((item = cJSON_GetObjectItemCaseSensitive(root, "name")) &&
            cJSON_IsString(item) && item->valuestring)
            strlcpy(out->name, item->valuestring, sizeof(out->name));

        if ((item = cJSON_GetObjectItemCaseSensitive(root, "version")) &&
            cJSON_IsString(item) && item->valuestring)
            strlcpy(out->version, item->valuestring, sizeof(out->version));

        if ((item = cJSON_GetObjectItemCaseSensitive(root, "arch")) &&
            cJSON_IsString(item) && item->valuestring)
            strlcpy(out->arch, item->valuestring, sizeof(out->arch));

        out->required_abi_version = json_u32(root, "required_abi_version", 1);
        out->permissions          = json_u32(root, "permissions",          0);
        out->stack_size           = json_u32(root, "stack_size",           0);
        out->heap_size            = json_u32(root, "heap_size",            0);
        out->wdt_timeout_ms       = json_u32(root, "wdt_timeout_ms",       0);

        cJSON_Delete(root);

        klog_i(TAG, "manifest: '%s' v%s arch='%s' (ABI>=%lu perms=0x%lx"
               " stack=%lu heap=%lu wdt=%lu ms)",
               out->name, out->version, out->arch,
               (unsigned long)out->required_abi_version,
               (unsigned long)out->permissions,
               (unsigned long)out->stack_size,
               (unsigned long)out->heap_size,
               (unsigned long)out->wdt_timeout_ms);
        return ESP_OK;
    }

    klog_w(TAG, "no " DUNEOS_MANIFEST_SECTION " section — booting with defaults");
    return ESP_OK;
}

/* -------------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------------- */

static void duneos_loader_exec_pool_stats(size_t *used, size_t *size, bool iram)
{
    if (iram) {
#ifdef EXEC_WORD_ONLY
        if (used) *used = s_exec_pool_dram ? 0 : duneos_exec_pool_range_used(&s_exec_extents, 1);
        if (size) *size = s_exec_pool_dram ? 0 : s_exec_pool_size;
#else
        if (used) *used = 0;
        if (size) *size = 0;
#endif
        return;
    }
#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
    if (used) *used = s_psram_exec_live;
    if (size) *size = 0;
#elif defined(CONFIG_IDF_TARGET_ARCH_XTENSA)
    if (used) *used = duneos_exec_pool_used(&s_exec_extents);
    if (size) *size = s_exec_pool_size + duneos_exec_pool_range_size(&s_exec_extents, 2);
#else
    if (used) *used = 0;
    if (size) *size = 0;
#endif
}

static int loader_bind_stdout(void);
static void duneos_loader_load_stats(const duneos_app_t *app, duneos_load_stats_t *out)
{
    if (!app || !out) return;
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    out->exec_bytes = app->exec_block_size;
#else
    out->exec_bytes = 0;
#endif
    out->data_bytes     = app->data_pool_size;
    out->transient_peak = app->transient_peak;
    out->data_in_psram  = app->data_in_psram;
}

void duneos_loader_init(void)
{
    if (!s_loader_lock) s_loader_lock = osal_mutex_create();
    if (!s_loader_lock)
        klog_e(TAG, "loader lock alloc failed — concurrent load/unload will NOT "
                    "be serialized (exec pool may corrupt under memory pressure)");

#ifdef EXEC_WORD_ONLY
    size_t cap     = CONFIG_DUNEOS_EXEC_POOL_KB * 1024u;
    size_t largest = 0;
    size_t bytes   = 0;
    void  *range   = NULL;
    if (hal_exec_ram_range(&range, &largest) == 0 && largest > EXEC_GUARD_BYTES) {
        bytes = largest - EXEC_GUARD_BYTES;
        if (bytes > cap) bytes = cap;
        bytes &= ~(size_t)15u;
        if (bytes >= 8 * 1024u) s_exec_pool = range;
    }
    if (!s_exec_pool) {
        /* A chip whose IRAM-only region is too small (kincony-A16 is not measured):
         * the pool comes from the D/IRAM 8-bit heap, as before, and is written through
         * the same per-word alias, held within the same bound as the overflow (the
         * 8-bit heap never holds more than EXEC_OVERFLOW_MAX for exec). */
        size_t dram = EXEC_OVERFLOW_MAX;
        while (dram >= 8 * 1024u) {
            s_exec_pool = osal_mem_aligned_alloc(16, dram, OSAL_MEM_EXEC);
            if (s_exec_pool) break;
            dram /= 2;
        }
        if (!s_exec_pool) {
            klog_e(TAG, "exec pool alloc failed (IRAM-only range %zu B) — only the overflow can load apps",
                   largest);
        } else {
            s_exec_pool_size = dram;
            s_exec_pool_dram = true;
            s_exec_overflow_bound = EXEC_OVERFLOW_MAX - dram;
            klog_w(TAG, "exec pool: iram-only 0 B (reserved range %zu B), dram %zu B (IRAM=%p)",
                   largest, dram, s_exec_pool);
        }
    } else {
        s_exec_pool_size = bytes;
        klog_i(TAG, "exec pool: iram-only %zu B, dram 0 B (IRAM=%p, reserved range %zu B, guard %u B, cap %u KB)",
               bytes, s_exec_pool, largest, (unsigned)EXEC_GUARD_BYTES,
               (unsigned)CONFIG_DUNEOS_EXEC_POOL_KB);
    }
    duneos_exec_pool_init(&s_exec_extents, s_exec_pool_size);
#elif defined(CONFIG_IDF_TARGET_ARCH_XTENSA) && !defined(CONFIG_DUNEOS_PSRAM_APP_EXEC)
    /* IRAM on ESP32 requires 32-bit aligned access — do NOT combine
     * MALLOC_CAP_EXEC with MALLOC_CAP_8BIT.  Writing always goes via the
     * DRAM alias (to_write_ptr); executing via the IRAM address directly.
     * Try the configured size first; halve down to 8 KB if IRAM is tight. */
    size_t _pool_bytes = CONFIG_DUNEOS_EXEC_POOL_KB * 1024u;
    while (_pool_bytes >= 8 * 1024u) {
        s_exec_pool = osal_mem_aligned_alloc(16, _pool_bytes, OSAL_MEM_EXEC);
        if (s_exec_pool) break;
        _pool_bytes /= 2;
    }
    if (!s_exec_pool) {
        klog_e(TAG, "exec pool alloc failed — apps cannot be loaded");
    } else {
        s_exec_pool_size = _pool_bytes;
        if (_pool_bytes < CONFIG_DUNEOS_EXEC_POOL_KB * 1024u)
            klog_w(TAG, "exec pool reduced to %zu KB (IRAM heap tight)",
                   _pool_bytes / 1024u);
        uintptr_t pool_start = (uintptr_t)s_exec_pool;
        uintptr_t pool_end   = pool_start + _pool_bytes;
        if (pool_start < SOC_DIRAM_IRAM_LOW || pool_end > SOC_DIRAM_IRAM_HIGH) {
            klog_e(TAG, "exec pool outside DIRAM IRAM range — apps may crash");
            klog_e(TAG, "  pool=%p-%p  DIRAM=%p-%p",
                   (void *)pool_start, (void *)pool_end,
                   (void *)SOC_DIRAM_IRAM_LOW, (void *)SOC_DIRAM_IRAM_HIGH);
        } else {
            klog_i(TAG, "exec pool IRAM=%p DRAM(base word)=%p (%u KB)",
                   s_exec_pool,
                   iram_word_dram_alias((uintptr_t)s_exec_pool),
                   (unsigned)(_pool_bytes / 1024u));
        }
    }
    duneos_exec_pool_init(&s_exec_extents, s_exec_pool_size);
#endif
#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
    klog_i(TAG, "exec placement: psram (no IRAM exec pool)");
#endif

    static const duneos_loader_ops_t ops = {
        .load             = duneos_loader_load,
        .run              = duneos_loader_run,
        .unload           = duneos_loader_unload,
        .get_manifest     = duneos_loader_get_manifest,
        .get_data_pool    = duneos_loader_get_data_pool,
        .exec_pool_stats  = duneos_loader_exec_pool_stats,
        .bind_stdout      = loader_bind_stdout,
        .get_load_stats   = duneos_loader_load_stats,
        .get_environ      = duneos_loader_get_environ,
    };
    duneos_supervisor_register_loader(&ops);
}

/* -------------------------------------------------------------------------
 * duneos_loader_load — state and steps
 *
 * duneos_loader_load() runs on main_task during the boot scan, and LEG-37 was
 * a stack overflow caused by one extra frame on this path; on Xtensa every
 * frame also spills windowed registers. So what binds here is the deepest
 * chain, not the number of steps.
 *
 * All frame sizes below are the `entry a1, N` of the -Os build for this board;
 * re-derive them with objdump before trusting them, do not carry them forward.
 *
 * The invariant the split has to preserve: the four deepest-framed callees —
 * duneos_elf_image_open (96 B), extract_manifest (64 B), load_sections (80 B)
 * and apply_relocations (112 B) — are called directly from duneos_loader_load()
 * (160 B), at depth +1, never from behind a step helper. Their chains are what
 * binds and they are byte-identical to before the split. Pushing any one of
 * them one frame deeper is what would actually move the peak.
 *
 * The eight load_* step helpers the split introduced are 32 B each and none of
 * them is a leaf, so each adds one 32 B frame to whatever it reaches.
 *
 * The frame at the bottom of those chains is klog_write (336 B) — the largest on
 * this path by a wide margin, never compiled out (CONFIG_DUNEOS_KERNEL_SILENT is
 * set on no board), and reached from almost everywhere. The deepest chains, all
 * traced by objdump relocation from duneos_loader_load, are NOT the new helpers';
 * they run through those same direct callees at depth +1, and are therefore
 * byte-identical before and after the split:
 *
 *   load -> apply_relocations -> symbol_address -> resolve_symbol -> klog_write
 *                                                    160+112+32+32+336 = 672 B
 *   load -> apply_relocations -> apply_slot0_op -> klog_write        = 640 B
 *   load -> apply_relocations -> klog_write                          = 608 B
 *   load -> load_sections     -> klog_write                          = 576 B
 *
 * 672 B is the deepest FIXED-DEPTH chain out of this function, before the split
 * and after. It is not the deepest chain outright: the manifest parse below is
 * recursive on file content and overtakes it from five nesting levels.
 *
 * Six of the eight helpers also reach klog_write — load_read_symbols,
 * load_inject_api_table, load_check_compat and load_locate_entry directly (the
 * last on the SUCCESS path, via the "app_main @ %p" klog_d), load_report_image_reject
 * through elf_log_reject (48 B), and load_release through unload_locked (32 B):
 *
 *   load -> load_report_image_reject -> elf_log_reject -> klog_write = 576 B
 *   load -> load_release -> unload_locked -> klog_write              = 560 B
 *   load -> {the other four}                          -> klog_write = 528 B
 *
 * against 544 / 528 / 496 B for the same calls made directly from the function
 * body before the split. So the split does add one 32 B frame to each of these,
 * but every one of them stays at least 96 B below the 672 B chain above, which
 * it did not touch. The split moved no peak — which is what the three boots
 * below, showing an unchanged worst-case margin, independently say.
 *
 * (unload_locked's other branch, load_release -> unload_locked ->
 * duneos_supervisor_arena_free, is only 256 B; klog_write is the deep one.)
 *
 * Note klog_write is not a leaf either — it formats into its own buffer and
 * writes — and nothing below it is accounted for in any figure here.
 *
 * Two other chains matter — the ones that descend into foreign code.
 *
 * Reaching LittleFS: load -> apply_relocations -> file_read_at = 304 B before
 * fread, whose own descent is not counted here. This one is shallow.
 *
 * The manifest parse, with no I/O: load -> extract_manifest ->
 * cJSON_ParseWithLength (32) -> cJSON_ParseWithLengthOpts (80) -> parse_value
 * (32) = 368 B, then 64 B per JSON nesting level (parse_object or parse_array
 * 32 + parse_value 32) and 48 B for the parse_string leaf. Even a flat manifest
 * is one object, so it already reaches 480 B, and 368 + 64n + 48 passes the 672 B
 * fixed-depth maximum at n = 5 (736 B). This chain used to have no upper bound
 * of ours: the descent is mutually recursive on attacker-supplied file content
 * and stopped only at CJSON_NESTING_LIMIT (1000) — roughly 64 KiB, on a stack of
 * about 5 KiB. The deepest chain on this path was therefore not one of ours; it was
 * whatever a file on the SD card asked for.
 * That was LEG-41, and it is now bounded: extract_manifest() scans the
 * manifest bytes with duneos_manifest_scan_depth() — one non-recursive pass,
 * O(1) stack — and rejects anything nesting deeper than
 * DUNEOS_MANIFEST_MAX_DEPTH (4) before cJSON is called at all. At the bound the
 * chain is 416 + 64*4 = 672 B, exactly the fixed-depth maximum above, so no
 * manifest can raise the peak of this path. The derivation of the 4 lives in
 * duneos/manifest_depth.h; -DCJSON_NESTING_LIMIT in the component's
 * CMakeLists.txt is the second line of defence, not the mechanism.
 *
 * Measured on hardware (M5Stack CardPuter) with a well-formed manifest, three
 * boots per measurement. The quantity osal_task_stack_high_water() actually
 * reports is the FREE space, and that is what to compare. A high-water mark is
 * the worst observation, so the figure that counts is always the smallest one.
 *
 * main_task's real stack is the board's Kconfig value + 512 B: ESP-IDF creates
 * it with ESP_TASK_MAIN_STACK = CONFIG_ESP_MAIN_TASK_STACK_SIZE
 * + TASK_EXTRA_STACK_SIZE, and the latter is 512 B on this picolibc build
 * (esp_task.h:33-36, 57). The CardPuter measured the figures below with 4608
 * declared (5120 B real); STACK-01 raised it to 5120 (5632 B real) after the
 * 2026-12-13 board run, see the board.yaml comment.
 *
 * PRE-LEG-41 BASELINE (LEG-05, the split; historical, 5120 B real): 924 / 860 /
 * 844 B free, i.e. peaks 4196 / 4260 / 4276 B of 5120 B; the worst is 4276 B,
 * leaving 844 B raw and
 * 784 B after the 60 B end-of-stack watchpoint. Before the split the same board
 * measured 784 B usable margin on the same basis, so the worst-case margin was
 * UNCHANGED by the split — not improved. Which is the result the split was
 * designed for, since every byte of the deepest chains was meant to stay where
 * it was; the +32 B on the logging chains above did not surface as a new worst
 * case in these three boots, and three boots is not a proof that it cannot.
 *
 * CURRENT, with the LEG-41 gate (2026-09-07): 860 / 860 / 908 B free, i.e. a
 * worst case of peak 4260 B of 5120, 860 B free, 800 B after the watchpoint.
 * The worst-case margin is again UNCHANGED against the 784 B baseline: the 16 B
 * is boot-to-boot variance, not a gain this change earned. Unchanged is what
 * the derivation predicts — the depth-4 bound holds the manifest chain at or
 * below the 672 B fixed-depth maximum, so it consumes none of the margin by
 * construction. Reading the 16 B as an improvement is the LEG-05 ledger mistake
 * in a smaller font. Full record: specs/SPEC-leg-41-manifest-json-recursion.md.
 *
 * That mark is published in main() as ambient state (AMBIENT_STACK_PATH) and
 * printed by `free`.
 * ---------------------------------------------------------------------- */

typedef struct {
    /* io.ctx IS the FILE * — the open file is not repeated in a field of its
     * own. That costs one cast in load_release() and buys 16 B of main_task
     * stack: with a separate field, gcc gives duneos_loader_load() a 176 B
     * frame instead of the 160 B it had before this split. */
    duneos_elf_io_t     io;
    duneos_elf_image_t  img;
    elf32_sym_t        *symtab;
    char               *strtab;
    size_t              strtab_size;
    int                 symcount;
    duneos_app_t       *app;   /* NULLed on success — ownership passed out */
} load_state_t;

/*
 * The single release point of duneos_loader_load(): every resource a load can
 * take is released here, exactly once, whatever the exit point. A zeroed
 * load_state_t is a valid argument, so it is correct from the first statement
 * after the state is declared.
 */
static void load_release(load_state_t *st)
{
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    s_build_scratch       = NULL;
    s_build_exec_base     = 0;
    s_build_exec_size     = 0;
#endif
    if (st->io.ctx) fclose((FILE *)st->io.ctx);
    duneos_elf_image_close(&st->img);
    free(st->symtab);
    free(st->strtab);
    if (st->app) unload_locked(st->app);   /* lock already held */
}

/* Error path only: name the offending field. Reports, returns nothing — the
 * caller maps the parser's rc through rc_to_esp() like every other step. */
static void load_report_image_reject(const duneos_elf_image_t *img,
                                     duneos_elf_reject_t       why)
{
    elf_log_reject(img, why);
    if (why == DUNEOS_ELF_REJ_HEADER_READ)
        klog_e(TAG, "cannot read ELF header");
    else if (why == DUNEOS_ELF_REJ_TOO_MANY_SECTIONS)
        klog_e(TAG, "too many sections: %u (max %u)",
               img->hdr.e_shnum, MAX_SECTIONS);
}

/* Symbol table + its string table. */
static int load_read_symbols(load_state_t *st)
{
    const elf32_hdr_t  *hdr   = &st->img.hdr;
    const elf32_shdr_t *shdrs = st->img.shdrs;

    for (int i = 0; i < hdr->e_shnum; i++) {
        if (shdrs[i].sh_type != SHT_SYMTAB) continue;

        st->symcount = shdrs[i].sh_size / sizeof(elf32_sym_t);
        st->symtab   = malloc(shdrs[i].sh_size);
        if (!st->symtab) {
            klog_e(TAG, "alloc failed: symtab %lu B (heap: largest %zu B, free %zu B)",
                   (unsigned long)shdrs[i].sh_size,
                   duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
            return -ENOMEM;
        }
        if (st->io.read(st->io.ctx, (long)shdrs[i].sh_offset,
                        st->symtab, shdrs[i].sh_size) != 0)
            return -EIO;

        /* duneos_elf_image_open() already bounds sh_link, but this is the site
         * that indexes with it: the guard belongs where the index is used, not
         * borrowed from a distant unit's invariant. */
        if (shdrs[i].sh_link >= (uint32_t)hdr->e_shnum) {
            klog_e(TAG, "section %d: sh_link=%lu out of range (e_shnum=%u)",
                   i, (unsigned long)shdrs[i].sh_link, hdr->e_shnum);
            return -EINVAL;
        }

        const elf32_shdr_t *str_sh = &shdrs[shdrs[i].sh_link];

        /* Same reasoning as the bound above, for the type: the malloc below is
         * sized from str_sh->sh_size, and that size is only bounded by the
         * image for a section that occupies file bytes. A SHT_NOBITS link would
         * carry an unbounded sh_size straight into it. */
        if (str_sh->sh_type != SHT_STRTAB) {
            klog_e(TAG, "section %d: sh_link=%lu is type %lu, not SHT_STRTAB",
                   i, (unsigned long)shdrs[i].sh_link,
                   (unsigned long)str_sh->sh_type);
            return -EINVAL;
        }

        st->strtab = malloc(str_sh->sh_size + 1);
        if (!st->strtab) {
            klog_e(TAG, "alloc failed: strtab %lu B (heap: largest %zu B, free %zu B)",
                   (unsigned long)str_sh->sh_size + 1ul,
                   duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
            return -ENOMEM;
        }
        if (st->io.read(st->io.ctx, (long)str_sh->sh_offset,
                        st->strtab, str_sh->sh_size) != 0)
            return -EIO;
        st->strtab[str_sh->sh_size] = '\0';
        st->strtab_size = str_sh->sh_size;
        break;
    }

    /* Every st_name is bounded once here, so the three lookups below (API table
     * injection, app_main, and relocation symbol resolution) never carry an
     * offset that escapes the string table. */
    for (int i = 0; i < st->symcount; i++) {
        if (st->symtab[i].st_name >= st->strtab_size) {
            klog_e(TAG, "symbol %d: st_name=%lu past the string table (%lu B)",
                   i, (unsigned long)st->symtab[i].st_name,
                   (unsigned long)st->strtab_size);
            return -EINVAL;
        }
    }
    return 0;
}

/* App descriptor + the section-base table sized to the real section count
 * (P2.1: ~4 B/section instead of a fixed 4 KiB array). */
static int load_alloc_app(load_state_t *st)
{
    st->app = calloc(1, sizeof(duneos_app_t));
    if (!st->app) {
        klog_e(TAG, "alloc failed: app descriptor %zu B (heap: largest %zu B, free %zu B)",
               sizeof(duneos_app_t), duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        return -ENOMEM;
    }
    st->app->section_count = st->img.hdr.e_shnum;
    st->app->section_bases = calloc(st->img.hdr.e_shnum, sizeof(void *));
    if (!st->app->section_bases) {
        klog_e(TAG, "alloc failed: section table %zu B (heap: largest %zu B, free %zu B)",
               (size_t)st->img.hdr.e_shnum * sizeof(void *),
               duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
               duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        return -ENOMEM;
    }
    return 0;
}

/* cJSON tree allowance for the manifest phase (a few dozen nodes). The same
 * constant is MANIFEST_TREE_BYTES in tools/dbt/rambudget.py. */
#define MANIFEST_TREE_BYTES 2048u

/* The manifest is read and parsed, then freed, before the symbol tables are
 * allocated, so the two phases never overlap: the peak is the section tables plus
 * the larger of the manifest phase (raw buffer + tree) and symtab + strtab + the
 * relocation chunk. Computed, for `launch mem:`. */
static size_t load_transient_peak(const load_state_t *st)
{
    size_t manifest = 0;
    for (int i = 0; i < st->img.hdr.e_shnum; i++) {
        const char *sname = duneos_elf_section_name(&st->img, &st->img.shdrs[i]);
        if (sname && strcmp(sname, DUNEOS_MANIFEST_SECTION) == 0) {
            manifest = (size_t)st->img.shdrs[i].sh_size + 1u + MANIFEST_TREE_BYTES;
            break;
        }
    }
    size_t chunk = RELA_CHUNK_BYTES;
#ifdef EXEC_WORD_ONLY
    if (chunk < EXEC_READ_CHUNK) chunk = EXEC_READ_CHUNK;
#endif
    size_t symbols = (size_t)st->symcount * sizeof(elf32_sym_t) + st->strtab_size + 1u + chunk;
    return (size_t)st->img.hdr.e_shnum * sizeof(elf32_shdr_t) + st->img.shstrtab_size + 1u
           + (manifest > symbols ? manifest : symbols);
}

/* ABI level and ISA the manifest declares, against this kernel. */
static int load_check_compat(const duneos_app_manifest_t *m)
{
    if (m->required_abi_version > DUNEOS_ABI_VERSION) {
        klog_e(TAG, "app requires ABI v%lu, kernel is v%d",
                 (unsigned long)m->required_abi_version,
                 DUNEOS_ABI_VERSION);
        return -ENOTSUP;
    }

    /* Arch compatibility check — reject binaries for a different ISA. */
    if (m->arch[0] != '\0') {
#if defined(CONFIG_IDF_TARGET_ESP32)
        static const char kernel_arch[] = "xtensa-esp32";
#elif defined(CONFIG_IDF_TARGET_ESP32S2)
        static const char kernel_arch[] = "xtensa-esp32s2";
#elif defined(CONFIG_IDF_TARGET_ARCH_XTENSA)
        static const char kernel_arch[] = "xtensa-esp32s3";
#elif defined(CONFIG_DUNEOS_ARCH_ARM)
        static const char kernel_arch[] = "arm_cortex_m";
#else
        static const char kernel_arch[] = "riscv32";
#endif
        if (strcmp(m->arch, kernel_arch) != 0) {
            klog_e(TAG, "arch mismatch: app='%s' kernel='%s'",
                   m->arch, kernel_arch);
            return -ENOTSUP;
        }
    }
    return 0;
}

#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
/* An image built for another float ABI would read its float arguments from registers the
 * kernel does not fill: refused here rather than run (PORT-P4-08). */
static int load_check_float_abi(const elf32_hdr_t *hdr)
{
    const uint32_t kernel = riscv_kernel_elf_flags();
    if (riscv_elf_abi_check(hdr->e_flags, kernel) == 0) return 0;
    klog_e(TAG, "float ABI mismatch: image '%s'%s, kernel '%s'%s",
           riscv_float_abi_name(hdr->e_flags), (hdr->e_flags & RISCV_EF_RVE) ? " RVE" : "",
           riscv_float_abi_name(kernel), (kernel & RISCV_EF_RVE) ? " RVE" : "");
    return -ENOTSUP;
}
#endif

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
/*
 * The relocations already landed in the exec block (word stores on the plain
 * ESP32, its DRAM alias on S2/S3): nothing to install. ISYNC makes the freshly
 * written instructions visible to the fetch pipeline.
 */
static int load_commit_exec(duneos_app_t *app)
{
#ifdef CONFIG_DUNEOS_PSRAM_APP_EXEC
    int rc = exec_psram_publish(app);
#else
    int rc = 0;
#endif
    s_build_scratch       = NULL;
    s_build_exec_base     = 0;
    s_build_exec_size     = 0;
    asm volatile("isync" ::: "memory");
    return rc;
}
#elif defined(CONFIG_IDF_TARGET_ARCH_RISCV) && defined(CONFIG_SPIRAM)
/* RISC-V: the app's code sits in the data pool. Write it back to memory, then
 * invalidate the instruction side of the same lines so a block reused from an
 * earlier app cannot be fetched stale. A range the chip does not cache
 * (ESP_ERR_NOT_SUPPORTED) needs nothing. */
static int load_commit_exec(duneos_app_t *app)
{
    if (!app->data_pool || app->data_pool_size == 0) return 0;

    const size_t line = pool_cache_line(app->data_in_psram);
    const size_t span = pool_cache_span(app->data_pool_size, line);
    esp_err_t e = esp_cache_msync(app->data_pool, span,
                                  ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    if (e == ESP_ERR_NOT_SUPPORTED) return 0;
    if (e != ESP_OK) {
        klog_e(TAG, "dcache writeback failed (%d)", (int)e);
        return -EIO;
    }
    e = esp_cache_msync(app->data_pool, span,
                        ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST);
    if (e != ESP_OK) {
        klog_e(TAG, "icache invalidate failed (%d)", (int)e);
        return -EIO;
    }
    asm volatile("fence.i" ::: "memory");
    return 0;
}
#elif defined(CONFIG_DUNEOS_ARCH_ARM)
/* The code was written through the data side of memory no cache covers: only the pipeline can hold old words. */
static int load_commit_exec(duneos_app_t *app)
{
    (void)app;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    return 0;
}
#else
static int load_commit_exec(duneos_app_t *app) { (void)app; return 0; }
#endif /* CONFIG_IDF_TARGET_ARCH_XTENSA */

/*
 * API table injection (Phase 22 / ABI v3).
 *
 * Apps built with libdune.a contain a DEFINED symbol named
 * DUNEOS_API_SYMBOL ("__duneos_api_ptr") in their data section.
 * libdune.a initialises it to NULL; we overwrite it with the kernel's
 * API table pointer here — before app_main is called — so that every
 * libdune wrapper can dispatch through it from the very first call.
 *
 * We search DEFINED symbols (st_shndx != SHN_UNDEF) for the magic name.
 * The pointer variable lives in the data pool (D-bus accessible), so a
 * plain dereference is safe.  to_write_ptr() is called for correctness
 * on Xtensa, though data sections are never in the exec pool.
 */
static void load_inject_api_table(const load_state_t *st)
{
    bool api_done = false;
    bool env_done = false;
    for (int i = 0; i < st->symcount && !(api_done && env_done); i++) {
        const elf32_sym_t *sym = &st->symtab[i];
        if (sym->st_shndx == SHN_UNDEF ||
            sym->st_shndx >= st->img.hdr.e_shnum) continue;
        /* The st_name bound above makes this non-NULL, but the strcmp is the
         * site that dereferences it: guard where it is used. */
        const char *sym_name = duneos_elf_string(st->strtab, st->strtab_size,
                                                 sym->st_name);
        if (!sym_name) {
            klog_w(TAG, "symbol %d: st_name=%lu past the string table (%lu B) "
                        "— skipped",
                   i, (unsigned long)sym->st_name,
                   (unsigned long)st->strtab_size);
            continue;
        }
        const bool is_api = !api_done && strcmp(sym_name, DUNEOS_API_SYMBOL) == 0;
        const bool is_env = !env_done && strcmp(sym_name, "environ") == 0;
        if (!is_api && !is_env) continue;

        void *section_base = st->app->section_bases[sym->st_shndx];
        if (!section_base) {
            klog_w(TAG, "%s is in an unloaded section — skip", sym_name);
            if (is_api) api_done = true;
            else env_done = true;
            continue;
        }
        void *sym_addr = (uint8_t *)section_base + sym->st_value;
        if (is_env) {
            st->app->environ_addr = sym_addr;
            env_done = true;
            continue;
        }
        /* to_write_ptr is a no-op for data sections; keeps the code correct
         * unconditionally without a separate Xtensa ifdef.                  */
        const duneos_api_t **inject_ptr =
            (const duneos_api_t **)to_write_ptr(sym_addr);
        *inject_ptr = duneos_api_get();
        klog_d(TAG, "API table (v%u) injected @ %p",
               (unsigned)duneos_api_get()->version, (void *)inject_ptr);
        api_done = true;
    }
}

/* Resolve app_main into app->entry. */
static int load_locate_entry(load_state_t *st)
{
    for (int i = 0; i < st->symcount; i++) {
        const elf32_sym_t *sym = &st->symtab[i];
        if (sym->st_shndx == SHN_UNDEF ||
            sym->st_shndx >= st->img.hdr.e_shnum) continue;
        /* Same contract as the injection loop: bounded above, checked here,
         * where the pointer is actually dereferenced. */
        const char *sym_name = duneos_elf_string(st->strtab, st->strtab_size,
                                                 sym->st_name);
        if (!sym_name) {
            klog_w(TAG, "symbol %d: st_name=%lu past the string table (%lu B) "
                        "— skipped",
                   i, (unsigned long)sym->st_name,
                   (unsigned long)st->strtab_size);
            continue;
        }
        if (strcmp(sym_name, "app_main") != 0) continue;

        void *base = st->app->section_bases[sym->st_shndx];
        if (!base) {
            klog_e(TAG, "app_main is in an unloaded section");
            return -EINVAL;
        }
        st->app->entry = (void (*)(void))((uint8_t *)base + sym->st_value);
        klog_d(TAG, "app_main @ %p", (void *)st->app->entry);
        break;
    }

    if (!st->app->entry) {
        klog_e(TAG, "app_main not found in symbol table");
        return -ENOENT;
    }
    return 0;
}

/* SETTINGS-05: an image or directory read on /sd is a handle the eject check must
 * see (ADR 055). The slot is taken before the open and given back after the close,
 * and is derived from the path, so no token is carried in a loader frame (LEG-37). */
static FILE *loader_fopen(const char *path, const char *mode)
{
    int held = sd_admin_hold(path);
    if (held < 0) {
        errno = -held;
        return NULL;
    }
    FILE *f = fopen(path, mode);
    if (!f) sd_admin_release(held);
    return f;
}

static void loader_fclose(FILE *f, const char *path)
{
    fclose(f);
    sd_admin_release(sd_admin_path_on_sd(path));
}

static void load_log_placement(const duneos_app_t *app, uint64_t t_start)
{
#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    size_t bytes = app->exec_block_size;
    const void *at = app->exec_block;
#else
    size_t bytes = app->data_pool_size;
    const void *at = app->data_pool;
#endif
    klog_i(TAG, "exec: '%s' %zu B at 0x%08lx (" EXEC_PLACEMENT ") load %lu us",
           app->manifest.name, bytes, (unsigned long)(uintptr_t)at,
           (unsigned long)(duneos_hal_monotonic_us() - t_start));
}

int duneos_loader_load(const char *path, duneos_app_t **out_app)
{
    if (!path || !out_app) return -EINVAL;
    *out_app = NULL;
    const uint64_t t_start = duneos_hal_monotonic_us();

    load_state_t st = { 0 };

    FILE *f = loader_fopen(path, "rb");
    if (!f) {
        if (errno == EBUSY) {
            klog_e(TAG, "cannot open '%s': SD operation running", path);
            return -EBUSY;
        }
        klog_e(TAG, "cannot open '%s'", path);
        return -ENOENT;
    }

    /* Serialize against concurrent load/unload — see s_loader_lock. */
    if (s_loader_lock) osal_mutex_lock(s_loader_lock);

    st.io.read = file_read_at;
    st.io.ctx  = f;
    st.io.size = file_size_of(f);

    int                 err;   /* -errno (ADR 001) */
    duneos_elf_reject_t why = DUNEOS_ELF_REJ_NONE;

    /* 1-3. ELF header, validation, section header table, section name strings */
    int rc = duneos_elf_image_open(&st.io, LOADER_EXPECT_MACHINE, MAX_SECTIONS,
                                   &st.img, &why);
    if (rc != 0) {
        load_report_image_reject(&st.img, why);
        if (rc == -ENOMEM)
            klog_e(TAG, "alloc failed: ELF section tables for '%s' "
                        "(heap: largest %zu B, free %zu B)", path,
                   duneos_supervisor_mem_largest(DUNEOS_MEMSRC_HEAP),
                   duneos_supervisor_mem_free(DUNEOS_MEMSRC_HEAP));
        err = rc;
        goto out;
    }

    klog_d(TAG, "loading '%s' (%u sections)", path, st.img.hdr.e_shnum);

    /* 4. Allocate app descriptor + the section-base table */
    rc = load_alloc_app(&st);
    if (rc != 0) { err = rc; goto out; }

    /* 5. Manifest, parsed and freed before the symbol tables take their share */
    err = esp_to_errno(extract_manifest(&st.io, &st.img, &st.app->manifest));
    if (err != 0) goto out;

    /* 6. Symbol table + string table */
    rc = load_read_symbols(&st);
    if (rc != 0) { err = rc; goto out; }
    st.app->transient_peak = load_transient_peak(&st);

    /* The ABI and ISA the manifest declares */
    rc = load_check_compat(&st.app->manifest);
    if (rc != 0) { err = rc; goto out; }
#ifdef CONFIG_IDF_TARGET_ARCH_RISCV
    rc = load_check_float_abi(&st.img.hdr);
    if (rc != 0) { err = rc; goto out; }
#endif

    rc = duneos_load_check_imports(st.symtab, st.symcount, st.strtab,
                                   st.strtab_size,
                                   st.app->manifest.permissions);
    if (rc != 0) { err = rc; goto out; }

#ifdef CONFIG_DUNEOS_ARCH_ARM
    st.app->veneer_count = arm_veneer_assign(st.symtab, st.symcount);
#endif

    /* 7. Load sections */
    err = esp_to_errno(load_sections(&st.io, &st.img, st.app));
    if (err != 0) goto out;

    /* 8. Apply relocations, then publish the exec block */
    err = esp_to_errno(apply_relocations(&st.io, &st.img, st.symtab, st.symcount,
                                         st.strtab, st.strtab_size, st.app));
    if (err != 0) goto out;

    rc = load_commit_exec(st.app);
    if (rc != 0) { err = rc; goto out; }

    /* 8.5. API table injection */
    load_inject_api_table(&st);

    /* 9. Locate app_main */
    rc = load_locate_entry(&st);
    if (rc != 0) { err = rc; goto out; }

    load_log_placement(st.app, t_start);

    *out_app = st.app;
    st.app   = NULL;
    err      = 0;

out:
    load_release(&st);
    sd_admin_release(sd_admin_path_on_sd(path));
    if (s_loader_lock) osal_mutex_unlock(s_loader_lock);
    return err;
}

/* -------------------------------------------------------------------------
 * App discovery — scan /sd/apps/ for ELF files
 * ---------------------------------------------------------------------- */

/*
 * Lightweight manifest read: open an ELF, find .duneos_manifest, parse it.
 * Does not load any section into PSRAM. Used during scan only.
 */
static esp_err_t read_manifest_from_file(const char            *path,
                                          duneos_app_manifest_t *out)
{
    FILE *f = loader_fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;

    const duneos_elf_io_t io = { .read = file_read_at, .ctx = f,
                                  .size = file_size_of(f) };
    duneos_elf_image_t  img;
    duneos_elf_reject_t why = DUNEOS_ELF_REJ_NONE;

    esp_err_t err;
    int prc = duneos_elf_image_open(&io, LOADER_EXPECT_MACHINE, MAX_SECTIONS,
                                    &img, &why);
    if (prc != 0) {
        /* Scan path: only the validation rejections were ever reported here —
         * the caller logs a "cannot read manifest" line for the rest. */
        elf_log_reject(&img, why);
        err = rc_to_esp(prc);
    } else {
        err = extract_manifest(&io, &img, out);
    }

    loader_fclose(f, path);
    duneos_elf_image_close(&img);
    return err;
}

/* Search order: flash (root /bin) takes priority over SD, bin/ over apps/. */
static const char *const s_scan_dirs[] = {
    "/bin",
    "/sd/bin",
    "/sd/apps",
    NULL,
};

esp_err_t duneos_loader_scan(duneos_app_info_t *list, int max, int *found)
{
    if (!list || max <= 0 || !found) return ESP_ERR_INVALID_ARG;
    *found = 0;

    for (int d = 0; s_scan_dirs[d]; d++) {
        int held = sd_admin_hold(s_scan_dirs[d]);
        if (held < 0) continue;  /* an SD operation is running */
        DIR *dir = opendir(s_scan_dirs[d]);
        if (!dir) {          /* directory absent — silently skip */
            sd_admin_release(held);
            continue;
        }

        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL && *found < max) {
            if (!duneos_loader_name_is_app(ent->d_name)) continue;

            duneos_app_info_t *info = &list[*found];
            snprintf(info->path, sizeof(info->path),
                     "%s/%s", s_scan_dirs[d], ent->d_name);

            esp_err_t err = read_manifest_from_file(info->path, &info->meta);
            if (err != ESP_OK) {
                klog_w(TAG, "skipping '%s': cannot read manifest", ent->d_name);
                continue;
            }

            if (info->meta.required_abi_version > DUNEOS_ABI_VERSION) {
                klog_w(TAG, "skipping '%s': requires ABI v%lu, kernel is v%d",
                       ent->d_name,
                       (unsigned long)info->meta.required_abi_version,
                       DUNEOS_ABI_VERSION);
                continue;
            }

            /* Dedup by app name — earlier directory wins (flash > SD). */
            bool dup = false;
            for (int j = 0; j < *found; j++) {
                if (strcmp(list[j].meta.name, info->meta.name) == 0) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;

            klog_i(TAG, "  [%d] %s  v%s  %s",
                   *found, info->meta.name, info->meta.version, info->path);
            (*found)++;
        }
        closedir(dir);
        sd_admin_release(held);
    }

    klog_i(TAG, "scan: %d app(s) found", *found);
    return (*found > 0) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

const duneos_app_info_t *duneos_loader_select(const duneos_app_info_t *list,
                                               int count)
{
    if (!list || count == 0) return NULL;

    /* Read /sd/autoboot — contains just the app name, no extension */
    FILE *f = loader_fopen(DUNEOS_AUTOBOOT_FILE, "r");
    if (f) {
        char name[DUNEOS_APP_NAME_MAX] = {0};
        if (fgets(name, sizeof(name), f)) {
            /* Strip trailing newline */
            name[strcspn(name, "\r\n")] = '\0';
            loader_fclose(f, DUNEOS_AUTOBOOT_FILE);
            for (int i = 0; i < count; i++) {
                if (strcmp(list[i].meta.name, name) == 0) {
                    klog_i(TAG, "autoboot: '%s'", name);
                    return &list[i];
                }
            }
            klog_w(TAG, "autoboot '%s' not found — using first app", name);
        } else {
            loader_fclose(f, DUNEOS_AUTOBOOT_FILE);
        }
    }

    return &list[0];
}

const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app)
{
    return app ? &app->manifest : NULL;
}

void *duneos_loader_get_environ(const duneos_app_t *app)
{
    return app ? app->environ_addr : NULL;
}

void duneos_loader_get_data_pool(const duneos_app_t *app,
                                  uintptr_t *base, size_t *size)
{
    if (base) *base = app ? (uintptr_t)app->data_pool : 0;
    if (size) *size = app ? app->data_pool_size : 0;
}

int duneos_loader_run(duneos_app_t *app)
{
    if (!app || !app->entry) return -EINVAL;

#ifdef CONFIG_IDF_TARGET_ARCH_XTENSA
    /* Memory write barrier + instruction sync: ensures all D-bus writes to
     * the exec pool are visible to the I-bus before the branch. */
    __asm__ volatile("memw" ::: "memory");
    __asm__ volatile("isync" ::: "memory");
#endif

    klog_d(TAG, "jumping to app_main @ %p", (void *)app->entry);
    app->entry();
    return 0;
}

#include "captured_stdout.c"

/* SHELL-SPAWN-01: a foreground child's fd 1 is the same binding a captured run
 * gets, probed, healed or refused by the same rules. */
static int loader_bind_stdout(void)
{
    return stdout_bind();
}

/* Live free bytes on the running task's stack. A captured bin runs on the
 * shell's stack via a plain call (ADR 016), so it must not dive past the stack
 * end — that corrupts neighbouring memory before the canary fires (hard reboot).
 * The stack start comes from the OSAL, unconditionally: the vTaskGetInfo() this
 * replaced needed configUSE_TRACE_FACILITY, off on every board, so the guard
 * measured nothing until SUP-02. */
_Static_assert(OSAL_STACK_GROWTH < 0, "captured_free_stack assumes a downward stack");
static size_t captured_free_stack(void)
{
    uintptr_t sp   = (uintptr_t)__builtin_frame_address(0);
    uintptr_t base = osal_task_stack_start(NULL);
    return (sp > base) ? (size_t)(sp - base) : 0;
}

/* Refuse a captured run when the deepest plausible tool + its VFS write chain
 * wouldn't fit the remaining stack. A graceful error beats a reboot. */
#define CAPTURED_MIN_STACK 4096

/* Out of line so its klog frame is gone before the app body
 * runs on the runner's frame (LEG-37). Releases the run on refusal. The
 * measure is taken one frame deeper than the runner's, so it errs safe. */
static esp_err_t __attribute__((noinline)) captured_stack_guard(void)
{
    size_t freestk = captured_free_stack();
    if (freestk >= CAPTURED_MIN_STACK) return ESP_OK;
    klog_e(TAG, "captured: refusing — %u B stack free < %d (would overflow)",
           (unsigned)freestk, CAPTURED_MIN_STACK);
    duneos_supervisor_captured_release();
    return ESP_ERR_NO_MEM;
}

/* The app body of a captured run, out of line so the jmp_buf lives in its own
 * frame. A duneos_exit() longjmps back to the setjmp in here, and the run
 * state is left on both paths (ADR 016). */
static void __attribute__((noinline)) captured_body(void *arg)
{
    duneos_app_t *app = arg;
    jmp_buf env;
    duneos_supervisor_captured_enter(&app->manifest, &env);
    if (setjmp(env) == 0) {
        app->entry();
    }
    duneos_supervisor_captured_leave();
}

esp_err_t duneos_loader_run_captured(duneos_app_t *app,
                                      char **out_buf, size_t *out_len)
{
    if (!app || !app->entry || !out_buf || !out_len) return ESP_ERR_INVALID_ARG;
    *out_buf = NULL;
    *out_len = 0;

    esp_err_t acq = captured_acquire("captured");
    if (acq != ESP_OK) return acq;
    acq = captured_stack_guard();
    if (acq != ESP_OK) return acq;

    klog_d(TAG, "jumping to app_main @ %p (captured)", (void *)app->entry);
    esp_err_t err = stdout_run_buffered(captured_body, app, out_buf, out_len);
    if (err == ESP_OK) klog_d(TAG, "capture: %zu byte(s) captured", *out_len);
    duneos_supervisor_captured_release();
    return err;
}

esp_err_t duneos_loader_run_captured_streamed(duneos_app_t *app,
                                              duneos_shell_sink_fn sink, void *ctx)
{
    if (!app || !app->entry) return ESP_ERR_INVALID_ARG;

    esp_err_t acq = captured_acquire("stream");
    if (acq != ESP_OK) return acq;
    acq = captured_stack_guard();
    if (acq != ESP_OK) return acq;

    esp_err_t err = stdout_run_streamed(captured_body, app, sink, ctx);
    if (err == ESP_OK) klog_d(TAG, "stream: done");
    duneos_supervisor_captured_release();
    return err;
}

/* Body of the unload; caller must hold s_loader_lock (it mutates the exec-pool
 * bump allocator).  Called directly from load()'s error path (lock already
 * held) and via the public wrapper below. */
static void unload_locked(duneos_app_t *app)
{
    if (!app) return;
    /* Routes to the app arena when the pool came from it, else the general/SPIRAM
     * heap — arena_free checks the address range. */
    duneos_supervisor_arena_free(app->data_pool);
#if defined(CONFIG_DUNEOS_PSRAM_APP_EXEC)
    if (app->exec_psram) {
        s_psram_exec_live -= app->exec_psram_bytes;
        osal_mem_free(app->exec_psram);
    }
#elif defined(CONFIG_IDF_TARGET_ARCH_XTENSA)
    if (app->exec_block_size > 0 &&
        duneos_exec_pool_free(&s_exec_extents, app->exec_pool_off, app->exec_block_size) == 0)
        klog_d(TAG, "exec pool reclaimed: pool now %zu B used",
               duneos_exec_pool_used(&s_exec_extents));
#ifdef EXEC_OVERFLOW
    exec_overflow_release();
#endif
#endif
    free(app->section_bases);
    free(app);
}

void duneos_loader_unload(duneos_app_t *app)
{
    if (!app) return;
    if (s_loader_lock) osal_mutex_lock(s_loader_lock);
    unload_locked(app);
    if (s_loader_lock) osal_mutex_unlock(s_loader_lock);
}
