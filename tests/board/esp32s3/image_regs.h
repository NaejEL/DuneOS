/* image_regs.h — the registers the test images use beside the scheduler port's, named as in the reference manual. */
#ifndef DUNEOS_S3_IMAGE_REGS_H
#define DUNEOS_S3_IMAGE_REGS_H

#include "esp32s3_regs.h"

/* System timer: 52 bits at 16 MHz. */
#define SYSTIMER_UNIT1_OP_REG                        0x60023008u
#define SYSTIMER_UNIT0_LOAD_HI_REG                   0x6002300Cu
#define SYSTIMER_UNIT0_LOAD_LO_REG                   0x60023010u
#define SYSTIMER_UNIT1_VALUE_HI_REG                  0x60023048u
#define SYSTIMER_UNIT1_VALUE_LO_REG                  0x6002304Cu
#define SYSTIMER_UNIT0_LOAD_REG                      0x6002305Cu
#define SYSTIMER_TIMER_UNIT1_UPDATE                  (1u << 30)
#define SYSTIMER_TIMER_UNIT1_VALUE_VALID             (1u << 29)

/* Clocks, resets, the second core and the software interrupts. */
#define SYSTEM_CPU_PER_CONF_REG                      0x600C0010u
#define SYSTEM_PERIP_CLK_EN1_REG                     0x600C001Cu
#define SYSTEM_PERIP_RST_EN0_REG                     0x600C0020u
#define SYSTEM_PERIP_RST_EN1_REG                     0x600C0024u
#define SYSTEM_CPU_INTR_FROM_CPU_2_REG               0x600C0038u
#define SYSTEM_CPU_INTR_FROM_CPU_3_REG               0x600C003Cu
#define SYSTEM_SYSCLK_CONF_REG                       0x600C0060u
#define SYSTEM_CPUPERIOD_SEL_M                       0x3u
#define SYSTEM_PLL_FREQ_SEL                          (1u << 2)
#define SYSTEM_PRE_DIV_CNT_M                         0x3FFu
#define SYSTEM_SOC_CLK_SEL_M                         0xC00u
#define SYSTEM_SOC_CLK_SEL_S                         10
#define SYSTEM_USB_DEVICE_CLK_EN                     (1u << 10)
#define SYSTEM_USB_DEVICE_RST                        (1u << 10)
#define SYSTEM_USB_RST                               (1u << 23)

/* Interrupt matrix: one register per source and per core. */
#define INTERRUPT_CORE0_RTC_CORE_INTR_MAP_REG        0x600C209Cu
#define INTERRUPT_CORE0_CPU_INTR_FROM_CPU_2_MAP_REG  0x600C2144u
#define INTERRUPT_CORE0_CPU_INTR_FROM_CPU_3_MAP_REG  0x600C2148u

/* Reset, watchdogs and the choice of the USB block. */
#define RTC_CNTL_RESET_STATE_REG                     0x60008038u
#define RTC_CNTL_INT_ENA_REG                         0x60008040u
#define RTC_CNTL_INT_CLR_REG                         0x6000804Cu
#define RTC_CNTL_WDTCONFIG0_REG                      0x60008098u
#define RTC_CNTL_WDTCONFIG1_REG                      0x6000809Cu
#define RTC_CNTL_WDTCONFIG2_REG                      0x600080A0u
#define RTC_CNTL_WDTFEED_REG                         0x600080ACu
#define RTC_CNTL_WDTWPROTECT_REG                     0x600080B0u
#define RTC_CNTL_SWD_CONF_REG                        0x600080B4u
#define RTC_CNTL_SWD_WPROTECT_REG                    0x600080B8u
#define RTC_CNTL_USB_CONF_REG                        0x60008120u
#define RTC_CNTL_OPTION1_REG                         0x6000812Cu
#define RTC_CNTL_FORCE_DOWNLOAD_BOOT                 (1u << 0)
#define RTC_CNTL_RESET_CAUSE_PROCPU                  0x3Fu
#define RTC_CNTL_SWD_AUTO_FEED_EN                    (1u << 31)
#define RTC_CNTL_SWD_WKEY_VALUE                      0x8F1D312Au
#define RTC_CNTL_SW_HW_USB_PHY_SEL                   (1u << 20)
#define RTC_CNTL_SW_SYS_RST                          (1u << 31)
#define RTC_CNTL_SW_USB_PHY_SEL                      (1u << 19)
#define RTC_CNTL_WDT_CHIP_RESET_EN                   (1u << 8)
#define RTC_CNTL_WDT_CHIP_RESET_WIDTH_S              0
#define RTC_CNTL_WDT_CPU_RESET_LENGTH_S              16
#define RTC_CNTL_WDT_EN                              (1u << 31)
#define RTC_CNTL_WDT_FEED                            (1u << 31)
#define RTC_CNTL_WDT_INT_CLR                         (1u << 3)
#define RTC_CNTL_WDT_INT_ENA                         (1u << 3)
#define RTC_CNTL_WDT_STG0_S                          28
#define RTC_CNTL_WDT_STG1_S                          25
#define RTC_CNTL_WDT_SYS_RESET_LENGTH_S              13

/* Watchdog of a timer group. */
#define TIMG_WDTCONFIG0_REG(i)                       (0x6001F048u + 0x1000u * (i))
#define TIMG_WDTFEED_REG(i)                          (0x6001F060u + 0x1000u * (i))
#define TIMG_WDTWPROTECT_REG(i)                      (0x6001F064u + 0x1000u * (i))

/* USB serial/JTAG. */
#define USB_SERIAL_JTAG_EP1_REG                      0x60038000u
#define USB_SERIAL_JTAG_EP1_CONF_REG                 0x60038004u
#define USB_SERIAL_JTAG_INT_RAW_REG                  0x60038008u
#define USB_SERIAL_JTAG_INT_CLR_REG                  0x60038014u
#define USB_SERIAL_JTAG_CONF0_REG                    0x60038018u
#define USB_SERIAL_JTAG_DM_PULLDOWN                  (1u << 12)
#define USB_SERIAL_JTAG_DM_PULLUP                    (1u << 11)
#define USB_SERIAL_JTAG_DP_PULLDOWN                  (1u << 10)
#define USB_SERIAL_JTAG_DP_PULLUP                    (1u << 9)
#define USB_SERIAL_JTAG_EXCHG_PINS                   (1u << 2)
#define USB_SERIAL_JTAG_EXCHG_PINS_OVERRIDE          (1u << 1)
#define USB_SERIAL_JTAG_PAD_PULL_OVERRIDE            (1u << 8)
#define USB_SERIAL_JTAG_PHY_SEL                      (1u << 0)
#define USB_SERIAL_JTAG_SERIAL_IN_EP_DATA_FREE       (1u << 1)
#define USB_SERIAL_JTAG_SERIAL_OUT_EP_DATA_AVAIL     (1u << 2)
#define USB_SERIAL_JTAG_SOF_INT_CLR                  (1u << 1)
#define USB_SERIAL_JTAG_SOF_INT_RAW                  (1u << 1)
#define USB_SERIAL_JTAG_USB_PAD_ENABLE               (1u << 14)
#define USB_SERIAL_JTAG_VREF_OVERRIDE                (1u << 7)
#define USB_SERIAL_JTAG_WR_DONE                      (1u << 0)

/* Flash caches. */
#define EXTMEM_DCACHE_CTRL_REG                       0x600C4000u
#define EXTMEM_ICACHE_CTRL_REG                       0x600C4060u
#define EXTMEM_DCACHE_ENABLE                         (1u << 0)
#define EXTMEM_ICACHE_ENABLE                         (1u << 0)

/* Strapping pins. */
#define GPIO_STRAP_REG                               0x60004038u

#endif
