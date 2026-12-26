#include <stdint.h>
#define R(a) (*(volatile uint32_t *)(uintptr_t)(a))
static void sh_write0(const char *s){ register uint32_t op __asm__("r0")=4; register const char*p __asm__("r1")=s; __asm__ volatile("bkpt 0xab":"+r"(op):"r"(p):"memory"); }
static void sh_exit(void){ static uint32_t blk[2]={0x20026,0}; register uint32_t op __asm__("r0")=0x20; register uint32_t*p __asm__("r1")=blk; __asm__ volatile("bkpt 0xab":"+r"(op):"r"(p):"memory"); }
static void hex(const char *tag, uint32_t v){ char b[48]; unsigned n=0; while(*tag)b[n++]=*tag++; b[n++]='='; for(int i=28;i>=0;i-=4)b[n++]="0123456789abcdef"[(v>>i)&15]; b[n++]='\n'; b[n]=0; sh_write0(b); }
extern uint32_t __stack_top_core0, __stack_top_core1;
void Reset_Handler(void);
volatile uint32_t fired[2][16];
static void irq_common(unsigned irq_base)
{
    uint32_t ipsr; __asm__ volatile("mrs %0, ipsr":"=r"(ipsr));
    unsigned c = R(0x5001F000);
    fired[c][(ipsr - 16) & 15]++;
    R(0x40003008) = 0xF; R(0x40003018)=0xF; R(0x40004008)=0xF; R(0x40004018)=0xF;
    (void)irq_base;
}
static void dflt(void) { irq_common(0); }
#define D dflt
__attribute__((section(".vectors0"), used)) const void *vec0[16+32] = { &__stack_top_core0, Reset_Handler, D,D,D,D,D,D, 0,0,0,D,0,0,D,D, D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D };
__attribute__((section(".vectors1"), used)) const void *vec1[16+32] = { &__stack_top_core1, Reset_Handler, D,D,D,D,D,D, 0,0,0,D,0,0,D,D, D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D,D };
extern const void *vec1[];
volatile uint32_t go;
void Reset_Handler(void)
{
    unsigned c = R(0x5001F000);
    R(0xE000ED08) = c ? (uint32_t)(uintptr_t)vec1 : (uint32_t)(uintptr_t)vec0;
    for (unsigned i = 0; i < 32; i++) { R(0xE000E400 + (i & ~3u)) = 0x40404040; }
    R(0xE000E100) = 0xFFFFFFFF;
    __asm__ volatile("cpsie i");
    if (c == 0) {
        R(0x50021114) = (uint32_t)(uintptr_t)vec1;
        R(0x50021118) = 0;
        for (volatile int i = 0; i < 3000000; i++) { if (go) break; }
        hex("core1_alive", go);
        R(0x40003000 + 0x14) = 1;   /* mhu0 cpu1intr_set */
        for (volatile int i = 0; i < 100000; i++) {}
        R(0x40004000 + 0x04) = 1;   /* mhu1 cpu0intr_set */
        for (volatile int i = 0; i < 100000; i++) {}
        R(0x40003000 + 0x04) = 1;   /* mhu0 cpu0intr_set */
        R(0x40004000 + 0x14) = 1;   /* mhu1 cpu1intr_set */
        for (volatile int i = 0; i < 300000; i++) {}
        for (unsigned k = 0; k < 2; k++) for (unsigned i = 0; i < 16; i++) if (fired[k][i]) { hex(k ? "core1_irq" : "core0_irq", i); hex(" count", fired[k][i]); }
        hex("cpuid1_seen", go);
        sh_exit();
    } else {
        go = R(0x5001F000) + 100;
    }
    for (;;) {}
}
