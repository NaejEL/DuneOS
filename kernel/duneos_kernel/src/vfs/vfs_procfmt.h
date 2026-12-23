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
    uint32_t ext_total, ext_free;                /* external RAM, bytes; 0 without it */
} procfmt_mem_t;

/* Linux's meminfo field names and layout, in kB. MemLargest and MemMinFree are DuneOS
 * additions (a no-PSRAM board fails on the largest free block, not on the total), and
 * ExtTotal/ExtFree appear only on a board with external RAM. */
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
