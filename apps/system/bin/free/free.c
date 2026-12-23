#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>

#include "duneos/meminfo.h"
#include "duneos/ambient.h"
#include "free_netmem.h"
#include <duneos/bin_args.h>

#define USAGE "usage: free"

extern int esp_get_free_heap_size(void);

static void put(const char *s, int n) { write(STDOUT_FILENO, s, n); }

/* snprintf returns the length it wanted, not the length it stored: writing that
 * count would read past the buffer. */
static void putf(const char *s, size_t cap, int n)
{
    if (n <= 0) return;
    put(s, (size_t)n < cap ? n : (int)cap - 1);
}

/* Boot stack margin of main_task (LEG-37), published once by the kernel at the
 * end of boot. Absent file = kernel too old, or boot never reached the mark. */
static void put_boot_stack(void)
{
    ambient_stack_t st;
    char b[80];

    int fd = open(AMBIENT_STACK_PATH, O_RDONLY);
    if (fd < 0) return;
    int n = (int)read(fd, &st, sizeof(st));
    close(fd);
    if (n != (int)sizeof(st) || st.total == 0 || st.peak > st.total) return;

    n = snprintf(b, sizeof(b),
        "boot stack  peak %6u  of %6u  (%u free)\r\n",
        (unsigned)st.peak, (unsigned)st.total,
        (unsigned)(st.total - st.peak));
    putf(b, sizeof(b), n);
}

/* The network ledger the kernel publishes. An absent file means the board has no
 * network driver: print nothing. */
static void put_netmem(void)
{
    netmem_record_t rec;
    char b[96];
    int n;

    if (!free_netmem_load(AMBIENT_NETMEM_PATH, &rec)) return;

    put("--- network ---\r\n", 17);
    for (unsigned i = 0; i < rec.count; i++) {
        n = free_netmem_line(b, sizeof(b), &rec.entries[i]);
        if (n > 0 && n < (int)sizeof(b)) put(b, n);
    }
    n = free_netmem_sockets_line(b, sizeof(b), &rec);
    if (n > 0 && n < (int)sizeof(b)) put(b, n);
}

void app_main(void)
{
    char b[192];
    int  n;

    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("free", o.bad, USAGE); duneos_exit(1); }
    if (o.argi < argc) { duneos_bin_err("free", USAGE); duneos_exit(1); }

    put_boot_stack();

    duneos_meminfo_t mi;
    if (duneos_meminfo(&mi) != 0) {
        n = snprintf(b, sizeof(b), "free heap: %d bytes\r\n", esp_get_free_heap_size());
        putf(b, sizeof(b), n);
        return;
    }

    /* INTERNAL is the binding region on a no-PSRAM board: used = total − free,
     * and `largest` is what actually caps a single allocation. */
    n = snprintf(b, sizeof(b),
        "INTERNAL  total %6u  used %6u  free %6u\r\n",
        (unsigned)mi.internal_total,
        (unsigned)(mi.internal_total - mi.internal_free),
        (unsigned)mi.internal_free);
    putf(b, sizeof(b), n);
    n = snprintf(b, sizeof(b),
        "          largest %6u  low-water %6u\r\n",
        (unsigned)mi.internal_largest, (unsigned)mi.internal_min_free);
    putf(b, sizeof(b), n);
    n = snprintf(b, sizeof(b),
        "EXEC      free %6u  largest %6u\r\n",
        (unsigned)mi.exec_free, (unsigned)mi.exec_largest);
    putf(b, sizeof(b), n);
    n = snprintf(b, sizeof(b),
        "DMA       free %6u  largest %6u\r\n",
        (unsigned)mi.dma_free, (unsigned)mi.dma_largest);
    putf(b, sizeof(b), n);
    if (mi.psram_total) {
        n = snprintf(b, sizeof(b),
            "PSRAM     total %6u  free %6u  largest %6u\r\n",
            (unsigned)mi.psram_total, (unsigned)mi.psram_free,
            (unsigned)mi.psram_largest);
        putf(b, sizeof(b), n);
    }
    duneos_exec_split_t es = { 0, 0 };
    duneos_meminfo_exec_split(&es);
    n = snprintf(b, sizeof(b),
        "exec pool %u / %u used  (iram-only %u / %u, dram %u / %u)\r\n",
        (unsigned)mi.exec_pool_used, (unsigned)mi.exec_pool_size,
        (unsigned)es.iram_used, (unsigned)es.iram_size,
        (unsigned)(mi.exec_pool_used - es.iram_used),
        (unsigned)(mi.exec_pool_size - es.iram_size));
    putf(b, sizeof(b), n);

    /* Consumption breakdown from the boot baselines (if marked):
     *   IDF/startup   = total − entry      (ESP-IDF + FreeRTOS before DuneOS)
     *   DuneOS kernel = entry − kernel      (VFS/drivers/supervisor + exec pool)
     *   services      = kernel − free       (running apps + WiFi) */
    if (mi.internal_entry_free && mi.internal_kernel_free) {
        n = snprintf(b, sizeof(b),
            "--- consumed by ---\r\n"
            "IDF/startup   %6u\r\n"
            "DuneOS kernel %6u  (incl %u exec pool in 8-bit RAM)\r\n"
            "services      %6u  (apps + WiFi)\r\n",
            (unsigned)(mi.internal_total       - mi.internal_entry_free),
            (unsigned)(mi.internal_entry_free  - mi.internal_kernel_free),
            (unsigned)(mi.exec_pool_size - es.iram_size),
            (unsigned)(mi.internal_kernel_free - mi.internal_free));
        putf(b, sizeof(b), n);
    }
    if (mi.arena_size) {
        n = snprintf(b, sizeof(b),
            "arena     free %6u  largest %6u  (size %u)\r\n",
            (unsigned)mi.arena_free, (unsigned)mi.arena_largest,
            (unsigned)mi.arena_size);
        putf(b, sizeof(b), n);
    }
    put_netmem();
}
