#include <stdint.h>

#define R(a) (*(volatile uint32_t *)(uintptr_t)(a))

static void sh_write0(const char *s)
{
    register uint32_t op __asm__("r0") = 4;
    register const char *p __asm__("r1") = s;
    __asm__ volatile("bkpt 0xab" : "+r"(op) : "r"(p) : "memory");
}

static void sh_exit(void)
{
    static uint32_t blk[2] = {0x20026, 0};
    register uint32_t op __asm__("r0") = 0x20;
    register uint32_t *p __asm__("r1") = blk;
    __asm__ volatile("bkpt 0xab" : "+r"(op) : "r"(p) : "memory");
}

static void hex(const char *tag, uint32_t v)
{
    char b[40];
    unsigned n = 0;
    while (*tag) b[n++] = *tag++;
    b[n++] = '=';
    for (int i = 28; i >= 0; i -= 4) b[n++] = "0123456789abcdef"[(v >> i) & 15];
    b[n++] = '\n';
    b[n] = 0;
    sh_write0(b);
}

extern uint32_t __stack_top_core0;
void Reset_Handler(void);
static void dflt(void) { for (;;) {} }
__attribute__((section(".vectors0"), used)) const void *vec0[16] = { &__stack_top_core0, Reset_Handler, dflt, dflt, dflt, dflt, dflt, dflt };

void Reset_Handler(void)
{
    hex("cpuid_0x5001f000", R(0x5001F000));
    hex("cpuid_0x4001f000", R(0x4001F000));
    for (unsigned off = 0; off < 0x30; off += 4) hex("fpgaio", R(0x40302000 + off));
    hex("prescale_set", 0);
    R(0x40302000 + 0x1C) = 24;
    uint32_t c0 = R(0x40302000 + 0x18);
    for (volatile int i = 0; i < 1000000; i++) {}
    hex("counter_delta", R(0x40302000 + 0x18) - c0);
    /* SysTick rate against the counter */
    R(0xE000E014) = 0xFFFFFF;
    R(0xE000E018) = 0;
    R(0xE000E010) = 5;
    uint32_t s0 = R(0xE000E018), c1 = R(0x40302000 + 0x18);
    for (volatile int i = 0; i < 1000000; i++) {}
    hex("systick_delta", s0 - R(0xE000E018));
    hex("counter_delta2", R(0x40302000 + 0x18) - c1);
    hex("sysctl_initsvtor1", R(0x50021114));
    hex("sysctl_cpuwait", R(0x50021118));
    sh_exit();
    for (;;) {}
}
