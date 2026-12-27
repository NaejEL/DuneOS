/* chip_state.c — a probe build (DUNEOS_SCHED_TRIAL_REGS): what the first C code of the chip left in its registers, to
 * compare DuneOS's with ESP-IDF's on a board. Taken as rtos_start_core() begins, printed once the log can be read. */
#include "rtos_internal.h"

#include "duneos/klog.h"

#include "soc/extmem_reg.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/sensitive_reg.h"
#include "soc/spi_mem_reg.h"
#include "soc/system_reg.h"

#define R(name) { #name, name##_REG }
static const struct {
    const char *name;
    uint32_t    addr;
} s_regs[] = {
    R(EXTMEM_DCACHE_CTRL), R(EXTMEM_DCACHE_CTRL1), R(EXTMEM_DCACHE_AUTOLOAD_CTRL),
    R(EXTMEM_ICACHE_CTRL), R(EXTMEM_ICACHE_CTRL1), R(EXTMEM_ICACHE_AUTOLOAD_CTRL),
    R(EXTMEM_CACHE_ILG_INT_ENA), R(EXTMEM_CORE0_ACS_CACHE_INT_ENA), R(EXTMEM_CORE1_ACS_CACHE_INT_ENA),
    R(SENSITIVE_INTERNAL_SRAM_USAGE_0), R(SENSITIVE_INTERNAL_SRAM_USAGE_1),
    R(SYSTEM_CORE_1_CONTROL_0), R(SYSTEM_CPU_PER_CONF), R(SYSTEM_SYSCLK_CONF),
    R(SYSTEM_PERIP_CLK_EN0), R(SYSTEM_PERIP_CLK_EN1), R(SYSTEM_PERIP_RST_EN0), R(SYSTEM_PERIP_RST_EN1),
    R(RTC_CNTL_OPTIONS0), R(RTC_CNTL_CLK_CONF), R(RTC_CNTL_USB_CONF),
    { "SPI_MEM0_CTRL", SPI_MEM_CTRL_REG(0) }, { "SPI_MEM0_CLOCK", SPI_MEM_CLOCK_REG(0) },
    { "SPI_MEM0_TIMING", SPI_MEM_TIMING_CALI_REG(0) }, { "SPI_MEM0_DIN_MODE", SPI_MEM_DIN_MODE_REG(0) },
    { "SPI_MEM1_CTRL", SPI_MEM_CTRL_REG(1) }, { "SPI_MEM1_CLOCK", SPI_MEM_CLOCK_REG(1) },
};
#define COUNT (sizeof s_regs / sizeof s_regs[0])
static uint32_t s_seen[COUNT];

void chip_state_take(void)
{
    for (unsigned i = 0; i < COUNT; i++) {
        s_seen[i] = *(volatile uint32_t *)s_regs[i].addr;
    }
}

void chip_state_report(void)
{
    for (unsigned i = 0; i < COUNT; i++) {
        klog_w("chip", "%s %08x", s_regs[i].name, (unsigned)s_seen[i]);
    }
}
