#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * The text of /proc, as pure functions of plain numbers (ADR 084): host-tested, with no
 * kernel state behind them. Each returns the length of the line it wrote (newline
 * included), 0 past the last line, or -EIO when it does not fit.
 */

typedef struct {
    uint32_t total, free, largest, min_free;     /* internal RAM, bytes */
    uint32_t exec_free, exec_largest;            /* the IRAM-capable heap */
    uint32_t dma_free, dma_largest;
    uint32_t pool_size, pool_used;               /* the loader's exec pool; 0 without a loader */
    uint32_t pool_iram_size, pool_iram_used;     /* its IRAM-only part (plain ESP32); 0 elsewhere */
    uint32_t arena_size, arena_free, arena_largest;   /* the app arena; 0 when there is none */
    uint32_t entry_free, kernel_free;            /* boot baselines; 0 until marked */
    uint32_t ext_total, ext_free, ext_largest;   /* external RAM, bytes; 0 without it */
} procfmt_mem_t;

/* Linux's meminfo field names and layout, in kB, then DuneOS's own keys: Linux has one
 * pool of RAM and DuneOS has several, each of which can run out alone (a no-PSRAM board
 * fails on the largest free block, not on the total). MemLargest and MemMinFree, Exec*
 * (code RAM), Dma*, ExecPool* (what loaded apps' code takes of it), Arena* (the app
 * memory arena), BootEntryFree and BootKernelFree (the free internal RAM when the
 * kernel started and when it finished init: the consumption breakdown) are always
 * printed where they apply; Ext* appear only on a board with external RAM. A line that
 * does not apply is skipped without a gap in the numbering. */
int procfmt_meminfo(unsigned idx, const procfmt_mem_t *m, char *buf, size_t n);

/* "<fs> <dir> <type> rw 0 0": the file system name stands in for the device, which has
 * no node here, and the FAT backend is called vfat as Linux does. */
int procfmt_mounts(const char *dir, const char *backend, char *buf, size_t n);

/* Linux's /proc/net/route header and rows: addresses as the little-endian hex of the
 * network-order word, so 192.168.1.1 is 0101A8C0. `ip` and `mask` are in lwIP's order
 * (the in-memory bytes of the dotted quad read as a uint32_t). */
#define PROCFMT_RTF_UP       0x0001u
#define PROCFMT_RTF_GATEWAY  0x0002u

int procfmt_route_header(char *buf, size_t n);
int procfmt_route_row(const char *iface, uint32_t dst, uint32_t gw, unsigned flags,
                      uint32_t metric, uint32_t mask, char *buf, size_t n);

typedef struct {
    const char *name;
    int         pid;
    int         running;
    uint32_t    restarts;
    uint32_t    data_bytes, stack_bytes, stack_used_bytes, heap_bytes, heap_used_bytes;
} procfmt_status_t;

/* Name, State, Pid, then VmData, VmStk, VmHeap in kB (reserved sizes) and the extensions
 * StkUsed and HeapUsed, Restarts. */
int procfmt_status(unsigned idx, const procfmt_status_t *s, char *buf, size_t n);
