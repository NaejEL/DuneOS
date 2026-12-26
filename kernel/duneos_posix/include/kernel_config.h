#pragma once
/*
 * The kernel's constants on a platform without Kconfig, force-included in every file of the kernel (dbt adds the
 * board's CONFIG_DUNEOS_DRV_* lines before it). A platform overrides one with a -D.
 */
#ifndef CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE
#define CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE 7168
#endif
#ifndef CONFIG_DUNEOS_APP_ARENA_KB
#define CONFIG_DUNEOS_APP_ARENA_KB 288
#endif
#ifndef CONFIG_DUNEOS_CAPTURED_POOL_KB
#define CONFIG_DUNEOS_CAPTURED_POOL_KB 8
#endif
#ifndef CONFIG_DUNEOS_TMPFS_RESERVE_KB
#define CONFIG_DUNEOS_TMPFS_RESERVE_KB 32
#endif
/* The log ring sits in memory a reset keeps (DUNEOS_NOINIT). */
#define CONFIG_DUNEOS_KLOG_RING_RTC 1
