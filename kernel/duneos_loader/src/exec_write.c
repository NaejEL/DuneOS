#include "duneos/exec_write.h"

static uintptr_t word_of(uintptr_t a) { return a & ~(uintptr_t)3u; }

void duneos_exec_mem_write(const duneos_exec_mem_t *m, uintptr_t dst, const void *src, size_t n)
{
    const uint8_t *s = src;
    while (n > 0) {
        unsigned lane = (unsigned)(dst & 3u);
        size_t   take = 4u - lane;
        if (take > n) take = n;
        uintptr_t base = word_of(dst);
        uint32_t  w    = (take == 4u) ? 0u : m->load32(m->ctx, base);
        for (size_t i = 0; i < take; i++) {
            unsigned shift = 8u * (lane + (unsigned)i);
            w = (w & ~((uint32_t)0xFFu << shift)) | ((uint32_t)s[i] << shift);
        }
        m->store32(m->ctx, base, w);
        dst += take;
        s   += take;
        n   -= take;
    }
}

void duneos_exec_mem_fill(const duneos_exec_mem_t *m, uintptr_t dst, uint8_t value, size_t n)
{
    while (n > 0) {
        unsigned lane = (unsigned)(dst & 3u);
        size_t   take = 4u - lane;
        if (take > n) take = n;
        uintptr_t base = word_of(dst);
        uint32_t  w    = (take == 4u) ? 0u : m->load32(m->ctx, base);
        for (size_t i = 0; i < take; i++) {
            unsigned shift = 8u * (lane + (unsigned)i);
            w = (w & ~((uint32_t)0xFFu << shift)) | ((uint32_t)value << shift);
        }
        m->store32(m->ctx, base, w);
        dst += take;
        n   -= take;
    }
}

void duneos_exec_mem_read(const duneos_exec_mem_t *m, uintptr_t src, void *dst, size_t n)
{
    uint8_t *d = dst;
    while (n > 0) {
        unsigned lane = (unsigned)(src & 3u);
        size_t   take = 4u - lane;
        if (take > n) take = n;
        uint32_t w = m->load32(m->ctx, word_of(src));
        for (size_t i = 0; i < take; i++)
            d[i] = (uint8_t)(w >> (8u * (lane + (unsigned)i)));
        src += take;
        d   += take;
        n   -= take;
    }
}

uint32_t duneos_exec_mem_read_u32(const duneos_exec_mem_t *m, uintptr_t addr)
{
    uint8_t b[4];
    duneos_exec_mem_read(m, addr, b, 4);
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

void duneos_exec_mem_write_u32(const duneos_exec_mem_t *m, uintptr_t addr, uint32_t value)
{
    if ((addr & 3u) == 0) {
        m->store32(m->ctx, addr, value);
        return;
    }
    uint8_t b[4] = { (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16),
                     (uint8_t)(value >> 24) };
    duneos_exec_mem_write(m, addr, b, 4);
}

void duneos_exec_mem_add_u32(const duneos_exec_mem_t *m, uintptr_t addr, uint32_t delta)
{
    duneos_exec_mem_write_u32(m, addr, duneos_exec_mem_read_u32(m, addr) + delta);
}

void duneos_exec_mem_sub_u32(const duneos_exec_mem_t *m, uintptr_t addr, uint32_t delta)
{
    duneos_exec_mem_write_u32(m, addr, duneos_exec_mem_read_u32(m, addr) - delta);
}

int duneos_exec_mem_patch_bytes(const duneos_exec_mem_t *m, uintptr_t addr, size_t n,
                                duneos_exec_patch_fn patch, void *arg)
{
    uint8_t insn[8];
    if (n == 0 || n > sizeof(insn)) return -1;
    duneos_exec_mem_read(m, addr, insn, n);
    int rc = patch(insn, arg);
    if (rc != 0) return rc;
    duneos_exec_mem_write(m, addr, insn, n);
    return 0;
}
