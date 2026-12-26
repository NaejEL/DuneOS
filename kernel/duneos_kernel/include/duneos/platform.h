#pragma once

/*
 * The SDK boundary of the kernel (ADR 065). Everything the neutral boot core
 * (kernel/duneos_boot) and the VFS need from the SDK the kernel is built on is
 * declared here and defined once per SDK, under platform/<sdk>/. A new SDK
 * implements these four functions and its own entry; it edits nothing else.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/vfs_backend.h"

typedef enum {
    DUNEOS_RESET_OTHER = 0,
    DUNEOS_RESET_TASK_WDT,
    DUNEOS_RESET_INT_WDT,
    DUNEOS_RESET_PANIC,
    DUNEOS_RESET_DEEP_SLEEP,
} duneos_reset_cause_t;

/* Wires stdin/stdout to the board's console peripheral when that needs code
 * before the VFS comes up. A no-op where the SDK sets the console up itself. */
void duneos_platform_early_console(void);

/* Why the previous run ended. The boot core only distinguishes the five above. */
duneos_reset_cause_t duneos_platform_reset_cause(void);

/* The real size of the stack the boot code runs on, in bytes — not the Kconfig
 * value: the SDK may add to it (LEG-37). */
uint32_t duneos_platform_boot_stack_bytes(void);

/* The passthrough the core VFS mounts at the console device names, or NULL when
 * the SDK has none. May run before the SDK entry does (stdio init). */
const duneos_vfs_backend_t *duneos_platform_console_backend(void);

/* The bytes the USB Serial/JTAG port holds now, at most `n`, never waiting: 0 when it has none
 * or is not installed. ESP-IDF's own read of that port waits for ever holding a lock, so the
 * terminal of a shell on it (ADR 087) polls through this and waits on its own. */
int duneos_platform_jtag_take(void *buf, size_t n);
