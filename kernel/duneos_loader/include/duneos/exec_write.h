#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * Word-only writes into the plain ESP32's exec pool (NET-RAM-04, ADR 008).
 *
 * The IRAM-only region takes 32-bit accesses at 4-byte alignment and nothing
 * else: a byte or halfword store raises LoadStoreError. Everything the loader
 * puts in an exec block goes through these helpers, which reach the memory only
 * through a load32/store32 pair of aligned words, so tests/host/test_exec_write.c
 * compiles the shipped source against a fake memory that aborts on any other
 * access. A word is little-endian: byte k of a word is bits 8k..8k+7.
 */

typedef struct {
    uint32_t (*load32)(void *ctx, uintptr_t word_addr);
    void     (*store32)(void *ctx, uintptr_t word_addr, uint32_t value);
    void      *ctx;
} duneos_exec_mem_t;

void     duneos_exec_mem_write(const duneos_exec_mem_t *m, uintptr_t dst, const void *src, size_t n);
void     duneos_exec_mem_fill(const duneos_exec_mem_t *m, uintptr_t dst, uint8_t value, size_t n);
void     duneos_exec_mem_read(const duneos_exec_mem_t *m, uintptr_t src, void *dst, size_t n);

uint32_t duneos_exec_mem_read_u32(const duneos_exec_mem_t *m, uintptr_t addr);
void     duneos_exec_mem_write_u32(const duneos_exec_mem_t *m, uintptr_t addr, uint32_t value);

/* R_XTENSA_32: *addr += delta. */
void     duneos_exec_mem_add_u32(const duneos_exec_mem_t *m, uintptr_t addr, uint32_t delta);
/* R_XTENSA_DIFF32: *addr -= delta. */
void     duneos_exec_mem_sub_u32(const duneos_exec_mem_t *m, uintptr_t addr, uint32_t delta);

/* R_XTENSA_SLOT0_OP: reads `n` instruction bytes at `addr`, lets `patch` edit
 * them, and writes them back only when it returns 0 (its error code otherwise). */
typedef int (*duneos_exec_patch_fn)(uint8_t *insn, void *arg);
int      duneos_exec_mem_patch_bytes(const duneos_exec_mem_t *m, uintptr_t addr, size_t n,
                                     duneos_exec_patch_fn patch, void *arg);
