/* esp32s3_regs.h — the registers the scheduler port uses, with the names of the technical reference manual. */
#ifndef DUNEOS_ESP32S3_REGS_H
#define DUNEOS_ESP32S3_REGS_H

/* System timer: 52 bits at 16 MHz. */
#define SYSTIMER_CONF_REG                            0x60023000u
#define SYSTIMER_UNIT0_OP_REG                        0x60023004u
#define SYSTIMER_TARGET0_HI_REG                      0x6002301Cu
#define SYSTIMER_TARGET0_LO_REG                      0x60023020u
#define SYSTIMER_TARGET0_CONF_REG                    0x60023034u
#define SYSTIMER_UNIT0_VALUE_HI_REG                  0x60023040u
#define SYSTIMER_UNIT0_VALUE_LO_REG                  0x60023044u
#define SYSTIMER_COMP0_LOAD_REG                      0x60023050u
#define SYSTIMER_INT_ENA_REG                         0x60023064u
#define SYSTIMER_INT_RAW_REG                         0x60023068u
#define SYSTIMER_INT_CLR_REG                         0x6002306Cu
#define SYSTIMER_INT_ST_REG                          0x60023070u
#define SYSTIMER_REAL_TARGET0_LO_REG                 0x60023074u
#define SYSTIMER_REAL_TARGET0_HI_REG                 0x60023078u
#define SYSTIMER_CONF_TARGET(n)                       (1u << (24u - (n)))   /* target n is compared */
#define SYSTIMER_CONF_RUN                            0xE1800000u  /* clock, both counters, alarms 0 and 1 */
#define SYSTIMER_TIMER_UNIT0_UPDATE                  (1u << 30)
#define SYSTIMER_TIMER_UNIT0_VALUE_VALID             (1u << 29)

/* Clocks, resets, the second core and the software interrupts. */
#define SYSTEM_CORE_1_CONTROL_0_REG                  0x600C0000u
#define SYSTEM_CORE_1_CONTROL_1_REG                  0x600C0004u
#define SYSTEM_CPU_INTR_FROM_CPU_0_REG               0x600C0030u
#define SYSTEM_CONTROL_CORE_1_CLKGATE_EN             (1u << 1)
#define SYSTEM_CONTROL_CORE_1_RESETING               (1u << 2)

/* Interrupt matrix: one register per source and per core. */
#define INTERRUPT_CORE0_MAC_INTR_MAP_REG             0x600C2000u
#define INTERRUPT_CORE0_SYSTIMER_TARGET0_INT_MAP_REG 0x600C20E4u
#define INTERRUPT_CORE0_CPU_INTR_FROM_CPU_0_MAP_REG  0x600C213Cu
#define INTERRUPT_CORE0_DMA_EXTMEM_REJECT_INT_MAP_REG 0x600C2188u
#define INTERRUPT_CORE1_MAC_INTR_MAP_REG             0x600C2800u

/* What can hold a core still. */
#define RTC_CNTL_OPTIONS0_REG                        0x60008000u
#define RTC_CNTL_SW_CPU_STALL_REG                    0x600080BCu
#define RTC_CNTL_SW_STALL_APPCPU_C0_M                0x3u
#define RTC_CNTL_SW_STALL_APPCPU_C1_M                0x3F00000u

#endif
